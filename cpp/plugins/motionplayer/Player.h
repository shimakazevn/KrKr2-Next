//
// Created by LiDon on 2025/9/15.
//
#pragma once

#include <vector>
#include <set>
#include <unordered_map>
#include <algorithm>
#include <functional>
#include <memory>
#include <cmath>
#include <cstdio>
#include <map>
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
#include "SeparateLayerAdaptor.h"
#include "core/EmoteEffects.h"
#include "core/EmotePlayerCore.h"
#include "core/EmotePose.h"
#include "core/EmoteCut.h"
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

    class Player : private core::EmoteHost {
        static std::shared_ptr<spdlog::logger> _logger() {
            return spdlog::get("plugin");
        }

    public:
        Player() = default;
        explicit Player(ResourceManager rm) : _resourceManager(std::move(rm)) {}
        ~Player() override { cleanupTempLayer(); }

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
                closeModel();
                _lastBuiltVariables.clear();
                _poseGeneration = 0;
                _lastDrawnTarget = nullptr;
                _pendingClear = false;
                _compBoundsValid = false;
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
                _motionStarted = false;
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
            _motionStarted = false;
            _psbImagesCached = false;
            _composited = false;
            _poseDirty = true;
            _lastBuiltVariables.clear();
            _poseGeneration = 0;
            _lastDrawnTarget = nullptr;
            _pendingClear = false;
            _psbCacheRetries = 0;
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
            if(!_isEmoteModel) return;

            _core.progress(delta > 0.0 ? delta * _speed : 0.0);
            trace(delta);
            _animAccumMs += static_cast<float>(std::max<tjs_real>(delta, 0.0));
            // A new picture for every frame of the screen, but only when it would look
            // different. What swings moves the picture by a fraction of its value.
            if(!_poseDirty && _animAccumMs >= 15.0f) {
                _animAccumMs = 0.0f;
                _poseDirty = !_compositedEmoteBitmap || posesDiffer();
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
            // E-mote: the rectangle in the texture
            int sx = 0;
            int sy = 0;
            bool shown = false; // or only the shape of a clip
            int clip = -1;      // of _pose.clips
            int blend = core::kBlendNormal;
            float blendParam = 0.0f;
        };

        // Where the pixels of the target lie in the model: mosaics are made of those.
        struct EffectGrid {
            int width = 0, height = 0;           // of the target
            double scaleX = 1.0, scaleY = 1.0;   // target pixels per unit
            double left = 0.0, top = 0.0;        // the first pixel of the target
            bool operator==(const EffectGrid &o) const {
                return width == o.width && height == o.height && scaleX == o.scaleX && scaleY == o.scaleY &&
                    left == o.left && top == o.top;
            }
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

        static std::shared_ptr<PSB::PSBDictionary> dictionary(const PSB::PSBDictionary &from, const std::string &key) {
            const auto it = from.find(key);
            return it != from.end() ? std::dynamic_pointer_cast<PSB::PSBDictionary>(it->second) : nullptr;
        }
        static std::string text(const PSB::PSBDictionary &from, const char *key) {
            const auto it = from.find(key);
            const auto v = it != from.end() ? std::dynamic_pointer_cast<PSB::PSBString>(it->second) : nullptr;
            return v ? v->value : std::string();
        }
        static int whole(const PSB::PSBDictionary &from, const char *key) {
            const auto it = from.find(key);
            const auto v = it != from.end() ? std::dynamic_pointer_cast<PSB::PSBNumber>(it->second) : nullptr;
            return v ? static_cast<int>(v->getFloatValue()) : 0;
        }

        // Once a second: what plays and which variables have moved since (with EmoteProfile only).
        void trace(double delta) {
            if(!EmoteProfile::enabled()) return;
            for(const auto &[name, value] : _modelVariables) {
                const auto it = _traced.try_emplace(name, value, value).first;
                it->second.first = std::min(it->second.first, value);
                it->second.second = std::max(it->second.second, value);
            }
            _traceMs += delta;
            ++_traceCount;
            if(_traceMs < 1000.0) return;
            std::string text;
            char number[64];
            for(const auto &t : _core.playingTimelines()) {
                std::snprintf(number, sizeof(number), ":%d:%.2f ", t.flags, t.blendRatio);
                text += t.label + number;
            }
            text += "| moved:";
            for(const auto &[name, range] : _traced) {
                if(range.second - range.first < 0.01f) continue;
                std::snprintf(number, sizeof(number), "=%.2f..%.2f", range.first, range.second);
                text += " " + name + number;
            }
            char head[96];
            std::snprintf(head, sizeof(head), " ms=%.0f calls=%d built=%u animating=%d | ", _traceMs, _traceCount,
                          static_cast<unsigned>(_poseGeneration), _core.animating() ? 1 : 0);
            text = "trace " + _loadedStorage.AsStdString() + head + text;
#ifdef __ANDROID__
            // logcat cuts a line after about 4000 bytes
            for(size_t at = 0; at < text.size(); at += 3500)
                __android_log_print(ANDROID_LOG_INFO, "krkr2-emote", "%s%s", at ? "trace+ " : "", text.substr(at, 3500).c_str());
#endif
            _traced.clear();
            _traceMs = 0.0;
            _traceCount = 0;
        }

        bool posesDiffer() const {
            if(_modelVariables.size() != _lastBuiltVariables.size()) return true;
            for(const auto &[name, value] : _modelVariables) {
                const auto it = _lastBuiltVariables.find(name);
                if(it == _lastBuiltVariables.end()) return true;
                const bool swings = name.rfind("hair_", 0) == 0 || name.rfind("bust_", 0) == 0 ||
                    name.rfind("quake_", 0) == 0;
                if(std::abs(it->second - value) >= (swings ? 0.05f : 0.005f)) return true;
            }
            return false;
        }

        // ---- core::EmoteHost: the model as the variables, timelines and pendulums see it

        void setVariable(const std::string &name, double value) override {
            const auto it = _modelVariables.try_emplace(name, 0.0).first;
            if(it->second == value) return;
            it->second = value;
            if(_model) _model->setVariable(name, value);
            _modelMoved = true;
        }
        void setRootCoord(double x, double y) override {
            _coordX = x;
            _coordY = y;
        }
        void setRootScale(double scale) override {
            if(scale > 0.001) _emoteRenderScale = static_cast<float>(scale);
        }
        void setRootAngle(double degrees) override {
            _emoteRotateRad = static_cast<float>(degrees * 3.141592653589793 / 180.0);
        }
        void setRootFlipX(bool flip) override { _flipX = flip; }
        void setRootColor(uint32_t color) override { _tint = color; }
        void setCamera(double, double, double, double, double, double) override {}
        void advance(double frames) override {
            startMotion();
            if(!_model || !(_modelMoved || _model->clocked())) return;
            EmoteProfile::Scope prof(EmoteProfile::Collect);
            _modelMoved = false;
            _model->frameProgress(frames);
        }
        // 0x1006d030. The model itself stands at its origin; where the script puts it counts here.
        bool pointOf(const std::string &layer, double &x, double &y) override {
            const auto *n = _model ? _model->findDeep(layer) : nullptr;
            if(!n || n->type != core::MotionPlayer::Shape || n->shape != 0) return false;
            const double lx = (_flipX ? -n->point[0] : n->point[0]) * _emoteRenderScale;
            const double ly = (_flipY ? -n->point[1] : n->point[1]) * _emoteRenderScale;
            const double c = std::cos(static_cast<double>(_emoteRotateRad)), s = std::sin(static_cast<double>(_emoteRotateRad));
            x = _coordX + lx * c - ly * s;
            y = _coordY + lx * s + ly * c;
            return true;
        }
        bool hasVariable(const std::string &) const override { return false; }
        double variable(const std::string &name) const override { return _model ? _model->variable(name) : 0.0; }
        bool variableRange(const std::string &, core::EmoteRange &) const override { return false; }

        // The motion of the script; when no file has it, the one that the file names itself.
        void startMotion() {
            if(_motionStarted || !_model) return;
            _motionStarted = _modelMoved = true;
            _model->chara = _chara.AsStdString();
            _model->play(_motion.AsStdString(), core::MotionPlayer::Force);
            if(_model->playing()) return;
            for(auto f = _emoteModelFiles.rbegin(); f != _emoteModelFiles.rend(); ++f) {
                const auto base = f->second->getStructure()->root()["metadata"]["base"];
                if(!base) continue;
                _model->chara = base.text("chara");
                _model->play(base.text("motion"), core::MotionPlayer::Force);
                return;
            }
        }

        void closeModel() {
            _model.reset(); // it reads the files
            _library.clear();
            _pose = {};
            _emoteModelFiles.clear();
            _modelVariables.clear();
            _motionStarted = false;
        }

        void ensureMetadataLoaded() {
            if(_metadataLoaded) return;

            closeModel();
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

            // a model: textures and motions, in one file or in several
            bool textures = false, motions = false;
            _emoteModelFiles.erase(std::remove_if(_emoteModelFiles.begin(), _emoteModelFiles.end(),
                                                  [](const auto &f) { return !f.second || !f.second->getStructure(); }),
                                   _emoteModelFiles.end());
            for(const auto &[name, file] : _emoteModelFiles) {
                const auto root = file->getStructure()->root();
                const auto groups = root["source"];
                for(size_t i = 0; i < groups.size() && !textures; ++i)
                    textures = groups.entry(i).second["texture"].type() == core::PsbValue::Dict;
                motions = motions || root["object"].size() > 0;
                _library.add(name, file->getStructure());
            }
            _isEmoteModel = textures && motions;
            _metadataLoaded = true;
            if(_isEmoteModel) _model = std::make_unique<core::MotionPlayer>(_library);
            _core.initPhysics(EmoteSharedData::metadata(_emoteModelFiles));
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

        // The picture of the masks of some clips.
        struct CutShape {
            std::unique_ptr<tTVPBaseBitmap> bitmap;
            std::vector<double> state; // what it was drawn with
        };

        // At least as large as rect, and empty there.
        static void clearBitmap(std::unique_ptr<tTVPBaseBitmap> &bmp, const tTVPRect &rect) {
            const int w = std::max<int>({ 96, rect.right, bmp ? static_cast<int>(bmp->GetWidth()) : 0 });
            const int h = std::max<int>({ 96, rect.bottom, bmp ? static_cast<int>(bmp->GetHeight()) : 0 });
            if(!bmp || static_cast<int>(bmp->GetWidth()) < rect.right || static_cast<int>(bmp->GetHeight()) < rect.bottom) {
                bmp.reset();
                bmp = std::make_unique<tTVPBaseBitmap>(w, h, 32);
            }
            bmp->Fill(rect, 0);
        }

        static void multiplyByMask(tTVPBaseBitmap *content, tTVPBaseBitmap *mask, const tTVPRect &rect, bool outside) {
            if(EmoteGpuCompositor::available()) {
                EmoteGpuCompositor::multiplyByAlpha(content, rect, mask, outside);
                return;
            }
            for(int y = 0; y < rect.bottom; ++y) {
                auto *cRow = reinterpret_cast<uint32_t *>(content->GetScanLineForWrite(y));
                const auto *mRow = reinterpret_cast<const uint32_t *>(mask->GetScanLine(y));
                for(int x = 0; x < rect.right; ++x) {
                    const uint32_t m = outside ? 255u - (mRow[x] >> 24) : mRow[x] >> 24;
                    const uint32_t a = ((cRow[x] >> 24) * m + 127u) / 255u;
                    cRow[x] = (a << 24) | (cRow[x] & 0x00FFFFFFu);
                }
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
                    return x.atlas == y.atlas && x.opacity == y.opacity && x.shown == y.shown && x.clip == y.clip &&
                        x.blend == y.blend && x.blendParam == y.blendParam;
                });
        }

        void compositeSprites() {
            const size_t count = _psbImages.size();
            const bool sameSprites = _spriteMeshes.size() == count;
            _spriteMeshes.resize(count);

            // 1. Geometry and exact (post-deformation) bounds.
            bool changed = !sameSprites || !_compositedEmoteBitmap || !_compBoundsValid ||
                !sameLook(_psbImages, _compositedImages) || !(_pose.clips == _compositedClips);
            for(size_t i = 0; i < count; ++i) {
                const auto &img = _psbImages[i];
                if(!img.atlas) continue;
                if(_spriteMeshes[i].update(_pose.pieces[i], { img.sx, img.sy, img.width, img.height })) changed = true;
            }
            const bool effects = std::any_of(_psbImages.begin(), _psbImages.end(), [](const PSBImageEntry &i) {
                return i.shown && i.blend != core::kBlendNormal;
            });
            if(effects && !(_effectGrid == _compositedGrid)) changed = true;
            _hasEffects = effects;
            if(!changed) return; // the bitmap already shows this pose
            _compositedGrid = _effectGrid;
            _compositedImages = _psbImages;
            _compositedClips = _pose.clips;

            struct Bounds {
                double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9;
                void add(const EmoteMesh &m) {
                    left = std::min(left, m.minX);
                    top = std::min(top, m.minY);
                    right = std::max(right, m.maxX);
                    bottom = std::max(bottom, m.maxY);
                }
                bool empty() const { return left >= right || top >= bottom; }
            };
            const auto there = [&](size_t i) { return _psbImages[i].atlas && !_spriteMeshes[i].empty(); };
            std::vector<Bounds> shapes(_pose.clips.size());
            for(size_t c = 0; c < shapes.size(); ++c) {
                for(int m : _pose.clips[c].masks) {
                    if(there(m)) shapes[c].add(_spriteMeshes[m]);
                }
            }
            // Boxes on the composite, whose origin is not known before the bounds.
            const auto onComposite = [&](const Bounds &b) {
                if(b.empty()) return core::EmoteBox{};
                const double lim = 1e6;
                return core::EmoteBox{ static_cast<int>(std::floor(std::max(-lim, b.left - _modelMinX))) - 1,
                                       static_cast<int>(std::floor(std::max(-lim, b.top - _modelMinY))) - 1,
                                       static_cast<int>(std::ceil(std::min(lim, b.right - _modelMinX))) + 1,
                                       static_cast<int>(std::ceil(std::min(lim, b.bottom - _modelMinY))) + 1 };
            };
            Bounds all;
            std::vector<int> clipOf(count);
            std::vector<char> shown(count);
            for(size_t i = 0; i < count; ++i) {
                clipOf[i] = _psbImages[i].clip;
                shown[i] = _psbImages[i].shown && there(i);
                for(int c = clipOf[i]; c >= 0; c = _pose.clips[c].parent) {
                    if(!_pose.clips[c].outside && shapes[c].empty()) shown[i] = false;
                }
                if(shown[i]) all.add(_spriteMeshes[i]);
            }
            const auto firstShown = static_cast<size_t>(std::find(shown.begin(), shown.end(), 1) - shown.begin());
            if(firstShown == count || all.empty()) {
                // Nothing visible in this pose: do not keep showing the last one.
                if(_compositedEmoteBitmap) {
                    _compositedEmoteBitmap->Fill(tTVPRect(0, 0, _compositedEmoteBitmap->GetWidth(),
                                                          _compositedEmoteBitmap->GetHeight()), 0);
                }
                ++_poseGeneration;
                return;
            }
            ensureCompositeBitmap(static_cast<float>(all.left), static_cast<float>(all.top),
                                  static_cast<float>(all.right), static_cast<float>(all.bottom));
            const core::EmoteBox area{ 0, 0, static_cast<int>(_compositedEmoteBitmap->GetWidth()),
                                       static_cast<int>(_compositedEmoteBitmap->GetHeight()) };
            const tTVPRect compClip = rectOf(area);
            std::vector<core::EmoteBox> boxes;
            for(const auto &b : shapes) boxes.push_back(onComposite(b));
            const core::EmoteCutter cutter(_pose.clips, std::move(boxes));
            std::vector<core::EmoteCut> cuts = cutter.split(clipOf, shown, area);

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
            // box: what may be drawn to, on the composite. at: where dst lies on it.
            auto drawSprite = [&](size_t i, tTVPBaseBitmap *dst, const core::EmoteBox &box, const core::EmoteBox &at,
                                  int opacity) {
                const auto &img = _psbImages[i];
                if(opacity <= 0 || !there(i)) return;
                const bool gpu = EmoteGpuCompositor::available();
                const tTVPRect clip(box.left - at.left, box.top - at.top, box.right - at.left, box.bottom - at.top);
                if(!gpu || batchDst != dst || batchAtlas != img.atlas || batchOpacity != opacity || !(batchClip == clip))
                    flush();
                const double ox = _modelMinX + at.left, oy = _modelMinY + at.top;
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
                    batchOpacity = opacity;
                } else {
                    drawTrianglesSoftware(dst, clip, img.atlas, img, _scratchTris, opacity);
                    _scratchTris.clear();
                }
            };

            // Every change of the bitmap being drawn to starts a new render pass on
            // the GPU, which is expensive on phones. Each bitmap is therefore
            // cleared and completely drawn before going on to the next one.
            _usedShapes = _usedCutBitmaps = 0;

            // The shape of these clips, the bitmap being the box. Kept as long as it is the same.
            auto shapeOf = [&](const std::vector<int> &clips, const core::EmoteBox &box) {
                if(_usedShapes == _cutShapes.size()) _cutShapes.emplace_back();
                CutShape &shape = _cutShapes[_usedShapes++];
                std::vector<double> state{ _modelMinX, _modelMinY, static_cast<double>(box.left), static_cast<double>(box.top),
                                           static_cast<double>(box.right), static_cast<double>(box.bottom) };
                for(int c : clips) {
                    for(int m : _pose.clips[c].masks) {
                        if(there(m)) state.push_back(static_cast<double>(_spriteMeshes[m].revision));
                    }
                }
                if(shape.bitmap && shape.state == state) return shape.bitmap.get();
                clearBitmap(shape.bitmap, rectOf({ 0, 0, box.right - box.left, box.bottom - box.top }));
                for(int c : clips) {
                    for(int m : _pose.clips[c].masks) drawSprite(m, shape.bitmap.get(), box, box, 255);
                }
                flush();
                shape.state = std::move(state);
                return shape.bitmap.get();
            };

            // 2. What shapes cut, from the innermost outwards.
            std::map<const core::EmoteCut *, tTVPBaseBitmap *> contents;
            auto place = [&](const core::EmoteCut &cut, tTVPBaseBitmap *dst, const core::EmoteBox &at) {
                const auto it = contents.find(&cut);
                if(it == contents.end()) return;
                flush();
                const tTVPRect from = rectOf({ 0, 0, cut.box.right - cut.box.left, cut.box.bottom - cut.box.top });
                const int x = cut.box.left - at.left, y = cut.box.top - at.top;
                if(EmoteGpuCompositor::available())
                    EmoteGpuCompositor::copyOver(dst, rectOf({ 0, 0, at.right - at.left, at.bottom - at.top }), x, y, it->second, from);
                else
                    dst->Blt(x, y, it->second, from, bmAlphaOnAlpha, 255);
            };
            std::function<void(const core::EmoteCut &, size_t)> prepare = [&](const core::EmoteCut &cut, size_t level) {
                if(cut.box.empty()) return;
                for(const auto &c : cut.inner) prepare(c, level + 1);
                tTVPBaseBitmap *shape = shapeOf(cut.clips, cut.box);
                if(_usedCutBitmaps == _cutBitmaps.size()) _cutBitmaps.emplace_back();
                auto &content = _cutBitmaps[_usedCutBitmaps++];
                const tTVPRect whole = rectOf({ 0, 0, cut.box.right - cut.box.left, cut.box.bottom - cut.box.top });
                clearBitmap(content, whole);
                for(size_t i = cut.first; i <= cut.last; ++i) {
                    if(const auto *c = cutAt(cut.inner, i)) {
                        if(i == c->first) place(*c, content.get(), cut.box);
                    } else if(shown[i]) {
                        const auto box = cut.clips.size() > 1 ? cut.box.in(cutter.box(cutter.path(clipOf[i])[level])) : cut.box;
                        drawSprite(i, content.get(), box, cut.box, _psbImages[i].opacity);
                    }
                }
                flush();
                multiplyByMask(content.get(), shape, whole, _pose.clips[cut.clips[0]].outside);
                contents[&cut] = content.get();
            };
            // The first of all can be drawn to the composite itself and be cut there: portraits.
            // So must what effects belong to, since they change what they lie on.
            const auto direct = [&](const core::EmoteCut &cut) {
                if(cut.clips.size() != 1 || _pose.clips[cut.clips[0]].outside) return false;
                if(cut.first == firstShown) return true;
                for(size_t i = cut.first; i <= cut.last; ++i) {
                    if(shown[i] && _psbImages[i].blend != core::kBlendNormal && _psbImages[i].blend != core::kBlendPixelate)
                        return true;
                }
                return false;
            };
            std::vector<tTVPBaseBitmap *> directShapes(cuts.size(), nullptr);
            for(size_t k = 0; k < cuts.size(); ++k) {
                if(!direct(cuts[k])) {
                    prepare(cuts[k], 0);
                    continue;
                }
                for(const auto &c : cuts[k].inner) prepare(c, 1);
                directShapes[k] = shapeOf(cuts[k].clips, area);
            }

            // 3. Everything in its order.
            _compositedEmoteBitmap->Fill(compClip, 0);
            for(size_t i = 0; i < count; ++i) {
                const auto *cut = cutAt(cuts, i);
                const size_t k = cut ? static_cast<size_t>(cut - cuts.data()) : 0;
                const auto *part = cut && directShapes[k] ? cutAt(cut->inner, i) : cut;
                if(part) {
                    if(i == part->first) place(*part, _compositedEmoteBitmap, area);
                } else if(shown[i]) {
                    const auto &img = _psbImages[i];
                    if(img.blend == core::kBlendNormal) {
                        drawSprite(i, _compositedEmoteBitmap, area, area, img.opacity);
                    } else if(img.blend != core::kBlendPixelate) {
                        flush();
                        drawEffect(img, _spriteMeshes[i].tris, compClip);
                    }
                }
                if(cut && directShapes[k] && i == cut->last) {
                    flush();
                    multiplyByMask(_compositedEmoteBitmap, directShapes[k], compClip, false);
                }
            }
            flush();
            // The coarse picture shows what all other layers have drawn.
            for(size_t i = 0; effects && i < count; ++i) {
                if(shown[i] && _psbImages[i].blend == core::kBlendPixelate)
                    drawEffect(_psbImages[i], _spriteMeshes[i].tris, compClip);
            }
            ++_poseGeneration;
        }

        static tTVPRect rectOf(const core::EmoteBox &b) { return tTVPRect(b.left, b.top, b.right, b.bottom); }
        static const core::EmoteCut *cutAt(const std::vector<core::EmoteCut> &cuts, size_t sprite) {
            for(const auto &c : cuts) {
                if(c.holds(sprite)) return &c;
            }
            return nullptr;
        }

        // A layer that changes what lies below it. Only the picture of the model itself is
        // known here; what is behind the model stays as it is.
        void drawEffect(const PSBImageEntry &img, const EmoteTriangles &modelTris, const tTVPRect &compClip) {
            if(img.opacity <= 0 || !img.atlas) return;
            EmoteTriangles tris = modelTris;
            double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
            for(auto &p : tris.dst) {
                p.x -= _modelMinX;
                p.y -= _modelMinY;
                minX = std::min(minX, p.x);
                minY = std::min(minY, p.y);
                maxX = std::max(maxX, p.x);
                maxY = std::max(maxY, p.y);
            }
            tTVPRect box(static_cast<int>(std::floor(minX)), static_cast<int>(std::floor(minY)),
                         static_cast<int>(std::ceil(maxX)), static_cast<int>(std::ceil(maxY)));
            if(!TVPIntersectRect(&box, box, compClip)) return;

            const bool gpu = EmoteGpuCompositor::available();
            const bool replaces = img.blend == core::kBlendPixelate || img.blend == core::kBlendMosaic ||
                img.blend == core::kBlendBlur;
            if(replaces) {
                if(!_effectBmp || _effectBmp->GetWidth() != _compositedEmoteBitmap->GetWidth() ||
                   _effectBmp->GetHeight() != _compositedEmoteBitmap->GetHeight()) {
                    delete _effectBmp;
                    _effectBmp = nullptr;
                    _effectBmp = new tTVPBaseBitmap(_compositedEmoteBitmap->GetWidth(),
                                                    _compositedEmoteBitmap->GetHeight(), 32);
                }
                const EffectGrid &g = _effectGrid;
                if(img.blend == core::kBlendBlur) {
                    const int radius = core::emoteBlurRadius(g.width, g.height, img.blendParam);
                    if(radius <= 0) return;
                    blurInto(_effectBmp, box, radius / std::abs(g.scaleX), radius / std::abs(g.scaleY));
                } else {
                    double cw, ch;
                    if(img.blend == core::kBlendMosaic) cw = ch = core::emoteMosaicCell(g.width, g.height, img.blendParam);
                    else core::emotePixelateCell(g.width, g.height, pixelateDivision, cw, ch);
                    cellsInto(_effectBmp, box, compClip, g.left - _modelMinX, g.top - _modelMinY,
                              std::max(1.0, cw / std::abs(g.scaleX)), std::max(1.0, ch / std::abs(g.scaleY)));
                }
            }
            if(gpu) {
                if(replaces)
                    EmoteGpuCompositor::replaceBelow(_compositedEmoteBitmap, box, img.atlas, tris, _effectBmp, img.opacity);
                else
                    EmoteGpuCompositor::blendColours(_compositedEmoteBitmap, box, img.atlas, tris, img.opacity, img.blend);
            } else {
                effectSoftware(img, tris, box, replaces);
            }
        }

        // Fills box with cells of cw x ch, whose corners lie at (left, top) plus multiples of
        // that. Each cell has the colour in its middle, as in the original.
        void cellsInto(tTVPBaseBitmap *out, const tTVPRect &box, const tTVPRect &compClip, double left, double top,
                       double cw, double ch) {
            const int x0 = static_cast<int>(std::floor((box.left - left) / cw));
            const int x1 = static_cast<int>(std::ceil((box.right - left) / cw));
            const int y0 = static_cast<int>(std::floor((box.top - top) / ch));
            const int y1 = static_cast<int>(std::ceil((box.bottom - top) / ch));
            const auto middle = [](double v, int size) {
                return std::floor(std::max(0.0, std::min(size - 1.0, v))) + 0.5;
            };
            EmoteTriangles cells;
            for(int y = y0; y < y1; ++y) {
                for(int x = x0; x < x1; ++x) {
                    const double l = left + x * cw, t = top + y * ch;
                    const double u = l + cw * 0.5, v = t + ch * 0.5;
                    const bool inside = u >= 0.0 && v >= 0.0 && u < compClip.right && v < compClip.bottom;
                    if(EmoteGpuCompositor::available()) {
                        const tTVPPointD d[4] = { { l, t }, { l + cw, t }, { l, t + ch }, { l + cw, t + ch } };
                        const tTVPPointD m{ middle(u, compClip.right), middle(v, compClip.bottom) };
                        const tTVPPointD c[4] = { m, m, m, m };
                        cells.addQuad(d, c);
                        continue;
                    }
                    const uint32_t colour = !inside ? 0u
                        : reinterpret_cast<const uint32_t *>(
                              _compositedEmoteBitmap->GetScanLine(static_cast<tjs_uint>(v)))[static_cast<int>(u)];
                    tTVPRect rc(static_cast<int>(std::ceil(l - 0.5)), static_cast<int>(std::ceil(t - 0.5)),
                                static_cast<int>(std::ceil(l + cw - 0.5)), static_cast<int>(std::ceil(t + ch - 0.5)));
                    if(TVPIntersectRect(&rc, rc, box)) out->Fill(rc, colour);
                }
            }
            if(EmoteGpuCompositor::available())
                EmoteGpuCompositor::copyTriangles(out, box, _compositedEmoteBitmap, cells);
        }

        // The mean of the square of pixels up to rx, ry away: first along the rows, then
        // along the columns.
        void blurInto(tTVPBaseBitmap *out, const tTVPRect &box, double rx, double ry) {
            const int width = _compositedEmoteBitmap->GetWidth(), height = _compositedEmoteBitmap->GetHeight();
            const int taps = std::min(7, 2 * static_cast<int>(std::ceil(std::max(rx, ry))) + 1);
            const auto shift = [&](int i, double r) { return taps > 1 ? r * (2.0 * i / (taps - 1) - 1.0) : 0.0; };
            tTVPRect tall(box.left, box.top - static_cast<int>(std::ceil(ry)) - 1, box.right,
                          box.bottom + static_cast<int>(std::ceil(ry)) + 1);
            if(!TVPIntersectRect(&tall, tall, tTVPRect(0, 0, width, height))) return;
            if(EmoteGpuCompositor::available()) {
                tTVPBaseBitmap rows(width, height, 32);
                std::vector<tTVPPointD> across, along;
                for(int i = 0; i < taps; ++i) {
                    across.push_back({ shift(i, rx), 0.0 });
                    along.push_back({ 0.0, shift(i, ry) });
                }
                EmoteGpuCompositor::average(&rows, tall, _compositedEmoteBitmap, across);
                EmoteGpuCompositor::average(out, box, &rows, along);
                return;
            }
            const int w = tall.get_width(), h = tall.get_height();
            std::vector<float> rows(static_cast<size_t>(w) * h * 4, 0.0f);
            for(int y = 0; y < h; ++y) {
                const auto *row = reinterpret_cast<const uint8_t *>(_compositedEmoteBitmap->GetScanLine(tall.top + y));
                for(int x = 0; x < w; ++x) {
                    for(int i = 0; i < taps; ++i) {
                        const int from = std::clamp(static_cast<int>(std::lround(tall.left + x + shift(i, rx))), 0, width - 1);
                        for(int c = 0; c < 4; ++c) rows[(static_cast<size_t>(y) * w + x) * 4 + c] += row[from * 4 + c];
                    }
                }
            }
            for(int y = box.top; y < box.bottom; ++y) {
                auto *row = reinterpret_cast<uint8_t *>(out->GetScanLineForWrite(y)) + box.left * 4;
                for(int x = 0; x < w * 4; ++x) {
                    float sum = 0.0f;
                    for(int i = 0; i < taps; ++i) {
                        const int from = std::clamp(static_cast<int>(std::lround(y - tall.top + shift(i, ry))), 0, h - 1);
                        sum += rows[static_cast<size_t>(from) * w * 4 + x];
                    }
                    row[x] = static_cast<uint8_t>(sum / static_cast<float>(taps * taps) + 0.5f);
                }
            }
        }

        // drawEffect() with the software render manager, whose bitmaps have straight alpha.
        void effectSoftware(const PSBImageEntry &img, const EmoteTriangles &tris, const tTVPRect &box, bool replaces) {
            tTVPBaseBitmap shape(box.get_width(), box.get_height(), 32);
            shape.Fill(tTVPRect(0, 0, box.get_width(), box.get_height()), 0);
            EmoteTriangles moved = tris;
            for(auto &p : moved.dst) {
                p.x -= box.left;
                p.y -= box.top;
            }
            drawTrianglesSoftware(&shape, tTVPRect(0, 0, box.get_width(), box.get_height()), img.atlas, img, moved,
                                  img.opacity);
            for(int y = 0; y < box.get_height(); ++y) {
                const auto *s = reinterpret_cast<const uint8_t *>(shape.GetScanLine(y));
                const auto *o = replaces ? reinterpret_cast<const uint8_t *>(_effectBmp->GetScanLine(box.top + y)) +
                        box.left * 4 : nullptr;
                auto *d = reinterpret_cast<uint8_t *>(_compositedEmoteBitmap->GetScanLineForWrite(box.top + y)) +
                    box.left * 4;
                for(int x = 0; x < box.get_width(); ++x, s += 4, d += 4, o += replaces ? 4 : 0) {
                    const float a = s[3] / 255.0f;
                    if(a <= 0.0f) continue;
                    const float grey = core::emoteGray(d[2] / 255.0f, d[1] / 255.0f, d[0] / 255.0f);
                    for(int c = 0; c < (replaces ? 4 : 3); ++c) {
                        const float below = d[c] / 255.0f, own = s[c] / 255.0f;
                        const float to = replaces ? o[c] / 255.0f
                            : img.blend == core::kBlendGray ? grey * own : core::emoteBlend(img.blend, below, own);
                        d[c] = static_cast<uint8_t>(std::clamp(below + (to - below) * a, 0.0f, 1.0f) * 255.0f + 0.5f);
                    }
                }
            }
        }

        // The texture of a group of pictures ("tex", "tex#000", ...). It stays with the player.
        tTVPBaseBitmap *textureOf(const std::string &fileName, const std::string &group) {
            const std::string key = fileName + "/" + group;
            const auto known = _nativeAtlases.find(key);
            if(known != _nativeAtlases.end()) return known->second.get();
            const auto file = std::find_if(_emoteModelFiles.begin(), _emoteModelFiles.end(),
                                           [&](const auto &f) { return f.first == fileName; });
            const auto root = file != _emoteModelFiles.end() ? file->second->getObjects() : nullptr;
            const auto source = root ? dictionary(*root, "source") : nullptr;
            const auto entry = source ? dictionary(*source, group) : nullptr;
            const auto texture = entry ? dictionary(*entry, "texture") : nullptr;
            if(!texture) return nullptr;

            std::shared_ptr<PSB::PSBResource> res;
            if(const auto it = texture->find("pixel"); it != texture->end())
                res = std::dynamic_pointer_cast<PSB::PSBResource>(it->second);
            if(!res) {
                const std::string id = text(*texture, "pixel");
                if(id.rfind("#resource#", 0) == 0) {
                    const int index = std::atoi(id.c_str() + 10);
                    if(index >= 0 && index < static_cast<int>(file->second->resources.size()))
                        res = file->second->resources[index];
                }
            }
            const int width = whole(*texture, "width"), height = whole(*texture, "height");
            if(!res || res->data.empty() || width <= 0 || height <= 0) return nullptr;
            if(auto shared = EmoteSharedData::findAtlas(res))
                return _nativeAtlases.emplace(key, std::move(shared)).first->second.get();

            const size_t bytes = static_cast<size_t>(width) * height * 4;
            std::vector<uint8_t> decoded;
            const uint8_t *pixels = nullptr;
            if(text(*texture, "compress") == "rl") {
                decoded.resize(bytes);
                for(size_t align : { 4, 3, 2, 1 }) {
                    if(!PSB::DecompressRLPixel(res->data, decoded, align)) continue;
                    pixels = decoded.data();
                    break;
                }
            } else if(res->data.size() >= bytes) {
                pixels = res->data.data();
            }
            if(!pixels) return nullptr;
            auto bitmap = std::make_shared<tTVPBaseBitmap>(width, height, 32);
            const bool premultiply = EmoteGpuCompositor::available();
            for(int y = 0; y < height; ++y) {
                auto *to = reinterpret_cast<uint8_t *>(bitmap->GetScanLineForWrite(y));
                const uint8_t *from = pixels + static_cast<size_t>(y) * width * 4;
                for(int x = 0; x < width; ++x, from += 4, to += 4) {
                    const unsigned alpha = from[3];
                    const auto channel = [&](uint8_t v) {
                        return premultiply ? static_cast<uint8_t>((v * alpha + 127u) / 255u) : v;
                    };
                    to[0] = channel(from[2]); // red and blue are the other way round
                    to[1] = channel(from[1]);
                    to[2] = channel(from[0]);
                    to[3] = from[3];
                }
            }
            EmoteSharedData::keepAtlas(res, bitmap);
            return _nativeAtlases.emplace(key, std::move(bitmap)).first->second.get();
        }

        void rebuildEmoteCompositeBitmap() {
            if(!_isEmoteModel || !_model) return;
            {
                EmoteProfile::Scope prof(EmoteProfile::Collect);
                _model->world().meshDivisionRatio = meshDivisionRatio;
                _pose.take(*_model);
            }
            EmoteProfile::Scope profComposite(EmoteProfile::Composite);

            // One image for every piece of the pose: the clips count them.
            std::vector<char> isMask(_pose.pieces.size());
            for(const auto &c : _pose.clips) {
                for(int m : c.masks) isMask[m] = true;
            }
            _psbImages.assign(_pose.pieces.size(), {});
            for(size_t i = 0; i < _pose.pieces.size(); ++i) {
                const core::EmotePiece &piece = _pose.pieces[i];
                PSBImageEntry &img = _psbImages[i];
                img.opacity = std::min<int>(255, static_cast<int>(piece.opacity));
                img.shown = img.opacity > 0;
                img.clip = piece.clip;
                img.blend = piece.blend();
                img.blendParam = static_cast<float>(piece.blendParam());
                if(!img.shown && !isMask[i]) continue;
                const auto &picture = piece.picture();
                tTVPBaseBitmap *texture = textureOf(*piece.file, picture.group);
                if(!texture) continue;
                img.sx = static_cast<int>(picture.left);
                img.sy = static_cast<int>(picture.top);
                img.width = std::min(static_cast<int>(picture.width), static_cast<int>(texture->GetWidth()) - img.sx);
                img.height = std::min(static_cast<int>(picture.height), static_cast<int>(texture->GetHeight()) - img.sy);
                if(img.width > 0 && img.height > 0) img.atlas = texture;
            }

            compositeSprites();
            _lastBuiltVariables = _modelVariables;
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

            settle();
            rebuildEmoteCompositeBitmap();

            if(logger) {
                logger->info("tryCacheEmoteModel: {} emote sprites for {} (timelines={})",
                             _psbImages.size(), storage.AsStdString(),
                             _core.metadata().timelines.size());
            }
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO, "krkr2-emote",
                "tryCacheEmoteModel: done, %zu sprites for %s (comp=%.0fx%.0f, timelines=%zu)",
                _psbImages.size(), storage.AsStdString().c_str(), _modelWidth, _modelHeight,
                _core.metadata().timelines.size());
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
            const double cosR = std::cos(static_cast<double>(_emoteRotateRad));
            const double sinR = std::sin(static_cast<double>(_emoteRotateRad));
            const double modelScale = _emoteRenderScale > 0.001f ? _emoteRenderScale : 1.0;
            // from the model to the target: flip, scale, rotate, move, then the script's matrix
            const auto mapPt = [&](double lx, double ly) -> tTVPPointD {
                const double slx = modelScale * (_flipX ? -lx : lx);
                const double sly = modelScale * (_flipY ? -ly : ly);
                const double sx = _coordX + slx * cosR - sly * sinR;
                const double sy = _coordY + slx * sinR + sly * cosR;
                if(_hasAffineMatrix) {
                    return tTVPPointD{ _affineTx + _affineA * sx + _affineC * sy,
                                       _affineTy + _affineB * sx + _affineD * sy };
                }
                return tTVPPointD{ layerW * 0.5 + sx, layerH * 0.62 + sy };
            };
            if(_isEmoteModel) {
                const auto o = mapPt(0.0, 0.0), x = mapPt(1.0, 0.0), y = mapPt(0.0, 1.0);
                EffectGrid grid;
                grid.width = layerW;
                grid.height = layerH;
                const double sx = std::hypot(x.x - o.x, x.y - o.y), sy = std::hypot(y.x - o.x, y.y - o.y);
                if(sx > 1e-6 && sy > 1e-6) {
                    grid.scaleX = x.x < o.x ? -sx : sx;
                    grid.scaleY = y.y < o.y ? -sy : sy;
                    grid.left = -o.x / grid.scaleX;
                    grid.top = -o.y / grid.scaleY;
                }
                if(!(grid == _effectGrid)) {
                    _effectGrid = grid;
                    if(_hasEffects) _poseDirty = true;
                }
            }
            if(_isEmoteModel && _poseDirty) {
                settle();
                rebuildEmoteCompositeBitmap();
            }
            if(_compositedEmoteBitmap) {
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
                   _lastFlipX == _flipX && _lastFlipY == _flipY && _lastTint == _tint &&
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
                                                         _compositedEmoteBitmap, quad, 255, _tint);
                        baseLayer->SetImageModified(true);
                        baseLayer->Update(dirty);
                    }
                } else {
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
                _lastFlipX = _flipX;
                _lastFlipY = _flipY;
                _lastTint = _tint;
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
            if(_isEmoteModel) return; // nothing of it shows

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
                iTJSDispatch2 *temp = getOrCreateTempLayer(tempParent);
                if(!temp || temp->IsValid(0, nullptr, nullptr, temp) != TJS_S_TRUE) {
#ifdef __ANDROID__
                    __android_log_print(ANDROID_LOG_WARN, "krkr2-emote",
                        "drawPSBImages: sprite [%zu] temp layer is null/invalid!", i + 1);
#endif
                    continue;
                }

                if(_tempLayerPath != img.path) {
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
            freeCutBitmaps();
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
        void setFlip(bool flipX, bool flipY) {
            _flipX = flipX;
            _flipY = flipY;
        }
        bool getFlipX() const { return _flipX; }
        bool getFlipY() const { return _flipY; }
        void setFlipX(bool v) { _flipX = v; }
        void setFlipY(bool v) { _flipY = v; }

        // Everything that emoteplayer.dll keeps in EmotePlayer itself.
        core::EmotePlayerCore &emote() {
            ensureMetadataLoaded();
            return _core;
        }
        void initPhysics() {
            _metadataLoaded = false;
            ensureMetadataLoaded();
            _poseDirty = true;
        }
        void poseChanged() { _poseDirty = true; }
        void setCoord(tjs_real x, tjs_real y) {
            _coordX = x;
            _coordY = y;
            _core.setCoord(x, y);
        }
        double meshDivisionRatio = 1.0;
        int pixelateDivision = 100;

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
            set(TJS_W("flipX"), tTJSVariant(static_cast<tjs_int>(_flipX)));
            set(TJS_W("flipY"), tTJSVariant(static_cast<tjs_int>(_flipY)));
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

        // Variables that were set after the last progress() count for the picture, too.
        void settle() {
            if(!_isEmoteModel) return;
            _core.frameProgress(0.0);
        }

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
        bool _flipX = false;
        bool _flipY = false;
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
        float _animAccumMs = 0.0f;
        int _psbCacheRetries = 0;
        void freeCutBitmaps() {
            _cutShapes.clear();
            _cutBitmaps.clear();
            delete _effectBmp;
            _effectBmp = nullptr;
        }
        std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>> _emoteModelFiles;
        core::MotionLibrary _library; // the files of the model
        std::unique_ptr<core::MotionPlayer> _model;
        core::EmotePose _pose;        // what _model shows
        bool _motionStarted = false;  // _model plays _motion
        bool _modelMoved = false;     // variables were set after the last step of _model
        core::EmotePlayerCore _core{ *this };
        std::unordered_map<std::string, double> _modelVariables; // as the model has them now
        tjs_uint32 _tint = 0xFF808080;
        std::map<std::string, std::pair<double, double>> _traced;
        double _traceMs = 0.0;
        int _traceCount = 0;
        std::unordered_map<std::string, double> _lastBuiltVariables;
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
        bool _lastFlipX = false, _lastFlipY = false;
        tjs_uint32 _lastTint = 0;
        float _lastAffA = 0.0f, _lastAffB = 0.0f, _lastAffC = 0.0f, _lastAffD = 0.0f, _lastAffTx = 0.0f, _lastAffTy = 0.0f;
        bool _lastHasAffine = false;
        std::vector<PSBImageEntry> _psbImages;
        iTJSDispatch2 *_tempLayer = nullptr;
        ttstr _tempLayerPath;
        std::unordered_map<std::string, std::shared_ptr<tTVPBaseBitmap>> _nativeAtlases;
        float _emoteRenderScale = 1.0f;
        float _emoteRotateRad = 0.0f;
        tTVPBaseBitmap *_compositedEmoteBitmap = nullptr;
        std::vector<CutShape> _cutShapes; // both in the order of their use in a picture
        std::vector<std::unique_ptr<tTVPBaseBitmap>> _cutBitmaps;
        size_t _usedShapes = 0, _usedCutBitmaps = 0;
        tTVPBaseBitmap *_effectBmp = nullptr; // what an effect shows instead of the model
        EffectGrid _effectGrid, _compositedGrid;
        bool _hasEffects = false;
        tTVPBaseBitmap *_meshWarpScratchBmp = nullptr;
        std::vector<EmoteMesh> _spriteMeshes; // model-space geometry, parallel to _psbImages
        std::vector<PSBImageEntry> _compositedImages; // what _compositedEmoteBitmap shows
        std::vector<core::EmoteClip> _compositedClips;
        std::vector<std::vector<int>> _clipPaths; // of each clip: the clips from the outermost to itself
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

    };

} // namespace motion
