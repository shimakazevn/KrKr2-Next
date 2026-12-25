//
// EmotePhysics.h — hair, bust and ornaments that swing, and the wind.
//
// The same arithmetic, in the same order, as EPBustControl (0x100be750),
// EPPendControl (0x100c2fc0) and the wind (0x100c5890) of emoteplayer.dll.
// Tests compare them with the DLL.
//
#pragma once

#include "MotionMath.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <string> // EffectLog.h

#include "EmoteMetadata.h"

namespace motion::core {

    class EmoteRandom {
    public:
        // All players draw from one row of numbers, which begins with the time (0x100c56a0).
        static EmoteRandom &shared() {
            static EmoteRandom random(static_cast<uint32_t>(std::time(nullptr)));
            return random;
        }
        explicit EmoteRandom(uint32_t seed) : _s{ 123456789u, 362436069u, 521288629u, seed } {}
        // 0 <= r < 1
        float next() {
            const uint32_t t = _s[0] ^ (_s[0] << 11);
            _s[0] = _s[1];
            _s[1] = _s[2];
            const uint32_t w = _s[2] = _s[3];
            _s[3] = t ^ w ^ ((t ^ (w >> 11)) >> 8);
            const uint32_t bits = (_s[3] & 0x007FFFFFu) | 0x3F800000u;
            float f;
            std::memcpy(&f, &bits, sizeof f);
            return f - 1.0f;
        }
        float between(float lo, float hi) { return (hi - lo) * next() + lo; }

    private:
        uint32_t _s[4];
    };

    namespace emote_physics {
        constexpr float kStep = 1.1f; // frames
        constexpr float kUnit = 0.0392699093f; // pi / 80: the results stay within +-40

        inline float swing(float distance, float scale) {
            return static_cast<float>(std::atan(static_cast<double>(distance * scale * kUnit))) / kUnit;
        }

        // Calls step(x, y, frames) with the anchor on its way from (px, py) to (x, y).
        template <class F>
        void subSteps(double px, double py, float x, float y, double frames, F &&step) {
            double t = 0.0;
            while(frames - 1.1920929e-07 > t) {
                const double h = std::min(frames - t, 1.1);
                t += h;
                const double a = t / frames;
                step(static_cast<float>(x * a + (1.0 - a) * px), static_cast<float>(y * a + (1.0 - a) * py),
                     static_cast<float>(h));
            }
        }
    } // namespace emote_physics

    class EmoteWind {
    public:
        bool active() const { return _active; }
        std::string text() const { return _active ? std::to_string(_startGiven) + "," + std::to_string(_goalGiven) + "," + std::to_string(_speed) + "," + std::to_string(_min) + "," + std::to_string(_max) : "off:" + _asked; } // EffectLog.h
        std::string _asked = "never"; // EffectLog.h
        void stop() { _active = false; }

        // Gusts between min and max strength travel from start to goal.
        void start(double start, double goal, double speed, double min, double max, double modelScale) {
            _asked = std::to_string(start) + "," + std::to_string(goal) + "," + std::to_string(speed) + "," + std::to_string(min) + "," + std::to_string(max); // EffectLog.h
            if(speed < 0.0) {
                std::swap(start, goal);
                speed = -speed;
            }
            if(start == goal || speed == 0.0 || (min == 0.0 && max == 0.0)) {
                stop();
                return;
            }
            const float from = static_cast<float>(start / modelScale), to = static_cast<float>(goal / modelScale);
            // The same way again goes on with the gusts that are under way, and in the scale it had.
            if(!_active || start != _startGiven || goal != _goalGiven) {
                for(auto &g : _gusts) g = Gust();
                _start = from;
                _goal = to;
            }
            _active = true;
            _startGiven = start;
            _goalGiven = goal;
            _min = static_cast<float>(min);
            _max = static_cast<float>(max);
            _phase = 0.0f;
            _speed = (_goal - _start < 0.0f ? -1.0f : 1.0f) * static_cast<float>(speed / modelScale);
        }

        void step(float frames, EmoteRandom &random) {
            if(!_active) return;
            _phase += std::fabs(_speed) * frames;
            while(_phase >= 0.0f) {
                _phase -= 1.0f;
                if(random.next() >= 0.0625f) continue;
                for(auto &g : _gusts) {
                    if(g.active) continue;
                    g.active = true;
                    g.x = _start;
                    g.strength = random.between(_max, _min);
                    break;
                }
            }
            for(auto &g : _gusts) {
                if(!g.active) continue;
                g.x += frames * _speed;
                if(_speed > 0.0f ? g.x > _goal : _goal > g.x) g.active = false;
            }
        }

        // what a weight at x feels
        float at(float x) const {
            if(!_active) return 0.0f;
            for(const auto &g : _gusts) {
                if(!g.active) continue;
                const float reach = g.strength * 0.5f * 4.0f;
                if(x > g.x - reach && g.x + reach > x) return g.strength * _speed;
            }
            return 0.0f;
        }

    private:
        struct Gust {
            bool active = false;
            float x = 0.0f;
            float strength = 0.0f;
        };
        bool _active = false;
        double _startGiven = 0.0, _goalGiven = 0.0;
        float _start = 0.0f, _goal = 0.0f, _min = 0.0f, _max = 0.0f, _speed = 0.0f, _phase = 0.0f;
        Gust _gusts[128];
    };

    class EmoteBust {
    public:
        explicit EmoteBust(const EmoteBustDef &def) :
            _def(&def), _origin(def.origin), _pos(def.pos), _velocity(def.velocity) {}

        const EmoteBustDef &def() const { return *_def; }
        // The next anchor is where the weight already hangs, not a movement.
        void rebase() { _first = _firstAnchor = true; }

        // anchor: where baseLayer is now. rotation: of the whole model, radians.
        // push: how far setOuterForce() has shifted it.
        void advance(const EmoteVec2 *anchorNow, EmoteVec2 push, double frames, float scale, float rotation) {
            const EmoteVec2 anchor = anchorNow ? *anchorNow : _anchor;
            const float x = push.x + anchor.x, y = push.y + anchor.y;
            if(_firstAnchor) {
                _firstAnchor = false;
                step(x, y, 0.0f, scale, rotation);
            } else {
                emote_physics::subSteps(_anchor.x, _anchor.y, x, y, frames,
                                        [&](float x, float y, float h) { step(x, y, h, scale, rotation); });
            }
            _anchor = { x - push.x, y - push.y };
            if(std::fabs(lr) <= 0.01f && std::fabs(ud) <= 0.01f) lr = ud = 0.0f;
        }

        void step(float x, float y, float dt, float scale, float rotation) {
            if(_first) {
                _first = false;
                _offset = { _origin.x - x, _origin.y - y };
            } else {
                _origin = { _offset.x + x, _offset.y + y };
            }
            const float s = static_cast<float>(motionSin(static_cast<double>(-rotation)));
            const float c = static_cast<float>(motionCos(static_cast<double>(-rotation)));
            const float k = _def->spring * dt;
            _velocity.x += k * (_origin.x - _pos.x);
            _velocity.y += k * (_origin.y - _pos.y);
            const float g = _def->gravity * dt;
            _velocity.x += g * -s;
            _velocity.y += g * c;
            const float f = _def->friction * dt;
            _velocity.x -= _velocity.x * f;
            _velocity.y -= _velocity.y * f;
            _pos.x += _velocity.x * dt;
            _pos.y += _velocity.y * dt;
            lr = emote_physics::swing((_origin.x - _pos.x) * scale * _def->scaleX, -1.15f);
            ud = emote_physics::swing((-((_origin.y - _pos.y) * scale) - _def->offset) * _def->scaleY, 1.15f);
        }

        const EmoteVec2 &origin() const { return _origin; }
        const EmoteVec2 &position() const { return _pos; }
        const EmoteVec2 &velocity() const { return _velocity; }

        float lr = 0.0f, ud = 0.0f;

    private:
        const EmoteBustDef *_def;
        EmoteVec2 _origin, _pos, _velocity;
        EmoteVec2 _offset; // from the anchor to the origin
        EmoteVec2 _anchor;
        bool _first = true, _firstAnchor = true;
    };

    class EmotePendulum {
    public:
        explicit EmotePendulum(const EmotePendulumDef &def) :
            _def(&def), _origin(def.origin), _pos{ def.pos[0], def.pos[1] },
            _velocity{ def.velocity[0], def.velocity[1] }, _bendPhase(def.bendPhase),
            _bendStrength(def.bendStrength) {}

        const EmotePendulumDef &def() const { return *_def; }
        void rebase() { _first = _firstAnchor = true; }

        void advance(const EmoteVec2 *anchorNow, EmoteVec2 push, double frames, float scale, float rotation,
                     const EmoteWind &wind) {
            const EmoteVec2 anchor = anchorNow ? *anchorNow : _anchor;
            const float x = push.x + anchor.x, y = push.y + anchor.y;
            if(_firstAnchor) {
                _firstAnchor = false;
                step(x, y, 0.0f, scale, rotation, wind);
                bend(0.0f);
            } else {
                emote_physics::subSteps(_anchor.x, _anchor.y, x, y, frames,
                                        [&](float x, float y, float h) {
                                            step(x, y, h, scale, rotation, wind);
                                            bend(h);
                                        });
            }
            _anchor = { x - push.x, y - push.y };
            if(std::fabs(lr) <= 0.01f && std::fabs(lrm) <= 0.01f && std::fabs(ud) <= 0.01f) lr = lrm = ud = 0.0f;
        }

        void step(float x, float y, float dt, float scale, float rotation, const EmoteWind &wind) {
            const EmotePendulumDef &d = *_def;
            if(_first) {
                _first = false;
                _offset = { _origin.x - x, _origin.y - y };
            } else {
                _origin = { _offset.x + x, _offset.y + y };
            }
            // where the weights would be on strings that do not stretch
            const EmoteVec2 hang[2] = { { _origin.x, _origin.y + d.length[0] },
                                        { _origin.x, _origin.y + d.length[0] + d.length[1] } };
            const float s = static_cast<float>(motionSin(static_cast<double>(-rotation)));
            const float c = static_cast<float>(motionCos(static_cast<double>(-rotation)));
            for(int i = 0; i < 2; ++i) {
                const EmoteVec2 &above = i ? _pos[0] : _origin;
                EmoteVec2 &p = _pos[i], &v = _velocity[i];
                const float dx = above.x - p.x, dy = above.y - p.y;
                const float square = dy * dy + dx * dx;
                if(square > d.length[i] * d.length[i]) {
                    const float dist = static_cast<float>(std::sqrt(static_cast<double>(square)));
                    if(dist > 0.015625f) {
                        const float over = dist - d.length[i];
                        const float nx = 1.0f / dist * dx, ny = 1.0f / dist * dy;
                        if(i) {
                            p.x += over * nx;
                            p.y += over * ny;
                            const float back = -((v.y * ny + v.x * nx) * d.bound * dt);
                            v.x += back * nx;
                            v.y += back * ny;
                        } else {
                            const float pull = over * d.pull * dt;
                            v.x += pull * nx;
                            v.y += pull * ny;
                        }
                    }
                }
                const float g = d.gravity * dt;
                v.x += g * -s;
                v.y += g * c;
                v.x += wind.at(p.x);
                v.x -= d.frictionX * v.x * dt;
                v.y -= d.frictionY * v.y * dt;
                p.x += v.x * dt;
                p.y += v.y * dt;
                (i ? lr : lrm) = emote_physics::swing(d.scaleX[i] * (hang[i].x - p.x) * scale, -1.15f);
                if(i == d.udSegment) {
                    ud = emote_physics::swing((d.offset - (hang[i].y - p.y)) * d.scaleY[i] * scale, 1.15f);
                }
            }
        }

        // What hangs far down begins to wave.
        void bend(float dt) {
            if(std::fabs(ud) > 28.0f) _bendStrength = std::min(1.0f, dt * 0.03125f + _bendStrength);
            else _bendStrength = std::max(0.0f, _bendStrength - dt * 0.03125f);
            _bendPhase = static_cast<float>(std::fmod(
                static_cast<double>(_def->bendSpeed * _bendStrength * dt + _bendPhase),
                static_cast<double>(6.28318548f)));
            const float b = _bendStrength * static_cast<float>(motionSin(static_cast<double>(_bendPhase))) *
                _def->bendVolume;
            lrm -= b;
            lr += b;
        }

        const EmoteVec2 &origin() const { return _origin; }
        const EmoteVec2 &position(int i) const { return _pos[i]; }
        const EmoteVec2 &velocity(int i) const { return _velocity[i]; }
        float bendPhase() const { return _bendPhase; }
        float bendStrength() const { return _bendStrength; }

        float lr = 0.0f, lrm = 0.0f, ud = 0.0f;

    private:
        const EmotePendulumDef *_def;
        EmoteVec2 _origin, _pos[2], _velocity[2];
        EmoteVec2 _offset, _anchor;
        float _bendPhase, _bendStrength;
        bool _first = true, _firstAnchor = true;
    };

} // namespace motion::core
