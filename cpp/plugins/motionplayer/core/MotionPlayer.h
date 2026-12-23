//
// Port of the animation of Motion.Player in emoteplayer.dll: which frame a motion shows,
// the tree of its layers, their matrices and their meshes. Nothing is drawn here.
//
// Addresses are those of the original function. The calculations keep its order and its
// types (double). What is still missing stands in ANIMATION_STATUS.md.
//
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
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
    inline MotionPoint motionBezier(const MotionPatch &p, MotionPoint at) {
        const double u = at.x, v = at.y, u1 = 1.0 - u, v1 = 1.0 - v;
        const double a[4] = { u1 * u1 * u1, u1 * u1 * u * 3.0, u1 * u * u * 3.0, u * u * u };
        const double b[4] = { v1 * v1 * v1, v1 * v1 * v * 3.0, v1 * v * v * 3.0, v * v * v };
        MotionPoint r;
        for(int j = 0; j < 4; ++j) {
            const MotionPoint *q = &p[static_cast<size_t>(j) * 4];
            r.x += (q[0].x * a[0] + q[1].x * a[1] + q[2].x * a[2] + q[3].x * a[3]) * b[j];
            r.y += (q[0].y * a[0] + q[1].y * a[1] + q[2].y * a[2] + q[3].y * a[3]) * b[j];
        }
        return r;
    }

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
            int flags = 0;
            // 0x1002d900
            void set(double value, int f) {
                flags = f;
                time = 0.0;
                if(begin == end || !(division > 0.0)) return;
                const double v = whole ? static_cast<double>(static_cast<int>(value)) : value;
                const double hi = std::fmax(begin, end), at = std::fmax(std::fmin(begin, end), v);
                time = ((at <= hi ? at : hi) - begin) * division / (end - begin);
            }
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
            PsbValue coordCurve, colorCurve, angleCurve, zoomCurve, slantCurve, path, meshCurve;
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
        };

        struct State {
            bool visible = true, branchVisible = true, flipX = false, flipY = false;
            double x = 0.0, y = 0.0, z = 0.0;
            double angle = 0.0, zoomX = 1.0, zoomY = 1.0, slantX = 0.0, slantY = 0.0;
            uint32_t opacity = 255;
        };

        struct Node {
            std::string label;
            int type = 0, shape = 0, parent = 0, coordinate = 0, inheritMask = 0, stencilType = 0, priority = 0;
            int order[4] = { 0, 1, 2, 3 };
            int meshTransform = 0, meshSyncChildMask = 0, meshDivision = 0, anchorType = 0;
            bool meshCombine = false;
            Parameter *parameter = nullptr;
            PsbValue frames, maskNames;
            int frameCount = 0;
            Key key[2];
            int active = 0;
            bool fresh = false; // another keyframe since the last step
            double share = 0.0;
            State now, own;
            MotionMatrix matrix;
            std::array<uint32_t, 4> color{};
            double moved[3] = {}; // since the last step
            double point[3] = {}; // of shapes and cameras, after the meshes
            MotionLibrary::Picture picture;
            MotionPatch patch;
            // 0x1003f330
            bool givesMesh = false, takesNoMesh = false;
            const Node *meshParent = nullptr;
            MotionPatch control;    // the patch in the space of the root
            MotionMatrix toPatch;   // back into the unit square
            MotionPoint patchOffset;
            std::array<MotionPoint, 4> corner{};
            int divX = 0, divY = 0;
            std::vector<MotionPoint> mesh; // (divX + 1) * (divY + 1) points
            std::unique_ptr<MotionPlayer> child; // type 3
            // type 12: the layers whose pictures are the shape, and whether it cuts now
            std::vector<const Node *> masks;
            bool clips = false;
            const Node *stencil = nullptr; // the nearest layer that cuts this one, 0x1003f210
            const Key &current() const { return key[active]; }
        };

        // A picture as it is drawn, the lowest first.
        struct Item {
            const Node *node;
            const std::string *file; // that holds the picture
        };

        // Shared by a player and the players of its layers.
        struct World {
            const MotionLibrary *library = nullptr;
            std::map<std::string, double> variables;
            double meshDivisionRatio = 1.0;
            uint64_t trees = 0; // counts how often layers were made or removed
        };

        explicit MotionPlayer(const MotionLibrary &library) : _ownWorld(std::make_unique<World>()), _world(_ownWorld.get()) {
            _world->library = &library;
            reset();
        }
        MotionPlayer(World &world, MotionPlayer *parent) : _world(&world), _parent(parent) { reset(); }
        MotionPlayer(const MotionPlayer &) = delete;
        MotionPlayer &operator=(const MotionPlayer &) = delete;

        World &world() { return *_world; }
        const std::vector<std::unique_ptr<Node>> &nodes() const { return _nodes; }
        Node &root() { return *_nodes[0]; }
        bool playing() const { return _playing; }
        double time() const { return _time; }
        double tick() const { return _tick; }
        double speed = 1.0;
        double zFactor = 0.0;
        std::string chara;
        const std::string &motion() const { return _motion; }

        // ---- 0x1005b560, 0x1005b610
        void play(const std::string &name, int flags) {
            if((flags & (Force | AsCan)) == 0 && name == _motion && !_motion.empty()) return;
            if((flags & Force) == 0 && _playing && (flags & AsCan) != 0) return;
            MotionLibrary::Found found;
            if(!_world->library->findMotion(_file, chara, name, found)) {
                _playing = false;
                return;
            }
            _file = found.file;
            _motion = name;
            start(found.motion, flags);
        }
        void stop() { _playing = false; }

        // ---- 0x1002dde0 without scopes
        void setVariable(const std::string &name, double value, int flags = 0) {
            _world->variables[name] = value;
            top().spread(name, value, flags);
        }
        double variable(const std::string &name) const { // 0x1002e8b0
            const auto it = _world->variables.find(name);
            return it != _world->variables.end() ? it->second : 0.0;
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
            _tick = std::fmax(0.0, to);
            _time = std::fmin(_lastTime, _tick);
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

        // 0x10048640: in the order of the priority list of the motion. The places of the items
        // of a layer go to ranges when they are wanted: masks are named by their layer.
        void drawItems(std::vector<Item> &out,
                       std::unordered_map<const Node *, std::pair<size_t, size_t>> *ranges = nullptr) const {
            const size_t count = _nodes.size() - 1;
            for(size_t i = count; i-- > 0;) {
                const size_t index = i < _order.size() ? _order[i] + 1 : i + 1;
                if(index >= _nodes.size()) continue;
                const Node &n = *_nodes[index];
                if(!n.now.visible) continue;
                const size_t first = out.size();
                if(n.type == Motion) {
                    if(n.child) n.child->drawItems(out, ranges);
                } else if(((0x441 >> n.type) & 1) && n.picture.valid && !n.picture.blank) {
                    out.push_back({ &n, &_file });
                } else {
                    continue;
                }
                if(ranges) (*ranges)[&n] = { first, out.size() };
            }
        }

        // The grids of all pictures, or only of those that show.
        void makeGrids(bool all = false) {
            for(size_t i = 1; i < _nodes.size(); ++i) {
                Node &n = *_nodes[i];
                if(!all && !n.now.visible) continue;
                if(n.child) n.child->makeGrids(all);
                else makeGrid(n);
            }
        }

        // Whether time alone changes something, without another value of a variable.
        bool clocked() const {
            if(_init || (_playing && !_parameter && _clocked)) return true;
            for(const auto &n : _nodes) {
                if(n->child && n->child->clocked()) return true;
            }
            return false;
        }

        // 0x10038ae0
        void advance(double parentFrames) {
            _frames = speed * parentFrames;
            _synced = false;
            _aligned = false;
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
            for(auto &n : _nodes) {
                n->moved[0] = n->now.x;
                n->moved[1] = n->now.y;
                n->moved[2] = n->now.z;
            }
            Node &base = *_nodes[0];
            base.now = base.own;
            if(!_parent) makeMatrix(base);
            for(size_t i = 1; i < _nodes.size(); ++i) place(*_nodes[i], base);
            for(auto &n : _nodes) {
                const double x = n->now.x, y = n->now.y, z = n->now.z;
                n->moved[0] = _first ? 0.0 : x - n->moved[0];
                n->moved[1] = _first ? 0.0 : y - n->moved[1];
                n->moved[2] = _first ? 0.0 : z - n->moved[2];
            }
            keepInside();
            for(size_t i = 1; i < _nodes.size(); ++i) makeMesh(*_nodes[i]);
            findStencils();
            for(size_t i = 1; i < _nodes.size(); ++i) {
                if(_nodes[i]->type == Motion) runChild(*_nodes[i]);
            }
            for(auto &n : _nodes) n->fresh = false;
            for(auto &p : _parameters) p->flags = 0;
            _first = _init = false;
        }

        static bool truth(const PsbValue &v) { return v.type() != PsbValue::Void && v.asDouble() != 0.0; }

    private:
        void reset() {
            _nodes.clear();
            _nodes.push_back(std::make_unique<Node>());
            _nodes[0]->type = -1;
            _nodes[0]->inheritMask = 0;
            ++_world->trees;
        }
        MotionPlayer &top() {
            MotionPlayer *p = this;
            while(p->_parent) p = p->_parent;
            return *p;
        }
        void spread(const std::string &name, double value, int flags) {
            for(auto &p : _parameters) {
                if(p->id == name) p->set(value, flags);
            }
            for(auto &n : _nodes) {
                if(n->child) n->child->spread(name, value, flags);
            }
        }

        // ---- 0x1005c0d0, 0x10033bb0, 0x10034020
        void start(const PsbValue &def, int flags) {
            _loopTime = def.number("loopTime");
            _lastTime = def.number("lastTime");
            _tags = def["tag"];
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
                p->set(variable(p->id), 0);
                p->flags = 0;
                _parameters.push_back(std::move(p));
            }
            _parameter = parameterAt(def["parameterize"]);
            _playing = true;
            _synced = false;
            _nodes.resize(1);
            ++_world->trees;
            addLayers(def["layer"], 0);
            findMasks();
            _priority = def["priority"];
            _orderIndex = -1;
            _clocked = _priority.size() > 2;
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
                _time = std::fmin(_lastTime, 0.0);
            }
        }
        Parameter *parameterAt(const PsbValue &v) const { // 0x1002d440
            if(v.type() == PsbValue::Void) return nullptr;
            const size_t i = static_cast<size_t>(v.asInt64());
            return i < _parameters.size() ? _parameters[i].get() : nullptr;
        }

        // 0x10034ce0
        void addLayers(const PsbValue &list, int parent) {
            for(size_t i = 0; i < list.size(); ++i) {
                const PsbValue v = list[i];
                auto n = std::make_unique<Node>();
                n->label = v.text("label");
                n->parent = parent;
                n->parameter = parameterAt(v["parameterize"]);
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
                }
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
                    std::copy(std::begin(n->order), std::end(n->order), std::begin(base.order));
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
                if(m & 0x800) k.coordCurve = c["ccc"];
                if(m & 0x8000) k.colorCurve = c["occ"];
                if(m & 0x1000) k.angleCurve = c["acc"];
                if(m & 0x2000) k.zoomCurve = c["zcc"];
                if(m & 0x4000) k.slantCurve = c["scc"];
                if(m & 0x10000) k.path = c["cp"];
            }
            if(m & 0x2000000) {
                const PsbValue mesh = c["mesh"];
                k.meshCurve = mesh["cc"];
                const PsbValue p = mesh["bp"];
                for(size_t i = 0; i + 1 < p.size() && i < 32; i += 2) k.patch.push_back({ p[i].asDouble(), p[i + 1].asDouble() });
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
            if(m & 0x200000) {
                k.fov = c["camera"].number("fov");
                k.cameraTarget = c["camera"].text("target");
            }
        }
        static std::string sourceOf(const Node &n, const PsbValue &c) {
            const std::string src = c.text("src");
            const PsbValue icon = c["icon"];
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
            if((1 << n.type) & 0x1801) n.picture = _world->library->findPicture(_file, n.current().src); // 0x1002cc90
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
            index = std::max(0, std::min(index, n.frameCount - 2));
            head(n, n.key[0], index);
            if(index + 1 < n.frameCount) head(n, n.key[1], index + 1);
            else {
                n.key[1] = Key();
                n.key[1].empty = true;
                n.key[1].time = n.key[0].time + 1.0;
            }
            n.active = 0;
            takeKeys(n);
        }
        // 0x1003aa30
        void moveKeys(Node &n) {
            const double at = timeOf(n);
            bool changed = false;
            while(n.key[n.active].index < n.frameCount - 2 && !(at < n.key[n.active ^ 1].time)) {
                n.active ^= 1;
                head(n, n.key[n.active ^ 1], n.key[n.active].index + 1);
                changed = true;
            }
            while(n.key[n.active].time > at && n.key[n.active].index > 0) {
                n.active ^= 1;
                head(n, n.key[n.active], n.key[n.active ^ 1].index - 1);
                changed = true;
            }
            if(changed) takeKeys(n);
        }
        void initialise() { // 0x10039750
            marks(true);
            for(size_t i = 1; i < _nodes.size(); ++i) openKeys(*_nodes[i]);
        }
        void forward() { // 0x1003ad00
            marks(false);
            for(size_t i = 1; i < _nodes.size(); ++i) moveKeys(*_nodes[i]);
        }
        void backward() { // 0x1003bc30
            while(_orderIndex > 0 && _time < _priority[static_cast<size_t>(_orderIndex)].number("time")) takeOrder(_orderIndex - 1);
            for(size_t i = 1; i < _nodes.size(); ++i) moveKeys(*_nodes[i]);
        }
        void parameterFrames() { // 0x1003ac90
            for(size_t i = 1; i < _nodes.size(); ++i) {
                if(_nodes[i]->parameter) moveKeys(*_nodes[i]);
            }
        }
        // Tags (align, sync, action: 0x10039750, 0x1003ad00) are not done, only the priority.
        void marks(bool fromStart) {
            if(fromStart || _orderIndex < 0) takeOrder(0);
            while(_orderIndex < static_cast<int>(_priority.size()) - 2 &&
                  !(_time < _priority[static_cast<size_t>(_orderIndex) + 1].number("time")))
                takeOrder(_orderIndex + 1);
        }
        void takeOrder(int index) {
            _orderIndex = index;
            const PsbValue list = _priority[static_cast<size_t>(index)]["content"];
            _order.clear();
            for(size_t i = 0; i < list.size(); ++i) _order.push_back(static_cast<size_t>(list[i].asInt64()));
        }

        // 0x10033bb0: a stencil names the layers whose pictures are its shape
        void findMasks() {
            for(size_t i = 1; i < _nodes.size(); ++i) {
                Node &n = *_nodes[i];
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
                    !(((1 << n.type) & 0x1801) && !n.picture.valid);
            }
        }

        void step() {
            if(!_first) {
                _tick = _frames + _tick;
                _time = std::fmin(_lastTime, _tick);
            }
            const bool first = _first;
            if(_frames < 0.0) {
                if(_tick < 0.0 || _loopTime > _tick) {
                    if(_loopTime >= 0.0) {
                        _time = _loopTime;
                        backward();
                        _time = _lastTime;
                        initialise();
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
            _time = _loopTime;
            initialise();
            if(_lastTime > _loopTime) {
                while(_tick >= _lastTime) _tick = _tick - _lastTime + _loopTime;
            }
            _time = _tick;
            forward();
        }

        // ---- between two keyframes, 0x1003ceb0
        static double mix(double from, double to, double share) {
            return from == to ? from : (1.0 - share) * from + share * to;
        }
        void interpolate(Node &n) const {
            const Key &k = n.key[n.active], &to = n.key[n.active ^ 1];
            if(k.empty) return;
            State &s = n.now;
            double share = 0.0;
            if(k.tween && !to.empty) {
                double t = timeOf(n) - k.time;
                if(k.quantize) t = static_cast<double>(static_cast<uint32_t>(k.quantize * static_cast<int>(t / k.quantize)));
                share = t / (to.time - k.time);
            }
            n.share = share;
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
            if(!k.tween || to.empty || std::fabs(share) < 0.0000001192092895507812) return;
            s.angle = turn(k.angle, to.angle, share);
            s.zoomX = mix(k.zoomX, to.zoomX, share);
            s.zoomY = mix(k.zoomY, to.zoomY, share);
            s.slantX = mix(k.slantX, to.slantX, share);
            s.slantY = mix(k.slantY, to.slantY, share);
            s.x = mix(k.coord[0], to.coord[0], share);
            s.y = mix(k.coord[1], to.coord[1], share);
            s.z = mix(k.coord[2], to.coord[2], share);
            const double opacity = mix(k.opacity, to.opacity, share);
            s.opacity = static_cast<uint32_t>(motionRound(opacity));
            if(n.meshTransform == 1 && !(k.patch.empty() && to.patch.empty())) { // 0x100249a0
                const auto &flat = motionFlatPatch();
                n.patch.resize(16);
                for(size_t i = 0; i < 16; ++i) {
                    const MotionPoint a = k.patch.empty() ? flat[i] : k.patch[i], b = to.patch.empty() ? flat[i] : to.patch[i];
                    n.patch[i] = { a.x * (1.0 - share) + b.x * share, a.y * (1.0 - share) + b.y * share };
                }
            }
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
                    const double r = s.angle * 6.283185307179586 / 360.0, si = std::sin(r), co = std::cos(r);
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
            interpolate(n);
            State &s = n.now;
            if(n.current().empty) {
                s = p->now;
                s.visible = false;
                s.branchVisible = s.branchVisible && n.own.branchVisible;
                n.matrix = p->matrix;
                return;
            }
            s.branchVisible = n.own.branchVisible && p->now.branchVisible;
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
                s.x = p->now.x + s.z * p->matrix.b + s.x * p->matrix.a;
                s.y = p->now.y + s.y;
                s.z = p->now.z + z;
            } else {
                const double y = s.x * p->matrix.c + s.y * p->matrix.d;
                s.x = p->now.x + s.x * p->matrix.a + s.y * p->matrix.b;
                s.y = p->now.y + y;
                s.z = p->now.z + s.z;
            }
            s.opacity = s.opacity * ((n.inheritMask & 0x400) ? p->now.opacity : base.now.opacity) / 0xFFu;

            const int in = n.inheritMask;
            if((in & 0x1FC) == 0x1FC) {
                makeMatrix(n);
                n.matrix = n.matrix.in(p->matrix);
                inherit(s, p->now, in);
                return;
            }
            inherit(s, p->now, in);
            State &r = s;
            const State &b = base.now;
            const State kept = s;
            if(in & 4) r.flipX ^= b.flipX;
            if(in & 8) r.flipY ^= b.flipY;
            if(in & 0x10) r.angle -= b.angle;
            if(in & 0x20) r.zoomX /= b.zoomX;
            if(in & 0x40) r.zoomY /= b.zoomY;
            if(in & 0x80) r.slantX -= b.slantX;
            if(in & 0x100) r.slantY -= b.slantY;
            makeMatrix(n);
            s = kept;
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

        // 0x1003ddd0: a layer lies on the bent picture of its parent. The parts of the mask for
        // the angle (2) and the zoom (4) are not done.
        static void followMesh(const Node &p, Node &n) {
            if(p.patch.empty() || !p.now.visible || !p.picture.valid || !(p.meshSyncChildMask & 1) || p.meshTransform != 1) return;
            const double ox = p.current().ox + p.picture.originX, oy = p.current().oy + p.picture.originY;
            double &second = p.coordinate ? n.now.z : n.now.y;
            const MotionPoint at = motionBezier(p.patch, { (ox + n.now.x) / p.picture.width, (oy + second) / p.picture.height });
            n.now.x = p.picture.width * at.x - ox;
            second = p.picture.height * at.y - oy;
        }

        // 0x10040a60
        void keepInside() {
            const double none = 3.402823466385289e38;
            struct Axis {
                double lo, hi, at = 0.0;
                bool hasLo = false, hasHi = false, hasAt = false;
                double move() const { return hasAt ? at : hasHi ? hi : hasLo ? lo : 0.0; }
            } axis[3] = { { none, -none }, { none, -none }, { none, -none } };
            for(size_t i = 1; i < _nodes.size(); ++i) {
                const Node &n = *_nodes[i];
                if(n.type != Anchor || n.current().empty) continue;
                const Node *to = find(n.current().content["anchor"].text("target"));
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
            if(x == 0.0 && y == 0.0 && z == 0.0) return;
            for(size_t i = 1; i < _nodes.size(); ++i) {
                _nodes[i]->now.x += x;
                _nodes[i]->now.y += y;
                _nodes[i]->now.z += z;
            }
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
            n.divX = n.divY = 0;
            if(k.empty || !((0x1C41 >> n.type) & 1) || !n.picture.valid) return;

            MotionPatch patch;
            if(!n.meshCombine) {
                patch = n.patch;
            } else if(n.givesMesh) {
                patch = n.patch;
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
            if(!((0x1441 >> n.type) & 1) || n.picture.blank) return;
            const MotionPoint box[4] = { { 0.0, 0.0 }, { w, 0.0 }, { w, h }, { 0.0, h } };
            for(size_t i = 0; i < 4; ++i) {
                const MotionPoint r = n.matrix * box[i];
                n.corner[i] = { r.x + to.x, r.y + to.y };
            }
        }

        // The rest of 0x1003f330: the picture as a grid that follows the meshes. The original
        // makes it in every step; only drawing needs it.
        void makeGrid(Node &n) const {
            const State &s = n.now;
            if(n.current().empty || !((0x1441 >> n.type) & 1) || !n.picture.valid || n.picture.blank || !n.meshParent) return;
            if(!n.mesh.empty()) return;
            const double w = n.picture.width, h = n.picture.height;
            MotionPoint centre{ s.x, zFactor * s.z + s.y };
            const uint32_t iw = static_cast<uint32_t>(w), ih = static_cast<uint32_t>(h);
            const auto division = [&](const Node &q) {
                return std::min<uint32_t>(50, static_cast<uint32_t>(static_cast<double>(static_cast<uint32_t>(q.meshDivision)) * _world->meshDivisionRatio));
            };
            uint32_t count;
            if(n.meshTransform == 1) {
                count = division(n);
            } else {
                const Node *a = n.meshParent;
                while(a && !a->givesMesh) a = a->meshParent;
                if(!a) return;
                const uint32_t all = static_cast<uint32_t>(a->picture.height + a->picture.width);
                count = all ? std::min<uint32_t>(50, static_cast<uint32_t>(h + w) * division(*a) / all) : 50;
            }
            const uint32_t nx = iw + ih ? count * iw / (iw + ih) : 0;
            n.divX = static_cast<int>(nx) + 1;
            n.divY = static_cast<int>(count - nx) + 1;
            const bool own = n.meshTransform == 1 && !n.control.empty();
            const MotionPoint unit[4] = { { 0.0, 0.0 }, { 1.0, 0.0 }, { 1.0, 1.0 }, { 0.0, 1.0 } };
            const MotionPoint *q = own ? unit : n.corner.data();
            for(int j = 0; j <= n.divY; ++j) { // 0x10025160
                const double v = static_cast<double>(j) / n.divY;
                const MotionPoint l{ q[0].x * (1.0 - v) + q[3].x * v, q[0].y * (1.0 - v) + q[3].y * v };
                const MotionPoint r{ q[1].x * (1.0 - v) + q[2].x * v, q[1].y * (1.0 - v) + q[2].y * v };
                for(int i = 0; i <= n.divX; ++i) {
                    const double u = static_cast<double>(i) / n.divX;
                    MotionPoint at{ l.x * (1.0 - u) + r.x * u, l.y * (1.0 - u) + r.y * u };
                    if(own) at = motionBezier(n.control, at);
                    n.mesh.push_back(at);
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
            if(k.empty || k.src.empty()) {
                c._playing = false;
                c._parameters.clear();
                c._parameter = nullptr;
                if(c._nodes.size() > 1) ++_world->trees;
                c._nodes.resize(1);
                c._motion.clear();
                return;
            }
            const double at = n.parameter ? n.parameter->time : _time, tick = n.parameter ? n.parameter->time : _tick;
            if(n.fresh || (flags & (Force | AsCan))) {
                n.fresh = true;
                const auto parts = MotionLibrary::split(k.src, '/');
                if(parts.size() >= 3) {
                    if(c.chara != parts[1]) {
                        c.chara = parts[1];
                        c._motion.clear();
                    }
                    if(c._file.empty()) c._file = _file;
                    c.play(parts[2], flags | k.playFlags);
                }
                if(c._playing && c._first) {
                    double t = tick - k.time + k.timeOffset;
                    if(!n.parameter && _frames < 0.0 && c._loopTime >= 0.0) {
                        while(t >= c._lastTime) t = t - c._lastTime + c._loopTime;
                    }
                    t = std::fmax(0.0, t);
                    c._first = c._init = true;
                    c._tick = t;
                    c._time = std::fmin(c._lastTime, t);
                    if(!_first) c._catchUp = true;
                }
            }
            bool turned = false;
            double angle = 0.0;
            if(k.direction) {
                double offset = k.directionOffset;
                const Key &to = n.key[n.active ^ 1];
                if(k.directionTween && k.tween && !to.empty && to.direction)
                    offset = turn(k.directionOffset, to.directionOffset, (at - k.time) / (to.time - k.time));
                if(k.direction == 1) {
                    angle = n.now.angle + offset;
                    turned = true;
                }
                // 2, 3: along the way, 4: towards another layer - not done
            }
            double x = n.now.x, y = n.now.y, z = n.now.z;
            if(k.ox != 0.0 || k.oy != 0.0) {
                const MotionPoint o = n.matrix * MotionPoint{ -k.ox, -k.oy };
                x = x + o.x;
                (n.coordinate ? z : y) += o.y;
            }
            Node &base = *c._nodes[0];
            base.own.x = x;
            base.own.y = y;
            base.own.z = z;
            base.own.flipX = n.now.flipX;
            base.own.flipY = n.now.flipY;
            base.own.zoomX = n.now.zoomX;
            base.own.zoomY = n.now.zoomY;
            base.own.slantX = n.now.slantX;
            base.own.slantY = n.now.slantY;
            base.own.opacity = n.now.opacity;
            base.own.branchVisible = n.now.visible;
            if(turned) base.own.angle = angle; // 0x10031ed0
            base.matrix = n.matrix;
            if(turned && angle != n.now.angle) {
                double r = ((angle - n.now.angle) * 3.141592653589793 + (angle - n.now.angle) * 3.141592653589793) / 360.0;
                if(n.now.flipX != n.now.flipY) r = -r;
                const double si = std::sin(r), co = std::cos(r);
                const MotionMatrix &m = n.matrix;
                base.matrix = { m.a * co + m.b * si, m.a * -si + m.b * co, m.c * co + m.d * si, m.c * -si + m.d * co };
            }
            base.meshParent = n.takesNoMesh ? &n : n.meshParent;
            base.stencil = n.stencil;
            c.advance(_frames);
            c.update();
        }

        std::unique_ptr<World> _ownWorld;
        World *_world;
        MotionPlayer *_parent = nullptr;
        std::vector<std::unique_ptr<Node>> _nodes; // the first one is the player itself
        std::vector<std::unique_ptr<Parameter>> _parameters;
        Parameter *_parameter = nullptr; // drives the whole motion instead of the clock
        PsbValue _tags, _priority;
        std::vector<size_t> _order; // the layers from the uppermost to the lowest
        int _orderIndex = -1;
        bool _clocked = false; // a layer has keyframes on the clock of this motion
        std::string _file, _motion;
        double _tick = 0.0, _time = 0.0, _lastTime = 0.0, _loopTime = -1.0, _frames = 0.0;
        bool _playing = false, _first = false, _init = false, _catchUp = false, _synced = false, _aligned = false;
    };

} // namespace motion::core
