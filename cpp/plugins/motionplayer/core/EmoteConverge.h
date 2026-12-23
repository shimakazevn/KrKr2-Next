//
// EmoteConverge.h — what swings, brought to rest: the static functions convergePendControl (0x10069650),
// convergeHairControl and convergePartsControl (0x10069790), convergeBustControl (0x100697f0) of Motion.EmotePlayer.
// They take the entry of the metadata as a dictionary and write "param", the state from which a character begins.
//
#pragma once

#include <cfloat>
#include <cmath>

#include "EmotePhysics.h"
#include "Variant.h"

namespace motion::core {

    namespace emote_converge {
        constexpr int kMost = 5000; // steps, when it never comes to rest

        // At rest when the last Size results are no more than 0.001 away from the one in the first place of the ring.
        template <int Size, int Width, int Compared = Width>
        class Ring {
        public:
            explicit Ring(float begin) {
                for(auto &r : _rows) std::fill(r, r + Width, begin);
            }
            bool rests(const float (&now)[Width]) {
                std::copy(now, now + Width, _rows[_at++ % Size]);
                for(int i = 1; i < Size; ++i) {
                    for(int k = 0; k < Compared; ++k) {
                        // what is no number any more counts as rest, as in the original
                        if(static_cast<double>(std::fabs(_rows[i][k] - _rows[0][k])) > 0.001) return false;
                    }
                }
                return true;
            }

        private:
            float _rows[Size][Width];
            int _at = 0;
        };

        inline Variant point(const EmoteVec2 &p) {
            Variant v = Variant::dictionary();
            v.set("x", p.x);
            v.set("y", p.y);
            v.set("z", 0.0f);
            return v;
        }
    } // namespace emote_converge

    inline Variant convergeBust(const Variant &from) {
        using namespace emote_converge;
        EmoteBustDef d;
        d.gravity = from["gravity"].real32();
        d.spring = from["spring"].real32();
        d.friction = from["friction"].real32();
        d.scaleX = from["scale_x"].real32();
        d.scaleY = from["scale_y"].real32();
        { // how far the weight pulls the spring, 0x100be9c0
            float y = 0.0f, speed = 0.0f;
            Ring<30, 2> ring(1.0f);
            for(int i = 0; i < kMost; ++i) {
                speed = d.gravity + (0.0f - y) * d.spring + speed;
                const float now[2] = { 0.0f, 0.0f - y };
                speed = speed - speed * d.friction;
                y = y + speed;
                if(ring.rests(now)) break;
            }
            d.offset = y;
        }
        EmoteBust bust(d); // 0x100be4b0
        Ring<30, 2> ring(1.0f);
        for(int i = 0; i < kMost; ++i) {
            bust.step(0.0f, 0.0f, 1.0f, 1.0f, 0.0f);
            if(ring.rests({ bust.lr, bust.ud })) break;
        }
        Variant param = Variant::dictionary();
        param.set("op", point(bust.origin()));
        param.set("p", point(bust.position()));
        param.set("pv", point(bust.velocity()));
        param.set("ofs", d.offset);
        return param;
    }

    inline Variant convergePendulum(const Variant &from) {
        using namespace emote_converge;
        EmotePendulumDef d;
        d.gravity = from["gravity"].real32();
        d.frictionX = from["friction_x"].real32();
        d.frictionY = from["friction_y"].real32();
        d.pull = from["b_rate"].real32();
        d.bound = from["v_bound"].real32();
        d.udSegment = static_cast<int>(from["ud_eft"].integer());
        d.bendSpeed = from["bend_spd"].real32();
        d.bendVolume = from["bend_vol"].real32();
        for(size_t i = 0; i < 2; ++i) {
            d.length[i] = from["length"][i].real32();
            d.scaleX[i] = from["scale_x"][i].real32();
            d.scaleY[i] = from["scale_y"][i].real32();
        }
        const EmoteVec2 hang[2] = { { 0.0f, d.length[0] }, { 0.0f, d.length[0] + d.length[1] } };
        d.pos[0] = hang[0];
        d.pos[1] = hang[1];
        { // how far the two weights pull the strings, 0x100c35c0
            EmoteVec2 pos[2] = { hang[0], hang[1] }, v[2];
            Ring<60, 2> ring(FLT_MAX);
            for(int n = 0; n < kMost; ++n) {
                for(int i = 0; i < 2; ++i) {
                    const EmoteVec2 above = i ? pos[0] : EmoteVec2();
                    float dx = above.x - pos[i].x, dy = above.y - pos[i].y;
                    const float square = dy * dy + dx * dx;
                    if(d.length[i] * d.length[i] < square) {
                        const float far = static_cast<float>(std::sqrt(static_cast<double>(square)));
                        if(0.015625f < far) {
                            const float one = 1.0f / far;
                            dx = dx * one;
                            dy = dy * one;
                            const float over = (far - d.length[i]) * d.pull;
                            if(i) {
                                pos[1].x = dx * over + pos[1].x;
                                pos[1].y = dy * over + pos[1].y;
                                const float back = -((v[1].y * dy + v[1].x * dx) * d.bound);
                                v[1].x = dx * back + v[1].x;
                                v[1].y = dy * back + v[1].y;
                            } else {
                                v[0].x = dx * over + v[0].x;
                                v[0].y = dy * over + v[0].y;
                            }
                        }
                    }
                    v[i].y = v[i].y + d.gravity;
                    v[i].x = v[i].x - v[i].x * d.frictionX;
                    v[i].y = v[i].y - v[i].y * d.frictionY;
                    pos[i].x = pos[i].x + v[i].x;
                    pos[i].y = pos[i].y + v[i].y;
                }
                if(ring.rests({ hang[1].x - pos[1].x, hang[1].y - pos[1].y })) break;
            }
            const int i = d.udSegment == 1 ? 1 : 0;
            d.offset = hang[i].y - pos[i].y;
        }
        EmotePendulum pendulum(d); // 0x100c2c00
        const EmoteWind calm;
        Ring<60, 3> ring(1.0f);
        for(int i = 0; i < kMost; ++i) {
            pendulum.step(0.0f, 0.0f, 1.0f, 1.0f, 0.0f, calm);
            pendulum.bend(1.0f);
            if(ring.rests({ pendulum.lr, pendulum.ud, pendulum.lrm })) break;
        }
        Variant param = Variant::dictionary(), rest = Variant::array(), pos = Variant::array(), speed = Variant::array();
        param.set("op", point(pendulum.origin()));
        param.set("ofs", d.offset);
        param.set("bendR", pendulum.bendPhase());
        param.set("bendS", pendulum.bendStrength());
        for(int i = 0; i < 2; ++i) {
            rest.add(point({ pendulum.origin().x, pendulum.origin().y + hang[i].y }));
            pos.add(point(pendulum.position(i)));
            speed.add(point(pendulum.velocity(i)));
        }
        param.set("bp", rest);
        param.set("p", pos);
        param.set("pv", speed);
        return param;
    }

} // namespace motion::core
