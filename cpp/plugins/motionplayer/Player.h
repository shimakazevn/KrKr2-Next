//
// Created by LiDon on 2025/9/15.
//
#pragma once

#include <vector>
#include <set>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <sstream>
#include <utility>
#include <spdlog/spdlog.h>
#include "ResourceManager.h"
#include "tjs.h"
#include "tjsArray.h"
#include "tjsDictionary.h"
#include "../core/base/StorageIntf.h"
#include "../core/base/ScriptMgnIntf.h"
#include "visual/LayerIntf.h"
#include "visual/LayerBitmapIntf.h"
#include "../psbfile/PSBMedia.h"
#include "../psbfile/resources/ImageMetadata.h"
#include "EmoteGpuCompositor.h"
#include "EmoteMesh.h"
#include "EmoteProfile.h"
#include "EmoteSharedData.h"
#include "EmoteStaticModel.h"
#include "SeparateLayerAdaptor.h"
#include "ncbind.hpp"

#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace motion {

    class ShapeContainsFunc : public tTJSDispatch {
        int _l, _t, _w, _h;
    public:
        ShapeContainsFunc(int l, int t, int w, int h) : _l(l), _t(t), _w(w), _h(h) {}
        tjs_error FuncCall(
            tjs_uint32 flag, const tjs_char *membername, tjs_uint32 *hint,
            tTJSVariant *result, tjs_int numparams, tTJSVariant **param,
            iTJSDispatch2 *objthis) override {
            if(membername) return TJS_E_MEMBERNOTFOUND;
            if(numparams < 2) return TJS_E_BADPARAMCOUNT;
            int x = static_cast<int>(param[0]->AsInteger());
            int y = static_cast<int>(param[1]->AsInteger());
            if(result) {
                *result = (x >= _l && x < _l + _w && y >= _t && y < _t + _h);
            }
            return TJS_S_OK;
        }
    };

    class Player {
        static std::shared_ptr<spdlog::logger> _logger() {
            return spdlog::get("plugin");
        }

    public:
        Player() = default;
        explicit Player(ResourceManager rm) : _resourceManager(std::move(rm)) {}
        ~Player() { cleanupTempLayer(); }

        Player(const Player &) = delete;
        Player &operator=(const Player &) = delete;

        static bool getUseD3D() { return _useD3D; }
        static void setUseD3D(bool v) { _useD3D = v; }
        static bool getEnableD3D() { return _enableD3D; }
        static void setEnableD3D(bool v) { _enableD3D = v; }

        bool getPlaying() const { return _playing; }
        bool getAllplaying() const { return _allplaying; }
        ttstr getStorage() const { return _loadedStorage; }
        void setStorage(const ttstr &v) {
            ttstr val = v;
            if(val.StartsWith(TJS_W("lzfs://./"))) val = ttstr(val.c_str() + 9);
            else if(val.StartsWith(TJS_W("lzfs://"))) val = ttstr(val.c_str() + 7);
            if(_loadedStorage != val) {
                _loadedStorage = val;
                _psbImagesCached = false;
                _composited = false;
                _metadataLoaded = false;
                _isEmoteModel = false;
                _poseDirty = true;
                _animAccumMs = 0.0f;
                _emoteModelFiles.clear();
                _modelMetadata = noMetadata();
                _activeTimelines.clear();
                _varTransitions.clear();
                _effectiveVariables.clear();
                _lastBuiltVariables.clear();
                _poseGeneration = 0;
                _lastDrawnTarget = nullptr;
                _pendingClear = false;
                _compBoundsValid = false;
                resetBlinkState();
                _hasPendingVarUpdate = false;
                _failedFallbackKey.clear();
                _psbImages.clear();
                cleanupTempLayer();
            }
        }
        ttstr getMotion() const {
#ifdef __ANDROID__
            static int motionQueryCount = 0;
            if(++motionQueryCount <= 3 || motionQueryCount % 1000 == 0) {
                __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                    "getMotion -> '%s'", _motion.AsStdString().c_str());
            }
#endif
            return _motion.IsEmpty() ? ttstr(TJS_W("normal")) : _motion;
        }
        void setMotion(const ttstr &v) {
            if(_motion != v) {
                _motion = v;
                _poseDirty = true;
            }
        }
        ttstr getChara() const { return _chara; }
        void setChara(const ttstr &v) { _chara = v; }
        tjs_int getTickCount() const { return _tickCount; }
        void setTickCount(tjs_int v) { _tickCount = v; }
        tjs_int getLastTime() const { return _lastTime; }
        void setLastTime(tjs_int v) { _lastTime = v; }
        tjs_real getSpeed() const { return _speed; }
        void setSpeed(tjs_real v) { _speed = v; }
        tjs_int getCompletionType() const { return _completionType; }
        void setCompletionType(tjs_int v) { _completionType = v; }

        void play(const ttstr &motion, tjs_int all = 0) {
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                "Player::play motion=%s all=%d", motion.AsStdString().c_str(), all);
#endif
            if(auto l = _logger()) l->info("Player::play motion={} all={}", motion.AsStdString(), all);
            _motion = motion;
            _allplaying = (all != 0);
            _playWasCalled = true;
            _stopCommandSent = false;
            _tickCount = 0;
            _lastTime = 0;
            if(_loadedStorage.IsEmpty()) {
                auto inst = _resourceManager.getInstanceFilesSnapshot();
                if(!inst.empty()) {
                    _loadedStorage = ttstr(inst.front().first.c_str());
                }
            }
            ensureMetadataLoaded();
            _psbImagesCached = false;
            _composited = false;
            _poseDirty = true;
            _lastBuiltVariables.clear();
            _poseGeneration = 0;
            _lastDrawnTarget = nullptr;
            _pendingClear = false;
            _psbCacheRetries = 0;
            resetBlinkState();
            _hasPendingVarUpdate = false;
            _failedFallbackKey.clear();
            cleanupTempLayer();
            buildButtonBounds(_loadedStorage);

            auto lower = motion.AsLowerCase();
            auto lowerStd = lower.AsStdString();
            _isTransition = (lowerStd.compare(0, 4, "show") == 0 ||
                             lowerStd.compare(0, 4, "hide") == 0);
            // Steady-state motions don't need to "play" or send STOP.
            // All other motions (transitions, effects, etc.) need to play
            // and eventually send a STOP command so the KAG conductor can advance.
            bool isSteadyState = (lower == TJS_W("normal") || lower == TJS_W("status") || _isEmoteModel);
            _playing = !isSteadyState;
            _stopCommandSent = isSteadyState;
        }
        void stop() {
            _playing = false;
            _allplaying = false;
        }
        void progress(tjs_real delta) {
            _tickCount += static_cast<tjs_int>(delta);
            if(_tickCount > _lastTime) _lastTime = _tickCount;
            if(_playing && !_isEmoteModel && _tickCount >= 100) {
                _playing = false;
                _allplaying = false;
            }
            if(!_isEmoteModel && _modelMetadata->timelines.empty()) return;

            float dtFrames = (delta > 0.0)
                ? static_cast<float>(delta) * (60.0f / 1000.0f) * static_cast<float>(_speed)
                : 0.0f;
            if(dtFrames <= 0.0f) {
                recomputeEffectiveVariables();
                return;
            }

            bool hasActiveMotion = false;
            bool varTransitionStepped = false;
            for(auto &[k, tr] : _varTransitions) {
                if(!tr.active) continue;
                varTransitionStepped = true;
                hasActiveMotion = true;
                tr.elapsedFrames += dtFrames;
                if(tr.durationFrames <= 0.001f || tr.elapsedFrames >= tr.durationFrames) {
                    tr.currentVal = tr.targetVal;
                    tr.active = false;
                } else {
                    float a = tr.elapsedFrames / tr.durationFrames;
                    if(tr.power != 1.0f) a = std::pow(a, tr.power);
                    tr.currentVal = tr.startVal + (tr.targetVal - tr.startVal) * a;
                }
            }

            for(size_t i = 0; i < _activeTimelines.size();) {
                auto &at = _activeTimelines[i];
                const auto *def = findTimelineDef(at.label);
                if(!def) {
                    _activeTimelines.erase(_activeTimelines.begin() + static_cast<ptrdiff_t>(i));
                    _poseDirty = true;
                    continue;
                }
                if(at.blendDuration > 0.001f) {
                    hasActiveMotion = true;
                    at.blendElapsed += dtFrames;
                    if(at.blendElapsed >= at.blendDuration) {
                        at.blendRatio = at.targetBlend;
                        at.blendDuration = 0.0f;
                        if(at.stopAtBlendEnd && at.blendRatio <= 0.001f) {
                            _activeTimelines.erase(_activeTimelines.begin() + static_cast<ptrdiff_t>(i));
                            _poseDirty = true;
                            continue;
                        }
                    } else {
                        float a = at.blendElapsed / at.blendDuration;
                        at.blendRatio = at.startBlend + (at.targetBlend - at.startBlend) * a;
                    }
                }
                if(at.playing) {
                    hasActiveMotion = true;
                    at.currentFrame += dtFrames;
                    if(def->loopEnd > 0.0f) {
                        float loopStart = std::max(0.0f, def->loopBegin);
                        float loopLen = def->loopEnd - loopStart;
                        if(at.currentFrame >= def->loopEnd && loopLen > 0.001f) {
                            at.currentFrame = loopStart + std::fmod(at.currentFrame - loopStart, loopLen);
                        }
                    } else if(def->lastTime >= 0.0f && at.currentFrame >= def->lastTime) {
                        at.currentFrame = def->lastTime;
                        at.playing = false;
                    }
                }
                ++i;
            }

            if(_isEmoteModel) {
                if(_modelMetadata->eyeControl.enabled) {
                    const auto &ec = _modelMetadata->eyeControl;
                    const float span = ec.endFrame - ec.beginFrame;
                    if(span > 0.001f && ec.blinkFrameCount > 0.001f) {
                        // Exact emotedriver.dll sub-stepping (max 1.1 frames per substep, 0x1000b54a)
                        // and AVEPEyeControl state machine (0x1002d7c0..0x1002dce7):
                        // 0: wait interval -> 1 (0x0a): close @ 2.5*dt/blinkFrameCount
                        // -> 2 (0x0b): hold @ blinkFrameCount/5 -> 3 (0x0c): open @ 2.5*dt/blinkFrameCount -> 0.
                        float rem = dtFrames;
                        while(rem > 0.0f) {
                            float step = std::min(1.1f, rem);
                            rem -= step;
                            if(_blinkState == 0) {
                                if(static_cast<int>(_blinkCursor) == static_cast<int>(ec.beginFrame)) {
                                    _blinkWaitFrames -= step;
                                    if(_blinkWaitFrames <= 0.0f) {
                                        _blinkState = 1;
                                    }
                                }
                            } else if(_blinkState == 1) {
                                _blinkCursor += (step * 2.5f / ec.blinkFrameCount) * span;
                                if(_blinkCursor >= ec.endFrame) {
                                    _blinkCursor = ec.endFrame;
                                    _blinkHoldTimer = ec.blinkFrameCount / 5.0f;
                                    _blinkState = 2;
                                }
                            } else if(_blinkState == 2) {
                                _blinkHoldTimer -= step;
                                if(_blinkHoldTimer <= 0.0f) {
                                    float r = nextBlinkRand01();
                                    _blinkWaitFrames = ec.blinkIntervalMin + r * (ec.blinkIntervalMax - ec.blinkIntervalMin);
                                    _blinkState = 3;
                                }
                            } else if(_blinkState == 3) {
                                _blinkCursor -= (step * 2.5f / ec.blinkFrameCount) * span;
                                if(_blinkCursor <= ec.beginFrame) {
                                    _blinkCursor = ec.beginFrame;
                                    _blinkState = 0;
                                }
                            }
                        }
                        if(_blinkState != 0) {
                            hasActiveMotion = true;
                        }
                    }
                }
            }

            recomputeEffectiveVariables();
            if(hasActiveMotion || _hasPendingVarUpdate) {
                _animAccumMs += static_cast<float>(delta);
                const bool isBlinkingNow = (_isEmoteModel && _modelMetadata->eyeControl.enabled && _blinkState != 0);
                const float rebuildIntervalMs = (isBlinkingNow || !_activeTimelines.empty() || varTransitionStepped) ? 15.0f : 33.0f;
                if(_animAccumMs >= rebuildIntervalMs) {
                    bool changed = _hasPendingVarUpdate ||
                                   (_compositedEmoteBitmap == nullptr) ||
                                   (_effectiveVariables.size() != _lastBuiltVariables.size());
                    if(!changed) {
                        const float diffThresh = isBlinkingNow ? 0.005f : 0.02f;
                        for(const auto &kv : _effectiveVariables) {
                            auto it = _lastBuiltVariables.find(kv.first);
                            if(it == _lastBuiltVariables.end() ||
                               std::abs(it->second - kv.second) >= diffThresh) {
                                changed = true;
                                break;
                            }
                        }
                    }
                    if(changed) {
                        _poseDirty = true;
                    }
                    _hasPendingVarUpdate = false;
                    _animAccumMs = 0.0f;
                }
            }
        }
        void clear(iTJSDispatch2 *target, tjs_int color) {
            (void)target;
            _pendingClear = true;
            _pendingClearColor = static_cast<tjs_uint32>(color);
        }

        void draw(iTJSDispatch2 *target) {
            if(!target || target->IsValid(0, nullptr, nullptr, target) != TJS_S_TRUE) return;
            ttstr storage = _loadedStorage;
            if(storage.IsEmpty()) {
                auto inst = _resourceManager.getInstanceFilesSnapshot();
                if(!inst.empty()) {
                    storage = ttstr(inst.front().first.c_str());
                }
            }
            if(storage.IsEmpty() && !_chara.IsEmpty()) {
                auto charaStd = _chara.AsLowerCase().AsStdString();
                auto inst = _resourceManager.getInstanceFilesSnapshot();
                for(auto &[p, f] : inst) {
                    if(p.find(charaStd) != std::string::npos ||
                       charaStd.find(p) != std::string::npos) {
                        storage = ttstr(p.c_str());
                        break;
                    }
                }
            }
#ifdef __ANDROID__
            static int drawCallCount = 0;
            if(++drawCallCount <= 5 || drawCallCount % 300 == 0) {
                __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                    "Player::draw call #%d storage=%s chara=%s motion=%s", drawCallCount,
                    storage.AsStdString().c_str(),
                    _chara.AsStdString().c_str(),
                    _motion.AsStdString().c_str());
            }
#endif
            if(storage.IsEmpty()) return;

            EmoteProfile::Scope profDraw(EmoteProfile::Draw);
            auto logger = _logger();
            try {
                if(!_psbImagesCached) {
                    cachePSBImages(storage, logger);
                }

                if(_compositedEmoteBitmap || !_psbImages.empty()) {
                    drawPSBImages(target, storage, logger);
                } else {
                    drawFallback(target, storage, logger);
                }
            } catch(const std::exception &e) {
                if(logger) logger->error("draw: exception: {}", e.what());
            } catch(...) {
                if(logger) logger->error("draw: unknown exception");
            }
        }

    private:
        struct PSBImageEntry {
            std::string key;
            tTVPBaseBitmap *atlas = nullptr; // E-mote: owned by _nativeAtlases
            ttstr path;
            int left = 0;
            int top = 0;
            int width = 0;
            int height = 0;
            int opacity = 255;
            bool isBackground = false;
            // E-mote static sprite: source rect within the atlas texture
            int sx = 0;
            int sy = 0;
            bool isEmote = false;
            float modelX = 0;
            float modelY = 0;
            float originX = 0;
            float originY = 0;
            float angle = 0.0f;
            bool isMask = false;
            int stencilType = 0;
            bool trimmed = false;
            bool isTrimMask = false;
            int meshDiv = 20;
            int meshBegin = 0; // range of _meshSteps
            int meshCount = 0;
        };

        static std::vector<std::string> splitCompositeStorage(const ttstr &raw) {
            std::string s = raw.AsStdString();
            if(s.rfind("lzfs://./", 0) == 0) s = s.substr(9);
            else if(s.rfind("lzfs://", 0) == 0) s = s.substr(7);

            std::vector<std::string> parts;
            std::stringstream ss(s);
            std::string item;
            while(std::getline(ss, item, ':')) {
                if(item.rfind("lzfs://./", 0) == 0) item = item.substr(9);
                else if(item.rfind("lzfs://", 0) == 0) item = item.substr(7);
                if(!item.empty()) parts.push_back(std::move(item));
            }

            std::string defaultExt;
            if(!parts.empty()) {
                const auto &last = parts.back();
                size_t slash = last.find_last_of("/\\");
                size_t dot = last.rfind('.');
                if(dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
                    defaultExt = last.substr(dot);
                }
            }
            for(auto &p : parts) {
                size_t slash = p.find_last_of("/\\");
                size_t dot = p.rfind('.');
                if(dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
                    if(!defaultExt.empty()) {
                        p += defaultExt;
                    }
                }
            }
            return parts;
        }

        // Phase-1 static E-mote renderer: parses this player's E-mote
        // model PSBs (body + head + hat + face parts), collects the neutral
        bool hasTextureAtlasInFile(PSB::PSBFile *psb) const {
            if(!psb) return false;
            auto rootConst = psb->getObjects();
            if(!rootConst) return false;
            auto srcDict = EmoteStaticModel::getDict(*rootConst, "source");
            if(!srcDict) return false;
            for(const auto &[k, val] : *srcDict) {
                auto ad = std::dynamic_pointer_cast<PSB::PSBDictionary>(val);
                if(!ad) continue;
                auto td = EmoteStaticModel::getDict(*ad, "texture");
                if(td) return true;
            }
            return false;
        }

        void ensureMetadataLoaded() {
            if(_metadataLoaded) return;

            _emoteModelFiles.clear();
            if(!_loadedStorage.IsEmpty()) {
                for(const auto &seg : splitCompositeStorage(_loadedStorage)) {
                    ttstr ttSeg(seg.c_str());
                    auto f = ResourceManager::getLoadedFile(ttSeg);
                    if(!f) {
                        try {
                            _resourceManager.load(ttSeg);
                            f = ResourceManager::getLoadedFile(ttSeg);
                        } catch(...) {}
                    }
                    if(f) {
                        _emoteModelFiles.emplace_back(ResourceManager::canonicalizeKey(ttSeg), f);
                    }
                }
            } else {
                _emoteModelFiles = _resourceManager.getInstanceFilesSnapshot();
            }

            if(_emoteModelFiles.empty()) return;

            bool anyAtlas = false;
            std::shared_ptr<PSB::PSBFile> primaryPsb;
            std::string primaryKey;
            std::shared_ptr<PSB::PSBFile> fallbackPsb;
            std::string fallbackKey;
            for(const auto &[k, f] : _emoteModelFiles) {
                if(!f) continue;
                if(!fallbackPsb) {
                    fallbackPsb = f;
                    fallbackKey = k;
                }
                if(hasTextureAtlasInFile(f.get())) {
                    anyAtlas = true;
                    if(!primaryPsb) {
                        primaryPsb = f;
                        primaryKey = k;
                    }
                }
            }
            if(!primaryPsb) {
                primaryPsb = fallbackPsb;
                primaryKey = fallbackKey;
            }

            _isEmoteModel = anyAtlas && primaryPsb && _emoteModel.parse(primaryPsb.get(), primaryKey);
            _modelMetadata = EmoteSharedData::metadata(_emoteModelFiles);
            _metadataLoaded = true;
            resetBlinkState();
        }

        // CPU fallback used only with the software render manager.
        void drawTrianglesSoftware(tTVPBaseBitmap *dst, const tTVPRect &clip,
                                   const tTVPBaseBitmap *src, const PSBImageEntry &img,
                                   const EmoteTriangles &tris, int opacity) {
            double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
            for(const auto &p : tris.dst) {
                minX = std::min(minX, p.x);
                minY = std::min(minY, p.y);
                maxX = std::max(maxX, p.x);
                maxY = std::max(maxY, p.y);
            }
            const int boxL = std::max<int>(clip.left, static_cast<int>(std::floor(minX)));
            const int boxT = std::max<int>(clip.top, static_cast<int>(std::floor(minY)));
            const int boxR = std::min<int>(clip.right, static_cast<int>(std::ceil(maxX)) + 1);
            const int boxB = std::min<int>(clip.bottom, static_cast<int>(std::ceil(maxY)) + 1);
            const int bw = boxR - boxL, bh = boxB - boxT;
            if(bw <= 0 || bh <= 0) return;

            if(!_meshWarpScratchBmp || static_cast<int>(_meshWarpScratchBmp->GetWidth()) < bw ||
               static_cast<int>(_meshWarpScratchBmp->GetHeight()) < bh) {
                delete _meshWarpScratchBmp;
                _meshWarpScratchBmp = nullptr;
                _meshWarpScratchBmp = new tTVPBaseBitmap(std::max(bw, 160), std::max(bh, 160), 32);
            }
            const tTVPRect scratchRect(0, 0, bw, bh);
            _meshWarpScratchBmp->Fill(scratchRect, 0);

            const int texL = img.sx, texT = img.sy, texR = img.sx + img.width, texB = img.sy + img.height;
            auto fetch = [&](int x, int y) -> uint32_t {
                if(x < texL || x >= texR || y < texT || y >= texB) return 0u;
                return reinterpret_cast<const uint32_t *>(src->GetScanLine(y))[x];
            };
            auto sample = [&](double u, double v) -> uint32_t {
                const double fx = u - 0.5, fy = v - 0.5;
                const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
                const float tx = static_cast<float>(fx - x0), ty = static_cast<float>(fy - y0);
                const uint32_t p[4] = { fetch(x0, y0), fetch(x0 + 1, y0), fetch(x0, y0 + 1), fetch(x0 + 1, y0 + 1) };
                const float w[4] = { (1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty };
                float a = 0.0f, ch[3] = {};
                for(int k = 0; k < 4; ++k) {
                    const float wa = w[k] * static_cast<float>(p[k] >> 24);
                    a += wa;
                    for(int i = 0; i < 3; ++i) ch[i] += wa * static_cast<float>((p[k] >> (i * 8)) & 0xFFu);
                }
                const uint32_t oa = static_cast<uint32_t>(std::min(255.0f, a + 0.5f));
                if(oa == 0u) return 0u;
                uint32_t out = oa << 24;
                for(int i = 0; i < 3; ++i) {
                    out |= static_cast<uint32_t>(std::min(255.0f, ch[i] / a + 0.5f)) << (i * 8);
                }
                return out;
            };

            for(size_t t = 0; t + 2 < tris.dst.size(); t += 3) {
                const tTVPPointD *d = &tris.dst[t], *s = &tris.src[t];
                const double area = (d[1].x - d[0].x) * (d[2].y - d[0].y) - (d[1].y - d[0].y) * (d[2].x - d[0].x);
                if(std::abs(area) < 1e-6) continue;
                const double inv = 1.0 / area;
                const int l = std::max(boxL, static_cast<int>(std::floor(std::min({ d[0].x, d[1].x, d[2].x }))));
                const int r = std::min(boxR - 1, static_cast<int>(std::ceil(std::max({ d[0].x, d[1].x, d[2].x }))));
                const int tp = std::max(boxT, static_cast<int>(std::floor(std::min({ d[0].y, d[1].y, d[2].y }))));
                const int bt = std::min(boxB - 1, static_cast<int>(std::ceil(std::max({ d[0].y, d[1].y, d[2].y }))));
                for(int y = tp; y <= bt; ++y) {
                    auto *row = reinterpret_cast<uint32_t *>(_meshWarpScratchBmp->GetScanLineForWrite(y - boxT));
                    const double cy = y + 0.5;
                    for(int x = l; x <= r; ++x) {
                        const double cx = x + 0.5;
                        const double w0 = ((d[1].x - cx) * (d[2].y - cy) - (d[1].y - cy) * (d[2].x - cx)) * inv;
                        const double w1 = ((d[2].x - cx) * (d[0].y - cy) - (d[2].y - cy) * (d[0].x - cx)) * inv;
                        const double w2 = 1.0 - w0 - w1;
                        if(w0 < -1e-6 || w1 < -1e-6 || w2 < -1e-6) continue;
                        const uint32_t col = sample(w0 * s[0].x + w1 * s[1].x + w2 * s[2].x,
                                                    w0 * s[0].y + w1 * s[1].y + w2 * s[2].y);
                        if(col >> 24) row[x - boxL] = col;
                    }
                }
            }
            dst->Blt(boxL, boxT, _meshWarpScratchBmp, scratchRect, bmAlphaOnAlpha, opacity, true);
        }

        // Off-screen pass for one eye: pupils are drawn into content, multiplied
        // by the sclera's alpha (mask) and then placed on the composite.
        struct EyePass {
            tTVPRect box;  // area on the composite
            tTVPRect clip; // same area at the origin of the eye bitmaps
            double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
            int lastContent = -1;
            bool active = false;
            tTVPBaseBitmap **mask = nullptr;
            tTVPBaseBitmap **content = nullptr;
        };

        static void clearEyeBitmap(tTVPBaseBitmap *&bmp, const tTVPRect &rect) {
            if(!bmp || static_cast<int>(bmp->GetWidth()) < rect.right ||
               static_cast<int>(bmp->GetHeight()) < rect.bottom) {
                const int w = std::max<int>(rect.right, bmp ? bmp->GetWidth() : 96);
                const int h = std::max<int>(rect.bottom, bmp ? bmp->GetHeight() : 96);
                delete bmp;
                bmp = nullptr;
                bmp = new tTVPBaseBitmap(w, h, 32);
            }
            bmp->Fill(rect, 0);
        }

        static void multiplyByMask(tTVPBaseBitmap *content, tTVPBaseBitmap *mask, const tTVPRect &rect) {
            if(EmoteGpuCompositor::available()) {
                EmoteGpuCompositor::multiplyByAlpha(content, rect, mask);
                return;
            }
            for(int y = 0; y < rect.bottom; ++y) {
                auto *cRow = reinterpret_cast<uint32_t *>(content->GetScanLineForWrite(y));
                const auto *mRow = reinterpret_cast<const uint32_t *>(mask->GetScanLine(y));
                for(int x = 0; x < rect.right; ++x) {
                    const uint32_t a = ((cRow[x] >> 24) * (mRow[x] >> 24) + 127u) / 255u;
                    cRow[x] = (a << 24) | (cRow[x] & 0x00FFFFFFu);
                }
            }
        }

        void placeEyeContent(const EyePass &ep, const tTVPRect &compClip) {
            if(EmoteGpuCompositor::available()) {
                EmoteGpuCompositor::copyOver(_compositedEmoteBitmap, compClip, ep.box.left, ep.box.top,
                                             *ep.content, ep.clip);
            } else {
                _compositedEmoteBitmap->Blt(ep.box.left, ep.box.top, *ep.content, ep.clip,
                                            bmAlphaOnAlpha, 255);
            }
        }

        // Makes _compositedEmoteBitmap large enough for the given model-space box.
        // The box only ever grows, so animation does not reallocate every frame.
        // The content is undefined afterwards.
        void ensureCompositeBitmap(float minX, float minY, float maxX, float maxY) {
            if(!_compositedEmoteBitmap || !_compBoundsValid || minX < _compBoxMinX || minY < _compBoxMinY ||
               maxX > _compBoxMaxX || maxY > _compBoxMaxY) {
                constexpr float kPad = 64.0f;
                float l = std::floor(minX) - kPad, t = std::floor(minY) - kPad;
                float r = std::ceil(maxX) + kPad, b = std::ceil(maxY) + kPad;
                if(_compBoundsValid) {
                    l = std::min(l, _compBoxMinX);
                    t = std::min(t, _compBoxMinY);
                    r = std::max(r, _compBoxMaxX);
                    b = std::max(b, _compBoxMaxY);
                }
                _compBoxMinX = l;
                _compBoxMinY = t;
                _compBoxMaxX = r;
                _compBoxMaxY = b;
                _compBoundsValid = true;
                _modelMinX = l;
                _modelMinY = t;
                _modelWidth = r - l;
                _modelHeight = b - t;
                delete _compositedEmoteBitmap;
                _compositedEmoteBitmap = nullptr;
                _compositedEmoteBitmap = new tTVPBaseBitmap(static_cast<tjs_uint>(_modelWidth),
                                                            static_cast<tjs_uint>(_modelHeight), 32);
            }
        }

        // Whether two sprite lists look the same, apart from their geometry.
        static bool sameLook(const std::vector<PSBImageEntry> &a, const std::vector<PSBImageEntry> &b) {
            return a.size() == b.size() &&
                std::equal(a.begin(), a.end(), b.begin(), [](const PSBImageEntry &x, const PSBImageEntry &y) {
                    return x.atlas == y.atlas && x.opacity == y.opacity && x.isMask == y.isMask &&
                        x.stencilType == y.stencilType && x.trimmed == y.trimmed && x.isTrimMask == y.isTrimMask;
                });
        }

        void compositeSprites() {
            if(_psbImages.empty()) {
                // Nothing visible in this pose: do not keep showing the last one.
                if(_compositedEmoteBitmap) {
                    _compositedEmoteBitmap->Fill(tTVPRect(0, 0, _compositedEmoteBitmap->GetWidth(),
                                                          _compositedEmoteBitmap->GetHeight()), 0);
                }
                _compositedImages.clear();
                ++_poseGeneration;
                return;
            }

            const size_t count = _psbImages.size();
            const bool sameSprites = _spriteMeshes.size() == count;
            _spriteMeshes.resize(count);
            EyePass eyes[2]; // 0 = left (stencilType 5), 1 = right (stencilType 6)
            eyes[0].mask = &_eyeMaskBmpL;
            eyes[0].content = &_eyeStencilBmpL;
            eyes[1].mask = &_eyeMaskBmpR;
            eyes[1].content = &_eyeStencilBmpR;

            int trimMask = -1, lastTrimmed = -1;

            // 1. Geometry and exact (post-deformation) bounds.
            double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
            bool changed = !sameSprites || !_compositedEmoteBitmap || !_compBoundsValid ||
                !sameLook(_psbImages, _compositedImages);
            for(size_t i = 0; i < count; ++i) {
                const auto &img = _psbImages[i];
                EmoteMesh &mesh = _spriteMeshes[i];
                EmoteMesh::Input in;
                in.x = img.modelX;
                in.y = img.modelY;
                in.originX = img.originX;
                in.originY = img.originY;
                in.angle = img.angle;
                in.sx = img.sx;
                in.sy = img.sy;
                in.width = img.width;
                in.height = img.height;
                in.meshDiv = img.meshDiv;
                if(mesh.update(in, _meshSteps.data() + img.meshBegin, img.meshCount)) changed = true;
                if(img.isTrimMask) {
                    trimMask = static_cast<int>(i);
                    continue;
                }
                if(img.trimmed) lastTrimmed = static_cast<int>(i);
                const double l = mesh.minX, t = mesh.minY, r = mesh.maxX, b = mesh.maxY;
                minX = std::min(minX, l);
                minY = std::min(minY, t);
                maxX = std::max(maxX, r);
                maxY = std::max(maxY, b);

                EyePass &ep = eyes[img.stencilType == 6 ? 1 : 0];
                if(img.isMask) {
                    ep.minX = std::min(ep.minX, l);
                    ep.minY = std::min(ep.minY, t);
                    ep.maxX = std::max(ep.maxX, r);
                    ep.maxY = std::max(ep.maxY, b);
                } else if(img.stencilType == 5 || img.stencilType == 6) {
                    ep.lastContent = static_cast<int>(i);
                }
            }
            if(!changed) return; // the bitmap already shows this pose
            _compositedImages = _psbImages;
            ensureCompositeBitmap(static_cast<float>(minX), static_cast<float>(minY),
                                  static_cast<float>(maxX), static_cast<float>(maxY));
            const tTVPRect compClip(0, 0, _compositedEmoteBitmap->GetWidth(),
                                    _compositedEmoteBitmap->GetHeight());

            // Neighbours from the same atlas go to the GPU in one draw call.
            tTVPBaseBitmap *batchDst = nullptr, *batchAtlas = nullptr;
            tTVPRect batchClip;
            int batchOpacity = 0;
            auto flush = [&] {
                if(batchDst) {
                    EmoteGpuCompositor::drawPremultiplied(batchDst, batchClip, batchAtlas, _scratchTris, batchOpacity);
                }
                batchDst = nullptr;
                _scratchTris.clear();
            };
            auto drawSprite = [&](size_t i, tTVPBaseBitmap *dst, const tTVPRect &clip, int offX, int offY) {
                const auto &img = _psbImages[i];
                if(img.opacity <= 0 || !img.atlas) return;
                const bool gpu = EmoteGpuCompositor::available();
                if(!gpu || batchDst != dst || batchAtlas != img.atlas || batchOpacity != img.opacity) flush();
                const double ox = _modelMinX + offX, oy = _modelMinY + offY;
                const EmoteTriangles &tris = _spriteMeshes[i].tris;
                const size_t begin = _scratchTris.dst.size();
                _scratchTris.src.insert(_scratchTris.src.end(), tris.src.begin(), tris.src.end());
                _scratchTris.dst.insert(_scratchTris.dst.end(), tris.dst.begin(), tris.dst.end());
                for(size_t k = begin; k < _scratchTris.dst.size(); ++k) {
                    _scratchTris.dst[k].x -= ox;
                    _scratchTris.dst[k].y -= oy;
                }
                if(gpu) {
                    batchDst = dst;
                    batchAtlas = img.atlas;
                    batchClip = clip;
                    batchOpacity = img.opacity;
                } else {
                    drawTrianglesSoftware(dst, clip, img.atlas, img, _scratchTris, img.opacity);
                    _scratchTris.clear();
                }
            };

            // Every change of the bitmap being drawn to starts a new render pass on
            // the GPU, which is expensive on phones. Each bitmap is therefore
            // cleared and completely drawn before going on to the next one.

            // 2. Eyes: mask (sclera alpha), then the pupils cut out by the mask.
            for(auto &ep : eyes) {
                if(ep.lastContent < 0 || ep.maxX <= ep.minX) continue;
                const tTVPRect wanted(static_cast<int>(std::floor(ep.minX - _modelMinX)) - 1,
                                      static_cast<int>(std::floor(ep.minY - _modelMinY)) - 1,
                                      static_cast<int>(std::ceil(ep.maxX - _modelMinX)) + 1,
                                      static_cast<int>(std::ceil(ep.maxY - _modelMinY)) + 1);
                if(!TVPIntersectRect(&ep.box, wanted, compClip)) continue;
                ep.active = true;
                ep.clip = tTVPRect(0, 0, ep.box.get_width(), ep.box.get_height());
                auto drawEyeSprites = [&](tTVPBaseBitmap *dst, bool masks) {
                    for(size_t i = 0; i < count; ++i) {
                        const auto &img = _psbImages[i];
                        if(&eyes[img.stencilType == 6 ? 1 : 0] != &ep || img.isMask != masks) continue;
                        if(!masks && img.stencilType != 5 && img.stencilType != 6) continue;
                        drawSprite(i, dst, ep.clip, ep.box.left, ep.box.top);
                    }
                    flush();
                };
                clearEyeBitmap(*ep.mask, ep.clip);
                drawEyeSprites(*ep.mask, true);
                clearEyeBitmap(*ep.content, ep.clip);
                drawEyeSprites(*ep.content, false);
                multiplyByMask(*ep.content, *ep.mask, ep.clip);
            }

            // The trimming frame hardly ever moves, so its bitmap is kept.
            const bool trim = trimMask >= 0 && lastTrimmed >= 0;
            if(trim) {
                std::vector<double> state{ _modelMinX, _modelMinY, static_cast<double>(compClip.right),
                                           static_cast<double>(compClip.bottom) };
                for(const auto &list : { _spriteMeshes[trimMask].tris.dst, _spriteMeshes[trimMask].tris.src }) {
                    for(const auto &p : list) {
                        state.push_back(p.x);
                        state.push_back(p.y);
                    }
                }
                if(!_trimMaskBmp || state != _trimMaskState) {
                    clearEyeBitmap(_trimMaskBmp, compClip);
                    drawSprite(trimMask, _trimMaskBmp, compClip, 0, 0);
                    flush();
                    _trimMaskState = std::move(state);
                }
            }

            // 3. Everything in Z order; each eye is placed at its topmost stenciled sprite.
            _compositedEmoteBitmap->Fill(compClip, 0);
            for(size_t i = 0; i < count; ++i) {
                const auto &img = _psbImages[i];
                if(img.isTrimMask) continue;
                const EyePass &ep = eyes[img.stencilType == 6 ? 1 : 0];
                const bool stenciled = !img.isMask && (img.stencilType == 5 || img.stencilType == 6);
                if(stenciled && ep.active) {
                    if(static_cast<int>(i) == ep.lastContent) {
                        flush();
                        placeEyeContent(ep, compClip);
                    }
                } else {
                    drawSprite(i, _compositedEmoteBitmap, compClip, 0, 0);
                }
                // What is drawn later (the ornament around a portrait) stays whole.
                if(trim && static_cast<int>(i) == lastTrimmed) {
                    flush();
                    multiplyByMask(_compositedEmoteBitmap, _trimMaskBmp, compClip);
                }
            }
            flush();
            ++_poseGeneration;
        }

        void rebuildEmoteCompositeBitmap() {
            if(!_isEmoteModel || _emoteModelFiles.empty()) return;

            {
                EmoteProfile::Scope prof(EmoteProfile::Collect);
                _emoteModel.collectSprites(_poseSprites, _meshSteps, _emoteModelFiles,
                                           _motion.AsStdString(), _effectiveVariables);
            }
            EmoteProfile::Scope profComposite(EmoteProfile::Composite);

            _psbImages.clear();
            float maxSpriteBottom = 0.0f;

            for(const auto &s : _poseSprites) {
                if(!s.ownerPsb || !s.hasRect) continue;

                auto itNative = _nativeAtlases.find(*s.uniqueKey);
                if(itNative == _nativeAtlases.end()) {
                    auto root = std::const_pointer_cast<PSB::PSBDictionary>(s.ownerPsb->getObjects());
                    if(!root) continue;
                    auto srcDict = EmoteStaticModel::getDict(*root, "source");
                    if(!srcDict) continue;
                    auto atlasDict = EmoteStaticModel::getDict(*srcDict, *s.atlasKey);
                    if(!atlasDict) continue;
                    auto texDict = EmoteStaticModel::getDict(*atlasDict, "texture");
                    if(!texDict) continue;

                    std::shared_ptr<PSB::PSBResource> res =
                        std::dynamic_pointer_cast<PSB::PSBResource>((*texDict)["pixel"]);
                    if(!res) {
                        auto pixelId = EmoteStaticModel::getString(*texDict, "pixel");
                        if(pixelId && pixelId->rfind("#resource#", 0) == 0) {
                            int resIdx = atoi(pixelId->c_str() + 10);
                            if(resIdx >= 0 && resIdx < (int)s.ownerPsb->resources.size()) {
                                res = s.ownerPsb->resources[resIdx];
                            }
                        }
                    }
                    if(!res || res->data.empty()) continue;

                    int tw = (int)EmoteStaticModel::getNumber(*texDict, "width", 0);
                    int th = (int)EmoteStaticModel::getNumber(*texDict, "height", 0);
                    if(tw <= 0 || th <= 0) continue;

                    if(auto shared = EmoteSharedData::findAtlas(res)) {
                        itNative = _nativeAtlases.emplace(*s.uniqueKey, std::move(shared)).first;
                    } else {
                    PSB::PSBCompressType compType = PSB::PSBCompressType::None;
                    if(auto cStr = EmoteStaticModel::getString(*texDict, "compress")) {
                        if(*cStr == "rl") compType = PSB::PSBCompressType::RL;
                    }

                    auto bmp = std::make_shared<tTVPBaseBitmap>(tw, th, 32);
                    bool loaded = false;
                    const bool premultiply = EmoteGpuCompositor::available();
                    auto copyAndSwapRB = [&](const uint8_t *srcPixels) {
                        for(int y = 0; y < th; ++y) {
                            auto *dstRow = reinterpret_cast<uint8_t *>(bmp->GetScanLineForWrite(y));
                            const uint8_t *srcRow = srcPixels + static_cast<size_t>(y) * tw * 4;
                            for(int x = 0; x < tw; ++x) {
                                const uint8_t *px = srcRow + x * 4;
                                const unsigned alpha = px[3];
                                auto channel = [&](uint8_t v) -> uint8_t {
                                    return premultiply ? static_cast<uint8_t>((v * alpha + 127u) / 255u) : v;
                                };
                                dstRow[x * 4 + 0] = channel(px[2]); // Kirikiri B = PSB R
                                dstRow[x * 4 + 1] = channel(px[1]); // Kirikiri G = PSB G
                                dstRow[x * 4 + 2] = channel(px[0]); // Kirikiri R = PSB B
                                dstRow[x * 4 + 3] = px[3];
                            }
                        }
                    };

                    if(compType == PSB::PSBCompressType::RL) {
                        std::vector<uint8_t> decoded(static_cast<size_t>(tw) * th * 4);
                        bool ok = PSB::DecompressRLPixel(res->data, decoded, 4);
                        if(!ok) {
                            for(size_t a : {3, 2, 1}) {
                                if(PSB::DecompressRLPixel(res->data, decoded, a)) {
                                    ok = true;
                                    break;
                                }
                            }
                        }
                        if(ok) {
                            copyAndSwapRB(decoded.data());
                            loaded = true;
                        }
                    } else {
                        if(res->data.size() >= static_cast<size_t>(tw) * th * 4) {
                            copyAndSwapRB(res->data.data());
                            loaded = true;
                        }
                    }

                    if(loaded) {
                        itNative = _nativeAtlases.emplace(*s.uniqueKey, bmp).first;
                        EmoteSharedData::keepAtlas(res, bmp);
                    } else {
                        continue;
                    }
                    }
                }

                PSBImageEntry img;
                img.atlas = itNative->second.get();
                img.sx = (int)s.left;
                img.sy = (int)s.top;
                const tTVPBaseBitmap *atlasBmp = img.atlas;
                img.width = std::min((int)s.width, static_cast<int>(atlasBmp->GetWidth()) - img.sx);
                img.height = std::min((int)s.height, static_cast<int>(atlasBmp->GetHeight()) - img.sy);
                if(img.width <= 0 || img.height <= 0) continue;
                img.modelX = s.destX;
                img.modelY = s.destY;
                img.originX = s.originX;
                img.originY = s.originY;
                img.angle = s.angle;
                img.opacity = std::max(0, std::min(255, (int)(s.opacity * 255.0f)));
                img.isEmote = true;
                img.isMask = s.isMask;
                img.stencilType = s.stencilType;
                img.trimmed = s.trimmed;
                img.isTrimMask = s.isTrimMask;
                img.meshDiv = s.meshDiv;
                img.meshBegin = s.meshBegin;
                img.meshCount = s.meshCount;
                if(!img.isTrimMask) maxSpriteBottom = std::max(maxSpriteBottom, s.destY + (s.height - s.originY));
                _psbImages.push_back(std::move(img));
            }

            _isFullBodyModel = (maxSpriteBottom > 500.0f);

            compositeSprites();
            _lastBuiltVariables = _effectiveVariables;
            _poseDirty = false;
        }

        // Phase-2 animated E-mote renderer: parses this player's E-mote
        // model PSBs (strictly isolated by splitCompositeStorage), extracts metadata,
        // caches native atlases once, and composites sprites via rebuildEmoteCompositeBitmap().
        bool tryCacheEmoteModel(const ttstr &storage,
                                const std::shared_ptr<spdlog::logger> &logger) {
            if(storage.IsEmpty()) return false;
            ensureMetadataLoaded();
            if(!_isEmoteModel) return false;

            recomputeEffectiveVariables();
            rebuildEmoteCompositeBitmap();

            if(logger) {
                logger->info("tryCacheEmoteModel: {} emote sprites for {} (fullBody={}, timelines={})",
                             _psbImages.size(), storage.AsStdString(), _isFullBodyModel,
                             _modelMetadata->timelines.size());
            }
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                "tryCacheEmoteModel: done, %zu sprites for %s (comp=%.0fx%.0f, timelines=%zu)",
                _psbImages.size(), storage.AsStdString().c_str(), _modelWidth, _modelHeight,
                _modelMetadata->timelines.size());
#endif
            return true;
        }

        void cachePSBImages(const ttstr &storage, const std::shared_ptr<spdlog::logger> &logger) {
            _psbImages.clear();

            // --- E-mote character model path (Phase 1 static renderer) ---
            if(tryCacheEmoteModel(storage, logger)) {
                _psbImagesCached = true;
                _psbCacheRetries = 0;
                return;
            }

            auto *media = PSB::GetGlobalPSBMedia();
            if(!media) {
                if(logger) logger->warn("cachePSBImages: PSBMedia is null");
                return;
            }

            auto allLayerPositions = media->getLayerPositions(storage.AsStdString());
            const std::string charaStr = _chara.AsStdString();
            const std::string storageStr = storage.AsStdString();

            size_t matchCount = 0;
            for(const auto &lp : allLayerPositions) {
                if(lp.sceneName == charaStr) ++matchCount;
            }

            if(logger) logger->info("cachePSBImages: {} layer positions for {} (chara={}, total={})",
                matchCount, storageStr, charaStr, allLayerPositions.size());

            if(matchCount > 0 || (allLayerPositions.size() > 0 && charaStr.empty())) {
                std::set<std::string> seenKeys;
                for(const auto &lp : allLayerPositions) {
                    if(!charaStr.empty() && lp.sceneName != charaStr &&
                       lp.sceneName != "body" && lp.sceneName != "main" && lp.sceneName != "chara")
                        continue;
                    if(lp.srcPath.empty() || !lp.visible) continue;
                    if(lp.srcPath.find("_over") != std::string::npos ||
                       lp.srcPath.find("_unselect") != std::string::npos ||
                       lp.srcPath.find("_press") != std::string::npos) continue;

                    std::vector<std::string> keyCandidates = {
                        storageStr + "/" + lp.srcPath,
                        storageStr + "/" + lp.srcPath + "/pixel.png",
                        storageStr + "/" + lp.srcPath + ".png",
                        lp.srcPath
                    };

                    for(const auto &pngKey : keyCandidates) {
                        PSB::PSBMedia::CachedImageInfo info;
                        bool hasInfo = media->getImageInfo(pngKey, info);
                        int w = hasInfo ? info.width : lp.width;
                        int h = hasInfo ? info.height : lp.height;
                        if(w <= 0 || h <= 0) continue;

                        std::string dedupKey = pngKey + "@" +
                            std::to_string(static_cast<int>(lp.left)) + "," +
                            std::to_string(static_cast<int>(lp.top));
                        if(seenKeys.count(dedupKey)) break;
                        seenKeys.insert(dedupKey);

                        ttstr path = ttstr(TJS_W("psb://")) + ttstr(pngKey.c_str());
                        if(!TVPIsExistentStorage(path)) continue;

                        PSBImageEntry img;
                        img.key = pngKey;
                        img.path = path;
                        img.left = _coordX + static_cast<int>(lp.left) - w / 2;
                        img.top = _coordY + static_cast<int>(lp.top) - h / 2;
                        img.width = w;
                        img.height = h;
                        img.opacity = lp.opacity;
                        img.isBackground = (lp.layerName.find("/bg") != std::string::npos ||
                                            lp.srcPath.find("/bg") != std::string::npos);
                        _psbImages.push_back(std::move(img));
                        break;
                    }
                }
            }

            if(_psbImages.empty()) {
                auto entries = media->getImagesByPrefix(storage.AsStdString());
                if(logger) logger->info("cachePSBImages: fallback rawEntries={} for {}",
                    entries.size(), storage.AsStdString());

                for(auto &e : entries) {
                    if(e.info.width <= 0 || e.info.height <= 0) continue;
                    const auto &k = e.key;
                    if(k.find("_over/") != std::string::npos || k.find("_over.") != std::string::npos ||
                       k.find("_unselect/") != std::string::npos || k.find("_unselect.") != std::string::npos ||
                       k.find("_press/") != std::string::npos || k.find("_press.") != std::string::npos) continue;

                    ttstr path = ttstr(TJS_W("psb://")) + ttstr(k.c_str());
                    if(!TVPIsExistentStorage(path)) continue;

                    PSBImageEntry img;
                    img.key = k;
                    img.path = path;
                    img.left = _coordX + e.info.left;
                    img.top = _coordY + e.info.top;
                    img.width = e.info.width;
                    img.height = e.info.height;
                    img.opacity = e.info.opacity > 0 ? e.info.opacity : 255;
                    img.isBackground = (k.find("/bg/") != std::string::npos || k.find("/bg.") != std::string::npos);
                    _psbImages.push_back(std::move(img));
                }
            }

            _psbImagesCached = true;
            _psbCacheRetries = 0;

            std::stable_sort(_psbImages.begin(), _psbImages.end(),
                [](const PSBImageEntry &a, const PSBImageEntry &b) {
                    auto bgPriority = [](const PSBImageEntry &e) -> int {
                        if(!e.isBackground) return 2;
                        if(e.key.find("/title/") != std::string::npos) return 0;
                        return 1;
                    };
                    return bgPriority(a) < bgPriority(b);
                });

            if(logger) {
                logger->info("PSB cache: {} images for {}", _psbImages.size(), storage.AsStdString());
                for(auto &img : _psbImages) {
                    logger->info("  {} @ ({},{}) {}x{} opacity={}",
                                 img.key, img.left, img.top, img.width, img.height, img.opacity);
                }
            }

            if(_buttonBounds.empty()) {
                buildButtonBounds(storage);
            }
        }

        void drawPSBImages(iTJSDispatch2 *target, const ttstr &storage,
                           const std::shared_ptr<spdlog::logger> &logger) {
            if(!_compositedEmoteBitmap && _psbImages.empty()) return;
            iTJSDispatch2 *realLayer = resolveRealLayer(target);
            if(!realLayer || realLayer->IsValid(0, nullptr, nullptr, realLayer) != TJS_S_TRUE) return;
            iTJSDispatch2 *tempParent = realLayer;

            tTJSNI_BaseLayer *baseLayer = nullptr;
            try {
                realLayer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, (iTJSNativeInstance **)&baseLayer);
            } catch(...) {}
            if(!baseLayer || !baseLayer->MainImage) return;
            baseLayer->SetFace(dfAlpha);

            int layerW = baseLayer->MainImage->GetWidth();
            int layerH = baseLayer->MainImage->GetHeight();
            if(layerW <= 0) layerW = 1280;
            if(layerH <= 0) layerH = 720;

            // --- Fast path: Single blit from pre-composited E-mote model ---
            if(_isEmoteModel && _poseDirty) {
                recomputeEffectiveVariables();
                rebuildEmoteCompositeBitmap();
            }
            if(_compositedEmoteBitmap) {
                float renderScale = (_emoteRenderScale > 0.001f) ? _emoteRenderScale : 1.0f;
                float matScaleX = (_hasAffineMatrix && std::abs(_affineA) > 0.001f) ? _affineA : 1.0f;
                float matScaleY = (_hasAffineMatrix && std::abs(_affineD) > 0.001f) ? _affineD : matScaleX;
                float totalScaleX = matScaleX * renderScale;
                float totalScaleY = matScaleY * renderScale;

                const bool isSeparateTarget = (target != realLayer);
                auto feq = [](double a, double b) { return std::abs(a - b) < 1e-4; };
                // Only skip redundant redraws when drawing to a persistent SeparateLayerAdaptor target.
                // Caller-owned Layer targets (e.g. motionWorkLayer) are cleared by fillRect() in TJS
                // before draw() is called, so skipping there flashes an empty frame (violent flickering).
                if(isSeparateTarget &&
                   _lastDrawnTarget == realLayer &&
                   _lastDrawnBitmap == _compositedEmoteBitmap &&
                   _lastDrawnPoseGen == _poseGeneration &&
                   _lastDrawnLayerW == layerW &&
                   _lastDrawnLayerH == layerH &&
                   feq(_lastCoordX, _coordX) &&
                   feq(_lastCoordY, _coordY) &&
                   feq(_lastScale, _emoteRenderScale) &&
                   feq(_lastRot, _emoteRotateRad) &&
                   _lastHasAffine == _hasAffineMatrix &&
                   (!_hasAffineMatrix ||
                    (feq(_lastAffA, _affineA) && feq(_lastAffB, _affineB) &&
                     feq(_lastAffC, _affineC) && feq(_lastAffD, _affineD) &&
                     feq(_lastAffTx, _affineTx) && feq(_lastAffTy, _affineTy)))) {
                    _pendingClear = false;
                    return;
                }

                if(_pendingClear) {
                    tTVPRect clearR(0, 0, baseLayer->MainImage->GetWidth(),
                                    baseLayer->MainImage->GetHeight());
                    baseLayer->MainImage->Fill(clearR, _pendingClearColor);
                    _pendingClear = false;
                }

                tTVPRect clipRect(0, 0, baseLayer->MainImage->GetWidth(), baseLayer->MainImage->GetHeight());
                const tTVPRect &layerClip = baseLayer->GetClip();
                if(layerClip.get_width() > 0 && layerClip.get_height() > 0) {
                    clipRect = layerClip;
                }
                tTVPRect srcRect(0, 0, _compositedEmoteBitmap->GetWidth(), _compositedEmoteBitmap->GetHeight());

                bool hasPlayerRot = std::abs(_emoteRotateRad) > 0.0005f;
                bool hasRotationOrShear = hasPlayerRot || (_hasAffineMatrix &&
                    (std::abs(_affineB) > 0.001f || std::abs(_affineC) > 0.001f));

                double cosR = hasPlayerRot ? std::cos(static_cast<double>(_emoteRotateRad)) : 1.0;
                double sinR = hasPlayerRot ? std::sin(static_cast<double>(_emoteRotateRad)) : 0.0;
                auto mapPt = [&](double lx, double ly) -> tTVPPointD {
                    double slx = static_cast<double>(renderScale) * lx;
                    double sly = static_cast<double>(renderScale) * ly;
                    double rx = slx * cosR - sly * sinR;
                    double ry = slx * sinR + sly * cosR;
                    double sx = _coordX + rx;
                    double sy = _coordY + ry;
                    if(_hasAffineMatrix) {
                        return tTVPPointD{
                            _affineTx + _affineA * sx + _affineC * sy,
                            _affineTy + _affineB * sx + _affineD * sy
                        };
                    }
                    return tTVPPointD{
                        layerW * 0.5 + sx,
                        layerH * 0.62 + sy
                    };
                };
                if(EmoteGpuCompositor::available()) {
                    // One textured quad with sub-pixel placement. Rounding position and
                    // size separately made characters jitter against the background
                    // whenever the camera moved or zoomed.
                    const double l = _modelMinX, t = _modelMinY;
                    const double r = l + _modelWidth, b = t + _modelHeight;
                    const tTVPPointD d[4] = { mapPt(l, t), mapPt(r, t), mapPt(l, b), mapPt(r, b) };
                    const tTVPPointD uv[4] = {
                        { 0.0, 0.0 },
                        { static_cast<double>(srcRect.right), 0.0 },
                        { 0.0, static_cast<double>(srcRect.bottom) },
                        { static_cast<double>(srcRect.right), static_cast<double>(srcRect.bottom) }
                    };
                    EmoteTriangles quad;
                    quad.addQuad(d, uv);
                    const auto mmx = std::minmax({ d[0].x, d[1].x, d[2].x, d[3].x });
                    const auto mmy = std::minmax({ d[0].y, d[1].y, d[2].y, d[3].y });
                    const tTVPRect image(0, 0, baseLayer->MainImage->GetWidth(), baseLayer->MainImage->GetHeight());
                    const double lim = 1e6; // keep the int conversion defined for extreme zooms
                    tTVPRect dirty(static_cast<int>(std::floor(std::max(-lim, mmx.first))),
                                   static_cast<int>(std::floor(std::max(-lim, mmy.first))),
                                   static_cast<int>(std::ceil(std::min(lim, mmx.second))),
                                   static_cast<int>(std::ceil(std::min(lim, mmy.second))));
                    if(TVPIntersectRect(&dirty, dirty, clipRect) && TVPIntersectRect(&dirty, dirty, image)) {
                        EmoteGpuCompositor::blendToLayer(baseLayer->MainImage, dirty,
                                                         _compositedEmoteBitmap, quad, 255);
                        baseLayer->SetImageModified(true);
                        baseLayer->Update(dirty);
                    }
                } else if(hasRotationOrShear) {
                    tTVPPointD pts[3] = {
                        mapPt(_modelMinX, _modelMinY),
                        mapPt(_modelMinX + _modelWidth, _modelMinY),
                        mapPt(_modelMinX, _modelMinY + _modelHeight)
                    };
                    tTVPRect dirty;
                    baseLayer->MainImage->AffineBlt(clipRect, _compositedEmoteBitmap, srcRect, pts,
                                                    bmAlphaOnAlpha, 255, &dirty, true, stFastLinear);
                    if(dirty.left < dirty.right && dirty.top < dirty.bottom) {
                        baseLayer->SetImageModified(true);
                        baseLayer->Update(dirty);
                    }
                } else {
                    double sy = _coordY;
                    int anchorX = _hasAffineMatrix
                        ? static_cast<int>(std::lround(_affineTx + _affineA * _coordX + _affineC * sy))
                        : (layerW / 2 + static_cast<int>(std::lround(_coordX)));
                    int anchorY = _hasAffineMatrix
                        ? static_cast<int>(std::lround(_affineTy + _affineB * _coordX + _affineD * sy))
                        : (static_cast<int>(layerH * 0.62) + static_cast<int>(std::lround(sy)));

                    int destW = std::max(1, static_cast<int>(std::lround(_modelWidth * std::abs(totalScaleX))));
                    int destH = std::max(1, static_cast<int>(std::lround(_modelHeight * std::abs(totalScaleY))));
                    int destL = anchorX + static_cast<int>(std::lround(_modelMinX * totalScaleX));
                    int destT = anchorY + static_cast<int>(std::lround(_modelMinY * totalScaleY));

                    tTVPRect destRect(destL, destT, destL + destW, destT + destH);
                    baseLayer->MainImage->StretchBlt(clipRect, destRect, _compositedEmoteBitmap, srcRect,
                                                     bmAlphaOnAlpha, 255, true, stFastLinear);

                    tTVPRect dirty(std::max(clipRect.left, destRect.left),
                                   std::max(clipRect.top, destRect.top),
                                   std::min(clipRect.right, destRect.right),
                                   std::min(clipRect.bottom, destRect.bottom));
                    if(dirty.left < dirty.right && dirty.top < dirty.bottom) {
                        baseLayer->SetImageModified(true);
                        baseLayer->Update(dirty);
                    }
                }

                if(baseLayer->GetParent() && baseLayer->GetParent()->GetType() == ltBinder) {
                    baseLayer->GetParent()->SetCallOnPaint(true);
                }

                _lastDrawnTarget = realLayer;
                _lastDrawnBitmap = _compositedEmoteBitmap;
                _lastDrawnPoseGen = _poseGeneration;
                _lastDrawnLayerW = layerW;
                _lastDrawnLayerH = layerH;
                _lastCoordX = _coordX;
                _lastCoordY = _coordY;
                _lastScale = _emoteRenderScale;
                _lastRot = _emoteRotateRad;
                _lastHasAffine = _hasAffineMatrix;
                _lastAffA = _affineA;
                _lastAffB = _affineB;
                _lastAffC = _affineC;
                _lastAffD = _affineD;
                _lastAffTx = _affineTx;
                _lastAffTy = _affineTy;
                return;
            }

            if(_pendingClear) {
                tTVPRect clearR(0, 0, baseLayer->MainImage->GetWidth(),
                                baseLayer->MainImage->GetHeight());
                baseLayer->MainImage->Fill(clearR, _pendingClearColor);
                baseLayer->SetImageModified(true);
                baseLayer->Update(clearR);
                _pendingClear = false;
            }

            int anchorX = _hasAffineMatrix ? static_cast<int>(std::lround(_affineTx))
                                           : (layerW / 2 + static_cast<int>(_coordX));
            int anchorY = _hasAffineMatrix ? static_cast<int>(std::lround(_affineTy))
                                           : (static_cast<int>(layerH * 0.62) + static_cast<int>(_coordY));

            float scaleX = (_hasAffineMatrix && std::abs(_affineA) > 0.001f) ? _affineA : 1.0f;
            float scaleY = (_hasAffineMatrix && std::abs(_affineD) > 0.001f) ? _affineD : 1.0f;

            tTVPRect unionDirty;
            bool hasDirty = false;

            for(size_t i = 0; i < _psbImages.size(); i++) {
                const auto &img = _psbImages[i];
                if(img.isEmote) {
                    tTVPBaseBitmap *srcBmp = img.atlas;
                    if(!srcBmp) continue;
                    int iw = static_cast<int>(srcBmp->GetWidth());
                    int ih = static_cast<int>(srcBmp->GetHeight());
                    int opacity = std::min(img.opacity, 255);
                    if(opacity <= 0) continue;

                    int srcX = img.sx;
                    int srcY = img.sy;
                    int srcW = img.width;
                    int srcH = img.height;
                    if(srcX + srcW > iw) srcW = iw - srcX;
                    if(srcY + srcH > ih) srcH = ih - srcY;
                    if(srcW <= 0 || srcH <= 0) continue;

                    int destL = anchorX + static_cast<int>(std::lround((img.modelX - img.originX) * scaleX));
                    int destT = anchorY + static_cast<int>(std::lround((img.modelY - img.originY) * scaleY));

                    tTVPRect srcRect(srcX, srcY, srcX + srcW, srcY + srcH);
                    if(baseLayer) {
                        if(baseLayer->MainImage) {
                            tTVPRect srcrectout = srcRect;
                            tjs_int dx = destL;
                            tjs_int dy = destT;
                            tjs_int dr = dx + srcRect.right - srcRect.left;
                            tjs_int db = dy + srcRect.bottom - srcRect.top;
                            const tTVPRect &clipRect = baseLayer->GetClip();

                            if(dx < clipRect.left) {
                                srcrectout.left += (clipRect.left - dx);
                                dx = clipRect.left;
                            }
                            if(dr > clipRect.right) {
                                srcrectout.right -= (dr - clipRect.right);
                            }
                            if(srcrectout.right > srcrectout.left) {
                                if(dy < clipRect.top) {
                                    srcrectout.top += (clipRect.top - dy);
                                    dy = clipRect.top;
                                }
                                if(db > clipRect.bottom) {
                                    srcrectout.bottom -= (db - clipRect.bottom);
                                }
                                if(srcrectout.bottom > srcrectout.top) {
                                    baseLayer->MainImage->Blt(dx, dy, srcBmp, srcrectout, bmAlphaOnAlpha, opacity, baseLayer->GetHoldAlpha());
                                    tTVPRect ur = srcrectout;
                                    ur.set_offsets(dx, dy);
                                    if(!hasDirty) {
                                        unionDirty = ur;
                                        hasDirty = true;
                                    } else {
                                        unionDirty.left = std::min(unionDirty.left, ur.left);
                                        unionDirty.top = std::min(unionDirty.top, ur.top);
                                        unionDirty.right = std::max(unionDirty.right, ur.right);
                                        unionDirty.bottom = std::max(unionDirty.bottom, ur.bottom);
                                    }
                                }
                            }
                        } else {
                            try {
                                baseLayer->OperateRect(destL, destT, srcBmp, srcRect, omAlpha, opacity);
                            } catch(...) {}
                        }
                    }
                    continue;
                }
                iTJSDispatch2 *temp = img.isEmote
                    ? getOrCreateAtlasLayer(tempParent, img.path)
                    : getOrCreateTempLayer(tempParent);
                if(!temp || temp->IsValid(0, nullptr, nullptr, temp) != TJS_S_TRUE) {
#ifdef __ANDROID__
                    __android_log_print(ANDROID_LOG_WARN, "krkr2-emote",
                        "drawPSBImages: sprite [%zu] temp layer is null/invalid!", i + 1);
#endif
                    continue;
                }

                if(!img.isEmote && _tempLayerPath != img.path) {
                    if(!tryLoadImage(temp, img.path)) continue;
                    _tempLayerPath = img.path;
                }

                tTJSVariant wVar, hVar;
                try {
                    temp->PropGet(0, TJS_W("imageWidth"), nullptr, &wVar, temp);
                    temp->PropGet(0, TJS_W("imageHeight"), nullptr, &hVar, temp);
                } catch(...) {
                    continue;
                }
                int iw = static_cast<int>(wVar.AsInteger());
                int ih = static_cast<int>(hVar.AsInteger());
                if(iw <= 0 || ih <= 0) continue;

                int opacity = std::min(img.opacity, 255);
                if(opacity <= 0) continue;

                int destL = img.left;
                int destT = img.top;
                int srcX = 0;
                int srcY = 0;
                int srcW = iw;
                int srcH = ih;
                if(img.isEmote) {
                    srcX = img.sx;
                    srcY = img.sy;
                    srcW = img.width;
                    srcH = img.height;
                    if(srcX + srcW > iw) srcW = iw - srcX;
                    if(srcY + srcH > ih) srcH = ih - srcY;
                    if(srcW <= 0 || srcH <= 0) continue;
                    destL = anchorX + static_cast<int>(std::lround(img.modelX - img.originX));
                    destT = anchorY + static_cast<int>(std::lround(img.modelY - img.originY));
                }

                tTJSNI_BaseLayer *srcBaseLayer = nullptr;
                temp->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                            (iTJSNativeInstance **)&srcBaseLayer);
                if(srcBaseLayer && srcBaseLayer->MainImage) {
                    tTVPRect srcRect(srcX, srcY, srcX + srcW, srcY + srcH);
                    baseLayer->OperateRect(destL, destT, srcBaseLayer->MainImage, srcRect, omAlpha, opacity);
                } else {
                    tTJSVariant opArgs[9] = {
                        tTJSVariant(static_cast<tjs_int>(destL)),
                        tTJSVariant(static_cast<tjs_int>(destT)),
                        tTJSVariant(temp, temp),
                        tTJSVariant(static_cast<tjs_int>(srcX)),
                        tTJSVariant(static_cast<tjs_int>(srcY)),
                        tTJSVariant(static_cast<tjs_int>(srcW)),
                        tTJSVariant(static_cast<tjs_int>(srcH)),
                        tTJSVariant(static_cast<tjs_int>(2)),  // omAlpha
                        tTJSVariant(static_cast<tjs_int>(opacity)),
                    };
                    tTJSVariant *opArgv[] = { &opArgs[0], &opArgs[1], &opArgs[2],
                                              &opArgs[3], &opArgs[4], &opArgs[5],
                                              &opArgs[6], &opArgs[7], &opArgs[8] };
                    try {
                        realLayer->FuncCall(0, TJS_W("operateRect"), nullptr, nullptr, 9, opArgv, realLayer);
                    } catch(...) {}
                }
            }

            if(hasDirty && baseLayer) {
                baseLayer->SetImageModified(true);
                int imL = baseLayer->GetImageLeft();
                int imT = baseLayer->GetImageTop();
                if(imL != 0 || imT != 0) {
                    unionDirty.add_offsets(imL, imT);
                }
                baseLayer->Update(unionDirty);
            }

            _composited = true;
        }

        void drawFallback(iTJSDispatch2 *target, const ttstr &storage,
                          const std::shared_ptr<spdlog::logger> &logger) {
            std::string fbKey = storage.AsStdString() + "|" + _chara.AsStdString() + "|" + _motion.AsStdString();
            if(_failedFallbackKey == fbKey) return;
            iTJSDispatch2 *realLayer = resolveRealLayer(target);
            if(!realLayer || realLayer->IsValid(0, nullptr, nullptr, realLayer) != TJS_S_TRUE) return;
            if(logger) logger->info("drawFallback: storage={} chara={} motion={}",
                storage.AsStdString(), _chara.AsStdString(), _motion.AsStdString());

            std::vector<ttstr> candidates;
            if(!_chara.IsEmpty() && !_motion.IsEmpty())
                candidates.emplace_back(TJS_W("motion/") + _chara + TJS_W("/") + _motion);
            if(!_chara.IsEmpty()) {
                candidates.emplace_back(TJS_W("motion/") + _chara + TJS_W("/normal"));
                candidates.emplace_back(TJS_W("motion/") + _chara + TJS_W("/show"));
            }
            candidates.emplace_back(TJS_W("source/title/motion/show"));
            candidates.emplace_back(TJS_W("source/title/motion/normal"));
            candidates.emplace_back(TJS_W("source/title/icon/bg/pixel"));

            for(const auto &c : candidates) {
                if(c.IsEmpty()) continue;
                const ttstr path = TJS_W("psb://") + storage + TJS_W("/") + c;
                if(logger) logger->debug("drawFallback: trying {}", path.AsStdString());
                if(tryLoadImage(realLayer, path)) {
                    _failedFallbackKey.clear();
                    if(logger) logger->info("drawFallback: loaded {}", path.AsStdString());
                    return;
                }
            }
            _failedFallbackKey = fbKey;
            if(logger) logger->warn("drawFallback: failed to load any candidate image");
        }

        static iTJSDispatch2 *resolveRealLayer(iTJSDispatch2 *layer) {
            if(!layer || layer->IsValid(0, nullptr, nullptr, layer) != TJS_S_TRUE) return nullptr;
            if(iTJSDispatch2 *resolved = ResolveLayerTreeOwnerBase(layer)) {
                if(resolved != layer && resolved->IsValid(0, nullptr, nullptr, resolved) == TJS_S_TRUE) {
                    return resolved;
                }
            }
            tTJSVariant targetVal;
            try {
                if(TJS_SUCCEEDED(layer->PropGet(0, TJS_W("target"), nullptr, &targetVal, layer)) &&
                   targetVal.Type() == tvtObject && targetVal.AsObjectNoAddRef() != nullptr) {
                    iTJSDispatch2 *t = targetVal.AsObjectNoAddRef();
                    if(t->IsValid(0, nullptr, nullptr, t) == TJS_S_TRUE) {
                        return t;
                    }
                }
            } catch(...) {}
            return layer;
        }

        iTJSDispatch2 *createOffscreenLayer(iTJSDispatch2 *parent) {
            iTJSDispatch2 *realLayer = resolveRealLayer(parent);
            if(!realLayer || realLayer->IsValid(0, nullptr, nullptr, realLayer) != TJS_S_TRUE) return nullptr;

            try {
                iTJSDispatch2 *global = TVPGetScriptDispatch();
                if(!global) return nullptr;

                tTJSVariant layerClassVar;
                global->PropGet(0, TJS_W("Layer"), nullptr, &layerClassVar, global);

                tTJSVariant windowVar;
                if(TJS_FAILED(realLayer->PropGet(0, TJS_W("window"), nullptr, &windowVar, realLayer)) ||
                   windowVar.Type() != tvtObject || windowVar.AsObjectNoAddRef() == nullptr) {
                    if(TJS_FAILED(global->PropGet(0, TJS_W("kag"), nullptr, &windowVar, global)) ||
                       windowVar.Type() != tvtObject || windowVar.AsObjectNoAddRef() == nullptr) {
                        global->Release();
                        return nullptr;
                    }
                }

                tTJSVariant ctorArgs[2] = { windowVar, tTJSVariant(realLayer, realLayer) };
                tTJSVariant *ctorArgv[] = { &ctorArgs[0], &ctorArgs[1] };
                iTJSDispatch2 *newLayer = nullptr;
                auto hr = layerClassVar.AsObjectNoAddRef()->CreateNew(
                    0, nullptr, nullptr, &newLayer, 2, ctorArgv, layerClassVar.AsObjectNoAddRef());
                global->Release();

                if(TJS_FAILED(hr) || !newLayer) return nullptr;

                tTJSVariant falseVar(false);
                newLayer->PropSet(TJS_MEMBERENSURE, TJS_W("visible"), nullptr, &falseVar, newLayer);
                return newLayer;
            } catch(...) {
                return nullptr;
            }
        }

        iTJSDispatch2 *getOrCreateAtlasLayer(iTJSDispatch2 *parent, const ttstr &path) {
            std::string key = path.AsStdString();
            auto it = _atlasLayers.find(key);
            if(it != _atlasLayers.end()) {
                if(it->second && it->second->IsValid(0, nullptr, nullptr, it->second) == TJS_S_TRUE) {
                    return it->second;
                }
                if(it->second) {
                    try { it->second->Release(); } catch(...) {}
                }
                _atlasLayers.erase(it);
            }

#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                "getOrCreateAtlasLayer: creating layer for %s", key.c_str());
#endif
            iTJSDispatch2 *layer = createOffscreenLayer(parent);
            if(!layer) {
#ifdef __ANDROID__
                __android_log_print(ANDROID_LOG_WARN, "krkr2-emote",
                    "getOrCreateAtlasLayer: createOffscreenLayer FAILED for %s", key.c_str());
#endif
                return nullptr;
            }
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                "getOrCreateAtlasLayer: calling tryLoadImage for %s", key.c_str());
#endif
            if(!tryLoadImage(layer, path)) {
#ifdef __ANDROID__
                __android_log_print(ANDROID_LOG_WARN, "krkr2-emote",
                    "getOrCreateAtlasLayer: tryLoadImage FAILED for %s", key.c_str());
#endif
                if(layer->IsValid(0, nullptr, nullptr, layer) == TJS_S_TRUE) {
                    try {
                        layer->FuncCall(0, TJS_W("invalidate"), nullptr, nullptr, 0, nullptr, layer);
                    } catch(...) {}
                }
                layer->Release();
                return nullptr;
            }
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                "getOrCreateAtlasLayer: loaded successfully for %s", key.c_str());
#endif
            _atlasLayers[key] = layer;
            return layer;
        }

        iTJSDispatch2 *getOrCreateTempLayer(iTJSDispatch2 *parent) {
            if(_tempLayer) {
                if(_tempLayer->IsValid(0, nullptr, nullptr, _tempLayer) != TJS_S_TRUE) {
                    try {
                        _tempLayer->Release();
                    } catch(...) {}
                    _tempLayer = nullptr;
                } else {
                    return _tempLayer;
                }
            }
            _tempLayerPath = TJS_W("");
            _tempLayer = createOffscreenLayer(parent);
            return _tempLayer;
        }

        void cleanupNativeAtlases() {
            _nativeAtlases.clear();
            _compositedImages.clear();
            for(auto &img : _psbImages) img.atlas = nullptr;
        }

        void cleanupTempLayer() {
            cleanupNativeAtlases();
            if(_compositedEmoteBitmap) {
                delete _compositedEmoteBitmap;
                _compositedEmoteBitmap = nullptr;
            }
            freeEyeBitmaps();
            if(_meshWarpScratchBmp) {
                delete _meshWarpScratchBmp;
                _meshWarpScratchBmp = nullptr;
            }
            _lastDrawnTarget = nullptr;
            _pendingClear = false;
            _compBoundsValid = false;
            if(_tempLayer) {
                if(_tempLayer->IsValid(0, nullptr, nullptr, _tempLayer) == TJS_S_TRUE) {
                    try {
                        _tempLayer->FuncCall(0, TJS_W("invalidate"), nullptr, nullptr, 0, nullptr, _tempLayer);
                    } catch(...) {}
                }
                _tempLayer->Release();
                _tempLayer = nullptr;
            }
            _tempLayerPath = TJS_W("");

            for(auto &[k, layer] : _atlasLayers) {
                if(!layer) continue;
                if(layer->IsValid(0, nullptr, nullptr, layer) == TJS_S_TRUE) {
                    try {
                        layer->FuncCall(0, TJS_W("invalidate"), nullptr, nullptr, 0, nullptr, layer);
                    } catch(...) {}
                }
                layer->Release();
            }
            _atlasLayers.clear();
        }

    public:
        void skipToSync() {}
        void setDrawAffineTranslateMatrix(tjs_real a, tjs_real b, tjs_real c, tjs_real d,
                                          tjs_real tx, tjs_real ty) {
            _affineA = static_cast<float>(a);
            _affineB = static_cast<float>(b);
            _affineC = static_cast<float>(c);
            _affineD = static_cast<float>(d);
            _affineTx = static_cast<float>(tx);
            _affineTy = static_cast<float>(ty);
            _hasAffineMatrix = true;
        }
        void setCoord(tjs_real x, tjs_real y) {
            _coordX = x;
            _coordY = y;
        }
        void setScale(float scale) {
            if(scale > 0.001f) {
                _emoteRenderScale = scale;
            }
        }
        void setRotate(float rad) {
            _emoteRotateRad = rad;
        }

        bool contains(tjs_int x, tjs_int y) const {
            // When called via getLayerGetter → motion.contains, check specific button
            if(!_pendingButtonName.empty()) {
                std::string btn = _pendingButtonName;
                _pendingButtonName.clear();
                auto it = _buttonBounds.find(btn);
                if(it == _buttonBounds.end()) return false;
                const auto &b = it->second;
                return x >= b.left && x < b.left + b.width &&
                       y >= b.top && y < b.top + b.height;
            }
            // Layer-level hit test (from onHitTest): true if within layer bounds
            return true;
        }

        bool containsForButton(const ttstr &buttonName, tjs_int x, tjs_int y) const {
            auto it = _buttonBounds.find(buttonName.AsStdString());
            if(it == _buttonBounds.end()) return false;
            const auto &b = it->second;
            return x >= b.left && x < b.left + b.width &&
                   y >= b.top && y < b.top + b.height;
        }

        iTJSDispatch2 *getCommandList() {
            iTJSDispatch2 *arr = TJSCreateArrayObject();
            if(_playWasCalled && !_playing && !_stopCommandSent) {
                _stopCommandSent = true;
                iTJSDispatch2 *cmd = TJSCreateDictionaryObject();
                if(cmd) {
                    tTJSVariant typeVal(TJS_W("stop"));
                    cmd->PropSet(TJS_MEMBERENSURE, TJS_W("type"), nullptr, &typeVal, cmd);
                    tTJSVariant nameVal(_motion);
                    cmd->PropSet(TJS_MEMBERENSURE, TJS_W("name"), nullptr, &nameVal, cmd);
                    tTJSVariant cmdVar(cmd, cmd);
                    arr->PropSetByNum(TJS_MEMBERENSURE, 0, &cmdVar, arr);
                    cmd->Release();
                    if(auto l = _logger()) l->info("Player::getCommandList → STOP motion={}", _motion.AsStdString());
                }
                _isTransition = false;
            }
            return arr;
        }

        iTJSDispatch2 *createLayerGetter(iTJSDispatch2 *self, const ttstr &name) const {
            // Track the button being queried so contains() can do per-button hit testing
            _pendingButtonName = name.AsStdString();

            iTJSDispatch2 *obj = TJSCreateDictionaryObject();
            if(!obj) return nullptr;

            auto set = [&](const tjs_char *n, const tTJSVariant &value) {
                obj->PropSet(TJS_MEMBERENSURE, n, nullptr,
                             const_cast<tTJSVariant *>(&value), obj);
            };

            int left = 0, top = 0, width = 1, height = 1;
            auto it = _buttonBounds.find(name.AsStdString());
            if(it != _buttonBounds.end()) {
                left = it->second.left;
                top = it->second.top;
                width = it->second.width;
                height = it->second.height;
            }

            set(TJS_W("visible"), tTJSVariant(true));
            set(TJS_W("originX"), tTJSVariant(static_cast<tjs_real>(0)));
            set(TJS_W("originY"), tTJSVariant(static_cast<tjs_real>(0)));
            set(TJS_W("left"), tTJSVariant(static_cast<tjs_real>(left)));
            set(TJS_W("top"), tTJSVariant(static_cast<tjs_real>(top)));
            set(TJS_W("x"), tTJSVariant(static_cast<tjs_real>(left)));
            set(TJS_W("y"), tTJSVariant(static_cast<tjs_real>(top)));
            set(TJS_W("flipX"), tTJSVariant(false));
            set(TJS_W("flipY"), tTJSVariant(false));
            set(TJS_W("zoomX"), tTJSVariant(static_cast<tjs_real>(1)));
            set(TJS_W("zoomY"), tTJSVariant(static_cast<tjs_real>(1)));
            set(TJS_W("slantX"), tTJSVariant(static_cast<tjs_real>(0)));
            set(TJS_W("slantY"), tTJSVariant(static_cast<tjs_real>(0)));
            set(TJS_W("angleDeg"), tTJSVariant(static_cast<tjs_real>(0)));
            set(TJS_W("opacity"), tTJSVariant(static_cast<tjs_int>(255)));

            if(self) {
                tTJSVariant selfValue(self);
                set(TJS_W("motion"), selfValue);
            } else {
                set(TJS_W("motion"), tTJSVariant());
            }

            iTJSDispatch2 *shape = TJSCreateDictionaryObject();
            if(shape) {
                auto setShape = [&](const tjs_char *n, const tTJSVariant &value) {
                    shape->PropSet(TJS_MEMBERENSURE, n, nullptr,
                                   const_cast<tTJSVariant *>(&value), shape);
                };
                setShape(TJS_W("type"), tTJSVariant(static_cast<tjs_int>(2)));
                setShape(TJS_W("x"), tTJSVariant(static_cast<tjs_real>(left)));
                setShape(TJS_W("y"), tTJSVariant(static_cast<tjs_real>(top)));
                setShape(TJS_W("l"), tTJSVariant(static_cast<tjs_real>(left)));
                setShape(TJS_W("t"), tTJSVariant(static_cast<tjs_real>(top)));
                setShape(TJS_W("w"), tTJSVariant(static_cast<tjs_real>(width)));
                setShape(TJS_W("h"), tTJSVariant(static_cast<tjs_real>(height)));

                auto *containsFunc = new ShapeContainsFunc(left, top, width, height);
                tTJSVariant containsVar(containsFunc, containsFunc);
                shape->PropSet(TJS_MEMBERENSURE, TJS_W("contains"), nullptr,
                               &containsVar, shape);
                containsFunc->Release();

                tTJSVariant shapeValue(shape);
                set(TJS_W("shape"), shapeValue);
                shape->Release();
            } else {
                set(TJS_W("shape"), tTJSVariant());
            }

            return obj;
        }

        // As emotedriver does it: a selector (arm_type) jumps to the new part and
        // lets the parts cross-fade for the given time; the mouth jumps; all
        // others move there, following the easing.
        void setVariable(const ttstr &name, const tTJSVariant &value,
                         tjs_real timeFrames = 0.0, tjs_real easing = 0.0) {
            std::string key = name.AsStdString();
            if(value.Type() == tvtInteger || value.Type() == tvtReal) {
                ensureMetadataLoaded();
                for(const auto &sel : _modelMetadata->selectors) {
                    if(sel.label == key) {
                        select(sel, static_cast<int>(value.AsReal()), timeFrames, easing);
                        return;
                    }
                }
                const auto &mouths = _modelMetadata->mouthLabels;
                if(std::find(mouths.begin(), mouths.end(), key) != mouths.end()) timeFrames = 0.0;
            }
            _variables[key] = value;

            if(value.Type() == tvtInteger || value.Type() == tvtReal) {
                float fval = static_cast<float>(value.AsReal());
                float cur = 0.0f;
                auto itEff = _effectiveVariables.find(key);
                if(itEff != _effectiveVariables.end()) cur = itEff->second;
                startTransition(key, cur, fval, timeFrames, easing);
            }
            recomputeEffectiveVariables();
            if(!_compositedEmoteBitmap) {
                _poseDirty = true;
            } else if(key == "face_talk" || timeFrames > 0.001) {
                _hasPendingVarUpdate = true;
            } else {
                _poseDirty = true;
                _hasPendingVarUpdate = false;
            }
        }

        tTJSVariant getVariable(const ttstr &name) const {
            std::string key = name.AsStdString();
            auto itTr = _varTransitions.find(key);
            if(itTr != _varTransitions.end()) {
                return tTJSVariant(static_cast<tjs_real>(itTr->second.currentVal));
            }
            auto it = _variables.find(key);
            if(it != _variables.end()) return it->second;
            return tTJSVariant(static_cast<tjs_real>(0.0));
        }

        tTJSVariant getVariableKeys() {
            ensureMetadataLoaded();
            iTJSDispatch2 *arr = TJSCreateArrayObject();
            tjs_int idx = 0;
            for(const auto &k : _modelMetadata->variableKeys) {
                tTJSVariant v(ttstr(k.c_str()));
                arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &v, arr);
            }
            tTJSVariant res(arr, arr);
            arr->Release();
            return res;
        }

        tTJSVariant getVariableFrameList(const ttstr &varName) {
            ensureMetadataLoaded();
            iTJSDispatch2 *arr = TJSCreateArrayObject();
            auto it = _modelMetadata->variableFrames.find(varName.AsStdString());
            if(it != _modelMetadata->variableFrames.end()) {
                tjs_int idx = 0;
                for(const auto &item : it->second) {
                    iTJSDispatch2 *dict = TJSCreateDictionaryObject();
                    if(dict) {
                        tTJSVariant lblV(ttstr(item.label.c_str()));
                        tTJSVariant frmV(static_cast<tjs_real>(item.frame));
                        dict->PropSet(TJS_MEMBERENSURE, TJS_W("label"), nullptr, &lblV, dict);
                        dict->PropSet(TJS_MEMBERENSURE, TJS_W("frame"), nullptr, &frmV, dict);
                        tTJSVariant dVar(dict, dict);
                        arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &dVar, arr);
                        dict->Release();
                    }
                }
            }
            tTJSVariant res(arr, arr);
            arr->Release();
            return res;
        }

        tTJSVariant getMainTimelineLabelList() {
            ensureMetadataLoaded();
            iTJSDispatch2 *arr = TJSCreateArrayObject();
            tjs_int idx = 0;
            for(const auto &tl : _modelMetadata->timelines) {
                if(!tl.isDiff) {
                    tTJSVariant v(ttstr(tl.label.c_str()));
                    arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &v, arr);
                }
            }
            tTJSVariant res(arr, arr);
            arr->Release();
            return res;
        }

        tTJSVariant getDiffTimelineLabelList() {
            ensureMetadataLoaded();
            iTJSDispatch2 *arr = TJSCreateArrayObject();
            tjs_int idx = 0;
            for(const auto &tl : _modelMetadata->timelines) {
                if(tl.isDiff) {
                    tTJSVariant v(ttstr(tl.label.c_str()));
                    arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &v, arr);
                }
            }
            tTJSVariant res(arr, arr);
            arr->Release();
            return res;
        }

        tTJSVariant getLoopTimelineLabelList() {
            ensureMetadataLoaded();
            iTJSDispatch2 *arr = TJSCreateArrayObject();
            tjs_int idx = 0;
            for(const auto &tl : _modelMetadata->timelines) {
                if(tl.loopEnd > 0.0f) {
                    tTJSVariant v(ttstr(tl.label.c_str()));
                    arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &v, arr);
                }
            }
            tTJSVariant res(arr, arr);
            arr->Release();
            return res;
        }

        tTJSVariant getTimelineList() {
            ensureMetadataLoaded();
            iTJSDispatch2 *arr = TJSCreateArrayObject();
            tjs_int idx = 0;
            for(const auto &tl : _modelMetadata->timelines) {
                tTJSVariant v(ttstr(tl.label.c_str()));
                arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &v, arr);
            }
            tTJSVariant res(arr, arr);
            arr->Release();
            return res;
        }

        // The pose and everything that moves it. Scripts carry it over to a new
        // player of the same character: for the other page with each line, and
        // when the zoom needs textures of another size.
        std::string serializeState() const {
            std::string out;
            const auto number = [&](float v) { out.append(reinterpret_cast<const char *>(&v), sizeof v); };
            const auto count = [&](size_t v) { number(static_cast<float>(v)); };
            const auto text = [&](const std::string &v) {
                count(v.size());
                out += v;
            };
            count(kStateVersion);
            size_t numeric = 0;
            for(const auto &[k, v] : _variables) numeric += v.Type() == tvtInteger || v.Type() == tvtReal;
            count(numeric);
            for(const auto &[k, v] : _variables) {
                if(v.Type() != tvtInteger && v.Type() != tvtReal) continue;
                text(k);
                number(static_cast<float>(v.AsReal()));
            }
            count(_varTransitions.size());
            for(const auto &[k, tr] : _varTransitions) {
                text(k);
                for(float v : { tr.currentVal, tr.startVal, tr.targetVal, tr.durationFrames,
                                tr.elapsedFrames, tr.active ? 1.0f : 0.0f, tr.power }) number(v);
            }
            count(_activeTimelines.size());
            for(const auto &at : _activeTimelines) {
                text(at.label);
                for(float v : { static_cast<float>(at.flags), at.currentFrame, at.blendRatio, at.startBlend,
                                at.targetBlend, at.blendDuration, at.blendElapsed,
                                at.playing ? 1.0f : 0.0f, at.stopAtBlendEnd ? 1.0f : 0.0f }) number(v);
            }
            for(float v : { static_cast<float>(_blinkState), _blinkCursor, _blinkWaitFrames, _blinkHoldTimer }) number(v);
            return out;
        }

        void unserializeState(const char *data, size_t size) {
            size_t pos = 0;
            bool ok = true;
            const auto number = [&]() -> float {
                float v = 0.0f;
                if(!ok || size - pos < sizeof v) {
                    ok = false;
                    return 0.0f;
                }
                std::memcpy(&v, data + pos, sizeof v);
                pos += sizeof v;
                return v;
            };
            const auto count = [&]() -> size_t {
                const float v = number();
                if(!(v >= 0.0f && v <= static_cast<float>(size))) ok = false; // each item takes some bytes
                return ok ? static_cast<size_t>(v) : 0;
            };
            const auto text = [&]() -> std::string {
                const size_t n = count();
                if(!ok || size - pos < n) {
                    ok = false;
                    return {};
                }
                pos += n;
                return std::string(data + pos - n, n);
            };
            if(count() != kStateVersion || !ok) return;
            decltype(_variables) variables;
            decltype(_varTransitions) transitions;
            decltype(_activeTimelines) timelines;
            for(size_t n = count(); ok && n > 0; --n) {
                const auto key = text();
                variables[key] = tTJSVariant(static_cast<tjs_real>(number()));
            }
            for(size_t n = count(); ok && n > 0; --n) {
                const auto key = text();
                VariableTransition tr{};
                tr.currentVal = number();
                tr.startVal = number();
                tr.targetVal = number();
                tr.durationFrames = number();
                tr.elapsedFrames = number();
                tr.active = number() != 0.0f;
                tr.power = number();
                transitions[key] = tr;
            }
            for(size_t n = count(); ok && n > 0; --n) {
                ActiveTimeline at;
                at.label = text();
                at.flags = static_cast<int>(number());
                at.currentFrame = number();
                at.blendRatio = number();
                at.startBlend = number();
                at.targetBlend = number();
                at.blendDuration = number();
                at.blendElapsed = number();
                at.playing = number() != 0.0f;
                at.stopAtBlendEnd = number() != 0.0f;
                timelines.push_back(std::move(at));
            }
            const float blink[4] = { number(), number(), number(), number() };
            if(!ok) return;
            _variables = std::move(variables);
            _varTransitions = std::move(transitions);
            _activeTimelines = std::move(timelines);
            _blinkState = static_cast<int>(blink[0]);
            _blinkCursor = blink[1];
            _blinkWaitFrames = blink[2];
            _blinkHoldTimer = blink[3];
            recomputeEffectiveVariables();
            _hasPendingVarUpdate = false;
            _poseDirty = true;
        }

        void playTimeline(const ttstr &label, tjs_int flags = 0) {
            ensureMetadataLoaded();
            std::string lbl = label.AsStdString();
            if(lbl.empty() || !findTimelineDef(lbl)) return;

            for(auto &at : _activeTimelines) {
                if(at.label == lbl) {
                    at.flags = static_cast<int>(flags);
                    at.currentFrame = 0.0f;
                    at.blendRatio = 1.0f;
                    at.startBlend = 1.0f;
                    at.targetBlend = 1.0f;
                    at.blendDuration = 0.0f;
                    at.blendElapsed = 0.0f;
                    at.playing = true;
                    at.stopAtBlendEnd = false;
                    recomputeEffectiveVariables();
                    _poseDirty = true;
                    return;
                }
            }
            ActiveTimeline at;
            at.label = std::move(lbl);
            at.flags = static_cast<int>(flags);
            _activeTimelines.push_back(std::move(at));
            recomputeEffectiveVariables();
            _poseDirty = true;
        }

        void stopTimeline(const ttstr &label = ttstr()) {
            std::string lbl = label.AsStdString();
            if(lbl.empty()) {
                _activeTimelines.clear();
            } else {
                _activeTimelines.erase(
                    std::remove_if(_activeTimelines.begin(), _activeTimelines.end(),
                                   [&](const ActiveTimeline &at) { return at.label == lbl; }),
                    _activeTimelines.end());
            }
            recomputeEffectiveVariables();
            _poseDirty = true;
        }

        void fadeOutTimeline(const ttstr &label, tjs_real timeFrames = 0.0, tjs_real /*easing*/ = 0.0) {
            std::string lbl = label.AsStdString();
            if(timeFrames <= 0.001) {
                stopTimeline(label);
                return;
            }
            for(auto &at : _activeTimelines) {
                if(at.label == lbl) {
                    at.startBlend = at.blendRatio;
                    at.targetBlend = 0.0f;
                    at.blendDuration = static_cast<float>(timeFrames);
                    at.blendElapsed = 0.0f;
                    at.stopAtBlendEnd = true;
                    return;
                }
            }
        }

        void setTimelineBlendRatio(const ttstr &label, tjs_real ratio,
                                   tjs_real timeFrames = 0.0, tjs_real /*easing*/ = 0.0) {
            std::string lbl = label.AsStdString();
            float r = std::max(0.0f, std::min(1.0f, static_cast<float>(ratio)));
            for(auto &at : _activeTimelines) {
                if(at.label == lbl) {
                    if(timeFrames <= 0.001) {
                        at.blendRatio = r;
                        at.startBlend = r;
                        at.targetBlend = r;
                        at.blendDuration = 0.0f;
                        at.stopAtBlendEnd = false;
                        recomputeEffectiveVariables();
                        _poseDirty = true;
                    } else {
                        at.startBlend = at.blendRatio;
                        at.targetBlend = r;
                        at.blendDuration = static_cast<float>(timeFrames);
                        at.blendElapsed = 0.0f;
                        at.stopAtBlendEnd = false;
                    }
                    return;
                }
            }
        }

        tjs_real getTimelineBlendRatio(const ttstr &label) const {
            std::string lbl = label.AsStdString();
            for(const auto &at : _activeTimelines) {
                if(at.label == lbl) return static_cast<tjs_real>(at.blendRatio);
            }
            return 0.0;
        }

        bool isTimelinePlaying(const ttstr &label = ttstr()) const {
            std::string lbl = label.AsStdString();
            if(lbl.empty()) {
                for(const auto &at : _activeTimelines) {
                    if(at.playing || at.blendDuration > 0.001f) return true;
                }
                for(const auto &[k, tr] : _varTransitions) {
                    if(tr.active) return true;
                }
                return false;
            }
            for(const auto &at : _activeTimelines) {
                if(at.label == lbl && (at.playing || at.blendDuration > 0.001f)) return true;
            }
            return false;
        }

        bool getLoopTimeline(const ttstr &label) {
            ensureMetadataLoaded();
            const auto *def = findTimelineDef(label.AsStdString());
            return def && def->loopEnd > 0.0f;
        }

        bool getAnimating() const {
            return isTimelinePlaying(ttstr());
        }

        tTJSVariant getPlayingTimelineInfoList() const {
            iTJSDispatch2 *arr = TJSCreateArrayObject();
            tjs_int idx = 0;
            for(const auto &at : _activeTimelines) {
                if(!at.playing && at.blendDuration <= 0.001f) continue;
                iTJSDispatch2 *dict = TJSCreateDictionaryObject();
                if(dict) {
                    tTJSVariant lblV(ttstr(at.label.c_str()));
                    tTJSVariant brV(static_cast<tjs_real>(at.blendRatio));
                    tTJSVariant flV(static_cast<tjs_int>(at.flags));
                    dict->PropSet(TJS_MEMBERENSURE, TJS_W("label"), nullptr, &lblV, dict);
                    dict->PropSet(TJS_MEMBERENSURE, TJS_W("blendRatio"), nullptr, &brV, dict);
                    dict->PropSet(TJS_MEMBERENSURE, TJS_W("flags"), nullptr, &flV, dict);
                    tTJSVariant dVar(dict, dict);
                    arr->PropSetByNum(TJS_MEMBERENSURE, idx++, &dVar, arr);
                    dict->Release();
                }
            }
            tTJSVariant res(arr, arr);
            arr->Release();
            return res;
        }

        void skip() {
            for(auto &[k, tr] : _varTransitions) {
                tr.currentVal = tr.targetVal;
                tr.active = false;
            }
            for(size_t i = 0; i < _activeTimelines.size();) {
                auto &at = _activeTimelines[i];
                const auto *def = findTimelineDef(at.label);
                if(!def) {
                    _activeTimelines.erase(_activeTimelines.begin() + static_cast<ptrdiff_t>(i));
                    continue;
                }
                if(at.stopAtBlendEnd) {
                    _activeTimelines.erase(_activeTimelines.begin() + static_cast<ptrdiff_t>(i));
                    continue;
                }
                if(at.blendDuration > 0.001f) {
                    at.blendRatio = at.targetBlend;
                    at.blendDuration = 0.0f;
                }
                if(def->loopEnd <= 0.0f && def->lastTime >= 0.0f) {
                    at.currentFrame = def->lastTime;
                    at.playing = false;
                }
                ++i;
            }
            recomputeEffectiveVariables();
            _poseDirty = true;
        }

        void buildButtonBounds(const ttstr &storage) {
            _buttonBounds.clear();
            if(_psbImages.empty()) return;
            auto logger = _logger();

            // Method 1: title.psb style — match _nomal/_normal in image key
            for(auto &img : _psbImages) {
                if(img.width <= 0 || img.height <= 0) continue;
                if(img.key.find("_nomal/") == std::string::npos &&
                   img.key.find("_normal/") == std::string::npos) continue;

                auto iconStart = img.key.rfind("/icon/");
                if(iconStart == std::string::npos) continue;
                auto nameStart = iconStart + 6;
                auto nameSuffix = img.key.find("_no", nameStart);
                if(nameSuffix == std::string::npos) continue;
                auto iconName = img.key.substr(nameStart, nameSuffix - nameStart);
                auto btnName = "bt_" + iconName;

                ButtonBounds bounds;
                bounds.left = img.left;
                bounds.top = img.top;
                bounds.width = img.width;
                bounds.height = img.height;
                _buttonBounds[btnName] = bounds;

                if(logger) logger->info("Button bounds: {} → ({},{}) {}x{}",
                                        btnName, bounds.left, bounds.top, bounds.width, bounds.height);
            }

            if(!_buttonBounds.empty()) return;

            // Method 2: config.psb style — use PSBMedia button info with
            // stored image keys and position proximity for matching
            auto *media = PSB::GetGlobalPSBMedia();
            if(!media) return;

            std::string charaStr = _chara.AsStdString();
            auto allBtnBounds = media->getButtonBounds(storage.AsStdString());

            for(auto &btn : allBtnBounds) {
                if(!charaStr.empty() && btn.sceneName != charaStr) continue;
                if(_buttonBounds.count(btn.buttonName)) continue;

                const PSBImageEntry *bestImg = nullptr;
                float bestDist = 1e9f;
                for(auto &img : _psbImages) {
                    if(img.width <= 0 || img.height <= 0) continue;

                    bool keyMatch = false;
                    // Primary: match by stored imageKey (srcPath from PSB tree)
                    if(!btn.imageKey.empty() &&
                       img.key.find(btn.imageKey) != std::string::npos) {
                        keyMatch = true;
                    }

                    if(!keyMatch) {
                        // Fallback: match by button name substring in image key
                        auto iconPos = img.key.rfind("/icon/");
                        if(iconPos == std::string::npos) continue;
                        std::string iconPart = img.key.substr(iconPos + 6);
                        std::string btnLower = btn.buttonName;
                        for(auto &c : btnLower) { if(c >= 'A' && c <= 'Z') c += 32; }
                        std::string iconLower = iconPart;
                        for(auto &c : iconLower) { if(c >= 'A' && c <= 'Z') c += 32; }
                        if(iconLower.find(btnLower) == std::string::npos) continue;
                        keyMatch = true;
                    }

                    // When same image appears at multiple positions, pick the
                    // one closest to the button's PSB position
                    float imgPsbX = static_cast<float>(img.left + img.width / 2) - _coordX;
                    float imgPsbY = static_cast<float>(img.top + img.height / 2) - _coordY;
                    float dist = std::abs(imgPsbX - btn.left) + std::abs(imgPsbY - btn.top);
                    if(!bestImg || dist < bestDist) {
                        bestImg = &img;
                        bestDist = dist;
                    }
                }

                if(bestImg) {
                    ButtonBounds bounds;
                    bounds.left = bestImg->left;
                    bounds.top = bestImg->top;
                    bounds.width = bestImg->width;
                    bounds.height = bestImg->height;
                    _buttonBounds[btn.buttonName] = bounds;

                    if(logger) logger->info("Button bounds: {} (img={}) → ({},{}) {}x{}",
                                            btn.buttonName, btn.imageKey,
                                            bounds.left, bounds.top,
                                            bounds.width, bounds.height);
                }
            }
        }

    private:
        static bool tryLoadImage(iTJSDispatch2 *target, const ttstr &path) {
            if(!target || target->IsValid(0, nullptr, nullptr, target) != TJS_S_TRUE) return false;
            bool exists = TVPIsExistentStorage(path);
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                "tryLoadImage: path=%s exists=%d", path.AsStdString().c_str(), exists ? 1 : 0);
#endif
            if(!exists) return false;
            tTJSVariant arg(path);
            tTJSVariant *argv[] = { &arg };
            try {
#ifdef __ANDROID__
                __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                    "tryLoadImage: calling FuncCall(loadImages)...");
#endif
                tjs_error hr = target->FuncCall(0, TJS_W("loadImages"), nullptr, nullptr, 1, argv, target);
#ifdef __ANDROID__
                __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                    "tryLoadImage: loadImages returned hr=0x%08x", (unsigned int)hr);
#endif
                return TJS_SUCCEEDED(hr);
            } catch(const std::exception &e) {
#ifdef __ANDROID__
                __android_log_print(ANDROID_LOG_WARN, "krkr2-emote",
                    "tryLoadImage exception: %s", e.what());
#endif
                return false;
            } catch(...) {
#ifdef __ANDROID__
                __android_log_print(ANDROID_LOG_WARN, "krkr2-emote",
                    "tryLoadImage unknown exception");
#endif
                return false;
            }
        }

        struct ActiveTimeline {
            std::string label;
            int flags = 0;
            float currentFrame = 0.0f;
            float blendRatio = 1.0f;
            float startBlend = 1.0f;
            float targetBlend = 1.0f;
            float blendDuration = 0.0f;
            float blendElapsed = 0.0f;
            bool playing = true;
            bool stopAtBlendEnd = false;
        };

        struct VariableTransition {
            float currentVal = 0.0f;
            float startVal = 0.0f;
            float targetVal = 0.0f;
            float durationFrames = 0.0f;
            float elapsedFrames = 0.0f;
            bool active = false;
            float power = 1.0f; // of the elapsed share: above 1 speeds up, below slows down
        };

        // initial is the present value of a variable that has no transition yet.
        void startTransition(const std::string &key, float initial, float target,
                             tjs_real frames, tjs_real easing) {
            const auto it = _varTransitions.find(key);
            if(frames <= 0.001) {
                _varTransitions[key] = VariableTransition{ target, target, target, 0.0f, 0.0f, false };
                return;
            }
            if(it != _varTransitions.end()) {
                const auto &tr = it->second;
                // already on the way there and no later than asked for
                if(tr.active && tr.targetVal == target &&
                   tr.durationFrames - tr.elapsedFrames < static_cast<float>(frames)) return;
                initial = tr.currentVal;
            }
            VariableTransition tr{ initial, initial, target, static_cast<float>(frames), 0.0f, true };
            if(easing > 0.0) tr.power = static_cast<float>(1.0 + easing);
            else if(easing < 0.0) tr.power = static_cast<float>(1.0 / (1.0 - easing));
            _varTransitions[key] = tr;
        }

        void select(const EmoteSelectorDef &sel, int index, tjs_real frames, tjs_real easing) {
            const auto before = _varTransitions.find(sel.label);
            const int old = before != _varTransitions.end() ? static_cast<int>(before->second.currentVal) : 0;
            _variables[sel.label] = tTJSVariant(static_cast<tjs_real>(index));
            startTransition(sel.label, 0.0f, static_cast<float>(index), 0.0, 0.0);
            for(int i = 0; i < static_cast<int>(sel.options.size()); ++i) {
                const auto &opt = sel.options[i];
                if(opt.label.empty()) continue;
                const float target = i == index ? opt.on : opt.off;
                float cur = i == old ? opt.on : opt.off;
                const auto it = _varTransitions.find(opt.label);
                if(it != _varTransitions.end()) cur = it->second.currentVal;
                // a part that is halfway already needs only half the time
                const float range = std::abs(opt.on - opt.off);
                const tjs_real share = range > 0.0f ? std::abs(cur - target) / range : 0.0;
                startTransition(opt.label, cur, target, frames * share, easing);
            }
            recomputeEffectiveVariables();
            _poseDirty = true;
            _hasPendingVarUpdate = false;
        }

        const EmoteTimelineDef *findTimelineDef(const std::string &label) const {
            for(const auto &tl : _modelMetadata->timelines) {
                if(tl.label == label) return &tl;
            }
            return nullptr;
        }

        static bool evalTimelineTrack(const EmoteTimelineTrack &track, float frame, float &outVal, float loopEnd = -1.0f) {
            if(track.keyframes.empty()) return false;
            const EmoteKeyframe *prev = nullptr;
            const EmoteKeyframe *next = nullptr;
            for(const auto &kf : track.keyframes) {
                if(kf.time <= frame + 0.001f) {
                    prev = &kf;
                } else {
                    next = &kf;
                    break;
                }
            }
            if(!prev || prev->type == 0) return false;
            outVal = prev->value;
            if(next && next->type != 0 && next->time > prev->time + 0.0001f) {
                float a = std::max(0.0f, std::min(1.0f, (frame - prev->time) / (next->time - prev->time)));
                outVal = prev->value + (next->value - prev->value) * a;
            } else if(next && next->type == 0 && loopEnd > prev->time + 0.0001f && track.keyframes.front().type != 0) {
                float a = std::max(0.0f, std::min(1.0f, (frame - prev->time) / (loopEnd - prev->time)));
                outVal = prev->value + (track.keyframes.front().value - prev->value) * a;
            }
            return true;
        }

        void recomputeEffectiveVariables() {
            _effectiveVariables.clear();
            for(const auto &[k, v] : _variables) {
                if(v.Type() == tvtInteger || v.Type() == tvtReal) {
                    _effectiveVariables[k] = static_cast<float>(v.AsReal());
                }
            }
            for(const auto &[k, tr] : _varTransitions) {
                _effectiveVariables[k] = tr.currentVal;
            }

            // selectors that a timeline drives, with the options it drives itself
            std::set<std::string> byTimeline;
            const auto isSelector = [&](const std::string &label) {
                for(const auto &sel : _modelMetadata->selectors) {
                    if(sel.label == label) return true;
                }
                return false;
            };

            auto applyTimelinePass = [&](bool diffPass) {
                for(const auto &at : _activeTimelines) {
                    const auto *def = findTimelineDef(at.label);
                    if(!def || def->isDiff != diffPass) continue;
                    if(at.blendRatio <= 0.001f) continue;

                    for(const auto &track : def->tracks) {
                        float val = 0.0f;
                        if(!evalTimelineTrack(track, at.currentFrame, val, def->loopEnd)) continue;

                        bool isAbsoluteTrack =
                            (track.varId.rfind("face_eye_open", 0) == 0 ||
                             track.varId.rfind("face_mouth", 0) == 0 ||
                             track.varId.rfind("face_eyebrow", 0) == 0 ||
                             track.varId.rfind("face_cheek", 0) == 0 ||
                             track.varId.rfind("face_tears", 0) == 0 ||
                             track.varId.rfind("face_talk", 0) == 0 ||
                             track.varId.rfind("fade_", 0) == 0 ||
                             track.varId == "arm_type");

                        float cur = 0.0f;
                        auto it = _effectiveVariables.find(track.varId);
                        if(it != _effectiveVariables.end()) cur = it->second;

                        byTimeline.insert(track.varId);
                        if(isSelector(track.varId)) {
                            // never a part in between
                            _effectiveVariables[track.varId] = at.blendRatio >= 0.5f ? val : cur;
                        } else if(isAbsoluteTrack) {
                            _effectiveVariables[track.varId] = cur * (1.0f - at.blendRatio) + val * at.blendRatio;
                        } else {
                            _effectiveVariables[track.varId] = cur + val * at.blendRatio;
                        }
                    }
                }
            };

            applyTimelinePass(false);
            applyTimelinePass(true);
            for(const auto &sel : _modelMetadata->selectors) {
                if(!byTimeline.count(sel.label)) continue;
                const int index = static_cast<int>(std::lround(_effectiveVariables[sel.label]));
                for(int i = 0; i < static_cast<int>(sel.options.size()); ++i) {
                    const auto &opt = sel.options[i];
                    if(!opt.label.empty() && !byTimeline.count(opt.label))
                        _effectiveVariables[opt.label] = i == index ? opt.on : opt.off;
                }
            }

            if(_isEmoteModel) {
                if(_modelMetadata->eyeControl.enabled && _blinkState != 0) {
                    const auto &ec = _modelMetadata->eyeControl;
                    const float span = ec.endFrame - ec.beginFrame;
                    if(span > 0.001f) {
                        float curEye = 0.0f;
                        auto itEye = _effectiveVariables.find(ec.label);
                        if(itEye != _effectiveVariables.end()) {
                            curEye = itEye->second;
                        }
                        // Exact emotedriver.dll blend (0x1002dc95..0x1002dcf7):
                        // out = curEye + (blinkCursor - begin) * (end - curEye) / (end - begin)
                        if(curEye >= ec.beginFrame - 1e-3f && curEye <= ec.endFrame + 1e-3f) {
                            float clampedCur = std::max(ec.beginFrame, std::min(ec.endFrame, curEye));
                            _effectiveVariables[ec.label] =
                                clampedCur + (_blinkCursor - ec.beginFrame) * (ec.endFrame - clampedCur) / span;
                        }
                    }
                }
            }
        }

        static constexpr size_t kStateVersion = 2;
        inline static bool _useD3D = false;
        inline static bool _enableD3D = false;

        ResourceManager _resourceManager;

        bool _playing = false;
        bool _allplaying = false;
        bool _playWasCalled = false;
        bool _isTransition = false;
        bool _stopCommandSent = false;
        mutable std::string _pendingButtonName;
        tjs_real _coordX = 0;
        tjs_real _coordY = 0;
        float _affineA = 1.0f;
        float _affineB = 0.0f;
        float _affineC = 0.0f;
        float _affineD = 1.0f;
        float _affineTx = 0.0f;
        float _affineTy = 0.0f;
        bool _hasAffineMatrix = false;
        bool _isFullBodyModel = false;
        ttstr _motion;
        ttstr _chara;
        tjs_int _tickCount = 0;
        tjs_int _lastTime = 0;
        tjs_real _speed = 1.0;
        tjs_int _completionType = 0;
        ttstr _loadedStorage;

        bool _psbImagesCached = false;
        bool _composited = false;
        bool _metadataLoaded = false;
        bool _isEmoteModel = false;
        bool _poseDirty = true;
        bool _compBoundsValid = false;
        bool _hasPendingVarUpdate = false;
        float _animAccumMs = 0.0f;
        int _psbCacheRetries = 0;
        int _blinkState = 0; // 0=wait, 1=close(0x0a), 2=hold(0x0b), 3=open(0x0c)
        float _blinkCursor = 0.0f;
        float _blinkHoldTimer = 0.0f;
        float _blinkWaitFrames = 120.0f;
        uint32_t _blinkXorshift[4] = {0x075bcd15u, 0x159a55e5u, 0x1f123bb5u, 0x12345678u};

        // Exact Xorshift128 PRNG matching emotedriver.dll (0x1002db9b..0x1002dc3a).
        float nextBlinkRand01() {
            uint32_t t = _blinkXorshift[0] ^ (_blinkXorshift[0] << 11);
            _blinkXorshift[0] = _blinkXorshift[1];
            _blinkXorshift[1] = _blinkXorshift[2];
            _blinkXorshift[2] = _blinkXorshift[3];
            uint32_t w = _blinkXorshift[3];
            w = (w ^ (w >> 19)) ^ (t ^ (t >> 8));
            _blinkXorshift[3] = w;
            uint32_t fbits = (w & 0x007FFFFFu) | 0x3F800000u;
            float f = 1.0f;
            std::memcpy(&f, &fbits, sizeof(f));
            return f - 1.0f;
        }

        void resetBlinkState() {
            static uint32_t s_instanceSeq = 0;
            _blinkXorshift[0] = 0x075bcd15u;
            _blinkXorshift[1] = 0x159a55e5u;
            _blinkXorshift[2] = 0x1f123bb5u;
            _blinkXorshift[3] = static_cast<uint32_t>(std::time(nullptr)) ^
                                 static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this)) ^
                                 (++s_instanceSeq * 2654435761u);
            if(_blinkXorshift[3] == 0u) _blinkXorshift[3] = 0x12345678u;
            _blinkState = 0;
            _blinkHoldTimer = 0.0f;
            const auto &ec = _modelMetadata->eyeControl;
            _blinkCursor = ec.enabled ? ec.beginFrame : 0.0f;
            if(ec.enabled) {
                float r = nextBlinkRand01();
                _blinkWaitFrames = ec.blinkIntervalMin + r * (ec.blinkIntervalMax - ec.blinkIntervalMin);
            } else {
                _blinkWaitFrames = 120.0f;
            }
        }

        void freeEyeBitmaps() {
            auto delBmp = [](tTVPBaseBitmap *&b) {
                if(b) {
                    delete b;
                    b = nullptr;
                }
            };
            delBmp(_eyeMaskBmpL);
            delBmp(_eyeMaskBmpR);
            delBmp(_eyeStencilBmpL);
            delBmp(_eyeStencilBmpR);
            delBmp(_trimMaskBmp);
        }
        std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>> _emoteModelFiles;
        EmoteStaticModel _emoteModel;
        static std::shared_ptr<const EmoteModelMetadata> noMetadata() {
            static const auto none = std::make_shared<const EmoteModelMetadata>();
            return none;
        }
        std::shared_ptr<const EmoteModelMetadata> _modelMetadata = noMetadata(); // never null
        std::vector<ActiveTimeline> _activeTimelines;
        std::unordered_map<std::string, VariableTransition> _varTransitions;
        std::unordered_map<std::string, float> _effectiveVariables;
        std::unordered_map<std::string, float> _lastBuiltVariables;
        uint64_t _poseGeneration = 0;
        bool _pendingClear = false;
        tjs_uint32 _pendingClearColor = 0;
        iTJSDispatch2 *_lastDrawnTarget = nullptr;
        const tTVPBaseBitmap *_lastDrawnBitmap = nullptr;
        uint64_t _lastDrawnPoseGen = 0;
        int _lastDrawnLayerW = 0;
        int _lastDrawnLayerH = 0;
        tjs_real _lastCoordX = 0;
        tjs_real _lastCoordY = 0;
        float _lastScale = 0.0f;
        float _lastRot = 0.0f;
        float _lastAffA = 0.0f, _lastAffB = 0.0f, _lastAffC = 0.0f, _lastAffD = 0.0f, _lastAffTx = 0.0f, _lastAffTy = 0.0f;
        bool _lastHasAffine = false;
        std::vector<PSBImageEntry> _psbImages;
        iTJSDispatch2 *_tempLayer = nullptr;
        ttstr _tempLayerPath;
        std::unordered_map<std::string, iTJSDispatch2 *> _atlasLayers;
        std::unordered_map<std::string, std::shared_ptr<tTVPBaseBitmap>> _nativeAtlases;
        float _emoteRenderScale = 1.0f;
        float _emoteRotateRad = 0.0f;
        tTVPBaseBitmap *_compositedEmoteBitmap = nullptr;
        tTVPBaseBitmap *_eyeMaskBmpL = nullptr;
        tTVPBaseBitmap *_eyeMaskBmpR = nullptr;
        tTVPBaseBitmap *_eyeStencilBmpL = nullptr;
        tTVPBaseBitmap *_eyeStencilBmpR = nullptr;
        tTVPBaseBitmap *_trimMaskBmp = nullptr;
        std::vector<double> _trimMaskState; // geometry _trimMaskBmp was drawn with
        tTVPBaseBitmap *_meshWarpScratchBmp = nullptr;
        std::vector<EmoteStaticModel::Sprite> _poseSprites;
        std::vector<EmoteStaticModel::MeshDeformStep> _meshSteps;
        std::vector<EmoteMesh> _spriteMeshes; // model-space geometry, parallel to _psbImages
        std::vector<PSBImageEntry> _compositedImages; // what _compositedEmoteBitmap shows
        EmoteTriangles _scratchTris;
        std::string _failedFallbackKey;
        float _compBoxMinX = 0.0f;
        float _compBoxMinY = 0.0f;
        float _compBoxMaxX = 0.0f;
        float _compBoxMaxY = 0.0f;
        float _modelMinX = 0.0f;
        float _modelMinY = 0.0f;
        float _modelWidth = 0.0f;
        float _modelHeight = 0.0f;
        float _modelScale = 1.0f;

        struct ButtonBounds {
            int left = 0, top = 0, width = 0, height = 0;
        };
        std::unordered_map<std::string, ButtonBounds> _buttonBounds;

        std::unordered_map<std::string, tTJSVariant> _variables;
    };

} // namespace motion
