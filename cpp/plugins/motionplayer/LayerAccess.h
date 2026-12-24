//
// What Motion.Player.getLayerGetter(), getLayerSetter() and getLayerMotion() give to scripts:
// the layers of a model, their areas and the motions inside of them.
//
// The original keeps a bare pointer to the layer and crashes when the motion was changed since
// then. Here a layer is looked up again in every call; one that is gone answers void.
// Addresses are those of the original function in emoteplayer.dll.
//
#pragma once

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tjs.h"
#include "tjsArray.h"
#include "tjsDictionary.h"
#include "DebugIntf.h"
#include "Player.h"

namespace motion::script {

    using Model = core::MotionPlayer;

    inline tTJSVariant text(const std::string &s) { return tTJSVariant(ttstr(s.c_str())); }
    inline tTJSVariant real(double v) { return tTJSVariant(static_cast<tjs_real>(v)); }
    inline tTJSVariant whole(tjs_int64 v) { return tTJSVariant(v); }
    inline double milliseconds(double frames) { return frames < 0.0 ? frames : frames * 1000.0 / 60.0; }

    // Takes over the reference that new gave.
    inline tTJSVariant take(iTJSDispatch2 *object) {
        tTJSVariant v(object, object);
        object->Release();
        return v;
    }
    inline tTJSVariant list(const std::vector<tTJSVariant> &items) {
        iTJSDispatch2 *array = TJSCreateArrayObject();
        for(size_t i = 0; i < items.size(); ++i)
            array->PropSetByNum(TJS_MEMBERENSURE, static_cast<tjs_int>(i), &items[i], array);
        return take(array);
    }
    inline tTJSVariant dictionary(const std::vector<std::pair<const tjs_char *, tTJSVariant>> &items) {
        iTJSDispatch2 *dict = TJSCreateDictionaryObject();
        for(const auto &i : items) dict->PropSet(TJS_MEMBERENSURE, i.first, nullptr, &i.second, dict);
        return take(dict);
    }
    // A value of the file, e.g. the tags of a motion.
    inline tTJSVariant fromFile(const core::PsbValue &v) {
        switch(v.type()) {
            case core::PsbValue::Void: return tTJSVariant();
            case core::PsbValue::List: {
                std::vector<tTJSVariant> items;
                for(size_t i = 0; i < v.size(); ++i) items.push_back(fromFile(v[i]));
                return list(items);
            }
            case core::PsbValue::Dict: {
                iTJSDispatch2 *dict = TJSCreateDictionaryObject();
                for(size_t i = 0; i < v.size(); ++i) {
                    const auto e = v.entry(i);
                    const tTJSVariant item = fromFile(e.second);
                    dict->PropSet(TJS_MEMBERENSURE, ttstr(e.first.c_str()).c_str(), nullptr, &item, dict);
                }
                return take(dict);
            }
            case core::PsbValue::String: return text(v.asString());
            case core::PsbValue::Real: return real(v.asDouble());
            default: return whole(v.asInt64());
        }
    }

    // An object whose members are answered by code.
    class Object : public tTJSDispatch {
    public:
        explicit Object(const tjs_char *className) : _className(className) {}

        tjs_error PropGet(tjs_uint32, const tjs_char *name, tjs_uint32 *, tTJSVariant *result, iTJSDispatch2 *) override {
            if(!name) {
                if(result) *result = tTJSVariant(this, this);
                return TJS_S_OK;
            }
            tTJSVariant value;
            if(!get(name, value)) {
                if(!hasMethod(name)) return TJS_E_MEMBERNOTFOUND;
                iTJSDispatch2 *method = new Method(this, name);
                value = tTJSVariant(method, this);
                method->Release();
            }
            if(result) *result = value;
            return TJS_S_OK;
        }
        tjs_error PropSet(tjs_uint32, const tjs_char *name, tjs_uint32 *, const tTJSVariant *value, iTJSDispatch2 *) override {
            if(!name || !value) return TJS_E_NOTIMPL;
            if(set(name, *value)) return TJS_S_OK;
            tTJSVariant now;
            return get(name, now) ? TJS_E_ACCESSDENYED : TJS_E_MEMBERNOTFOUND;
        }
        tjs_error PropSetByVS(tjs_uint32 flag, tTJSVariantString *name, const tTJSVariant *value, iTJSDispatch2 *objthis) override {
            return PropSet(flag, static_cast<const tjs_char *>(*name), nullptr, value, objthis);
        }
        tjs_error FuncCall(tjs_uint32, const tjs_char *name, tjs_uint32 *, tTJSVariant *result, tjs_int count, tTJSVariant **p,
                           iTJSDispatch2 *) override {
            if(!name) return TJS_E_INVALIDTYPE;
            tTJSVariant answer;
            const tjs_error error = call(name, answer, count, p);
            if(TJS_SUCCEEDED(error) && result) *result = answer;
            return error;
        }
        tjs_error IsInstanceOf(tjs_uint32, const tjs_char *name, tjs_uint32 *, const tjs_char *className, iTJSDispatch2 *) override {
            if(name) return TJS_E_MEMBERNOTFOUND;
            const ttstr wanted(className);
            return wanted == TJS_W("Object") || wanted == _className ? TJS_S_TRUE : TJS_S_FALSE;
        }
        tjs_error IsValid(tjs_uint32, const tjs_char *name, tjs_uint32 *, iTJSDispatch2 *) override {
            return name ? TJS_E_MEMBERNOTFOUND : TJS_S_TRUE;
        }

    protected:
        virtual bool hasMethod(const ttstr &) const { return false; }
        virtual bool get(const ttstr &name, tTJSVariant &out) = 0;
        virtual bool set(const ttstr &, const tTJSVariant &) { return false; }
        virtual tjs_error call(const ttstr &, tTJSVariant &, tjs_int, tTJSVariant **) { return TJS_E_MEMBERNOTFOUND; }

    private:
        // A method on its own, as a script gets it without calling it
        class Method : public tTJSDispatch {
        public:
            Method(Object *of, ttstr name) : _of(of), _name(std::move(name)) { _of->AddRef(); }
            ~Method() override { _of->Release(); }
            tjs_error FuncCall(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *hint, tTJSVariant *result, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) override {
                return name ? TJS_E_MEMBERNOTFOUND : _of->FuncCall(flag, _name.c_str(), hint, result, count, p, _of);
            }

        private:
            Object *_of;
            ttstr _name;
        };
        const tjs_char *_className;
    };

    // Where a layer or an inner motion is, seen from the player of the script.
    class Place {
    public:
        using Finder = Player *(*)(iTJSDispatch2 *);
        struct Step {
            size_t node;
            std::string label;
            uint64_t particle; // Model::serial of one particle of a layer of type 4, else 0
            size_t index; // where it was in the list; it moves when older ones die
        };

        Place(iTJSDispatch2 *owner, Finder finder) : _owner(owner, owner), _finder(finder) {}

        Player *owner() const { return _finder(_owner.AsObjectNoAddRef()); }
        Place to(size_t node, const std::string &label) const {
            Place p(*this);
            p._steps.push_back({ node, label, 0, 0 });
            return p;
        }
        // One of the particles of the layer at the end of the way.
        Place particle(const Model &m, size_t index) const {
            Place p(*this);
            p._steps.back().particle = m.serial;
            p._steps.back().index = index;
            return p;
        }

        // The motion at the end of the way.
        Model *motion() const { return walk(_steps.size()); }
        // The layer at the end of the way.
        Model::Node *layer() const {
            Model *m = _steps.empty() ? nullptr : walk(_steps.size() - 1);
            return m ? layerIn(*m, _steps.back()) : nullptr;
        }

    private:
        static Model::Node *layerIn(const Model &m, const Step &s) {
            if(s.node < m.nodes().size() && m.nodes()[s.node]->label == s.label) return m.nodes()[s.node].get();
            return nullptr;
        }
        Model *walk(size_t steps) const {
            Player *player = owner();
            Model *m = player ? player->model() : nullptr;
            for(size_t i = 0; m && i < steps; ++i) {
                const Model::Node *n = layerIn(*m, _steps[i]);
                if(!n) return nullptr;
                if(!_steps[i].particle) {
                    m = n->child.get();
                } else {
                    m = nullptr;
                    if(!n->emitter) return nullptr;
                    const auto &all = n->emitter->particles;
                    const auto it = [&](const auto &c) { return c->serial == _steps[i].particle; };
                    if(_steps[i].index < all.size() && it(all[_steps[i].index])) m = all[_steps[i].index].get();
                    else if(const auto found = std::find_if(all.begin(), all.end(), it); found != all.end()) m = found->get();
                }
            }
            return m;
        }

        tTJSVariant _owner;
        Finder _finder;
        std::vector<Step> _steps;
    };

    // Motion.PointInfo, CircleInfo, RectInfo and QuadInfo. The area stays as it was when the
    // script asked for it, as in the original (0x1002bd80 copies it).
    class Shape : public Object {
    public:
        explicit Shape(const Model::Area &a) : Object(names()[a.kind & 3]), _a(a) {}

    protected:
        bool get(const ttstr &name, tTJSVariant &out) override {
            const auto &p = _a.p;
            if(name == TJS_W("type")) return out = whole(_a.kind), true;
            if(_a.kind <= 1) {
                if(name == TJS_W("x")) return out = real(p[0].x), true;
                if(name == TJS_W("y")) return out = real(p[0].y), true;
                if(_a.kind == 1 && name == TJS_W("r")) return out = real(_a.radius), true;
            } else if(_a.kind == 2) {
                if(name == TJS_W("l")) return out = real(p[0].x), true;
                if(name == TJS_W("t")) return out = real(p[0].y), true;
                if(name == TJS_W("w")) return out = real(p[1].x - p[0].x), true;
                if(name == TJS_W("h")) return out = real(p[1].y - p[0].y), true;
            } else if(name == TJS_W("p")) {
                std::vector<tTJSVariant> corners;
                for(const auto &c : p) corners.push_back(dictionary({ { TJS_W("x"), real(c.x) }, { TJS_W("y"), real(c.y) } }));
                return out = list(corners), true;
            }
            return false;
        }
        tjs_error call(const ttstr &name, tTJSVariant &out, tjs_int count, tTJSVariant **p) override {
            if(name != TJS_W("contains")) return TJS_E_MEMBERNOTFOUND;
            if(count < 2) return TJS_E_BADPARAMCOUNT;
            out = whole(_a.contains(p[0]->AsReal(), p[1]->AsReal()) ? 1 : 0);
            return TJS_S_OK;
        }

    private:
        static const tjs_char *const *names() {
            static const tjs_char *const n[] = { TJS_W("PointInfo"), TJS_W("CircleInfo"), TJS_W("RectInfo"), TJS_W("QuadInfo") };
            return n;
        }
        Model::Area _a;
    };

    inline void obsolete(const tjs_char *what) { TVPAddLog(ttstr(TJS_W("Motion::")) + what); }

    // The part of LayerSetter that a motion inside of a layer has as well: the state that the
    // script gives, on top of what the file says.
    inline bool getState(const Model::State &s, const ttstr &name, tTJSVariant &out) {
        if(name == TJS_W("visible")) return out = whole(s.visible), true;
        if(name == TJS_W("branchVisible")) return out = whole(s.branchVisible), true;
        if(name == TJS_W("x") || name == TJS_W("left")) return out = real(s.x), true;
        if(name == TJS_W("y") || name == TJS_W("top")) return out = real(s.y), true;
        if(name == TJS_W("flipX")) return out = whole(s.flipX), true;
        if(name == TJS_W("flipY")) return out = whole(s.flipY), true;
        if(name == TJS_W("zoomX")) return out = real(s.zoomX), true;
        if(name == TJS_W("zoomY")) return out = real(s.zoomY), true;
        if(name == TJS_W("angleDeg")) return out = real(s.angle), true;
        if(name == TJS_W("angleRad")) return out = real(s.angle * 6.283185307179586 / 360.0), true;
        if(name == TJS_W("slantX")) return out = real(s.slantX), true;
        if(name == TJS_W("slantY")) return out = real(s.slantY), true;
        if(name == TJS_W("opacity")) return out = whole(s.opacity), true;
        return false;
    }
    inline bool setState(Model::State &s, const ttstr &name, const tTJSVariant &v) {
        const auto number = [&] { return static_cast<double>(v.AsReal()); };
        const auto flag = [&] { return static_cast<bool>(v.operator bool()); };
        if(name == TJS_W("visible")) return s.visible = flag(), true;
        if(name == TJS_W("branchVisible")) return s.branchVisible = flag(), true;
        if(name == TJS_W("x") || name == TJS_W("left")) return s.x = number(), true;
        if(name == TJS_W("y") || name == TJS_W("top")) return s.y = number(), true;
        if(name == TJS_W("flipX")) return s.flipX = flag(), true;
        if(name == TJS_W("flipY")) return s.flipY = flag(), true;
        if(name == TJS_W("zoomX")) return s.zoomX = number(), true;
        if(name == TJS_W("zoomY")) return s.zoomY = number(), true;
        if(name == TJS_W("angleDeg")) return s.angle = number(), true;
        if(name == TJS_W("angleRad")) return s.angle = number() * 360.0 / 6.283185307179586, true;
        if(name == TJS_W("slantX")) return s.slantX = number(), true;
        if(name == TJS_W("slantY")) return s.slantY = number(), true;
        if(name == TJS_W("opacity")) return s.opacity = static_cast<uint32_t>(v.AsInteger()), true;
        return false;
    }
    // setCoord, setFlip, setZoom, setSlant
    inline tjs_error callState(Model::State &s, const ttstr &name, tjs_int count, tTJSVariant **p) {
        const bool coord = name == TJS_W("setCoord"), flip = name == TJS_W("setFlip"), zoom = name == TJS_W("setZoom"),
                   slant = name == TJS_W("setSlant");
        if(!coord && !flip && !zoom && !slant) return TJS_E_MEMBERNOTFOUND;
        if(count < 2) return TJS_E_BADPARAMCOUNT;
        if(flip) {
            s.flipX = p[0]->operator bool();
            s.flipY = p[1]->operator bool();
            return TJS_S_OK;
        }
        double &a = coord ? s.x : zoom ? s.zoomX : s.slantX, &b = coord ? s.y : zoom ? s.zoomY : s.slantY;
        a = p[0]->AsReal();
        b = p[1]->AsReal();
        return TJS_S_OK;
    }

    // Motion.LayerSetter, 0x1002ac30 to 0x1002b140
    class LayerSetter : public Object {
    public:
        explicit LayerSetter(Place place) : Object(TJS_W("LayerSetter")), _place(std::move(place)) {}

    protected:
        bool hasMethod(const ttstr &name) const override {
            return name == TJS_W("setCoord") || name == TJS_W("setFlip") || name == TJS_W("setZoom") || name == TJS_W("setSlant");
        }
        bool get(const ttstr &name, tTJSVariant &out) override {
            const Model::Node *n = _place.layer();
            static const Model::State gone;
            if(!getState(n ? n->own : gone, name, out)) return false;
            if(!n) out.Clear();
            return true;
        }
        bool set(const ttstr &name, const tTJSVariant &v) override {
            Model::Node *n = _place.layer();
            Model::State gone;
            if(!setState(n ? n->own : gone, name, v)) return false;
            if(n) n->poked = true;
            if(name == TJS_W("left")) obsolete(TJS_W("LayerSetter::left is obsolete property. use Motion::LayerSetter::x instead."));
            if(name == TJS_W("top")) obsolete(TJS_W("LayerSetter::top is obsolete property. use Motion::LayerSetter::y instead."));
            if(Player *player = _place.owner()) player->layerChanged();
            return true;
        }
        tjs_error call(const ttstr &name, tTJSVariant &, tjs_int count, tTJSVariant **p) override {
            Model::Node *n = _place.layer();
            Model::State gone;
            const tjs_error error = callState(n ? n->own : gone, name, count, p);
            if(n && TJS_SUCCEEDED(error)) n->poked = true;
            if(TJS_SUCCEEDED(error)) {
                if(Player *player = _place.owner()) player->layerChanged();
            }
            return error;
        }

    private:
        Place _place;
    };

    tTJSVariant motionObject(const Place &place);

    // Motion.LayerGetter, 0x1002b180 to 0x1002bfb0. What the script did to the player itself
    // counts here, as in the original, where it is the state of the first layer.
    class LayerGetter : public Object {
    public:
        // chara and motion are only known when the layer was looked for by its whole name
        explicit LayerGetter(Place place, std::string chara = {}, std::string motion = {}) :
            Object(TJS_W("LayerGetter")), _place(std::move(place)), _chara(std::move(chara)), _motion(std::move(motion)) {}

    protected:
        bool get(const ttstr &name, tTJSVariant &out) override {
            const Model::Node *n = _place.layer();
            const Player *player = _place.owner();
            if(!n || !player) {
                static const Model::Node gone;
                static const Player::RootPlace still;
                if(!get(gone, still, name, out)) return false;
                out.Clear();
                return true;
            }
            return get(*n, player->rootPlace(), name, out);
        }

    private:
        bool get(const Model::Node &n, const Player::RootPlace &root, const ttstr &name, tTJSVariant &out) const {
            const Model::State &s = n.now;
            const auto &k = n.current();
            const core::MotionPoint at = root.apply(core::MotionPoint{ s.x, s.y });
            const double angle = (n.outerMask & 0x10) ? s.angle + root.degrees : s.angle;
            const auto is = [&](const tjs_char *t) { return name == t; };
            const auto say = [&](const tTJSVariant &v) { return out = v, true; };
            if(is(TJS_W("type"))) return say(whole(n.type));
            if(is(TJS_W("label"))) return say(text(n.label));
            if(is(TJS_W("charaLabel"))) return say(text(_chara));
            if(is(TJS_W("motionLabel"))) return say(text(_motion));
            if(is(TJS_W("src"))) return say(text(k.src));
            if(is(TJS_W("visible"))) return say(whole(s.visible));
            if(is(TJS_W("branchVisible"))) return say(whole(s.branchVisible));
            if(is(TJS_W("layerVisible"))) return say(whole(s.visible && s.branchVisible));
            if(is(TJS_W("originX"))) return say(real(k.ox));
            if(is(TJS_W("originY"))) return say(real(k.oy));
            if(is(TJS_W("left"))) obsolete(TJS_W("LayerGetter::left is obsolete property. use Motion::LayerGetter::x instead."));
            if(is(TJS_W("top"))) obsolete(TJS_W("LayerGetter::top is obsolete property. use Motion::LayerGetter::y instead."));
            if(is(TJS_W("x")) || is(TJS_W("left"))) return say(real(at.x));
            if(is(TJS_W("y")) || is(TJS_W("top"))) return say(real(at.y));
            if(is(TJS_W("coord"))) return say(list({ real(at.x), real(at.y), real(s.z) }));
            if(is(TJS_W("flipX"))) return say(whole(s.flipX != ((n.outerMask & 4) && root.flipX)));
            if(is(TJS_W("flipY"))) return say(whole(s.flipY != ((n.outerMask & 8) && root.flipY)));
            if(is(TJS_W("zoomX"))) return say(real((n.outerMask & 0x20) ? s.zoomX * root.scale : s.zoomX));
            if(is(TJS_W("zoomY"))) return say(real((n.outerMask & 0x40) ? s.zoomY * root.scale : s.zoomY));
            if(is(TJS_W("angleDeg"))) return say(real(angle));
            if(is(TJS_W("angleRad"))) return say(real(angle * 6.283185307179586 / 360.0));
            if(is(TJS_W("slantX"))) return say(real(s.slantX));
            if(is(TJS_W("slantY"))) return say(real(s.slantY));
            if(is(TJS_W("opacity"))) return say(whole(s.opacity));
            if(is(TJS_W("mtx"))) {
                const core::MotionMatrix m = n.matrix.in(root.matrix());
                return say(list({ real(m.a), real(-m.c), real(-m.b), real(m.d) }));
            }
            if(is(TJS_W("vtx"))) {
                // 0x1002b7b0 writes all four corners to the index 0 of its list: only the last one is left
                const core::MotionPoint p = root.apply(n.corner[3]);
                return say(list({ dictionary({ { TJS_W("x"), real(p.x) }, { TJS_W("y"), real(p.y) } }) }));
            }
            if(is(TJS_W("color"))) {
                std::vector<tTJSVariant> colors;
                for(int i = 0; i < 4; ++i) colors.push_back(whole(n.color[0])); // 0x1002baa0 reads the first one again and again
                return say(list(colors));
            }
            if(is(TJS_W("bezierPatch"))) {
                if(n.meshTransform != 1 || n.patch.empty()) return say(tTJSVariant());
                iTJSDispatch2 *points = TJSCreateDictionaryObject(); // with the names "0" to "31", 0x1002bbc0
                for(size_t i = 0; i < n.patch.size() * 2; ++i) {
                    const tTJSVariant v = real(i & 1 ? n.patch[i / 2].y : n.patch[i / 2].x);
                    points->PropSet(TJS_MEMBERENSURE, ttstr(static_cast<tjs_int>(i)).c_str(), nullptr, &v, points);
                }
                return say(take(points));
            }
            if(is(TJS_W("shape"))) {
                if(n.type != Model::Shape) return say(tTJSVariant());
                return say(take(new Shape(root.apply(Model::areaOf(n)))));
            }
            if(is(TJS_W("motion"))) return say(n.type == Model::Motion ? motionObject(_place) : tTJSVariant());
            if(is(TJS_W("particle"))) {
                if(!n.emitter) return say(tTJSVariant());
                std::vector<tTJSVariant> all;
                for(size_t i = 0; i < n.emitter->particles.size(); ++i)
                    all.push_back(motionObject(_place.particle(*n.emitter->particles[i], i)));
                return say(list(all));
            }
            return false;
        }

        Place _place;
        std::string _chara, _motion;
    };

    // Motion.LayerGetter and Motion.LayerSetter themselves. An object that a script makes with new
    // belongs to no layer; the original answers with whatever lies in its memory.
    template <class T> class ClassOf : public tTJSDispatch {
    public:
        tjs_error CreateNew(tjs_uint32, const tjs_char *name, tjs_uint32 *, iTJSDispatch2 **result, tjs_int, tTJSVariant **,
                            iTJSDispatch2 *) override {
            if(name) return TJS_E_MEMBERNOTFOUND;
            if(result) *result = new T(Place(nullptr, [](iTJSDispatch2 *) -> Player * { return nullptr; }));
            return TJS_S_OK;
        }
        tjs_error IsInstanceOf(tjs_uint32, const tjs_char *name, tjs_uint32 *, const tjs_char *className, iTJSDispatch2 *) override {
            if(name) return TJS_E_MEMBERNOTFOUND;
            const ttstr wanted(className);
            return wanted == TJS_W("Class") || wanted == TJS_W("Object") ? TJS_S_TRUE : TJS_S_FALSE;
        }
        tjs_error IsValid(tjs_uint32, const tjs_char *name, tjs_uint32 *, iTJSDispatch2 *) override {
            return name ? TJS_E_MEMBERNOTFOUND : TJS_S_TRUE;
        }
    };

    // ---- What Motion.Player and the motions inside of it have in common

    // 0x10030d50: the names with this part in them, in their order, each once
    inline tTJSVariant layerNames(const Model &m, const std::string &part) {
        std::set<std::string> sorted;
        for(size_t i = 1; i < m.nodes().size(); ++i) {
            if(m.nodes()[i]->label.find(part) != std::string::npos) sorted.insert(m.nodes()[i]->label);
        }
        std::vector<tTJSVariant> names;
        for(const auto &n : sorted) names.push_back(text(n));
        return list(names);
    }

    // 0x10031070: here first, then in the inner motions. With "/" the name is the way through the layers
    // above, "/group/label" (0x100311f0, 0x1002f880). False if there is no such layer.
    inline bool findLayer(const Model &m, const Place &here, const std::string &name, bool path, Place &found,
                          const Model *&in) {
        const auto matches = [&](const Model::Node &n) {
            if(!path) return n.label == name;
            std::string way;
            for(const Model::Node *at = &n; at != m.nodes()[0].get(); at = m.nodes()[static_cast<size_t>(at->parent)].get()) way = "/" + at->label + way;
            return way == name;
        };
        for(size_t i = 1; i < m.nodes().size(); ++i) {
            if(!matches(*m.nodes()[i])) continue;
            found = here.to(i, m.nodes()[i]->label);
            in = &m;
            return true;
        }
        for(size_t i = 1; i < m.nodes().size(); ++i) {
            const auto &n = *m.nodes()[i];
            if(n.child && findLayer(*n.child, here.to(i, n.label), name, path, found, in)) return true;
        }
        return false;
    }

    inline tTJSVariant layerGetter(const Model &m, const Place &here, const std::string &name) {
        const bool path = name.find('/') != std::string::npos;
        Place found(here);
        const Model *in = nullptr;
        if(!findLayer(m, here, name, path, found, in)) return {};
        return take(path ? new LayerGetter(found, in->chara, in->motion()) : new LayerGetter(found));
    }
    inline tTJSVariant layerSetter(const Model &m, const Place &here, const std::string &name) {
        Place found(here);
        const Model *in = nullptr;
        return findLayer(m, here, name, false, found, in) ? take(new LayerSetter(found)) : tTJSVariant();
    }
    inline tTJSVariant layerMotion(const Model &m, const Place &here, const std::string &name) {
        Place found(here);
        const Model *in = nullptr;
        if(!findLayer(m, here, name, false, found, in)) return {};
        const Model::Node *n = found.layer();
        return n && n->child ? motionObject(found) : tTJSVariant();
    }
    inline tTJSVariant layerGetterList(const Model &m, const Place &here) {
        std::vector<tTJSVariant> all;
        for(size_t i = 1; i < m.nodes().size(); ++i) all.push_back(take(new LayerGetter(here.to(i, m.nodes()[i]->label))));
        return list(all);
    }

    // 0x1005d350: is the point in the area of a layer?
    inline bool contains(const Model &m, const Player::RootPlace &root, double x, double y) {
        for(size_t i = 1; i < m.nodes().size(); ++i) {
            const auto &n = *m.nodes()[i];
            if(n.type == Model::Shape && root.apply(Model::areaOf(n)).contains(x, y)) return true;
        }
        bool found = false;
        m.eachPlayer([&](const Model &c) { found = found || contains(c, root, x, y); });
        return found;
    }

    inline tTJSVariant rectangle(double l, double t, double r, double b) {
        return dictionary({ { TJS_W("left"), real(l) }, { TJS_W("top"), real(t) }, { TJS_W("right"), real(r) },
                            { TJS_W("bottom"), real(b) }, { TJS_W("width"), real(r - l) }, { TJS_W("height"), real(b - t) } });
    }
    // The rectangle of the layers of type 7 above a layer, or void
    inline tTJSVariant clipOf(const Model::Node &n, const Player::RootPlace &root) {
        if(!n.clipped) return {};
        Model::Area a;
        a.kind = 2;
        a.p[0] = { n.clip[0], n.clip[1] };
        a.p[1] = { n.clip[2], n.clip[3] };
        a = root.apply(a);
        return rectangle(a.p[0].x, a.p[0].y, a.p[1].x, a.p[1].y);
    }

    // One picture to draw, 0x100586d0. "id" is the first number that its layer has from the ResourceManager. The layer
    // of a mask has no "stencilChain" at all.
    inline tTJSVariant command(const Model::Item &item, const Player::RootPlace &root, double zFactor, uint32_t division, bool mask = false) {
        const Model::Node &n = *item.node;
        const auto &k = n.current();
        const core::MotionPoint at = root.apply(core::MotionPoint{ n.now.x, zFactor * n.now.z + n.now.y }); // also when the factor is 0: an infinite depth gives NaN
        const core::MotionMatrix m = n.matrix.in(root.matrix());
        std::vector<tTJSVariant> colors, patch;
        for(uint32_t c : item.color) colors.push_back(whole(c));
        for(const auto &p : n.patch) {
            patch.push_back(real(p.x));
            patch.push_back(real(p.y));
        }
        std::vector<std::pair<const tjs_char *, tTJSVariant>> all{
            { TJS_W("src"), text(k.src) },
            { TJS_W("key"), item.file->empty() ? text(*item.file) : tTJSVariant(TVPGetPlacedPath(ttstr(item.file->c_str()))) },
            { TJS_W("id"), whole(static_cast<tjs_int64>(n.numbers[0])) },
            { TJS_W("coord"), list({ real(at.x), real(at.y), real(n.now.z) }) },
            { TJS_W("mtx"), list({ real(m.a), real(m.b), real(m.c), real(m.d) }) },
            { TJS_W("originX"), real(n.picture.originX + k.ox) },
            { TJS_W("originY"), real(n.picture.originY + k.oy) },
            { TJS_W("opacity"), whole(n.now.opacity) },
            { TJS_W("blendMode"), whole(k.blend) },
            { TJS_W("color"), list(colors) },
            { TJS_W("coordinate"), whole(n.coordinate) },
            { TJS_W("meshTransform"), whole(!n.mesh.empty() ? 2 : n.patch.empty() ? 0 : n.meshTransform) },
            { TJS_W("triPriority"), whole(n.priority) },
            { TJS_W("clipRect"), clipOf(n, root) }
        };
        if(!mask) all.push_back({ TJS_W("stencilChain"), tTJSVariant() });
        if(n.mesh.empty()) {
            all.push_back({ TJS_W("bezierPatch"), dictionary({ { TJS_W("division"), whole(static_cast<tjs_int64>(division)) }, { TJS_W("patch"), list(patch) } }) });
        } else {
            std::vector<tTJSVariant> points;
            for(const auto &q : n.mesh) {
                const core::MotionPoint p = root.apply(q);
                points.push_back(real(p.x));
                points.push_back(real(p.y));
            }
            all.push_back({ TJS_W("compositeMesh"), dictionary({ { TJS_W("divx"), whole(n.divX) }, { TJS_W("divy"), whole(n.divY) },
                                                                 { TJS_W("vtx"), list(points) } }) });
        }
        return dictionary(all);
    }

    inline std::array<uint32_t, 4> joined(std::array<uint32_t, 4> colors, uint32_t with) {
        for(uint32_t &c : colors) c = Model::joinColors(c, with);
        return colors;
    }

    // 0x1005ab10: all pictures by their depth, each with the masks that cut it
    inline tTJSVariant commandList(Model &m, const Player::RootPlace &root) {
        std::vector<Model::Item> items;
        std::vector<Model::Range> ranges;
        m.makeGrids();
        m.drawItems(items, &ranges, 0xFF808080u, false, true);
        std::vector<tTJSVariant> all;
        const auto byDepth = [&](std::vector<size_t> &which) {
            std::vector<size_t> buffer;
            core::motionSort(which, buffer, [&](size_t a, size_t b) { return items[a].node->now.z < items[b].node->now.z; });
        };
        std::vector<size_t> order(items.size());
        std::iota(order.begin(), order.end(), size_t{ 0 });
        byDepth(order);
        // One object for each picture: where it is a mask as well, its own masks are seen there too.
        std::vector<tTJSVariant> made;
        for(const auto &item : items) made.push_back(command(item, root, m.zFactor, m.divisionOf(*item.node)));
        for(size_t i : order) {
            if(items[i].node->now.opacity == 0) continue; // as a mask it counts, but without masks of its own
            const tTJSVariant &one = made[i];
            std::vector<tTJSVariant> chain;
            for(const Model::Node *s = items[i].node->stencil; s; s = s->stencil) {
                if(!(s->stencilWay() & 4)) { // a picture that cuts by itself: its own object, no list
                    size_t k = 0;
                    while(k < items.size() && items[k].node != s) ++k;
                    const tTJSVariant mesh = k < items.size() ? made[k] : command({ s, items[i].file, joined(s->color, m.color()) }, root, m.zFactor, m.divisionOf(*s));
                    chain.push_back(dictionary({ { TJS_W("type"), whole(s->stencilWay()) }, { TJS_W("mesh"), mesh } }));
                    continue;
                }
                // first the layer of the mask itself, then the pictures that it names. A picture whose type says "mask" names none.
                std::vector<tTJSVariant> masks;
                if(s->type == Model::Stencil) masks.push_back(command({ s, items[i].file, joined(s->color, m.color()) }, root, m.zFactor, m.divisionOf(*s), true));
                std::vector<size_t> named;
                for(const Model::Node *mask : s->masks) {
                    const auto *r = s->type == Model::Stencil ? Model::rangeOf(ranges, mask) : nullptr;
                    if(!r) continue;
                    for(size_t k = r->first; k < r->last; ++k) named.push_back(k);
                }
                for(size_t k : named) masks.push_back(made[k]);
                chain.push_back(dictionary({ { TJS_W("type"), whole(s->stencilWay()) }, { TJS_W("mesh"), list(masks) } }));
            }
            if(!chain.empty()) {
                const tTJSVariant value = list(chain);
                iTJSDispatch2 *dict = one.AsObjectNoAddRef();
                dict->PropSet(TJS_MEMBERENSURE, TJS_W("stencilChain"), nullptr, &value, dict);
            }
            if(!items[i].node->picture.blank) all.push_back(one); // an empty one is only a mask
        }
        return list(all);
    }

    // 0x100324b0: onAction(layer or void, action) and onSync() for the marks of the last step
    inline void fire(Player &player, iTJSDispatch2 *self) {
        Model *m = player.model();
        if(!m) return;
        if(!player.isCharacter()) { // methods of the object, which the script replaces
            const auto call = [self](const tjs_char *name, tjs_int count, tTJSVariant **p) {
                const tjs_error error = self->FuncCall(0, name, nullptr, nullptr, count, p, self);
                if(TJS_FAILED(error) && error != TJS_E_MEMBERNOTFOUND) TJSThrowFrom_tjs_error(error);
            };
            for(const auto &e : m->takeEvents()) {
                if(e.sync) {
                    call(TJS_W("onSync"), 0, nullptr);
                    continue;
                }
                tTJSVariant layer = e.ofLayer ? text(e.layer) : tTJSVariant(), action = text(e.action);
                tTJSVariant *p[2] = { &layer, &action };
                call(TJS_W("onAction"), 2, p);
            }
            return;
        }
        const auto call = [self](const tTJSVariant &method, tjs_int count, tTJSVariant **p) {
            if(method.Type() != tvtObject || !method.AsObjectNoAddRef()) return;
            const tTJSVariant keep(method); // the script may set another one meanwhile
            const tjs_error error = keep.AsObjectClosureNoAddRef().FuncCall(0, nullptr, nullptr, nullptr, count, p, self);
            if(TJS_FAILED(error)) TJSThrowFrom_tjs_error(error);
        };
        for(const auto &e : m->takeEvents()) {
            if(e.sync) {
                call(player.onSync, 0, nullptr);
                continue;
            }
            tTJSVariant layer = e.ofLayer ? text(e.layer) : tTJSVariant(), action = text(e.action);
            tTJSVariant *p[2] = { &layer, &action };
            call(player.onAction, 2, p);
        }
    }

    // The clock of a motion: 0x1005ca90, 0x10047980, 0x1005cd50, 0x1005cd80, 0x10047b90, 0x10047ba0
    inline bool getClock(const Model &m, const ttstr &name, tTJSVariant &out) {
        if(name == TJS_W("playing")) return out = whole(m.playing()), true;
        if(name == TJS_W("allplaying")) return out = whole(m.allPlaying()), true;
        if(name == TJS_W("tickCount")) return out = real(milliseconds(m.tick())), true;
        if(name == TJS_W("frameTickCount")) return out = real(m.tick()), true;
        if(name == TJS_W("lastTime")) return out = real(milliseconds(m.lastTime())), true;
        if(name == TJS_W("loopTime")) return out = real(milliseconds(m.loopTime())), true;
        if(name == TJS_W("frameLastTime")) return out = real(m.lastTime()), true;
        if(name == TJS_W("frameLoopTime")) return out = real(m.loopTime()), true;
        if(name == TJS_W("syncWaiting")) return out = whole(m.syncWaiting()), true;
        if(name == TJS_W("tags")) return out = fromFile(m.tags()), true;
        return false;
    }

    // The Motion.Player of a layer of type 3, or one particle: a whole player of its own in the original. The same object
    // whenever a script asks for it. drawToIrrlicht and drawNitro2D are missing as in Motion.Player; draw, clear and
    // calcViewParam answer that they are not implemented: a motion inside of another one is drawn by the outer one.
    class InnerMotion : public Object {
    public:
        // What a script has set and only gets back: an outer player draws with its own.
        struct Kept {
            InnerMotion *object = nullptr;
            std::map<ttstr, tTJSVariant> values;
        };
        InnerMotion(Place place, const std::shared_ptr<Kept> &kept) : Object(TJS_W("Player")), _place(std::move(place)), _kept(kept) { kept->object = this; }
        ~InnerMotion() override {
            if(const auto kept = _kept.lock(); kept && kept->object == this) kept->object = nullptr;
        }

        // They cannot be read, as those of Motion.Player.
        tjs_error PropGet(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *hint, tTJSVariant *result, iTJSDispatch2 *objthis) override {
            if(name && (TJS_strcmp(name, TJS_W("flipX")) == 0 || TJS_strcmp(name, TJS_W("flipY")) == 0)) return TJS_E_BADPARAMCOUNT;
            return Object::PropGet(flag, name, hint, result, objthis);
        }

    protected:
        bool hasMethod(const ttstr &name) const override {
            static const std::set<ttstr> known = {
                TJS_W("skipToSync"), TJS_W("stop"), TJS_W("setCameraOffset"), TJS_W("getCameraOffset"), TJS_W("releaseSyncWait"), TJS_W("setVariable"),
                TJS_W("getVariable"), TJS_W("modifyRoot"), TJS_W("setCoord"), TJS_W("setFlip"), TJS_W("setZoom"), TJS_W("setSlant"), TJS_W("getLayerNames"),
                TJS_W("progress"), TJS_W("frameProgress"), TJS_W("play"), TJS_W("clear"), TJS_W("setDrawAffineTranslateMatrix"), TJS_W("draw"),
                TJS_W("getLayerMotion"), TJS_W("getLayerGetter"), TJS_W("getLayerSetter"), TJS_W("getLayerGetterList"), TJS_W("contains"),
                TJS_W("calcViewParam"), TJS_W("getCommandList"), TJS_W("onAction"), TJS_W("onSync"), TJS_W("onGroundCorrection"), TJS_W("onFindMotion"),
                TJS_W("isExistMotion"), TJS_W("setStereovisionCameraPosition"), TJS_W("getVariableRange"),
            };
            return known.count(name) != 0;
        }
        static const std::map<ttstr, tTJSVariant> &defaults() {
            static const std::map<ttstr, tTJSVariant> d = {
                { TJS_W("priorDraw"), whole(0) }, { TJS_W("completionType"), whole(0) }, { TJS_W("cameraActive"), whole(0) }, { TJS_W("outline"), tTJSVariant() },
                { TJS_W("meshline"), tTJSVariant() }, { TJS_W("maskMode"), whole(0) }, { TJS_W("stereovisionActive"), whole(0) }, { TJS_W("useD3D"), whole(0) },
                { TJS_W("pixelateDivision"), whole(100) }, { TJS_W("meshDivisionRatio"), real(1.0) },
            };
            return d;
        }
        bool get(const ttstr &name, tTJSVariant &out) override {
            Model *m = _place.motion();
            if(!m) return out.Clear(), true;
            if(name == TJS_W("chara")) return out = text(m->charaGiven()), true;
            if(name == TJS_W("stealthChara")) return out = text(m->chara), true;
            if(name == TJS_W("motion")) return out = text(m->motionGiven()), true;
            if(name == TJS_W("stealthMotion")) return out = text(m->motion()), true;
            if(name == TJS_W("speed")) return out = real(m->speed), true;
            if(name == TJS_W("zFactor")) return out = real(m->zFactor), true;
            if(name == TJS_W("preview")) return out = whole(m->preview), true;
            if(name == TJS_W("independentLayerInherit")) return out = whole(m->independentInherit), true;
            if(name == TJS_W("syncActive")) return out = whole(m->syncActive), true;
            if(name == TJS_W("coordinate")) return out = whole(m->root().coordinate), true;
            if(name == TJS_W("transformOrder")) {
                std::vector<tTJSVariant> order;
                for(const int k : m->root().order) order.push_back(whole(k));
                return out = list(order), true;
            }
            if(name == TJS_W("colorWeight")) return out = whole(m->color()), true;
            if(name == TJS_W("resourceManager")) return out = _place.owner()->resourceManager, true;
            if(name == TJS_W("motionKey") || name == TJS_W("project")) {
                if(const auto it = kept().find(TJS_W("motionKey")); it != kept().end()) return out = it->second, true;
                return out = m->file().empty() ? tTJSVariant() : tTJSVariant(TVPGetPlacedPath(ttstr(m->file().c_str()))), true;
            }
            if(name == TJS_W("cameraPosition")) return out = list({ real(m->cameraPosition[0]), real(m->cameraPosition[1]), real(m->cameraPosition[2]) }), true;
            if(name == TJS_W("cameraTarget")) return out = list({ real(m->cameraTarget[0]), real(m->cameraTarget[1]), real(m->cameraTarget[2]) }), true;
            if(name == TJS_W("cameraFOV")) return out = real(m->cameraFOV), true;
            if(name == TJS_W("cameraAlive")) return out = whole(0), true;
            if(name == TJS_W("hasCamera")) return out = whole(m->hasCamera()), true;
            if(name == TJS_W("processedMeshVerticesNum")) return out = whole(m->processedPoints()), true;
            if(name == TJS_W("bounds")) return out = boundsOf(*m), true;
            if(name == TJS_W("variableKeys")) {
                std::set<std::string> names;
                m->variables(names);
                std::vector<tTJSVariant> keys;
                for(const auto &n : names) keys.push_back(text(n));
                return out = list(keys), true;
            }
            if(const auto d = defaults().find(name); d != defaults().end()) {
                const auto it = kept().find(name);
                return out = it != kept().end() ? it->second : d->second, true;
            }
            // visible of a player is the visibility of the branch (0x10032240)
            if(name == TJS_W("visible")) return out = whole(m->root().own.branchVisible), true;
            // on the screen, with the place of the player of the script
            const auto root = _place.owner()->rootPlace();
            const int mask = m->root().outerMask;
            Model::State s = m->root().own;
            const core::MotionPoint at = root.apply(core::MotionPoint{ s.x, s.y });
            s.x = at.x;
            s.y = at.y;
            s.angle = m->turns() ? m->angle() : s.angle + ((mask & 0x10) ? root.degrees : 0.0);
            s.flipX = s.flipX != ((mask & 4) && root.flipX);
            s.flipY = s.flipY != ((mask & 8) && root.flipY);
            if(mask & 0x20) s.zoomX *= root.scale;
            if(mask & 0x40) s.zoomY *= root.scale;
            return getClock(*m, name, out) || getState(s, name, out);
        }
        bool set(const ttstr &name, const tTJSVariant &v) override {
            Model *m = _place.motion();
            if(!m) return true;
            if(name == TJS_W("tickCount")) m->setTick(v.AsReal() * 60.0 / 1000.0);
            else if(name == TJS_W("frameTickCount")) m->setTick(v.AsReal());
            else if(name == TJS_W("speed")) m->speed = v.AsReal();
            else if(name == TJS_W("motion")) m->play(ttstr(v).AsStdString(), 0), forgetKey();
            else if(name == TJS_W("stealthMotion")) m->play(ttstr(v).AsStdString(), Model::Stealth), forgetKey();
            else if(name == TJS_W("chara")) m->setChara(ttstr(v).AsStdString());
            else if(name == TJS_W("stealthChara")) m->setChara(ttstr(v).AsStdString(), Model::Stealth);
            else if(name == TJS_W("motionKey") || name == TJS_W("project")) {
                m->setFile(v.Type() == tvtVoid ? std::string() : _place.owner()->nameOfFile(ttstr(v)));
                if(auto *values = keep()) (*values)[TJS_W("motionKey")] = v;
            } else if(name == TJS_W("zFactor")) m->setZFactor(v.AsReal());
            else if(name == TJS_W("preview")) m->preview = v.operator bool();
            else if(name == TJS_W("independentLayerInherit")) m->setIndependentInherit(v.operator bool());
            else if(name == TJS_W("syncActive")) m->syncActive = v.operator bool();
            else if(name == TJS_W("coordinate")) m->root().coordinate = static_cast<int>(v.AsInteger()), m->root().poked = true;
            else if(name == TJS_W("colorWeight")) m->setColor(static_cast<uint32_t>(v.AsInteger()));
            else if(const auto d = defaults().find(name); d != defaults().end()) {
                const bool flag = d->second.Type() == tvtInteger && name != TJS_W("completionType") && name != TJS_W("maskMode") && name != TJS_W("pixelateDivision");
                if(auto *values = keep()) (*values)[name] = flag ? whole(v.operator bool()) : v;
                return true; // nothing that shows
            }
            else if(name == TJS_W("visible")) m->root().own.branchVisible = v.operator bool();
            else if(name == TJS_W("angleDeg")) m->setAngle(v.AsReal());
            else if(name == TJS_W("angleRad")) m->setAngle(v.AsReal() * 360.0 / 6.283185307179586);
            else if(!setState(m->root().own, name, v)) return false;
            changed();
            return true;
        }
        tjs_error call(const ttstr &name, tTJSVariant &out, tjs_int count, tTJSVariant **p) override {
            Model *m = _place.motion();
            if(!m) return TJS_S_OK;
            const auto label = [&] { return ttstr(*p[0]).AsStdString(); };
            if(name == TJS_W("getLayerGetterList")) return out = layerGetterList(*m, _place), TJS_S_OK;
            if(name == TJS_W("getLayerGetter") || name == TJS_W("getLayerSetter") || name == TJS_W("getLayerMotion") ||
               name == TJS_W("getLayerNames") || name == TJS_W("play") || name == TJS_W("getVariable") || name == TJS_W("getVariableRange") ||
               name == TJS_W("isExistMotion") || name == TJS_W("progress") || name == TJS_W("frameProgress")) {
                if(count < 1) return TJS_E_BADPARAMCOUNT;
                if(name == TJS_W("getLayerGetter")) out = layerGetter(*m, _place, label());
                else if(name == TJS_W("getLayerNames")) out = layerNames(*m, label());
                else if(name == TJS_W("getLayerSetter")) out = layerSetter(*m, _place, label());
                else if(name == TJS_W("getLayerMotion")) out = layerMotion(*m, _place, label());
                else if(name == TJS_W("getVariable")) out = real(m->variableNamed(label()));
                else if(name == TJS_W("getVariableRange")) {
                    double lo = DBL_MAX, hi = -DBL_MAX;
                    m->variableRange(label(), lo, hi);
                    if(lo <= hi) out = dictionary({ { TJS_W("min"), real(lo) }, { TJS_W("max"), real(hi) } });
                } else if(name == TJS_W("isExistMotion")) {
                    core::MotionLibrary::Found found;
                    out = whole(m->world().library->findMotion(m->file(), m->chara, label(), found));
                } else if(name == TJS_W("progress") || name == TJS_W("frameProgress")) {
                    m->frameProgress(name == TJS_W("progress") ? p[0]->AsReal() * 60.0 / 1000.0 : static_cast<double>(p[0]->AsReal()));
                    changed();
                } else {
                    if(count < 2) return TJS_E_BADPARAMCOUNT;
                    m->play(label(), static_cast<int>(p[1]->AsInteger()));
                    forgetKey();
                    changed();
                }
                return TJS_S_OK;
            }
            if(name == TJS_W("setVariable")) {
                if(count < 2 || count > 3) return TJS_E_BADPARAMCOUNT;
                m->setVariable(label(), p[1]->AsReal(), count > 2 ? static_cast<int>(p[2]->AsInteger()) : 0);
                changed();
                return TJS_S_OK;
            }
            if(name == TJS_W("getCommandList")) return out = commandList(*m, _place.owner()->rootPlace()), TJS_S_OK;
            if(name == TJS_W("setCameraOffset") || name == TJS_W("setDrawAffineTranslateMatrix") || name == TJS_W("setStereovisionCameraPosition")) {
                const tjs_int need = name == TJS_W("setCameraOffset") ? 2 : name == TJS_W("setDrawAffineTranslateMatrix") ? 6 : 3;
                if(count < need) return TJS_E_BADPARAMCOUNT;
                if(need == 2) {
                    if(auto *values = keep()) (*values)[TJS_W("offset")] = dictionary({ { TJS_W("x"), real(p[0]->AsReal()) }, { TJS_W("y"), real(p[1]->AsReal()) } });
                }
                return TJS_S_OK;
            }
            if(name == TJS_W("getCameraOffset")) {
                const auto it = kept().find(TJS_W("offset"));
                return out = it != kept().end() ? it->second : dictionary({ { TJS_W("x"), real(0.0) }, { TJS_W("y"), real(0.0) } }), TJS_S_OK;
            }
            if(name == TJS_W("releaseSyncWait")) return m->releaseSync(), changed(), TJS_S_OK;
            if(name == TJS_W("modifyRoot")) return m->root().poked = true, changed(), TJS_S_OK;
            if(name == TJS_W("onFindMotion") || name == TJS_W("onGroundCorrection")) {
                if(count < (name == TJS_W("onFindMotion") ? 1 : 2)) return TJS_E_BADPARAMCOUNT;
                return out = *p[0], TJS_S_OK;
            }
            if(name == TJS_W("onAction")) return count < 2 ? TJS_E_BADPARAMCOUNT : TJS_S_OK;
            if(name == TJS_W("onSync")) return TJS_S_OK;
            if(name == TJS_W("draw") || name == TJS_W("clear") || name == TJS_W("calcViewParam")) return TJS_E_NOTIMPL;
            if(name == TJS_W("contains")) {
                if(count < 2) return TJS_E_BADPARAMCOUNT;
                return out = whole(contains(*m, _place.owner()->rootPlace(), p[0]->AsReal(), p[1]->AsReal())), TJS_S_OK;
            }
            if(name == TJS_W("stop") || name == TJS_W("skipToSync")) {
                if(name == TJS_W("stop")) m->stop();
                else m->skipToSync();
                changed();
                return TJS_S_OK;
            }
            const tjs_error error = callState(m->root().own, name, count, p);
            if(TJS_SUCCEEDED(error)) changed();
            return error;
        }

    private:
        const std::map<ttstr, tTJSVariant> &kept() const {
            static const std::map<ttstr, tTJSVariant> nothing;
            const auto kept = _kept.lock();
            return kept ? kept->values : nothing;
        }
        std::map<ttstr, tTJSVariant> *keep() {
            const auto kept = _kept.lock(); // the motion itself holds it
            return kept ? &kept->values : nullptr;
        }
        void forgetKey() {
            if(auto *values = keep()) values->erase(TJS_W("motionKey"));
        }
        tTJSVariant boundsOf(Model &m) const {
            const auto root = _place.owner()->rootPlace();
            double b[4];
            m.makeGrids();
            if(!m.playedOnce() || !m.bounds(b, [&root](const core::MotionPoint &p) { return root.apply(p); })) return dictionary({ { TJS_W("isValid"), whole(0) } });
            return dictionary({ { TJS_W("left"), real(b[0]) }, { TJS_W("top"), real(b[1]) }, { TJS_W("right"), real(b[2]) }, { TJS_W("bottom"), real(b[3]) },
                                { TJS_W("width"), real(b[2] - b[0]) }, { TJS_W("height"), real(b[3] - b[1]) }, { TJS_W("isValid"), whole(1) } });
        }
        void changed() {
            if(Player *player = _place.owner()) player->layerChanged();
        }
        Place _place;
        std::weak_ptr<Kept> _kept;
    };

    inline tTJSVariant motionObject(const Place &place) {
        Model *m = place.motion();
        if(!m) return {};
        if(!m->script) m->script = std::make_shared<InnerMotion::Kept>();
        const auto kept = std::static_pointer_cast<InnerMotion::Kept>(m->script);
        if(kept->object) return tTJSVariant(kept->object, kept->object);
        return take(new InnerMotion(place, kept));
    }

} // namespace motion::script
