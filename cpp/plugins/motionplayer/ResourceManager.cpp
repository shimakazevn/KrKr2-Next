//
// Created by LiDon on 2025/9/15.
//

#include "ResourceManager.h"
#include "visual/D3DTrace.h" // EffectLog.h
#include "visual/PerfSwitch.h"
#include "PsbScript.h"
#include "MsgIntf.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <vector>
#include "tjsObject.h"
#include "psbfile/PSBFile.h"
#include "StorageIntf.h"

#define LOGGER spdlog::get("plugin")

namespace {
} // namespace

motion::ResourceManager::ResourceManager(iTJSDispatch2 *kag,
                                         tjs_int cacheSize) {
    LOGGER->info("kag: {}, cacheSize: {}", static_cast<void *>(kag), cacheSize);
    _state->window = kag;
    _state->cacheSize = cacheSize;
    if(cacheSize > 0) {
        std::lock_guard<std::mutex> lock(_mutex);
        _cacheLimit = static_cast<size_t>(cacheSize);
        trimCacheLocked();
    }
}

tjs_error motion::ResourceManager::setEmotePSBDecryptSeed(tTJSVariant *,
                                                          tjs_int count,
                                                          tTJSVariant **p,
                                                          iTJSDispatch2 *) {
    if(count != 1 || !p || !p[0] || (*p)->Type() != tvtInteger) {
        return TJS_E_BADPARAMCOUNT;
    }
    _decryptSeed = static_cast<tjs_int>(*p[0]);
    LOGGER->info("setEmotePSBDecryptSeed: {}", _decryptSeed);
    return TJS_S_OK;
}

tjs_error motion::ResourceManager::setEmotePSBDecryptFunc(tTJSVariant *r,
                                                          tjs_int n,
                                                          tTJSVariant **p,
                                                          iTJSDispatch2 *obj) {
    LOGGER->critical("setEmotePSBDecryptFunc no implement!");
    return TJS_S_OK;
}

std::string motion::ResourceManager::canonicalizeKey(const ttstr &_path) {
    ttstr path = _path;
    if(path.StartsWith(TJS_W("lzfs://./"))) {
        path = ttstr(path.c_str() + 9);
    } else if(path.StartsWith(TJS_W("lzfs://"))) {
        path = ttstr(path.c_str() + 7);
    }
    // As in the original (0x10063870) a file goes by the place where it lies, and the files of a manager are searched in the order of
    // these places. So "x.psb", "dx_x.psb" and "dxlow_x.psb" are three files, too.
    if(!path.IsEmpty()) {
        if(const ttstr placed = TVPGetPlacedPath(path); !placed.IsEmpty()) return placed.AsStdString();
    }
    std::string s = path.AsLowerCase().AsStdString();
    for(char &c : s) {
        if(c == '\\') c = '/';
    }
    size_t slashPos = s.find_last_of('/');
    size_t basePos = (slashPos == std::string::npos) ? 0 : slashPos + 1;
    size_t dotPos = s.rfind('.');
    if(dotPos == std::string::npos || dotPos < basePos) {
        s += ".psb";
    }
    return s;
}

static ttstr resolveActualPSBStoragePath(ttstr rawPath) {
    if(rawPath.StartsWith(TJS_W("lzfs://./"))) {
        rawPath = ttstr(rawPath.c_str() + 9);
    } else if(rawPath.StartsWith(TJS_W("lzfs://"))) {
        rawPath = ttstr(rawPath.c_str() + 7);
    }
    std::string s = rawPath.AsStdString();
    if(s.empty()) return rawPath;

    size_t slashPos = s.find_last_of("/\\");
    std::string dir = (slashPos == std::string::npos) ? "" : s.substr(0, slashPos + 1);
    std::string fname = (slashPos == std::string::npos) ? s : s.substr(slashPos + 1);

    std::string fnameLower = fname;
    for(char &c : fnameLower) {
        if(c >= 'A' && c <= 'Z') c += 32;
    }

    auto hasDot = [](const std::string &f) {
        return f.rfind('.') != std::string::npos;
    };

    std::vector<std::string> candidates;
    auto pushCand = [&](const std::string &base) {
        candidates.push_back(base);
        if(!hasDot(base.substr(dir.size()))) {
            candidates.push_back(base + ".psb");
        }
    };

    if(fnameLower.rfind("dx_", 0) == 0 || fnameLower.rfind("dxlow_", 0) == 0) {
        pushCand(s);
    } else {
        pushCand(s); // the file that was asked for, when it is there
        if(PERF_SWITCH("dxnames", 1)) pushCand(dir + "dx_" + fname), pushCand(dir + "dxlow_" + fname); // debug.krkr2.dxnames 0: as the original, no other name
    }

    for(const auto &cand : candidates) {
        ttstr ttCand(cand.c_str());
        if(TVPIsExistentStorage(ttCand)) {
            return ttCand;
        }
    }
    return rawPath;
}

tTJSVariant motion::ResourceManager::load(ttstr path) const {
    if(path.StartsWith(TJS_W("lzfs://./"))) {
        path = ttstr(path.c_str() + 9);
    } else if(path.StartsWith(TJS_W("lzfs://"))) {
        path = ttstr(path.c_str() + 7);
    }
    const auto canonical = canonicalizeKey(path);
    if(D3DTrace::on()) { // EffectLog.h
        const std::string base = canonical.substr(canonical.find_last_of("/\\>") + 1); // EffectLog.h
        ttstr asked = TVPExtractStorageName(path); asked.ToLowerCase(); // EffectLog.h
        D3DTrace::count(std::string("motion file asked for by a name of the kind ") + D3DTrace::prefix(asked) + ", found " + D3DTrace::prefix(ttstr(base))); // EffectLog.h
    } // EffectLog.h
    ++_state->version;

    std::shared_ptr<PSB::PSBFile> file;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        auto it = _loadedFiles.find(canonical);
        if(it != _loadedFiles.end() && it->second) {
            file = it->second;
            _lastLoadedPath = canonical;
            _cacheOrder.erase(std::remove(_cacheOrder.begin(), _cacheOrder.end(), canonical),
                              _cacheOrder.end());
            _cacheOrder.push_back(canonical);
            if(_instancePaths &&
               std::find(_instancePaths->begin(), _instancePaths->end(), canonical) ==
                   _instancePaths->end()) {
                _instancePaths->push_back(canonical);
            }
            if(_instanceRefCounts) {
                (*_instanceRefCounts)[canonical]++;
            }
            _globalRefCounts[canonical]++;
        }
    }

    if(!file) {
        ttstr actualPath = resolveActualPSBStoragePath(path);
        if(!TVPIsExistentStorage(actualPath)) TVPThrowExceptionMessage(TJS_W("Not supported media type \"%1\""), ttstr());
        file = std::make_shared<PSB::PSBFile>();
        file->setSeed(_decryptSeed);
        file->setKeepStructure(true);
        bool loadOk = false;
        try {
            loadOk = file->loadPSBFile(actualPath) && file->getStructure();
        } catch(const std::exception &e) {
            LOGGER->error("emote load file exception {}: {}", actualPath.AsStdString(), e.what());
            loadOk = false;
        } catch(...) {
            LOGGER->error("emote load file unknown exception {}", actualPath.AsStdString());
            loadOk = false;
        }
        if(!loadOk) {
            LOGGER->error("emote load file: {} (resolved {}) failed", path.AsStdString(), actualPath.AsStdString());
            TVPThrowExceptionMessage(TJS_W("invalid psb file '%1'."), path);
        }
        // 0x10063b23, for instance the pictures of a PIMG. The original also wants "spec" to be krkr and "version" to be 3.03; files
        // for its sister of Windows ("win") are read here as well, so those two are only told.
        const auto root = file->getStructure()->root();
        if(root.text("id") != "motion") TVPThrowExceptionMessage(TJS_W("this psb file is not motion file: %1.\n"), path);
        if(const float version = static_cast<float>(root.number("version")); version != 3.03f)
            LOGGER->warn("motion file '{}' version is too {}.", actualPath.AsStdString(), version < 3.03f ? "old" : "new");
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _lastLoadedPath = canonical;
            _loadedFiles[canonical] = file;
            _cacheOrder.erase(std::remove(_cacheOrder.begin(), _cacheOrder.end(), canonical),
                              _cacheOrder.end());
            _cacheOrder.push_back(canonical);
            if(_instancePaths &&
               std::find(_instancePaths->begin(), _instancePaths->end(), canonical) ==
                   _instancePaths->end()) {
                _instancePaths->push_back(canonical);
            }
            if(_instanceRefCounts) {
                (*_instanceRefCounts)[canonical]++;
            }
            _globalRefCounts[canonical]++;
            trimCacheLocked();
        }
    }

    return script::PsbDispatch::wrap(file, file->getStructure()->root());
}

std::string motion::ResourceManager::nameOf(const ttstr &key) const {
    if(key.IsEmpty() || !_instancePaths) return {};
    const auto canonical = canonicalizeKey(key);
    std::lock_guard<std::mutex> lock(_mutex);
    for(const auto &path : *_instancePaths) {
        if(path == canonical || ttstr(TVPGetPlacedPath(ttstr(path.c_str()))).AsLowerCase() == ttstr(canonical.c_str())) return path;
    }
    return {};
}

// 0x10063e70: however often it was loaded
void motion::ResourceManager::unload(const ttstr &_path) const {
    auto canonical = nameOf(_path);
    if(canonical.empty()) {
        TVPThrowExceptionMessage(TJS_W("no such file loaded '%1'"), _path);
    }
    std::lock_guard<std::mutex> lock(_mutex);
    ++_state->version;
    drop(canonical);
}

void motion::ResourceManager::unloadAll() const {
    std::lock_guard<std::mutex> lock(_mutex);
    ++_state->version;
    while(_instancePaths && !_instancePaths->empty()) drop(std::string(_instancePaths->back()));
}

void motion::ResourceManager::drop(const std::string &name) const {
    int times = 1;
    if(const auto it = _instanceRefCounts->find(name); it != _instanceRefCounts->end()) {
        times = it->second;
        _instanceRefCounts->erase(it);
    }
    _instancePaths->erase(std::remove(_instancePaths->begin(), _instancePaths->end(), name), _instancePaths->end());
    const auto all = _globalRefCounts.find(name);
    if(all != _globalRefCounts.end() && (all->second -= times) <= 0) _globalRefCounts.erase(all);
}

// 0x100621e0 only throws the pictures of loadSource() away. The files that nobody uses go here as well.
void motion::ResourceManager::clearCache() const {
    std::lock_guard<std::mutex> lock(_mutex);
    _state->sources.reset();
    for(auto it = _loadedFiles.begin(); it != _loadedFiles.end();) {
        if(_globalRefCounts.count(it->first)) {
            ++it;
            continue;
        }
        _cacheOrder.erase(std::remove(_cacheOrder.begin(), _cacheOrder.end(), it->first), _cacheOrder.end());
        it = _loadedFiles.erase(it);
    }
}

std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>>
motion::ResourceManager::getInstanceFilesSnapshot() const {
    std::lock_guard<std::mutex> lock(_mutex);
    std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>> out;
    if(!_instancePaths) return out;
    out.reserve(_instancePaths->size());
    for(const auto &path : *_instancePaths) {
        auto it = _loadedFiles.find(path);
        if(it != _loadedFiles.end() && it->second) {
            out.emplace_back(path, it->second);
        }
    }
    return out;
}

ttstr motion::ResourceManager::getLastLoadedPath() {
    std::lock_guard<std::mutex> lock(_mutex);
    return ttstr(_lastLoadedPath.c_str());
}

bool motion::ResourceManager::hasLoadedPath(const ttstr &_path) {
    const auto canonical = canonicalizeKey(_path);
    std::lock_guard<std::mutex> lock(_mutex);
    return _loadedFiles.find(canonical) != _loadedFiles.end();
}

int motion::ResourceManager::getDecryptSeed() {
    return _decryptSeed;
}

std::shared_ptr<PSB::PSBFile>
motion::ResourceManager::getLoadedFile(const ttstr &_path) {
    const auto canonical = canonicalizeKey(_path);
    std::lock_guard<std::mutex> lock(_mutex);
    auto it = _loadedFiles.find(canonical);
    if(it == _loadedFiles.end()) {
        return nullptr;
    }
    return it->second;
}

std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>>
motion::ResourceManager::getLoadedFilesSnapshot() {
    std::lock_guard<std::mutex> lock(_mutex);
    std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>> out;
    out.reserve(_cacheOrder.size());
    for(const auto &path : _cacheOrder) {
        auto it = _loadedFiles.find(path);
        if(it != _loadedFiles.end() && it->second) {
            out.emplace_back(path, it->second);
        }
    }
    // newest load last: reverse so the body model (loaded first)
    // renders before the face model
    std::reverse(out.begin(), out.end());
    return out;
}

void motion::ResourceManager::trimCacheLocked() {
    size_t checked = 0;
    size_t maxChecks = _cacheOrder.size();
    while(_cacheLimit > 0 && _loadedFiles.size() > _cacheLimit &&
          !_cacheOrder.empty() && checked < maxChecks) {
        const auto victim = _cacheOrder.front();
        _cacheOrder.pop_front();
        ++checked;
        auto itRef = _globalRefCounts.find(victim);
        if(itRef != _globalRefCounts.end() && itRef->second > 0) {
            _cacheOrder.push_back(victim);
            continue;
        }
        auto it = _loadedFiles.find(victim);
        if(it == _loadedFiles.end()) {
            continue;
        }
        if(_lastLoadedPath == victim) {
            _lastLoadedPath.clear();
        }
        _loadedFiles.erase(it);
    }
}
