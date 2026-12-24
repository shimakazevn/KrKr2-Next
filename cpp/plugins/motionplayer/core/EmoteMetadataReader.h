//
// EmoteMetadataReader.h — "metadata" of a model file -> EmoteModelMetadata.
//
// What the readers behind EmotePlayer::initPhysics (0x10069090) take from it.
//
#pragma once

#include <algorithm>
#include <cstdlib>

#include "EmoteControls.h"
#include "PsbObject.h"

namespace motion::core {

    // Value: PsbValue, or VariantValue for a dictionary that a script has made.
    template <class Value>
    class EmoteMetadataReaderOf {
    public:
        static EmoteModelMetadata read(const Value &md) {
            EmoteModelMetadata m;
            m.mirror = md["mirror"] && md["mirror"].asBool();
            m.scale = md.number("scale", 1.0); // not cut to 32 bits: it goes into every anchor
            for(const auto &name : each(md["instantVariableList"])) m.instants.push_back(name.asString());
            for(const auto &v : each(md["variableList"])) variable(m, v);
            for(const auto &v : enabled(md["bustControl"])) m.busts.push_back(bust(v));
            for(const auto &v : enabled(md["hairControl"])) m.hairs.push_back(pendulum(v));
            for(const auto &v : enabled(md["partsControl"])) m.parts.push_back(pendulum(v));
            for(const auto &v : enabled(md["eyeControl"])) {
                EmoteEyeControlDef d;
                d.label = v.text("label");
                d.beginFrame = v.integer("beginFrame");
                d.endFrame = v.integer("endFrame");
                d.blinkIntervalMin = real(v, "blinkIntervalMin");
                d.blinkIntervalMax = real(v, "blinkIntervalMax");
                d.blinkFrameCount = real(v, "blinkFrameCount");
                d.blink = v.integer("blinkEnabled") != 0;
                d.graph = graph(v);
                m.eyes.push_back(std::move(d));
            }
            for(const auto &v : enabled(md["eyebrowControl"])) {
                EmoteEyebrowControlDef d;
                d.label = v.text("label");
                d.beginFrame = v.integer("beginFrame");
                d.graph = graph(v);
                m.eyebrows.push_back(std::move(d));
            }
            for(const auto &v : enabled(md["mouthControl"])) {
                m.mouths.push_back({ v.text("label"), v.text("talkLabel"), v.integer("beginFrame") });
            }
            for(const auto &v : enabled(md["transitionControl"])) m.transitions.push_back(v.text("label"));
            for(const auto &v : enabled(md["selectorControl"])) {
                EmoteSelectorDef d;
                d.label = v.text("label");
                for(const auto &o : each(v["optionList"]))
                    d.options.push_back({ o.text("label"), real(o, "onValue"), real(o, "offValue") });
                m.selectors.push_back(std::move(d));
            }
            if(md["immediateControl"]) {
                for(const auto &v : enabled(md["immediateControl"])) m.immediates.push_back(v.text("label"));
            } else { // 0x10077e50: those that nothing else controls, and timelines set them at once
                for(const char *name : { "face_cheek", "face_tears", "face_eye_hi" }) {
                    if(controlled(m, name)) continue;
                    m.immediates.push_back(name);
                    m.instants.push_back(name);
                }
            }
            for(const auto &v : enabled(md["clampControl"])) {
                m.clamps.push_back({ v.integer("type"), v.text("var_lr"), v.text("var_ud"), v.number("min"), v.number("max") });
            }
            if(const auto mirror = md["mirrorControl"]) {
                for(const auto &name : each(mirror["variableMatchList"])) m.mirroredNames.push_back(name.asString());
            }
            timelines(m, md["timelineControl"]);
            for(const auto &v : enabled(md["orbitControl"])) {
                EmoteOrbitDef d;
                d.label = v.text("label");
                d.interval = v.number("interval");
                d.tween = v.integer("tween") != 0;
                for(const auto &f : each(v["orbitFrameList"])) d.values.push_back(f.asDouble());
                m.orbits.push_back(std::move(d));
            }
            return m;
        }

        // A value that a script would read as a number. Some files hold "20" instead of 20.
        static double loose(const Value &v) {
            if(!v) return 0.0;
            return v.type() == Value::String ? std::strtod(v.asString(), nullptr) : v.asDouble();
        }

    private:
        static bool controlled(const EmoteModelMetadata &m, const std::string &name) {
            const auto is = [&](const std::string &other) { return other == name; };
            for(const auto &d : m.busts) if(is(d.lr) || is(d.ud)) return true;
            for(const auto *list : { &m.hairs, &m.parts })
                for(const auto &d : *list) if(is(d.lr) || is(d.lrm) || is(d.ud)) return true;
            for(const auto &d : m.eyes) if(is(d.label)) return true;
            for(const auto &d : m.eyebrows) if(is(d.label)) return true;
            for(const auto &d : m.mouths) if(is(d.label) || is(d.talkLabel)) return true;
            for(const auto &t : m.transitions) if(is(t)) return true;
            for(const auto &d : m.selectors) if(is(d.label)) return true;
            return false;
        }
        static float real(const Value &v, const char *key) { return static_cast<float>(v.number(key)); }

        static std::vector<Value> each(const Value &list) {
            std::vector<Value> out;
            for(size_t i = 0; i < list.size(); ++i) out.push_back(list[i]);
            return out;
        }
        static std::vector<Value> enabled(const Value &list) {
            auto out = each(list);
            out.erase(std::remove_if(out.begin(), out.end(),
                                     [](const Value &v) { return !v["enabled"] || !v["enabled"].asBool(); }),
                      out.end());
            return out;
        }

        static EmoteVec2 vec(const Value &v) { return { real(v, "x"), real(v, "y") }; }

        static EmoteFrameGraph graph(const Value &v) {
            EmoteFrameGraph g;
            for(const auto &e : each(v["edge"]))
                g.edges.push_back({ static_cast<float>(e[size_t(0)].asInt()), static_cast<float>(e[1].asInt()) });
            for(const auto &n : each(v["node"])) {
                g.nodes.emplace_back();
                for(const auto &f : each(n)) g.nodes.back().push_back(static_cast<float>(f.asInt()));
            }
            return g;
        }

        // 0x1006e4b0, 0x1006e340
        static EmoteBustDef bust(const Value &v) {
            EmoteBustDef d;
            d.baseLayer = v.text("baseLayer");
            d.lr = v.text("var_lr");
            d.ud = v.text("var_ud");
            d.gravity = real(v, "gravity");
            d.spring = real(v, "spring");
            d.friction = real(v, "friction");
            d.scaleX = real(v, "scale_x");
            d.scaleY = real(v, "scale_y");
            if(const auto p = v["param"]) {
                d.origin = vec(p["op"]);
                d.pos = vec(p["p"]);
                d.velocity = vec(p["pv"]);
                d.offset = real(p, "ofs");
            }
            return d;
        }

        // 0x10070190, 0x1006fc90
        static EmotePendulumDef pendulum(const Value &v) {
            EmotePendulumDef d;
            d.baseLayer = v.text("baseLayer");
            d.lr = v.text("var_lr");
            d.lrm = v.text("var_lrm");
            d.ud = v.text("var_ud");
            d.gravity = real(v, "gravity");
            d.frictionX = real(v, "friction_x");
            d.frictionY = real(v, "friction_y");
            d.pull = real(v, "b_rate");
            d.bound = real(v, "v_bound");
            d.udSegment = v.integer("ud_eft");
            d.bendSpeed = real(v, "bend_spd");
            d.bendVolume = real(v, "bend_vol");
            const auto length = v["length"], sx = v["scale_x"], sy = v["scale_y"];
            for(size_t i = 0; i < 2; ++i) {
                d.length[i] = length[i].asFloat();
                d.scaleX[i] = sx[i].asFloat();
                d.scaleY[i] = sy[i].asFloat();
            }
            d.pos[0] = { 0.0f, d.length[0] };
            d.pos[1] = { 0.0f, d.length[0] + d.length[1] };
            if(const auto p = v["param"]) {
                d.origin = vec(p["op"]);
                d.offset = real(p, "ofs");
                d.bendPhase = real(p, "bendR");
                d.bendStrength = real(p, "bendS");
                const auto pos = p["p"], velocity = p["pv"];
                for(size_t i = 0; i < 2; ++i) {
                    d.pos[i] = vec(pos[i]);
                    d.velocity[i] = vec(velocity[i]);
                }
            }
            return d;
        }

        // 0x1007ace0
        static void variable(EmoteModelMetadata &m, const Value &v) {
            const std::string label = v.text("label");
            if(!m.variableRanges.count(label)) m.variableKeys.push_back(label); // the files of the game name some twice
            auto &range = m.variableRanges[label];
            auto &frames = m.variableFrames[label];
            for(const auto &f : each(v["frameList"])) {
                const double frame = loose(f["frame"]);
                range.min = std::min(range.min, frame);
                range.max = std::max(range.max, frame);
                frames.push_back({ f.text("label"), static_cast<float>(frame) });
            }
        }

        // 0x1007cea0 and 0x1007d680
        static void timelines(EmoteModelMetadata &m, const Value &list) {
            for(const auto &v : each(list)) {
                if(v.text("type") == "folder") {
                    timelines(m, v["children"]);
                    continue;
                }
                EmoteTimelineDef d;
                d.label = v.text("label");
                d.isDiff = v.integer("diff") != 0;
                d.loopBegin = v.number("loopBegin", -1.0);
                d.loopEnd = v.number("loopEnd", -1.0);
                d.lastTime = v.number("lastTime", -1.0);
                double last = 0.0;
                for(const auto &t : each(v["variableList"])) {
                    EmoteTimelineTrack track;
                    track.varId = t.text("label");
                    track.instant = std::find(m.instants.begin(), m.instants.end(), track.varId) != m.instants.end();
                    for(const auto &f : each(t["frameList"])) {
                        EmoteKeyframe k;
                        k.time = f.number("time");
                        last = std::max(last, k.time);
                        k.empty = f.integer("type") == 0;
                        if(!k.empty) {
                            const auto content = f["content"];
                            k.value = loose(content["value"]);
                            k.power = emoteEasingPower(loose(content["easing"]));
                        }
                        track.keyframes.push_back(k);
                    }
                    if(!track.keyframes.empty()) d.tracks.push_back(std::move(track));
                }
                if(d.lastTime < 0.0) d.lastTime = last;
                m.timelines.push_back(std::move(d));
            }
        }
    };

    using EmoteMetadataReader = EmoteMetadataReaderOf<PsbValue>;

} // namespace motion::core
