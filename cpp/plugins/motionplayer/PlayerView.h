// What Motion.Player answers about the way it is seen: calcViewParam, the camera, and the lines
// of "outline" and "meshline". Besides the class BezierPatch. Written after emoteplayer.dll; the
// numbers in comments are its addresses.
#pragma once

#include "tjsInterCodeGen.h"
#include "PsbScript.h"
#include "Sources.h"

#include <array>
#include <cfloat>
#include <cmath>
#include <vector>

#include "LayerAccess.h"

namespace motion::script {

    using core::MotionPatch;
    using core::MotionPoint;

    inline tTJSVariant flat(const std::vector<MotionPoint> &points) {
        std::vector<tTJSVariant> all;
        for(const auto &p : points) {
            all.push_back(real(p.x));
            all.push_back(real(p.y));
        }
        return list(all);
    }
    inline tTJSVariant pair(const MotionPoint &p) { return list({ real(p.x), real(p.y) }); }

    // ---- 0x10045f80: calcViewParam(frames, layers) shows the motion at a time and fills one
    // dictionary for each layer. "coord", "color" and "matrix" are arrays that the script made.

    // "cmesh": how the meshes above a layer bend it, the nearest first
    inline tTJSVariant meshChain(Model &m, const Model::Node &n, const Player::RootPlace &root) {
        std::vector<tTJSVariant> all;
        const auto stop = [] { return dictionary({ { TJS_W("type"), whole(0) } }); };
        if(n.meshParent && n.takesNoMesh) all.push_back(stop());
        for(const Model::Node *q = n.meshParent; q; q = q->meshParent) {
            if(q->takesNoMesh) all.push_back(stop());
            if(!q->givesMesh) continue;
            const auto r = root.matrix();
            const double det = r.a * r.d - r.b * r.c;
            const core::MotionMatrix back{ r.d / det, -r.b / det, -r.c / det, r.a / det };
            const core::MotionMatrix inverse = back.in(q->toPatch);
            const MotionPoint o = q->toPatch * q->patchOffset, to = inverse * MotionPoint{ root.x, root.y };
            std::vector<MotionPoint> patch;
            for(const auto &p : q->control) patch.push_back(root.apply(p));
            const auto division = std::min<uint32_t>(50, static_cast<uint32_t>(q->meshDivision * m.world().meshDivisionRatio));
            all.push_back(dictionary({ { TJS_W("type"), whole(1) }, { TJS_W("division"), whole(division) },
                                       { TJS_W("invOffset"), pair({ o.x - to.x, o.y - to.y }) },
                                       { TJS_W("invMatrix"), list({ real(inverse.a), real(inverse.b), real(inverse.c), real(inverse.d) }) },
                                       { TJS_W("patch"), flat(patch) } }));
        }
        return list(all);
    }

    inline void calcViewParam(Player &player, double frames, const tTJSVariant &layers) {
        Model *m = player.model();
        if(!m) return;
        m->setTick(frames);
        m->frameProgress(0.0);
        player.layerChanged();
        const auto root = player.rootPlace();
        iTJSDispatch2 *array = layers.Type() == tvtObject ? layers.AsObjectNoAddRef() : nullptr;
        if(!array) return;
        for(size_t i = 1; i < m->nodes().size(); ++i) {
            tTJSVariant entry;
            if(TJS_FAILED(array->PropGetByNum(0, static_cast<tjs_int>(i - 1), &entry, array)) || entry.Type() != tvtObject) continue;
            iTJSDispatch2 *one = entry.AsObjectNoAddRef();
            if(!one) continue;
            const auto put = [one](const tjs_char *name, const tTJSVariant &v) { one->PropSet(TJS_MEMBERENSURE, name, nullptr, &v, one); };
            const auto fill = [one](const tjs_char *name, const std::vector<tTJSVariant> &values) {
                tTJSVariant to;
                if(TJS_FAILED(one->PropGet(0, name, nullptr, &to, one)) || to.Type() != tvtObject || !to.AsObjectNoAddRef()) return;
                iTJSDispatch2 *into = to.AsObjectNoAddRef();
                for(size_t k = 0; k < values.size(); ++k) into->PropSetByNum(TJS_MEMBERENSURE, static_cast<tjs_int>(k), &values[k], into);
            };
            const Model::Node &n = *m->nodes()[i];
            // 3 only counts for a "preview", which this port does not have
            const bool shows = (n.type == Model::Picture || n.type == 6) && n.now.visible && n.now.branchVisible;
            put(TJS_W("visible"), whole(shows));
            if(!shows) continue;
            const auto &k = n.current();
            put(TJS_W("src"), text(k.src));
            put(TJS_W("blendMode"), whole(k.blend));
            put(TJS_W("originX"), real(k.ox));
            put(TJS_W("originY"), real(k.oy));
            put(TJS_W("opacity"), whole(n.now.opacity));
            put(TJS_W("mbp"), n.meshTransform == 1 && !n.patch.empty() ? flat(n.patch) : tTJSVariant());
            put(TJS_W("cmesh"), meshChain(*m, n, root));
            put(TJS_W("clip"), clipOf(n, root));
            const MotionPoint at = root.apply(MotionPoint{ n.now.x, n.now.y });
            const auto matrix = n.matrix.in(root.matrix());
            fill(TJS_W("coord"), { real(at.x), real(at.y), real(n.now.z) });
            fill(TJS_W("color"), { whole(n.color[0]), whole(n.color[1]), whole(n.color[2]), whole(n.color[3]) });
            fill(TJS_W("matrix"), { real(matrix.a), real(matrix.b), real(matrix.c), real(matrix.d) });
        }
    }

    // ---- 0x1003e220: onGroundCorrection(place, parent) of the script answers with the place of a
    // layer with "groundCorrection". It is asked only within progress(), and not for a character.
    // onFindMotion(%[chara, motion]) gives back where to look instead. Called whenever a motion starts, for
    // inner ones as well (0x1005b120).
    // The methods that the class of the script's ResourceManager has put in the place of the native ones.
    class ManagerOf {
    public:
        static void hook(Player &player) {
            Model *m = player.model();
            if(!m) return;
            auto &world = m->world();
            iTJSDispatch2 *rm = player.resourceManager.Type() == tvtObject ? player.resourceManager.AsObjectNoAddRef() : nullptr;
            const auto own = [rm](const tjs_char *name) {
                tTJSVariant v;
                return rm && TJS_SUCCEEDED(rm->PropGet(TJS_MEMBERMUSTEXIST, name, nullptr, &v, rm)) && v.Type() == tvtObject &&
                    dynamic_cast<tTJSInterCodeContext *>(v.AsObjectNoAddRef()) != nullptr;
            };
            Player *const p = &player;
            world.lookup = nullptr;
            if(own(TJS_W("findMotion"))) world.lookup = [p, rm](const std::string &file, const std::string &path, core::MotionLibrary::Found &found) {
                tTJSVariant answer = ask(rm, TJS_W("findMotion"), file, path), motion, where;
                iTJSDispatch2 *list = answer.Type() == tvtObject ? answer.AsObjectNoAddRef() : nullptr;
                if(!list || TJS_FAILED(list->PropGetByNum(0, 0, &motion, list)) || TJS_FAILED(list->PropGetByNum(0, 1, &where, list))) return false;
                const auto *value = PsbDispatch::of(motion);
                if(!value) return false;
                found.motion = value->value();
                found.file = p->nameOfFile(where.Type() == tvtVoid ? ttstr() : ttstr(where));
                return true;
            };
            world.onMotion = nullptr;
            if(own(TJS_W("attachMotion")) || own(TJS_W("detachMotion"))) world.onMotion = [rm](bool attach, const std::string &file, const std::string &path) {
                if(attach) return void(ask(rm, TJS_W("attachMotion"), file, path));
                try { // a player that goes away must not throw
                    ask(rm, TJS_W("detachMotion"), file, path);
                } catch(const TJS::eTJS &) {}
            };
            world.onSource = nullptr;
            if(own(TJS_W("findSource"))) world.onSource = [p, rm](const std::string &file, const std::string &src, core::MotionLibrary::Picture &picture) {
                const tTJSVariant answer = ask(rm, TJS_W("findSource"), file, src);
                const auto *source = answer.Type() == tvtObject && answer.AsObjectNoAddRef() ? ncbInstanceAdaptor<ObjSource>::GetNativeInstance(answer.AsObjectNoAddRef()) : nullptr;
                if(source) picture = p->model()->world().library->findPicture(p->nameOfFile(source->file()), source->path());
            };
            if(own(TJS_W("requireLayerId"))) world.takeNumber = [rm] {
                tTJSVariant v;
                rm->FuncCall(0, TJS_W("requireLayerId"), nullptr, &v, 0, nullptr, rm);
                return static_cast<int64_t>(v.AsInteger());
            };
            if(own(TJS_W("releaseLayerId"))) world.giveNumber = [rm](int64_t n) {
                tTJSVariant v(static_cast<tjs_int64>(n)), *arg = &v;
                try {
                    rm->FuncCall(0, TJS_W("releaseLayerId"), nullptr, nullptr, 1, &arg, rm);
                } catch(const TJS::eTJS &) {}
            };
        }

    private:
        static tTJSVariant ask(iTJSDispatch2 *rm, const tjs_char *method, const std::string &file, const std::string &path) {
            tTJSVariant from(file.empty() ? ttstr() : ttstr(TVPGetPlacedPath(ttstr(file.c_str())))), what(ttstr(path.c_str())), answer, *p[2] = { &from, &what };
            rm->FuncCall(0, method, nullptr, &answer, 2, p, rm);
            return answer;
        }
    };

    class FindOf {
    public:
        FindOf(Player &player, iTJSDispatch2 *self) : _model(player.isCharacter() ? nullptr : player.model()) {
            if(!_model) return;
            _model->world().onFind = [self](std::string &chara, std::string &motion) {
                tTJSVariant wanted = dictionary({ { TJS_W("chara"), text(chara) }, { TJS_W("motion"), text(motion) } }), answer, *p = &wanted;
                const tjs_error error = self->FuncCall(0, TJS_W("onFindMotion"), nullptr, &answer, 1, &p, self);
                if(TJS_FAILED(error) && error != TJS_E_MEMBERNOTFOUND) TJSThrowFrom_tjs_error(error);
                iTJSDispatch2 *found = answer.Type() == tvtObject ? answer.AsObjectNoAddRef() : nullptr;
                if(!found) return;
                const auto look = [found](const tjs_char *name) {
                    tTJSVariant v;
                    found->PropGet(0, name, nullptr, &v, found);
                    return v.Type() == tvtVoid ? std::string() : ttstr(v).AsStdString();
                };
                chara = look(TJS_W("chara"));
                motion = look(TJS_W("motion"));
            };
        }
        ~FindOf() {
            if(_model) _model->world().onFind = nullptr;
        }
        FindOf(const FindOf &) = delete;
        FindOf &operator=(const FindOf &) = delete;

    private:
        Model *_model;
    };
    class GroundOf {
    public:
        GroundOf(Player &player, iTJSDispatch2 *self) : _find(player, self), _model(player.isCharacter() ? nullptr : player.model()) {
            if(!_model) return;
            _model->world().ground = [self](const std::array<double, 3> &parent, double &x, double &y, double &z) {
                tTJSVariant from = list({ real(parent[0]), real(parent[1]), real(parent[2]) }), at = list({ real(x), real(y), real(z) }), answer;
                tTJSVariant *p[2] = { &at, &from };
                const tjs_error error = self->FuncCall(0, TJS_W("onGroundCorrection"), nullptr, &answer, 2, p, self);
                if(TJS_FAILED(error) && error != TJS_E_MEMBERNOTFOUND) TJSThrowFrom_tjs_error(error);
                iTJSDispatch2 *array = answer.Type() == tvtObject ? answer.AsObjectNoAddRef() : nullptr;
                if(!array) return;
                double *to[3] = { &x, &y, &z };
                for(tjs_int i = 0; i < 3; ++i) {
                    tTJSVariant v;
                    *to[i] = TJS_SUCCEEDED(array->PropGetByNum(0, i, &v, array)) ? static_cast<double>(v.AsReal()) : 0.0;
                }
            };
        }
        ~GroundOf() {
            if(_model) _model->world().ground = nullptr;
        }
        GroundOf(const GroundOf &) = delete;
        GroundOf &operator=(const GroundOf &) = delete;

    private:
        FindOf _find;
        Model *_model;
    };

    // ---- "outline" and "meshline": lines around and inside of every picture, 0x100506a5. They
    // are drawn by the methods of layerExDraw, those of a picture right after it, so that the next
    // picture hides them (Player::drawApart).
    class LineArt {
    public:
        LineArt(iTJSDispatch2 *layer, const tTJSVariant &outline, const tTJSVariant &inner) :
            _layer(layer), _outline(outline), _inner(inner) {
            iTJSDispatch2 *global = TVPGetScriptDispatch();
            if(!global) return;
            global->PropGet(0, TJS_W("Layer"), nullptr, &_class, global);
            global->Release();
        }
        void quadrangle(const std::array<MotionPoint, 4> &p) {
            for(size_t i = 0; i < 4; ++i) { // also with a void outline, if there is a "meshline"
                const MotionPoint &a = p[i], &b = p[(i + 1) & 3];
                call(TJS_W("drawLine"), { _outline, real(a.x), real(a.y), real(b.x), real(b.y) });
            }
        }
        // 0x100ad800 and 0x100b1a80: rows, then columns; the first and the last are the outline
        void grid(const std::vector<MotionPoint> &p, int divX, int divY) {
            const auto at = [&](int i, int j) { return p[static_cast<size_t>(j) * (divX + 1) + i]; };
            for(int j = 0; j <= divY; ++j) {
                std::vector<MotionPoint> line;
                for(int i = 0; i <= divX; ++i) line.push_back(at(i, j));
                draw(TJS_W("drawLines"), j == 0 || j == divY, line);
            }
            for(int i = 0; i <= divX; ++i) {
                std::vector<MotionPoint> line;
                for(int j = 0; j <= divY; ++j) line.push_back(at(i, j));
                draw(TJS_W("drawLines"), i == 0 || i == divX, line);
            }
        }
        // 0x100b07e0: the curves of a patch at 0, 1/3, 2/3 and 1
        void patch(const MotionPatch &p, bool closed = true) {
            for(int across = 0; across < 2; ++across) {
                for(int i = 0; i < 4; ++i) {
                    const double t = i / 3.0, u = 1.0 - t;
                    const double w[4] = { u * u * u, u * u * t * 3.0, u * t * t * 3.0, t * t * t };
                    std::vector<MotionPoint> line(4);
                    for(size_t k = 0; k < 4; ++k) {
                        for(size_t j = 0; j < 4; ++j) {
                            const MotionPoint &q = across ? p[j * 4 + k] : p[k * 4 + j];
                            line[k].x += w[j] * q.x;
                            line[k].y += w[j] * q.y;
                        }
                    }
                    if(closed && (across ? i == 3 : i == 0)) std::reverse(line.begin(), line.end());
                    draw(TJS_W("drawBeziers"), i == 0 || i == 3, line);
                }
            }
        }

    private:
        void draw(const tjs_char *method, bool outer, const std::vector<MotionPoint> &line) {
            const tTJSVariant &look = outer ? _outline : _inner;
            if(look.Type() == tvtVoid) return;
            std::vector<tTJSVariant> points;
            for(const auto &p : line) points.push_back(pair(p));
            call(method, { look, list(points) });
        }
        void call(const tjs_char *method, std::vector<tTJSVariant> args) {
            if(_class.Type() != tvtObject || !_class.AsObjectNoAddRef()) return;
            std::vector<tTJSVariant *> p;
            for(auto &a : args) p.push_back(&a);
            _class.AsObjectNoAddRef()->FuncCall(0, method, nullptr, nullptr, static_cast<tjs_int>(p.size()), p.data(), _layer);
        }
        iTJSDispatch2 *_layer;
        tTJSVariant _outline, _inner, _class;
    };

    // The lines of one picture
    class PictureLines {
    public:
        PictureLines(Player &player, iTJSDispatch2 *layer, int width, int height) :
            player(player), layer(layer), width(width), height(height), root(player.rootPlace()), art(layer, player.outline, player.meshline) {}

        void operator()(const core::EmotePiece &piece) {
            _scale = piece.scale, _shift = piece.shift;
            (*this)(*piece.node);
            _scale = 1.0;
        }
        void operator()(const Model::Node &n) {
            if(n.now.opacity == 0) return;
            std::vector<MotionPoint> p = !n.mesh.empty() ? n.mesh : !n.control.empty() ? n.control : MotionPatch(n.corner.begin(), n.corner.end());
            if(_scale != 1.0) for(auto &q : p) q = { q.x * _scale + _shift.x, q.y * _scale + _shift.y };
            std::unique_ptr<Clip> keep;
            Box box;
            for(const auto &q : p) box.add(root.apply(q));
            box = placed(box);
            // What goes through another layer first is left out when it lies beyond the target.
            const bool direct = (n.current().blend & 0xFF0F) == 0 && player.getCompletionType() == 0 && !n.stencil;
            if(!direct && (std::max(box.l, 0.0) > std::min(box.r, static_cast<double>(width)) ||
                           std::max(box.t, 0.0) > std::min(box.b, static_cast<double>(height)))) return;
            if(n.clipped) {
                Model::Area a;
                a.kind = 2;
                a.p[0] = { n.clip[0], n.clip[1] };
                a.p[1] = { n.clip[2], n.clip[3] };
                a = root.apply(a);
                Box cut;
                cut.add(a.p[0]);
                cut.add(a.p[1]);
                cut = placed(cut);
                if(std::max(box.l, cut.l) > std::min(box.r, cut.r) || std::max(box.t, cut.t) > std::min(box.b, cut.b)) return;
                keep = std::make_unique<Clip>(layer, cut.l, cut.t, cut.r, cut.b);
            }
            for(auto &q : p) {
                q = place(q);
                q.x -= 0.5, q.y -= 0.5;
            }
            if(!n.mesh.empty()) {
                art.grid(p, n.divX, n.divY);
            } else if(n.control.empty()) {
                art.quadrangle({ p[0], p[1], p[2], p[3] });
            } else if(player.meshline.Type() == tvtVoid) {
                art.patch(p);
            } else {
                const auto w = static_cast<uint32_t>(n.picture.width), h = static_cast<uint32_t>(n.picture.height);
                const auto count = std::min<uint32_t>(50, static_cast<uint32_t>(n.meshDivision * player.meshDivisionRatio));
                const auto nx = w + h ? count * w / (w + h) : 0;
                const int divX = static_cast<int>(nx) + 1, divY = static_cast<int>(count - nx) + 1;
                std::vector<MotionPoint> grid;
                for(int j = 0; j <= divY; ++j)
                    for(int i = 0; i <= divX; ++i) grid.push_back(core::motionBezier(p, { static_cast<double>(i) / divX, static_cast<double>(j) / divY }));
                art.grid(grid, divX, divY);
            }
        }

    private:
        struct Box {
            double l = DBL_MAX, t = DBL_MAX, r = -DBL_MAX, b = -DBL_MAX;
            void add(const MotionPoint &p) {
                l = std::min(l, p.x), r = std::max(r, p.x);
                t = std::min(t, p.y), b = std::max(b, p.y);
            }
        };
        // The clip rectangle of the layer while the lines of one picture are drawn
        class Clip {
        public:
            Clip(iTJSDispatch2 *layer, double l, double t, double r, double b) {
                if(TJS_FAILED(layer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, (iTJSNativeInstance **)&_layer)) || !_layer) return;
                _old = _layer->GetClip();
                const auto side = [](double v) { return static_cast<tjs_int>(std::max(-1e6, std::min(1e6, v))); };
                _layer->SetClip(side(l), side(t), side(r) - side(l), side(b) - side(t));
            }
            ~Clip() {
                if(_layer) _layer->SetClip(_old.left, _old.top, _old.get_width(), _old.get_height());
            }
            Clip(const Clip &) = delete;
            Clip &operator=(const Clip &) = delete;

        private:
            tTJSNI_BaseLayer *_layer = nullptr;
            tTVPRect _old;
        };
        MotionPoint place(const MotionPoint &p) const { return player.onLayer(p, width, height); }
        Box placed(const Box &box) const {
            Box on;
            for(int i = 0; i < 4; ++i) on.add(player.fromRoot({ i & 1 ? box.r : box.l, i & 2 ? box.b : box.t }, width, height));
            on.l = std::floor(on.l), on.t = std::floor(on.t), on.r = std::ceil(on.r), on.b = std::ceil(on.b); // 0x10021770
            return on;
        }
        Player &player;
        iTJSDispatch2 *layer;
        int width, height;
        Player::RootPlace root;
        LineArt art;
        double _scale = 1.0;
        MotionPoint _shift;
    };

    // Player.draw with "outline" or "meshline": every picture, and then its lines. A motion
    // without textures is drawn as one; there the lines lie above all of it.
    inline void draw(Player &player, iTJSDispatch2 *target) {
        const bool lined = player.outline.Type() != tvtVoid || player.meshline.Type() != tvtVoid;
        // Without a filter (completionType 0) nothing but the pictures themselves can be drawn to the target.
        if(!lined && player.getCompletionType() != 0) return player.draw(target);
        Model *m = player.model();
        if(m) m->world().meshDivisionRatio = player.meshDivisionRatio;
        int width = 0, height = 0;
        iTJSDispatch2 *layer = player.drawnLayer(target, width, height);
        if(m && layer) {
            PictureLines lines(player, layer, width, height);
            if(player.drawApart(target, [&](size_t i) { if(lined) lines(player.pose().pieces[i]); })) return;
        }
        player.draw(target);
        if(!lined) return;
        if(!m || !(layer = player.drawnLayer(target, width, height)) || !player.drewAgain()) return;
        PictureLines lines(player, layer, width, height);
        std::vector<Model::Item> items;
        m->makeGrids();
        m->drawItems(items);
        std::vector<Model::Item> buffer;
        core::motionSort(items, buffer, [](const Model::Item &a, const Model::Item &b) { return a.node->now.z < b.node->now.z; });
        for(const bool cutting : { false, true }) { // pictures of the blend mode 6 come last
            for(const auto &item : items) {
                if(((item.node->current().blend & 0xFF0F) == 6) == cutting) lines(*item.node);
            }
        }
    }

    // ---- BezierPatch: a patch is an array with x and y of 16 points

    inline std::vector<double> numbersOf(const tTJSVariant &v) {
        std::vector<double> all;
        iTJSDispatch2 *array = v.Type() == tvtObject ? v.AsObjectNoAddRef() : nullptr;
        tTJSVariant count;
        if(!array || TJS_FAILED(array->PropGet(0, TJS_W("count"), nullptr, &count, array))) return all;
        const auto n = static_cast<tjs_int>(count.AsInteger());
        for(tjs_int i = 0; i < n; ++i) {
            tTJSVariant one;
            array->PropGetByNum(0, i, &one, array);
            all.push_back(one.AsReal());
        }
        if(all.size() & 1) all.push_back(0.0);
        return all;
    }
    inline std::vector<MotionPoint> pointsOf(const tTJSVariant &v) {
        const auto all = numbersOf(v);
        std::vector<MotionPoint> p;
        for(size_t i = 0; i + 1 < all.size(); i += 2) p.push_back({ all[i], all[i + 1] });
        return p;
    }
    inline MotionPatch patchOf(const tTJSVariant &v) {
        MotionPatch p = pointsOf(v);
        p.resize(16);
        return p;
    }
    inline tTJSVariant boundsOf(const std::vector<MotionPoint> &points) {
        double l = DBL_MAX, t = DBL_MAX, r = -DBL_MAX, b = -DBL_MAX;
        for(const auto &p : points) {
            l = std::min(l, p.x), r = std::max(r, p.x);
            t = std::min(t, p.y), b = std::max(b, p.y);
        }
        return rectangle(l, t, r, b);
    }
    // 0x100a8f20 with ten parts each way
    inline std::vector<MotionPoint> gridOf(const MotionPatch &patch) {
        std::vector<MotionPoint> p;
        for(int j = 0; j <= 10; ++j)
            for(int i = 0; i <= 10; ++i) p.push_back(core::motionBezier(patch, { i / 10.0, j / 10.0 }));
        return p;
    }
    // 0x100a9d30
    inline bool inTriangle(const MotionPoint &a, const MotionPoint &b, const MotionPoint &c, const MotionPoint &p) {
        const auto side = [](const MotionPoint &from, const MotionPoint &to, const MotionPoint &q) {
            return (to.x - from.x) * (q.y - from.y) - (to.y - from.y) * (q.x - from.x);
        };
        const double sign = side(a, b, c) >= 0.0 ? 1.0 : -1.0;
        return side(a, b, p) * sign >= 0.0 && side(b, c, p) * sign >= 0.0 && side(c, a, p) * sign >= 0.0;
    }
    // 0x100aa0e0: which point of the patch lies there, from the last cell to the first
    inline tTJSVariant reversePatch(const MotionPatch &patch, const MotionPoint &p) {
        double l = DBL_MAX, t = DBL_MAX, r = -DBL_MAX, b = -DBL_MAX;
        for(const auto &q : patch) {
            l = std::min(l, q.x), r = std::max(r, q.x);
            t = std::min(t, q.y), b = std::max(b, q.y);
        }
        if(!(l <= p.x && p.x <= r && t <= p.y && p.y <= b)) return {};
        const auto grid = gridOf(patch);
        const auto solve = [&p](const MotionPoint &a, const MotionPoint &b1, const MotionPoint &c1, const MotionPoint &ua,
                                const MotionPoint &ub, const MotionPoint &uc, tTJSVariant &out) { // 0x100a9e60
            const MotionPoint u{ b1.x - a.x, b1.y - a.y }, v{ c1.x - a.x, c1.y - a.y }, q{ p.x - a.x, p.y - a.y };
            const double det = u.x * v.y - u.y * v.x;
            if(det == 0.0) return false;
            const double s = (q.x * v.y - q.y * v.x) / det, w = (u.x * q.y - u.y * q.x) / det;
            out = pair({ ua.x + (ub.x - ua.x) * s + (uc.x - ua.x) * w, ua.y + (ub.y - ua.y) * s + (uc.y - ua.y) * w });
            return true;
        };
        tTJSVariant out;
        for(int j = 9; j >= 0; --j) {
            for(int i = 9; i >= 0; --i) {
                const auto at = [&](int x, int y) { return grid[static_cast<size_t>(j + y) * 11 + i + x]; };
                const auto uv = [&](int x, int y) { return MotionPoint{ (i + x) / 10.0, (j + y) / 10.0 }; };
                if(inTriangle(at(1, 0), at(0, 1), at(1, 1), p)) {
                    if(solve(at(1, 0), at(0, 1), at(1, 1), uv(1, 0), uv(0, 1), uv(1, 1), out)) return out;
                } else if(inTriangle(at(0, 0), at(1, 0), at(0, 1), p)) {
                    if(solve(at(0, 0), at(1, 0), at(0, 1), uv(0, 0), uv(1, 0), uv(0, 1), out)) return out;
                }
            }
        }
        return out;
    }

} // namespace motion::script
