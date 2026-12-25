//
// Port of the animation of Motion.Player in emoteplayer.dll: which frame a motion shows,
// the tree of its layers, their matrices and their meshes. Nothing is drawn here.
//
// Addresses are those of the original function. The calculations keep its order and its
// types (double). What is still missing stands in ANIMATION_STATUS.md.
//
#pragma once

#include "MotionMath.h"
#include <algorithm>
#include <atomic>
#include <climits>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "PsbObject.h"

namespace motion::core {

    struct MotionPoint {
        double x = 0.0, y = 0.0;
    };

    // The rows (a b) and (c d): x' = a x + b y, y' = c x + d y.
    struct MotionMatrix {
        double a = 1.0, b = 0.0, c = 0.0, d = 1.0;
        MotionPoint operator*(const MotionPoint &p) const { return { b * p.y + a * p.x, c * p.x + d * p.y }; }
        // this first, then outer
        MotionMatrix in(const MotionMatrix &o) const {
            return { a * o.a + c * o.b, b * o.a + d * o.b, o.c * a + o.d * c, o.c * b + o.d * d };
        }
    };

    using MotionPatch = std::vector<MotionPoint>; // 16 points, or none

    inline const std::array<MotionPoint, 16> &motionFlatPatch() {
        static const std::array<MotionPoint, 16> flat = [] {
            std::array<MotionPoint, 16> p;
            for(int i = 0; i < 16; ++i) p[i] = { (i % 4) / 3.0, (i / 4) / 3.0 };
            return p;
        }();
        return flat;
    }

    // 0x10024e50
    struct MotionBezierParts { // of one direction: the same for all points of a row or a column of a grid
        double of[4];
        explicit MotionBezierParts(double u = 0.0) {
            const double u1 = 1.0 - u;
            of[0] = u1 * u1 * u1, of[1] = u1 * u1 * u * 3.0, of[2] = u1 * u * u * 3.0, of[3] = u * u * u;
        }
    };
    inline MotionPoint motionBezier(const MotionPatch &p, const MotionBezierParts &across, const MotionBezierParts &down) {
        const double *const a = across.of, *const b = down.of;
        MotionPoint r;
        for(int j = 0; j < 4; ++j) {
            const MotionPoint *q = &p[static_cast<size_t>(j) * 4];
            r.x += (q[0].x * a[0] + q[1].x * a[1] + q[2].x * a[2] + q[3].x * a[3]) * b[j];
            r.y += (q[0].y * a[0] + q[1].y * a[1] + q[2].y * a[2] + q[3].y * a[3]) * b[j];
        }
        return r;
    }
    inline MotionPoint motionBezier(const MotionPatch &p, MotionPoint at) { return motionBezier(p, MotionBezierParts(at.x), MotionBezierParts(at.y)); }

    // 0x10022b50: where a cubic between four numbers comes to at, by clipping its hull. It ends at
    // an interval of 0.001 and answers with the lower end, which shows in the result.
    inline double motionBezierRoot(const std::array<double, 4> &value, double at) {
        if(value[0] >= at) return 0.0;
        if(at >= value[3]) return 1.0;
        std::array<double, 4> d{ value[0] - at, value[1] - at, value[2] - at, value[3] - at };
        std::array<double, 4> t{ 0.0, 0.3333333333333333, 0.6666666666666666, 1.0 };
        const auto cubic = [](const std::array<double, 4> &p, double u) {
            const double u1 = 1.0 - u, k = 3.0 * u1;
            return u1 * u1 * u1 * p[0] + k * u1 * u * p[1] + k * u * u * p[2] + u * u * u * p[3];
        };
        double lo = 0.0;
        for(int round = 0; round < 64; ++round) {
            bool found = false;
            double hi = 0.0;
            for(size_t i = 0; i < 3; ++i) {
                for(size_t j = i + 1; j < 4; ++j) {
                    if(!(d[i] * d[j] <= 0.0) || (d[i] == 0.0 && d[j] == 0.0)) continue;
                    const double cut = t[i] - (t[i] - t[j]) * d[i] / (d[i] - d[j]);
                    lo = found ? std::min(lo, cut) : cut;
                    hi = found ? std::max(hi, cut) : cut;
                    found = true;
                }
            }
            if(!found || hi - lo < 0.001) break;
            const double from = (lo - t[0]) / (t[3] - t[0]), size = (hi - t[0]) / (t[3] - t[0]) - from;
            for(auto *p : { &d, &t }) {
                std::array<double, 4> q;
                for(size_t i = 0; i < 4; ++i) q[i] = cubic(*p, size * static_cast<double>(i) / 3.0 + from);
                *p = { q[0], (q[2] * 9.0 - q[3] * 2.0 - q[1] * 18.0 + q[0] * 5.0) / -6.0,
                       (q[2] * 18.0 - q[3] * 5.0 - q[1] * 9.0 + q[0] * 2.0) / 6.0, q[3] };
            }
        }
        return lo;
    }

    // What lies between two keyframes: "x" and "y" of the file, and "p" of the parts of a path.
    struct MotionCurve {
        std::vector<double> x, y, p;
        bool empty() const { return x.empty(); }
        // The last index before v, in steps. There is always a point after it.
        static size_t before(const std::vector<double> &x, double v, size_t step) {
            size_t i = 0;
            while(i + 2 * step < x.size() && x[i + step] < v) i += step;
            return i;
        }
        // 0x10023180
        double bezier(double v) const {
            if(x.size() < 4 || y.size() < x.size()) return v;
            if(!(x.front() < v)) return y.front();
            if(!(v < x.back())) return y[x.size() - 1];
            const size_t i = before(x, v, 3);
            if(i + 3 >= x.size()) return v;
            const double t = motionBezierRoot({ x[i], x[i + 1], x[i + 2], x[i + 3] }, v), u = 1.0 - t;
            return u * 3.0 * u * t * y[i + 1] + u * u * u * y[i] + u * 3.0 * t * t * y[i + 2] + t * t * t * y[i + 3];
        }
        // 0x10023700
        double spline(double v) const {
            if(x.size() < 2 || y.size() < x.size() || p.size() < x.size()) return v;
            if(!(x.front() < v)) return y.front();
            if(!(v < x.back())) return y[x.size() - 1];
            const size_t i = before(x, v, 1);
            const double h = x[i + 1] - x[i], t = (v - x[i]) / h, u = 1.0 - t;
            return ((t * t * t - t) * p[i + 1] + (u * u * u - u) * p[i]) * (h * h) / 6.0 + (y[i + 1] * t + u * y[i]);
        }
    };
    // The way from one place to another, in the space where the one is 0, 0 and the other 1, 0.
    struct MotionPath {
        std::vector<double> x, y, t;
        std::vector<MotionCurve> parts;
        bool empty() const { return t.size() < 2 || parts.size() + 1 < t.size() || x.size() < 3 * t.size() - 2 || y.size() < x.size(); }
        // 0x10023cb0. Beyond 1 the original looks for a part for ever; here the last one goes on.
        MotionPoint at(double v) const {
            const size_t i = MotionCurve::before(t, v, 1);
            const double s = parts[i].spline((v - t[i]) / (t[i + 1] - t[i])), u = 1.0 - s;
            const double w[4] = { u * u * u, u * 3.0 * u * s, u * 3.0 * s * s, s * s * s };
            MotionPoint r;
            for(size_t k = 0; k < 4; ++k) {
                r.x += w[k] * x[i * 3 + k];
                r.y += w[k] * y[i * 3 + k];
            }
            return r;
        }
    };

    // 0x100137c0
    inline double motionRound(double v) { return v >= 0.0 ? std::floor(v + 0.5) : std::ceil(v - 0.5); }

    // The files of one model. Both kinds of files are read: those for Kirikiri name a picture
    // "src/tex/0001", the others keep the group and the name in "src" and "icon".
    class MotionLibrary {
    public:
        struct Found {
            PsbValue motion;
            std::string file;
        };
        struct Picture {
            bool valid = false, blank = false;
            double width = 0.0, height = 0.0, originX = 0.0, originY = 0.0;
            double left = 0.0, top = 0.0; // in the texture of the group
            std::string group, name;
        };

        void add(const std::string &file, std::shared_ptr<const PsbObject> psb) {
            if(psb) _files[file] = std::move(psb);
            _pictures.clear();
        }
        void clear() {
            _files.clear();
            _pictures.clear();
        }
        bool empty() const { return _files.empty(); }

        int declared(std::set<std::string> &ids) const { // EffectLog.h: the parameters of all motions of all files
            int n = 0;
            for(const auto &f : _files) {
                const PsbValue charas = f.second->root()["object"];
                for(size_t c = 0; c < charas.size(); ++c) {
                    const PsbValue motions = charas.entry(c).second["motion"];
                    for(size_t m = 0; m < motions.size(); ++m, ++n) {
                        const PsbValue list = motions.entry(m).second["parameter"];
                        for(size_t i = 0; i < list.size(); ++i) ids.insert(list[i].text("id"));
                    }
                }
            }
            return n;
        } // EffectLog.h: the end of it
        void combined(std::set<std::string> &ids) const { // EffectLog.h: the variables of meshCombinator, which "parameter" mostly does not name
            const std::function<void(const PsbValue &)> layers = [&](const PsbValue &list) {
                for(size_t i = 0; i < list.size(); ++i) {
                    const PsbValue l = list[i], tracks = l["meshCombinator"]["combinatorList"];
                    for(size_t k = 0; k < tracks.size(); ++k) ids.insert(tracks[k]["variable"].text("key"));
                    layers(l["children"]);
                }
            };
            for(const auto &f : _files) {
                const PsbValue charas = f.second->root()["object"];
                for(size_t c = 0; c < charas.size(); ++c) {
                    const PsbValue motions = charas.entry(c).second["motion"];
                    for(size_t m = 0; m < motions.size(); ++m) layers(motions.entry(m).second["layer"]);
                }
            }
        } // EffectLog.h: the end of it
        // Whether a motion looks different, and not only moved, when its player stands or turns
        // elsewhere: layers that lie in the depth, stay on the ground, keep their distance, look
        // into a direction, or leave particles behind.
        bool dependsOnPlace() const {
            for(const auto &f : _files) {
                const PsbValue charas = f.second->root()["object"];
                for(size_t c = 0; c < charas.size(); ++c) {
                    const PsbValue motions = charas.entry(c).second["motion"];
                    for(size_t m = 0; m < motions.size(); ++m) {
                        const PsbValue motion = motions.entry(m).second;
                        if(static_cast<int>(motion.number("type")) == 1 || dependsOnPlace(motion["layer"])) return true;
                    }
                }
            }
            return false;
        }

        // 0x10064560: first the file that asks, then all others in the order of their names
        bool findMotion(const std::string &file, const std::string &chara, const std::string &motion, Found &out) const {
            const auto look = [&](const std::string &name, const PsbObject &psb) {
                const PsbValue m = psb.root()["object"][chara.c_str()]["motion"][motion.c_str()];
                if(m.type() != PsbValue::Dict) return false;
                out.motion = m;
                out.file = name;
                return true;
            };
            const auto own = _files.find(file);
            if(own != _files.end() && look(own->first, *own->second)) return true;
            for(const auto &f : _files) {
                if(look(f.first, *f.second)) return true;
            }
            return false;
        }

        static bool dependsOnPlace(const PsbValue &layers) {
            for(size_t i = 0; i < layers.size(); ++i) {
                const PsbValue v = layers[i];
                const int type = static_cast<int>(v.number("type"));
                if(type == 4 || type == 10 || v.number("coordinate") != 0.0 || v.number("groundCorrection") != 0.0) return true;
                const PsbValue frames = v["frameList"];
                for(size_t k = 0; type == 3 && k < frames.size(); ++k) {
                    const PsbValue p = frames[k]["content"]["motion"];
                    if(p.type() == PsbValue::Dict && (static_cast<int>(p.number("mask")) & 2) && p.number("dt") > 1.0) return true;
                }
                if(dependsOnPlace(v["children"])) return true;
            }
            return false;
        }

        const Picture &findPicture(const std::string &file, const std::string &src) const {
            const auto known = _pictures.find({ file, src });
            return known != _pictures.end() ? known->second
                                            : _pictures.emplace(std::make_pair(file, src), readPicture(file, src)).first->second;
        }

        static std::vector<std::string> split(const std::string &s, char at) {
            std::vector<std::string> out(1);
            for(char c : s) {
                if(c == at) out.emplace_back();
                else out.back() += c;
            }
            return out;
        }

    private:
        // 0x10064ed0 and 0x10034890
        Picture readPicture(const std::string &file, const std::string &src) const {
            Picture p;
            const auto parts = split(src, '/');
            if(parts.size() >= 2 && parts[0] == "blank") {
                const auto n = split(parts[1], ':');
                const auto at = [&](size_t i) { return i < n.size() ? static_cast<double>(std::atoi(n[i].c_str())) : 0.0; };
                p.valid = p.blank = true;
                p.width = at(0);
                p.height = at(1);
                p.originX = at(2);
                p.originY = at(3);
            } else if(parts.size() >= 3 && parts[0] == "src") {
                const auto f = _files.find(file);
                if(f == _files.end()) return p;
                const PsbValue icon = f->second->root()["source"][parts[1].c_str()]["icon"][parts[2].c_str()];
                p.valid = true;
                if(icon.type() != PsbValue::Dict) {
                    p.width = p.height = 32.0;
                    p.originX = p.originY = 16.0;
                    return p;
                }
                // The original keeps these as whole numbers: an origin of 33.5 becomes 33.
                const auto whole = [&](const char *key) { return static_cast<double>(static_cast<int64_t>(icon.number(key))); };
                p.width = whole("width");
                p.height = whole("height");
                p.originX = whole("originX");
                p.originY = whole("originY");
                p.left = icon.number("left");
                p.top = icon.number("top");
                p.group = parts[1];
                p.name = parts[2];
            }
            return p;
        }

        std::map<std::string, std::shared_ptr<const PsbObject>> _files;
        mutable std::map<std::pair<std::string, std::string>, Picture> _pictures;
    };

    class MotionPlayer {
    public:
        enum LayerType : int { Picture = 0, Shape = 1, Group = 2, Motion = 3, Particle = 4, Camera = 5, Clip = 7, Anchor = 9, Feedback = 10, Stencil = 12 };
        enum PlayFlag : int { Force = 1, Chain = 2, AsCan = 4, Join = 8, Stealth = 16 };

        // A division of a variable's range: the time on the frame lists that it drives.
        struct Parameter {
            std::string id;
            bool whole = false; // only whole numbers count
            double begin = 0.0, end = 0.0, division = 0.0;
            double time = 0.0;
            double given = 0.0; // the value itself: meshes of meshCombinator have a range of their own and no division
            int flags = 0;
            // 0x1002d900
            void set(double value, int f) {
                flags = f;
                time = 0.0;
                const double v = whole ? static_cast<double>(motionInt(value)) : value;
                given = v;
                if(begin == end || !(division > 0.0)) return;
                const double hi = std::fmax(begin, end), lo = std::fmin(begin, end), at = lo > v ? lo : v; // what is not a number stays so
                time = ((at > hi ? hi : at) - begin) * division / (end - begin);
            }
        };

        // One packed mesh track of meshCombinator. The first track of a layer is an
        // absolute patch; the rest are deltas from the flat patch. Their variables
        // are usually not declared in the motion parameter list, so addLayers
        // registers them in _parameters for setVariable/spread to reach.
        struct Combinator {
            std::string key;
            Parameter *parameter = nullptr;
            double begin = 0.0, end = 0.0;
            int neutral = -1;
            std::vector<MotionPatch> frames; // meshCount patches of 16 points
            double lastU = std::numeric_limits<double>::quiet_NaN();
        };

        // One keyframe, as 0x10035ce0 and 0x10035f50 read it.
        struct Key {
            int index = 0;
            double time = 0.0;
            int quantize = 0; // "ti"
            int mask = 0;
            bool empty = false, tween = false;
            bool read = false; // the content was read
            PsbValue content;
            std::string src;
            int blend = 0;
            double blendParam = 0.0, ox = 0.0, oy = 0.0;
            std::array<uint32_t, 4> color{};
            uint32_t opacity = 0;
            double coord[3] = {};
            bool flipX = false, flipY = false;
            double angle = 0.0, zoomX = 0.0, zoomY = 0.0, slantX = 0.0, slantY = 0.0;
            MotionCurve coordCurve, colorCurve, angleCurve, zoomCurve, slantCurve, meshCurve;
            MotionPath path;
            MotionPatch patch;
            // type 3
            int playFlags = 0, direction = 1;
            double directionOffset = 0.0, timeOffset = 0.0;
            bool directionTween = false;
            std::string directionTarget;
            // type 5
            double fov = 0.0;
            std::string cameraTarget;
            int anchor = 0;
            // type 12, "stc": the shape fades in and out as a rule of a transition does
            bool fade = false, fadeReversed = false;
            double fadeAt = 0.0, fadeWidth = 0.0;
            MotionCurve fadeCurve;
            // type 4: when particles come (0: again and again, 1: at the keyframe) and the
            // values of Emitter::Value
            int trigger = 0;
            std::array<double, 9> emission{ 10.0, 10.0, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0 };
        };

        // What a layer of type 4 has besides, 0x10034ce0. Its particles are motions of their own.
        struct Emitter {
            enum Value { FrequencyMin, FrequencyMax, SpeedMin, SpeedMax, AngleMin, AngleMax, ZoomMin, ZoomMax, Range };
            int area = 0; // particles start at 0: a point, 1: in a circle, 2: in a square
            int maxCount = 0, inheritOpacity = 1, inheritVelocity = 0, flyDirection = 0, applyZoomToVelocity = 0;
            double accelRatio = 0.0;
            bool inheritAngle = false, deleteOutside = false, volume = false;
            std::vector<std::string> motions;
            std::array<double, 9> value{};
            bool running = false;
            double wait = 0.0; // frames until the next one
            MotionMatrix lastMatrix;
            double lastAngle = 0.0;
            std::vector<std::unique_ptr<MotionPlayer>> particles; // the oldest first
        };

        // The area of a layer of type 1, 0x10041000.
        struct Area {
            int kind = -1; // 0: point, 1: circle, 2: rectangle, 3: quadrangle
            std::array<MotionPoint, 4> p{}; // 0, 1: the centre, 2: two corners, 3: four corners
            double radius = 0.0;
            // 0x10029670
            bool contains(double x, double y) const {
                if(kind == 1) return (p[0].y - y) * (p[0].y - y) + (p[0].x - x) * (p[0].x - x) <= radius * radius;
                if(kind == 2) return p[0].x <= x && x < p[1].x && p[0].y <= y && y < p[1].y;
                if(kind != 3) return false;
                // on the same side of all four edges as the third corner is of the first one
                const auto side = [&](size_t i, double px, double py) {
                    const MotionPoint &a = p[i], &b = p[(i + 1) & 3];
                    return (b.y - a.y) * px + (a.x - b.x) * py - ((a.x - b.x) * a.y + (b.y - a.y) * a.x);
                };
                const double sign = side(0, p[2].x, p[2].y) >= 0.0 ? 1.0 : -1.0;
                for(size_t i = 0; i < 4; ++i) {
                    if(side(i, x, y) * sign < 0.0) return false;
                }
                return true;
            }
        };

        struct State {
            bool visible = true, branchVisible = true, flipX = false, flipY = false;
            double x = 0.0, y = 0.0, z = 0.0;
            double angle = 0.0, zoomX = 1.0, zoomY = 1.0, slantX = 0.0, slantY = 0.0;
            uint32_t opacity = 255;
            bool operator==(const State &o) const {
                const auto same = [](double a, double b) { return a == b || (a != a && b != b); }; // what is no number did not change by itself
                return visible == o.visible && branchVisible == o.branchVisible && flipX == o.flipX && flipY == o.flipY && same(x, o.x) &&
                    same(y, o.y) && same(z, o.z) && same(angle, o.angle) && same(zoomX, o.zoomX) && same(zoomY, o.zoomY) &&
                    same(slantX, o.slantX) && same(slantY, o.slantY) && opacity == o.opacity;
            }
        };

        struct Node {
            std::string label;
            int64_t numbers[2] = { 0, 0 }; // of the ResourceManager
            int type = 0, shape = 0, parent = 0, coordinate = 0, inheritMask = 0, stencilType = 0, priority = 0;
            int order[4] = { 0, 1, 2, 3 };
            bool groundCorrection = false, priorDraw = false, edited = false, joins = false;
            int meshTransform = 0, meshSyncChildMask = 0, meshDivision = 0, anchorType = 0;
            bool meshCombine = false;
            Parameter *parameter = nullptr;
            PsbValue frames, maskNames;
            int frameCount = 0;
            Key key[2];
            int active = 0;
            bool fresh = false; // another keyframe since the last step
            double share = 0.0, fov = 0.0;
            State now, own;
            // What of flip, angle and zoom of the player of the script reaches this layer, as in inheritMask.
            // It counts when the player keeps its place out of the model, see dependsOnPlace().
            int outerMask = 0x1FC;
            // As the original does it, a layer that nothing changes is left as it is: 0x1003e610.
            State used;           // "own" as it was at the last look
            bool poked = false;   // a script has set something in it, maybe the same value (+0x568)
            bool touched = false; // it was placed again in this step (+0x518)
            bool timely = false;  // by time or a script, not by a variable
            bool rebent = false;  // so were its corners and its mesh (+0x25)
            bool changed() const { return poked || !(own == used); }
            MotionMatrix matrix;
            std::array<uint32_t, 4> color{};
            double moved[3] = {}; // since the last step
            double point[3] = {}; // of shapes and cameras, after the meshes
            MotionLibrary::Picture picture;
            MotionPatch patch;
            std::vector<Combinator> combinators;
            // 0x1003f330
            bool givesMesh = false, takesNoMesh = false;
            // the rectangle of the layers of type 7 above it, 0x10044d60: left, top, right, bottom
            bool clipped = false;
            double clip[4] = {};
            bool hiddenByClip() const { return clipped && !(clip[0] <= clip[2] && clip[1] <= clip[3]); }
            const Node *meshParent = nullptr;
            MotionPatch control;    // the patch in the space of the root
            MotionMatrix toPatch;   // back into the unit square
            MotionPoint patchOffset;
            std::array<MotionPoint, 4> corner{};
            int divX = 0, divY = 0;
            std::vector<MotionPoint> mesh; // (divX + 1) * (divY + 1) points
            // The same for a picture that only its own patch bends. The list of what is drawn has the patch for it (as "bezierPatch"), so who
            // draws has to take this grid: without it an eyelid stayed flat while all around it moved.
            std::vector<MotionPoint> bent;
            int bentX = 0, bentY = 0;
            std::unique_ptr<MotionPlayer> child; // type 3
            std::unique_ptr<Emitter> emitter;    // type 4
            // type 12: the layers whose pictures are the shape, and whether it cuts now
            std::vector<const Node *> masks;
            bool clips = false;
            // While it fades, an alpha of m of the shape counts as m * fadeScale + fadeOffset. Reversed: inside and outside change places.
            bool fade = false, fadeReversed = false;
            double fadeScale = 1.0, fadeOffset = 0.0;
            bool closed() const { return fade && fadeOffset + fadeScale < 0.00000011920928955078125; } // nothing comes through
            int stencilWay() const { // 1 shows the inside, 2 the outside
                const int way = stencilType & 3;
                return fade && fadeReversed && (way == 1 || way == 2) ? (stencilType & ~3) | (3 - way) : stencilType;
            }
            const Node *stencil = nullptr; // the nearest layer that cuts this one, 0x1003f210
            const Key &current() const { return key[active]; }
        };

        // A picture as it is drawn, the lowest first.
        struct Item {
            const Node *node;
            const std::string *file; // that holds the picture
            std::array<uint32_t, 4> color; // of its corners, with that of the motions around it
            bool prior = false;
        };
        // colorWeight of the script, 0x10032280
        void setColor(uint32_t color) {
            if(_color == color) return;
            _color = color;
            ++_world->changes;
            ++_world->timely;
        }
        uint32_t color() const { return _color; }
        // 0x10024a90: two colours, one after the other. 0x80 changes nothing.
        static uint32_t joinColors(uint32_t a, uint32_t b) {
            if(b == 0xFF808080u) return a;
            if(a == 0xFF808080u) return b;
            uint32_t out = (a >> 24) * (b >> 24) / 0xFF << 24;
            for(int i = 0; i < 24; i += 8) out |= std::min<uint32_t>((a >> i & 0xFF) * (b >> i & 0xFF) >> 7, 0xFF) << i;
            return out;
        }

        // Shared by a player and the players of its layers.
        struct World {
            const MotionLibrary *library = nullptr;
            double meshDivisionRatio = 1.0;
            MotionPatch joinedPatch; // only while a mesh is made
            bool settling = false; // a step only for drawing, which the original does not make: it is not counted
            uint64_t trees = 0;   // counts how often layers were made or removed
            uint64_t changes = 0; // and how many layers were placed again: the same number, the same picture
            uint64_t timely = 0;  // those among them that no variable has moved, but time or a script
            // ResourceManager.random of the original: from 0 to below 1
            std::function<double()> random = [engine = std::minstd_rand(1)]() mutable {
                return std::uniform_real_distribution<double>(0.0, 1.0)(engine);
            };
            // onGroundCorrection of the script: where the parent stands, and the place to correct.
            // It is only there while the script calls progress().
            std::function<void(const std::array<double, 3> &, double &, double &, double &)> ground;
            // onFindMotion of the script may ask for another character and motion, 0x1005b120.
            std::function<void(std::string &chara, std::string &motion)> onFind;
            // The original asks the ResourceManager for all of this through the script, whose class may have methods of its own:
            // findMotion (0x1005b120; false: there is none), attachMotion and detachMotion (0x10033bb0, 0x10033650), and
            // findSource (0x10034890). Empty as long as the script has none of them.
            std::function<bool(const std::string &file, const std::string &path, MotionLibrary::Found &found)> lookup;
            std::function<void(bool attach, const std::string &file, const std::string &path)> onMotion;
            std::function<void(const std::string &file, const std::string &src, MotionLibrary::Picture &picture)> onSource;
            // Each layer takes two numbers (0x10034020) and gives them back.
            std::function<int64_t()> takeNumber;
            std::function<void(int64_t)> giveNumber;
            // What the screen shows of the space of the model, once something was drawn.
            bool viewKnown = false;
            double view[4] = {}; // left, top, right, bottom
        };

        explicit MotionPlayer(const MotionLibrary &library) : _ownWorld(std::make_unique<World>()), _world(_ownWorld.get()) {
            _world->library = &library;
            reset();
        }
        MotionPlayer(World &world, MotionPlayer *parent) : _world(&world), _parent(parent) { reset(); }
        ~MotionPlayer() { detach(); }
        MotionPlayer(const MotionPlayer &) = delete;
        MotionPlayer &operator=(const MotionPlayer &) = delete;

        World &world() { return *_world; }
        const World &world() const { return *_world; }
        const std::vector<std::unique_ptr<Node>> &nodes() const { return _nodes; }
        Node &root() { return *_nodes[0]; }
        bool playing() const { return _playing; }
        double time() const { return _time; }
        bool byVariable() const { return _parameter != nullptr; } // EffectLog.h
        double tick() const { return _tick; }
        // A mark that was passed: "sync", or an action with the layer that it stands in, if any.
        struct Event {
            bool sync = false, ofLayer = false;
            std::string layer, action;
        };
        // 0x100324b0 takes them after every step. Those of the inner motions are there as well.
        std::vector<Event> takeEvents() { return std::exchange(_events, {}); }
        bool syncWaiting() const { return _synced; }
        void releaseSync() { _synced = false; } // 0x1002ff00
        inline static bool defaultSyncActive = true; // of the players made from now on
        bool syncActive = defaultSyncActive;
        double speed = 1.0;
        double zFactor = 0.0;
        bool independentInherit = false; // layers do not take the root into account when they inherit in part
        bool preview = false;            // inner motions and particles rest
        void setZFactor(double z) { // 0x10030ab0
            if(zFactor == z) return;
            zFactor = z;
            _nodes[0]->poked = true;
            eachPlayer([z](MotionPlayer &c) { c.setZFactor(z); });
        }
        void setIndependentInherit(bool on) { // 0x100303f0
            if(independentInherit == on) return;
            independentInherit = on;
            _nodes[0]->poked = true;
        }
        // 0x1002f250: the variables of this motion and of those inside of it, 0x1002ef10: how far one goes
        void variables(std::set<std::string> &out) const {
            for(const auto &p : _parameters) out.insert(p->id);
            eachPlayer([&](const MotionPlayer &c) { c.variables(out); });
        }
        void variableRange(const std::string &name, double &lo, double &hi) const {
            for(const auto &p : _parameters) {
                if(p->id != name) continue;
                lo = std::fmin(lo, std::fmin(p->begin, p->end));
                hi = std::fmax(hi, std::fmax(p->begin, p->end));
            }
            eachPlayer([&](const MotionPlayer &c) { c.variableRange(name, lo, hi); });
        }
        // 0x10032800: whether this motion moves the variable itself
        bool drives(const std::string &name) const {
            return std::any_of(_tracks.begin(), _tracks.end(), [&](const Track &t) { return t.label == name; });
        }
        const std::string &file() const { return _file; }
        bool playedOnce() const { return _updated; }
        std::string chara;
        const uint64_t serial = nextSerial(); // tells the particles of a layer apart, whose places in the list change
        std::shared_ptr<void> script; // what belongs to the object of a script that shows this player
        const std::string &motion() const { return _motion; }
        void setFile(const std::string &file) { _file = file; } // asked first for motions
        double lastTime() const { return _lastTime; }
        double loopTime() const { return _loopTime; } // below 0: the motion ends
        const PsbValue &tags() const { return _tags; }
        // 0x10047990
        void setTick(double frames) {
            _first = _init = true;
            _tick = motionMax(0.0, frames);
            _time = motionMin(_lastTime, _tick);
        }
        // 0x1002faf0
        bool allPlaying() const {
            bool any = _playing;
            eachPlayer([&](const MotionPlayer &c) { any = any || c.allPlaying(); });
            return any;
        }

        // ---- 0x1005b560, 0x1005b610
        // False when no file has it: what was shown stays, and stops.
        // 0x1005b560. What a script sets with "stealth" is shown, but "chara" and "motion" keep their answer; before there is a
        // character it waits.
        bool play(const std::string &name, int flags) {
            if((flags & Stealth) && chara.empty()) {
                _motionLater = name;
                return false;
            }
            const bool found = change(name, flags);
            if(_motionLater.empty()) return found;
            return change(std::exchange(_motionLater, {}), Stealth);
        }
        const std::string &charaGiven() const { return _charaGiven; }
        const std::string &motionGiven() const { return _motionGiven; }
        // 0x1005ac30, 0x1005ab80: another character has no motion yet, what is shown stops
        void setChara(const std::string &name, int flags = 0) {
            if((flags & Stealth) && chara.empty()) {
                _charaLater = name;
                return;
            }
            changeChara(name, flags);
            if(!_charaLater.empty()) changeChara(std::exchange(_charaLater, {}), Stealth);
        }
        // 0x1005b610. True when the motion is there, also when it plays already.
        bool change(const std::string &name, int flags) {
            if((flags & (Force | AsCan)) == 0 && name == (flags & Stealth ? _motion : _motionGiven) && !name.empty()) return true;
            if((flags & Force) == 0 && _playing && (flags & AsCan) != 0) return true;
            if(flags & Join) keepForNext();
            MotionLibrary::Found found;
            if(!find(chara, name, found)) {
                _file.clear();
                _playing = false;
                return false;
            }
            _file = found.file;
            _motion = name;
            if(!(flags & Stealth)) _motionGiven = name;
            _path = "motion/" + chara + "/" + name; // onFindMotion does not count here
            double &own = _nodes[0]->own.angle;
            if(static_cast<int>(found.motion.number("type")) != 1) {
                if(_turns) {
                    own = _heading;
                    _heading = 0.0;
                }
                _turns = false;
                start(found.motion, flags);
                return true;
            }
            // Another motion for each direction: the angle does not turn it, it chooses.
            if(!_turns) {
                _heading = own;
                own = 0.0;
            }
            _turns = true;
            _division = numbers(found.motion["division"]);
            _motionList = found.motion["motionList"];
            _sector = -1;
            face(flags);
            return true;
        }
        bool find(std::string character, std::string name, MotionLibrary::Found &found) const { // 0x1005b120
            if(_world->onFind) _world->onFind(character, name);
            _path = "motion/" + character + "/" + name;
            return _world->lookup ? _world->lookup(_file, _path, found) : _world->library->findMotion(_file, character, name, found);
        }
        // The motion that played lets go of its layers, 0x10033650
        void detach() {
            if(!_attached) return;
            _attached = false;
            if(_world->onMotion) _world->onMotion(false, _file, _attachedPath);
            eachPlayer([](MotionPlayer &c) { c.detach(); });
            if(!_world->giveNumber) return;
            for(size_t i = 1; i < _nodes.size(); ++i) {
                for(const int64_t n : _nodes[i]->numbers) _world->giveNumber(n);
            }
        }
        // 0x1005b9f0
        void face(int flags) {
            if(_division.empty()) return;
            const double angle = wrapped(_cameraAngle + _heading);
            size_t i = 1;
            while(i < _division.size() && !(_division[i - 1] < angle && angle <= _division[i])) ++i;
            const int sector = static_cast<int>(i % _division.size());
            if(sector == _sector) return;
            _sector = sector;
            const auto parts = MotionLibrary::split(_motionList[static_cast<size_t>(sector)].asString(), '/');
            MotionLibrary::Found found;
            if(parts.size() < 3 || !find(chara, parts[2], found)) {
                _playing = false;
                return;
            }
            _file = found.file;
            start(found.motion, flags);
        }
        // 0x10031ed0, 0x10031f60: of the player
        // Its place changed, but the model does not know it. The original does everything again then.
        void placedOutside() { _placed = true; }
        // A step in which nothing can change was not made.
        void skipped() {
            _points = 0;
            _allPoints = std::exchange(_placed, false);
            eachPlayer([](MotionPlayer &c) { c.skipped(); });
        }
        // 0x1002cea0: the points that went through meshes in the last step
        int processedPoints() const { return processedPoints(_allPoints); }
        int processedPoints(bool all) const {
            int points = all ? 0 : _points;
            for(size_t i = 1; all && i < _nodes.size(); ++i) points += pointsOf(*_nodes[i]);
            eachPlayer([&](const MotionPlayer &c) { points += c.processedPoints(all); });
            return points;
        }
        void setAngle(double degrees) {
            if(!_turns) {
                _nodes[0]->own.angle = degrees;
                return;
            }
            _heading = wrapped(degrees);
            face(Chain);
        }
        double angle() const { return _turns ? _heading : _nodes[0]->own.angle; }
        bool turns() const { return _turns; }
        void stop() { _playing = false; }
        // 0x1005ab80: another character has no motion yet
        void changeChara(const std::string &name, int flags) {
            if(name == (flags & Stealth ? chara : _charaGiven)) return;
            chara = name;
            if(!(flags & Stealth)) _charaGiven = name;
            _motion.clear();
            _motionGiven.clear();
            _playing = false;
        }

        // ---- 0x1002dde0 without scopes
        void setVariable(const std::string &name, double value, int flags = 0) {
            const auto common = [&] {
                _variables[name] = value; // each player has its own; it reaches this motion and those inside of it
                spread(name, value, flags);
            };
            if(name.find_first_of("/:") == std::string::npos) return common();
            const Scope scope(name);
            if(scope.path.empty()) return common();
            Scoped &s = _scoped[scope.key];
            s = { scope.path, scope.name, value };
            for(const auto &n : _nodes) {
                if(!lies(*n, s.path)) continue;
                if(n->child) n->child->spread(s.name, value, flags);
                if(n->emitter) for(const auto &c : n->emitter->particles) c->spread(s.name, value, flags);
            }
        }
        // As a script names one: "variable" for the whole motion, or "layer/layer::variable" (or, as it was,
        // "layer/layer/variable") for the motion of that layer, 0x1002d6a0.
        double variableNamed(const std::string &name) const {
            const Scope scope(name);
            if(scope.path.empty()) return variable(name);
            const auto it = _scoped.find(scope.key);
            return it != _scoped.end() ? it->second.value : 0.0;
        }
        // 0x1002e8b0: what a motion finds when it starts, from itself outwards
        double variableHere(const std::string &name) const {
            for(const MotionPlayer *p = this;; p = p->_parent) {
                if(const auto it = p->_variables.find(name); it != p->_variables.end()) return it->second;
                if(!p->_parent) return 0.0;
                for(const auto &[key, s] : p->_parent->_scoped) {
                    if(s.name != name) continue;
                    for(const auto &n : p->_parent->_nodes) {
                        const bool here = n->child.get() == p ||
                            (n->emitter && std::any_of(n->emitter->particles.begin(), n->emitter->particles.end(), [p](const auto &c) { return c.get() == p; }));
                        if(here && p->_parent->lies(*n, s.path)) return s.value;
                    }
                }
            }
        }
        double variable(const std::string &name) const {
            const auto it = _variables.find(name);
            return it != _variables.end() ? it->second : 0.0;
        }

        // ---- 0x10047a20, 0x10047ae0
        void progress(double ms) { frameProgress(ms * 60.0 / 1000.0); }
        void frameProgress(double frames) {
            advance(frames);
            update();
        }

        // 0x1005caa0: to the end, or to the next mark that waits for a click
        void skipToSync() {
            if(!_playing || _loopTime >= 0.0) return;
            double to = _lastTime;
            for(size_t i = 0; i < _tags.size(); ++i) {
                const PsbValue t = _tags[i];
                if(static_cast<int>(t.number("type")) != 1) continue;
                const double at = t.number("time");
                if(at < _time || !truth(t["content"]["sync"])) continue;
                to = at;
                break;
            }
            _first = _init = true;
            _tick = motionMax(0.0, to);
            _time = motionMin(_lastTime, _tick);
        }

        // 0x10031070
        Node *find(const std::string &label) const {
            for(const auto &n : _nodes) {
                if(n.get() != _nodes[0].get() && n->label == label) return n.get();
            }
            return nullptr;
        }

        // Also in the motions of the layers.
        Node *findDeep(const std::string &label) const {
            if(Node *n = find(label)) return n;
            for(const auto &n : _nodes) {
                if(!n->child) continue;
                if(Node *m = n->child->findDeep(label)) return m;
            }
            return nullptr;
        }

        // The motions of the layers of type 3 and the particles.
        template <class F> void eachPlayer(F &&f) const {
            for(const auto &n : _nodes) {
                if(n->child) f(*n->child);
                if(n->emitter) {
                    for(const auto &c : n->emitter->particles) f(*c);
                }
            }
        }

        // 0x10041000
        static Area areaOf(const Node &n) {
            Area a;
            if(n.type != Shape || n.current().empty) return a;
            a.kind = n.shape;
            const double x = n.point[0], y = n.point[1];
            a.p[0] = { x, y };
            if(n.shape == 1) {
                a.radius = n.now.zoomX * 16.0 * 0.5;
            } else if(n.shape == 2) {
                const double w = n.now.zoomX * 16.0 * 0.5, h = n.now.zoomY * 16.0 * 0.5;
                a.p[0] = { x - w, y - h };
                a.p[1] = { x + w, y + h };
            } else if(n.shape == 3) {
                const MotionPoint o = n.matrix * MotionPoint{ n.current().ox, n.current().oy };
                const MotionPoint corner[4] = { { -8.0, -8.0 }, { 8.0, -8.0 }, { 8.0, 8.0 }, { -8.0, 8.0 } };
                for(size_t i = 0; i < 4; ++i) {
                    const MotionPoint q = n.matrix * corner[i];
                    a.p[i] = { x + (q.x - o.x), y + (q.y - o.y) };
                }
            }
            return a;
        }

        // 0x100458d0: the rectangle around all pictures in whole numbers; of a bent one around its grid or
        // the points of its patch. makeGrids() has to come first.
        // False if there are none.
        bool bounds(double (&box)[4]) const { return bounds(box, [](const MotionPoint &p) { return p; }); }
        // seen: from the model to where the player stands
        template <class F> bool bounds(double (&box)[4], const F &seen) const {
            box[0] = box[1] = 1e300;
            box[2] = box[3] = -1e300;
            const auto unite = [&box](double l, double t, double r, double b) {
                box[0] = std::fmin(box[0], l);
                box[1] = std::fmin(box[1], t);
                box[2] = std::fmax(box[2], r);
                box[3] = std::fmax(box[3], b);
            };
            const auto inner = [&](const MotionPlayer &c) {
                double b[4];
                if(c.bounds(b, seen)) unite(b[0], b[1], b[2], b[3]);
            };
            for(size_t i = 1; i < _nodes.size(); ++i) {
                const Node &n = *_nodes[i];
                if(n.emitter) {
                    for(const auto &c : n.emitter->particles) inner(*c);
                }
                if(n.current().empty) continue;
                if(n.child) inner(*n.child);
                if(!((0x441 >> n.type) & 1) || !n.now.visible || !n.picture.valid || n.picture.blank) continue;
                double l = 1e300, t = 1e300, r = -1e300, b = -1e300;
                const auto add = [&](const MotionPoint &q) {
                    const MotionPoint p = seen(q);
                    l = std::fmin(l, p.x);
                    t = std::fmin(t, p.y);
                    r = std::fmax(r, p.x);
                    b = std::fmax(b, p.y);
                };
                if(!n.mesh.empty()) std::for_each(n.mesh.begin(), n.mesh.end(), add);
                else if(!n.control.empty()) std::for_each(n.control.begin(), n.control.end(), add);
                else std::for_each(n.corner.begin(), n.corner.end(), add);
                unite(std::floor(l), std::floor(t), std::ceil(r), std::ceil(b));
            }
            return box[0] <= box[2] && box[1] <= box[3];
        }

        // Where the items of a layer lie in the list, first and behind the last.
        struct Range {
            const Node *node;
            size_t first, last;
        };
        static const Range *rangeOf(const std::vector<Range> &ranges, const Node *n) {
            const auto r = std::find_if(ranges.begin(), ranges.end(), [n](const Range &x) { return x.node == n; });
            return r != ranges.end() ? &*r : nullptr;
        }
        // 0x10048640: in the order of the priority list of the motion. The places of the items
        // of a layer go to ranges when they are wanted: masks are named by their layer. blanks: with the
        // empty pictures, which nobody draws, but the list of the script has them among the masks.
        void drawItems(std::vector<Item> &out,
                       std::vector<Range> *ranges = nullptr,
                       uint32_t around = 0xFF808080u, bool prior = false, bool blanks = false) const {
            const uint32_t passed = joinColors(around, _color);
            const size_t count = _nodes.size() - 1;
            for(size_t i = count; i-- > 0;) {
                const size_t index = i < _order.size() ? _order[i] + 1 : i + 1;
                if(index >= _nodes.size()) continue;
                const Node &n = *_nodes[index];
                if(!n.now.visible) continue;
                const size_t first = out.size();
                if(preview && (n.type == Motion || n.type == Particle)) continue;
                if(n.type == Motion) {
                    if(n.child) n.child->drawItems(out, ranges, (n.inheritMask & 0x200) ? passed : 0xFF808080u, prior || n.priorDraw, blanks);
                } else if(n.type == Particle) {
                    if(n.emitter) {
                        for(const auto &c : n.emitter->particles) c->drawItems(out, ranges, (n.inheritMask & 0x200) ? passed : 0xFF808080u, prior || n.priorDraw, blanks);
                    }
                } else if(((0x441 >> n.type) & 1) && n.picture.valid && (blanks || !n.picture.blank) && !n.hiddenByClip()) {
                    // a picture that darkens or multiplies keeps its own colour
                    const int blend = n.current().blend & 0xFF0F;
                    const uint32_t with = blend == 2 || blend == 3 || blend == 5 ? 0xFF808080u : passed;
                    Item item{ &n, &_file, n.color, prior || n.priorDraw };
                    for(uint32_t &c : item.color) c = joinColors(c, with);
                    out.push_back(item);
                } else {
                    continue;
                }
                if(ranges) ranges->push_back({ &n, first, out.size() });
            }
        }

        // The division of a bent picture as it is used, 0x100586d0 too: with the ratio of the player, 50 at most.
        uint32_t divisionOf(const Node &q) const {
            return std::min<uint32_t>(50, static_cast<uint32_t>(static_cast<int64_t>(static_cast<double>(static_cast<uint32_t>(q.meshDivision)) * _world->meshDivisionRatio)));
        }
        // The grids of all pictures, or only of those that show.
        void makeGrids(bool all = false) {
            for(size_t i = 1; i < _nodes.size(); ++i) {
                Node &n = *_nodes[i];
                if(!all && !n.now.visible) continue;
                if(n.child) n.child->makeGrids(all);
                else if(n.emitter) for(const auto &c : n.emitter->particles) c->makeGrids(all);
                else makeGrid(n), makeBent(n);
            }
        }

        // 0x100449f0: the first layer of type 5 that shows looks at another one, or stands itself
        // where it looks. offset moves the picture; view is the matrix of the script.
        struct View {
            const Node *eye = nullptr, *target = nullptr;
            MotionPoint offset;
        };
        // Where the whole motion stands, when the root layer does not tell it.
        struct Stage {
            MotionMatrix matrix;
            MotionPoint at;
            MotionPoint apply(const MotionPoint &p) const {
                const MotionPoint q = matrix * p;
                return { q.x + at.x, q.y + at.y };
            }
        } stage;
        bool cameraActive = false; // the camera also turns the motions with several directions
        double cameraFOV = 0.2;
        std::array<double, 3> cameraPosition{}, cameraTarget{};
        View camera(const MotionMatrix &view) const {
            View c;
            for(size_t i = 1; i < _nodes.size() && !c.eye; ++i) {
                if(_nodes[i]->type == Camera && _nodes[i]->now.visible) c.eye = _nodes[i].get();
            }
            if(!c.eye) return c;
            const std::string &name = c.eye->current().cameraTarget;
            if(!name.empty()) c.target = findDeep(name);
            const Node &at = c.target ? *c.target : *c.eye;
            const State &base = _nodes[0]->now;
            const MotionPoint d = stage.matrix * MotionPoint{ at.point[0] - base.x, (at.point[2] * zFactor + at.point[1]) - (base.z * zFactor + base.y) };
            c.offset = { motionRound(view.b * -d.y + -d.x * view.a), motionRound(view.c * -d.x + view.d * -d.y) };
            return c;
        }
        void lookThroughCamera() {
            if(!cameraActive) return;
            const View c = camera({});
            if(!c.eye) return;
            const auto place = [&](const Node &n) {
                const MotionPoint q = stage.apply({ n.point[0], n.point[1] });
                return std::array<double, 3>{ q.x, q.y, n.point[2] };
            };
            cameraFOV = c.eye->fov;
            cameraPosition = place(*c.eye);
            if(c.target) cameraTarget = place(*c.target);
            _cameraAngle = wrapped(90.0 - motionAtan2(cameraPosition[2] - cameraTarget[2], cameraPosition[0] - cameraTarget[0]) * 360.0 / 6.283185307179586);
        }
        bool hasCamera() const { // 0x100300c0
            return std::any_of(_nodes.begin() + 1, _nodes.end(), [](const auto &n) { return n->type == Camera; });
        }

        // Whether time alone changes something, without another value of a variable.
        bool clocked() const {
            if(_init || (_playing && !_parameter && _clocked)) return true;
            for(const auto &n : _nodes) {
                if(n->child && n->child->clocked()) return true;
                if(n->emitter && (n->now.visible || !n->emitter->particles.empty())) return true;
            }
            return false;
        }

        // 0x10038ae0
        void advance(double parentFrames) {
            _frames = speed * parentFrames;
            if(!_world->settling) {
                _points = 0;
                _allPoints = std::exchange(_placed, false);
            }
            _aligned = false; // _synced stays until releaseSync()
            if(_parameter) {
                const double at = _parameter->time;
                if(_init) {
                    _init = false;
                    _tick = _time = at;
                    initialise();
                } else if(at > _time) {
                    _tick = _time = at;
                    forward();
                } else if(_time > at) {
                    _tick = _time = at;
                    backward();
                } else {
                    parameterFrames();
                }
                return;
            }
            if(!_init && !_playing) {
                if(!_parameters.empty()) parameterFrames();
                return;
            }
            if(_synced || _aligned) return;
            if(_init) {
                _init = false;
                if(_frames < 0.0 && _tick == 0.0) _tick = _time = _lastTime;
                if(_catchUp) {
                    _catchUp = false;
                    if(_frames >= 0.0) {
                        const double keep = _time;
                        _time = 0.0;
                        initialise();
                        if(_synced || _aligned) return;
                        _time = keep;
                        forward();
                        if(_synced || _aligned) return;
                        step();
                        return;
                    }
                    if(_lastTime > _tick) {
                        const double keep = _time;
                        _time = _lastTime;
                        initialise();
                        if(_synced || _aligned) return;
                        _time = keep;
                        backward();
                        if(_synced || _aligned) return;
                        step();
                        return;
                    }
                }
                initialise();
                if(_synced || _aligned) return;
            }
            step();
        }

        // 0x1003e610
        void update() {
            runTracks();
            fly();
            for(auto &n : _nodes) {
                n->moved[0] = n->now.x;
                n->moved[1] = n->now.y;
                n->moved[2] = n->now.z;
            }
            Node &base = *_nodes[0];
            base.touched = base.changed() || zFactor != _usedZFactor;
            _usedZFactor = zFactor;
            base.timely = base.touched && (!_parent || _outerTimely);
            settled(base);
            base.now = base.own;
            if(!_parent || _isParticle) makeMatrix(base);
            for(size_t i = 1; i < _nodes.size(); ++i) place(*_nodes[i], base);
            for(auto &n : _nodes) {
                const double x = n->now.x, y = n->now.y, z = n->now.z;
                n->moved[0] = _first ? 0.0 : x - n->moved[0];
                n->moved[1] = _first ? 0.0 : y - n->moved[1];
                n->moved[2] = _first ? 0.0 : z - n->moved[2];
            }
            _kept = keepInside();
            for(size_t i = 1; i < _nodes.size(); ++i) {
                Node &n = *_nodes[i];
                const Node &p = *_nodes[static_cast<size_t>(n.parent)];
                n.rebent = n.touched || _kept || p.rebent || (n.parent == 0 && _outerRebent);
                if(!n.rebent) continue;
                makeMesh(n);
                _points += pointsOf(n);
            }
            findStencils();
            lookThroughCamera();
            for(size_t i = 1; i < _nodes.size(); ++i) findClip(*_nodes[i]);
            for(size_t i = 1; i < _nodes.size(); ++i) {
                if(_nodes[i]->type == Motion && !preview) runChild(*_nodes[i]);
            }
            for(size_t i = 1; i < _nodes.size(); ++i) {
                if(_nodes[i]->emitter && !preview && !_nodes[i]->edited) runParticles(*_nodes[i]);
            }
            for(auto &n : _nodes) n->fresh = n->touched = n->timely = false;
            for(auto &p : _parameters) p->flags = 0;
            _first = false; // _init waits while a sync holds the clock
            _updated = true;
        }

        static bool truth(const PsbValue &v) { return v.type() != PsbValue::Void && v.asDouble() != 0.0; }

    private:
        void reset() {
            _nodes.clear();
            _nodes.push_back(std::make_unique<Node>());
            _nodes[0]->type = -1;
            _nodes[0]->inheritMask = 0;
            if(!_parent) { // Motion.Player.defaultTransformOrder
                static constexpr int order[4] = { 0, 3, 2, 1 };
                std::copy(std::begin(order), std::end(order), std::begin(_nodes[0]->order));
            }
            ++_world->trees;
        }
        MotionPlayer &top() {
            MotionPlayer *p = this;
            while(p->_parent) p = p->_parent;
            return *p;
        }
        struct Scope {
            std::vector<std::string> path;
            std::string name, key;
            explicit Scope(const std::string &from) : name(from) {
                size_t at = from.rfind("::"), next = at + 2;
                if(at == std::string::npos) at = from.rfind('/'), next = at + 1;
                if(at == std::string::npos) return;
                path = MotionLibrary::split(from.substr(0, at), '/');
                name = from.substr(next);
                key = from.substr(0, at) + "::" + name;
            }
        };
        struct Scoped {
            std::vector<std::string> path;
            std::string name;
            double value = 0.0;
        };
        // 0x1002d980: the labels of the layer and of those above it end with the path
        bool lies(const Node &n, const std::vector<std::string> &path) const {
            if(n.type != Motion && n.type != Particle) return false;
            const Node *at = &n;
            for(size_t i = path.size(); i-- > 0; at = _nodes[static_cast<size_t>(at->parent)].get()) {
                if(at == _nodes[0].get() || at->label != path[i]) return false;
            }
            return true;
        }
        void spread(const std::string &name, double value, int flags) {
            for(auto &p : _parameters) {
                if(p->id == name) p->set(value, flags);
            }
            eachPlayer([&](MotionPlayer &c) { c.spread(name, value, flags); });
        }

        // ---- 0x1005c0d0, 0x10033bb0, 0x10034020
        void start(const PsbValue &def, int flags) {
            _loopTime = def.number("loopTime");
            _lastTime = def.number("lastTime");
            _tags = def["tag"];
            _tagIndex = 0;
            _parameters.clear();
            const PsbValue list = def["parameter"];
            for(size_t i = 0; i < list.size(); ++i) { // 0x1002cfc0
                const PsbValue v = list[i];
                auto p = std::make_unique<Parameter>();
                p->id = v.text("id");
                p->whole = truth(v["discretization"]);
                p->begin = v.number("rangeBegin");
                p->end = v.number("rangeEnd");
                p->division = v.number("division");
                p->set(variableHere(p->id), 0);
                p->flags = 0;
                _parameters.push_back(std::move(p));
            }
            _declaredParameters = _parameters.size();
            _parameter = parameterAt(def["parameterize"]);
            openTracks(def["variable"]);
            _playing = true;
            _synced = false;
            detach();
            _nodes.resize(1);
            ++_world->trees;
            _attached = true;
            _attachedPath = _path;
            if(_world->onMotion) _world->onMotion(true, _file, _path);
            addLayers(def["layer"], 0);
            findMasks();
            _priority = def["priority"];
            _orderIndex = -1;
            _clocked = _priority.size() > 2 || !_tracks.empty();
            for(size_t i = 1; i < _nodes.size() && !_clocked; ++i) {
                const Node &n = *_nodes[i];
                if(n.parameter) continue;
                _clocked = n.frameCount > 2;
                for(int k = 0; k < n.frameCount && !_clocked; ++k)
                    _clocked = static_cast<int>(n.frames[static_cast<size_t>(k)].number("type")) == 3;
            }
            _init = true;
            if((flags & Chain) == 0) {
                _tick = 0.0;
                _first = true;
                _time = motionMin(_lastTime, 0.0);
            }
        }
        Parameter *findParameter(const std::string &id) {
            for(auto &p : _parameters) {
                if(p->id == id) return p.get();
            }
            return nullptr;
        }
        Parameter *addParameter(const std::string &id, double begin, double end, double division) {
            if(Parameter *found = findParameter(id)) return found;
            auto p = std::make_unique<Parameter>();
            p->id = id;
            p->begin = begin;
            p->end = end;
            p->division = division;
            p->set(variableHere(id), 0);
            p->flags = 0;
            _parameters.push_back(std::move(p));
            return _parameters.back().get();
        }
        // 0x1002d440: nothing for null, and of all else the whole number that TJS makes of it. An index counts what the motion declares, not
        // what addCombinators() put behind that. (The original throws when it is too large.)
        Parameter *parameterAt(const PsbValue &v) const {
            if(v.type() == PsbValue::Void) return nullptr;
            const size_t i = static_cast<size_t>(v.asInt64());
            return i < _declaredParameters && i < _parameters.size() ? _parameters[i].get() : nullptr;
        }
#ifdef MOTION_NO_COMBINATORS // for comparisons: emoteplayer.dll does not know them
        void addCombinators(Node &, const PsbValue &) {}
#else
        void addCombinators(Node &n, const PsbValue &v) {
            const PsbValue list = v["combinatorList"];
            if(list.type() != PsbValue::List || list.size() == 0) return;
            std::vector<Combinator> tracks;
            tracks.reserve(list.size());
            for(size_t i = 0; i < list.size(); ++i) {
                const PsbValue c = list[i], var = c["variable"];
                if(c.type() != PsbValue::Dict || var.type() != PsbValue::Dict || integer(c, "meshType") != 1) return;
                Combinator track;
                track.key = var.text("key");
                track.begin = var.number("rangeBegin");
                track.end = var.number("rangeEnd");
                track.neutral = c["neutralIndex"].type() == PsbValue::Void ? -1 : integer(c, "neutralIndex");
                const int meshCount = integer(var, "meshCount");
                if(track.key.empty() || meshCount < 1 || meshCount > 64 || track.neutral < -1 || track.neutral >= meshCount ||
                   !(track.begin < track.end || track.end < track.begin))
                    return;
                const auto [bytes, size] = c["rawMeshList"].asResource();
                if(!bytes || size != static_cast<size_t>(meshCount) * 32 * sizeof(float)) return;
                track.frames.resize(static_cast<size_t>(meshCount));
                for(int f = 0; f < meshCount; ++f) {
                    MotionPatch &patch = track.frames[static_cast<size_t>(f)];
                    patch.resize(16);
                    for(int j = 0; j < 16; ++j) {
                        float x = 0.0f, y = 0.0f;
                        const size_t at = (static_cast<size_t>(f) * 32 + static_cast<size_t>(j) * 2) * sizeof(float);
                        std::memcpy(&x, bytes + at, sizeof(x));
                        std::memcpy(&y, bytes + at + sizeof(float), sizeof(y));
                        if(!std::isfinite(x) || !std::isfinite(y)) return;
                        patch[static_cast<size_t>(j)] = { x, y };
                    }
                }
                tracks.push_back(std::move(track));
            }
            // The terminal frame sits one past the parameter division (division
            // 60, lastTime 61 in the measured files). It only sets the time of
            // the keyframes; the meshes go by the value itself.
            const double division = _lastTime > 1.0 ? _lastTime - 1.0 : _lastTime > 0.0 ? _lastTime : 1.0;
            for(Combinator &track : tracks) track.parameter = addParameter(track.key, track.begin, track.end, division);
            n.combinators = std::move(tracks);
        }
#endif

        // 0x10034ce0
        void addLayers(const PsbValue &list, int parent) {
            for(size_t i = 0; i < list.size(); ++i) {
                const PsbValue v = list[i];
                auto n = std::make_unique<Node>();
                if(_world->takeNumber) {
                    for(int64_t &k : n->numbers) k = _world->takeNumber();
                }
                n->label = v.text("label");
                n->parent = parent;
                n->coordinate = integer(v, "coordinate");
                n->frames = v["frameList"];
                n->frameCount = static_cast<int>(n->frames.size());
                n->inheritMask = integer(v, "inheritMask");
                const PsbValue order = v["transformOrder"];
                for(int k = 0; k < 4 && order.type() == PsbValue::List; ++k) n->order[k] = static_cast<int>(order[k].asInt64());
                n->meshTransform = integer(v, "meshTransform");
                if(n->meshTransform) {
                    n->meshSyncChildMask = integer(v, "meshSyncChildMask");
                    n->meshDivision = integer(v, "meshDivision");
                    n->meshCombine = truth(v["meshCombine"]);
                    if(integer(v, "type") != Motion) addCombinators(*n, v["meshCombinator"]); // those have no mesh, see below
                }
                n->parameter = parameterAt(v["parameterize"]);
                if(!n->combinators.empty() && v["parameterize"].type() == PsbValue::Void)
                    n->parameter = n->combinators[0].parameter;
                n->groundCorrection = truth(v["groundCorrection"]);
                n->joins = truth(v["joinTarget"]);
                n->edited = v["emoteEdit"].type() != PsbValue::Void;
                n->priorDraw = n->edited && truth(v["emoteEdit"]["priorDraw"]);
                n->type = integer(v, "type");
                n->stencilType = integer(v, "stencilType");
                if(n->type == Stencil) n->maskNames = v["stencilCompositeMaskLayerList"];
                if(n->type == Picture) n->priority = integer(v, "objTriPriority");
                if(n->type == Shape) n->shape = integer(v, "shape");
                if(n->type == Anchor) n->anchorType = integer(v, "anchor");
                if(n->type == Motion) {
                    n->meshTransform = 0;
                    n->child = std::make_unique<MotionPlayer>(*_world, this);
                    Node &base = *n->child->_nodes[0];
                    base.coordinate = n->coordinate;
                    n->child->zFactor = zFactor;
                    n->child->independentInherit = truth(v["motionIndependentLayerInherit"]);
                    std::copy(std::begin(n->order), std::end(n->order), std::begin(base.order));
                }
                if(n->type == Particle) {
                    auto e = std::make_unique<Emitter>();
                    e->area = integer(v, "particle");
                    e->maxCount = integer(v, "particleMaxNum");
                    e->accelRatio = v.number("particleAccelRatio");
                    e->inheritAngle = truth(v["particleInheritAngle"]);
                    if(v["particleInheritOpacity"].type() != PsbValue::Void) e->inheritOpacity = integer(v, "particleInheritOpacity");
                    e->inheritVelocity = integer(v, "particleInheritVelocity");
                    e->flyDirection = integer(v, "particleFlyDirection");
                    e->applyZoomToVelocity = integer(v, "particleApplyZoomToVelocity");
                    e->deleteOutside = truth(v["particleDeleteOutsideScreen"]);
                    e->volume = truth(v["particleTriVolume"]);
                    const PsbValue motions = v["particleMotionList"];
                    for(size_t k = 0; k < motions.size(); ++k) e->motions.push_back(motions[k].asString());
                    n->emitter = std::move(e);
                }
                const int index = static_cast<int>(_nodes.size());
                _nodes.push_back(std::move(n));
                addLayers(v["children"], index);
            }
        }
        static int integer(const PsbValue &v, const char *key) {
            const PsbValue x = v[key];
            return x.type() == PsbValue::Void ? 0 : static_cast<int>(x.asInt64());
        }

        // ---- keyframes
        // 0x10035ce0
        static void head(Node &n, Key &k, int index) {
            k = Key();
            k.index = index;
            const PsbValue f = n.frames[static_cast<size_t>(index)];
            k.time = f.number("time");
            const int type = static_cast<int>(f.number("type"));
            if(type == 0) {
                k.empty = true;
                return;
            }
            k.tween = type == 3;
            k.content = f["content"];
            k.mask = integer(k.content, "mask");
        }

        // 0x10035f50
        static void body(const Node &n, Key &k) {
            k.read = true;
            if(k.empty) return;
            const PsbValue &c = k.content;
            k.color.fill(0xFF808080u);
            k.zoomX = k.zoomY = 1.0;
            k.opacity = 255;
            k.blend = 16;
            const int m = k.mask;
            if((1 << n.type) & 0x1849) k.src = sourceOf(n, c);
            if(m & 1) {
                k.ox = c.number("ox");
                k.oy = c.number("oy");
            }
            if(m & 2) {
                const PsbValue p = c["coord"];
                for(size_t i = 0; i < 3; ++i) k.coord[i] = p[i].asDouble();
            }
            if(m & 0x40020600) {
                if(m & 0x20000) k.blend = integer(c, "bm");
                if(m & 0x40000000) k.blendParam = c.number("bp");
                if(m & 0x200) {
                    const PsbValue p = c["color"];
                    if(p.type() == PsbValue::List)
                        for(size_t i = 0; i < 4; ++i) k.color[i] = static_cast<uint32_t>(p[i].asInt64());
                    else k.color.fill(static_cast<uint32_t>(p.asInt64()));
                } else if((k.blend & 0xF0) == 0) {
                    k.color.fill(0xFFFFFFFFu);
                }
                if(m & 0x400) k.opacity = static_cast<uint32_t>(integer(c, "opa"));
            }
            if(m & 0xC) {
                k.flipX = truth(c["fx"]);
                k.flipY = truth(c["fy"]);
            }
            if(m & 0x10) k.angle = c.number("angle");
            if(m & 0x60) {
                k.zoomX = c.number("zx");
                k.zoomY = c.number("zy");
            }
            if(m & 0x180) {
                k.slantX = c.number("sx");
                k.slantY = c.number("sy");
            }
            if(k.tween) {
                if(m & 0x4000000) k.quantize = integer(c, "ti");
                if(m & 0x800) k.coordCurve = curveOf(c["ccc"]);
                if(m & 0x8000) k.colorCurve = curveOf(c["occ"]);
                if(m & 0x1000) k.angleCurve = curveOf(c["acc"]);
                if(m & 0x2000) k.zoomCurve = curveOf(c["zcc"]);
                if(m & 0x4000) k.slantCurve = curveOf(c["scc"]);
                if(m & 0x10000) {
                    const PsbValue p = c["cp"];
                    k.path = {};
                    k.path.x = numbers(p["x"]);
                    k.path.y = numbers(p["y"]);
                    k.path.t = numbers(p["t"]);
                    const PsbValue parts = p["s"];
                    for(size_t i = 0; i < parts.size(); ++i) k.path.parts.push_back(curveOf(parts[i]));
                }
            }
            if(m & 0x20000000) {
                const PsbValue p = c["stc"];
                k.fade = true;
                k.fadeCurve = curveOf(p["wcc"]);
                k.fadeReversed = truth(p["wrv"]);
                k.fadeAt = p.number("wrt");
                k.fadeWidth = p.number("wsf");
            }
            if(m & 0x2000000) {
                const PsbValue mesh = c["mesh"];
                k.meshCurve = curveOf(mesh["cc"]);
                const PsbValue p = mesh["bp"];
                k.patch.reserve(16);
                for(size_t i = 0; i + 1 < p.size() && i < 32; i += 2) k.patch.push_back({ p[i].asDouble(), p[i + 1].asDouble() });
                if(!k.patch.empty()) k.patch.resize(16); // a damaged file may have fewer
            }
            if(m & 0x80000) {
                const PsbValue p = c["motion"];
                const int s = integer(p, "mask");
                if(s & 1) k.playFlags = integer(p, "flags");
                if(s & 2) k.direction = integer(p, "dt");
                if(s & 8) k.directionOffset = p.number("dofst");
                if(s & 4) k.directionTween = truth(p["docmpl"]);
                if(s & 0x10) k.directionTarget = p.text("dtgt");
                k.timeOffset = p.number("timeOffset");
            }
            if(m & 0x100000) {
                const PsbValue p = c["prt"];
                const int s = integer(p, "mask");
                if(s & 1) k.trigger = integer(p, "trigger");
                static constexpr const char *names[9] = { "fmin", "fmax", "vmin", "vmax", "amin", "amax", "zmin", "zmax", "range" };
                for(size_t i = 0; i < 9; ++i) {
                    if(s & (2 << (i / 2))) k.emission[i] = p.number(names[i]);
                }
            }
            if(m & 0x200000) {
                k.fov = c["camera"].number("fov");
                k.cameraTarget = c["camera"].text("target");
            }
        }
        static std::vector<double> numbers(const PsbValue &v) {
            std::vector<double> all;
            for(size_t i = 0; i < v.size(); ++i) all.push_back(v[i].asDouble());
            return all;
        }
        static MotionCurve curveOf(const PsbValue &v) {
            if(v.type() != PsbValue::Dict) return {};
            return { numbers(v["x"]), numbers(v["y"]), numbers(v["p"]) };
        }
        static std::string sourceOf(const Node &n, const PsbValue &c) {
            const std::string src = c.text("src");
#ifdef MOTION_KRKR_ONLY // for comparisons: emoteplayer.dll knows "src" alone, and finds nothing in a file that keeps the name in "icon"
            const PsbValue icon;
#else
            const PsbValue icon = c["icon"];
#endif
            if(icon.type() == PsbValue::Void || src.find('/') != std::string::npos) return src;
            const std::string name = icon.asString();
            if(n.type == Motion) return "motion/" + src + "/" + name;
            if(src == "blank" || src == "shape") return src + "/" + name;
            return "src/" + src + "/" + name;
        }
        void takeKeys(Node &n) const {
            for(Key &k : n.key) {
                if(!k.read) body(n, k);
            }
            n.fresh = true;
            if((1 << n.type) & 0x1801) { // 0x1002cc90
                n.picture = _world->library->findPicture(_file, n.current().src);
                if(_world->onSource) _world->onSource(_file, n.current().src, n.picture);
            }
        }
        double timeOf(const Node &n) const { return n.parameter ? n.parameter->time : _time; }

        // 0x10038f00: the keyframes at a time, from nothing
        void openKeys(Node &n) {
            const double at = timeOf(n);
            int index = 0;
            for(int i = 0; i < n.frameCount; ++i) {
                const double t = n.frames[static_cast<size_t>(i)].number("time");
                if(t == at) {
                    index = i;
                    break;
                }
                if(t > at) {
                    index = i - 1;
                    break;
                }
            }
            if(index < 0 || index > n.frameCount - 2) index = std::max(0, n.frameCount - 2); // before the first one: -1 without a sign is the largest number
            head(n, n.key[0], index);
            if(index + 1 < n.frameCount) head(n, n.key[1], index + 1);
            else {
                n.key[1] = Key();
                n.key[1].empty = true;
                n.key[1].time = n.key[0].time + 1.0;
            }
            n.active = 0;
            takeKeys(n);
            if(n.key[0].time == at) act(n); // 0x10038f00: only a keyframe that is reached exactly
        }
        void act(const Node &n) {
            const Key &k = n.current();
            if(k.mask & 0x40000) _events.push_back({ false, true, n.label, k.content.text("act") });
        }
        bool nextKey(Node &n, double at) {
            if(n.key[n.active].index >= n.frameCount - 2 || !(at >= n.key[n.active ^ 1].time)) return false; // no number: stay
            n.active ^= 1;
            head(n, n.key[n.active ^ 1], n.key[n.active].index + 1);
            return true;
        }
        bool lastKey(Node &n, double at) {
            if(!(n.key[n.active].time > at) || n.key[n.active].index <= 0) return false;
            n.active ^= 1;
            head(n, n.key[n.active], n.key[n.active ^ 1].index - 1);
            return true;
        }
        // 0x1003aa30: layers that a variable drives go both ways, without actions
        void followParameter(Node &n) {
            const double at = timeOf(n);
            bool changed = false;
            while(nextKey(n, at)) changed = true;
            while(lastKey(n, at)) changed = true;
            if(changed) takeKeys(n);
        }
        // The part of 0x1003ad00 (forward) and 0x1003bc30 (backward) for the other layers
        void moveKeys(bool ahead) {
            for(size_t i = 1; i < _nodes.size(); ++i) {
                Node &n = *_nodes[i];
                if(n.parameter) {
                    followParameter(n);
                    continue;
                }
                bool changed = false;
                while(ahead ? nextKey(n, _time) : lastKey(n, _time)) {
                    changed = true;
                    act(n);
                }
                if(changed) takeKeys(n);
            }
        }
        void initialise() { // 0x10039750
            marks(true);
            for(Track &t : _tracks) t.open(_time);
            for(size_t i = 1; i < _nodes.size(); ++i) openKeys(*_nodes[i]);
            takeKept();
        }
        void forward() { // 0x1003ad00
            marks(false);
            for(Track &t : _tracks) t.ahead(_time);
            moveKeys(true);
        }
        void backward() { // 0x1003bc30
            tagsBack();
            while(_orderIndex > 0 && _time < _priority[static_cast<size_t>(_orderIndex)].number("time")) takeOrder(_orderIndex - 1);
            for(Track &t : _tracks) t.back(_time);
            moveKeys(false);
        }
        void parameterFrames() { // 0x1003ac90
            for(size_t i = 1; i < _nodes.size(); ++i) {
                if(_nodes[i]->parameter) followParameter(*_nodes[i]);
            }
        }
        void marks(bool fromStart) {
            tags(fromStart);
            if(fromStart || _orderIndex < 0) takeOrder(0);
            while(_orderIndex < static_cast<int>(_priority.size()) - 2 &&
                  _time >= _priority[static_cast<size_t>(_orderIndex) + 1].number("time"))
                takeOrder(_orderIndex + 1);
        }
        // ---- A variable that the motion itself moves ("variable" of its definition, 0x10032980)
        struct Track {
            struct Key { // 0x100332d0, 0x100333f0
                int index = 0;
                double time = 0.0, value = 0.0;
                unsigned interval = 0; // the time goes on in steps of this
                bool empty = true, tween = false;
                MotionCurve easing;
            };
            std::string label;
            PsbValue frames;
            int count = 0;
            Key key[2];
            int active = 0;

            void take(Key &k, int index) const {
                k = Key();
                k.index = index;
                if(index < 0 || index >= count) return;
                const PsbValue f = frames[static_cast<size_t>(index)];
                k.time = f.number("time");
                const int type = static_cast<int>(f.number("type"));
                if(type == 0) return;
                k.empty = false;
                k.tween = type == 3;
                const PsbValue c = f["content"];
                k.interval = static_cast<unsigned>(static_cast<int>(c.number("interval")));
                k.value = c.number("value");
                k.easing = curveOf(c["easing"]);
            }
            void open(double at) {
                int index = 0;
                for(int i = 0; i < count; ++i) {
                    const double t = frames[static_cast<size_t>(i)].number("time");
                    if(t == at) index = i;
                    else if(at < t) index = i - 1;
                    else continue;
                    break;
                }
                if(index < 0 || index > count - 2) index = std::max(0, count - 2); // as for the layers
                active = 0;
                take(key[0], index);
                take(key[1], index + 1);
            }
            void ahead(double at) {
                while(key[active].index < count - 2 && at >= key[active ^ 1].time) {
                    active ^= 1;
                    take(key[active ^ 1], key[active].index + 1);
                }
            }
            void back(double at) {
                while(at < key[active].time && key[active].index > 0) {
                    active ^= 1;
                    take(key[active], key[active ^ 1].index - 1);
                }
            }
            // 0x1003ccd0
            double valueAt(double at) const {
                const Key &k = key[active], &to = key[active ^ 1];
                if(!k.tween || to.empty || k.value == to.value) return k.value;
                double passed = at - k.time;
                if(k.interval) passed = static_cast<double>(static_cast<unsigned>(static_cast<int>(passed / k.interval) * static_cast<int>(k.interval)));
                double share = passed / (to.time - k.time);
                if(!k.easing.empty()) share = k.easing.bezier(share);
                return (1.0 - share) * k.value + to.value * share;
            }
        };
        void openTracks(const PsbValue &list) {
            _tracks.clear();
            for(size_t i = 0; i < list.size(); ++i) {
                const PsbValue v = list[i];
                Track t;
                const std::string scope = v.text("scope");
                t.label = scope.empty() ? v.text("label") : scope + "::" + v.text("label");
                t.frames = v["frameList"];
                t.count = static_cast<int>(t.frames.size());
                _tracks.push_back(std::move(t));
            }
        }
        void runTracks() {
            // Moves what follows the variable, and nobody outside has set it. The layers of this motion follow in the next step only.
            bool moved = false;
            for(const Track &t : _tracks) {
                if(t.key[t.active].empty) continue;
                const double value = t.valueAt(_time);
                moved = moved || variableNamed(t.label) != value;
                setVariable(t.label, value);
            }
            if(std::exchange(_tracksMoved, moved) || moved) ++_world->timely;
        }

        // ---- PlayFlagJoin: the next motion begins with what its layers of the same name show now (0x1005c430)
        struct Kept {
            int type = 0;
            Key key; // as if this were a keyframe
            std::unique_ptr<MotionPlayer> child;
            std::vector<std::unique_ptr<MotionPlayer>> particles;
        };
        std::string pathOf(const Node &n) const { // 0x1002f880
            std::string path;
            for(const Node *at = &n;; at = _nodes[static_cast<size_t>(at->parent)].get()) {
                path += "/" + at->label;
                if(at->parent == 0) return path;
            }
        }
        void keepForNext() {
            if(_init) return;
            _kept4Layers.clear();
            _keptValues.clear();
            runTracks();
            for(const Track &t : _tracks) {
                if(!t.key[t.active].empty) _keptValues[t.label] = t.valueAt(_time);
            }
            for(size_t i = 1; i < _nodes.size(); ++i) {
                Node &n = *_nodes[i];
                static constexpr int kinds = 1 << Picture | 1 << Motion | 1 << 2 | 1 << 8 | 1 << 7 | 1 << Particle; // 0x1005c430
                if(!n.joins || !((1 << n.type) & kinds)) continue;
                Kept k;
                k.type = n.type;
                k.key = n.current();
                if(!k.key.empty) {
                    n.fresh = true;
                    const State before = n.now;
                    interpolate(n, true);
                    const State &s = n.now;
                    k.key.color = n.color;
                    k.key.coord[0] = s.x, k.key.coord[1] = s.y, k.key.coord[2] = s.z;
                    k.key.opacity = s.opacity;
                    k.key.flipX = s.flipX, k.key.flipY = s.flipY;
                    k.key.angle = s.angle, k.key.zoomX = s.zoomX, k.key.zoomY = s.zoomY, k.key.slantX = s.slantX, k.key.slantY = s.slantY;
                    if(n.emitter) k.key.emission = n.emitter->value;
                    n.now = before;
                }
                if(n.meshTransform == 1) k.key.patch = n.patch;
                k.child = std::move(n.child);
                if(n.emitter) k.particles = std::move(n.emitter->particles);
                _kept4Layers[pathOf(n)] = std::move(k);
            }
        }
        // 0x1005c710, 0x1002a650
        void takeKept() {
            for(Track &t : _tracks) {
                Track::Key &k = t.key[t.active];
                const auto it = _keptValues.find(t.label);
                if(!k.empty && it != _keptValues.end()) k.value = it->second;
            }
            for(size_t i = 1; i < _nodes.size() && !_kept4Layers.empty(); ++i) {
                Node &n = *_nodes[i];
                const auto it = _kept4Layers.find(pathOf(n));
                if(it == _kept4Layers.end() || !n.joins || it->second.type != n.type) continue;
                Kept &from = it->second;
                Key &k = n.key[n.active];
                if(n.meshTransform == 1) k.patch = from.key.patch;
                if(n.type == Motion) n.child = std::move(from.child);
                if(n.emitter) n.emitter->particles = std::move(from.particles);
                if(!k.empty && !from.key.empty) { // but the picture is that of the new motion
                    if(n.emitter) k.emission = from.key.emission;
                    k.mask = from.key.mask;
                    k.blend = from.key.blend;
                    k.blendParam = from.key.blendParam;
                    k.ox = from.key.ox, k.oy = from.key.oy;
                    k.color = from.key.color;
                    std::copy(std::begin(from.key.coord), std::end(from.key.coord), std::begin(k.coord));
                    k.opacity = from.key.opacity;
                    k.flipX = from.key.flipX, k.flipY = from.key.flipY;
                    k.angle = from.key.angle, k.zoomX = from.key.zoomX, k.zoomY = from.key.zoomY, k.slantX = from.key.slantX, k.slantY = from.key.slantY;
                }
                _kept4Layers.erase(it);
            }
            _kept4Layers.clear();
            _keptValues.clear();
        }

        // The tags of the motion: 0x10039750 at the start, 0x1003ad00 going on, 0x1003bc30 back.
        // "align" and "sync" hold the clock at their time, and what comes later is seen there.
        void tags(bool fromStart) {
            const int count = static_cast<int>(_tags.size());
            const auto timeOf = [&](int i) { return _tags[static_cast<size_t>(i)].number("time"); };
            if(count == 0) return;
            if(!fromStart) {
                while(_tagIndex >= 0 && _tagIndex < count - 2 && _time >= timeOf(_tagIndex + 1)) {
                    ++_tagIndex;
                    takeTag(_tagIndex, timeOf(_tagIndex));
                }
                return;
            }
            for(int i = 0; i < count; ++i) {
                const double at = timeOf(i);
                if(at == _time) _tagIndex = i;
                if(_time < at) _tagIndex = i - 1;
                if(at == _time || _time < at) break;
            }
            // the comparison of the original is one of unsigned numbers
            if(static_cast<unsigned>(_tagIndex) > static_cast<unsigned>(count - 2)) _tagIndex = count - 2;
            if(_tagIndex < 0) return;
            const double at = static_cast<double>(static_cast<int>(timeOf(_tagIndex)));
            if(at == _time) takeTag(_tagIndex, at);
        }
        // Before the first tag the original goes on with index -1, -2, ..., which TJS takes from
        // the end of the list, and fails when that is used up. Here the list is left alone then.
        void tagsBack() {
            const int count = static_cast<int>(_tags.size());
            if(count == 0) return;
            const auto place = [&] { return _tagIndex < 0 ? _tagIndex + count : _tagIndex; };
            while(_tagIndex > -count && _time < _tags[static_cast<size_t>(place())].number("time")) {
                --_tagIndex;
                takeTag(place(), _tags[static_cast<size_t>(place())].number("time"));
            }
        }
        void takeTag(int index, double at) {
            const PsbValue tag = _tags[static_cast<size_t>(index)];
            if(static_cast<int>(tag.number("type")) != 1) return;
            const PsbValue content = tag["content"];
            if(syncActive && truth(content["align"])) {
                _tick = _time = at;
                _aligned = true;
            }
            if(syncActive && truth(content["sync"])) {
                _tick = _time = at;
                _synced = true;
                _events.push_back({ true, false, {}, {} });
            }
            const std::string action = content.text("action");
            if(!action.empty()) _events.push_back({ false, false, {}, action });
        }
        void takeOrder(int index) {
            _orderIndex = index;
            ++_world->changes;
            ++_world->timely;
            const PsbValue list = _priority[static_cast<size_t>(index)]["content"];
            _order.clear();
            for(size_t i = 0; i < list.size(); ++i) _order.push_back(static_cast<size_t>(list[i].asInt64()));
        }

        // 0x10033bb0: a stencil names the layers whose pictures are its shape
        void findMasks() {
            for(size_t i = 1; i < _nodes.size(); ++i) {
                Node &n = *_nodes[i];
                if(n.type != Stencil && n.stencilType != 0) { // a picture cuts what lies below it by its own shape
                    n.masks.push_back(&n);
                    continue;
                }
                if(n.type != Stencil || !(n.stencilType & 4)) continue;
                for(size_t k = 0; k < n.maskNames.size(); ++k) {
                    const Node *m = find(n.maskNames[k].asString());
                    if(m && (m->type == Picture || m->type == Motion)) n.masks.push_back(m);
                }
            }
        }

        // 0x1003f210
        void findStencils() {
            for(size_t i = 1; i < _nodes.size(); ++i) {
                Node &n = *_nodes[i];
                const Node &p = *_nodes[static_cast<size_t>(n.parent)];
                n.stencil = p.clips ? &p : p.stencil;
                n.clips = !n.current().empty && n.stencilType != 0 && n.now.visible &&
                    !(n.fade && (n.fadeOffset - 1.0 > -0.00000011920928955078125 || n.closed())) &&
                    !(((1 << n.type) & 0x1801) && !n.picture.valid);
            }
        }

        void step() {
            if(!_first) {
                _tick = _frames + _tick;
                _time = motionMin(_lastTime, _tick);
            }
            const bool first = _first;
            if(_frames < 0.0) {
                if(_tick < 0.0 || _loopTime > _tick) {
                    if(_loopTime >= 0.0) {
                        _time = _loopTime;
                        backward();
                        if(_synced || _aligned) return;
                        _time = _lastTime;
                        initialise();
                        if(_synced || _aligned) return;
                        while(_loopTime > _tick) _tick = _tick - _loopTime + _lastTime;
                        _time = _tick;
                        backward();
                        return;
                    }
                    _tick = _time = 0.0;
                    _playing = false;
                }
                if(!first) backward();
                return;
            }
            if(_tick < _lastTime) {
                if(!first) forward();
                return;
            }
            _time = _lastTime;
            if(_loopTime < 0.0) {
                _playing = false;
                if(!first) forward();
                return;
            }
            forward();
            if(_synced || _aligned) return;
            _time = _loopTime;
            initialise();
            if(_synced || _aligned) return;
            if(_lastTime > _loopTime) {
                while(_tick >= _lastTime) _tick = _tick - _lastTime + _loopTime;
            }
            _time = _tick;
            forward();
        }

        // ---- meshCombinator: packed absolute + delta mesh tracks
        static double combinatorU(const Combinator &track) {
            if(!track.parameter) return 0.0;
            return std::fmin(1.0, std::fmax(0.0, (track.parameter->given - track.begin) / (track.end - track.begin))); // 0 for what is not a number
        }
        static bool combinatorsChanged(const Node &n) {
            for(const Combinator &track : n.combinators) {
                if(combinatorU(track) != track.lastU) return true;
            }
            return false;
        }
        // In place of the mesh of the keyframe, which is null on these layers: the first track, and what the others add to it.
        static void applyCombinators(Node &n) {
            if(n.combinators.empty() || n.meshTransform != 1) return;
            n.patch.resize(16);
            for(size_t i = 0; i < n.combinators.size(); ++i) {
                Combinator &track = n.combinators[i];
                track.lastU = combinatorU(track);
                const double at = track.lastU * static_cast<double>(track.frames.size() - 1);
                const size_t lo = static_cast<size_t>(at), hi = std::min(lo + 1, track.frames.size() - 1);
                const double share = at - static_cast<double>(lo);
                for(size_t j = 0; j < 16; ++j) {
                    const MotionPoint &a = track.frames[lo][j], &b = track.frames[hi][j];
                    const MotionPoint p = share == 0.0 ? a : MotionPoint{ a.x * (1.0 - share) + b.x * share, a.y * (1.0 - share) + b.y * share };
                    if(i == 0) n.patch[j] = p;
                    else n.patch[j].x += p.x, n.patch[j].y += p.y;
                }
            }
        }

        // ---- between two keyframes, 0x1003ceb0
        static double mix(double from, double to, double share) {
            return from == to ? from : (1.0 - share) * from + share * to;
        }
        // Is there anything new? force: something above it, or a script.
        bool interpolate(Node &n, bool force) const {
            const Key &k = n.key[n.active], &to = n.key[n.active ^ 1];
            force = force || n.fresh || combinatorsChanged(n);
            if(k.empty) {
                if(force) applyCombinators(n);
                return force;
            }
            State &s = n.now;
            double share = 0.0;
            if(k.tween && !to.empty) {
                double t = timeOf(n) - k.time;
                if(k.quantize) t = static_cast<double>(static_cast<uint32_t>(k.quantize * motionInt(t / k.quantize)));
                share = t / (to.time - k.time);
                const double before = n.share;
                if(std::fabs(share) < 0.0000001192092895507812) force = force || std::fabs(before - share) >= 0.0000001192092895507812;
                else force = force || !(std::fabs(before - share) < 0.0000000000000002220446049250313);
                if(!force) {
                    if(std::fabs(share) < 0.0000001192092895507812) n.share = share;
                    return false;
                }
                n.share = share;
            }
            if(!force) return false;
            s.flipX = k.flipX;
            s.flipY = k.flipY;
            s.angle = k.angle;
            s.zoomX = k.zoomX;
            s.zoomY = k.zoomY;
            s.slantX = k.slantX;
            s.slantY = k.slantY;
            s.x = k.coord[0];
            s.y = k.coord[1];
            s.z = k.coord[2];
            s.opacity = k.opacity;
            n.color = k.color;
            if(n.meshTransform == 1) n.patch = k.patch;
            if(n.emitter) {
                const bool mixes = k.tween && !to.empty;
                for(size_t i = 0; i < 9; ++i)
                    n.emitter->value[i] = mixes ? mix(k.emission[i], to.emission[i], share) : k.emission[i];
            }
            n.fov = k.fov;
            if(n.type == Stencil) {
                n.fade = k.fade;
                if(k.fade) {
                    n.fadeReversed = k.fadeReversed;
                    double at = k.fadeAt, width = k.fadeWidth;
                    if(k.tween && !to.empty && std::fabs(share) >= 0.0000001192092895507812) {
                        const double by = k.fadeCurve.empty() ? share : k.fadeCurve.bezier(share);
                        at = mix(at, to.fadeAt, by);
                        width = mix(width, to.fadeWidth, by);
                    }
                    n.fadeScale = 1024.0 / (width * 1023.0 + 1.0);
                    n.fadeOffset = 1.0 - (n.fadeScale + 1.0) * at;
                }
            }
            if(!k.tween || to.empty || std::fabs(share) < 0.0000001192092895507812) {
                applyCombinators(n);
                return true;
            }
            const auto along = [share](const MotionCurve &curve) { return curve.empty() ? share : curve.bezier(share); };
            n.fov = mix(k.fov, to.fov, share);
            s.angle = turn(k.angle, to.angle, along(k.angleCurve));
            const double zoom = along(k.zoomCurve), slant = along(k.slantCurve), color = along(k.colorCurve);
            s.zoomX = mix(k.zoomX, to.zoomX, zoom);
            s.zoomY = mix(k.zoomY, to.zoomY, zoom);
            s.slantX = mix(k.slantX, to.slantX, slant);
            s.slantY = mix(k.slantY, to.slantY, slant);
            travel(s, n.coordinate, k, to, along(k.coordCurve));
            for(size_t i = 0; i < 4; ++i) n.color[i] = mixColor(k.color[i], to.color[i], color);
            const double opacity = mix(k.opacity, to.opacity, share);
            s.opacity = static_cast<uint32_t>(static_cast<int64_t>(motionRound(opacity))); // below 0 it wraps, on ARM too
            if(n.meshTransform == 1 && !(k.patch.empty() && to.patch.empty())) { // 0x100249a0
                const auto &flat = motionFlatPatch();
                const double share = along(k.meshCurve);
                n.patch.resize(16);
                for(size_t i = 0; i < 16; ++i) {
                    const MotionPoint a = k.patch.empty() ? flat[i] : k.patch[i], b = to.patch.empty() ? flat[i] : to.patch[i];
                    n.patch[i] = { a.x * (1.0 - share) + b.x * share, a.y * (1.0 - share) + b.y * share };
                }
            }
            applyCombinators(n);
            return true;
        }
        void settled(Node &n) {
            if(n.touched) ++_world->changes;
            if(n.touched && n.timely) ++_world->timely;
            n.used = n.own;
            n.poked = false;
        }
        // 0x100245c0: straight, or along a path that lies between the two places
        static void travel(State &s, int coordinate, const Key &k, const Key &to, double share) {
            if(k.coord[0] == to.coord[0] && k.coord[1] == to.coord[1] && k.coord[2] == to.coord[2]) return;
            if(k.path.empty()) {
                s.x = mix(k.coord[0], to.coord[0], share);
                s.y = mix(k.coord[1], to.coord[1], share);
                s.z = mix(k.coord[2], to.coord[2], share);
                return;
            }
            const size_t second = coordinate ? 2 : 1, third = coordinate ? 1 : 2;
            const MotionPoint p = k.path.at(share);
            const double dx = to.coord[0] - k.coord[0], dy = to.coord[second] - k.coord[second];
            s.x = dx * p.x + k.coord[0] - dy * p.y;
            (coordinate ? s.z : s.y) = dy * p.x + k.coord[second] + dx * p.y;
            (coordinate ? s.y : s.z) = mix(k.coord[third], to.coord[third], share);
        }
        // 0x100243e0: each of the four bytes, with a share in 256 steps
        static uint32_t mixColor(uint32_t from, uint32_t to, double share) {
            if(from == to) return from;
            const auto b = static_cast<uint32_t>(motionInt(share * 256.0)), a = 0x100u - b;
            const uint32_t high = ((from >> 8) & 0xFF00FFu) * a + ((to >> 8) & 0xFF00FFu) * b;
            const uint32_t low = ((from & 0xFF00FFu) * a + (to & 0xFF00FFu) * b) >> 8;
            return (high & 0xFF00FF00u) | (low & 0xFF00FFu);
        }
        // the short way round
        static double turn(double from, double to, double share) {
            double r = from;
            if(from != to) {
                if(to <= from) {
                    if(from - to > 180.0) to = to + 360.0;
                } else if(to - from > 180.0) {
                    to = to - 360.0;
                }
                if(from != to) r = (1.0 - share) * from + share * to;
                if(r < 0.0) r = r + 360.0;
                else if(r >= 360.0) r = r - 360.0;
            }
            return r;
        }

        // 0x1003c9b0
        static void makeMatrix(Node &n) {
            MotionMatrix m;
            const State &s = n.now;
            for(int step : n.order) {
                if(step == 0) {
                    if(s.flipX) m.a = -m.a, m.b = -m.b;
                    if(s.flipY) m.c = -m.c, m.d = -m.d;
                } else if(step == 1) {
                    if(s.angle == 0.0) continue;
                    const double r = s.angle * 6.283185307179586 / 360.0, si = motionSin(r), co = motionCos(r);
                    m = { m.a * co - m.c * si, m.b * co - m.d * si, m.a * si + m.c * co, m.b * si + m.d * co };
                } else if(step == 2) {
                    m = { m.a * s.zoomX, m.b * s.zoomX, m.c * s.zoomY, m.d * s.zoomY };
                } else if(step == 3) {
                    if(s.slantX == 0.0 && s.slantY == 0.0) continue;
                    m = { s.slantX * m.c + m.a, s.slantX * m.d + m.b, m.a * s.slantY + m.c, m.b * s.slantY + m.d };
                }
            }
            n.matrix = m;
        }

        void place(Node &n, const Node &base) {
            const Node *p = _nodes[static_cast<size_t>(n.parent)].get();
            while(p->inheritMask & 0x400000) p = _nodes[static_cast<size_t>(p->parent)].get();
            const bool force = _kept || n.groundCorrection || p->touched || _nodes[static_cast<size_t>(n.parent)]->touched || n.changed();
            const double before = n.share;
            const bool byScript = _kept || n.groundCorrection || n.changed();
            if(!interpolate(n, force)) return;
            n.touched = true;
            n.timely = byScript || p->timely || _nodes[static_cast<size_t>(n.parent)]->timely ||
                (!n.parameter && !_parameter && (n.fresh || n.share != before));
            settled(n);
            State &s = n.now;
            n.outerMask = p->outerMask;
            if(n.current().empty) {
                s = p->now;
                s.visible = false;
                s.branchVisible = s.branchVisible && n.own.branchVisible;
                n.matrix = p->matrix;
                return;
            }
            s.branchVisible = n.own.branchVisible && p->now.branchVisible && !_nodes[static_cast<size_t>(n.parent)]->closed();
            s.visible = n.own.visible && s.branchVisible;
            s.flipX ^= n.own.flipX;
            s.flipY ^= n.own.flipY;
            s.angle = n.own.angle + s.angle;
            s.zoomX = n.own.zoomX * s.zoomX;
            s.zoomY = n.own.zoomY * s.zoomY;
            s.slantX = n.own.slantX + s.slantX;
            s.slantY = n.own.slantY + s.slantY;
            s.opacity = s.opacity * n.own.opacity / 0xFFu;
            s.x = n.own.x + s.x;
            s.y = n.own.y + s.y;
            s.z = n.own.z + s.z;
            if(p->meshTransform) followMesh(*p, n);
            if(p->coordinate) {
                const double z = s.z * p->matrix.d + s.x * p->matrix.c;
                s.x = p->now.x + (s.z * p->matrix.b + s.x * p->matrix.a);
                s.y = p->now.y + s.y;
                s.z = p->now.z + z;
            } else {
                const double y = s.x * p->matrix.c + s.y * p->matrix.d;
                s.x = p->now.x + (s.x * p->matrix.a + s.y * p->matrix.b);
                s.y = p->now.y + y;
                s.z = p->now.z + s.z;
            }
            if(n.groundCorrection && _world->ground) _world->ground({ p->now.x, p->now.y, p->now.z }, s.x, s.y, s.z); // 0x1003e220
            if((n.inheritMask & 0x400) || !independentInherit)
                s.opacity = s.opacity * ((n.inheritMask & 0x400) ? p->now.opacity : base.now.opacity) / 0xFFu;

            const int in = n.inheritMask;
            n.outerMask &= in;
            if((in & 0x1FC) == 0x1FC) {
                makeMatrix(n);
                n.matrix = n.matrix.in(p->matrix);
                inherit(s, p->now, in);
                return;
            }
            inherit(s, p->now, in);
            if(independentInherit) return makeMatrix(n);
            State &r = s;
            const State &b = base.now;
            if(in & 4) r.flipX ^= b.flipX;
            if(in & 8) r.flipY ^= b.flipY;
            if(in & 0x10) r.angle -= b.angle;
            if(in & 0x20) r.zoomX /= b.zoomX;
            if(in & 0x40) r.zoomY /= b.zoomY;
            if(in & 0x80) r.slantX -= b.slantX;
            if(in & 0x100) r.slantY -= b.slantY;
            makeMatrix(n);
            inherit(s, b, in); // the original puts it back by calculating, which is not always the same number
            n.matrix = n.matrix.in(base.matrix);
        }
        static void inherit(State &s, const State &p, int in) {
            if(in & 4) s.flipX ^= p.flipX;
            if(in & 8) s.flipY ^= p.flipY;
            if(in & 0x10) s.angle = p.angle + s.angle;
            if(in & 0x20) s.zoomX = p.zoomX * s.zoomX;
            if(in & 0x40) s.zoomY = p.zoomY * s.zoomY;
            if(in & 0x80) s.slantX = p.slantX + s.slantX;
            if(in & 0x100) s.slantY = p.slantY + s.slantY;
        }

        // 0x1003ddd0: a layer lies on the bent picture of its parent, and turns (2) and grows (4) with it.
        static void followMesh(const Node &p, Node &n) {
            if(p.patch.empty() || !p.now.visible || !p.picture.valid || !(p.meshSyncChildMask & 1) || p.meshTransform != 1) return;
            const double ox = p.current().ox + p.picture.originX, oy = p.current().oy + p.picture.originY;
            double &second = p.coordinate ? n.now.z : n.now.y;
            const double u = (ox + n.now.x) / p.picture.width, v = (oy + second) / p.picture.height;
            const MotionPoint at = motionBezier(p.patch, { u, v });
            n.now.x = p.picture.width * at.x - ox;
            second = p.picture.height * at.y - oy;
            const bool turn = (p.meshSyncChildMask & 2) && (n.inheritMask & 0x10), grow = (p.meshSyncChildMask & 4) && (n.inheritMask & 0x60);
            if(!turn && !grow) return;
            constexpr double e = 0.0001;
            const MotionPoint l = motionBezier(p.patch, { u - e, v }), r = motionBezier(p.patch, { u + e, v });
            const MotionPoint t = motionBezier(p.patch, { u, v - e }), b = motionBezier(p.patch, { u, v + e });
            if(turn) n.now.angle += (motionAtan2(-(b.x - t.x), b.y - t.y) + motionAtan2(r.y - l.y, r.x - l.x)) * 0.5 * 360.0 / 6.283185307179586;
            if(!grow) return;
            const double dx = r.x - l.x, dy = r.y - l.y;
            const double area = std::fabs((t.y - l.y) * dx - (t.x - l.x) * dy) * 0.5 + std::fabs((b.y - l.y) * dx - (b.x - l.x) * dy) * 0.5;
            const double by = std::sqrt(area + area) / 0.0002;
            if(n.inheritMask & 0x20) n.now.zoomX *= by;
            if(n.inheritMask & 0x40) n.now.zoomY *= by;
        }

        // 0x10040a60
        bool keepInside() {
            const double none = 3.402823466385289e38;
            struct Axis {
                double lo, hi, at = 0.0;
                bool hasLo = false, hasHi = false, hasAt = false;
                double move() const { return hasAt ? at : hasHi ? hi : hasLo ? lo : 0.0; }
            } axis[3] = { { none, -none }, { none, -none }, { none, -none } };
            for(size_t i = 1; i < _nodes.size(); ++i) {
                const Node &n = *_nodes[i];
                if(n.type != Anchor || n.current().empty) continue;
                const Node *to = n.current().mask & 0x800000 ? find(n.current().content["anchor"].text("target")) : nullptr;
                if(!to) to = _nodes[0].get();
                int kind = n.anchorType;
                if(n.now.flipX) kind = kind == 0 ? 2 : kind == 2 ? 3 : kind;
                if(n.now.flipY) kind = kind == 3 ? 5 : kind == 5 ? 3 : kind;
                if(kind < 0 || kind > 8) continue;
                const double own[3] = { n.now.x, n.now.y, n.now.z }, other[3] = { to->now.x, to->now.y, to->now.z };
                Axis &a = axis[kind / 3];
                const double by = other[kind / 3] - own[kind / 3];
                if(kind % 3 == 0 && by < 0.0) a.hasLo = true, a.lo = std::fmin(a.lo, by);
                if(kind % 3 == 1) a.hasAt = true, a.at = by;
                if(kind % 3 == 2 && by > 0.0) a.hasHi = true, a.hi = std::fmax(a.hi, by);
            }
            const double x = axis[0].move(), y = axis[1].move(), z = axis[2].move();
            if(x == 0.0 && y == 0.0 && z == 0.0) return false;
            for(size_t i = 1; i < _nodes.size(); ++i) {
                _nodes[i]->now.x += x;
                _nodes[i]->now.y += y;
                _nodes[i]->now.z += z;
            }
            return true;
        }

        static MotionPoint bend(const Node &by, const MotionPoint &p) {
            return motionBezier(by.control, by.toPatch * MotionPoint{ p.x + by.patchOffset.x, p.y + by.patchOffset.y });
        }

        // 0x1003f330
        void makeMesh(Node &n) const {
            const Node &p = *_nodes[static_cast<size_t>(n.parent)];
            const Key &k = n.current();
            const State &s = n.now;
            n.meshParent = p.givesMesh || p.takesNoMesh ? &p : p.meshParent;
            n.takesNoMesh = n.meshParent && !(n.inheritMask & 0x2000000);
            n.givesMesh = !k.empty && n.meshTransform && !n.patch.empty() && n.picture.valid && (n.meshSyncChildMask & 8);
            if(n.type == Shape || n.type == Camera) {
                MotionPoint at{ s.x, s.y };
                for(const Node *m = n.meshParent; m; m = m->meshParent) {
                    if(m->givesMesh) at = bend(*m, at);
                }
                n.point[0] = at.x;
                n.point[1] = at.y;
                n.point[2] = s.z;
            }
            n.control.clear();
            n.mesh.clear();
            n.bent.clear();
            n.divX = n.divY = 0;
            if(k.empty || !((0x1C41 >> n.type) & 1) || !n.picture.valid) return;

            static const MotionPatch none;
            const MotionPatch *used = n.meshCombine ? &none : &n.patch;
            if(n.meshCombine && n.givesMesh) {
                MotionPatch &patch = _world->joinedPatch;
                patch = n.patch;
                used = &patch;
                const auto &flat = motionFlatPatch();
                for(const Node *q = &p;; q = _nodes[static_cast<size_t>(q->parent)].get()) {
                    if(q->givesMesh) {
                        if(q == n.meshParent) n.meshParent = q->meshParent;
                        for(size_t i = 0; i < 16; ++i) {
                            patch[i].x += q->patch[i].x - flat[i].x;
                            patch[i].y += q->patch[i].y - flat[i].y;
                        }
                    }
                    if(!q->meshCombine) break;
                }
            }
            const MotionPatch &patch = *used;
            const double w = n.picture.width, h = n.picture.height;
            const MotionPoint centre{ s.x, zFactor * s.z + s.y };
            const MotionPoint o = n.matrix * MotionPoint{ n.picture.originX + k.ox, n.picture.originY + k.oy };
            const MotionPoint to{ centre.x - o.x, centre.y - o.y };
            if(n.meshTransform == 1 && !patch.empty()) {
                const MotionMatrix m{ n.matrix.a * w, n.matrix.b * h, n.matrix.c * w, n.matrix.d * h };
                if(n.givesMesh) {
                    const double det = m.d * m.a - m.c * m.b;
                    n.toPatch = { m.d / det, -(m.b / det), -(m.c / det), m.a / det };
                    n.patchOffset = { -to.x, -to.y };
                }
                for(const MotionPoint &q : patch) {
                    const MotionPoint r = m * q;
                    n.control.push_back({ r.x + to.x, r.y + to.y });
                }
            }
            if(!((0x1441 >> n.type) & 1) || (n.picture.blank && !n.edited)) return; // as for pointsOf()
            const MotionPoint box[4] = { { 0.0, 0.0 }, { w, 0.0 }, { w, h }, { 0.0, h } };
            for(size_t i = 0; i < 4; ++i) {
                const MotionPoint r = n.matrix * box[i];
                n.corner[i] = { r.x + to.x, r.y + to.y };
            }
        }

        // 0x10044d60. Only two corners are turned, as in the original.
        void findClip(Node &n) const {
            const Node &p = *_nodes[static_cast<size_t>(n.parent)];
            n.clipped = p.clipped;
            std::copy(std::begin(p.clip), std::end(p.clip), std::begin(n.clip));
            if(n.type != Clip || !n.now.visible) return;
            const MotionPoint o = n.matrix * MotionPoint{ n.current().ox, n.current().oy };
            const MotionPoint a = n.matrix * MotionPoint{ -16.0, -16.0 }, b = n.matrix * MotionPoint{ 16.0, 16.0 };
            // in the order of the original, the depth last; as there a NaN gives way to the second one
            const MotionPoint u{ (b.x - o.x) + n.now.x, (b.y - o.y) + n.now.y }, v{ (a.x - o.x) + n.now.x, (a.y - o.y) + n.now.y };
            const double depth = zFactor * n.now.z;
            n.clip[0] = motionMin(u.x, v.x);
            n.clip[1] = motionMin(u.y, v.y) + depth;
            n.clip[2] = motionMax(u.x, v.x);
            n.clip[3] = motionMax(u.y, v.y) + depth;
            if(p.clipped) {
                for(int i = 0; i < 2; ++i) n.clip[i] = motionMax(n.clip[i], p.clip[i]);
                for(int i = 2; i < 4; ++i) n.clip[i] = motionMin(n.clip[i], p.clip[i]);
            }
            n.clipped = true;
        }

        // Into how many parts the grid of a picture goes.
        bool divide(const Node &n, int &divX, int &divY) const {
            const double w = n.picture.width, h = n.picture.height;
            const uint32_t iw = static_cast<uint32_t>(w), ih = static_cast<uint32_t>(h);
            const auto division = [&](const Node &q) { return divisionOf(q); };
            uint32_t count;
            if(n.meshTransform == 1) {
                count = division(n);
            } else {
                const Node *a = n.meshParent;
                while(a && !a->givesMesh) a = a->meshParent;
                if(!a) return false;
                const uint32_t all = static_cast<uint32_t>(a->picture.height + a->picture.width);
                count = all ? std::min<uint32_t>(50, static_cast<uint32_t>(h + w) * division(*a) / all) : 50;
            }
            const uint32_t nx = iw + ih ? count * iw / (iw + ih) : 0;
            divX = static_cast<int>(nx) + 1;
            divY = static_cast<int>(count - nx) + 1;
            return true;
        }
        // What the original counts of a layer in 0x1003f330 (+0x31c): a point for each mesh it is put through.
        int pointsOf(const Node &n) const {
            int points = 0;
            const Node *m = n.meshParent;
            if(n.type == Shape || n.type == Camera) {
                for(; m; m = m->meshParent) points += m->givesMesh;
                return points;
            }
            if(n.current().empty || !((0x1441 >> n.type) & 1) || !n.picture.valid || (n.picture.blank && !n.edited)) return 0;
            int divX = 0, divY = 0;
            if((!m && n.meshTransform != 1) || !divide(n, divX, divY)) return 0;
            const int grid = (divX + 1) * (divY + 1);
            if(!m) return grid;
            for(bool with = !n.takesNoMesh; m; m = m->meshParent) {
                if(m->givesMesh) points += with ? grid + 1 : 1;
                with = with && !m->takesNoMesh;
            }
            return points;
        }

        void makeBent(Node &n) const {
            if(!n.mesh.empty() || !n.bent.empty() || n.meshTransform != 1 || n.control.empty() || n.current().empty || !n.picture.valid) return;
            if(!divide(n, n.bentX, n.bentY)) return;
            static thread_local std::vector<MotionBezierParts> across;
            across.clear();
            for(int i = 0; i <= n.bentX; ++i) across.emplace_back(static_cast<float>(i) / static_cast<float>(n.bentX));
            n.bent.resize(static_cast<size_t>(n.bentX + 1) * static_cast<size_t>(n.bentY + 1));
            MotionPoint *to = n.bent.data();
            for(int j = 0; j <= n.bentY; ++j) {
                const MotionBezierParts down(static_cast<float>(j) / static_cast<float>(n.bentY));
                for(int i = 0; i <= n.bentX; ++i) *to++ = motionBezier(n.control, across[static_cast<size_t>(i)], down);
            }
        }
        // The rest of 0x1003f330: the picture as a grid that follows the meshes. The original
        // makes it in every step; only drawing needs it.
        void makeGrid(Node &n) const {
            const State &s = n.now;
            if(n.current().empty || !((0x1441 >> n.type) & 1) || !n.picture.valid || (n.picture.blank && !n.edited) || !n.meshParent) return;
            if(!n.mesh.empty()) return;
            const double w = n.picture.width, h = n.picture.height;
            MotionPoint centre{ s.x, zFactor * s.z + s.y };
            if(!divide(n, n.divX, n.divY)) return;
            const bool own = n.meshTransform == 1 && !n.control.empty();
            const MotionPoint unit[4] = { { 0.0, 0.0 }, { 1.0, 0.0 }, { 1.0, 1.0 }, { 0.0, 1.0 } };
            const MotionPoint *q = own ? unit : n.corner.data();
            n.mesh.resize(static_cast<size_t>(n.divX + 1) * static_cast<size_t>(n.divY + 1));
            MotionPoint *to = n.mesh.data();
            for(int j = 0; j <= n.divY; ++j) { // 0x10025160
                const double v = static_cast<float>(j) / static_cast<float>(n.divY); // in 32 bits, as the original has it
                const MotionPoint l{ q[0].x * (1.0 - v) + q[3].x * v, q[0].y * (1.0 - v) + q[3].y * v };
                const MotionPoint r{ q[1].x * (1.0 - v) + q[2].x * v, q[1].y * (1.0 - v) + q[2].y * v };
                for(int i = 0; i <= n.divX; ++i) {
                    const double u = static_cast<float>(i) / static_cast<float>(n.divX);
                    MotionPoint at{ l.x * (1.0 - u) + r.x * u, l.y * (1.0 - u) + r.y * u };
                    if(own) at = motionBezier(n.control, at);
                    *to++ = at;
                }
            }
            const Node *m = n.meshParent;
            if(!n.takesNoMesh) {
                while(m) {
                    if(m->givesMesh) {
                        for(MotionPoint &at : n.mesh) at = bend(*m, at);
                        centre = bend(*m, centre);
                    }
                    const bool last = m->takesNoMesh;
                    m = m->meshParent;
                    if(last) break;
                }
            }
            const MotionPoint before = centre;
            for(; m; m = m->meshParent) {
                if(m->givesMesh) centre = bend(*m, centre);
            }
            if(centre.x == before.x && centre.y == before.y) return;
            for(MotionPoint &at : n.mesh) {
                at.x += centre.x - before.x;
                at.y += centre.y - before.y;
            }
        }

        // 0x10041350
        void runChild(Node &n) {
            MotionPlayer &c = *n.child;
            const Key &k = n.current();
            const int flags = n.parameter ? n.parameter->flags : _parameter ? _parameter->flags : 0;
            Node &base = *c._nodes[0];
            if(k.empty || k.src.empty()) {
                c._playing = false;
                c._parameter = nullptr; // but its variables stay in the list of the player until another motion starts
                c.detach();
                if(c._nodes.size() > 1) ++_world->trees;
                c._nodes.resize(1);
                // Both names (+0x164, +0x168): else the same motion counts as given already when the layer shows it again.
                c._motion.clear();
                c._motionGiven.clear();
                return;
            }
            const bool never = !c._updated; // 0x91
            // Its own clock goes on, but where it is and where it looks stays.
            const auto run = [&] {
                base.meshParent = n.takesNoMesh ? &n : n.meshParent;
                base.clipped = n.clipped;
                std::copy(std::begin(n.clip), std::end(n.clip), std::begin(base.clip));
                base.stencil = n.stencil;
                base.outerMask = k.direction == 1 ? n.outerMask : n.outerMask & ~0x10; // the angle only comes with a direction
                c._outerRebent = n.rebent;
                c._outerTimely = n.timely;
                c.advance(_frames);
                c.update();
                passEvents(c);
            };
            if(!n.touched && !flags) return run();
            const double at = n.parameter ? n.parameter->time : _time, tick = n.parameter ? n.parameter->time : _tick;
            if(n.fresh || (flags & (Force | AsCan))) {
                n.fresh = true;
                const auto parts = MotionLibrary::split(k.src, '/');
                if(parts.size() >= 3) {
                    c.setChara(parts[1]);
                    if(c._file.empty()) c._file = _file;
                    c.play(parts[2], flags | k.playFlags);
                }
                if(c._playing && c._first) {
                    double t = tick - k.time + k.timeOffset;
                    if(!n.parameter && _frames < 0.0 && c._loopTime >= 0.0) {
                        while(t >= c._lastTime) t = t - c._lastTime + c._loopTime;
                    }
                    t = motionMax(0.0, t);
                    c._first = c._init = true;
                    c._tick = t;
                    c._time = motionMin(c._lastTime, t);
                    if(!_first) c._catchUp = true;
                }
            }
            bool turned = false;
            double angle = 0.0;
            if(k.direction) {
                double offset = k.directionOffset;
                const Key &to = n.key[n.active ^ 1];
                const bool moves = k.tween && !to.empty;
                const double share = moves ? (at - k.time) / (to.time - k.time) : 0.0;
                if(k.directionTween && moves && to.direction)
                    offset = turn(k.directionOffset, to.directionOffset, k.angleCurve.empty() ? share : k.angleCurve.bezier(share));
                const auto along = [&](double dx, double dy, double dz) {
                    if(n.coordinate > 1) return;
                    angle = wrapped(motionAtan2(n.coordinate ? dz : dy, dx) * 360.0 / 6.283185307179586 + offset);
                    turned = true;
                };
                if(k.direction == 1) {
                    angle = n.now.angle + offset;
                    turned = true;
                } else if(k.direction == 2 && !never) { // the way since the last step
                    along(n.moved[0], n.moved[1], n.moved[2]);
                } else if(k.direction == 2 || k.direction == 3) { // the way to the next keyframe
                    if(moves) {
                        double from = share, next = share + 9.999999747378752e-05;
                        if(next >= 1.0) from = 0.9999000000025262, next = 1.0;
                        State p[2];
                        for(int i = 0; i < 2; ++i) {
                            p[i].x = k.coord[0], p[i].y = k.coord[1], p[i].z = k.coord[2];
                            const double t = i ? next : from;
                            travel(p[i], n.coordinate, k, to, k.coordCurve.empty() ? t : k.coordCurve.bezier(t));
                        }
                        along(p[1].x - p[0].x, p[1].y - p[0].y, p[1].z - p[0].z);
                    }
                } else if(k.direction == 4) { // to another layer
                    if(const Node *aim = findDeep(k.directionTarget))
                        along(aim->now.x - n.now.x, aim->now.y - n.now.y, aim->now.z - n.now.z);
                }
            }
            double x = n.now.x, y = n.now.y, z = n.now.z;
            if(k.ox != 0.0 || k.oy != 0.0) {
                const MotionPoint o = n.matrix * MotionPoint{ -k.ox, -k.oy };
                x = x + o.x;
                (n.coordinate ? z : y) += o.y;
            }
            // Each group only when one of it is another number: 0.0 does not take the place of -0.0.
            if(base.own.x != x || base.own.y != y || base.own.z != z) base.own.x = x, base.own.y = y, base.own.z = z;
            base.own.flipX = n.now.flipX;
            base.own.flipY = n.now.flipY;
            if(base.own.zoomX != n.now.zoomX || base.own.zoomY != n.now.zoomY) base.own.zoomX = n.now.zoomX, base.own.zoomY = n.now.zoomY;
            if(base.own.slantX != n.now.slantX || base.own.slantY != n.now.slantY) base.own.slantX = n.now.slantX, base.own.slantY = n.now.slantY;
            base.own.opacity = n.now.opacity;
            base.own.branchVisible = n.now.visible;
            base.poked = true; // always (0x10042038): the matrix may be another one while all of these are the same
            c._color = n.color[0];
            c._cameraAngle = _cameraAngle;
            if(c._turns) c.face(Chain);
            if(turned) c.setAngle(angle);
            base.matrix = n.matrix;
            if(turned && angle != n.now.angle && !c._turns) {
                double r = ((angle - n.now.angle) * 3.141592653589793 + (angle - n.now.angle) * 3.141592653589793) / 360.0;
                if(n.now.flipX != n.now.flipY) r = -r;
                const double si = motionSin(r), co = motionCos(r);
                const MotionMatrix &m = n.matrix;
                base.matrix = { m.a * co + m.b * si, m.a * -si + m.b * co, m.c * co + m.d * si, m.c * -si + m.d * co };
            }
            run();
        }
        void passEvents(MotionPlayer &c) { // 0x10032620
            auto inner = c.takeEvents(); // before those that are there already
            _events.insert(_events.begin(), std::make_move_iterator(inner.begin()), std::make_move_iterator(inner.end()));
        }

        // ---- particles
        // 0x10030ba0
        double random(double from, double to) const { return from == to ? from : _world->random() * (to - from) + from; }
        static double wrapped(double degrees) {
            while(degrees < 0.0) degrees += 360.0;
            while(degrees >= 360.0) degrees -= 360.0;
            return degrees;
        }

        // The start of 0x1003e610: what a particle has flown since the last step
        void fly() {
            State &own = _nodes[0]->own;
            own.x += _frames * _velocity[0];
            own.y += _frames * _velocity[1];
            own.z += _frames * _velocity[2];
            if(_accelRatio != 1.0) {
                const double by = std::pow(_accelRatio, _frames / 60.0);
                for(double &v : _velocity) v *= by;
            }
        }

        // 0x100425c0. The random numbers are asked for in the order of the original.
        void runParticles(Node &n) {
            Emitter &e = *n.emitter;
            const Key &k = n.current();
            auto &all = e.particles;
            if(e.inheritVelocity == 2) carryParticles(n);
            if(e.inheritOpacity == 2) {
                for(auto &c : all) c->_nodes[0]->own.opacity = n.now.opacity;
            }

            int births = 0;
            if(!n.now.visible) {
                e.running = false;
            } else if(k.trigger != 0 || e.value[Emitter::FrequencyMin] != 0.0) {
                const auto pause = [&] {
                    return random(60.0 / e.value[Emitter::FrequencyMin], 60.0 / e.value[Emitter::FrequencyMax]);
                };
                if(!e.running) {
                    e.running = true;
                    if(k.trigger == 0) e.wait = pause();
                }
                if(k.trigger == 0) {
                    e.wait -= _frames;
                    while(e.wait <= 0.0) {
                        ++births;
                        const double next = pause();
                        if(!(next > 0.0)) break; // the original would never come back
                        e.wait += next;
                    }
                    if(e.value[Emitter::FrequencyMin] > 0.0) e.wait = motionMin(e.wait, 60.0 / e.value[Emitter::FrequencyMin]);
                } else if(k.trigger == 1 && n.fresh) {
                    births = static_cast<int>(random(e.value[Emitter::FrequencyMin], e.value[Emitter::FrequencyMax]));
                }
            }
            if(!e.motions.empty()) {
                for(; births > 0; --births) bear(n);
            }

            const size_t before = all.size();
            all.erase(std::remove_if(all.begin(), all.end(), [](const auto &c) { return !c->_playing; }), all.end());
            if(e.deleteOutside && _world->viewKnown) removeOutside(all);
            if(all.size() != before) {
                ++_world->trees;
                ++_world->changes;
                ++_world->timely;
            }

            for(auto &c : all) {
                Node &base = *c->_nodes[0];
                base.meshParent = n.takesNoMesh ? &n : n.meshParent;
                base.clipped = n.clipped;
                std::copy(std::begin(n.clip), std::end(n.clip), std::begin(base.clip));
                base.stencil = n.stencil;
                c->_cameraAngle = _cameraAngle;
                if(c->_turns) c->face(Chain);
                c->advance(_frames);
                c->update();
                passEvents(*c);
            }
        }

        // The particles move, and with inheritAngle also turn, with their layer.
        static void carryParticles(Node &n) {
            Emitter &e = *n.emitter;
            const MotionMatrix &m = n.matrix, last = e.lastMatrix;
            const bool same = m.a == last.a && m.b == last.b && m.c == last.c && m.d == last.d;
            if(n.current().empty || !e.inheritAngle || same) {
                for(auto &c : e.particles) {
                    State &own = c->_nodes[0]->own;
                    own.x += n.moved[0];
                    own.y += n.moved[1];
                    own.z += n.moved[2];
                }
                return;
            }
            const double det = last.a * last.d - last.b * last.c;
            const MotionMatrix turn = MotionMatrix{ last.d / det, -(last.b / det), -(last.c / det), last.a / det }.in(m);
            e.lastMatrix = m;
            double by = n.now.angle - e.lastAngle;
            e.lastAngle = n.now.angle;
            if(n.now.flipX != n.now.flipY) by = -by;
            const double from[3] = { n.now.x - n.moved[0], n.now.y - n.moved[1], n.now.z - n.moved[2] };
            for(auto &c : e.particles) {
                State &own = c->_nodes[0]->own;
                c->setAngle(wrapped(c->angle() + by));
                double &second = n.coordinate ? own.z : own.y;
                const MotionPoint at = turn * MotionPoint{ own.x - from[0], second - from[n.coordinate ? 2 : 1] };
                own.x = n.now.x + at.x;
                second = (n.coordinate ? n.now.z : n.now.y) + at.y;
                (n.coordinate ? own.y : own.z) += n.moved[n.coordinate ? 1 : 2];
                double &speed = c->_velocity[n.coordinate ? 2 : 1];
                const MotionPoint v = turn * MotionPoint{ c->_velocity[0], speed };
                c->_velocity[0] = v.x;
                speed = v.y;
            }
        }

        static uint64_t nextSerial() {
            static std::atomic<uint64_t> last{ 0 };
            return ++last;
        }

        // One more particle.
        void bear(Node &n) {
            constexpr double kTurn = 6.283185307179586;
            Emitter &e = *n.emitter;
            const Key &k = n.current();
            const size_t index = std::min(e.motions.size() - 1, static_cast<size_t>(_world->random() * static_cast<double>(e.motions.size())));
            const auto name = MotionLibrary::split(e.motions[index], '/');
            auto c = std::make_unique<MotionPlayer>(*_world, this);
            c->_isParticle = true;
            c->zFactor = zFactor;
            c->_file = _file;
            if(name.size() > 1) c->setChara(name[1]);
            if(name.size() > 2) c->play(name[2], 0);
            State &own = c->_nodes[0]->own;
            if(e.inheritOpacity != 0) own.opacity = n.now.opacity;

            // where it starts, seen from the layer
            double x = 0.0, y = 0.0, z = 0.0;
            if(e.area == 1 && !e.volume) {
                const double at = random(0.0, kTurn);
                const double r = static_cast<double>(std::sqrt(static_cast<float>(random(0.0, 1.0))) * 16.0f);
                x = motionCos(at) * r;
                y = motionSin(at) * r;
            } else if(e.area == 1) {
                const double at = random(0.0, kTurn), up = random(0.0, kTurn);
                const double r = static_cast<double>(std::pow(static_cast<float>(random(0.0, 1.0)), 0.33333334f) * 16.0f);
                x = motionCos(at) * r * motionCos(up);
                y = motionSin(at) * r * motionCos(up);
                z = motionSin(up) * r;
            } else if(e.area == 2) {
                x = random(-16.0, 16.0);
                y = random(-16.0, 16.0);
                if(e.volume) z = random(-16.0, 16.0);
            }
            const MotionPoint from = n.matrix * MotionPoint{ x - k.ox, y - k.oy };
            if(z != 0.0) z *= static_cast<double>(std::sqrt(static_cast<float>(n.matrix.d * n.matrix.a - n.matrix.c * n.matrix.b)));

            // where it flies: along the layer, 1: away from its middle, 2: to its middle
            double speed = random(e.value[Emitter::SpeedMin], e.value[Emitter::SpeedMax]);
            double way = (e.flyDirection == 1 || e.flyDirection == 2 ? motionAtan2(from.y, from.x) : motionAtan2(n.matrix.c, n.matrix.a)) * 360.0 / kTurn;
            if(e.flyDirection == 2) {
                way += 180.0;
                // so fast that it is there when its motion ends
                const double seconds = c->_lastTime / 60.0;
                const double length = static_cast<double>(std::sqrt(static_cast<float>(from.x * from.x + from.y * from.y + z * z)));
                speed = (e.accelRatio == 1.0 ? length / seconds
                                             : std::log(e.accelRatio) * length / (std::pow(e.accelRatio, seconds) - 1.0)) / 60.0;
            }
            way = (way + random(-e.value[Emitter::Range], e.value[Emitter::Range])) * kTurn / 360.0;
            double flat = 1.0, up = 0.0;
            if((e.flyDirection == 1 || e.flyDirection == 2) && (from.x != 0.0 || from.y != 0.0) && z != 0.0) {
                const double level = std::sqrt(from.x * from.x + from.y * from.y);
                const double length = static_cast<double>(std::sqrt(static_cast<float>(level * level + z * z)));
                flat = level / length;
                up = e.flyDirection == 2 ? -(z / length) : z / length;
            }
            const double second = motionSin(way) * speed * flat, third = up * speed;
            own.x = n.now.x + from.x;
            c->_velocity[0] = motionCos(way) * speed * flat;
            if(n.coordinate) {
                own.y = n.now.y + z;
                own.z = n.now.z + from.y;
                c->_velocity[1] = third;
                c->_velocity[2] = second;
            } else {
                own.y = n.now.y + from.y;
                own.z = n.now.z + z;
                c->_velocity[1] = second;
                c->_velocity[2] = third;
            }

            own.flipX = n.now.flipX;
            own.flipY = n.now.flipY;
            double angle = random(e.value[Emitter::AngleMin], e.value[Emitter::AngleMax]);
            if(n.now.flipX != n.now.flipY) angle = -angle;
            if(e.inheritAngle) angle += (n.now.flipX ? way + 3.141592653589793 : way) * 360.0 / kTurn;
            c->setAngle(wrapped(angle)); // a motion with several directions does not turn, it takes another one
            const double zoom = random(e.value[Emitter::ZoomMin], e.value[Emitter::ZoomMax]);
            own.zoomX = _nodes[0]->now.zoomX * zoom;
            own.zoomY = _nodes[0]->now.zoomY * zoom;
            if(e.flyDirection != 2 && (e.applyZoomToVelocity == 1 || e.applyZoomToVelocity == 2)) {
                for(double &v : c->_velocity) v = e.applyZoomToVelocity == 1 ? v * zoom : v / zoom;
            }
            if(e.inheritVelocity == 1 && _frames != 0.0) {
                for(int i = 0; i < 3; ++i) c->_velocity[i] += n.moved[i] / _frames;
            }
            c->_accelRatio = e.accelRatio;

            c->_color = n.color[0];
            e.particles.push_back(std::move(c));
            ++_world->changes;
            ++_world->timely;
            if(e.particles.size() > static_cast<size_t>(std::max(0, e.maxCount))) e.particles.erase(e.particles.begin());
            ++_world->trees;
        }

        // Particles that were on the screen and have left it, with a border of 5 percent.
        void removeOutside(std::vector<std::unique_ptr<MotionPlayer>> &all) const {
            const double *v = _world->view;
            const double w = (v[2] - v[0]) * 0.05000000074505806, h = (v[3] - v[1]) * 0.05000000074505806;
            const auto meets = [](const double (&b)[4], double l, double t, double r, double d) {
                return l < b[2] && b[0] < r && t < b[3] && b[1] < d;
            };
            all.erase(std::remove_if(all.begin(), all.end(), [&](const auto &c) {
                double box[4];
                c->makeGrids();
                if(!c->bounds(box)) return false;
                if(!c->_seen) {
                    c->_seen = meets(box, v[0], v[1], v[2], v[3]);
                    return false;
                }
                return !meets(box, v[0] - w, v[1] - h, v[2] + w, v[3] + h);
            }), all.end());
        }

        std::map<std::string, Scoped> _scoped;
        std::unique_ptr<World> _ownWorld;
        World *_world;
        MotionPlayer *_parent = nullptr;
        std::vector<std::unique_ptr<Node>> _nodes; // the first one is the player itself
        std::vector<std::unique_ptr<Parameter>> _parameters;
        size_t _declaredParameters = 0; // the first ones of them; those of meshCombinator follow
        Parameter *_parameter = nullptr; // drives the whole motion instead of the clock
        PsbValue _tags, _priority;
        int _tagIndex = 0;
        std::vector<Event> _events;
        std::vector<size_t> _order; // the layers from the uppermost to the lowest
        int _orderIndex = -1;
        bool _clocked = false; // a layer has keyframes on the clock of this motion
        bool _tracksMoved = false; // a variable, in the last step
        std::string _file, _motion, _attachedPath, _charaGiven, _motionGiven, _charaLater, _motionLater;
        std::map<std::string, double> _variables;
        std::vector<Track> _tracks;
        std::map<std::string, Kept> _kept4Layers;
        std::map<std::string, double> _keptValues;
        mutable std::string _path; // of the motion that was looked for last
        bool _attached = false;
        double _tick = 0.0, _time = 0.0, _lastTime = 0.0, _loopTime = -1.0, _frames = 0.0;
        bool _playing = false, _first = true, _init = false, _catchUp = false, _synced = false, _aligned = false;
        // of a particle: units per frame, the change of the speed in a second, was on the screen
        double _velocity[3] = {}, _accelRatio = 1.0;
        uint32_t _color = 0xFF808080u; // of the layer that shows this motion, 0x10032280
        int _points = 0;
        bool _placed = false, _allPoints = false;
        bool _kept = false, _outerRebent = false, _outerTimely = false;
        double _usedZFactor = 0.0;
        // a motion with several directions
        bool _turns = false, _updated = false;
        double _heading = 0.0, _cameraAngle = 0.0;
        int _sector = -1;
        std::vector<double> _division;
        PsbValue _motionList;
        bool _isParticle = false, _seen = false;
    };

} // namespace motion::core
