//
// Created by LiDon on 2025/9/15.
//
#pragma once

#include <vector>
#include <set>
#include <unordered_map>
#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <cstring>
#include <ctime>
#include <sstream>
#include <utility>
#include <spdlog/spdlog.h>
#include "ResourceManager.h"
#include "TexturePixels.h"
#include "tjs.h"
#include "tjsArray.h"
#include "tjsDictionary.h"
#include "../core/base/StorageIntf.h"
#include "../core/base/ScriptMgnIntf.h"
#include "visual/LayerIntf.h"
#include "visual/LayerBitmapIntf.h"
#include "../psbfile/PSBMedia.h"
#include "../psbfile/resources/ImageMetadata.h"
#include "EffectLog.h"
#include "EmoteGpuCompositor.h"
#include "EmoteMesh.h"
#include "EmoteProfile.h"
#include "EmoteSharedData.h"
#include "SeparateLayerAdaptor.h"
#include "visual/PerfSwitch.h"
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
        ~Player() override {
            _model.reset(); // tells the script about it while the ResourceManager is still there
            cleanupTempLayer();
        }

        Player(const Player &) = delete;
        Player &operator=(const Player &) = delete;

        bool useD3D = false;
        bool selectorTouched = false; // the script has set "selectorEnabled"
        static bool getEnableD3D() { return _enableD3D; }
        static void setEnableD3D(bool v) { _enableD3D = v; }

        bool getPlaying() const { return _model ? _model->playing() : _playing; }
        bool getAllplaying() const { return _model ? _model->allPlaying() : _allplaying; }
        ttstr getStorage() const { return _loadedStorage; }
        void setStorage(const ttstr &v) {
            ttstr val = v;
            if(val.StartsWith(TJS_W("lzfs://./"))) val = ttstr(val.c_str() + 9);
            else if(val.StartsWith(TJS_W("lzfs://"))) val = ttstr(val.c_str() + 7);
            if(_loadedStorage != val) {
                _loadedStorage = val;
                _storageGuessed = false;
                _psbImagesCached = false;
                _composited = false;
                _metadataLoaded = false;
                _isEmoteModel = false;
                _poseDirty = true;
                closeModel();
                _lastBuiltVariables.clear();
                _poseGeneration = 0;
                _lastDrawnTarget = nullptr;
                _compBoundsValid = false;
                _failedFallbackKey.clear();
                _psbImages.clear();
                cleanupTempLayer();
            }
        }
        // The state itself is in the model (MotionPlayer::play, setChara). _chara and _motion: until there is one.
        ttstr getMotion() const { return _model ? ttstr(_model->motionGiven().c_str()) : _motion; }
        void setMotion(const ttstr &v) {
            if(model()) return playModel(v, 0);
            _motion = v;
            _motionStarted = false;
            _poseDirty = true;
        }
        ttstr getChara() const { return _model ? ttstr(_model->charaGiven().c_str()) : _chara; }
        void setChara(const ttstr &v) {
            _chara = v;
            if(!model()) return;
            _model->setChara(v.AsStdString());
            layerChanged();
        }
        // 0x1005ad70, 0x1005ae90: what is shown changes, "chara" and "motion" keep their answer
        ttstr getStealthChara() { return model() ? ttstr(_model->chara.c_str()) : _chara; }
        void setStealthChara(const ttstr &v) {
            if(auto *m = model()) m->setChara(v.AsStdString(), core::MotionPlayer::Stealth);
            layerChanged();
        }
        ttstr getStealthMotion() { return model() ? ttstr(_model->motion().c_str()) : _motion; }
        void setStealthMotion(const ttstr &v) {
            if(auto *m = model()) {
                m->play(v.AsStdString(), core::MotionPlayer::Stealth);
                if(_placeInModel) _place.degrees = m->angle();
                applyPlace();
            }
            layerChanged();
        }
        // The file that is asked first for a motion, 0x10047bb0: whatever the script has set, and after a motion was found the path
        // of its file. void when it was not found. "project" is the same value.
        tTJSVariant motionKey() const { return _key; }
        void setMotionKey(const tTJSVariant &v) {
            _key = v;
            if(model()) _model->setFile(v.Type() == tvtVoid ? std::string() : _resourceManager.nameOf(ttstr(v)));
        }

        // What the script did to the player. The original keeps it in the first layer, the model
        // here stands at its own origin and is moved when it is drawn.
        struct RootPlace {
            double x = 0.0, y = 0.0, scale = 1.0, degrees = 0.0;
            bool flipX = false, flipY = false;
            core::MotionMatrix matrix() const {
                const double r = degrees * 6.283185307179586 / 360.0, c = motion::core::motionCos(r) * scale, s = motion::core::motionSin(r) * scale;
                const double fx = flipX ? -1.0 : 1.0, fy = flipY ? -1.0 : 1.0;
                return { c * fx, -s * fy, s * fx, c * fy };
            }
            core::MotionPoint apply(const core::MotionPoint &p) const {
                // a place that is no number stays in its own direction
                if(degrees == 0.0) return { x + (flipX ? -p.x : p.x) * scale, y + (flipY ? -p.y : p.y) * scale };
                const core::MotionPoint q = matrix() * p;
                return { x + q.x, y + q.y };
            }
            // Circles stay circles and rectangles stay upright, as at 0x10041000.
            core::MotionPlayer::Area apply(core::MotionPlayer::Area a) const {
                if(a.kind == 2) {
                    const core::MotionPoint m = apply(core::MotionPoint{ (a.p[0].x + a.p[1].x) * 0.5, (a.p[0].y + a.p[1].y) * 0.5 });
                    const double w = (a.p[1].x - a.p[0].x) * 0.5 * scale, h = (a.p[1].y - a.p[0].y) * 0.5 * scale;
                    a.p[0] = { m.x - w, m.y - h };
                    a.p[1] = { m.x + w, m.y + h };
                    return a;
                }
                for(auto &p : a.p) p = apply(p);
                a.radius *= scale;
                return a;
            }
        };
        RootPlace rootPlace() const {
            return { _coordX, _coordY, _emoteRenderScale, _emoteRotateRad * 180.0 / 3.141592653589793, _flipX, _flipY };
        }
        // What only the root layer of the original has. A motion with any of it gets it into the model.
        struct RootLook {
            double zoomX = 1.0, zoomY = 1.0, slantX = 0.0, slantY = 0.0;
            uint32_t opacity = 255;
            bool visible = true;
            int coordinate = 0;
            inline static std::array<int, 4> defaultOrder{ 0, 3, 2, 1 }; // of the players made from now on
            std::array<int, 4> order = defaultOrder;
            bool plain() const {
                static constexpr std::array<int, 4> usual{ 0, 3, 2, 1 };
                return zoomX == 1.0 && zoomY == 1.0 && slantX == 0.0 && slantY == 0.0 && opacity == 255 && visible && coordinate == 0 && order == usual;
            }
        };
        const RootLook &rootLook() const { return _look; }
        void setRootLook(const RootLook &look) {
            _look = look;
            applyPlace();
        }
        const RootPlace &place() const { return _place; } // as the script has set it
        // The motion with its layers; null when no file has one.
        core::MotionPlayer *model() {
            ensureMetadataLoaded();
            if(!_model) return nullptr;
            startMotion();
            return _model.get();
        }
        // After a script has set something in a layer.
        void layerChanged() {
            _modelMoved = true;
            _poseDirty = true;
        }
        tjs_int getTickCount() const { return _tickCount; }
        void setTickCount(double v) {
            _tickCount = static_cast<tjs_int>(v);
            if(auto *m = model()) {
                m->setTick(v * 60.0 / 1000.0);
                layerChanged();
            }
        }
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
            ensureMetadataLoaded();
            if(!_model) _motion = motion;
            _allplaying = (all != 0);
            _tickCount = 0;
            _lastTime = 0;
            if(_loadedStorage.IsEmpty()) {
                auto inst = _resourceManager.getInstanceFilesSnapshot();
                if(!inst.empty()) {
                    _loadedStorage = ttstr(inst.front().first.c_str());
                    _storageGuessed = true;
                }
            }
            ensureMetadataLoaded();
            if(_model) return playModel(motion, all);
            _psbImagesCached = false;
            _composited = false;
            _poseDirty = true;
            _lastBuiltVariables.clear();
            _poseGeneration = 0;
            _lastDrawnTarget = nullptr;
            _psbCacheRetries = 0;
            _failedFallbackKey.clear();
            cleanupTempLayer();
            buildButtonBounds(_loadedStorage);

            auto lower = motion.AsLowerCase();
            // Steady-state motions don't need to "play".
            // All other motions (transitions, effects, etc.) need to play.
            bool isSteadyState = (lower == TJS_W("normal") || lower == TJS_W("status") || _isEmoteModel);
            _playing = !isSteadyState;
        }
        void stop() {
            _playing = false;
            _allplaying = false;
            if(_model) _model->stop();
        }
        void progress(tjs_real delta) {
            if(EffectLog::on()) ++_logged.steps, _logged.ms += delta;
            _tickCount += static_cast<tjs_int>(delta);
            if(_tickCount > _lastTime) _lastTime = _tickCount;
            if(_playing && !_isEmoteModel && _tickCount >= 100) {
                _playing = false;
                _allplaying = false;
            }
            if(!_isEmoteModel) {
                // Pictures without a common texture are drawn as before; the motion has its clock.
                if(auto *m = model()) {
                    placeStage();
                    m->progress(delta > 0.0 ? delta * _speed : 0.0);
                }
                followCamera();
                return;
            }

            // What a character has besides its motion belongs to the core; it also sets the root.
            if(isCharacter()) _core.progress(delta > 0.0 ? delta * _speed : 0.0);
            else advance(delta > 0.0 ? delta * _speed * 60.0 / 1000.0 : 0.0);
            trace(delta);
            // A new picture only when it would look different. What swings moves the picture by a fraction of its value. However short the
            // step was: the parts of one figure may be several players, and none of them may stay behind.
            _poseDirty = _poseDirty || !_compositedEmoteBitmap || _clockMoved || posesDiffer();
        }
        // 0x10047c40: fills, or gives to a function, the places of the pictures that the last draw() put on the layer.
        // The original draws in two passes and forgets the places at the start of each, so those of the coarse
        // pictures are left; with "priorDraw" it never forgets.
        void clear(iTJSDispatch2 *target, const tTJSVariant &with) {
            if(!target || resolveRealLayer(target) != target) return;
            for(const auto &b : std::vector<std::array<double, 4>>(_drawnBoxes)) {
                tTJSVariant v[5] = { b[0], b[1], b[2] - b[0], b[3] - b[1], with };
                tTJSVariant *p[5] = { &v[0], &v[1], &v[2], &v[3], &v[4] };
                if(with.Type() != tvtObject) {
                    target->FuncCall(0, TJS_W("fillRect"), nullptr, nullptr, 5, p, target);
                } else {
                    tTJSVariantClosure function = with.AsObjectClosureNoAddRef();
                    function.FuncCall(0, nullptr, nullptr, nullptr, 4, p, nullptr);
                }
            }
        }
        void rememberPlaces(int width, int height) {
            if(!priorDraw) _drawnBoxes.clear();
            if(!priorDraw && std::none_of(_psbImages.begin(), _psbImages.end(), [](const PSBImageEntry &i) { return i.blend == core::kBlendPixelate; })) return;
            const RootPlace root = rootPlace();
            for(size_t i = 0; i < _psbImages.size() && i < _pose.pieces.size() && _drawnBoxes.size() < 4096; ++i) {
                if(!_psbImages[i].shown || (!priorDraw && _psbImages[i].blend != core::kBlendPixelate)) continue;
                const core::EmotePiece &piece = _pose.pieces[i];
                std::array<double, 4> b{ 1e300, 1e300, -1e300, -1e300 };
                const auto add = [&](const core::MotionPoint &p) {
                    const auto q = root.apply(core::MotionPoint{ p.x * piece.scale + piece.shift.x, p.y * piece.scale + piece.shift.y });
                    b = { std::fmin(b[0], q.x), std::fmin(b[1], q.y), std::fmax(b[2], q.x), std::fmax(b[3], q.y) };
                };
                // as for "bounds": a bent picture without a grid has the points of its patch
                const auto &n = *piece.node;
                if(!n.mesh.empty()) std::for_each(n.mesh.begin(), n.mesh.end(), add);
                else if(!n.control.empty()) std::for_each(n.control.begin(), n.control.end(), add);
                else std::for_each(n.corner.begin(), n.corner.end(), add);
                // the rectangle around it goes through the matrix, not the picture
                b = { std::floor(b[0]), std::floor(b[1]), std::ceil(b[2]), std::ceil(b[3]) };
                std::array<double, 4> on{ 1e300, 1e300, -1e300, -1e300 };
                for(int k = 0; k < 4; ++k) {
                    const auto q = fromRoot({ b[k & 1 ? 2 : 0], b[k & 2 ? 3 : 1] }, width, height);
                    on = { std::fmin(on[0], q.x), std::fmin(on[1], q.y), std::fmax(on[2], q.x), std::fmax(on[3], q.y) };
                }
                _drawnBoxes.push_back({ std::floor(on[0]), std::floor(on[1]), std::ceil(on[2]), std::ceil(on[3]) });
            }
        }

        void draw(iTJSDispatch2 *target) {
            _drew = true;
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

                // Also when nothing shows yet: what the target shows decides which particles go (0x1002f620).
                if(_compositedEmoteBitmap || !_psbImages.empty() || (_isEmoteModel && _model)) {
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

        // A character or another motion with textures: one after the other, each on the target
        // itself, and after(i) for each. So what a script draws there can be hidden by the next
        // picture, as in the original (0x1004e520). Slow: only for lines around the pictures.
        // False when it cannot be done.
        bool drawApart(iTJSDispatch2 *target, const std::function<void(size_t)> &after) {
            ensureMetadataLoaded();
            if(!_isEmoteModel || !EmoteGpuCompositor::available() || !model()) return false;
            iTJSDispatch2 *layer = resolveRealLayer(target);
            tTJSNI_BaseLayer *base = nullptr;
            if(!layer || TJS_FAILED(layer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, (iTJSNativeInstance **)&base)) ||
               !base || !base->MainImage) return false;
            const FaceKept face(base);
            const int width = base->MainImage->GetWidth(), height = base->MainImage->GetHeight();
            const tTVPRect whole(0, 0, width, height);
            SeparateLayerAdaptor *const separate = layer != target ? ncbInstanceAdaptor<SeparateLayerAdaptor>::GetNativeInstance(target) : nullptr;
            if(separate) emptySeparate(*separate, base);
            _effectGrid = lookAt(width, height);
            settle();
            collectPose();
            rememberPlaces(width, height);
            EmoteGpuCompositor::Nearest nearest(_completionType == 0);
            const EmoteGpuCompositor::Layers layers(separate != nullptr);
            const size_t count = _psbImages.size();
            _spriteMeshes.resize(count);
            std::vector<EmoteTriangles> on(count);
            for(size_t i = 0; i < count; ++i) {
                const auto &img = _psbImages[i];
                if(!img.atlas) continue;
                _spriteMeshes[i].update(_pose.pieces[i], { img.sx, img.sy, img.width, img.height });
                on[i] = _spriteMeshes[i].tris;
                for(auto &p : on[i].dst) {
                    const auto q = onLayer({ p.x, p.y }, width, height);
                    p = tTVPPointD{ q.x, q.y };
                }
            }
            // what the rectangle of a picture lets through
            const auto within = [&](const PSBImageEntry &img) {
                tTVPRect box = whole;
                if(!img.cut) return box;
                double l = 1e6, t = 1e6, r = -1e6, b = -1e6;
                for(int i = 0; i < 4; ++i) {
                    const auto q = onLayer({ img.rect[i & 1 ? 2 : 0], img.rect[i & 2 ? 3 : 1] }, width, height);
                    l = std::min(l, q.x), r = std::max(r, q.x), t = std::min(t, q.y), b = std::max(b, q.y);
                }
                const tTVPRect cut(static_cast<int>(std::floor(l)), static_cast<int>(std::floor(t)), static_cast<int>(std::ceil(r)),
                                   static_cast<int>(std::ceil(b)));
                if(!TVPIntersectRect(&box, box, cut)) box = tTVPRect(0, 0, 0, 0);
                return box;
            };
            // Only what a picture touches is drawn again: everything else keeps its pixels exactly.
            tTVPRect part = whole;
            const auto touches = [&](size_t i) {
                double l = 1e6, t = 1e6, r = -1e6, b = -1e6;
                for(const auto &p : on[i].dst) l = std::min(l, p.x), r = std::max(r, p.x), t = std::min(t, p.y), b = std::max(b, p.y);
                const tTVPRect box(static_cast<int>(std::floor(l)) - 1, static_cast<int>(std::floor(t)) - 1, static_cast<int>(std::ceil(r)) + 1,
                                   static_cast<int>(std::ceil(b)) + 1);
                part = within(_psbImages[i]);
                return !on[i].dst.empty() && TVPIntersectRect(&part, part, box) != 0;
            };
            const auto put = [&](size_t i, tTVPBaseBitmap *dst, int opacity) {
                const auto &img = _psbImages[i];
                tTVPRect box = within(img);
                if(img.atlas && TVPIntersectRect(&box, box, part))
                    EmoteGpuCompositor::drawPremultiplied(dst, box, img.atlas, on[i], opacity);
            };
            std::unique_ptr<tTVPBaseBitmap> picture, shape, all, before;
            // content times the shapes of the clip and of those around it
            const auto cutBy = [&](int clip, tTVPBaseBitmap *content) {
                for(int c = clip; c >= 0; c = _pose.clips[c].parent) {
                    clearBitmap(shape, whole);
                    EmoteGpuCompositor::Hard hard(maskMode == 0);
                    for(int m : _pose.clips[c].masks) put(m, shape.get(), 255);
                    if(_pose.clips[c].ramped) {
                        clearBitmap(_rawShape, whole);
                        std::swap(shape, _rawShape);
                        rampShape(shape.get(), _rawShape.get(), whole, _pose.clips[c]);
                    }
                    EmoteGpuCompositor::multiplyByAlpha(content, part, shape.get(), _pose.clips[c].outside);
                }
            };
            for(const bool coarse : { false, true }) { // the coarse picture shows what all others have drawn
                for(size_t i = 0; i < count; ++i) {
                    const auto &img = _psbImages[i];
                    if(!img.shown || (img.blend == core::kBlendPixelate) != coarse) continue;
                    if(!img.atlas || !touches(i)) {
                        after(i);
                        continue;
                    }
                    if(img.blend == core::kBlendNormal) {
                        clearBitmap(picture, whole);
                        put(i, picture.get(), img.opacity);
                        cutBy(img.clip, picture.get());
                        EmoteGpuCompositor::overLayer(base->MainImage, part, picture.get(), wholeTint(), isOpaque(base));
                    } else {
                        const EmoteGpuCompositor::Straight straight(true, isOpaque(base));
                        const bool cut = img.clip >= 0 && !coarse; // no mask cuts the coarse picture in the original, neither here nor in one picture
                        clearBitmap(all, whole);
                        EmoteGpuCompositor::copyPixels(all.get(), whole, base->MainImage);
                        if(cut) {
                            clearBitmap(before, whole);
                            EmoteGpuCompositor::copyRect(before.get(), part, all.get());
                        }
                        { // the target takes the place of the composite
                            tTVPBaseBitmap *const kept = std::exchange(_compositedEmoteBitmap, all.get());
                            const float x = std::exchange(_modelMinX, 0.0f), y = std::exchange(_modelMinY, 0.0f);
                            drawEffect(img, on[i], part);
                            _compositedEmoteBitmap = kept;
                            _modelMinX = x, _modelMinY = y;
                        }
                        if(cut) {
                            clearBitmap(picture, whole);
                            picture->Fill(whole, 0xFFFFFFFF);
                            cutBy(img.clip, picture.get());
                            EmoteGpuCompositor::keepWithin(all.get(), part, picture.get(), before.get(), false);
                        }
                        EmoteGpuCompositor::copyPixels(base->MainImage, part, all.get());
                    }
                    base->SetImageModified(true);
                    after(i);
                }
            }
            base->SetImageModified(true);
            base->Update(whole);
            if(separate) separate->drawn = whole;
            if(base->GetParent() && base->GetParent()->GetType() == ltBinder) base->GetParent()->SetCallOnPaint(true);
            _lastDrawnTarget = nullptr;
            _poseDirty = true; // the composite does not show this
            return true;
        }
        const core::EmotePose &pose() const { return _pose; }

    protected:
        bool _character = false; // Motion.EmotePlayer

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
            std::array<uint32_t, 4> color{}; // of the corners, when it is not drawn as it is
            bool cut = false; // to a rectangle of the model: left, top, right, bottom
            std::array<double, 4> rect{};
        };

        // Where the pixels of the target lie in the model: mosaics are made of those.
        struct EffectGrid {
            int width = 0, height = 0;           // of the target
            EmoteMesh::Place place;              // of the model on it
            bool operator==(const EffectGrid &o) const { return width == o.width && height == o.height && place == o.place; }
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
            // The motion may have moved it since, with a track of its own.
            if(it->second == value && (!_model || _model->variableNamed(name) == value)) return;
            it->second = value;
            if(_model) _model->setVariable(name, value);
            _modelMoved = true;
        }
        void setRootCoord(double x, double y) override {
            _place.x = x;
            _place.y = y;
            applyPlace();
        }
        void setRootScale(double scale) override {
            if(scale > 0.001) _place.scale = static_cast<float>(scale);
            applyPlace();
        }
        void setRootAngle(double degrees) override {
            _place.degrees = degrees;
            if(_model && _model->turns()) _model->setAngle(degrees);
            applyPlace();
        }
        // Most motions only move with their player, and that costs nothing when it is done to the finished
        // picture. Those of dependsOnPlace() get the place into the model, where the original has it.
        void applyPlace() {
            RootPlace seen = _place;
            // A motion with several directions does not turn, it shows another one (0x10031ed0).
            if(_model && _model->turns()) seen.degrees = 0.0;
            _placeInModel = _placeInModel || !_look.plain() || stereovision;
            if(_model && _placeInModel) {
                auto &own = _model->root().own;
                const auto before = own;
                auto &root = _model->root();
                if(root.coordinate != _look.coordinate || !std::equal(_look.order.begin(), _look.order.end(), std::begin(root.order))) {
                    root.poked = root.poked || root.coordinate == _look.coordinate; // not for this one, 0x10030730
                    root.coordinate = _look.coordinate;
                    std::copy(_look.order.begin(), _look.order.end(), std::begin(root.order));
                }
                own.slantX = _look.slantX;
                own.slantY = _look.slantY;
                own.opacity = _look.opacity;
                own.branchVisible = _look.visible;
                own.x = seen.x;
                own.y = seen.y;
                own.zoomX = seen.scale * _look.zoomX;
                own.zoomY = seen.scale * _look.zoomY;
                own.angle = seen.degrees;
                own.flipX = seen.flipX;
                own.flipY = seen.flipY;
                if(!(own == before) || root.poked) layerChanged();
                seen = RootPlace();
            }
            const float turned = static_cast<float>(seen.degrees * 3.141592653589793 / 180.0);
            if(_model && !_placeInModel && (_coordX != seen.x || _coordY != seen.y || _emoteRenderScale != static_cast<float>(seen.scale) ||
                                            _emoteRotateRad != turned || _flipX != seen.flipX || _flipY != seen.flipY)) _model->placedOutside();
            _coordX = seen.x;
            _coordY = seen.y;
            _emoteRenderScale = static_cast<float>(seen.scale);
            _emoteRotateRad = turned;
            _flipX = seen.flipX;
            _flipY = seen.flipY;
        }
        void setRootFlipX(bool flip) override { setFlip(flip, _place.flipY); }
        void setRootColor(uint32_t color) override {
            if(_tint == color) return;
            _tint = color;
            if(_tintsPieces) _poseDirty = true;
        }
        // The colour of the whole motion can be laid on the finished picture. But when pictures have
        // colours or blend modes of their own, or it is transparent, each of them must take it before its colours
        // are cut off at white (0x10048640). Then nothing is left for the whole.
        bool _tintsPieces = false;
        uint32_t wholeTint() const { return _tintsPieces ? 0xFF808080u : _tint; }
        void takePose() {
            _tintsPieces = false;
            _model->setColor(0xFF808080u);
            _pose.take(*_model);
            rampClips();
            if(_tint == 0xFF808080u) return;
            if((_tint >> 24) == 0xFF && std::none_of(_pose.pieces.begin(), _pose.pieces.end(), [](const auto &p) { return p.colored() || p.blend() != core::kBlendNormal; })) return;
            _tintsPieces = true;
            _model->setColor(_tint);
            _pose.take(*_model);
            rampClips();
        }
        // Shapes fade only when they count by their alpha (0x100268b0).
        void rampClips() {
            for(auto &c : _pose.clips) {
                if(!c.ramped) continue;
                c.ramped = maskMode == 1;
                c.reversed = c.ramped && c.outside;
                if(c.ramped) c.outside = false;
                else c.scale = 1.0f, c.offset = 0.0f;
            }
            if(_rawShape && std::none_of(_pose.clips.begin(), _pose.clips.end(), [](const auto &c) { return c.ramped; })) _rawShape.reset();
        }
        static void rampShape(tTVPBaseBitmap *to, tTVPBaseBitmap *shape, const tTVPRect &rect, const core::EmoteClip &clip) {
            if(EmoteGpuCompositor::available()) return EmoteGpuCompositor::ramp(to, rect, shape, clip.scale, clip.offset, clip.reversed);
            for(int y = rect.top; y < rect.bottom; ++y) {
                auto *d = reinterpret_cast<uint32_t *>(to->GetScanLineForWrite(y));
                const auto *s = reinterpret_cast<const uint32_t *>(shape->GetScanLine(y));
                for(int x = rect.left; x < rect.right; ++x) {
                    const uint32_t m = clip.reversed ? 255u - (s[x] >> 24) : s[x] >> 24;
                    const float v = std::max(0.0f, std::min(255.0f, (static_cast<float>(m) / 255.0f * clip.scale + clip.offset) * 255.0f));
                    d[x] = static_cast<uint32_t>(v) * 0x01010101u;
                }
            }
        }
        // 0x1006d330: the camera of a character is the matrix of the script (0x10048580)
        void setCamera(double m11, double m21, double m12, double m22, double x, double y) override {
            setDrawAffineTranslateMatrix(m11, m21, m12, m22, x, y);
        }
        void advance(double frames) override {
            startMotion();
            if(!_model || !(_modelMoved || _model->clocked())) {
                if(_model) _model->skipped();
                return;
            }
            EmoteProfile::Scope prof(EmoteProfile::Collect);
            _modelMoved = false;
            // Time alone moves some motions. Most of the time it does not: a layer rests between two
            // keyframes without a tween, and then there is nothing to draw again.
            const uint64_t before = _model->world().timely, changes = _model->world().changes;
            placeStage();
            _model->frameProgress(frames);
            // What looks along its own way looks elsewhere when it has stopped: only a step that changed nothing is the last.
            _modelMoved = _model->world().changes != changes;
            if(_model->world().timely != before) _clockMoved = true;
            followCamera();
        }
        // 0x1006d030. The model itself stands at its origin; where the script puts it counts here.
        bool pointOf(const std::string &layer, double &x, double &y) override {
            const auto *n = _model ? _model->findDeep(layer) : nullptr;
            // Nothing hangs on a layer that has no keyframe now, not even on the layer above it.
            if(!n || n->type != core::MotionPlayer::Shape || n->shape != 0 || n->current().empty) return false;
            const double lx = (_flipX ? -n->point[0] : n->point[0]) * _emoteRenderScale;
            const double ly = (_flipY ? -n->point[1] : n->point[1]) * _emoteRenderScale;
            const double c = motion::core::motionCos(static_cast<double>(_emoteRotateRad)), s = motion::core::motionSin(static_cast<double>(_emoteRotateRad));
            x = _coordX + lx * c - ly * s;
            y = _coordY + lx * s + ly * c;
            return true;
        }
        bool hasVariable(const std::string &name) const override { return _model && _model->drives(name); }
        double variable(const std::string &name) const override { return _model ? _model->variable(name) : 0.0; }
        bool variableRange(const std::string &name, core::EmoteRange &range) const override {
            double lo = range.min, hi = range.max;
            if(_model) _model->variableRange(name, lo, hi);
            if(!(lo <= hi)) return false;
            range.min = lo, range.max = hi;
            return true;
        }

        // The motion that the script has set before there was a model.
        void startMotion() {
            if(_motionStarted || !_model) return;
            _motionStarted = true;
            _model->setChara(_chara.AsStdString());
            applyPlace();
            if(!_motion.IsEmpty()) playModel(std::exchange(_motion, ttstr()), core::MotionPlayer::Force);
        }
        // 0x1005b4d0
        void playModel(const ttstr &name, int flags) {
            _motionStarted = _modelMoved = _poseDirty = true;
            // The angle becomes the direction or the other way round, 0x1005b610.
            double &angle = _model->root().own.angle;
            angle = _place.degrees;
            _model->play(name.AsStdString(), flags);
            _place.degrees = _model->angle();
            angle = 0.0;
            applyPlace();
            _tickCount = 0;
            _key = _model->file().empty() ? tTJSVariant() : tTJSVariant(TVPGetPlacedPath(ttstr(_model->file().c_str())));
        }
        static bool hasPictures(const PSB::PSBFile &file) {
            const auto groups = file.getStructure()->root()["source"];
            for(size_t i = 0; i < groups.size(); ++i) {
                const auto group = groups.entry(i).second, icons = group["icon"];
                if(group["texture"].type() == core::PsbValue::Dict || (icons.size() && icons.entry(0).second["pixel"].type() != core::PsbValue::Void)) return true;
            }
            return false;
        }
        // The original looks for a motion in what the manager has at that moment, 0x10064560: files may come after the player.
        void takeNewFiles() {
            _seenFiles = _resourceManager.version();
            if(!(_loadedStorage.IsEmpty() || _storageGuessed)) return;
            for(auto &f : _resourceManager.getInstanceFilesSnapshot()) {
                if(!f.second || !f.second->getStructure() ||
                   std::any_of(_emoteModelFiles.begin(), _emoteModelFiles.end(), [&](const auto &g) { return g.second == f.second; })) continue;
                _library.add(f.first, f.second->getStructure());
                _isEmoteModel = _isEmoteModel || hasPictures(*f.second);
                _emoteModelFiles.push_back(std::move(f));
                _placeInModel = _placeInModel || _library.dependsOnPlace();
            }
        }

        void closeModel() {
            if(_model) { // the next one shows them again
                _chara = ttstr(_model->charaGiven().c_str());
                _motion = ttstr(_model->motionGiven().c_str());
            }
            _model.reset(); // it reads the files
            _library.clear();
            _pose = {};
            _emoteModelFiles.clear();
            _modelVariables.clear();
            _motionStarted = false;
        }

        void ensureMetadataLoaded() {
            if(_metadataLoaded && (_model || _seenFiles == _resourceManager.version())) {
                if(_seenFiles != _resourceManager.version()) takeNewFiles();
                return;
            }

            closeModel();
            _seenFiles = _resourceManager.version();
            // A guess names one file only, and a character is often made of several: the original looks in all of the manager.
            if(!_loadedStorage.IsEmpty() && !_storageGuessed) {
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

            // a model: pictures and motions, in one file or in several
            bool textures = false, motions = false;
            _emoteModelFiles.erase(std::remove_if(_emoteModelFiles.begin(), _emoteModelFiles.end(),
                                                  [](const auto &f) { return !f.second || !f.second->getStructure(); }),
                                   _emoteModelFiles.end());
            for(const auto &[name, file] : _emoteModelFiles) {
                textures = textures || hasPictures(*file);
                motions = motions || file->getStructure()->root()["object"].size() > 0;
                _library.add(name, file->getStructure());
            }
            _isEmoteModel = textures && motions;
            _metadataLoaded = true;
            if(motions) {
                _model = std::make_unique<core::MotionPlayer>(_library);
                _model->world().random = [this] { return scriptRandom(); };
                _model->world().takeNumber = [m = _resourceManager] { return static_cast<int64_t>(m.requireLayerId()); };
                _model->world().giveNumber = [m = _resourceManager](int64_t n) { m.releaseLayerId(n); };
                if(hookModel) hookModel(*this);
                _model->world().meshDivisionRatio = meshDivisionRatio;
                _placeInModel = _library.dependsOnPlace();
                _model->setFile(_key.Type() == tvtVoid ? std::string() : _resourceManager.nameOf(ttstr(_key)));
            }
            // A character of the original has timelines and controls only after the script has asked for them.
            static const auto nothing = std::make_shared<const core::EmoteModelMetadata>();
            _core.initPhysics(isCharacter() && !_physicsGiven ? nothing : physics());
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

        static void harden(tTVPBaseBitmap *shape) {
            for(tjs_uint y = 0; y < shape->GetHeight(); ++y) {
                auto *row = reinterpret_cast<uint32_t *>(shape->GetScanLineForWrite(y));
                for(tjs_uint x = 0; x < shape->GetWidth(); ++x) row[x] = (row[x] >> 24) >= 0x40 ? 0xFFFFFFFFu : 0u;
            }
        }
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

        // content as it was before, but for what the shape lets through
        static void keepWithin(tTVPBaseBitmap *content, tTVPBaseBitmap *shape, tTVPBaseBitmap *before,
                               const tTVPRect &rect, bool outside) {
            if(EmoteGpuCompositor::available()) {
                EmoteGpuCompositor::keepWithin(content, rect, shape, before, outside);
                return;
            }
            for(int y = rect.top; y < rect.bottom; ++y) {
                auto *c = reinterpret_cast<uint32_t *>(content->GetScanLineForWrite(y));
                const auto *s = reinterpret_cast<const uint32_t *>(shape->GetScanLine(y));
                const auto *b = reinterpret_cast<const uint32_t *>(before->GetScanLine(y));
                for(int x = rect.left; x < rect.right; ++x) {
                    const uint32_t m = outside ? 255u - (s[x] >> 24) : s[x] >> 24;
                    // straight alpha: the colours count as much as they cover
                    const uint32_t ca = (c[x] >> 24) * m, ba = (b[x] >> 24) * (255u - m), all = ca + ba;
                    if(!all) {
                        c[x] = 0;
                        continue;
                    }
                    uint32_t out = ((all + 127u) / 255u) << 24;
                    for(int shift = 0; shift < 24; shift += 8) {
                        const uint64_t v = static_cast<uint64_t>(c[x] >> shift & 0xFFu) * ca + static_cast<uint64_t>(b[x] >> shift & 0xFFu) * ba;
                        out |= static_cast<uint32_t>((v + all / 2) / all) << shift;
                    }
                    c[x] = out;
                }
            }
        }

        // The composite is a picture of the whole target.
        void compositeAsTarget(int width, int height) {
            _compBoundsValid = false;
            _modelMinX = _modelMinY = 0.0f;
            _modelWidth = static_cast<float>(width);
            _modelHeight = static_cast<float>(height);
            if(_compositedEmoteBitmap && static_cast<int>(_compositedEmoteBitmap->GetWidth()) == width &&
               static_cast<int>(_compositedEmoteBitmap->GetHeight()) == height) return;
            delete _compositedEmoteBitmap;
            _compositedEmoteBitmap = nullptr;
            _compositedEmoteBitmap = new tTVPBaseBitmap(width, height, 32);
        }
        // What lies around a rectangle of the model on the target.
        static std::array<double, 4> around(const std::array<double, 4> &r, const EmoteMesh::Place &place) {
            std::array<double, 4> on{ 1e300, 1e300, -1e300, -1e300 };
            for(int k = 0; k < 4; ++k) {
                const auto q = place.of(r[k & 1 ? 2 : 0], r[k & 2 ? 3 : 1]);
                on = { std::fmin(on[0], q.x), std::fmin(on[1], q.y), std::fmax(on[2], q.x), std::fmax(on[3], q.y) };
            }
            return on;
        }
        // Whether a layer shows what lies below it in another way, instead of mixing its own colours with it.
        static bool replacesBelow(int blend) {
            return blend == core::kBlendPixelate || blend == core::kBlendMosaic || blend == core::kBlendBlur;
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
                        x.blend == y.blend && x.blendParam == y.blendParam && x.cut == y.cut && x.rect == y.rect && x.color == y.color;
                });
        }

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
        // Lists of compositeSprites(). They keep their memory from one picture to the next.
        struct CompositeLists {
            std::vector<Bounds> shapes;
            std::vector<int> clipOf, softClip;
            std::vector<tTVPBaseBitmap *> pathShapes;
            std::vector<char> shown;
            std::vector<double> state;
            std::vector<std::pair<const core::EmoteCut *, tTVPBaseBitmap *>> contents, effectShapes;
            std::vector<tTVPBaseBitmap *> directShapes;
        };
        static tTVPBaseBitmap *bitmapOf(const std::vector<std::pair<const core::EmoteCut *, tTVPBaseBitmap *>> &list, const core::EmoteCut *cut) {
            for(const auto &e : list) {
                if(e.first == cut) return e.second;
            }
            return nullptr;
        }
        void compositeSprites() {
            const size_t count = _psbImages.size();
            const bool sameSprites = _spriteMeshes.size() == count;
            _spriteMeshes.resize(count);

            // 1. Geometry and exact (post-deformation) bounds.
            const bool effects = std::any_of(_psbImages.begin(), _psbImages.end(), [](const PSBImageEntry &i) {
                return i.shown && i.blend != core::kBlendNormal;
            });
            // Cells and blurs follow the pixels of the target, however the model is turned or scaled. With one of them
            // the composite is the target itself, and so it is when something that effects change is there already.
            const bool content = effects && _content;
            // On the target itself, as the original draws: each picture is filtered once, and no more is drawn than can be seen.
            const bool onTarget = content || PERF_SWITCH("ontarget", 1) || std::any_of(_psbImages.begin(), _psbImages.end(), [](const PSBImageEntry &i) {
                return i.shown && replacesBelow(i.blend);
            });
            const EmoteMesh::Place *onto = onTarget ? &_effectGrid.place : nullptr;
            bool changed = !sameSprites || (effects && _asLayers != _compositedAsLayers) || !_compositedEmoteBitmap || content || onTarget != _onTarget ||
                (maskMode != _compositedMaskMode && !_pose.clips.empty()) ||
                (onTarget ? !(_effectGrid == _compositedGrid) : !_compBoundsValid) || !sameLook(_psbImages, _compositedImages) || !(_pose.clips == _compositedClips);
            for(size_t i = 0; i < count; ++i) {
                const auto &img = _psbImages[i];
                if(!img.atlas) continue;
                if(_spriteMeshes[i].update(_pose.pieces[i], { img.sx, img.sy, img.width, img.height }, onto)) changed = true;
            }
            _hasEffects = effects;
            if(_onTarget && !onTarget) freeEffectBitmaps();
            _onTarget = onTarget;
            if(!changed) return; // the bitmap already shows this pose
            _compositedGrid = _effectGrid;
            _compositedAsLayers = _asLayers;
            _compositedMaskMode = maskMode;
            const auto rectangle = [&](const PSBImageEntry &img) { return onTarget ? around(img.rect, *onto) : img.rect; };
            _compositedImages = _psbImages;
            _compositedClips = _pose.clips;

            const auto there = [&](size_t i) { return _psbImages[i].atlas && !_spriteMeshes[i].empty(); };
            auto &shapes = _lists.shapes;
            shapes.assign(_pose.clips.size(), Bounds());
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
            auto &clipOf = _lists.clipOf;
            auto &shown = _lists.shown;
            clipOf.assign(count, 0);
            shown.assign(count, 0);
            for(size_t i = 0; i < count; ++i) {
                clipOf[i] = _psbImages[i].clip;
                shown[i] = _psbImages[i].shown && there(i);
                for(int c = clipOf[i]; c >= 0; c = _pose.clips[c].parent) {
                    if(_pose.clips[c].bounded() && shapes[c].empty()) shown[i] = false;
                }
                if(!shown[i]) continue;
                if(_psbImages[i].cut) { // no more than its rectangle lets through
                    const auto c = rectangle(_psbImages[i]);
                    Bounds b;
                    b.add(_spriteMeshes[i]);
                    b.left = std::max(b.left, c[0]), b.top = std::max(b.top, c[1]);
                    b.right = std::min(b.right, c[2]), b.bottom = std::min(b.bottom, c[3]);
                    if(b.empty()) {
                        shown[i] = false;
                        continue;
                    }
                    all.left = std::min(all.left, b.left), all.top = std::min(all.top, b.top);
                    all.right = std::max(all.right, b.right), all.bottom = std::max(all.bottom, b.bottom);
                    continue;
                }
                all.add(_spriteMeshes[i]);
            }
            if(onTarget) {
                all.left = std::max(all.left, 0.0), all.top = std::max(all.top, 0.0);
                all.right = std::min(all.right, static_cast<double>(_effectGrid.width));
                all.bottom = std::min(all.bottom, static_cast<double>(_effectGrid.height));
            }
            _shownOnTarget = tTVPRect(0, 0, 0, 0);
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
            if(onTarget) {
                compositeAsTarget(_effectGrid.width, _effectGrid.height);
                _shownOnTarget = tTVPRect(static_cast<int>(std::floor(all.left)), static_cast<int>(std::floor(all.top)),
                                          static_cast<int>(std::ceil(all.right)), static_cast<int>(std::ceil(all.bottom)));
            }
            else ensureCompositeBitmap(static_cast<float>(all.left), static_cast<float>(all.top),
                                       static_cast<float>(all.right), static_cast<float>(all.bottom));
            const core::EmoteBox area{ 0, 0, static_cast<int>(_compositedEmoteBitmap->GetWidth()),
                                       static_cast<int>(_compositedEmoteBitmap->GetHeight()) };
            const tTVPRect compClip = rectOf(area);
            // where the rectangle of a sprite lets something through
            const auto within = [&](const PSBImageEntry &img, const core::EmoteBox &box) {
                if(!img.cut) return box;
                const auto side = [](double v) { return static_cast<int>(std::max(-1e6, std::min(1e6, v))); };
                const auto r = rectangle(img);
                return box.in({ side(std::floor(r[0] - _modelMinX)), side(std::floor(r[1] - _modelMinY)),
                                side(std::ceil(r[2] - _modelMinX)), side(std::ceil(r[3] - _modelMinY)) });
            };
            std::vector<core::EmoteBox> boxes;
            boxes.reserve(shapes.size());
            for(const auto &b : shapes) boxes.push_back(onComposite(b));
            core::EmoteCutter cutter(_pose.clips, std::move(boxes));
            // Shapes that count by their alpha cut each picture for itself: those need no bitmap between.
            const bool soft = maskMode == 1 && EmoteGpuCompositor::available();
            auto &softClip = _lists.softClip;
            softClip.assign(count, -1);
            for(size_t i = 0; soft && i < count; ++i) {
                if(shown[i] && _psbImages[i].blend == core::kBlendNormal) softClip[i] = std::exchange(clipOf[i], -1);
            }
            std::vector<core::EmoteCut> cuts = cutter.split(clipOf, shown, area, soft);

            // Neighbours from the same atlas go to the GPU in one draw call.
            tTVPBaseBitmap *batchDst = nullptr, *batchAtlas = nullptr, *batchMask = nullptr;
            tTVPRect batchClip;
            int batchOpacity = 0, batchBlend = core::kBlendNormal;
            // Over what the target shows already the composite holds its pixels as they are, straight. On an opaque target pictures are laid
            // over them as over premultiplied ones: the original does not weigh the colours below by their alpha. Else it does, and the pictures
            // that only lie over it are gathered in another bitmap first, which is laid over it when something is to change what is below.
            const EmoteGpuCompositor::Straight straight(content, _opaqueTarget);
            const bool gathers = content && !_opaqueTarget;
            if(gathers) clearBitmap(_gathered, compClip);
            else _gathered.reset();
            tTVPRect gathered(0, 0, 0, 0);
            const auto gather = [&](tTVPBaseBitmap *dst, const tTVPRect &rect) {
                if(!gathers || dst != _compositedEmoteBitmap) return dst;
                if(gathered.is_empty()) gathered = rect;
                else gathered = tTVPRect(std::min(gathered.left, rect.left), std::min(gathered.top, rect.top),
                                         std::max(gathered.right, rect.right), std::max(gathered.bottom, rect.bottom));
                return _gathered.get();
            };
            auto flush = [&] {
                if(batchDst) {
                    if(batchMask)
                        EmoteGpuCompositor::drawMasked(batchDst, batchClip, batchAtlas, _scratchTris, batchOpacity, batchMask);
                    else if(batchBlend == core::kBlendNormal)
                        EmoteGpuCompositor::drawPremultiplied(batchDst, batchClip, batchAtlas, _scratchTris, batchOpacity);
                    else
                        EmoteGpuCompositor::blendColours(batchDst, batchClip, batchAtlas, _scratchTris, batchOpacity, batchBlend);
                }
                batchDst = nullptr;
                _scratchTris.clear();
            };
            const auto settleBelow = [&] {
                flush();
                if(gathered.is_empty()) return;
                EmoteGpuCompositor::overLayer(_compositedEmoteBitmap, gathered, _gathered.get(), 0xFF808080, false);
                _gathered->Fill(gathered, 0);
                gathered = tTVPRect(0, 0, 0, 0);
            };
            // box: what may be drawn to, on the composite. at: where dst lies on it.
            auto drawSprite = [&](size_t i, tTVPBaseBitmap *dst, const core::EmoteBox &outer, const core::EmoteBox &at,
                                  int opacity, int blend = core::kBlendNormal, tTVPBaseBitmap *mask = nullptr) {
                const auto &img = _psbImages[i];
                const core::EmoteBox box = within(img, outer);
                if(opacity <= 0 || !there(i) || box.empty()) return;
                const bool gpu = EmoteGpuCompositor::available();
                const tTVPRect clip(box.left - at.left, box.top - at.top, box.right - at.left, box.bottom - at.top);
                if(gathers && dst == _compositedEmoteBitmap) {
                    if(blend != core::kBlendNormal) settleBelow();
                    else {
                        Bounds b;
                        b.add(_spriteMeshes[i]);
                        tTVPRect touched(static_cast<int>(std::floor(std::max(-1e6, b.left - _modelMinX))) - 1,
                                         static_cast<int>(std::floor(std::max(-1e6, b.top - _modelMinY))) - 1,
                                         static_cast<int>(std::ceil(std::min(1e6, b.right - _modelMinX))) + 1,
                                         static_cast<int>(std::ceil(std::min(1e6, b.bottom - _modelMinY))) + 1);
                        if(!TVPIntersectRect(&touched, touched, clip)) return;
                        dst = gather(dst, touched);
                    }
                }
                if(!gpu || batchDst != dst || batchAtlas != img.atlas || batchOpacity != opacity || batchBlend != blend || batchMask != mask || !(batchClip == clip) ||
                   _scratchTris.dst.size() + _spriteMeshes[i].tris.dst.size() > EmoteTriangles::kMaxPoints)
                    flush();
                const double ox = _modelMinX + at.left, oy = _modelMinY + at.top;
                const EmoteTriangles &tris = _spriteMeshes[i].tris;
                const size_t begin = _scratchTris.dst.size();
                _scratchTris.src.insert(_scratchTris.src.end(), tris.src.begin(), tris.src.end());
                _scratchTris.dst.insert(_scratchTris.dst.end(), tris.dst.begin(), tris.dst.end());
                const size_t indices = _scratchTris.index.size();
                _scratchTris.index.resize(indices + tris.index.size());
                for(size_t k = 0; k < tris.index.size(); ++k) _scratchTris.index[indices + k] = static_cast<tjs_uint16>(begin + tris.index[k]);
                for(size_t k = begin; k < _scratchTris.dst.size(); ++k) {
                    _scratchTris.dst[k].x -= ox;
                    _scratchTris.dst[k].y -= oy;
                }
                if(gpu) {
                    batchDst = dst;
                    batchAtlas = img.atlas;
                    batchClip = clip;
                    batchOpacity = opacity;
                    batchBlend = blend;
                    batchMask = mask;
                } else {
                    drawTrianglesSoftware(dst, clip, img.atlas, img, _scratchTris.flat(), opacity);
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
                auto &state = _lists.state;
                state.assign({ static_cast<double>(maskMode), _modelMinX, _modelMinY, static_cast<double>(box.left), static_cast<double>(box.top),
                               static_cast<double>(box.right), static_cast<double>(box.bottom) });
                const core::EmoteClip *const ramp = clips.size() == 1 && _pose.clips[clips[0]].ramped ? &_pose.clips[clips[0]] : nullptr;
                if(ramp) state.insert(state.end(), { ramp->reversed ? -1.0 : 1.0, ramp->scale, ramp->offset });
                for(int c : clips) {
                    for(int m : _pose.clips[c].masks) {
                        if(!there(m)) continue;
                        state.push_back(static_cast<double>(_spriteMeshes[m].revision));
                        if(_psbImages[m].cut) state.insert(state.end(), _psbImages[m].rect.begin(), _psbImages[m].rect.end());
                    }
                }
                if(shape.bitmap && shape.state == state) return shape.bitmap.get();
                const tTVPRect all = rectOf({ 0, 0, box.right - box.left, box.bottom - box.top });
                clearBitmap(shape.bitmap, all);
                if(ramp) clearBitmap(_rawShape, all);
                {
                    EmoteGpuCompositor::Hard hard(maskMode == 0);
                    for(int c : clips) {
                        for(int m : _pose.clips[c].masks) drawSprite(m, ramp ? _rawShape.get() : shape.bitmap.get(), box, box, 255);
                    }
                    flush();
                }
                if(ramp) rampShape(shape.bitmap.get(), _rawShape.get(), all, *ramp);
                if(maskMode == 0 && !EmoteGpuCompositor::available()) harden(shape.bitmap.get());
                shape.state = state;
                return shape.bitmap.get();
            };

            // 2. What shapes cut, from the innermost outwards.
            auto &contents = _lists.contents;
            contents.clear();
            auto place = [&](const core::EmoteCut &cut, tTVPBaseBitmap *dst, const core::EmoteBox &at) {
                const tTVPBaseBitmap *content = bitmapOf(contents, &cut);
                if(!content) return;
                flush();
                const tTVPRect from = rectOf({ 0, 0, cut.box.right - cut.box.left, cut.box.bottom - cut.box.top });
                const int x = cut.box.left - at.left, y = cut.box.top - at.top;
                dst = gather(dst, tTVPRect(x, y, x + from.right, y + from.bottom));
                if(EmoteGpuCompositor::available())
                    EmoteGpuCompositor::copyOver(dst, rectOf({ 0, 0, at.right - at.left, at.bottom - at.top }), x, y, content, from);
                else
                    dst->Blt(x, y, content, from, bmAlphaOnAlpha, 255);
            };
            const auto prepareIn = [&](const auto &self, const core::EmoteCut &cut, size_t level) -> void {
                if(cut.box.empty()) return;
                for(const auto &c : cut.inner) self(self, c, level + 1);
                tTVPBaseBitmap *shape = shapeOf(cut.clips, cut.box);
                if(_usedCutBitmaps == _cutBitmaps.size()) _cutBitmaps.emplace_back();
                auto &content = _cutBitmaps[_usedCutBitmaps++];
                const tTVPRect whole = rectOf({ 0, 0, cut.box.right - cut.box.left, cut.box.bottom - cut.box.top });
                clearBitmap(content, whole);
                for(size_t i = cut.first; i <= cut.last; ++i) {
                    if(const auto *c = cutAt(cut.inner, i)) {
                        if(i == c->first) place(*c, content.get(), cut.box);
                    } else if(shown[i] && _psbImages[i].blend != core::kBlendPixelate) { // that one is only a shape, for the end
                        const auto box = cut.clips.size() > 1 ? cut.box.in(cutter.box(cutter.path(clipOf[i])[level])) : cut.box;
                        drawSprite(i, content.get(), box, cut.box, _psbImages[i].opacity);
                    }
                }
                flush();
                multiplyByMask(content.get(), shape, whole, _pose.clips[cut.clips[0]].outside);
                contents.push_back({ &cut, content.get() });
            };
            const auto prepare = [&](const core::EmoteCut &cut, size_t level) { prepareIn(prepareIn, cut, level); };
            // The first of all can be drawn to the composite itself and be cut there: portraits.
            const auto direct = [&](const core::EmoteCut &cut) {
                return !content && cut.clips.size() == 1 && !_pose.clips[cut.clips[0]].outside && cut.first == firstShown;
            };
            // Effects change what they lie on: their cuts are drawn to the composite, too, which
            // then gets back what it was where the shape hides them.
            const auto hasEffects = [&](const core::EmoteCut &cut) {
                for(size_t i = cut.first; i <= cut.last; ++i) {
                    if(shown[i] && _psbImages[i].blend != core::kBlendNormal && _psbImages[i].blend != core::kBlendPixelate)
                        return true;
                }
                return false;
            };
            auto &effectShapes = _lists.effectShapes;
            effectShapes.clear();
            const auto readyIn = [&](const auto &self, const core::EmoteCut &cut, size_t level) -> void {
                if(!hasEffects(cut)) return prepare(cut, level);
                for(const auto &c : cut.inner) self(self, c, level + 1);
                effectShapes.push_back({ &cut, shapeOf(cut.clips, area) });
            };
            const auto ready = [&](const core::EmoteCut &cut, size_t level) { readyIn(readyIn, cut, level); };
            const auto drawAny = [&](size_t i, const core::EmoteBox &outer) {
                const auto &img = _psbImages[i];
                if(img.blend == core::kBlendNormal) {
                    drawSprite(i, _compositedEmoteBitmap, outer, area, img.opacity);
                } else if(EmoteGpuCompositor::available() && EmoteGpuCompositor::blendsAlone(img.blend)) {
                    drawSprite(i, _compositedEmoteBitmap, outer, area, img.opacity, img.blend);
                } else if(img.blend != core::kBlendPixelate) {
                    settleBelow();
                    const auto box = within(img, outer);
                    if(!box.empty()) drawEffect(img, _spriteMeshes[i].tris, rectOf(box));
                }
            };
            const auto drawEffectsIn = [&](const auto &self, const core::EmoteCut &cut, size_t level) -> void {
                if(cut.box.empty()) return;
                settleBelow();
                const tTVPRect box = rectOf(cut.box);
                while(_beforeBitmaps.size() <= level) _beforeBitmaps.emplace_back();
                clearBitmap(_beforeBitmaps[level], compClip);
                tTVPBaseBitmap *before = _beforeBitmaps[level].get();
                if(EmoteGpuCompositor::available()) EmoteGpuCompositor::copyRect(before, box, _compositedEmoteBitmap);
                else before->Blt(box.left, box.top, _compositedEmoteBitmap, box, bmCopy, 255, false);
                for(size_t i = cut.first; i <= cut.last; ++i) {
                    if(const auto *c = cutAt(cut.inner, i)) {
                        if(i != c->first) continue;
                        if(bitmapOf(effectShapes, c)) self(self, *c, level + 1);
                        else place(*c, _compositedEmoteBitmap, area);
                    } else if(shown[i]) {
                        drawAny(i, cut.clips.size() > 1 ? cut.box.in(cutter.box(cutter.path(clipOf[i])[level])) : cut.box);
                    }
                }
                settleBelow();
                keepWithin(_compositedEmoteBitmap, bitmapOf(effectShapes, &cut), before, box, _pose.clips[cut.clips[0]].outside);
            };
            const auto drawEffects = [&](const core::EmoteCut &cut, size_t level) { drawEffectsIn(drawEffectsIn, cut, level); };
            auto &directShapes = _lists.directShapes;
            directShapes.assign(cuts.size(), nullptr);
            for(size_t k = 0; k < cuts.size(); ++k) {
                if(!direct(cuts[k]) || (hasEffects(cuts[k]) && !cuts[k].inner.empty())) {
                    ready(cuts[k], 0);
                    continue;
                }
                for(const auto &c : cuts[k].inner) prepare(c, 1);
                directShapes[k] = shapeOf(cuts[k].clips, area);
            }

            // The shapes of a clip and of those around it in one, for the pictures that are cut for themselves.
            auto &pathShapes = _lists.pathShapes;
            pathShapes.assign(_pose.clips.size(), nullptr);
            size_t usedPaths = 0;
            const auto pathShape = [&](const auto &self, int clip) -> tTVPBaseBitmap * {
                if(pathShapes[clip]) return pathShapes[clip];
                const auto &c = _pose.clips[clip];
                tTVPBaseBitmap *own = shapeOf({ clip }, area);
                if(c.outside || c.parent >= 0) {
                    tTVPBaseBitmap *around = c.parent >= 0 ? self(self, c.parent) : nullptr;
                    if(usedPaths == _pathBitmaps.size()) _pathBitmaps.emplace_back();
                    auto &both = _pathBitmaps[usedPaths++];
                    clearBitmap(both, compClip);
                    core::EmoteClip as;
                    as.reversed = c.outside;
                    rampShape(both.get(), own, compClip, as);
                    if(around) multiplyByMask(both.get(), around, compClip, false);
                    own = both.get();
                }
                return pathShapes[clip] = own;
            };
            for(size_t i = 0; soft && i < count; ++i) {
                if(softClip[i] >= 0) pathShape(pathShape, softClip[i]);
            }
            if(!soft) _pathBitmaps.clear();

            // 3. Everything in its order.
            _compositedEmoteBitmap->Fill(compClip, 0);
            if(content) EmoteGpuCompositor::copyPixels(_compositedEmoteBitmap, compClip, _content);
            for(size_t i = 0; i < count; ++i) {
                const auto *cut = cutAt(cuts, i);
                const size_t k = cut ? static_cast<size_t>(cut - cuts.data()) : 0;
                const auto *part = cut && directShapes[k] ? cutAt(cut->inner, i) : cut;
                if(part) {
                    if(i != part->first) continue;
                    if(bitmapOf(effectShapes, part)) drawEffects(*part, 0);
                    else place(*part, _compositedEmoteBitmap, area);
                } else if(shown[i] && softClip[i] >= 0) {
                    auto box = area;
                    for(int c : cutter.path(softClip[i])) {
                        if(_pose.clips[c].bounded()) box = box.in(cutter.box(c));
                    }
                    drawSprite(i, _compositedEmoteBitmap, box, area, _psbImages[i].opacity, core::kBlendNormal, pathShapes[softClip[i]]);
                } else if(shown[i]) {
                    drawAny(i, area);
                }
                if(cut && directShapes[k] && i == cut->last) {
                    flush();
                    multiplyByMask(_compositedEmoteBitmap, directShapes[k], compClip, false);
                }
            }
            settleBelow();
            // The coarse picture shows what all other layers have drawn.
            for(size_t i = 0; effects && i < count; ++i) {
                if(shown[i] && _psbImages[i].blend == core::kBlendPixelate)
                    if(const auto box = within(_psbImages[i], area); !box.empty())
                        drawEffect(_psbImages[i], _spriteMeshes[i].tris, rectOf(box));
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

        // The types that tTJSNI_BaseLayer::UpdateDrawFace gives dfOpaque: their alpha says nothing.
        // While a player draws, the layer takes colours and alpha. Afterwards a script finds the face that it has given.
        class FaceKept {
        public:
            explicit FaceKept(tTJSNI_BaseLayer *layer) : _layer(layer), _face(layer->GetFace()) { layer->SetFace(dfAlpha); }
            ~FaceKept() { _layer->SetFace(_face); }
            FaceKept(const FaceKept &) = delete;
            FaceKept &operator=(const FaceKept &) = delete;

        private:
            tTJSNI_BaseLayer *_layer;
            tTVPDrawFace _face;
        };
        static bool isOpaque(const tTJSNI_BaseLayer *layer) {
            switch(layer->GetType()) {
                case ltOpaque:
                case ltAdditive:
                case ltSubtractive:
                case ltMultiplicative:
                case ltDodge:
                case ltDarken:
                case ltLighten:
                case ltScreen: return true;
                default: return false;
            }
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
            const bool replaces = replacesBelow(img.blend);
            if(replaces) {
                if(!_effectBmp || _effectBmp->GetWidth() != _compositedEmoteBitmap->GetWidth() ||
                   _effectBmp->GetHeight() != _compositedEmoteBitmap->GetHeight()) {
                    delete _effectBmp;
                    _effectBmp = nullptr;
                    _effectBmp = new tTVPBaseBitmap(_compositedEmoteBitmap->GetWidth(),
                                                    _compositedEmoteBitmap->GetHeight(), 32);
                }
                const int width = _effectGrid.width, height = _effectGrid.height; // as large as what is drawn to
                if(img.blend == core::kBlendBlur) {
                    const int radius = core::emoteBlurRadius(width, height, img.blendParam);
                    if(radius <= 0) return;
                    blurInto(_effectBmp, box, radius);
                } else {
                    double cw, ch, leanX = 0.0, leanY = 0.0;
                    if(img.blend == core::kBlendMosaic) cw = ch = core::emoteMosaicCell(width, height, img.blendParam);
                    else {
                        core::emotePixelateCell(width, height, pixelateDivision, cw, ch);
                        leanX = core::emotePixelateLean(width, static_cast<int>(std::lround(width / cw)));
                        leanY = core::emotePixelateLean(height, static_cast<int>(std::lround(height / ch)));
                    }
                    cellsInto(_effectBmp, box, std::max(1.0, cw), std::max(1.0, ch), leanX, leanY);
                }
                if(EffectLog::on()) logEffect(img, box);
            }
            if(gpu) {
                if(replaces)
                    EmoteGpuCompositor::replaceBelow(_compositedEmoteBitmap, box, img.atlas, tris, _effectBmp);
                else
                    EmoteGpuCompositor::blendColours(_compositedEmoteBitmap, box, img.atlas, tris, img.opacity, img.blend);
            } else {
                effectSoftware(img, tris, box, replaces);
            }
        }

        // EffectLog.h: one draw in a second. What has moved since the last line, and of what kind the pictures are.
        void logDraw(bool separate, tTJSNI_BaseLayer *layer) {
            if(!_isEmoteModel || !_model || _poseDirty || !layer->MainImage) return;
            ++_logged.draws;
            // how far each picture goes between two lines, at its middle and at its corners, on the target
            _logged.ways.resize(_pose.pieces.size());
            for(size_t i = 0; i < _pose.pieces.size(); ++i) {
                const auto &p = _pose.pieces[i];
                const auto a = p.point(0, 0), b = p.point(p.columns(), p.rows()), m = p.point(p.columns() / 2, p.rows() / 2);
                const double at[6] = { a.x, a.y, b.x, b.y, m.x, m.y };
                for(int k = 0; k < 6; ++k) _logged.ways[i].take(k, at[k]);
            }
            LayerTrace::mark(layer);
            if(!EffectLog::due(this, -1)) return;
            if(EffectLog::due(nullptr, -2)) {
                std::string uses, missing;
                for(const auto &[what, n] : LayerTrace::uses()) uses += fmt::format(" {}={}", what, n);
                for(const auto &m : LayerTrace::missing()) missing += " " + m;
                EffectLog::say("effectlog uses layers={} {} | plugins asked for in vain:{}", LayerTrace::marks().size(), uses.empty() ? "-" : uses, missing.empty() ? " -" : missing);
                LayerTrace::uses().clear();
                std::string absent;
                for(const auto &[name, n] : LayerTrace::absent()) absent += fmt::format(" {}={}", name, n);
                EffectLog::say("effectlog absent{}", absent.empty() ? " -" : absent);
                EffectLog::say("effectlog items {}", D3DTrace::watchedSoFar());
                static int often = 0;
                EffectLog::say("effectlog tree{}", LayerTrace::trees<tTJSNI_BaseLayer>(std::max(1, static_cast<int>(layer->GetRect().get_width())), std::max(1, static_cast<int>(layer->GetRect().get_height())), often++ % 5 == 0));
            }
            int effects = 0, children = 0, going = 0, moved = 0, faded = 0;
            double inner = 0.0;
            const auto walk = [&](const auto &self, const core::MotionPlayer &m) -> void {
                for(const auto &n : m.nodes()) {
                    if(!n->child) continue;
                    ++children, going += n->child->playing(), inner += n->child->tick();
                    self(self, *n->child);
                }
            };
            walk(walk, *_model);
            std::map<int, int> kinds, blends, opacities, specs;
            std::vector<std::array<double, 5>> now;
            for(size_t i = 0; i < _pose.pieces.size() && i < _psbImages.size(); ++i) {
                const auto &p = _pose.pieces[i];
                const auto a = p.point(0, 0), b = p.point(p.columns(), p.rows());
                now.push_back({ a.x, a.y, b.x, b.y, static_cast<double>(p.opacity) });
                effects += replacesBelow(p.blend());
                if(!_psbImages[i].shown || !p.file) continue;
                ++blends[p.blend()], ++opacities[p.opacity == 0 ? 0 : p.opacity < 64 ? 1 : p.opacity < 255 ? 2 : 3];
                const auto file = std::find_if(_emoteModelFiles.begin(), _emoteModelFiles.end(), [&](const auto &f) { return f.first == *p.file; });
                if(file == _emoteModelFiles.end()) continue;
                auto texture = TexturePixels::shared(*file->second, p.picture().group);
                if(!texture.resource) texture = TexturePixels::own(*file->second, p.picture().group, p.picture().name);
                ++kinds[texture.kindNumber()], ++specs[texture.specNumber()];
            }
            for(size_t i = 0; i < now.size() && now.size() == _logged.places.size(); ++i) {
                moved += std::abs(now[i][0] - _logged.places[i][0]) + std::abs(now[i][1] - _logged.places[i][1]) + std::abs(now[i][2] - _logged.places[i][2]) + std::abs(now[i][3] - _logged.places[i][3]) > 0.01;
                faded += now[i][4] != _logged.places[i][4];
            }
            { // the outline of the figure in hundredths of the target, without its place: how large, whether it ends before the edges of the
              // target, and how much of each edge is one straight level line; how many pieces make that line, and how many of them are cut by a mask.
              // Then each mask: its size in hundredths of the figure, inside or outside, how many pieces it cuts, whether it is bent.
                const int W = std::max(1, static_cast<int>(layer->GetRect().get_width())), H = std::max(1, static_cast<int>(layer->GetRect().get_height()));
                struct Box {
                    double l = 1e30, t = 1e30, r = -1e30, b = -1e30;
                    void put(const tTVPPointD &q) { l = std::min(l, q.x), t = std::min(t, q.y), r = std::max(r, q.x), b = std::max(b, q.y); }
                    void cut(const Box &o) { l = std::max(l, o.l), t = std::max(t, o.t), r = std::min(r, o.r), b = std::min(b, o.b); }
                    bool any() const { return r > l && b > t; }
                };
                int odd = 0; // points of pieces and masks that are no number, or a million and more away
                const auto boxOf = [&](const core::EmotePiece &p) {
                    Box box;
                    for(int y = 0; y <= p.rows(); ++y)
                        for(int x = 0; x <= p.columns(); ++x) {
                            const auto m = p.point(x, y);
                            const auto q = onLayer({ m.x, m.y }, W, H);
                            odd += !(std::abs(q.x) < 1e6 && std::abs(q.y) < 1e6);
                            box.put({ q.x, q.y });
                        }
                    return box;
                };
                std::vector<Box> cuts(_pose.clips.size()), boxes(_pose.pieces.size());
                std::vector<int> cutting(_pose.clips.size());
                for(size_t i = 0; i < boxes.size(); ++i) boxes[i] = boxOf(_pose.pieces[i]);
                for(size_t i = 0; i < cuts.size(); ++i)
                    for(int m : _pose.clips[i].masks) { cuts[i].put({ boxes[m].l, boxes[m].t }); cuts[i].put({ boxes[m].r, boxes[m].b }); }
                Box all;
                std::vector<char> masked(boxes.size());
                for(size_t i = 0; i < boxes.size() && i < _psbImages.size(); ++i) {
                    if(!_psbImages[i].shown || _pose.pieces[i].opacity == 0) { boxes[i] = Box(); continue; }
                    const Box free = boxes[i];
                    for(int k = _pose.pieces[i].clip; k >= 0; k = _pose.clips[k].parent) {
                        ++cutting[k];
                        if(_pose.clips[k].bounded()) boxes[i].cut(cuts[k]);
                    }
                    masked[i] = std::abs(free.b - boxes[i].b) > 0.5;
                    if(boxes[i].any()) all.put({ boxes[i].l, boxes[i].t }), all.put({ boxes[i].r, boxes[i].b });
                }
                if(all.any()) {
                    double level = 0.0;
                    int making = 0, byMask = 0;
                    for(size_t i = 0; i < boxes.size(); ++i) {
                        if(!boxes[i].any() || boxes[i].b < all.b - H * 0.01) continue;
                        ++making, byMask += masked[i];
                        level = std::max(level, (boxes[i].r - boxes[i].l) / (all.r - all.l));
                    }
                    std::string masks;
                    bool window = false; // a cut as wide as high of most of the figure: the round windows of the files for them
                    for(size_t i = 0; i < cuts.size(); ++i) {
                        const double ratio = (cuts[i].r - cuts[i].l) / std::max(1e-6, cuts[i].b - cuts[i].t);
                        window = window || (!_pose.clips[i].outside && !_pose.clips[i].masks.empty() && cutting[i] >= 15 && std::abs(ratio - 1.0) < 0.03);
                        if(_pose.clips[i].masks.empty()) { // of no pictures now: inside of it nothing shows, outside everything
                            masks += fmt::format(" [no pictures {} cuts={} parent={}]", _pose.clips[i].outside ? "outside" : "inside", cutting[i], _pose.clips[i].parent);
                            continue;
                        }
                        bool bent = false;
                        for(int m : _pose.clips[i].masks) bent = bent || _pose.pieces[m].columns() > 1;
                        masks += fmt::format(" [{:.0f}x{:.0f} wide/high={:.2f} {}{} cuts={} of={} parent={}]", 100 * (cuts[i].r - cuts[i].l) / (all.r - all.l), 100 * (cuts[i].b - cuts[i].t) / (all.b - all.t),
                                             (cuts[i].r - cuts[i].l) / std::max(1e-6, cuts[i].b - cuts[i].t), _pose.clips[i].outside ? "outside" : "inside", bent ? " bent" : "", cutting[i], _pose.clips[i].masks.size(), _pose.clips[i].parent);
                    }
                    EffectLog::say("effectlog shape player={} size={:.0f}x{:.0f} ends-inside: left={} top={} right={} bottom={} | bottom: widest={:.0f}% pieces={} by-mask={} | window={} odd={} masks={}{}", EffectLog::idOf(this),
                                   100 * (all.r - all.l) / W, 100 * (all.b - all.t) / H, all.l > 0.01 * W ? 1 : 0, all.t > 0.01 * H ? 1 : 0, all.r < 0.99 * W ? 1 : 0, all.b < 0.99 * H ? 1 : 0, 100 * level, making, byMask, window ? 1 : 0, odd, cuts.size(), masks);
                }
            }
            { // the files of the figure: how many, how many motions each, which one plays; inner motions: shown, of another file, named but nowhere to be found
                std::string sizes;
                int which = -1, at = 0, shown = 0, elsewhere = 0, lost = 0, waiting = 0, same = 0;
                const std::string chara = _model->chara, motion = _model->motion();
                core::MotionLibrary every;
                for(const auto &f : _emoteModelFiles) {
                    core::MotionLibrary one;
                    one.add(f.first, f.second->getStructure());
                    every.add(f.first, f.second->getStructure());
                    std::set<std::string> ids;
                    core::MotionLibrary::Found found;
                    const std::string base = f.first.substr(f.first.find_last_of("/\\>") + 1); // only which of the three kinds of names it has
                    sizes += (sizes.empty() ? "" : "+") + std::to_string(one.declared(ids)) + "/" + std::to_string(ids.size()) + (base.rfind("dxlow_", 0) == 0 ? "l" : base.rfind("dx_", 0) == 0 ? "d" : "");
                    same += one.findMotion(f.first, chara, motion, found);
                    if(f.first == _model->file()) which = at;
                    ++at;
                }
                const auto inner = [&](const auto &self, const core::MotionPlayer &m) -> void {
                    for(const auto &n : m.nodes()) {
                        if(!n->child) continue;
                        const auto &k = n->current();
                        if(k.empty || k.src.empty()) continue;
                        const bool plays = n->child->playedOnce() && !n->child->motion().empty();
                        if(plays) ++shown;
                        else { // named, but not played: there and only not begun, or in none of the files
                            const std::string src = k.src;
                            const size_t a = src.find('/'), b = src.rfind('/');
                            core::MotionLibrary::Found there;
                            const bool known = a != std::string::npos && b > a && every.findMotion(m.file(), src.substr(a + 1, b - a - 1), src.substr(b + 1), there);
                            known ? ++waiting : ++lost;
                        }
                        elsewhere += plays && n->child->file() != m.file();
                        self(self, *n->child);
                    }
                };
                inner(inner, *_model);
                EffectLog::say("effectlog files player={} files={} (motions/parameters) which={} holds={} inner shown={} elsewhere={} waiting={} lost={} steps={} masks={}", EffectLog::idOf(this), sizes, which, same, shown, elsewhere, waiting, lost, _logged.steps, _pose.clips.size());
            }
            const auto list = [](const std::map<int, int> &m) {
                std::string s;
                for(const auto &e : m) s += (s.empty() ? "" : ",") + std::to_string(e.first) + ":" + std::to_string(e.second);
                return s.empty() ? std::string("-") : s;
            };
            EffectLog::say("effectlog draw player={} pieces={} effects={} hasEffects={} prior={} separate={} cleared={} content={} opaque={} d3d={} | layer {} | parent {}",
                           EffectLog::idOf(this), _psbImages.size(), effects, _hasEffects ? 1 : 0, priorDraw ? 1 : 0, separate ? 1 : 0,
                           layer->MainImage->GetTexture()->IsClearedTransparent() ? 1 : 0, _content ? 1 : 0, _opaqueTarget ? 1 : 0, D3DTrace::canvasOf(layer), EffectLog::layer(layer),
                           EffectLog::layer(layer->GetParent()));
            // The variables of the motion and of those inside of it, by number: how many, how many have moved, the largest way of one, and what they are together
            std::map<std::string, double> variables;
            std::set<std::string> ids;
            _model->variables(ids);
            for(const auto &id : ids) variables[id] = _model->variableNamed(id);
            unsigned values = 7, places = 7;
            int moving = 0;
            double way = 0.0;
            for(const auto &[name, value] : variables) {
                values = values * 131 + static_cast<unsigned>(static_cast<long long>(std::llround(value * 100.0)));
                const auto was = _logged.values.find(name);
                if(was == _logged.values.end() || was->second == value) continue;
                ++moving, way = std::max(way, std::abs(was->second - value));
            }
            double far = 0.0;
            for(size_t i = 0; i < now.size(); ++i) {
                for(double v : now[i]) places = places * 131 + static_cast<unsigned>(static_cast<long long>(std::llround(v * 10.0)));
                if(now.size() == _logged.places.size()) far = std::max(far, std::hypot(now[i][0] - _logged.places[i][0], now[i][1] - _logged.places[i][1]));
            }
            EffectLog::say("effectlog values player={} count={} moving={} way={:.3f} hash={:08x} pose={:08x} far={:.2f}", EffectLog::idOf(this), variables.size(), moving, way, values, places, far);
            { // what there is to move the variables, and the timelines that play: place in the file, flags, loop, end, variables, share
                const auto &md = _core.metadata();
                std::set<std::string> smooth(md.transitions.begin(), md.transitions.end());
                size_t unsmooth = 0;
                for(const auto &v : variables) unsmooth += !smooth.count(v.first);
                std::string playing;
                for(const auto &t : _core.playingTimelines()) {
                    const auto at = std::find_if(md.timelines.begin(), md.timelines.end(), [&](const auto &d) { return d.label == t.label; });
                    if(at == md.timelines.end()) continue;
                    size_t known = 0, soft = 0;
                    for(const auto &track : at->tracks) known += variables.count(track.varId), soft += smooth.count(track.varId);
                    playing += fmt::format(" [{} diff={} flags={} loop={:.0f}-{:.0f} last={:.0f} tracks={} known={} smooth={} ratio={:.2f}]", at - md.timelines.begin(), at->isDiff ? 1 : 0, t.flags,
                                           at->loopBegin, at->loopEnd, at->lastTime, at->tracks.size(), known, soft, t.blendRatio);
                }
                EffectLog::say("effectlog controls player={} transitions={} eyes={} brows={} mouths={} selectors={} clamps={} orbits={} swings={} instants={} timelines={} unsmooth={} completion={} direct={} playing:{}",
                               EffectLog::idOf(this), md.transitions.size(), md.eyes.size(), md.eyebrows.size(), md.mouths.size(), md.selectors.size(), md.clamps.size(), md.orbits.size(),
                               md.busts.size() + md.hairs.size() + md.parts.size(), md.instants.size(), md.timelines.size(), unsmooth, static_cast<int>(_completionType), _core.directEdit ? 1 : 0, playing.empty() ? " -" : playing);
            }
            { // where the values of the variables come from: nobody has ever given one, a control, a timeline that plays, only a script; and how many are 0
                const auto &md = _core.metadata();
                std::set<std::string> controls(md.transitions.begin(), md.transitions.end()), played;
                for(const auto &e : md.eyes) controls.insert(e.label);
                for(const auto &e : md.eyebrows) controls.insert(e.label);
                for(const auto &b : md.busts) controls.insert({ b.lr, b.ud });
                for(const auto *l : { &md.hairs, &md.parts })
                    for(const auto &h : *l) controls.insert({ h.lr, h.lrm, h.ud });
                for(const auto &t : _core.playingTimelines())
                    for(const auto &d : md.timelines)
                        if(d.label == t.label) for(const auto &track : d.tracks) played.insert(track.varId);
                int nobody = 0, control = 0, timeline = 0, script = 0, zero = 0;
                for(const auto &[id, value] : variables) {
                    zero += value == 0.0;
                    if(played.count(id)) ++timeline;
                    else if(controls.count(id)) ++control;
                    else if(_modelVariables.count(id)) ++script;
                    else ++nobody;
                }
                std::string ever, all;
                for(const auto &[name, count] : _calledEver) ever += fmt::format(" {}={}", name, count);
                for(const auto &[name, count] : EffectLog::calledEver()) if(name == "setVariable" || name.find("Timeline") != std::string::npos || name.find("own:") == 0) all += fmt::format(" {}={}", name, count);
                { // what a script has given: how far hair, bust and parts swing (0: not at all), the wind; and how far they do swing
                    double far = 0.0;
                    int swinging = 0;
                    for(const auto *l : { &md.hairs, &md.parts })
                        for(const auto &h : *l) {
                            const double v = _model->variableNamed(h.lr);
                            far = std::max(far, std::abs(v)), swinging += v != 0.0;
                        }
                    for(const auto &b : md.busts) {
                        const double v = _model->variableNamed(b.lr);
                        far = std::max(far, std::abs(v)), swinging += v != 0.0;
                    }
                    int anchors = 0, found = 0;
                    std::string off; // which one by number (busts, hair, parts), and why: 1 no such layer, 2 not a point, 3 no keyframe now
                    const auto look = [&](const std::string &layer) {
                        double x, y;
                        const bool there = pointOf(layer, x, y);
                        if(!there) {
                            const auto *n = _model->findDeep(layer);
                            off += fmt::format(" {}:{}", anchors, !n ? 1 : n->type != core::MotionPlayer::Shape || n->shape != 0 ? 2 : 3);
                        }
                        ++anchors, found += there;
                    };
                    for(const auto &b : md.busts) look(b.baseLayer);
                    for(const auto *l : { &md.hairs, &md.parts })
                        for(const auto &h : *l) look(h.baseLayer);
                    EffectLog::say("effectlog physics player={} hairScale={:.4f} bustScale={:.4f} partsScale={:.4f} meshRatio={:.3f} wind={} swinging={} far={:.4f} anchors={} found={} place={:.3f} modelScale={:.4f} selectorEnabled={} off:{}",
                                   EffectLog::idOf(this), _core.hairScale, _core.bustScale, _core.partsScale, static_cast<double>(meshDivisionRatio), _core.windText(), swinging, far, anchors, found,
                                   static_cast<double>(_emoteRenderScale), md.scale, _core.selectorEnabled() ? 1 : 0, off.empty() ? " -" : off);
                }
                { // which variables the motions that play hear, those that any motion of the files names, and what became of those that a script pulls
                    if(_declaredMotions < 0) _declared.clear(), _declaredMotions = _library.declared(_declared), _combined.clear(), _library.combined(_combined);
                    std::set<std::string> physical, options, tracks;
                    for(const auto &b : md.busts) physical.insert(b.lr), physical.insert(b.ud);
                    for(const auto *l : { &md.hairs, &md.parts })
                        for(const auto &h : *l) physical.insert(h.lr), physical.insert(h.lrm), physical.insert(h.ud);
                    for(const auto &s : md.selectors)
                        for(const auto &o : s.options) options.insert(o.label);
                    for(const auto &t : md.timelines)
                        for(const auto &track : t.tracks) tracks.insert(track.varId);
                    const auto family = [&](const auto &names) {
                        std::set<std::string> all(names.begin(), names.end());
                        int heard = 0, declared = 0;
                        for(const auto &n : all) heard += static_cast<int>(variables.count(n)), declared += static_cast<int>(_declared.count(n));
                        return fmt::format("{}/{}/{}", heard, declared, all.size());
                    };
                    std::string pulled;
                    for(const auto &[label, q] : _pulled) {
                        const auto key = std::find(md.variableKeys.begin(), md.variableKeys.end(), label);
                        const double composited = _core.variableComposited(label), value = _model->variableNamed(label);
                        core::EmoteRange range;
                        pulled += fmt::format(" [{} kind={} heard={} declared={} calls={} given={:.3f} got={:.3f} model={:.3f} range={}]", key != md.variableKeys.end() ? key - md.variableKeys.begin() : -1,
                                              _core.routeOf(label), variables.count(label), _declared.count(label), q.calls, q.most - q.least, std::abs(composited - q.composited), std::abs(value - q.heard),
                                              _core.variableRange(label, range) ? 1 : 0);
                    }
                    _pulled.clear();
                    { // EffectLog.h: tracks of the timelines that play now whose variable no motion that plays hears and no control takes, and how far off 0 they are
                        std::set<std::string> silent, routed; // routed: a control takes the variable, but no motion hears it itself
                        for(const auto &id : played) {
                            if(variables.count(id)) continue;
                            const bool taken = controls.count(id) || options.count(id) || physical.count(id) || std::find(md.instants.begin(), md.instants.end(), id) != md.instants.end();
                            (taken ? routed : silent).insert(id);
                        }
                        const auto moving = std::count_if(routed.begin(), routed.end(), [&](const auto &id) { return std::abs(_core.variableComposited(id)) > 1e-6; });
                        const auto known = std::count_if(routed.begin(), routed.end(), [&](const auto &id) { return _declared.count(id) || _combined.count(id); });
                        int away = 0, undeclared = 0;
                        double largest = 0.0;
                        for(const auto &id : silent) {
                            const double v = std::abs(_core.variableComposited(id));
                            if(!(v > 1e-6)) continue;
                            ++away, undeclared += !_declared.count(id), largest = std::max(largest, v);
                        }
                        EffectLog::say("effectlog silent player={} tracks={} playing={} silent={} nonzero={} undeclared={} largest={:.4f} routed={} routednonzero={} routeddeclared={}", EffectLog::idOf(this), tracks.size(), played.size(), silent.size(), away, undeclared, largest, routed.size(), moving, known);
                    }
                    EffectLog::say("effectlog hears player={} heard={} declared={} motions={} (heard/declared/all) listed={} physics={} transitions={} instants={} options={} tracks={} combined={}/{} pulled:{}", EffectLog::idOf(this),
                                   variables.size(), _declared.size(), _declaredMotions, family(md.variableKeys), family(physical), family(md.transitions), family(md.instants), family(options), family(tracks), std::count_if(_combined.begin(), _combined.end(), [&](const auto &n) { return variables.count(n) != 0; }), _combined.size(),
                                   pulled.empty() ? " -" : pulled);
                }
                EffectLog::say("effectlog sources player={} variables={} nobody={} control={} timeline={} script={} zero={} ever:{} everybody:{}", EffectLog::idOf(this), variables.size(), nobody, control, timeline, script, zero,
                               ever.empty() ? " -" : ever, all.empty() ? " -" : all);
            }
            EffectLog::say("effectlog time player={} character={} generation={} time={:.2f} playing={} clocked={} speed={:.2f} steps={} ms={:.0f} draws={} pictures={} children={} going={} inner={:.2f} timelines={} variables={} moved={} faded={} known={} "
                           "tint={:08x} pieceTint={} spec={} texture={} blends={} opacities={}",
                           EffectLog::idOf(this), isCharacter() ? 1 : 0, _poseGeneration, _model->tick(), _model->playing() ? 1 : 0, _model->clocked() ? 1 : 0, static_cast<double>(_speed),
                           _logged.steps, _logged.ms, _logged.draws, _poseGeneration - _logged.generation, children, going, inner, _core.playingTimelines().size(), _modelVariables.size(), moved, faded,
                           now.size() == _logged.places.size() ? 1 : 0, _tint, _tintsPieces ? 1 : 0, list(specs), list(kinds), list(blends), list(opacities));
            { // pictures by the length of their way since the last line, in units of the model: none, to .25, 1, 3, 10, 30, more
                int corners[7] = {}, middles[7] = {};
                const auto put = [](int (&in)[7], double way) {
                    static const double ends[] = { 1e-6, .25, 1.0, 3.0, 10.0, 30.0 };
                    int k = 0;
                    while(k < 6 && way > ends[k]) ++k;
                    ++in[k];
                };
                for(size_t i = 0; i < _logged.ways.size(); ++i) {
                    if(i >= _psbImages.size() || !_psbImages[i].shown) continue;
                    const auto &w = _logged.ways[i];
                    put(corners, std::max(std::hypot(w.way(0), w.way(1)), std::hypot(w.way(2), w.way(3)))), put(middles, std::hypot(w.way(4), w.way(5)));
                }
                const auto say = [](const int (&in)[7]) { return fmt::format("{},{},{},{},{},{},{}", in[0], in[1], in[2], in[3], in[4], in[5], in[6]); };
                int childStates[4] = {}; // rests, by its clock, by a variable, without a motion
                const auto states = [&](const auto &self, const core::MotionPlayer &m) -> void {
                    for(const auto &n : m.nodes()) {
                        if(!n->child) continue;
                        ++childStates[n->child->nodes().size() < 2 ? 3 : n->child->byVariable() ? 2 : n->child->playing() ? 1 : 0];
                        self(self, *n->child);
                    }
                };
                states(states, *_model);
                std::string calls;
                for(const auto &[name, count] : _logged.calls) calls += fmt::format(" {}={}", name, count);
                for(const auto &e : ownOfScript) calls += " own:" + e.first; // a script has given it such a value
                EffectLog::say("effectlog ways player={} middles={} corners={} children={},{},{},{} scale={:.3f} target={}x{} mask={} calls:{}", EffectLog::idOf(this), say(middles), say(corners),
                               childStates[0], childStates[1], childStates[2], childStates[3], std::sqrt(std::abs(_effectGrid.place.xx * _effectGrid.place.yy - _effectGrid.place.xy * _effectGrid.place.yx)),
                               _effectGrid.width, _effectGrid.height, _pose.clips.size(), calls.empty() ? " -" : calls);
            }
            _logged = {};
            _logged.places = std::move(now);
            _logged.values = std::move(variables);
            _logged.generation = _poseGeneration;
        }
        // EffectLog.h: one effect, the pieces below it, and the pixels it reads.
        void logEffect(const PSBImageEntry &img, const tTVPRect &box) {
            const size_t self = static_cast<size_t>(&img - _psbImages.data());
            if(!EffectLog::due(this, static_cast<int>(self))) return;
            double cell = 0.0, other = 0.0;
            if(img.blend == core::kBlendMosaic) cell = core::emoteMosaicCell(_effectGrid.width, _effectGrid.height, img.blendParam);
            else if(img.blend == core::kBlendBlur) cell = core::emoteBlurRadius(_effectGrid.width, _effectGrid.height, img.blendParam);
            else core::emotePixelateCell(_effectGrid.width, _effectGrid.height, pixelateDivision, cell, other);
            // Below: those drawn before it (the coarse picture: all) whose box touches that of the effect.
            size_t below = 0, faint = 0, hidden = 0, bare = 0, cut = 0;
            std::map<int, int> blends;
            for(size_t i = 0; i < _psbImages.size() && i < _spriteMeshes.size(); ++i) {
                const auto &o = _psbImages[i];
                if(i == self || (i > self && img.blend != core::kBlendPixelate)) continue;
                if(o.opacity > 0 && !o.atlas) ++bare;
                if(!o.atlas || _spriteMeshes[i].empty()) continue;
                const auto &m = _spriteMeshes[i];
                if(m.maxX - _modelMinX < box.left || m.minX - _modelMinX > box.right || m.maxY - _modelMinY < box.top || m.minY - _modelMinY > box.bottom) continue;
                if(!o.shown || i >= _lists.shown.size() || !_lists.shown[i]) {
                    ++hidden;
                    continue;
                }
                ++below, ++blends[o.blend];
                faint += o.opacity < 64;
                cut += o.clip >= 0;
            }
            std::string by;
            for(const auto &b : blends) by += (by.empty() ? "" : ",") + std::to_string(b.first) + ":" + std::to_string(b.second);
            EffectLog::say("effectlog effect player={} piece={}/{} blend={} param={} opacity={} clip={} cut={} box={},{},{},{} cell={} target={}x{} content={} opaque={} straight={} layers={} ontarget={} | "
                      "below={} faint={} clipped={} blends={} hidden={} bare={}",
                      EffectLog::idOf(this), self, _psbImages.size(), img.blend, img.blendParam, img.opacity, img.clip, img.cut ? 1 : 0, box.left, box.top, box.right, box.bottom, cell,
                      _effectGrid.width, _effectGrid.height, _content ? 1 : 0, _opaqueTarget ? 1 : 0, EmoteGpuCompositor::isStraight() ? 1 : 0, _asLayers ? 1 : 0, _onTarget ? 1 : 0,
                      below, faint, cut, by.empty() ? "-" : by, hidden, bare);
            EffectLog::say("effectlog pixels player={} piece={} before: {}", EffectLog::idOf(this), self, EffectLog::pixels(_compositedEmoteBitmap, box));
            EffectLog::say("effectlog pixels player={} piece={} effect: {}", EffectLog::idOf(this), self, EffectLog::pixels(_effectBmp, box));
            EffectLog::say("effectlog pixels player={} piece={} target: {}", EffectLog::idOf(this), self, EffectLog::pixels(_content, box));
            _loggedEffects.push_back({ static_cast<int>(self), box }); // on the target, if the composite lies as it does
        }

        // Fills box with cells of cw x ch, whose corners lie at multiples of
        // that. Each cell has the colour in its middle, as in the original.
        void cellsInto(tTVPBaseBitmap *out, const tTVPRect &box, double cw, double ch, double leanX, double leanY) {
            const int width = _effectGrid.width, height = _effectGrid.height;
            if(EmoteGpuCompositor::available()) {
                EmoteGpuCompositor::cells(out, box, _compositedEmoteBitmap, cw, ch, width, height, leanX, leanY);
                return;
            }
            const auto middle = [](double cell, double size, int all, double lean) {
                return static_cast<int>(std::max(0.0, std::min(all - 1.0, (cell + 0.5) * size - lean)));
            };
            const int x0 = static_cast<int>(std::floor(box.left / cw)), x1 = static_cast<int>(std::ceil(box.right / cw));
            const int y0 = static_cast<int>(std::floor(box.top / ch)), y1 = static_cast<int>(std::ceil(box.bottom / ch));
            for(int y = y0; y < y1; ++y) {
                const auto *row = reinterpret_cast<const uint32_t *>(_compositedEmoteBitmap->GetScanLine(static_cast<tjs_uint>(middle(y, ch, height, leanY))));
                for(int x = x0; x < x1; ++x) {
                    tTVPRect rc(static_cast<int>(std::ceil(x * cw - 0.5)), static_cast<int>(std::ceil(y * ch - 0.5)),
                                static_cast<int>(std::ceil((x + 1) * cw - 0.5)), static_cast<int>(std::ceil((y + 1) * ch - 0.5)));
                    if(TVPIntersectRect(&rc, rc, box)) out->Fill(rc, row[middle(x, cw, width, leanX)]);
                }
            }
        }

        // The mean of the square of pixels up to radius away: first along the rows, then along the columns.
        void blurInto(tTVPBaseBitmap *out, const tTVPRect &box, int radius) {
            const int width = _effectGrid.width, height = _effectGrid.height;
            tTVPRect tall(box.left, box.top - radius, box.right, box.bottom + radius);
            if(!TVPIntersectRect(&tall, tall, tTVPRect(0, 0, width, height))) return;
            if(EmoteGpuCompositor::available()) {
                if(!_blurredRows || static_cast<int>(_blurredRows->GetWidth()) != width || static_cast<int>(_blurredRows->GetHeight()) != height) {
                    _blurredRows.reset();
                    _blurredRows = std::make_unique<tTVPBaseBitmap>(width, height, 32);
                }
                if(EmoteGpuCompositor::isStraight()) {
                    tTVPRect wide(box.left - radius, tall.top, box.right + radius, tall.bottom);
                    if(!TVPIntersectRect(&wide, wide, tTVPRect(0, 0, width, height))) return;
                    clearBitmap(_weighed, tTVPRect(0, 0, width, height));
                    EmoteGpuCompositor::weighForBlur(_weighed.get(), wide, _compositedEmoteBitmap);
                    EmoteGpuCompositor::average(_blurredRows.get(), tall, _weighed.get(), true, radius, width);
                    const long long pixels = (2LL * radius + 1) * (2LL * radius + 1);
                    EmoteGpuCompositor::average(out, box, _blurredRows.get(), false, radius, height,
                                                pixels < 256 ? EmoteGpuCompositor::kOfFew : EmoteGpuCompositor::kOfMany);
                    return;
                }
                EmoteGpuCompositor::average(_blurredRows.get(), tall, _compositedEmoteBitmap, true, radius, width);
                EmoteGpuCompositor::average(out, box, _blurredRows.get(), false, radius, height);
                return;
            }
            // straight alpha here: colours count by their alpha
            const int w = tall.get_width(), h = tall.get_height();
            std::vector<double> rows(static_cast<size_t>(w) * h * 4, 0.0), sums(static_cast<size_t>(std::max(width, h + 1) + 1) * 4, 0.0);
            for(int y = 0; y < h; ++y) {
                const auto *row = reinterpret_cast<const uint8_t *>(_compositedEmoteBitmap->GetScanLine(tall.top + y));
                for(int x = 0; x < width; ++x) {
                    for(int c = 0; c < 4; ++c) sums[(x + 1) * 4 + c] = sums[x * 4 + c] + (c == 3 ? row[x * 4 + 3] : row[x * 4 + c] * row[x * 4 + 3] / 255.0);
                }
                for(int x = 0; x < w; ++x) {
                    const int first = std::max(0, tall.left + x - radius), last = std::min(width - 1, tall.left + x + radius);
                    for(int c = 0; c < 4; ++c) rows[(static_cast<size_t>(y) * w + x) * 4 + c] = (sums[(last + 1) * 4 + c] - sums[first * 4 + c]) / (last - first + 1);
                }
            }
            for(int x = 0; x < w; ++x) {
                for(int y = 0; y < h; ++y) {
                    for(int c = 0; c < 4; ++c) sums[(y + 1) * 4 + c] = sums[y * 4 + c] + rows[(static_cast<size_t>(y) * w + x) * 4 + c];
                }
                for(int y = box.top; y < box.bottom; ++y) {
                    const int first = std::max(tall.top, y - radius) - tall.top, last = std::min(tall.bottom - 1, y + radius) - tall.top;
                    auto *to = reinterpret_cast<uint8_t *>(out->GetScanLineForWrite(y)) + (box.left + x) * 4;
                    const double alpha = (sums[(last + 1) * 4 + 3] - sums[first * 4 + 3]) / (last - first + 1);
                    for(int c = 0; c < 3; ++c)
                        to[c] = alpha <= 0.0 ? 0 : static_cast<uint8_t>(std::min(255.0, (sums[(last + 1) * 4 + c] - sums[first * 4 + c]) / (last - first + 1) * 255.0 / alpha + 0.5));
                    to[3] = static_cast<uint8_t>(alpha + 0.5);
                }
            }
        }

        // drawEffect() with the software render manager, whose bitmaps have straight alpha.
        void effectSoftware(const PSBImageEntry &img, const EmoteTriangles &tris, const tTVPRect &box, bool replaces) {
            tTVPBaseBitmap shape(box.get_width(), box.get_height(), 32);
            shape.Fill(tTVPRect(0, 0, box.get_width(), box.get_height()), 0);
            EmoteTriangles moved = tris.flat();
            for(auto &p : moved.dst) {
                p.x -= box.left;
                p.y -= box.top;
            }
            drawTrianglesSoftware(&shape, tTVPRect(0, 0, box.get_width(), box.get_height()), img.atlas, img, moved,
                                  replaces ? 255 : img.opacity); // the opacity of what replaces changes nothing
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
                        const float to = replaces ? below + (o[c] / 255.0f - below) * a
                            : img.blend == core::kBlendGray ? below + (grey * own - below) * a : core::emoteBlend(img.blend, below, own, a);
                        d[c] = static_cast<uint8_t>(std::clamp(to, 0.0f, 1.0f) * 255.0f + 0.5f);
                    }
                    if(!replaces && !_asLayers) {
                        const float below = d[3] / 255.0f, own = std::min(1.0f, a * 255.0f / std::max(1, static_cast<int>(img.opacity)));
                        d[3] = static_cast<uint8_t>((below + (core::emoteBlendAlpha(img.blend, below, own) - below) * a) * 255.0f + 0.5f);
                    }
                }
            }
        }

        // Where a picture lies: in the texture of its group ("tex", "tex#000", ...), or alone. It stays with
        // the player. A picture alone has an empty pixel around it, for the filter at its edges.
        struct Atlas {
            tTVPBaseBitmap *bitmap = nullptr;
            int margin = 0;
        };
        Atlas atlasOf(const std::string &fileName, const std::string &group, const std::string &name) {
            const auto file = std::find_if(_emoteModelFiles.begin(), _emoteModelFiles.end(),
                                           [&](const auto &f) { return f.first == fileName; });
            const std::string common = fileName + "/" + group, alone = common + "/" + name;
            if(const auto known = _nativeAtlases.find(common); known != _nativeAtlases.end()) return { known->second.get(), 0 };
            if(const auto known = _nativeAtlases.find(alone); known != _nativeAtlases.end()) return { known->second.get(), 1 };
            if(file == _emoteModelFiles.end()) return {};
            auto texture = TexturePixels::shared(*file->second, group);
            const int margin = texture.resource ? 0 : 1;
            const std::string &key = margin ? alone : common;
            if(margin) texture = TexturePixels::own(*file->second, group, name);
            if(!texture.resource) return {};
            if(auto shared = EmoteSharedData::findAtlas(texture.resource)) return { _nativeAtlases.emplace(key, std::move(shared)).first->second.get(), margin };
            const int width = texture.width, height = texture.height;
            if(texture.isAstc()) {
                std::shared_ptr<tTVPBaseBitmap> bitmap;
                if(const uint8_t *blocks = texture.astc()) {
                    bitmap = std::make_shared<tTVPBaseBitmap>(width + 2 * margin, height + 2 * margin, 32);
                    if(!EmoteGpuCompositor::fromAstc(bitmap.get(), tTVPRect(0, 0, width + 2 * margin, height + 2 * margin), blocks, width, height, -margin, -margin, true))
                        bitmap = nullptr;
                }
                if(!bitmap) {
                    if(const auto log = spdlog::get("plugin")) log->error("ASTC picture {}/{}: {}", group, name, texture.astc() ? "this graphics card cannot read it" : "bytes are missing");
                    texture.resource->release();
                    _nativeAtlases.emplace(key, nullptr); // said once; it is not drawn
                    return {};
                }
                texture.resource->release();
                EmoteSharedData::keepAtlas(texture.resource, bitmap);
                return { _nativeAtlases.emplace(key, std::move(bitmap)).first->second.get(), margin };
            }
            std::vector<uint8_t> unpacked;
            const uint8_t *pixels = texture.bytes(unpacked);
            if(!pixels) return {};
            auto bitmap = std::make_shared<tTVPBaseBitmap>(width + 2 * margin, height + 2 * margin, 32);
            const bool gpu = EmoteGpuCompositor::available();
            const int red = texture.redFirst() ? 0 : 2; // in the file; here it is the first
            // One row, premultiplied for the graphics card. Around a picture alone its outermost pixels come again: the original goes on
            // with them beyond the picture (0x100ba5d0).
            const auto row = [&](int y, uint8_t *to) {
                const uint8_t *from = pixels + static_cast<size_t>(std::clamp(y - margin, 0, height - 1)) * width * 4;
                uint8_t *const first = to + margin * 4;
                to = first;
                for(int x = 0; x < width; ++x, from += 4, to += 4) {
                    const unsigned alpha = from[3];
                    const auto channel = [&](uint8_t v) { return gpu ? static_cast<uint8_t>((v * alpha + 127u) / 255u) : v; };
                    to[0] = channel(from[red]);
                    to[1] = channel(from[1]);
                    to[2] = channel(from[2 - red]);
                    to[3] = from[3];
                }
                if(margin) {
                    std::memcpy(first - 4, first, 4);
                    std::memcpy(to, to - 4, 4);
                }
            };
            const int wide = width + 2 * margin, high = height + 2 * margin;
            if(gpu) { // some rows at a time, straight to the texture: no second copy of it here, and nothing is read back
                constexpr int kRows = 64;
                std::vector<uint8_t> part(static_cast<size_t>(wide) * 4 * std::min(kRows, high));
                for(int y = 0; y < high; y += kRows) {
                    const int rows = std::min(kRows, high - y);
                    for(int k = 0; k < rows; ++k) row(y + k, part.data() + static_cast<size_t>(k) * wide * 4);
                    bitmap->GetTexture()->Update(part.data(), TVPTextureFormat::RGBA, wide * 4, tTVPRect(0, y, wide, y + rows));
                }
            } else {
                for(int y = 0; y < high; ++y) row(y, reinterpret_cast<uint8_t *>(bitmap->GetScanLineForWrite(y)));
            }
            texture.resource->release(); // the picture has them now; the file gives them again if it is dropped
            EmoteSharedData::keepAtlas(texture.resource, bitmap);
            return { _nativeAtlases.emplace(key, std::move(bitmap)).first->second.get(), margin };
        }

        void rebuildEmoteCompositeBitmap() {
            if(!_isEmoteModel || !_model) return;
            collectPose();
            EmoteProfile::Scope profComposite(EmoteProfile::Composite);
            compositeSprites();
            _lastBuiltVariables = _modelVariables;
            _poseDirty = _clockMoved = false;
        }
        // Takes a copy of the picture in the colours of its corners. It is made again only when the
        // picture or the colours are others.
        struct Coloured {
            const tTVPBaseBitmap *atlas = nullptr;
            int left = 0, top = 0, width = 0, height = 0;
            uint32_t neutral = 0;
            std::array<uint32_t, 4> color{};
            std::unique_ptr<tTVPBaseBitmap> bitmap, corners;
            bool shows(const Coloured &o) const {
                return bitmap && atlas == o.atlas && left == o.left && top == o.top && width == o.width && height == o.height &&
                    neutral == o.neutral && color == o.color;
            }
        };
        void colour(PSBImageEntry &img, const core::EmotePiece &piece, size_t index) {
            while(_coloured.size() <= index) _coloured.push_back(std::make_unique<Coloured>());
            Coloured &c = *_coloured[index];
            Coloured want;
            want.atlas = img.atlas;
            want.left = img.sx, want.top = img.sy, want.width = img.width, want.height = img.height;
            want.neutral = piece.neutral();
            want.color = piece.color;
            if(!c.shows(want)) {
                const tTVPRect rect(0, 0, img.width + 2, img.height + 2);
                clearBitmap(c.bitmap, rect);
                if(EmoteGpuCompositor::available()) {
                    if(!c.corners) c.corners = std::make_unique<tTVPBaseBitmap>(16, 16, 32);
                    for(int y = 0; y < 16; ++y) { // the last ones again and again: the filter looks at its neighbours
                        auto *row = reinterpret_cast<uint32_t *>(c.corners->GetScanLineForWrite(y));
                        for(int x = 0; x < 16; ++x) row[x] = redFirst(want.color[y ? (x ? 2 : 3) : (x ? 1 : 0)]);
                    }
                    EmoteGpuCompositor::colourPicture(c.bitmap.get(), img.width, img.height, img.atlas, img.sx, img.sy, c.corners.get(), want.neutral);
                } else {
                    colourSoftware(c.bitmap.get(), want);
                }
                c.atlas = want.atlas;
                c.left = want.left, c.top = want.top, c.width = want.width, c.height = want.height;
                c.neutral = want.neutral;
                c.color = want.color;
            }
            img.color = piece.color;
            img.atlas = c.bitmap.get();
            img.sx = img.sy = 1;
        }
        // Bitmaps of the GPU hold red in the first channel, 0xAABBGGRR.
        static uint32_t redFirst(uint32_t c) { return (c & 0xFF00FF00u) | (c >> 16 & 0xFFu) | (c & 0xFFu) << 16; }
        static void colourSoftware(tTVPBaseBitmap *dst, const Coloured &c) {
            const int w = std::max(1, c.width - 1), h = std::max(1, c.height - 1);
            for(int y = 0; y < c.height; ++y) {
                const auto *from = reinterpret_cast<const uint32_t *>(c.atlas->GetScanLine(c.top + y)) + c.left;
                auto *to = reinterpret_cast<uint32_t *>(dst->GetScanLineForWrite(y + 1)) + 1;
                for(int x = 0; x < c.width; ++x) {
                    uint32_t out = 0;
                    for(int i = 0; i < 32; i += 8) {
                        const auto at = [&](size_t k) { return static_cast<int64_t>(c.color[k] >> i & 0xFF); };
                        const int64_t l = ((h - y) * at(0) + y * at(3)) / h, r = ((h - y) * at(1) + y * at(2)) / h, v = ((w - x) * l + x * r) / w;
                        out |= static_cast<uint32_t>(std::min<int64_t>(255, (from[x] >> i & 0xFF) * v / (i == 24 ? 255 : c.neutral))) << i;
                    }
                    to[x] = out;
                }
            }
        }
        // The eye is a point of the target. Moving towards it there is the same as in the model, for each
        // picture has one depth.
        void lookWithOneEye() {
            const double det = static_cast<double>(_affineA) * _affineD - static_cast<double>(_affineB) * _affineC;
            if(det == 0.0) return;
            const double x = stereoCamera[0] - _affineTx, y = stereoCamera[1] - _affineTy;
            const core::MotionPoint eye{ (_affineD * x - _affineC * y) / det, (_affineA * y - _affineB * x) / det };
            for(auto &p : _pose.pieces) {
                const double z = p.node->now.z;
                if(z == stereoCamera[2]) continue;
                const double part = z / (z - stereoCamera[2]);
                p.scale = 1.0 - part;
                p.shift = { eye.x * part, eye.y * part };
            }
        }
        // The pictures of this moment, without drawing them
        void collectPose() {
            {
                EmoteProfile::Scope prof(EmoteProfile::Collect);
                _model->world().meshDivisionRatio = meshDivisionRatio;
                takePose();
            }
            if(stereovision && _hasAffineMatrix) lookWithOneEye();
            // One image for every piece of the pose: the clips count them.
            std::vector<char> isMask(_pose.pieces.size());
            for(const auto &c : _pose.clips) {
                for(int m : c.masks) isMask[m] = true;
            }
            _psbImages.assign(_pose.pieces.size(), {});
            size_t coloured = 0;
            for(size_t i = 0; i < _pose.pieces.size(); ++i) {
                const core::EmotePiece &piece = _pose.pieces[i];
                PSBImageEntry &img = _psbImages[i];
                img.opacity = std::min<int>(255, static_cast<int>(piece.opacity));
                img.shown = img.opacity > 0;
                if(priorDraw) {
                    img.shown = img.shown && piece.prior && (piece.blend() < core::kBlendGray || piece.blend() > core::kBlendBlur);
                    img.opacity /= 2;
                }
                img.clip = priorDraw ? -1 : piece.clip; // 0x1004c870, which cuts the pictures, does not run then
                img.blend = piece.blend();
                img.blendParam = static_cast<float>(piece.blendParam());
                img.cut = piece.node->clipped;
                if(img.cut) std::copy(std::begin(piece.node->clip), std::end(piece.node->clip), img.rect.begin());
                if(!img.shown && !isMask[i]) continue;
                const auto &picture = piece.picture();
                const auto [texture, margin] = atlasOf(*piece.file, picture.group, picture.name);
                if(!texture) continue;
                img.sx = margin ? margin : static_cast<int>(picture.left);
                img.sy = margin ? margin : static_cast<int>(picture.top);
                img.width = std::min(static_cast<int>(picture.width), static_cast<int>(texture->GetWidth()) - img.sx - margin);
                img.height = std::min(static_cast<int>(picture.height), static_cast<int>(texture->GetHeight()) - img.sy - margin);
                if(img.width > 0 && img.height > 0) img.atlas = texture;
                if(img.atlas && piece.colored()) colour(img, piece, coloured++);
            }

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

        void emptySeparate(SeparateLayerAdaptor &separate, tTJSNI_BaseLayer *layer) {
            const tTVPRect whole(0, 0, layer->MainImage->GetWidth(), layer->MainImage->GetHeight());
            layer->MainImage->Fill(whole, 0);
            layer->SetImageModified(true);
            layer->Update(separate.drawnBy ? separate.drawn : whole);
            separate.drawnBy = this;
            separate.drawn = tTVPRect(0, 0, 0, 0);
        }
        // How the target lies over the model, which also learns what can be seen of it (0x1002f620).
        EffectGrid lookAt(int layerW, int layerH) {
            const auto o = onLayer({ 0.0, 0.0 }, layerW, layerH), x = onLayer({ 1.0, 0.0 }, layerW, layerH), y = onLayer({ 0.0, 1.0 }, layerW, layerH);
            EffectGrid grid;
            grid.width = layerW;
            grid.height = layerH;
            grid.place = { x.x - o.x, x.y - o.y, y.x - o.x, y.y - o.y, o.x, o.y };
            // the corners of the target in the space of the model, and the box around them
            const double a = x.x - o.x, b = x.y - o.y, c = y.x - o.x, d = y.y - o.y, det = a * d - b * c;
            if(det != 0.0) {
                auto &world = _model->world();
                world.viewKnown = true;
                for(int i = 0; i < 4; ++i) {
                    const double px = (i & 1 ? layerW : 0) - o.x, py = (i & 2 ? layerH : 0) - o.y;
                    const double at[2] = { (d * px - c * py) / det, (a * py - b * px) / det };
                    for(int k = 0; k < 2; ++k) {
                        world.view[k] = i ? std::min(world.view[k], at[k]) : at[k];
                        world.view[k + 2] = i ? std::max(world.view[k + 2], at[k]) : at[k];
                    }
                }
            }
            return grid;
        }
        void drawPSBImages(iTJSDispatch2 *target, const ttstr &storage,
                           const std::shared_ptr<spdlog::logger> &logger) {
            if(!_compositedEmoteBitmap && _psbImages.empty() && !(_isEmoteModel && _model)) return;
            iTJSDispatch2 *realLayer = resolveRealLayer(target);
            if(!realLayer || realLayer->IsValid(0, nullptr, nullptr, realLayer) != TJS_S_TRUE) return;
            iTJSDispatch2 *tempParent = realLayer;

            tTJSNI_BaseLayer *baseLayer = nullptr;
            try {
                realLayer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, (iTJSNativeInstance **)&baseLayer);
            } catch(...) {}
            if(!baseLayer || !baseLayer->MainImage) return;
            const FaceKept face(baseLayer);

            int layerW = baseLayer->MainImage->GetWidth();
            int layerH = baseLayer->MainImage->GetHeight();
            if(layerW <= 0) layerW = 1280;
            if(layerH <= 0) layerH = 720;

            // --- Fast path: Single blit from pre-composited E-mote model ---
            // from the model to the target: flip, scale, rotate, move, then the script's matrix
            const auto mapPt = [&](double lx, double ly) -> tTVPPointD {
                const auto p = onLayer({ lx, ly }, layerW, layerH);
                return tTVPPointD{ p.x, p.y };
            };
            if(_isEmoteModel && _model) {
                const EffectGrid grid = lookAt(layerW, layerH);
                if(!(grid == _effectGrid)) {
                    _effectGrid = grid;
                    if(_onTarget) _poseDirty = true;
                }
                // What a layer of the script shows already is below the effects, too. Also when it was just emptied: the colour it was
                // emptied with stays there, whatever its alpha, and shows when the layer is opaque or is copied to one.
                _content = target == realLayer && EmoteGpuCompositor::available() ? baseLayer->MainImage : nullptr;
                _opaqueTarget = isOpaque(baseLayer);
                if(_hasEffects && _content) _poseDirty = true;
            }
            const bool layers = target != realLayer;
            if(layers != _asLayers) {
                _asLayers = layers;
                if(_hasEffects) _poseDirty = true;
            }
            if(_isEmoteModel && _poseDirty) {
                settle();
                const EmoteGpuCompositor::Layers mode(_asLayers);
                rebuildEmoteCompositeBitmap();
            }
            if(EffectLog::on()) logDraw(target != realLayer, baseLayer); // after that: before it the list may still know layers of a motion that is gone
            if(_compositedEmoteBitmap) {
                const bool isSeparateTarget = (target != realLayer);
                SeparateLayerAdaptor *const separate = isSeparateTarget ? ncbInstanceAdaptor<SeparateLayerAdaptor>::GetNativeInstance(target) : nullptr;
                auto feq = [](double a, double b) { return std::abs(a - b) < 1e-4; };
                // Only skip redundant redraws when drawing to a persistent SeparateLayerAdaptor target.
                // Caller-owned Layer targets (e.g. motionWorkLayer) are cleared by fillRect() in TJS
                // before draw() is called, so skipping there flashes an empty frame (violent flickering).
                if(isSeparateTarget && (!separate || separate->drawnBy == this) &&
                   _lastDrawnTarget == realLayer &&
                   _lastDrawnBitmap == _compositedEmoteBitmap &&
                   _lastDrawnPoseGen == _poseGeneration &&
                   _lastDrawnLayerW == layerW &&
                   _lastDrawnLayerH == layerH &&
                   feq(_lastCameraX, cameraOffset.x) && feq(_lastCameraY, cameraOffset.y) &&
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
                    _drew = false; // it still shows, with its lines
                    return;
                }

                rememberPlaces(layerW, layerH);
                if(separate) emptySeparate(*separate, baseLayer);

                // The original draws on the whole layer whatever its clip was, and leaves it without one.
                baseLayer->ResetClip();
                const tTVPRect clipRect(0, 0, baseLayer->MainImage->GetWidth(), baseLayer->MainImage->GetHeight());
                tTVPRect srcRect(0, 0, _compositedEmoteBitmap->GetWidth(), _compositedEmoteBitmap->GetHeight());

                if(EmoteGpuCompositor::available()) {
                    // One textured quad with sub-pixel placement. Rounding position and
                    // size separately made characters jitter against the background
                    // whenever the camera moved or zoomed.
                    const double l = _modelMinX, t = _modelMinY;
                    const double r = l + _modelWidth, b = t + _modelHeight;
                    const auto at = [&](double x, double y) { return _onTarget ? tTVPPointD{ x, y } : mapPt(x, y); };
                    const tTVPPointD d[4] = { at(l, t), at(r, t), at(l, b), at(r, b) };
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
                    if(TVPIntersectRect(&dirty, dirty, clipRect) && TVPIntersectRect(&dirty, dirty, image) &&
                       (!_onTarget || TVPIntersectRect(&dirty, dirty, _shownOnTarget))) {
                        if(_onTarget && _hasEffects && _content)
                            EmoteGpuCompositor::copyPixels(baseLayer->MainImage, dirty, _compositedEmoteBitmap);
                        else
                            EmoteGpuCompositor::blendToLayer(baseLayer->MainImage, dirty, _compositedEmoteBitmap, quad, 255, wholeTint(), isOpaque(baseLayer));
                        for(const auto &e : std::exchange(_loggedEffects, {})) // EffectLog.h
                            if(_onTarget) EffectLog::say("effectlog pixels player={} piece={} result: {}", EffectLog::idOf(this), e.first, EffectLog::pixels(baseLayer->MainImage, e.second));
                        baseLayer->SetImageModified(true);
                        baseLayer->Update(dirty);
                        if(separate) separate->drawn = dirty;
                    }
                } else {
                    const auto at = [&](double x, double y) { return _onTarget ? tTVPPointD{ x, y } : mapPt(x, y); };
                    tTVPPointD pts[3] = {
                        at(_modelMinX, _modelMinY),
                        at(_modelMinX + _modelWidth, _modelMinY),
                        at(_modelMinX, _modelMinY + _modelHeight)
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
                _lastCameraX = cameraOffset.x;
                _lastCameraY = cameraOffset.y;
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

            if(_isEmoteModel) { // nothing of it shows
                if(auto *separate = target != realLayer ? ncbInstanceAdaptor<SeparateLayerAdaptor>::GetNativeInstance(target) : nullptr) emptySeparate(*separate, baseLayer);
                return;
            }

            int anchorX = _hasAffineMatrix ? static_cast<int>(std::lround(_affineTx))
                                           : (layerW / 2 + static_cast<int>(_coordX));
            int anchorY = _hasAffineMatrix ? static_cast<int>(std::lround(_affineTy))
                                           : (static_cast<int>(layerH * 0.62) + static_cast<int>(_coordY));

            float scaleX = (_hasAffineMatrix && std::abs(_affineA) > 0.001) ? static_cast<float>(_affineA) : 1.0f;
            float scaleY = (_hasAffineMatrix && std::abs(_affineD) > 0.001) ? static_cast<float>(_affineD) : 1.0f;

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
        // Motions that are not driven by EmotePlayer: to the end, or to the next mark.
        void skipToSync() {
            if(auto *m = model()) {
                m->skipToSync();
                layerChanged();
            }
        }
        // 0x10065470: from 0 to below 1, for scripts and particles
        static double random() {
            static core::EmoteRandom numbers(static_cast<uint32_t>(
                std::chrono::steady_clock::now().time_since_epoch().count()));
            return numbers.next();
        }
        // 0x10032280
        tjs_uint32 getColorWeight() const { return _tint; }
        void setColorWeight(tjs_uint32 v) { _core.setColor(_tint = v); } // the core sets it in every step
        tTJSVariant onAction, onSync, outline, meshline; // as the script gave them
        tTJSVariant resourceManager; // its random() may be replaced by the script
        std::map<std::string, tTJSVariant> ownOfScript; // of a character: values under names that the original does not know
        std::string nameOfFile(const ttstr &path) const { return _resourceManager.nameOf(path); }
        std::string nameOfFile(const std::shared_ptr<PSB::PSBFile> &file) const {
            for(const auto &[name, f] : _emoteModelFiles) {
                if(f == file) return name;
            }
            return {};
        }
        static inline void (*hookModel)(Player &) = nullptr; // see ManagerOf in PlayerView.h
        double scriptRandom() const {
            iTJSDispatch2 *rm = resourceManager.Type() == tvtObject ? resourceManager.AsObjectNoAddRef() : nullptr;
            tTJSVariant v;
            return rm && TJS_SUCCEEDED(rm->FuncCall(0, TJS_W("random"), nullptr, &v, 0, nullptr, rm)) ? static_cast<double>(v.AsReal()) : random();
        }
        // 0: a mask lets through what it covers by a quarter (Motion.MaskModeStencil), 1: as much as it covers
        int maskMode = 0;
        bool debugPrint = false, queuing = false;
        // initPhysics() of the script has come
        void givePhysics() { _physicsGiven = true; }
        bool physicsGiven() const { return _physicsGiven; }
        // of the last picture, all points of its meshes
        tjs_int drawnVertices() const { return _model ? _model->processedPoints() : 0; }
        // Draws only the layers with "priorDraw" of the editor, half transparent
        bool priorDraw = false;
        // 0x100496b0: a picture in the depth lies elsewhere for each eye
        bool stereovision = false;
        std::array<double, 3> stereoCamera{};
        void setStereovision(bool on) {
            stereovision = on;
            applyPlace();
            _poseDirty = true;
        }
        // Of Motion.Player: at once, without fading, and maybe for one layer only
        void setMotionVariable(const std::string &name, double value, int flags) {
            auto *m = model();
            if(!m) return;
            m->setVariable(name, value, flags);
            _modelVariables[name] = value;
            layerChanged();
        }
        // 0x100477f0 as of the last step
        bool bounds(double (&box)[4]) {
            const auto root = rootPlace();
            if(!model() || !_model->playedOnce()) return false;
            _model->world().meshDivisionRatio = meshDivisionRatio;
            _model->makeGrids();
            return _model->bounds(box, [&root](const core::MotionPoint &p) { return root.apply(p); });
        }
        // Another look of the lines: what was drawn last time does not count any more.
        void linesChanged() { _lastDrawnTarget = nullptr; }

        // 0x100449f0 and what it writes. The offset moves the picture on the target.
        bool cameraActive = false, cameraAlive = false;
        core::MotionPoint cameraOffset;
        // Before and after each step of the model
        void placeStage() {
            const auto root = rootPlace();
            _model->stage = { root.matrix(), { root.x, root.y } };
            _model->cameraActive = cameraActive;
        }
        void followCamera() {
            cameraAlive = false;
            if(!_model) return;
            const auto c = _model->camera({ _affineA, _affineC, _affineB, _affineD });
            if(!c.eye) return;
            cameraAlive = true;
            cameraOffset = c.offset;
        }
        // From the model to the target: flip, scale, rotate, move, then the matrix of the script.
        core::MotionPoint onLayer(const core::MotionPoint &p, int width, int height) const {
            return fromRoot(rootPlace().apply(p), width, height);
        }
        core::MotionPoint fromRoot(const core::MotionPoint &s, int width, int height) const {
            // Without a matrix of the script a motion stands at the corner, as in the original. The pictures of a file
            // that is no motion have no place of their own and go where a character would stand.
            if(!_hasAffineMatrix && !_isEmoteModel) return { width * 0.5 + s.x + cameraOffset.x, height * 0.62 + s.y + cameraOffset.y };
            return { _affineA * s.x + _affineC * s.y + _affineTx + cameraOffset.x,
                     _affineB * s.x + _affineD * s.y + _affineTy + cameraOffset.y };
        }
        // Has the last draw() changed the target, or left it as it was?
        bool drewAgain() const { return _drew; }
        bool isCharacter() const { return _character; }
        // The layer behind a target, with its size
        iTJSDispatch2 *drawnLayer(iTJSDispatch2 *target, int &width, int &height) {
            iTJSDispatch2 *layer = resolveRealLayer(target);
            tTJSNI_BaseLayer *base = nullptr;
            if(!layer || TJS_FAILED(layer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, (iTJSNativeInstance **)&base)) ||
               !base || !base->MainImage) return nullptr;
            width = base->MainImage->GetWidth();
            height = base->MainImage->GetHeight();
            return layer;
        }
        void setDrawAffineTranslateMatrix(tjs_real a, tjs_real b, tjs_real c, tjs_real d,
                                          tjs_real tx, tjs_real ty) {
            _affineA = a;
            _affineB = b;
            _affineC = c;
            _affineD = d;
            _affineTx = tx;
            _affineTy = ty;
            _hasAffineMatrix = true;
        }
        double getAngle() const { return _model && _model->turns() ? _model->angle() : _place.degrees; }
        void setAngle(double degrees) {
            model();
            setRootAngle(degrees);
            layerChanged();
        }
        void setFlip(bool flipX, bool flipY) {
            _place.flipX = flipX;
            _place.flipY = flipY;
            applyPlace();
        }
        bool getFlipX() const { return _place.flipX; }
        bool getFlipY() const { return _place.flipY; }
        void setFlipX(bool v) { setFlip(v, _place.flipY); }
        void setFlipY(bool v) { setFlip(_place.flipX, v); }

        // Everything that emoteplayer.dll keeps in EmotePlayer itself.
        core::EmotePlayerCore &emote() {
            ensureMetadataLoaded();
            return _core;
        }
        // The metadata that a script gives to initPhysics(): that of one of the files that the player shows, or its own.
        void choosePhysics(const core::PsbValue &given) {
            _physicsFile.reset();
            _physics.reset();
            for(const auto &f : _emoteModelFiles) {
                if(f.second->getStructure()->root()["metadata"].data() != given.data()) continue;
                _physicsFile = f.second; // shared with every other character of these files
                return;
            }
            _physics = std::make_shared<const core::EmoteModelMetadata>(core::EmoteMetadataReader::read(given));
        }
        void choosePhysics(const core::Variant &given) {
            _physicsFile.reset();
            _physics = std::make_shared<const core::EmoteModelMetadata>(core::EmoteMetadataReaderOf<core::VariantValue>::read(core::VariantValue(given)));
        }
        std::shared_ptr<const core::EmoteModelMetadata> physics() const {
            return _physics ? _physics : EmoteSharedData::metadata(_emoteModelFiles, _physicsFile.lock());
        }
        void initPhysics() {
            if(_metadataLoaded && _model) {
                _core.initPhysics(physics()); // the motion goes on
            } else {
                _metadataLoaded = false;
                ensureMetadataLoaded();
            }
            if(auto *m = model()) m->frameProgress(0.0); // as at 0x10069090, so the next step moves the clock
            _poseDirty = true;
        }
        // The shared textures of a loaded file, made now and not when they are first drawn: unpacking a large one takes longer than a short movement
        // that a script starts together with the figure (100 ms), which then was over before it was seen. How many there are.
        int prepareTextures(const ttstr &storage) {
            ensureMetadataLoaded();
            const auto wanted = ResourceManager::getLoadedFile(storage);
            if(!wanted || !wanted->getStructure()) return 0;
            int ready = 0;
            for(const auto &f : _emoteModelFiles) {
                if(f.second != wanted) continue;
                const auto groups = wanted->getStructure()->root()["source"];
                for(size_t i = 0; i < groups.size(); ++i) {
                    const auto entry = groups.entry(i);
                    if(entry.second["texture"].type() == core::PsbValue::Dict && atlasOf(f.first, std::string(entry.first), std::string()).bitmap) ++ready;
                }
                break;
            }
            return ready;
        }

        void poseChanged() { _poseDirty = true; }
        // EffectLog.h: which functions scripts call, and whether what they name is there. what: 1 a timeline, 2 a variable
        void logCall(const char *name, int what = 0, const std::string &label = std::string(), bool timed = false, double value = 0.0) { // EffectLog.h
            if(what == 2) { // EffectLog.h
                const auto [it, first] = _pulled.try_emplace(label); // EffectLog.h
                auto &q = it->second; // EffectLog.h
                if(first) q.composited = _core.variableComposited(label), q.heard = _model ? _model->variableNamed(label) : 0.0; // EffectLog.h
                q.least = q.calls ? std::min(q.least, value) : value, q.most = q.calls ? std::max(q.most, value) : value, ++q.calls; // EffectLog.h
            } // EffectLog.h
            std::string key = name; // EffectLog.h
            if(what == 1) key += _core.hasTimeline(label) ? "" : "(nobody)"; // EffectLog.h
            if(what == 2) { // EffectLog.h
                const auto &smooth = _core.metadata().transitions; // EffectLog.h
                key += std::find(smooth.begin(), smooth.end(), label) != smooth.end() ? "(smooth" : _modelVariables.count(label) ? "(known" : "(new"; // EffectLog.h
                key += timed ? ",timed)" : ")"; // EffectLog.h
            } // EffectLog.h
            ++_logged.calls[key]; // EffectLog.h
            ++_calledEver[what == 2 ? "setVariable" : key], ++EffectLog::calledEver()[what == 2 ? "setVariable" : key]; // EffectLog.h
        } // EffectLog.h
        void setCoord(tjs_real x, tjs_real y) {
            setRootCoord(x, y);
            _core.setCoord(x, y);
        }
        double meshDivisionRatio = 1.0;
        void setMeshDivisionRatio(double ratio) {
            if(meshDivisionRatio == ratio) return;
            meshDivisionRatio = ratio;
            if(_model) _model->world().meshDivisionRatio = ratio;
            layerChanged();
        }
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
            if(!_isEmoteModel || !_model) return;
            if(!isCharacter()) { // the original shows the last step, whatever the script has set since
                if(!_model->playedOnce()) advance(0.0);
                return;
            }
            _model->world().settling = true;
            _core.frameProgress(0.0);
            _model->world().settling = false;
        }

        inline static bool _enableD3D = false;

        ResourceManager _resourceManager;

        bool _playing = false;
        std::vector<std::unique_ptr<Coloured>> _coloured;
        std::vector<std::unique_ptr<tTVPBaseBitmap>> _beforeBitmaps; // for each level of masks around effects
        std::unique_ptr<tTVPBaseBitmap> _rawShape; // of a mask that fades
        std::vector<std::unique_ptr<tTVPBaseBitmap>> _pathBitmaps; // masks within masks, when they count by their alpha
        bool _clockMoved = false; // since the last composite
        bool _drew = false; // the last draw() has changed the target
        double _lastCameraX = 0.0, _lastCameraY = 0.0;
        bool _allplaying = false;
        mutable std::string _pendingButtonName;
        tjs_real _coordX = 0;
        tjs_real _coordY = 0;
        double _affineA = 1.0;
        double _affineB = 0.0;
        double _affineC = 0.0;
        double _affineD = 1.0;
        double _affineTx = 0.0;
        double _affineTy = 0.0;
        bool _hasAffineMatrix = false;
        bool _flipX = false;
        bool _flipY = false;
        ttstr _motion;
        ttstr _chara;
        tTJSVariant _key;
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
        int _psbCacheRetries = 0;
        void freeCutBitmaps() {
            _cutShapes.clear();
            _cutBitmaps.clear();
            _beforeBitmaps.clear();
            _coloured.clear();
            freeEffectBitmaps();
        }
        // Each is as large as the target.
        void freeEffectBitmaps() {
            delete _effectBmp;
            _effectBmp = nullptr;
            _blurredRows.reset();
            _weighed.reset();
            _gathered.reset();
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
        std::vector<std::array<double, 4>> _drawnBoxes; // left, top, right, bottom on the target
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
        double _lastAffA = 0.0, _lastAffB = 0.0, _lastAffC = 0.0, _lastAffD = 0.0, _lastAffTx = 0.0, _lastAffTy = 0.0;
        bool _lastHasAffine = false;
        std::vector<PSBImageEntry> _psbImages;
        iTJSDispatch2 *_tempLayer = nullptr;
        ttstr _tempLayerPath;
        std::unordered_map<std::string, std::shared_ptr<tTVPBaseBitmap>> _nativeAtlases;
        float _emoteRenderScale = 1.0f;
        RootLook _look;
        bool _physicsGiven = false;
        std::weak_ptr<PSB::PSBFile> _physicsFile;
        std::shared_ptr<const core::EmoteModelMetadata> _physics; // of a dictionary that a script has made
        bool _storageGuessed = false;
        unsigned _seenFiles = 0;
        RootPlace _place;           // of the script; the fields above and below are what is left to do when drawing
        bool _placeInModel = false;
        float _emoteRotateRad = 0.0f;
        tTVPBaseBitmap *_compositedEmoteBitmap = nullptr;
        std::vector<CutShape> _cutShapes; // both in the order of their use in a picture
        std::vector<std::unique_ptr<tTVPBaseBitmap>> _cutBitmaps;
        size_t _usedShapes = 0, _usedCutBitmaps = 0;
        tTVPBaseBitmap *_effectBmp = nullptr; // what an effect shows instead of the model
        std::unique_ptr<tTVPBaseBitmap> _blurredRows;
        std::unique_ptr<tTVPBaseBitmap> _weighed;  // straight pixels made ready for a blur
        std::unique_ptr<tTVPBaseBitmap> _gathered; // pictures on their way to a composite of straight pixels
        tTVPRect _shownOnTarget;                // what the pictures cover there
        bool _onTarget = false;                 // the composite is a picture of the target, not of the model alone
        std::vector<std::pair<int, tTVPRect>> _loggedEffects; // EffectLog.h
        struct { // EffectLog.h: since the last line
            int steps = 0, draws = 0;
            double ms = 0.0;
            uint64_t generation = 0;
            std::vector<std::array<double, 5>> places;
            std::map<std::string, double> values;
            struct Way {
                double low[6] = { 1e300, 1e300, 1e300, 1e300, 1e300, 1e300 }, high[6] = { -1e300, -1e300, -1e300, -1e300, -1e300, -1e300 };
                void take(int k, double v) { low[k] = std::min(low[k], v), high[k] = std::max(high[k], v); }
                double way(int k) const { return high[k] > low[k] ? high[k] - low[k] : 0.0; }
            };
            std::vector<Way> ways;
            std::map<std::string, int> calls;
        } _logged; // EffectLog.h
        struct Pulled { int calls = 0; double least = 0.0, most = 0.0, composited = 0.0, heard = 0.0; }; // EffectLog.h
        std::map<std::string, Pulled> _pulled; // EffectLog.h
        std::set<std::string> _declared, _combined; // EffectLog.h
        int _declaredMotions = -1; // EffectLog.h
        std::map<std::string, int> _calledEver; // EffectLog.h
        bool _opaqueTarget = false;             // its alpha says nothing
        const iTVPBaseBitmap *_content = nullptr; // the target while something is drawn there already
        EffectGrid _effectGrid, _compositedGrid;
        bool _asLayers = false, _compositedAsLayers = false; // for a SeparateLayerAdaptor
        int _compositedMaskMode = 0;
        bool _hasEffects = false;
        tTVPBaseBitmap *_meshWarpScratchBmp = nullptr;
        std::vector<EmoteMesh> _spriteMeshes; // model-space geometry, parallel to _psbImages
        std::vector<PSBImageEntry> _compositedImages; // what _compositedEmoteBitmap shows
        std::vector<core::EmoteClip> _compositedClips;
        std::vector<std::vector<int>> _clipPaths; // of each clip: the clips from the outermost to itself
        EmoteTriangles _scratchTris;
        CompositeLists _lists;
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
