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
#include "psbfile/PSBFile.h"
#include "psbfile/PSBMedia.h"

namespace motion {

    // Read as 4 bytes for each pixel: blue first, straight alpha.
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
        // The bytes, unpacked to keep when they are not as they should be. Null when there are none.
        const uint8_t *bytes(std::vector<uint8_t> &keep) const {
            if(!resource || resource->data.empty() || width <= 0 || height <= 0) return nullptr;
            const size_t count = static_cast<size_t>(width) * height, size = count * (_palette ? 1 : 4);
            const uint8_t *from = resource->data.size() >= size ? resource->data.data() : nullptr;
            std::vector<uint8_t> raw;
            if(_packed) {
                raw.resize(size);
                from = nullptr;
                for(size_t align : _palette ? std::vector<size_t>{ 1 } : std::vector<size_t>{ 4, 3, 2, 1 }) {
                    if(!PSB::DecompressRLPixel(resource->data, raw, align)) continue;
                    from = raw.data();
                    break;
                }
            }
            if(!from) return nullptr;
            if(_palette) {
                keep.assign(count * 4, 0);
                for(size_t i = 0; i < count; ++i) {
                    if(from[i] * size_t{ 4 } + 4 <= _palette->data.size()) std::memcpy(&keep[i * 4], &_palette->data[from[i] * size_t{ 4 }], 4);
                }
                return keep.data();
            }
            if(!_packed) return from;
            keep = std::move(raw);
            return keep.data();
        }

    private:
        static TexturePixels read(PSB::PSBFile &file, const std::vector<std::string> &way) {
            TexturePixels t;
            auto at = file.getObjects();
            auto value = file.getStructure() ? file.getStructure()->root() : core::PsbValue();
            for(const auto &key : way) {
                if(!at) return t;
                const auto it = at->find(key);
                at = it != at->end() ? std::dynamic_pointer_cast<PSB::PSBDictionary>(it->second) : nullptr;
                value = value[key.c_str()];
            }
            if(!at || value.type() != core::PsbValue::Dict) return t;
            const auto held = [&](const char *key) {
                const auto it = at->find(key);
                std::shared_ptr<PSB::PSBResource> r;
                if(it == at->end()) return r;
                r = std::dynamic_pointer_cast<PSB::PSBResource>(it->second);
                if(const auto id = std::dynamic_pointer_cast<PSB::PSBString>(it->second); !r && id && id->value.rfind("#resource#", 0) == 0) {
                    const int index = std::atoi(id->value.c_str() + 10);
                    if(index >= 0 && index < static_cast<int>(file.resources.size())) r = file.resources[index];
                }
                return r;
            };
            t.width = static_cast<int>(value.number("width"));
            t.height = static_cast<int>(value.number("height"));
            const std::string packed = value.text("compress");
            t._packed = packed == "rl" || packed == "RL";
            t.resource = held("pixel");
            t._palette = held("pal");
            return t;
        }

        bool _packed = false;
        std::shared_ptr<PSB::PSBResource> _palette;
    };

} // namespace motion
