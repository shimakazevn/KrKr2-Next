//
// EmoteControls.h — how the variables of an E-mote model travel to a new value.
//
// Ports of the controls in emoteplayer.dll: the plain one (0x100c4570, 0x100c46b0),
// eyebrow (0x100bf120), eye with blinking (0x100c04f0) and selector (0x1001cae0).
//
#pragma once

#include "MotionMath.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "EmoteMetadata.h"
#include "EmotePhysics.h"
#include "Variant.h"

namespace motion::core {

    // Script easing -> power of the elapsed share: above 1 speeds up, below slows down.
    inline float emoteEasingPower(double easing) {
        if(easing == 0.0) return 1.0f;
        return static_cast<float>(easing < 0.0 ? 1.0 / (1.0 - easing) : easing + 1.0);
    }

    inline float emotePow(float base, float exponent) {
        return static_cast<float>(std::pow(static_cast<double>(base), static_cast<double>(exponent)));
    }

    namespace emote_controls {
        template <size_t N>
        Variant toArray(const std::array<float, N> &v) {
            Variant a = Variant::array();
            for(float x : v) a.add(x);
            return a;
        }
        template <size_t N>
        void fromArray(const Variant &a, std::array<float, N> &v) {
            for(size_t i = 0; i < N; ++i) v[i] = a[i].real32();
        }
    } // namespace emote_controls

    // N numbers that move together.
    template <size_t N>
    class EmoteVectorControl {
    public:
        using Values = std::array<float, N>;
        explicit EmoteVectorControl(Values value = {}) : _value(value) {}

        const Values &values() const { return _value; }
        bool moving() const { return _moving || _waiting; }

        void set(const Values &value, float frames, float power) {
            if(frames > 0.0f) {
                // already on the way there, and no later than asked for
                if(_moving && value == _to && frames > (1.0f - _share) / _speed) return;
                _next = value;
                _nextFrames = frames;
                _nextPower = power;
                _waiting = true;
                _moving = false;
            } else {
                _waiting = _moving = false;
                _value = value;
            }
        }

        const Values &step(float frames) {
            while(_moving || _waiting) {
                if(!_moving) {
                    _waiting = false;
                    _moving = true;
                    _from = _value;
                    _to = _next;
                    _share = 0.0f;
                    _speed = 1.0f / _nextFrames;
                    _power = _nextPower;
                }
                _share += _speed * frames;
                if(_share - 1.0f < -0.0001f) {
                    const float p = emotePow(_share, _power);
                    for(size_t i = 0; i < N; ++i) _value[i] = (_to[i] - _from[i]) * p + _from[i];
                    break;
                }
                _share = 1.0f;
                _value = _to;
                _moving = false;
            }
            return _value;
        }

        void finish() {
            if(_waiting) _value = _next;
            else if(_moving) _value = _to;
            _waiting = _moving = false;
        }

        // Keys and order of 0x1006a500. A movement that has not begun is not part of it.
        Variant save() const {
            Variant d = Variant::dictionary();
            d.set("phase", static_cast<int>(_moving));
            d.set("tick", _share);
            d.set("speed", _speed);
            d.set("exponent", _power);
            d.set("frame", emote_controls::toArray(_value));
            d.set("prev", emote_controls::toArray(_from));
            d.set("target", emote_controls::toArray(_to));
            return d;
        }
        void load(const Variant &d) { // what is still waiting stays, as in the original
            _moving = d["phase"].integer() != 0;
            _share = d["tick"].real32();
            _speed = d["speed"].real32();
            _power = d["exponent"].real32();
            emote_controls::fromArray(d["frame"], _value);
            emote_controls::fromArray(d["prev"], _from);
            emote_controls::fromArray(d["target"], _to);
        }

    protected:
        Values _value, _from{}, _to{}, _next{};
        float _share = 0.0f, _speed = 0.0f, _power = 0.0f, _nextFrames = 0.0f, _nextPower = 0.0f;
        bool _moving = false, _waiting = false;
    };

    class EmoteFloatControl : public EmoteVectorControl<1> {
    public:
        explicit EmoteFloatControl(float value = 0.0f) : EmoteVectorControl<1>({ value }) {}
        float value() const { return _value[0]; }
        void set(float value, float frames, float power) { EmoteVectorControl<1>::set({ value }, frames, power); }
        float step(float frames) { return EmoteVectorControl<1>::step(frames)[0]; }
    };

    // An angle in radians that turns the shorter way round (0x100c3e30, 0x100c3f80).
    class EmoteRotateControl {
    public:
        float value() const { return _value; }
        bool moving() const { return _moving || _waiting; }

        void set(float angle, float frames, float power) {
            angle = wrap(angle);
            if(frames <= 0.0f) {
                _waiting = _moving = false;
                _value = angle;
                return;
            }
            if(_moving && wrap(_to) == angle && (1.0f - _share) / _speed < frames) return;
            _next[0] = angle;
            _next[1] = frames;
            _next[2] = power;
            _waiting = true;
            _moving = false;
        }

        float step(float frames) {
            while(_moving || _waiting) {
                if(!_moving) {
                    _waiting = false;
                    _moving = true;
                    _from = _value;
                    _to = _next[0];
                    if(_to <= _from) {
                        if(_from - _to > kPi) _to += kTurn;
                    } else if(_to - _from > kPi) {
                        _to -= kTurn;
                    }
                    _share = 0.0f;
                    _speed = 1.0f / _next[1];
                    _power = _next[2];
                }
                _share += _speed * frames;
                if(_share - 1.0f < -0.0001f) {
                    _value = wrap(emotePow(_share, _power) * (_to - _from) + _from);
                    break;
                }
                _share = 1.0f;
                _value = wrap(_to);
                _moving = false;
            }
            return _value;
        }

        void finish() {
            if(_waiting) _value = _next[0];
            else if(_moving) _value = wrap(_to);
            _waiting = _moving = false;
        }

        Variant save() const {
            Variant d = Variant::dictionary();
            d.set("phase", static_cast<int>(_moving));
            d.set("tick", _share);
            d.set("speed", _speed);
            d.set("exponent", _power);
            d.set("frame", _value);
            d.set("prev", _from);
            d.set("target", _to);
            return d;
        }
        void load(const Variant &d) { // what is still waiting stays, as in the original
            _moving = d["phase"].integer() != 0;
            _share = d["tick"].real32();
            _speed = d["speed"].real32();
            _power = d["exponent"].real32();
            _value = d["frame"].real32();
            _from = d["prev"].real32();
            _to = d["target"].real32();
        }

    private:
        static constexpr float kPi = 3.1415927f, kTurn = 6.2831855f;
        static float wrap(float a) {
            if(!std::isfinite(a)) return 0.0f;
            while(a < 0.0f) a += kTurn;
            while(a >= kTurn) a -= kTurn;
            return a;
        }
        float _value = 0.0f, _from = 0.0f, _to = 0.0f, _share = 0.0f, _speed = 0.0f, _power = 0.0f;
        float _next[3] = { 0.0f, 0.0f, 0.0f };
        bool _moving = false, _waiting = false;
    };

    // The shape changes at once, the opening travels (0x100c2670, 0x100c2750).
    class EmoteMouthControl {
    public:
        explicit EmoteMouthControl(const EmoteMouthControlDef &def) : _def(&def), _shape(def.beginFrame) {}
        const EmoteMouthControlDef &def() const { return *_def; }
        int shape() const { return _shape; }
        void setShape(int shape) { _shape = shape; }
        EmoteFloatControl talk;

        Variant save() const {
            const Variant t = talk.save();
            Variant d = Variant::dictionary();
            d.set("label", _def->label);
            d.set("phase", t["phase"]);
            d.set("mouth", _shape);
            d.set("frame", t["frame"][size_t(0)]);
            d.set("prev", t["prev"][size_t(0)]);
            d.set("target", t["target"][size_t(0)]);
            d.set("tick", t["tick"]);
            d.set("exponent", t["exponent"]);
            d.set("speed", t["speed"]);
            return d;
        }
        void load(const Variant &d) {
            Variant t = d;
            for(const char *key : { "frame", "prev", "target" }) {
                Variant a = Variant::array();
                a.add(d[key]);
                t.set(key, a);
            }
            talk.load(t);
            _shape = static_cast<int>(d["mouth"].integer());
        }

    private:
        const EmoteMouthControlDef *_def;
        int _shape;
    };

    // The way between two values of a graph, looked for exactly as emoteplayer.dll
    // (0x100c1070) does. It is not always the shortest one, but it is the one that
    // the faces of the original take.
    class EmoteFramePath {
    public:
        using Part = std::pair<float, float>; // slide from first to second; equal: jump there
        std::vector<Part> parts;
        float length = 0.0f;

        void find(const EmoteFrameGraph &graph, float from, float to) {
            parts.clear();
            length = -1.0f;
            const int goal = edgeOf(graph, to);
            if(goal >= 0 && edgeOf(graph, from) >= 0) search(graph, from, to, goal);
            if(length < 0.0f) {
                parts.assign(1, { to, to });
                length = 0.0f;
            }
        }

    private:
        static int edgeOf(const EmoteFrameGraph &graph, float v) {
            for(size_t i = 0; i < graph.edges.size(); ++i) {
                if(v >= graph.edges[i].first && graph.edges[i].second >= v) return static_cast<int>(i);
            }
            return -1;
        }

        void search(const EmoteFrameGraph &graph, float from, float to, int goal) {
            std::vector<float> used; // places not to go to again, also by the next attempt
            const auto isUsed = [&](float v) { return std::find(used.begin(), used.end(), v) != used.end(); };
            const auto unused = [&](const std::vector<float> &node) -> const float * {
                for(const float &v : node) {
                    if(!isUsed(v)) return &v;
                }
                return nullptr;
            };
            const auto nodeWith = [&](float lo, float hi) -> const std::vector<float> * {
                for(const auto &node : graph.nodes) {
                    for(float v : node) {
                        if(v >= lo && hi >= v) return &node;
                    }
                }
                return nullptr;
            };

            for(int attempt = 0; attempt < 10; ++attempt) {
                std::vector<Part> way;
                std::vector<float> back; // where to turn round
                float at = from;
                bool upwards = true; // leave the strips at their upper end first
                const auto leave = [&](float exit, float entry) {
                    way.push_back({ at, exit });
                    back.push_back(at);
                    used.push_back(entry);
                    at = entry;
                };
                for(;;) {
                    const int edge = edgeOf(graph, at);
                    if(edge == goal) break;
                    if(edge < 0) return;
                    const float end = upwards ? graph.edges[edge].second : graph.edges[edge].first;
                    if(const auto *node = nodeWith(end, end)) {
                        used.push_back(end);
                        if(const float *entry = unused(*node)) {
                            leave(end, *entry);
                            continue;
                        }
                    }
                    if(!back.empty()) {
                        at = back.back();
                        back.pop_back();
                        way.pop_back();
                        continue;
                    }
                    if(upwards) {
                        upwards = false;
                        continue;
                    }
                    // from the middle of the strip
                    const auto *node = nodeWith(graph.edges[edge].first, graph.edges[edge].second);
                    const float *exit = node ? unused(*node) : nullptr;
                    if(!exit) return;
                    used.push_back(*exit);
                    const float *entry = unused(*node);
                    if(!entry) return;
                    leave(*exit, *entry);
                }
                const auto &last = graph.edges[goal];
                used.erase(std::remove_if(used.begin(), used.end(),
                                          [&](float v) { return v == last.first || v == last.second; }),
                           used.end());
                way.push_back({ at, to });
                float cost = 0.0f;
                for(const auto &p : way) cost += std::fabs(p.second - p.first);
                if(length < 0.0f || cost < length) {
                    length = cost;
                    parts = std::move(way);
                }
                if(back.empty()) return;
            }
        }
    };

    // Eyebrows, and the eyes without their blinking.
    class EmoteFrameControl {
    public:
        EmoteFrameControl(const EmoteFrameGraph &graph, float value) : _graph(&graph), _value(value) {}

        float value() const { return _value; }
        bool moving() const { return _state != Idle || _waiting; }

        void set(float value, float frames, float power) {
            if(frames > 0.0f) {
                if(_state != Idle && value == target() &&
                   frames > (1.0f - progress()) / _speed) return;
                _next[0] = value;
                _next[1] = frames;
                _next[2] = power;
                _waiting = true;
                _state = Idle;
                _path.clear();
            } else {
                _waiting = false;
                _state = Idle;
                _path.clear();
                _value = value;
            }
        }

        float step(float frames) {
            for(;;) {
                if(_state == Idle) {
                    if(!_waiting) break;
                    _waiting = false;
                    EmoteFramePath way;
                    way.find(*_graph, _value, _next[0]);
                    _path = std::move(way.parts);
                    _length = way.length;
                    _done = 0.0f;
                    _speed = 1.0f / _next[1];
                    _power = _next[2];
                    _state = Between;
                }
                if(_state == Between) {
                    if(_path.empty()) {
                        _state = Idle;
                        continue;
                    }
                    const auto part = _path.front();
                    _path.erase(_path.begin());
                    _value = part.first;
                    if(part.first == part.second) continue;
                    _to = part.second;
                    _direction = _to - _value < 0.0f ? -1.0f : 1.0f;
                    _state = Sliding;
                }
                const float share = progress() + _speed * frames;
                const float way = emotePow(share, _power) * _length - _done;
                const float value = _direction * way + _value;
                const float beyond = value - _to;
                if(_direction > 0.0f ? beyond < -0.0001f : beyond > 0.0001f) {
                    _value = value;
                    _done += way;
                    break;
                }
                // The part is done. The time beyond its end counts for the next one.
                _done += (_to - value) * _direction;
                _value = _to;
                _state = Between;
            }
            return _value;
        }

        void finish() {
            if(_waiting) _value = _next[0];
            else if(_state != Idle) _value = target();
            _waiting = false;
            _state = Idle;
            _path.clear();
        }

        // 0x10072b70 and 0x10074920 write the same keys.
        Variant save(const std::string &label) const {
            Variant d = Variant::dictionary();
            d.set("label", label);
            d.set("phase", _state);
            d.set("frame", _value);
            d.set("v", _direction);
            d.set("target", _to);
            d.set("length", _length);
            d.set("lengthDone", _done);
            d.set("exponent", _power);
            d.set("speed", _speed);
            Variant rq = Variant::array();
            for(const auto &part : _path) {
                Variant p = Variant::dictionary();
                p.set("p0", part.first);
                p.set("p1", part.second);
                rq.add(p);
            }
            d.set("rq", rq);
            return d;
        }
        void load(const Variant &d) { // what is still waiting stays, as in the original
            _state = static_cast<int>(d["phase"].integer());
            _value = d["frame"].real32();
            _direction = d["v"].real32();
            _to = d["target"].real32();
            _length = d["length"].real32();
            _done = d["lengthDone"].real32();
            _power = d["exponent"].real32();
            _speed = d["speed"].real32();
            // 0x1006a2b0 adds to the way that is being walked, it does not replace it.
            const Variant &rq = d["rq"];
            for(size_t i = 0; i < rq.size(); ++i) _path.push_back({ rq[i]["p0"].real32(), rq[i]["p1"].real32() });
        }

    private:
        enum : int { Idle, Between, Sliding };
        float target() const { return _path.empty() ? _to : _path.back().second; }
        float progress() const {
            if(_length <= 0.0f) return 0.0f;
            // _done is a little below zero after a part that ended early
            const float share = _done / _length;
            return _power == 1.0f ? share : emotePow(std::max(0.0f, share), 1.0f / _power);
        }

        const EmoteFrameGraph *_graph;
        std::vector<EmoteFramePath::Part> _path;
        float _value, _to = 0.0f, _direction = 0.0f, _length = 0.0f, _done = 0.0f, _speed = 0.0f, _power = 0.0f;
        int _state = Idle;
        bool _waiting = false;
        float _next[3] = { 0.0f, 0.0f, 1.0f };
    };

    class EmoteBlink {
    public:
        EmoteBlink(const EmoteEyeControlDef &def, EmoteRandom &random) :
            _def(&def), _cursor(static_cast<float>(def.beginFrame)),
            _wait(random.between(def.blinkIntervalMin, def.blinkIntervalMax)) {}

        bool blinking() const { return _state != Waiting; }

        void step(float frames, bool suspended, EmoteRandom &random) {
            const EmoteEyeControlDef &d = *_def;
            const float range = static_cast<float>(d.endFrame - d.beginFrame);
            for(;;) {
                switch(_state) {
                    case Waiting:
                        if(!d.blink || suspended || static_cast<int>(_cursor) != d.beginFrame) return;
                        _wait -= frames;
                        if(_wait > 0.0f) return;
                        _state = Closing;
                        break;
                    case Closing:
                        _cursor += range * (frames * 2.5f / d.blinkFrameCount);
                        if(_cursor < static_cast<float>(d.endFrame)) return;
                        _cursor = static_cast<float>(d.endFrame);
                        _wait = d.blinkFrameCount / 5.0f;
                        _state = Closed;
                        break;
                    case Closed:
                        _wait -= frames;
                        if(_wait > 0.0f) return;
                        _wait = random.between(d.blinkIntervalMin, d.blinkIntervalMax);
                        _state = Opening;
                        break;
                    default:
                        _cursor -= frames * 2.5f / d.blinkFrameCount * range;
                        if(_cursor > static_cast<float>(d.beginFrame)) return;
                        _cursor = static_cast<float>(d.beginFrame);
                        _state = Waiting;
                        break;
                }
            }
        }

        // the eye that is open to value, closed as far as the blink says
        float apply(float value) const {
            const float begin = static_cast<float>(_def->beginFrame), end = static_cast<float>(_def->endFrame);
            if(value < begin || end < value) return value; // begin == end: not a number, as in the original (0x100c04f0)
            return (_cursor - begin) * (end - value) / (end - begin) + value;
        }

    private:
        enum : int { Waiting, Closing, Closed, Opening };
        const EmoteEyeControlDef *_def;
        int _state = Waiting;
        float _cursor, _wait;
    };

    class EmoteSelector {
    public:
        // parts: the control of each option, or null
        EmoteSelector(const EmoteSelectorDef &def, std::vector<EmoteFloatControl *> parts) :
            _def(&def), _parts(std::move(parts)) {
            apply(0, 0.0f, 1.0f);
        }

        float value() const { return static_cast<float>(_index); }
        bool moving() const { return _moving || _waiting; }

        void set(float value, float frames, float power) {
            _moving = false;
            _waiting = frames > 0.0f;
            if(_waiting) {
                _next[0] = value;
                _next[1] = frames;
                _next[2] = power;
            } else {
                apply(static_cast<int>(value), 0.0f, 1.0f);
            }
        }

        float step(float frames) {
            while(_moving || _waiting) {
                if(!_moving) {
                    _waiting = false;
                    _moving = true;
                    apply(static_cast<int>(_next[0]), _next[1], _next[2]);
                    _speed = 1.0f / _next[1];
                    _share = 0.0f;
                }
                _share += _speed * frames;
                if(_share - 1.0f < -0.0001f) break;
                _share = 1.0f;
                _moving = false;
            }
            return value();
        }

        void finish() {
            if(!moving()) return;
            const int index = _waiting ? static_cast<int>(_next[0]) : _index;
            _waiting = _moving = false;
            apply(index, 0.0f, 1.0f);
        }

        // 0x100791b0
        Variant save() const {
            Variant d = Variant::dictionary();
            d.set("label", _def->label);
            d.set("value", _index);
            d.set("phase", static_cast<int>(_moving));
            d.set("speed", _speed);
            d.set("tick", _share);
            return d;
        }
        void load(const Variant &d) { // what is still waiting stays, as in the original
            _index = static_cast<int>(d["value"].integer());
            _moving = d["phase"].integer() != 0;
            _speed = d["speed"].real32();
            _share = d["tick"].real32();
        }

        // Which option a variable belongs to, or -1.
        int optionOf(const std::string &label) const {
            for(size_t i = 0; i < _parts.size(); ++i) {
                if(_parts[i] && _def->options[i].label == label) return static_cast<int>(i);
            }
            return -1;
        }
        const EmoteSelectorDef &def() const { return *_def; }
        const std::vector<EmoteFloatControl *> &parts() const { return _parts; }
        // Shows an option now and forgets every movement.
        void show(int index) {
            _waiting = _moving = false;
            apply(index, 0.0f, 0.0f);
        }

    private:
        // A part that is halfway already needs only half the time.
        void apply(int index, float frames, float power) {
            _index = index;
            for(size_t i = 0; i < _parts.size(); ++i) {
                EmoteFloatControl *part = _parts[i];
                if(!part) continue;
                const auto &opt = _def->options[i];
                const float target = static_cast<int>(i) == index ? opt.on : opt.off;
                const float distance = std::fabs(part->value() - target);
                // 0x1001c880: the whole way from off to on takes this time, a part of it takes less
                const float share = std::fabs((part->value() - target) / (opt.on - opt.off));
                if(part->moving() || distance >= 1.1920929e-07f) part->set(target, share * frames, power);
            }
        }

        const EmoteSelectorDef *_def;
        std::vector<EmoteFloatControl *> _parts;
        int _index = 0;
        bool _moving = false, _waiting = false;
        float _share = 0.0f, _speed = 0.0f;
        float _next[3] = { 0.0f, 0.0f, 0.0f };
    };

    inline void emoteClamp(const EmoteClampDef &def, double &lr, double &ud) {
        const double min = def.min, range = def.max - def.min;
        double u = (lr - min) / range * 2.0 - 1.0, v = (ud - min) / range * 2.0 - 1.0;
        if(u != 0.0 && v != 0.0) {
            constexpr double kHalfPi = 3.141592653589793 * 0.5;
            if(def.type == 0) {
                double ratio = std::fabs(u / v);
                if(ratio > 1.0) ratio = 1.0 / ratio;
                const double onto = 1.0 / std::sqrt(ratio * ratio + 1.0);
                u *= onto;
                v *= onto;
                const double dist = std::sqrt(u * u + v * v);
                const double round = (motionSin(dist * kHalfPi) / dist - 1.0) * (1.0 - motionCos(ratio * kHalfPi)) + 1.0;
                u *= round;
                v *= round;
            } else if(def.type == 1 && std::sqrt(u * u + v * v) > 1.0) {
                const double angle = motionAtan2(v, u);
                u = motionCos(angle);
                v = motionSin(angle);
            }
        }
        lr = (u + 1.0) * 0.5 * range + min;
        ud = (v + 1.0) * 0.5 * range + min;
    }

} // namespace motion::core
