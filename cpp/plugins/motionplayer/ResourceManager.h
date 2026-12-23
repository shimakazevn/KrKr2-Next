//
// Created by LiDon on 2025/9/15.
//
#pragma once
#include <algorithm>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tjs.h"

namespace PSB {
    class PSBFile;
}

namespace motion {

    class ResourceManager {
    public:
        explicit ResourceManager() = default;

        explicit ResourceManager(iTJSDispatch2 *kag, tjs_int cacheSize);

        tTJSVariant load(ttstr path) const;
        // Another number whenever a file came or went.
        unsigned version() const { return _state->version; }
        // The name of a loaded file, whose path or name the script gives; empty when there is none.
        std::string nameOf(const ttstr &key) const;
        void unloadAll() const;
        // Numbers for layers, 0x10065530: the next one that nobody has
        tjs_int64 requireLayerId() const {
            while(_state->layerIds.count(_state->nextId)) ++_state->nextId;
            _state->layerIds.insert(_state->nextId);
            return _state->nextId++;
        }
        void releaseLayerId(tjs_int64 id) const { _state->layerIds.erase(static_cast<tjs_uint32>(id)); }
        // What the script gave to the constructor
        iTJSDispatch2 *window() const { return _state->window; }
        tjs_int cacheSize() const { return _state->cacheSize; }
        std::shared_ptr<void> &sources() const { return _state->sources; }
        void unload(const ttstr &path) const;
        void clearCache() const;
        static std::string canonicalizeKey(const ttstr &path);
        static ttstr getLastLoadedPath();
        static bool hasLoadedPath(const ttstr &path);
        static int getDecryptSeed();
        static std::shared_ptr<PSB::PSBFile> getLoadedFile(const ttstr &path);

        // snapshot of PSBs loaded through this ResourceManager instance (in load order)
        std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>>
        getInstanceFilesSnapshot() const;

        // snapshot of every currently loaded PSB in load order
        // (body model first, face model last)
        static std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>>
        getLoadedFilesSnapshot();

        static tjs_error setEmotePSBDecryptSeed(tTJSVariant *r, tjs_int count,
                                                tTJSVariant **p,
                                                iTJSDispatch2 *obj);

        static tjs_error setEmotePSBDecryptFunc(tTJSVariant *r, tjs_int n,
                                                tTJSVariant **p,
                                                iTJSDispatch2 *obj);

    private:
        struct State {
            unsigned version = 1;
            tjs_uint32 nextId = 1;
            std::set<tjs_uint32> layerIds;
            std::set<std::string> failed;
            iTJSDispatch2 *window = nullptr; // lives longer than its resource managers
            tjs_int cacheSize = 0;
            std::shared_ptr<void> sources; // a SourceCache, made when a script asks for it
        };
        std::shared_ptr<State> _state = std::make_shared<State>();
        static void trimCacheLocked();
        void drop(const std::string &name) const;

        std::shared_ptr<std::vector<std::string>> _instancePaths =
            std::make_shared<std::vector<std::string>>();
        std::shared_ptr<std::unordered_map<std::string, int>> _instanceRefCounts =
            std::make_shared<std::unordered_map<std::string, int>>();

        inline static int _decryptSeed;
        inline static size_t _cacheLimit = 32;
        inline static std::mutex _mutex;
        inline static std::deque<std::string> _cacheOrder;
        inline static std::string _lastLoadedPath;
        inline static std::unordered_map<std::string, std::shared_ptr<PSB::PSBFile>>
            _loadedFiles;
        inline static std::unordered_map<std::string, int> _globalRefCounts;
    };
} // namespace motion
