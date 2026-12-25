//
// EmotePlayerCore.h — Motion.EmotePlayer without scripts and without drawing.
//
// Port of EmotePlayer of emoteplayer.dll (0x100659b0 to 0x1007f6a0): variables, timelines,
// controls, pendulums and wind. The model itself is behind EmoteHost.
//
#pragma once

#include "MotionMath.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "EmoteControls.h"
#include "EmoteMetadata.h"
#include "EmotePhysics.h"
#include "Variant.h"

namespace motion::core {

    // The Motion.Player that shows the model.
    class EmoteHost {
    public:
        virtual ~EmoteHost() = default;
        virtual void setVariable(const std::string &name, double value) = 0;
        virtual void setRootCoord(double x, double y) = 0;
        virtual void setRootScale(double scale) = 0;
        virtual void setRootAngle(double degrees) = 0; // 0 <= degrees < 360
        virtual void setRootFlipX(bool flip) = 0;
        virtual void setRootColor(uint32_t color) = 0; // 0x80808080 changes nothing
        virtual void setCamera(double m11, double m21, double m12, double m22, double x, double y) = 0;
        // Brings all layers to the variables, frames later.
        virtual void advance(double frames) = 0;
        // Where the point shape of a layer is on the target; false when there is none.
        virtual bool pointOf(const std::string &layer, double &x, double &y) = 0;
        virtual bool hasVariable(const std::string &name) const = 0;
        virtual double variable(const std::string &name) const = 0;
        virtual bool variableRange(const std::string &name, EmoteRange &range) const = 0;
    };

    class EmotePlayerCore {
    public:
        enum TimelineFlags { Parallel = 1, Difference = 2, Finishing = 4 };

        explicit EmotePlayerCore(EmoteHost &host) : _host(&host), _metadata(std::make_shared<EmoteModelMetadata>()) {
            _color.set({ 128.0f, 128.0f, 128.0f, 255.0f }, 0.0f, 0.0f);
            _scale.set(1.0f, 0.0f, 0.0f);
            _cameraScale.set(1.0f, 0.0f, 0.0f);
        }
        EmotePlayerCore(const EmotePlayerCore &) = delete;
        EmotePlayerCore &operator=(const EmotePlayerCore &) = delete;

        EmoteRandom &random = EmoteRandom::shared();
        float hairScale = 1.0f, bustScale = 1.0f, partsScale = 1.0f;
        bool blinkSuspended = false;
        bool directEdit = false; // no physics: what swings is set like any other variable (0x10068320)

        // Takes the model over; everything starts at rest.
        void initPhysics(std::shared_ptr<const EmoteModelMetadata> metadata) {
            _metadata = std::move(metadata);
            const EmoteModelMetadata &m = *_metadata;
            _routes.clear();
            _values.clear();
            _raw.clear();
            _timelines.clear();
            _playing.clear();
            _busts.clear();
            for(const auto &d : m.busts) _busts.emplace_back(d);
            _hairs.clear();
            for(const auto &d : m.hairs) _hairs.emplace_back(d);
            _parts.clear();
            for(const auto &d : m.parts) _parts.emplace_back(d);
            _eyes.clear();
            _eyebrows.clear();
            _mouths.clear();
            _transitions.clear();
            _selectors.clear();
            _orbits.assign(m.orbits.size(), Orbit());
            _mirrored.clear();

            const auto route = [&](const std::string &name, Route::Kind kind, size_t index) {
                _routes.emplace(name, Route{ kind, index });
            };
            for(const auto &d : m.busts) route(d.lr, Route::Physics, 0), route(d.ud, Route::Physics, 0);
            for(const auto *list : { &m.hairs, &m.parts }) {
                for(const auto &d : *list)
                    for(const auto *name : { &d.lr, &d.lrm, &d.ud }) route(*name, Route::Physics, 0);
            }
            for(const auto &d : m.eyes) {
                route(d.label, Route::Eye, _eyes.size());
                _eyes.push_back({ &d, EmoteFrameControl(d.graph, static_cast<float>(d.beginFrame)), EmoteBlink(d, random) });
            }
            for(const auto &d : m.eyebrows) {
                route(d.label, Route::Eyebrow, _eyebrows.size());
                _eyebrows.push_back({ &d, EmoteFrameControl(d.graph, static_cast<float>(d.beginFrame)) });
            }
            for(const auto &d : m.mouths) {
                route(d.label, Route::Mouth, _mouths.size());
                route(d.talkLabel, Route::Mouth, _mouths.size());
                _mouths.emplace_back(d);
            }
            _transitions.reserve(m.transitions.size()); // selectors point into it
            for(const auto &name : m.transitions) {
                route(name, Route::Transition, _transitions.size());
                _transitions.push_back({ name, EmoteFloatControl(), true });
            }
            for(const auto &d : m.selectors) {
                std::vector<EmoteFloatControl *> parts;
                for(const auto &o : d.options) {
                    Transition *t = transition(o.label);
                    parts.push_back(t ? &t->control : nullptr);
                }
                route(d.label, Route::Selector, _selectors.size());
                _selectors.push_back({ EmoteSelector(d, std::move(parts)), true });
            }
            for(const auto &name : m.immediates) route(name, Route::Immediate, 0);
            for(const auto &d : m.timelines) { // of several with one name the first counts
                auto &t = _timelines[d.label];
                if(!t.def) t.def = &d;
            }

            _mirror = m.mirror != _userMirror;
            _host->setRootFlipX(_mirror);
            _toModel = 1.0 / (static_cast<double>(_scale.value()) * m.scale);
            applySelectorEnabled();
            skip();
        }

        const EmoteModelMetadata &metadata() const { return *_metadata; }

        // ---- the place on the target

        void setCoord(double x, double y, double frames = 0.0, double easing = 0.0) {
            _dirty = true;
            _coord.set({ f(x), f(y) }, f(frames), power(easing));
        }
        void setScale(double scale, double frames = 0.0, double easing = 0.0) {
            _dirty = true;
            _scale.set(f(scale), f(frames), power(easing));
        }
        void setRotate(double angle, double frames = 0.0, double easing = 0.0) {
            _dirty = true;
            _rotate.set(f(angle), f(frames), power(easing));
        }
        void setColor(uint32_t color, double frames = 0.0, double easing = 0.0) {
            _dirty = true;
            _color.set({ f(color & 0xFF), f(color >> 8 & 0xFF), f(color >> 16 & 0xFF), f(color >> 24) }, f(frames),
                       power(easing));
        }
        void setCameraCoord(double x, double y, double frames = 0.0, double easing = 0.0) {
            _dirty = true;
            if(x != 0.0 || y != 0.0) _cameraActive = true;
            _cameraCoord.set({ f(x), f(y) }, f(frames), power(easing));
        }
        void setCameraScale(double scale, double frames = 0.0, double easing = 0.0) {
            _dirty = true;
            if(scale != 1.0) _cameraActive = true;
            _cameraScale.set(f(scale), f(frames), power(easing));
        }
        void setCameraRotate(double angle, double frames = 0.0, double easing = 0.0) {
            _dirty = true;
            if(angle != 0.0) _cameraActive = true;
            _cameraRotate.set(f(angle), f(frames), power(easing));
        }
        void setMirror(bool mirror) {
            _userMirror = mirror;
            _mirror = _metadata->mirror != mirror;
            _host->setRootFlipX(_mirror);
            skip();
        }
        bool mirror() const { return _userMirror; }

        // ---- wind and pushes

        void startWind(double start, double goal, double speed, double min, double max) {
            _wind.start(start, goal, speed, min, max, _metadata->scale);
        }
        void stopWind() { _wind.stop(); }
        int routeOf(const std::string &name) const { // EffectLog.h: 0 physics, eye, brow, mouth, 4 transition, 5 selector, 6 at once, 7 none
            const auto it = _routes.find(name);
            return it != _routes.end() ? static_cast<int>(it->second.kind) : 7;
        }
        std::string windText() const { return _wind.text(); } // EffectLog.h

        // part: "bust", "hair" or "parts"
        void setOuterForce(const std::string &part, double x, double y, double frames = 0.0, double easing = 0.0) {
            _dirty = true;
            if(auto *p = part == "bust" ? &_pushBust : part == "hair" ? &_pushHair : part == "parts" ? &_pushParts : nullptr)
                p->force.set({ f(x), f(y) }, f(frames), power(easing));
        }

        // ---- variables

        void setVariable(const std::string &name, double value, double frames = 0.0, double easing = 0.0) {
            impl_setVariable(name, value, frames, power(easing));
        }
        // before mixing and clamping
        double variableBuffer(const std::string &name) const {
            const auto it = _values.find(name);
            return it != _values.end() ? it->second : 0.0;
        }
        void setVariableBuffer(const std::string &name, double value) { _values[name] = value; }
        double variable(const std::string &name) const {
            if(_host->hasVariable(name)) return _host->variable(name);
            const auto it = _values.find(name);
            return it != _values.end() ? it->second : _host->variable(name);
        }
        double variableComposited(const std::string &name) const {
            const auto it = _raw.find(name);
            return withDifferences(it != _raw.end() ? it->second : variable(name), name);
        }
        bool variableRange(const std::string &name, EmoteRange &range) const {
            const auto it = _metadata->variableRanges.find(name);
            if(it == _metadata->variableRanges.end()) return _host->variableRange(name, range);
            range = it->second;
            return true;
        }
        // Without those that a selector looks after, or that one.
        std::vector<std::string> variableKeys() const {
            auto keys = _metadata->variableKeys;
            const auto drop = [&](const std::string &name) {
                keys.erase(std::remove(keys.begin(), keys.end(), name), keys.end());
            };
            for(const auto &s : _selectors) {
                if(!_selectorEnabled) {
                    drop(s.control.def().label);
                    continue;
                }
                for(const auto &o : s.control.def().options) {
                    if(const_cast<EmotePlayerCore *>(this)->transition(o.label)) drop(o.label);
                }
            }
            return keys;
        }

        bool selectorEnabled() const { return _selectorEnabled; }
        void setSelectorEnabled(bool enabled) {
            _selectorEnabled = enabled;
            applySelectorEnabled();
        }
        bool isSelectorTarget(const std::string &name) const {
            for(const auto &s : _selectors) {
                if(s.control.optionOf(name) >= 0) return true;
            }
            return false;
        }
        // Shows only this option and gives its variable free.
        void activateSelectorTarget(const std::string &name) { selectorTarget(name, true); }
        void deactivateSelectorTarget(const std::string &name) { selectorTarget(name, false); }

        // ---- timelines

        std::vector<std::string> timelineLabels(bool diff) const {
            std::vector<std::string> out;
            for(const auto &d : _metadata->timelines) {
                if(d.isDiff == diff) out.push_back(d.label);
            }
            return out;
        }
        bool hasTimeline(const std::string &label) const { return _timelines.count(label) != 0; }

        bool playTimeline(const std::string &label, int flags) {
            if(!(flags & Parallel)) stopTimeline();
            const auto it = _timelines.find(label);
            if(it == _timelines.end()) return false;
            Timeline &t = it->second;
            if(std::find(_playing.begin(), _playing.end(), &t) == _playing.end()) _playing.push_back(&t);
            t.flags = flags;
            t.stopWhenBlendDone = false;
            t.blendRatio = 1.0f;
            t.blend.set(1.0f, 0.0f, 0.0f);
            t.tracks.resize(t.def->tracks.size());
            t.loaded = true;
            if(flags & Difference) {
                for(auto &track : t.tracks) track.difference.set(0.0f, 0.0f, 0.0f);
            }
            jumpTo(t, 0.0);
            return true;
        }
        void stopTimeline(const std::string &label = std::string()) {
            if(label.empty()) _playing.clear();
            else
                _playing.erase(std::remove_if(_playing.begin(), _playing.end(),
                                              [&](const Timeline *t) { return t->def->label == label; }),
                               _playing.end());
        }
        // An empty label asks for any timeline.
        bool timelinePlaying(const std::string &label = std::string()) const {
            return label.empty() ? !_playing.empty()
                                 : std::any_of(_playing.begin(), _playing.end(),
                                               [&](const Timeline *t) { return t->def->label == label; });
        }
        void setTimelineBlendRatio(const std::string &label, double ratio, double frames = 0.0, double easing = 0.0,
                                   bool stopWhenDone = false) {
            if(Timeline *t = loaded(label)) {
                t->blend.set(f(ratio), f(frames), power(easing));
                t->stopWhenBlendDone = stopWhenDone;
            }
        }
        double timelineBlendRatio(const std::string &label) const {
            const Timeline *t = const_cast<EmotePlayerCore *>(this)->loaded(label);
            return t ? t->blendRatio : 0.0;
        }
        void fadeInTimeline(const std::string &label, double frames = 0.0, double easing = 0.0) {
            if(!timelinePlaying(label)) {
                playTimeline(label, Parallel | Difference);
                setTimelineBlendRatio(label, 0.0);
            }
            setTimelineBlendRatio(label, 1.0, frames, easing);
        }
        void fadeOutTimeline(const std::string &label, double frames = 0.0, double easing = 0.0) {
            setTimelineBlendRatio(label, 0.0, frames, easing, true);
        }
        // Both answer only for a timeline that was played before.
        bool loopTimeline(const std::string &label) const {
            // Until it is played for the first time, the original knows nothing but its name, and 0 for where it loops.
            const auto it = _timelines.find(label);
            return it != _timelines.end() && (!it->second.loaded || it->second.def->loopBegin >= 0.0);
        }
        double timelineTotalFrameCount(const std::string &label) const {
            const Timeline *t = const_cast<EmotePlayerCore *>(this)->loaded(label);
            return t && t->def->loopBegin < 0.0 ? t->def->lastTime : 0.0;
        }
        struct TimelineInfo {
            std::string label;
            int flags;
            double blendRatio;
        };
        std::vector<TimelineInfo> playingTimelines() const {
            std::vector<TimelineInfo> out;
            for(const Timeline *t : _playing) out.push_back({ t->def->label, t->flags, t->blendRatio });
            return out;
        }

        // Whether something is on its way that will come to rest (0x10067a50).
        bool animating() const {
            if(_coord.moving() || _scale.moving() || _rotate.moving() || _cameraCoord.moving() ||
               _cameraScale.moving() || _cameraRotate.moving()) return true;
            for(const Timeline *t : _playing) {
                if(t->blend.moving() || t->def->loopBegin < 0.0) return true;
            }
            const auto byTimeline = [&](const std::string &name) {
                for(const Timeline *t : _playing)
                    for(const auto &track : t->def->tracks)
                        if(track.varId == name) return true;
                return false;
            };
            for(const auto &s : _selectors) {
                if(s.control.moving() && !byTimeline(s.control.def().label)) return true;
            }
            for(const auto &t : _transitions) {
                if(t.control.moving() && !byTimeline(t.name)) return true;
            }
            for(const auto &e : _eyes) {
                if(e.control.moving() && !byTimeline(e.def->label)) return true;
            }
            for(const auto &e : _eyebrows) {
                if(e.control.moving() && !byTimeline(e.def->label)) return true;
            }
            for(const auto &m : _mouths) {
                if(m.talk.moving() && !byTimeline(m.def().label) && !byTimeline(m.def().talkLabel)) return true;
            }
            return false;
        }

        // ---- time

        void progress(double ms) { frameProgress(ms * 60.0 / 1000.0); }

        void frameProgress(double frames) {
            advanceOrbits(frames);
            advanceTimelines(frames);
            for(double rest = frames; rest > 0.0 || _dirty;) {
                _dirty = false;
                const double part = !directEdit && rest >= 1.1 ? 1.1 : rest;
                stepControls(f(part));
                _wind.step(f(part), random);
                rest -= part;
            }
            sendVariables();
            _host->advance(frames);
            if(!directEdit && frames != 0.0) simulate(frames);
        }

        // Everything arrives now; timelines that play once are over (0x10068a80).
        void skip() {
            for(size_t i = 0; i < _playing.size();) {
                Timeline &t = *_playing[i];
                if(t.def->loopBegin >= 0.0) {
                    t.blend.finish();
                    ++i;
                } else {
                    playUntil(t, t.def->lastTime, true);
                    _playing.erase(_playing.begin() + static_cast<std::ptrdiff_t>(i));
                }
            }
            for(Push *p : { &_pushBust, &_pushHair, &_pushParts }) {
                p->force.finish();
                p->x = p->y = 0.0;
            }
            _pushRotate.finish();
            for(auto &b : _busts) b.rebase();
            for(auto &h : _hairs) h.rebase();
            for(auto &h : _parts) h.rebase();
            for(auto &e : _eyes) e.control.finish();
            for(auto &e : _eyebrows) e.control.finish();
            for(auto &m : _mouths) m.talk.finish();
            for(auto &s : _selectors) s.control.finish();
            for(auto &t : _transitions) t.control.finish();
            _coord.finish();
            _scale.finish();
            _rotate.finish();
            _color.finish();
            _cameraCoord.finish();
            _cameraScale.finish();
            _cameraRotate.finish();
        }

        // Timelines that play once end; what they moved still travels (0x1007e9a0).
        void pass() {
            for(size_t i = 0; i < _playing.size();) {
                Timeline &t = *_playing[i];
                if(t.def->loopBegin >= 0.0) {
                    ++i;
                    continue;
                }
                const bool diff = (t.flags & Difference) != 0;
                if(diff) {
                    if(t.flags & Finishing) {
                        ++i;
                        continue;
                    }
                    t.blend.set(0.0f, 20.0f, 0.0f);
                    t.stopWhenBlendDone = true;
                    t.flags |= Finishing;
                }
                for(size_t n = 0; n < t.def->tracks.size(); ++n) {
                    const auto &track = t.def->tracks[n];
                    if(diff && !track.instant) continue;
                    for(size_t k = t.tracks[n].at + 1; k < track.keyframes.size(); ++k) {
                        const auto &key = track.keyframes[k];
                        if(!key.empty) impl_setVariable(track.varId, key.value, key.time, key.power);
                    }
                }
                if(diff) ++i;
                else _playing.erase(_playing.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }

        // ---- state for scripts, with the keys of the original

        // 0x10068b70: what was asked for has to begin first, or it would not be saved. The
        // original steps the eyebrows twice and the eyes not at all.
        Variant serialize() {
            advanceTimelines(0.0, true);
            for(auto &e : _eyebrows) _values[e.def->label] = e.control.step(0.0f);
            stepMouths(0.0f);
            stepSelectors(0.0f);
            stepTransitions(0.0f);
            stepRoot(0.0f);
            Variant d = Variant::dictionary();
            Variant list = Variant::array();
            for(const Timeline *t : _playing) {
                Variant v = Variant::dictionary();
                v.set("label", t->def->label);
                v.set("flags", t->flags | Parallel);
                v.set("curTime", t->time);
                v.set("blendRatioCtrl", t->blend.save());
                v.set("stopWhenBlendDone", t->stopWhenBlendDone);
                list.add(v);
            }
            d.set("timeline", list);
            list = Variant::array();
            for(const auto &e : _eyes) list.add(e.control.save(e.def->label));
            d.set("eye", list);
            list = Variant::array();
            for(const auto &e : _eyebrows) list.add(e.control.save(e.def->label));
            d.set("eyebrow", list);
            list = Variant::array();
            for(const auto &m : _mouths) list.add(m.save());
            d.set("mouth", list);
            list = Variant::array();
            for(const auto &t : _transitions) {
                Variant v = t.control.save();
                v.set("label", t.name);
                list.add(v);
            }
            d.set("transition", list);
            list = Variant::array();
            for(const auto &s : _selectors) list.add(s.control.save());
            d.set("selector", list);
            Variant b = Variant::dictionary();
            b.set("coord", _coord.save());
            b.set("scale", _scale.save());
            b.set("color", _color.save());
            b.set("rotate", _rotate.save());
            b.set("ccoord", _cameraCoord.save());
            b.set("cscale", _cameraScale.save());
            b.set("crotate", _cameraRotate.save());
            b.set("cactive", _cameraActive);
            d.set("base", b);
            Variant o = Variant::dictionary();
            o.set("bust", _pushBust.force.save());
            o.set("hair", _pushHair.force.save());
            o.set("parts", _pushParts.force.save());
            o.set("rot", _pushRotate.save());
            o.set("bustOffset", _pushBust.save());
            o.set("hairOffset", _pushHair.save());
            o.set("partsOffset", _pushParts.save());
            d.set("outerforce", o);
            return d;
        }

        void unserialize(const Variant &d) {
            // 0x1007f360: plays every keyframe up to the time again, it does not jump there.
            stopTimeline();
            const Variant &timelines = d["timeline"];
            for(size_t i = 0; i < timelines.size(); ++i) {
                const Variant &v = timelines[i];
                const std::string &label = v["label"].string();
                if(!playTimeline(label, static_cast<int>(v["flags"].integer()))) continue;
                Timeline &t = _timelines[label];
                playUntil(t, f(v["curTime"].real()), true);
                t.blend.load(v["blendRatioCtrl"]);
                t.stopWhenBlendDone = v["stopWhenBlendDone"].integer() != 0;
            }
            each(d["eye"], [&](const std::string &label, const Variant &v) {
                for(auto &e : _eyes) if(e.def->label == label) e.control.load(v);
            });
            each(d["eyebrow"], [&](const std::string &label, const Variant &v) {
                for(auto &e : _eyebrows) if(e.def->label == label) e.control.load(v);
            });
            each(d["mouth"], [&](const std::string &label, const Variant &v) {
                for(auto &m : _mouths) if(m.def().label == label) m.load(v);
            });
            each(d["transition"], [&](const std::string &label, const Variant &v) {
                if(Transition *t = transition(label)) t->control.load(v);
            });
            each(d["selector"], [&](const std::string &label, const Variant &v) {
                for(auto &s : _selectors) if(s.control.def().label == label) s.control.load(v);
            });
            const Variant &b = d["base"];
            if(b.type() == Variant::Dictionary) {
                _coord.load(b["coord"]);
                _scale.load(b["scale"]);
                _color.load(b["color"]);
                _rotate.load(b["rotate"]);
                _cameraCoord.load(b["ccoord"]);
                _cameraScale.load(b["cscale"]);
                _cameraRotate.load(b["crotate"]);
                _cameraActive = b["cactive"].integer() != 0;
            }
            const Variant &o = d["outerforce"];
            if(o.type() == Variant::Dictionary) {
                _pushBust.force.load(o["bust"]);
                _pushHair.force.load(o["hair"]);
                _pushParts.force.load(o["parts"]);
                _pushRotate.load(o["rot"]);
                _pushBust.load(o["bustOffset"]);
                _pushHair.load(o["hairOffset"]);
                _pushParts.load(o["partsOffset"]);
            }
            _dirty = true;
        }

    private:
        struct Route {
            enum Kind { Physics, Eye, Eyebrow, Mouth, Transition, Selector, Immediate } kind;
            size_t index;
        };
        struct Eye {
            const EmoteEyeControlDef *def;
            EmoteFrameControl control;
            EmoteBlink blink;
        };
        struct Eyebrow {
            const EmoteEyebrowControlDef *def;
            EmoteFrameControl control;
        };
        struct Transition {
            std::string name;
            EmoteFloatControl control;
            bool enabled;
        };
        struct Selector {
            EmoteSelector control;
            bool enabled;
        };
        struct Orbit {
            double time = 0.0;
            bool begun = false;
        };
        struct Timeline {
            const EmoteTimelineDef *def = nullptr;
            struct Track {
                size_t at = 0; // the keyframe that was reached last
                EmoteFloatControl difference;
                double value = 0.0; // of difference
            };
            std::vector<Track> tracks;
            bool loaded = false; // was played before
            EmoteFloatControl blend;
            float blendRatio = 1.0f;
            bool stopWhenBlendDone = false;
            int flags = 0;
            double time = 0.0;
        };
        // How far setOuterForce() has shifted a kind of pendulums, and what still shifts them.
        struct Push {
            EmoteVectorControl<2> force;
            double x = 0.0, y = 0.0;
            void step(double frames) {
                const auto &v = force.step(f(frames));
                x += v[0] * frames;
                y += v[1] * frames;
            }
            EmoteVec2 offset() const { return { f(x), f(y) }; }
            Variant save() const {
                Variant d = Variant::dictionary();
                d.set("x", x);
                d.set("y", y);
                return d;
            }
            // The original reads "x" for both (0x10069ab0), so y is lost.
            void load(const Variant &d) { x = y = d["x"].real(); }
        };

        template <class T>
        static float f(T v) { return static_cast<float>(v); }
        static float power(double easing) { return emoteEasingPower(easing); }

        template <class F>
        static void each(const Variant &list, F &&use) {
            for(size_t i = 0; i < list.size(); ++i) use(list[i]["label"].string(), list[i]);
        }

        Transition *transition(const std::string &name) {
            for(auto &t : _transitions) {
                if(t.name == name) return &t;
            }
            return nullptr;
        }
        Timeline *loaded(const std::string &label) {
            const auto it = _timelines.find(label);
            return it != _timelines.end() && it->second.loaded ? &it->second : nullptr;
        }

        void impl_setVariable(const std::string &name, double value, double frames, float power) {
            const auto it = _routes.find(name);
            if(it == _routes.end()) {
                _values[name] = value;
                return;
            }
            _dirty = true;
            const size_t i = it->second.index;
            switch(it->second.kind) {
                case Route::Physics:
                    if(directEdit) _values[name] = value;
                    break;
                case Route::Eye: _eyes[i].control.set(f(value), f(frames), power); break;
                case Route::Eyebrow: _eyebrows[i].control.set(f(value), f(frames), power); break;
                case Route::Mouth:
                    if(name == _mouths[i].def().label) _mouths[i].setShape(static_cast<int>(value));
                    else _mouths[i].talk.set(f(value), f(frames), power);
                    break;
                case Route::Transition:
                    if(_transitions[i].enabled) _transitions[i].control.set(f(value), f(frames), power);
                    break;
                case Route::Selector:
                    if(_selectors[i].enabled) _selectors[i].control.set(f(value), f(frames), power);
                    break;
                case Route::Immediate: _values[name] = value; break;
            }
        }

        // 0x10078c80
        void applySelectorEnabled() {
            _dirty = true;
            for(auto &s : _selectors) {
                s.enabled = _selectorEnabled;
                if(_selectorEnabled) s.control.show(0);
                for(const auto &o : s.control.def().options) {
                    Transition *t = transition(o.label);
                    if(!t) continue;
                    t->enabled = !_selectorEnabled;
                    if(!_selectorEnabled) t->control.set(0.0f, 0.0f, 0.0f);
                }
            }
        }

        void selectorTarget(const std::string &name, bool active) {
            for(auto &s : _selectors) {
                const int option = s.control.optionOf(name);
                if(option < 0) continue;
                s.control.show(active ? option : 0);
                s.enabled = !active;
                transition(name)->enabled = active;
                stepSelectors(0.0f);
                stepTransitions(0.0f);
                return;
            }
        }

        // 0x1007e140
        void jumpTo(Timeline &t, double time) {
            for(size_t n = 0; n < t.def->tracks.size(); ++n) {
                const auto &track = t.def->tracks[n];
                const auto &keys = track.keyframes;
                size_t at = 0;
                std::ptrdiff_t last = -1;
                for(; at + 1 < keys.size(); ++at) {
                    if(!keys[at].empty) last = static_cast<std::ptrdiff_t>(at);
                    if(time >= keys[at].time && keys[at + 1].time > time) break;
                }
                t.tracks[n].at = at;
                if(last >= 0) reach(t, n, static_cast<size_t>(last), time);
            }
            t.time = time;
        }

        // The keyframe was reached at time: its value is where the variable goes from here.
        void reach(Timeline &t, size_t n, size_t key, double time) {
            const auto &track = t.def->tracks[n];
            const auto &k = track.keyframes[key];
            const double next = key + 1 < track.keyframes.size() ? track.keyframes[key + 1].time : time;
            const double frames = std::max(next - time - 1.0, 0.0);
            if((t.flags & Difference) && !track.instant) t.tracks[n].difference.set(f(k.value), f(frames), k.power);
            else impl_setVariable(track.varId, k.value, frames, k.power);
        }

        // 0x1007e3b0
        void playUntil(Timeline &t, double time, bool inclusive) {
            for(size_t n = 0; n < t.def->tracks.size(); ++n) {
                const auto &track = t.def->tracks[n];
                if((t.flags & Finishing) && track.instant) continue;
                size_t &at = t.tracks[n].at;
                while(at + 1 < track.keyframes.size()) {
                    const double next = track.keyframes[at + 1].time;
                    if(inclusive ? time < next : time <= next) break;
                    ++at;
                    if(!track.keyframes[at].empty) reach(t, n, at, time);
                }
            }
            t.time = time;
        }

        // 0x1007e620
        void mixDifferences(Timeline &t, double frames) {
            if(!(t.flags & Difference)) return;
            t.blendRatio = t.blend.step(f(frames));
            for(size_t n = 0; n < t.tracks.size(); ++n) {
                const auto &track = t.def->tracks[n];
                if(!track.instant) t.tracks[n].value = t.tracks[n].difference.step(f(frames));
            }
        }

        // 0x1007e6c0
        void advanceTimelines(double frames, bool always = false) {
            if(frames == 0.0 && !always) return;
            for(size_t i = 0; i < _playing.size();) {
                Timeline &t = *_playing[i];
                const EmoteTimelineDef &d = *t.def;
                bool over = false;
                if(d.loopBegin < 0.0) {
                    playUntil(t, frames + t.time, true);
                    mixDifferences(t, frames);
                    over = t.time >= d.lastTime;
                } else {
                    double rest = frames;
                    while(t.time + rest >= d.loopEnd) {
                        rest -= d.loopEnd - t.time;
                        playUntil(t, d.loopEnd, false);
                        jumpTo(t, d.loopBegin);
                        if(d.loopEnd <= d.loopBegin) break; // a damaged file would never end
                    }
                    playUntil(t, std::max(rest, 0.0) + t.time, true);
                    mixDifferences(t, rest);
                }
                if(!over) over = t.stopWhenBlendDone && !t.blend.moving();
                if(over) _playing.erase(_playing.begin() + static_cast<std::ptrdiff_t>(i));
                else ++i;
            }
        }

        // 0x1007caa0
        void advanceOrbits(double frames) {
            for(size_t i = 0; i < _orbits.size(); ++i) {
                const EmoteOrbitDef &d = _metadata->orbits[i];
                Orbit &o = _orbits[i];
                const double count = static_cast<double>(d.values.size());
                if(d.values.empty()) continue;
                int now = 0;
                if(!o.begun) {
                    o.begun = true;
                    o.time = 0.0;
                } else {
                    const int before = motionInt(count * o.time / d.interval);
                    o.time = std::fmod(o.time + frames, d.interval);
                    now = motionInt(count * o.time / d.interval);
                    if(now == before) continue;
                }
                const double travel = d.tween ? d.interval / count * (now + 1) - o.time : 0.0;
                impl_setVariable(d.label, d.values[std::min<size_t>(static_cast<size_t>(now), d.values.size() - 1)], travel, 1.0f);
            }
        }

        void stepSelectors(float frames) {
            for(auto &s : _selectors) _values[s.control.def().label] = s.control.step(frames);
        }
        void stepTransitions(float frames) {
            for(auto &t : _transitions) _values[t.name] = t.control.step(frames);
        }

        void stepControls(float frames) {
            for(auto &e : _eyes) {
                const float value = e.control.step(frames);
                e.blink.step(frames, blinkSuspended, random);
                _values[e.def->label] = e.blink.apply(value);
                _raw[e.def->label] = value;
            }
            for(auto &e : _eyebrows) _values[e.def->label] = e.control.step(frames);
            stepMouths(frames);
            stepSelectors(frames);
            stepTransitions(frames);
            stepRoot(frames);
        }

        void stepMouths(float frames) {
            for(auto &m : _mouths) {
                _values[m.def().talkLabel] = m.talk.step(frames);
                _values[m.def().label] = m.shape();
            }
        }

        // 0x1006d330
        void stepRoot(float frames) {
            const auto &at = _coord.step(frames);
            _host->setRootCoord(at[0], at[1]);
            const auto &c = _color.step(frames);
            _host->setRootColor(static_cast<uint32_t>(c[0]) | static_cast<uint32_t>(c[1]) << 8 |
                                static_cast<uint32_t>(c[2]) << 16 | static_cast<uint32_t>(c[3]) << 24);
            const double scale = _scale.step(frames);
            _host->setRootScale(scale);
            _toModel = 1.0 / (scale * _metadata->scale);
            _rootAngle = _rotate.step(frames) * 360.0 / 6.283185307179586;
            _host->setRootAngle(_rootAngle);
            if(_cameraActive) {
                const auto &p = _cameraCoord.step(frames);
                const double zoom = _cameraScale.step(frames), angle = _cameraRotate.step(frames);
                const double s = f(motionSin(angle)), k = f(motionCos(angle));
                _host->setCamera(zoom * k, zoom * s, -(zoom * s), zoom * k, p[0], p[1]);
            }
        }

        // What the difference timelines add (0x1007ec80).
        // They are added one after the other to what is there, which is not always the same as their sum.
        double withDifferences(double sum, const std::string &name) const {
            for(const Timeline *t : _playing) {
                if(!(t->flags & Difference)) continue;
                for(size_t n = 0; n < t->tracks.size(); ++n) {
                    const auto &track = t->def->tracks[n];
                    if(!track.instant && track.varId == name)
                        sum += t->blendRatio * t->tracks[n].value;
                }
            }
            return sum;
        }

        // 0x1007c280
        bool isMirrored(const std::string &name) {
            if(!_mirror) return false;
            const auto it = _mirrored.find(name);
            if(it != _mirrored.end()) return it->second;
            const auto &parts = _metadata->mirroredNames;
            return _mirrored[name] = std::any_of(parts.begin(), parts.end(), [&](const std::string &p) {
                       return name.find(p) != std::string::npos;
                   });
        }

        // 0x1007a930 and 0x1007a1e0
        void sendVariables() {
            for(const auto &[name, value] : _values) {
                const double v = withDifferences(value, name);
                _host->setVariable(name, isMirrored(name) ? -v : v);
            }
            for(const auto &c : _metadata->clamps) {
                const auto lr = _values.find(c.lr), ud = _values.find(c.ud);
                double x = withDifferences(lr != _values.end() ? lr->second : 0.0, c.lr);
                double y = withDifferences(ud != _values.end() ? ud->second : 0.0, c.ud);
                emoteClamp(c, x, y);
                _host->setVariable(c.lr, isMirrored(c.lr) ? -x : x);
                _host->setVariable(c.ud, y);
            }
        }

        // Moves everything that hangs on the model (0x1006db10, 0x1006f0b0, 0x10071320).
        void simulate(double frames) {
            _pushBust.step(frames);
            _pushHair.step(frames);
            _pushParts.step(frames);
            const double push = _pushRotate.step(f(frames));
            const double angle = _rootAngle * 3.141592653589793 * 2.0 / 360.0;
            EmoteVec2 at;
            const auto anchor = [&](const std::string &layer) -> const EmoteVec2 * {
                double x, y;
                if(!_host->pointOf(layer, x, y)) return nullptr;
                if(std::fabs(push) > 2.220446049250313e-16) {
                    const double cx = _coord.values()[0], cy = _coord.values()[1], s = motionSin(push), c = motionCos(push);
                    const double dx = x - cx, dy = y - cy;
                    x = cx + dx * c - dy * s;
                    y = cy + dy * c + dx * s;
                }
                at = { f(x * _toModel), f(y * _toModel) };
                return &at;
            };
            for(auto &b : _busts) {
                b.advance(anchor(b.def().baseLayer), _pushBust.offset(), frames, bustScale, f(angle + push));
                _values[b.def().lr] = b.lr;
                _values[b.def().ud] = b.ud;
            }
            const auto swing = [&](std::vector<EmotePendulum> &list, const Push &p, float scale) {
                for(auto &h : list) {
                    h.advance(anchor(h.def().baseLayer), p.offset(), frames, scale, f(angle), _wind);
                    _values[h.def().lr] = h.lr;
                    _values[h.def().lrm] = h.lrm;
                    _values[h.def().ud] = h.ud;
                }
            };
            swing(_hairs, _pushHair, hairScale);
            swing(_parts, _pushParts, partsScale);
        }

        EmoteHost *_host;
        std::shared_ptr<const EmoteModelMetadata> _metadata; // never null
        std::unordered_map<std::string, Route> _routes;
        std::map<std::string, double> _values;
        std::map<std::string, double> _raw; // eyes without their blinking
        std::unordered_map<std::string, bool> _mirrored;
        std::map<std::string, Timeline> _timelines;
        std::vector<Timeline *> _playing;
        std::vector<EmoteBust> _busts;
        std::vector<EmotePendulum> _hairs, _parts;
        std::vector<Eye> _eyes;
        std::vector<Eyebrow> _eyebrows;
        std::vector<EmoteMouthControl> _mouths;
        std::vector<Transition> _transitions;
        std::vector<Selector> _selectors;
        std::vector<Orbit> _orbits;
        EmoteWind _wind;
        EmoteVectorControl<2> _coord, _cameraCoord;
        EmoteVectorControl<4> _color;
        EmoteFloatControl _scale, _cameraScale;
        EmoteRotateControl _rotate, _cameraRotate, _pushRotate;
        Push _pushBust, _pushHair, _pushParts;
        double _toModel = 1.0, _rootAngle = 0.0;
        bool _dirty = true, _cameraActive = false, _selectorEnabled = true;
        bool _userMirror = false, _mirror = false;
    };

} // namespace motion::core
