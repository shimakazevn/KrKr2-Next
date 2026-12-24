//
// Data of E-mote models that no player changes, kept for the next player.
//
// Scripts start the motion of a character again with every spoken line, often
// in a new player. The textures and timelines are the same each time.
//
#pragma once

#include <algorithm>
#include <list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/EmoteMetadataReader.h"
#include "core/VariantValue.h"
#include "EventIntf.h"
#include "LayerBitmapIntf.h"
#include "psbfile/PSBFile.h"

namespace motion {

    // All calls belong to the engine thread.
    class EmoteSharedData {
    public:
        using Files = std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>>;

        // The texture made of this resource, or null.
        static std::shared_ptr<tTVPBaseBitmap> findAtlas(const std::shared_ptr<PSB::PSBResource> &res) {
            auto &list = atlases();
            list.remove_if([](const Atlas &a) { return a.source.expired(); });
            for(auto it = list.begin(); it != list.end(); ++it) {
                if(it->source.lock() != res) continue;
                list.splice(list.begin(), list, it); // most recently used first
                return it->bitmap;
            }
            return nullptr;
        }

        static void keepAtlas(const std::shared_ptr<PSB::PSBResource> &res,
                              const std::shared_ptr<tTVPBaseBitmap> &bitmap) {
            static Trim *const trim = [] { // never destroyed either
                auto *t = new Trim;
                TVPAddCompactEventHook(t);
                return t;
            }();
            (void)trim;
            auto &list = atlases();
            list.push_front({ res, bitmap });
            // Players hold what they show; this only bounds what waits for reuse.
            size_t bytes = 0;
            for(auto it = list.begin(); it != list.end();) {
                bytes += static_cast<size_t>(it->bitmap->GetWidth()) * it->bitmap->GetHeight() * 4;
                it = bytes > kMaxAtlasBytes && it != list.begin() ? list.erase(it) : std::next(it);
            }
        }

        // of: the file whose metadata a script has given to initPhysics(), if that is known
        static std::shared_ptr<const core::EmoteModelMetadata> metadata(const Files &files, const std::shared_ptr<PSB::PSBFile> &of = nullptr) {
            auto &list = metadatas();
            list.remove_if([](const Metadata &m) {
                return std::any_of(m.files.begin(), m.files.end(),
                                   [](const auto &f) { return f.expired(); });
            });
            for(auto it = list.begin(); it != list.end(); ++it) {
                if(it->of.lock() != of || it->files.size() != files.size() ||
                   !std::equal(files.begin(), files.end(), it->files.begin(),
                               [](const auto &a, const auto &b) { return a.second == b.lock(); }))
                    continue;
                list.splice(list.begin(), list, it);
                return it->data;
            }
            Metadata m;
            m.of = of;
            m.data = std::make_shared<const core::EmoteModelMetadata>(of ? read({ { std::string(), of } }) : read(files));
            bool complete = true;
            for(const auto &f : files) {
                complete = complete && f.second;
                m.files.push_back(f.second);
            }
            auto data = m.data;
            if(complete) {
                list.push_front(std::move(m));
                if(list.size() > kMaxMetadata) list.pop_back();
            }
            return data;
        }

    private:
        // Scripts load the files in this order and give the last metadata to initPhysics().
        static core::EmoteModelMetadata read(const Files &files) {
            for(auto f = files.rbegin(); f != files.rend(); ++f) {
                if(!f->second || !f->second->getStructure()) continue;
                const auto md = f->second->getStructure()->root()["metadata"];
                if(md.type() == core::PsbValue::Dict)
                    return core::EmoteMetadataReader::read(md);
            }
            return {};
        }

        // Memory is short, or the app goes to the background: textures that no player shows go. The file gives them again.
        struct Trim : tTVPCompactEventCallbackIntf {
            void OnCompact(tjs_int level) override {
                if(level >= TVP_COMPACT_LEVEL_DEACTIVATE) atlases().remove_if([](const Atlas &a) { return a.bitmap.use_count() == 1; });
            }
        };
        static constexpr size_t kMaxAtlasBytes = 96u << 20;
        static constexpr size_t kMaxMetadata = 16;

        struct Atlas {
            std::weak_ptr<PSB::PSBResource> source;
            std::shared_ptr<tTVPBaseBitmap> bitmap;
        };
        struct Metadata {
            std::vector<std::weak_ptr<PSB::PSBFile>> files;
            std::weak_ptr<PSB::PSBFile> of;
            std::shared_ptr<const core::EmoteModelMetadata> data;
        };

        // Never destroyed: at exit the graphics context is gone already.
        static std::list<Atlas> &atlases() {
            static auto *list = new std::list<Atlas>;
            return *list;
        }
        static std::list<Metadata> &metadatas() {
            static auto *list = new std::list<Metadata>;
            return *list;
        }
    };

} // namespace motion
