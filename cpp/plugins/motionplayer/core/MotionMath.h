//
// MotionMath.h — sine and cosine to the last bit of emoteplayer.dll, the same on every processor.
//
// The libraries of Windows x64, Android and iOS each round about one value in 45 to the other neighbour. What a layer is turned by
// goes through all layers below it, so those places differ too. The way of the original: x = k pi/32 + r, tables for k, short series for r.
// All numbers below are plain mathematics: 1/n!, pi/32 in three parts, and sin(k pi/32) as a double and what a double leaves out.
//
#pragma once

#include <climits>
#include <cmath>
#include <cstdint>

namespace motion::core {

    struct MotionTrig {
        struct Entry { double rest, sine, low, power; }; // cosine = power + rest, sine = sine + low
        Entry at[64];
        MotionTrig() {
            static constexpr double high[17] = { 0.0, 0x1.917a6bc29b42cp-4, 0x1.8f8b83c69a60bp-3, 0x1.294062ed59f06p-2,
                                             0x1.87de2a6aea963p-2, 0x1.e2b5d3806f63bp-2, 0x1.1c73b39ae68c8p-1, 0x1.44cf325091dd6p-1,
                                             0x1.6a09e667f3bcdp-1, 0x1.8bc806b151741p-1, 0x1.a9b66290ea1a3p-1, 0x1.c38b2f180bdb1p-1,
                                             0x1.d906bcf328d46p-1, 0x1.e9f4156c62ddap-1, 0x1.f6297cff75cb0p-1, 0x1.fd88da3d12526p-1,
                                             0x1.0000000000000p+0 };
            static constexpr double low[17] = { 0.0, -0x1.e2718e0000000p-60, -0x1.26d19c0000000p-57, -0x1.5d28da0000000p-56,
                                             -0x1.72cede0000000p-57, 0x1.e0d8920000000p-58, 0x1.b25dd20000000p-55, 0x1.8076a20000000p-57,
                                             -0x1.bdd3420000000p-55, -0x1.2c5e120000000p-55, 0x1.9f630e0000000p-60, -0x1.6e0b180000000p-56,
                                             0x1.457e620000000p-56, 0x1.760b1e0000000p-55, 0x1.5621720000000p-56, -0x1.87df640000000p-55,
                                             0.0 };
            for(int k = 0; k < 64; ++k) {
                const auto part = [&](int i, const double *from) { // sine of i pi/32
                    i &= 63;
                    const int j = i & 31, q = j > 16 ? 32 - j : j;
                    return i > 31 ? -from[q] : from[q];
                };
                const double c = part(k + 16, high), cl = part(k + 16, low), size = std::fabs(c);
                double p = c == 0.0 ? 0.0 : 1.0;
                while(p > 0.0 && size * size * 2.0 <= p * p * 1.0000001) p *= 0.5; // the nearest power of two
                if(c < 0.0) p = -p;
                at[k] = { c - p + cl, part(k, high), part(k, low), p };
            }
        }
        // sine of x + k pi/32, for |x| up to some 90000
        double sine(double x, int k) const {
            const double turns = x * 0x1.45f306dc9c883p+3, y = (turns + 0x1.8p+52) - 0x1.8p+52; // 32/pi, to the nearest whole
            const Entry &t = at[(static_cast<int>(y) + k) & 63];
            const double p2 = y * 0x1.0b4611a6p-38, r1 = x - y * 0x1.921fb544p-4, r = r1 - p2;
            const double lost = y * 0x1.3198a2e037073p-73 - ((r1 - r) - p2), rr = r * r, r4 = rr * rr;
            const double s = (((t.rest + t.power) * r) * rr) * ((rr * (1.0 / 120) + -1.0 / 6) + ((r1 * (1.0 / 362880)) * r + -1.0 / 5040) * r4);
            const double c = (t.sine * rr) * ((rr * (1.0 / 24) + -0.5) + ((r1 * (1.0 / 40320)) * r + -1.0 / 720) * r4);
            const double a = t.power * r, b = t.rest * r, m = a + t.sine, sum = b + m;
            double rest = lost * (t.sine * r - (t.rest + t.power)) + t.low;
            rest = rest + ((t.sine - m) + a);
            rest = rest + ((m - sum) + b);
            rest = rest + s;
            rest = rest + c;
            return sum + rest;
        }
        static const MotionTrig &get() {
            static const MotionTrig trig;
            return trig;
        }
        static bool fits(double x) { return std::fabs(x) < 90000.0; }
    };
    inline double motionSin(double x) { return x == 0.0 || !MotionTrig::fits(x) ? std::sin(x) : MotionTrig::get().sine(x, 0); }
    inline double motionCos(double x) { return !MotionTrig::fits(x) ? std::cos(x) : MotionTrig::get().sine(x, 16); }

    // The original asks the x87 unit for its arc tangent: right to 64 bits, then cut to a double. Bionic (and so arm64) rounds one in six
    // to the other neighbour. Here with two doubles for a number: atan t = atan k/32 + atan z, a short series for z.
    struct MotionPair {
        double hi = 0.0, lo = 0.0;
        static MotionPair sum(double a, double b) { const double s = a + b, t = s - a; return { s, (a - (s - t)) + (b - t) }; }
        static MotionPair product(double a, double b) {
            const auto cut = [](double v, double &h, double &l) { const double c = v * 134217729.0; h = c - (c - v), l = v - h; };
            double ah, al, bh, bl;
            cut(a, ah, al), cut(b, bh, bl);
            const double p = a * b;
            return { p, ((ah * bh - p) + ah * bl + al * bh) + al * bl };
        }
        MotionPair operator+(const MotionPair &o) const { const MotionPair s = sum(hi, o.hi), t = sum(lo, o.lo), u = sum(s.hi, s.lo + t.hi); return sum(u.hi, u.lo + t.lo); }
        MotionPair operator-() const { return { -hi, -lo }; }
        MotionPair operator*(const MotionPair &o) const { const MotionPair p = product(hi, o.hi); return sum(p.hi, p.lo + (hi * o.lo + lo * o.hi)); }
        MotionPair operator/(const MotionPair &o) const {
            const double q = hi / o.hi;
            const MotionPair r = *this + -(o * MotionPair{ q, 0.0 });
            return sum(q, r.hi / o.hi);
        }
    };
    inline double motionAtan2(double y, double x) {
        const double ay = std::fabs(y), ax = std::fabs(x), most = ay > ax ? ay : ax, least = ay > ax ? ax : ay;
        if(!(least > 1e-140 && most < 1e140)) return std::atan2(y, x); // 0, NaN, and what no layer has
        static constexpr MotionPair table[33] = { { 0.0, 0.0 }, { 0x1.ffd55bba97625p-6, -0x1.5ec431444912cp-60 },
                                               { 0x1.ff55bb72cfdeap-5, -0x1.c934d86d23f1dp-60 }, { 0x1.7ee182602f10fp-4, -0x1.cfb654c0c3d98p-58 },
                                               { 0x1.fd5ba9aac2f6ep-4, -0x1.cd37686760c17p-59 }, { 0x1.3d6eee8c6626cp-3, 0x1.61a3b0ce9281bp-57 },
                                               { 0x1.7b97b4bce5b02p-3, 0x1.347b0b4f881cap-58 }, { 0x1.b90d7529260a2p-3, 0x1.17b10d2e0e5abp-61 },
                                               { 0x1.f5b75f92c80ddp-3, 0x1.8ab6e3cf7afbdp-57 }, { 0x1.18bf5a30bf178p-2, 0x1.30ca4748b1bf9p-57 },
                                               { 0x1.362773707ebccp-2, -0x1.963a544b672d8p-57 }, { 0x1.530ad9951cd4ap-2, -0x1.2566480884082p-57 },
                                               { 0x1.6f61941e4def1p-2, -0x1.c63aae6f6e918p-56 }, { 0x1.8b24d394a1b25p-2, 0x1.b6d0ba3748fa8p-56 },
                                               { 0x1.a64eec3cc23fdp-2, -0x1.24dec1b50b7ffp-56 }, { 0x1.c0db4c94ec9f0p-2, -0x1.cc1ce70934c34p-56 },
                                               { 0x1.dac670561bb4fp-2, 0x1.a2b7f222f65e2p-56 }, { 0x1.f40dd0b541418p-2, -0x1.a3992dc382a23p-57 },
                                               { 0x1.0657e94db30d0p-1, -0x1.d5b495f6349e6p-56 }, { 0x1.1255d9bfbd2a9p-1, -0x1.2bdaee1c0ee35p-58 },
                                               { 0x1.1e00babdefeb4p-1, -0x1.928df287a668fp-58 }, { 0x1.2958e59308e31p-1, -0x1.09e73b0c6c087p-56 },
                                               { 0x1.345f01cce37bbp-1, 0x1.1021137c71102p-55 }, { 0x1.3f13fb89e96f4p-1, 0x1.ecf8b492644f0p-56 },
                                               { 0x1.4978fa3269ee1p-1, 0x1.2419a87f2a458p-56 }, { 0x1.538f57b89061fp-1, -0x1.1bb74abda520cp-55 },
                                               { 0x1.5d58987169b18p-1, 0x1.0028e4bc5e7cap-57 }, { 0x1.66d663923e087p-1, -0x1.6ea6febe8bbbap-56 },
                                               { 0x1.700a7c5784634p-1, -0x1.8c34d25aadef6p-56 }, { 0x1.78f6bbd5d315ep-1, 0x1.406a089803740p-55 },
                                               { 0x1.819d0b7158a4dp-1, -0x1.bf76229d3b917p-56 }, { 0x1.89ff5ff57f1f8p-1, -0x1.55b9a5e177a1bp-55 },
                                               { 0x1.921fb54442d18p-1, 0x1.1a62633145c07p-55 } };
        const MotionPair t = MotionPair{ least, 0.0 } / MotionPair{ most, 0.0 };
        const int k = static_cast<int>(t.hi * 32.0 + 0.5);
        const MotionPair c{ k / 32.0, 0.0 }, z = (t + -c) / (MotionPair{ 1.0, 0.0 } + c * t), w = z * z;
        const double tail = 1.0 / 5 - w.hi * (1.0 / 7 - w.hi * (1.0 / 9 - w.hi * (1.0 / 11 - w.hi / 13)));
        MotionPair r = table[k] + (z + -(z * (w * (MotionPair{ 0x1.5555555555555p-2, 0x1.5555555555555p-56 } + -(w * MotionPair{ tail, 0.0 })))));
        if(ay > ax) r = MotionPair{ 0x1.921fb54442d18p+0, 0x1.1a62633145c07p-54 } + -r;
        if(x < 0.0) r = MotionPair{ 0x1.921fb54442d18p+1, 0x1.1a62633145c07p-53 } + -r;
        const double unit = std::ldexp(1.0, std::ilogb(r.hi) - 63), v = r.hi + std::nearbyint(r.lo / unit) * unit;
        return y < 0.0 ? -v : v;
    }

    // maxsd and minsd: the second one when they are equal (0.0 and -0.0) or one of them is no number. std::fmax would drop it.
    inline double motionMax(double a, double b) { return a > b ? a : b; }
    inline double motionMin(double a, double b) { return a < b ? a : b; }
    // As the original cuts a number: what does not fit, or is none, gives the lowest one on every processor. (ARM would answer 0 or the nearest.)
    inline int motionInt(double v) { return v > -2147483649.0 && v < 2147483648.0 ? static_cast<int>(v) : INT_MIN; }

} // namespace motion::core
