//
// Pixels in model files: a texture that all pictures of a group share, or those of one picture.
//
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/PsbObject.h"
#include "core/MotionPixels.h"
#include "psbfile/PSBFile.h"
#include "psbfile/PSBMedia.h"

namespace motion {

    // Read as 4 bytes for each pixel: blue first, or red first (redFirst()), straight alpha.
    struct TexturePixels {
        int width = 0, height = 0;
        std::shared_ptr<PSB::PSBResource> resource; // what holds them in the file, to tell pictures apart

        // source/<group>/texture
        static TexturePixels shared(PSB::PSBFile &file, const std::string &group) {
            return read(file, { "source", group, "texture" });
        }
        // source/<group>/icon/<name>, when that has pixels of its own
        static TexturePixels own(PSB::PSBFile &file, const std::string &group, const std::string &name) {
            return read(file, { "source", group, "icon", name });
        }
        // ASTC, 4 x 4 pixels in 16 bytes: only the graphics card unpacks it. Null for everything else, and when bytes are missing.
        const uint8_t *astc() const {
            return _kind == Kind::ASTC && !_packed && resource && width > 0 && height > 0 && resource->bytes().size() >= blocks()
                ? resource->bytes().data() : nullptr;
        }
        size_t blocks() const { return core::motionBlocks(width, height) * 16; }
        bool isAstc() const { return _kind == Kind::ASTC; }
        // Files made for some machines hold red first. emoteplayer.dll refuses those ("spec" must be krkr).
        bool redFirst() const { return _redFirst && _kind == Kind::Plain; }
        // EffectLog.h: plain, grey, DXT5, ASTC, palette; 10 more when packed
        int kindNumber() const { return (_palette ? 4 : static_cast<int>(_kind)) + (_packed ? 10 : 0); }
        int specNumber() const { return _spec; } // EffectLog.h: krkr, win, common, ems, vita, psp, another
        // The bytes, unpacked to keep when they are not as they should be. Null when there are none, and for ASTC.
        const uint8_t *bytes(std::vector<uint8_t> &keep) const {
            if(!resource || resource->bytes().empty() || width <= 0 || height <= 0) return nullptr;
            if(_kind == Kind::ASTC || (_kind == Kind::DXT5 && _packed)) return nullptr;
            const size_t count = static_cast<size_t>(width) * height, size = _kind == Kind::DXT5 ? blocks() : count * (_palette ? 1 : _kind == Kind::Grey ? 2 : 4);
            const uint8_t *from = resource->bytes().size() >= size ? resource->bytes().data() : nullptr;
            std::vector<uint8_t> raw;
            if(_packed) {
                raw.resize(size);
                from = nullptr;
                for(size_t align : _palette ? std::vector<size_t>{ 1 } : _kind == Kind::Grey ? std::vector<size_t>{ 2 } : std::vector<size_t>{ 4, 3, 2, 1 }) {
                    if(!PSB::DecompressRLPixel(resource->bytes(), raw, align)) continue;
                    from = raw.data();
                    break;
                }
            }
            if(!from) return nullptr;
            if(_palette) {
                keep.assign(count * 4, 0);
                for(size_t i = 0; i < count; ++i) {
                    if(from[i] * size_t{ 4 } + 4 <= _palette->bytes().size()) std::memcpy(&keep[i * 4], &_palette->bytes()[from[i] * size_t{ 4 }], 4);
                }
                return keep.data();
            }
            if(_kind == Kind::DXT5) {
                keep.resize(count * 4);
                core::motionFromDXT5(from, width, height, keep.data());
                return keep.data();
            }
            if(_kind == Kind::Grey) {
                keep.resize(count * 4);
                core::motionFromA8L8(from, count, keep.data());
                return keep.data();
            }
            if(!_packed) return from;
            keep = std::move(raw);
            return keep.data();
        }

    private:
        static TexturePixels read(PSB::PSBFile &file, const std::vector<std::string> &way) {
            TexturePixels t;
            auto value = file.getStructure() ? file.getStructure()->root() : core::PsbValue();
            const std::string spec = value.type() == core::PsbValue::Dict ? value.text("spec") : std::string();
            t._spec = spec == "krkr" ? 0 : spec == "win" ? 1 : spec == "common" ? 2 : spec == "ems" ? 3 : spec == "vita" ? 4 : spec == "psp" ? 5 : 9; // EffectLog.h
            t._redFirst = spec == "common" || spec == "ems" || spec == "vita" || spec == "psp"; // as PSB::Extension::defaultPalettePixelFormat
            for(const auto &key : way) value = value[key.c_str()];
            if(value.type() != core::PsbValue::Dict) return t;
            const auto held = [&](const char *key) -> std::shared_ptr<PSB::PSBResource> {
                const core::PsbValue v = value[key];
                if(v.type() == core::PsbValue::Resource) {
                    const auto [index, extra] = v.resource();
                    const auto &all = extra ? file.extraResources : file.resources;
                    return index < all.size() ? all[index] : nullptr;
                }
                if(v.type() == core::PsbValue::String && std::strncmp(v.asString(), "#resource#", 10) == 0) {
                    const int index = std::atoi(v.asString() + 10);
                    if(index >= 0 && index < static_cast<int>(file.resources.size())) return file.resources[index];
                }
                return nullptr;
            };
            t.width = static_cast<int>(value.number("width"));
            t.height = static_cast<int>(value.number("height"));
            const std::string packed = value.text("compress");
            t._packed = packed == "rl" || packed == "RL";
            t.resource = held("pixel");
            t._palette = held("pal");
            if(!t._palette) {
                const std::string type = value.text("type");
                t._kind = type == "A8L8" ? Kind::Grey : type == "DXT5" ? Kind::DXT5 : type == "ASTC_8BPP" ? Kind::ASTC : Kind::Plain;
            }
            return t;
        }

        enum class Kind { Plain, Grey, DXT5, ASTC } _kind = Kind::Plain; // Grey: A8L8
        bool _packed = false, _redFirst = false;
        int _spec = 9; // EffectLog.h
        std::shared_ptr<PSB::PSBResource> _palette;
    };

} // namespace motion
