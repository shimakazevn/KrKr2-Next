//
// Created by LiDon on 2025/9/15.
//

#include "ResourceManager.h"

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
// The object load() returns. Scripts only read "metadata" from it, while
// converting a whole character file takes long enough to be seen as a hitch
// whenever a character appears. So each top-level member is converted when it
// is first asked for, and all of them when the object is used in any other way.
class LoadedFileObject : public TJS::tTJSCustomObject {
    std::shared_ptr<PSB::PSBFile> _file; // keeps the values alive
    std::shared_ptr<const PSB::PSBDictionary> _values;
    std::vector<std::string> _pending;

    void convert(const std::string &key) {
        const auto it = _values->find(key);
        if(it == _values->end() || !it->second)
            return;
        tTJSVariant value = it->second->toTJSVal();
        tTJSCustomObject::PropSet(TJS_MEMBERENSURE, ttstr{ key }.c_str(),
                                  nullptr, &value, this);
    }
    void convertOne(const tjs_char *name) {
        if(!name || _pending.empty())
            return;
        const auto it = std::find(_pending.begin(), _pending.end(),
                                  ttstr(name).AsStdString());
        if(it == _pending.end())
            return;
        const std::string key = *it;
        _pending.erase(it);
        convert(key);
    }
    void convertAll() {
        std::vector<std::string> keys;
        keys.swap(_pending);
        for(const auto &key : keys)
            convert(key);
    }

public:
    explicit LoadedFileObject(std::shared_ptr<PSB::PSBFile> file) :
        _file(std::move(file)), _values(_file->getObjects()) {
        if(!_values)
            return;
        for(const auto &[k, v] : *_values)
            _pending.push_back(k);
    }

    tjs_error FuncCall(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *hint,
                       tTJSVariant *result, tjs_int count, tTJSVariant **param,
                       iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::FuncCall(flag, name, hint, result, count,
                                          param, objthis);
    }
    tjs_error PropGet(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *hint,
                      tTJSVariant *result, iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::PropGet(flag, name, hint, result, objthis);
    }
    tjs_error PropSet(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *hint,
                      const tTJSVariant *param,
                      iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::PropSet(flag, name, hint, param, objthis);
    }
    bool HasPlainMembers() const override { return false; }
    tjs_error PropSetByVS(tjs_uint32 flag, tTJSVariantString *name,
                          const tTJSVariant *param,
                          iTJSDispatch2 *objthis) override {
        convertOne(static_cast<const tjs_char *>(*name));
        return tTJSCustomObject::PropSetByVS(flag, name, param, objthis);
    }
    tjs_error GetCount(tjs_int *result, const tjs_char *name, tjs_uint32 *hint,
                       iTJSDispatch2 *objthis) override {
        name ? convertOne(name) : convertAll();
        return tTJSCustomObject::GetCount(result, name, hint, objthis);
    }
    tjs_error EnumMembers(tjs_uint32 flag, tTJSVariantClosure *callback,
                          iTJSDispatch2 *objthis) override {
        convertAll();
        return tTJSCustomObject::EnumMembers(flag, callback, objthis);
    }
    tjs_error DeleteMember(tjs_uint32 flag, const tjs_char *name,
                           tjs_uint32 *hint, iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::DeleteMember(flag, name, hint, objthis);
    }
    tjs_error Invalidate(tjs_uint32 flag, const tjs_char *name,
                         tjs_uint32 *hint, iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::Invalidate(flag, name, hint, objthis);
    }
    tjs_error IsValid(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *hint,
                      iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::IsValid(flag, name, hint, objthis);
    }
    tjs_error CreateNew(tjs_uint32 flag, const tjs_char *name,
                        tjs_uint32 *hint, iTJSDispatch2 **result,
                        tjs_int count, tTJSVariant **param,
                        iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::CreateNew(flag, name, hint, result, count,
                                           param, objthis);
    }
    tjs_error Operation(tjs_uint32 flag, const tjs_char *name,
                        tjs_uint32 *hint, tTJSVariant *result,
                        const tTJSVariant *param,
                        iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::Operation(flag, name, hint, result, param,
                                           objthis);
    }
    tjs_error IsInstanceOf(tjs_uint32 flag, const tjs_char *name,
                           tjs_uint32 *hint, const tjs_char *classname,
                           iTJSDispatch2 *objthis) override {
        convertOne(name);
        return tTJSCustomObject::IsInstanceOf(flag, name, hint, classname,
                                              objthis);
    }
};
} // namespace

motion::ResourceManager::ResourceManager(iTJSDispatch2 *kag,
                                         tjs_int cacheSize) {
    LOGGER->info("kag: {}, cacheSize: {}", static_cast<void *>(kag), cacheSize);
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
    std::string s = path.AsLowerCase().AsStdString();
    for(char &c : s) {
        if(c == '\\') c = '/';
    }
    size_t slashPos = s.find_last_of('/');
    size_t basePos = (slashPos == std::string::npos) ? 0 : slashPos + 1;
    if(s.compare(basePos, 6, "dxlow_") == 0) {
        s.erase(basePos, 6);
    } else if(s.compare(basePos, 3, "dx_") == 0) {
        s.erase(basePos, 3);
    }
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
        pushCand(dir + "dx_" + fname);
        pushCand(s);
        pushCand(dir + "dxlow_" + fname);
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
        file = std::make_shared<PSB::PSBFile>();
        file->setSeed(_decryptSeed);
        file->setKeepStructure(true);
        bool loadOk = false;
        try {
            loadOk = file->loadPSBFile(actualPath);
        } catch(const std::exception &e) {
            LOGGER->error("emote load file exception {}: {}", actualPath.AsStdString(), e.what());
            loadOk = false;
        } catch(...) {
            LOGGER->error("emote load file unknown exception {}", actualPath.AsStdString());
            loadOk = false;
        }
        if(!loadOk) {
            LOGGER->error("emote load file: {} (resolved {}) failed", path.AsStdString(), actualPath.AsStdString());
            iTJSDispatch2 *empty = TJSCreateCustomObject();
            tTJSVariant result{ empty, empty };
            empty->Release();
            return result;
        }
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

    iTJSDispatch2 *dic = new LoadedFileObject(file);
    tTJSVariant result{ dic, dic };
    dic->Release();
    return result;
}

void motion::ResourceManager::unload(const ttstr &_path) const {
    const auto canonical = canonicalizeKey(_path);
    std::lock_guard<std::mutex> lock(_mutex);
    if(_instanceRefCounts) {
        auto itRef = _instanceRefCounts->find(canonical);
        if(itRef != _instanceRefCounts->end()) {
            if(--(itRef->second) <= 0) {
                _instanceRefCounts->erase(itRef);
                if(_instancePaths) {
                    _instancePaths->erase(
                        std::remove(_instancePaths->begin(), _instancePaths->end(), canonical),
                        _instancePaths->end());
                }
            }
        }
    }
    auto itGlob = _globalRefCounts.find(canonical);
    if(itGlob != _globalRefCounts.end()) {
        if(--(itGlob->second) <= 0) {
            _globalRefCounts.erase(itGlob);
        }
    }
}

void motion::ResourceManager::clearCache() const {
    std::lock_guard<std::mutex> lock(_mutex);
    if(_instancePaths) {
        _instancePaths->clear();
    }
    if(_instanceRefCounts) {
        _instanceRefCounts->clear();
    }
    _loadedFiles.clear();
    _globalRefCounts.clear();
    _cacheOrder.clear();
    _lastLoadedPath.clear();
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
