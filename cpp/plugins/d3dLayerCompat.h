// SPDX-License-Identifier: GPL-3.0-or-later
//
// D3DLayer, D3DImage, D3DPicture and D3DEmotePlayer for DrawDeviceD3D, and its two pages with their transition.
//
// Adapted from plugins/DrawDeviceD3D (DrawDeviceD3D.h, DrawDeviceD3D.cpp, DrawDeviceD3D_reg.cpp, D3DEmotePlayer.h, D3DEmotePlayer.cpp)
// of https://github.com/Mikage-Next/krkrsdl3, commit 79b75ef55b823cb26b7c1fdc362e95a997b78672, which is a fork of
// https://github.com/krkrsdl3/krkrsdl3. That fork is distributed as a whole under the GNU General Public License, version 3 or (at your
// option) any later version; the code of krkrsdl3 in it keeps its own license, that of Kirikiri Z:
//   Copyright (c), W.Dee and contributors. All rights reserved. (see its file LICENSE)
// From there: the classes, their members and arguments, where the coordinates begin, what a transition does to the pages, and how
// D3DEmotePlayer stands on EmotePlayer. Written for this engine: all drawing (bitmaps of the render manager in place of its backend), who
// owns what, the order by drawPlane, frontIndex and backIndex, and D3DEmotePlayer as a script.
//
// TODO before anything with this file in it is given to others: decide about the license (GPL-3.0 for the whole program, or this file
// written anew or left out). Without this file DrawDeviceD3D still works, for it only calls D3DPages.
#pragma once
#include "ncbind.hpp"
#include "LayerIntf.h"
#include "LayerManager.h"
#include "visual/LayerTrace.h" // EffectLog.h, with D3DTrace.h
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

class DrawDeviceD3D;
class D3DLayer;

// What layers, images and pictures know of their device. It may be gone before them.
struct D3DLink {
    DrawDeviceD3D *device = nullptr;
    std::vector<D3DLayer *> layers; // in the order they were made
    void changed() const;
    void size(tjs_int &w, tjs_int &h) const;
    iTJSDispatch2 *primary() const; // the first primary layer, for a script; not counted
    tjs_int maskMode() const;
    static std::shared_ptr<D3DLink> of(iTJSDispatch2 *object); // of a device, or of the window that has it
    static std::shared_ptr<D3DLink> among(tjs_int count, tTJSVariant **param) {
        for(tjs_int i = 0; i < count; ++i)
            if(param[i]->Type() == tvtObject && param[i]->AsObjectNoAddRef())
                if(auto link = of(param[i]->AsObjectNoAddRef())) return link;
        return nullptr;
    }
};

inline bool D3DBlendOf(tjs_int type, tjs_int opacity, tTVPBBBltMethod &how) {
    switch(type) {
        case ltBinder:
        case ltOpaque: how = opacity >= 255 ? bmCopy : bmCopyOnAlpha; return true;
        case ltAlpha: how = bmAlpha; return true;
        case ltAdditive: how = bmAdd; return true;
        case ltSubtractive: how = bmSub; return true;
        case ltMultiplicative: how = bmMul; return true;
        case ltDodge: how = bmDodge; return true;
        case ltDarken: how = bmDarken; return true;
        case ltLighten: how = bmLighten; return true;
        case ltScreen: how = bmScreen; return true;
        case ltAddAlpha: how = bmAddAlpha; return true;
        case ltPsNormal: how = bmPsNormal; return true;
        case ltPsAdditive: how = bmPsAdditive; return true;
        case ltPsSubtractive: how = bmPsSubtractive; return true;
        case ltPsMultiplicative: how = bmPsMultiplicative; return true;
        case ltPsScreen: how = bmPsScreen; return true;
        case ltPsOverlay: how = bmPsOverlay; return true;
        case ltPsHardLight: how = bmPsHardLight; return true;
        case ltPsSoftLight: how = bmPsSoftLight; return true;
        case ltPsColorDodge: how = bmPsColorDodge; return true;
        case ltPsColorDodge5: how = bmPsColorDodge5; return true;
        case ltPsColorBurn: how = bmPsColorBurn; return true;
        case ltPsLighten: how = bmPsLighten; return true;
        case ltPsDarken: how = bmPsDarken; return true;
        case ltPsDifference: how = bmPsDifference; return true;
        case ltPsDifference5: how = bmPsDifference5; return true;
        case ltPsExclusion: how = bmPsExclusion; return true;
        default: how = bmAlpha; return true;
    }
}

inline tTJSNI_BaseLayer *D3DLayerOf(iTJSDispatch2 *object) {
    tTJSNI_BaseLayer *layer = nullptr;
    if(!object || TJS_FAILED(object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, reinterpret_cast<iTJSNativeInstance **>(&layer)))) return nullptr;
    return layer;
}

// The picture of a layer as it was when it was loaded; it shares the memory until the layer is drawn on again.
class D3DImage {
public:
    std::shared_ptr<D3DLink> link;
    std::shared_ptr<std::unique_ptr<tTVPBaseTexture>> sheet = std::make_shared<std::unique_ptr<tTVPBaseTexture>>(); // pictures hold it, too

    static tjs_error factory(D3DImage **result, tjs_int count, tTJSVariant **param, iTJSDispatch2 *objthis) {
        *result = new D3DImage();
        (*result)->link = D3DLink::among(count, param);
        D3DTrace::made("D3DImage", count, param, objthis); // EffectLog.h
        return TJS_S_OK;
    }
    static tjs_error load(tTJSVariant *, tjs_int count, tTJSVariant **param, D3DImage *self) {
        D3DTrace::called("D3DImage.load", count, param); // EffectLog.h
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(count < 1) return TJS_E_BADPARAMCOUNT;
        tTJSNI_BaseLayer *layer = param[0]->Type() == tvtObject ? D3DLayerOf(param[0]->AsObjectNoAddRef()) : nullptr;
        const tTVPBaseTexture *picture = layer ? layer->GetMainImage() : nullptr;
        if(layer && D3DTrace::on()) D3DTrace::count("D3DImage.load of " + std::string(LayerTrace::of(layer) == 1 ? "a figure" : LayerTrace::of(layer) ? "a copy of a figure" : "another layer")); // EffectLog.h
        if(!picture) return TJS_S_OK;
        *self->sheet = std::make_unique<tTVPBaseTexture>(*picture);
        self->loaded();
        if(self->link) self->link->changed();
        return TJS_S_OK;
    }
    void loaded() const;
    tjs_int getWidth() const { return *sheet ? static_cast<tjs_int>((*sheet)->GetWidth()) : 0; }
    tjs_int getHeight() const { return *sheet ? static_cast<tjs_int>((*sheet)->GetHeight()) : 0; }
};

// Part of an image on a D3DLayer.
class D3DPicture {
public:
    D3DLayer *layer = nullptr; // set to nullptr when that goes
    std::shared_ptr<std::unique_ptr<tTVPBaseTexture>> sheet;
    tTVPRect from{ 0, 0, 0, 0 };
    tjs_int dx = 0, dy = 0, blendMode = ltAlpha, opacity = 255;
    tjs_real x = 0, y = 0;

    ~D3DPicture();
    static tjs_error factory(D3DPicture **result, tjs_int count, tTJSVariant **param, iTJSDispatch2 *objthis);
    static tjs_error assignImageRange(tTJSVariant *, tjs_int count, tTJSVariant **param, D3DPicture *self) {
        D3DTrace::called("D3DPicture.assignImageRange", count, param); // EffectLog.h
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(count < 4) return TJS_E_BADPARAMCOUNT;
        const tjs_int l = *param[0], t = *param[1], w = *param[2], h = *param[3];
        self->from = tTVPRect(l, t, l + w, t + h);
        self->dx = count > 4 ? static_cast<tjs_int>(*param[4]) : 0, self->dy = count > 5 ? static_cast<tjs_int>(*param[5]) : 0;
        self->changed();
        return TJS_S_OK;
    }
    static tjs_error setCoord(tTJSVariant *, tjs_int count, tTJSVariant **param, D3DPicture *self) {
        D3DTrace::called("D3DPicture.setCoord", count, param); // EffectLog.h
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(count < 2) return TJS_E_BADPARAMCOUNT;
        self->x = param[0]->AsReal(), self->y = param[1]->AsReal();
        self->changed();
        return TJS_S_OK;
    }
    tjs_int getBlendMode() const { return blendMode; }
    void setBlendMode(tjs_int v) { if(blendMode != v) blendMode = v, changed(); }
    tjs_int getOpacity() const { return opacity; }
    void setOpacity(tjs_int v) { if(opacity != v) opacity = v, changed(); }

    // a, b, c, d, tx, ty: from the places of the layer to the points of the screen
    void draw(iTVPBaseBitmap *onto, const double (&m)[6]) const {
        if(!sheet || !*sheet || opacity <= 0) return;
        const tTVPBaseTexture *image = sheet->get();
        const tTVPRect whole(0, 0, static_cast<tjs_int>(image->GetWidth()), static_cast<tjs_int>(image->GetHeight()));
        tTVPRect part;
        if(!TVPIntersectRect(&part, from, whole)) return;
        const tjs_int opa = std::min<tjs_int>(opacity, 255);
        tTVPBBBltMethod how;
        D3DBlendOf(blendMode, opa, how);
        const double l = dx + x + (part.left - from.left), t = dy + y + (part.top - from.top);
        const double w = part.get_width(), h = part.get_height();
        const double left = m[0] * l + m[2] * t + m[4], top = m[1] * l + m[3] * t + m[5];
        if(m[0] == 1.0 && m[1] == 0.0 && m[2] == 0.0 && m[3] == 1.0 && left == std::floor(left) && top == std::floor(top) && std::abs(left) < 1e6 && std::abs(top) < 1e6) {
            onto->Blt(static_cast<tjs_int>(left), static_cast<tjs_int>(top), image, part, how, opa, true);
            return;
        }
        // The corners of pixels: on the graphics card AffineBlt counts from there, not from their middle. With half a pixel taken off, a picture as
        // large as the screen left the last row and the last column open.
        const tTVPPointD corners[3] = { { left, top }, { left + m[0] * w, top + m[1] * w }, { left + m[2] * h, top + m[3] * h } };
        for(const auto &c : corners)
            if(!(std::abs(c.x) < 1e6 && std::abs(c.y) < 1e6)) return;
        onto->AffineBlt(tTVPRect(0, 0, static_cast<tjs_int>(onto->GetWidth()), static_cast<tjs_int>(onto->GetHeight())), image, part, corners, how, opa, nullptr, true, stLinear);
    }

private:
    void changed() const;
};

// Pictures and figures with a matrix of their own, apart from the layers of the window. The middle of the screen is 0, 0; y grows down.
class D3DLayer {
public:
    enum { Both = 0, Front = 1, Back = 2 };
    std::shared_ptr<D3DLink> link;
    iTJSDispatch2 *object = nullptr; // it owns this one
    tjs_int drawPlane = Both, frontIndex = 0, backIndex = 0;
    double matrix[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; // row by row, a place stands before it
    // Scripts reckon the matrix in onUpdate(time). While something of the layer is new and it has not been told of the time since, the matrix is
    // that of before, or none: a small picture that is to fill the screen showed as small as it is, for a frame or, taken as the page
    // that fades out, for the whole transition. So D3DPages::settle() asks for it before the layer is drawn.
    bool stale = true, updating = false;
    std::vector<D3DPicture *> pictures;
    std::vector<iTJSDispatch2 *> canvases; // of D3DEmotePlayer, which takes them back; counted
    const std::shared_ptr<D3DLayer *> self = std::make_shared<D3DLayer *>(this); // for D3DLayerHandle; nothing once this is gone

    static tjs_error factory(D3DLayer **result, tjs_int count, tTJSVariant **param, iTJSDispatch2 *objthis) {
        auto *self = *result = new D3DLayer();
        self->object = objthis;
        if((self->link = D3DLink::among(count, param))) self->link->layers.push_back(self), self->link->changed();
        D3DTrace::made("D3DLayer", count, param, objthis); // EffectLog.h
        return TJS_S_OK;
    }
    ~D3DLayer() {
        *self = nullptr;
        for(auto *p : pictures) p->layer = nullptr;
        for(auto *c : canvases) c->Release();
        if(!link) return;
        link->layers.erase(std::remove(link->layers.begin(), link->layers.end(), this), link->layers.end());
        link->changed();
    }
    static tjs_error setMatrix(tTJSVariant *, tjs_int count, tTJSVariant **param, D3DLayer *self) {
        D3DTrace::called("D3DLayer.setMatrix", count, param); // EffectLog.h
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(count < 16) return TJS_E_BADPARAMCOUNT;
        for(int i = 0; i < 16; ++i) self->matrix[i] = param[i]->AsReal();
        self->changed();
        return TJS_S_OK;
    }
    tjs_int getDrawPlane() const { return drawPlane; }
    void setDrawPlane(tjs_int v) { drawPlane = v, changed(); }
    tjs_int getFrontIndex() const { return frontIndex; }
    void setFrontIndex(tjs_int v) { frontIndex = v, changed(); }
    tjs_int getBackIndex() const { return backIndex; }
    void setBackIndex(tjs_int v) { backIndex = v, changed(); }

    bool plainFiles() const { return PERF_SWITCH("d3dplain", 0) != 0; }
    bool lateControls() const { return PERF_SWITCH("d3dmeta", 0) != 0; }
    void changed() const { if(link) link->changed(); }
    void onScreen(double (&m)[6], tjs_int offsetX, tjs_int offsetY) const {
        tjs_int w = 0, h = 0;
        if(link) link->size(w, h);
        m[0] = matrix[0], m[1] = matrix[1], m[2] = matrix[4], m[3] = matrix[5], m[4] = matrix[12] + w * 0.5 + offsetX, m[5] = matrix[13] + h * 0.5 + offsetY;
    }
    void draw(iTVPBaseBitmap *onto, tjs_int offsetX, tjs_int offsetY) const {
        double m[6];
        onScreen(m, offsetX, offsetY);
        for(const auto *p : pictures) p->draw(onto, m);
        if(D3DTrace::on() && link) // EffectLog.h
            for(const auto *p : pictures) if(p->sheet && *p->sheet) { tjs_int w, h; link->size(w, h); tTVPRect part; if(TVPIntersectRect(&part, p->from, tTVPRect(0, 0, static_cast<tjs_int>((*p->sheet)->GetWidth()), static_cast<tjs_int>((*p->sheet)->GetHeight())))) D3DTrace::picture(std::find(link->layers.begin(), link->layers.end(), this) - link->layers.begin(), frontIndex, p->sheet->get(), part, std::hypot(m[0], m[1]), std::hypot(m[2], m[3]), w, h, p->blendMode, p->opacity); } // EffectLog.h
        for(auto *c : canvases) {
            tTJSNI_BaseLayer *layer = D3DLayerOf(c);
            const tTVPBaseTexture *picture = layer ? layer->GetMainImage() : nullptr;
            if(picture) onto->Blt(0, 0, picture, tTVPRect(0, 0, static_cast<tjs_int>(picture->GetWidth()), static_cast<tjs_int>(picture->GetHeight())), bmAlpha, 255, true);
        }
    }
    // For D3DEmotePlayer: [a, b, c, d, tx, ty, width, height, a layer to put the canvas in, maskMode], or nothing without a device. A device
    // without a window has no such layer (void): the canvas only needs one to be made, it shows by way of its D3DLayer.
    static tjs_error place(tTJSVariant *result, tjs_int count, tTJSVariant **param, D3DLayer *self) {
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(!result) return TJS_S_OK;
        result->Clear();
        iTJSDispatch2 *parent = self->link ? self->link->primary() : nullptr;
        if(D3DTrace::on()) D3DTrace::count(std::string("figure ") + (count < 1 ? "placed" : static_cast<tjs_int>(*param[0]) == 2 ? "asked for a hit" : static_cast<tjs_int>(*param[0]) ? "drawn" : "not drawn, hidden") + (!self->link || !self->link->device ? ", no device" : parent ? ", device with primary layers" : ", device without primary layers")); // EffectLog.h
        if(!self->link || !self->link->device) return TJS_S_OK;
        double m[6];
        self->onScreen(m, 0, 0);
        tjs_int w, h;
        self->link->size(w, h);
        const tTJSVariant values[] = { m[0], m[1], m[2], m[3], m[4], m[5], w, h, parent ? tTJSVariant(parent, parent) : tTJSVariant(), self->link->maskMode() };
        iTJSDispatch2 *array = TJSCreateArrayObject();
        for(int i = 0; i < 10; ++i) {
            tTJSVariant v(values[i]);
            array->PropSetByNum(TJS_MEMBERENSURE, i, &v, array);
        }
        *result = tTJSVariant(array, array);
        array->Release();
        return TJS_S_OK;
    }
    // (canvas, whether it shows)
    static tjs_error figure(tTJSVariant *, tjs_int count, tTJSVariant **param, D3DLayer *self) {
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(count < 2) return TJS_E_BADPARAMCOUNT;
        iTJSDispatch2 *canvas = param[0]->AsObjectNoAddRef();
        if(!canvas) return TJS_E_INVALIDPARAM;
        const auto at = std::find(self->canvases.begin(), self->canvases.end(), canvas);
        if(param[1]->operator bool()) {
            if(at == self->canvases.end()) self->canvases.push_back(canvas), canvas->AddRef();
        } else if(at != self->canvases.end()) self->canvases.erase(at), canvas->Release();
        if(self->link) D3DTrace::canvas(D3DLayerOf(canvas), std::find(self->link->layers.begin(), self->link->layers.end(), self) - self->link->layers.begin(), self->drawPlane, self->frontIndex, self->backIndex); // EffectLog.h
        self->changed();
        return TJS_S_OK;
    }
};

inline void D3DPicture::changed() const {
    if(!layer) return;
    layer->stale = layer->stale || !layer->updating;
    layer->changed();
}
inline void D3DImage::loaded() const {
    if(link) for(auto *l : link->layers)
        for(const auto *p : l->pictures) if(p->sheet == sheet && !l->updating) l->stale = true;
}
inline D3DPicture::~D3DPicture() {
    if(!layer) return;
    layer->pictures.erase(std::remove(layer->pictures.begin(), layer->pictures.end(), this), layer->pictures.end());
    layer->changed();
}
inline tjs_error D3DPicture::factory(D3DPicture **result, tjs_int count, tTJSVariant **param, iTJSDispatch2 *objthis) {
    auto *self = *result = new D3DPicture();
    for(tjs_int i = 0; i < count; ++i) {
        iTJSDispatch2 *o = param[i]->Type() == tvtObject ? param[i]->AsObjectNoAddRef() : nullptr;
        if(!o) continue;
        if(auto *layer = ncbInstanceAdaptor<D3DLayer>::GetNativeInstance(o)) {
            if(!self->layer) (self->layer = layer)->pictures.push_back(self);
        } else if(auto *image = ncbInstanceAdaptor<D3DImage>::GetNativeInstance(o)) self->sheet = image->sheet;
    }
    self->changed();
    D3DTrace::made("D3DPicture", count, param, objthis); // EffectLog.h
    return TJS_S_OK;
}

// What a script gives to ordinary layers when it draws by way of the device; of use for primary layers.
class LayerOfD3D {
public:
    explicit LayerOfD3D(iTJSDispatch2 *layer) : _layer(layer) {}
    tjs_int drawPlane = D3DLayer::Both, frontIndex = 0, backIndex = 0;
    tjs_int getDrawPlane() const { return drawPlane; }
    void setDrawPlane(tjs_int v) { drawPlane = v, changed("drawPlane", v); }
    tjs_int getFrontIndex() const { return frontIndex; }
    void setFrontIndex(tjs_int v) { frontIndex = v, changed("frontIndex", v); }
    tjs_int getBackIndex() const { return backIndex; }
    void setBackIndex(tjs_int v) { backIndex = v, changed("backIndex", v); }

private:
    void changed(const char *what, tjs_int v) const {
        tTJSNI_BaseLayer *layer = D3DLayerOf(_layer);
        const bool primary = layer && layer->IsPrimary();
        D3DTrace::set("Layer", what, v, primary ? "primary" : "not primary"); // EffectLog.h
        if(primary) layer->Update(false);
    }
    iTJSDispatch2 *const _layer;
};

// The two pages of a device: what lies on which, and going from one to the other. The front page shows, and while a transition goes on the
// back page. The script turns transState from 1 down to 0 meanwhile, and after stopTransition() gives everything the other drawPlane, so the
// device itself must not change the page. (The source of this file does for primary layers, which it knows only by number.)
class D3DPages {
public:
    std::shared_ptr<D3DLink> link = std::make_shared<D3DLink>();
    tjs_int offsetX = 0, offsetY = 0;
    tjs_real transState = 1.0;

    struct Piece {
        tjs_int index;
        int floor; // with the same index: 0 layers of Direct3D, 1 primary layers
        size_t at;
    };
    // The pieces that show, the lowest first. visible(i) of primary layers. front: those of the front page also while the page turns.
    template <typename Visible, typename Primary>
    std::vector<Piece> pieces(size_t managers, Visible &&visible, Primary &&primary, bool front = false) const {
        std::vector<Piece> list;
        const bool back = _turning && !front;
        const auto shows = [&](tjs_int plane) { return plane != (back ? D3DLayer::Front : D3DLayer::Back); };
        for(size_t i = 0; i < link->layers.size(); ++i) {
            const auto *l = link->layers[i];
            if(shows(l->drawPlane)) list.push_back({ back ? l->backIndex : l->frontIndex, 0, i });
        }
        const auto own = [&](size_t i) {
            const tTJSNI_BaseLayer *layer = primary(i);
            iTJSDispatch2 *owner = layer ? layer->GetOwnerNoAddRef() : nullptr;
            return owner ? ncbInstanceAdaptor<LayerOfD3D>::GetNativeInstance(owner) : nullptr;
        };
        bool paged = false;
        for(size_t i = 0; i < managers; ++i) paged = paged || (own(i) && own(i)->drawPlane != D3DLayer::Both);
        for(size_t i = 0; i < managers; ++i) {
            const LayerOfD3D *l = visible(i) ? own(i) : nullptr;
            const tjs_int plane = l ? l->drawPlane : D3DLayer::Both, index = l ? (back ? l->backIndex : l->frontIndex) : 0;
            if(!visible(i) || !shows(plane)) continue;
            // With pages the first one is only what every window needs, white from the start: as in the source of this file it does not show.
            if(paged && i == 0 && plane == D3DLayer::Both && index == 0) continue;
            list.push_back({ index, 1, i });
        }
        std::stable_sort(list.begin(), list.end(), [](const Piece &a, const Piece &b) { return a.index != b.index ? a.index < b.index : a.floor < b.floor; });
        return list;
    }
    bool turning() const { return _turning; }
    void start(const iTVPBaseBitmap *now) {
        _before = now ? std::make_unique<tTVPBaseTexture>(*now) : nullptr;
        _turning = true, transState = 1.0;
    }
    void stop() {
        _turning = false, transState = 1.0;
        _before.reset();
    }
    // The page that was left fades over the one that comes.
    void fade(iTVPBaseBitmap *onto) const {
        if(!_turning || !_before || _before->GetWidth() != onto->GetWidth() || _before->GetHeight() != onto->GetHeight()) return;
        const tjs_int opacity = static_cast<tjs_int>(std::clamp<tjs_real>(transState, 0.0, 1.0) * 255.0 + 0.5);
        if(opacity) onto->Blt(0, 0, _before.get(), tTVPRect(0, 0, static_cast<tjs_int>(onto->GetWidth()), static_cast<tjs_int>(onto->GetHeight())), bmCopy, opacity, true);
    }
    // Before anything is drawn: those that have changed since they were told of the time are told that none has passed.
    void settle() const {
        if(!_telling && std::any_of(link->layers.begin(), link->layers.end(), [](const auto *l) { return l->stale; })) update(tTJSVariant(static_cast<tjs_int>(0)), true);
    }
    // Every layer that has onUpdate(time) is told.
    void update(const tTJSVariant &time, bool staleOnly = false) const {
        const bool before = std::exchange(_telling, true);
        const auto layers = link->layers; // a script may make or drop some meanwhile
        for(auto *l : layers) {
            if(std::find(link->layers.begin(), link->layers.end(), l) == link->layers.end() || !l->object || (staleOnly && !l->stale)) continue;
            l->stale = false, l->updating = true;
            iTJSDispatch2 *o = l->object;
            o->AddRef();
            try {
                tTJSVariant t(time), *param[] = { &t };
                o->FuncCall(0, TJS_W("onUpdate"), nullptr, nullptr, 1, param, o);
            } catch(...) { // as in the source of this file: the others go on
                D3DTrace::count("D3DLayer.onUpdate throws"); // EffectLog.h
            }
            if(std::find(link->layers.begin(), link->layers.end(), l) != link->layers.end()) l->updating = false;
            o->Release();
        }
        _telling = before;
    }

private:
    mutable bool _telling = false;
    bool _turning = false;
    std::unique_ptr<tTVPBaseTexture> _before;
};

// What a D3DEmotePlayer knows of its layer. Scripts keep the figure in the layer and only forget both when another one takes their place, so the
// figure must not keep the layer: with a reference to it neither ever ended, and each candidate of photo mode stayed on the screen.
class D3DLayerHandle {
public:
    std::shared_ptr<D3DLayer *> to;
    static tjs_error factory(D3DLayerHandle **result, tjs_int count, tTJSVariant **param, iTJSDispatch2 *) {
        auto *made = *result = new D3DLayerHandle();
        iTJSDispatch2 *o = count > 0 && param[0]->Type() == tvtObject ? param[0]->AsObjectNoAddRef() : nullptr;
        if(auto *layer = o ? ncbInstanceAdaptor<D3DLayer>::GetNativeInstance(o) : nullptr) made->to = layer->self;
        return TJS_S_OK;
    }
    D3DLayer *layer() const { return to ? *to : nullptr; }
    static tjs_error place(tTJSVariant *result, tjs_int count, tTJSVariant **param, D3DLayerHandle *self) {
        if(result) result->Clear();
        return self && self->layer() ? D3DLayer::place(result, count, param, self->layer()) : TJS_S_OK;
    }
    static tjs_error figure(tTJSVariant *result, tjs_int count, tTJSVariant **param, D3DLayerHandle *self) {
        return self && self->layer() ? D3DLayer::figure(result, count, param, self->layer()) : TJS_S_OK;
    }
    bool plainFiles() const { return layer() && layer()->plainFiles(); }
    bool lateControls() const { return layer() && layer()->lateControls(); }
};
NCB_REGISTER_CLASS(D3DLayerHandle) {
    Factory(&Class::factory);
    RawCallback(TJS_W("__place"), &Class::place, 0);
    RawCallback(TJS_W("__figure"), &Class::figure, 0);
    Property(TJS_W("__plainFiles"), &Class::plainFiles, 0);
    Property(TJS_W("__lateControls"), &Class::lateControls, 0);
}

NCB_REGISTER_CLASS(D3DLayer) {
    Factory(&Class::factory);
    RawCallback(TJS_W("missing"), &D3DTrace::missing, 0); // EffectLog.h
    RawCallback(TJS_W("setMatrix"), &Class::setMatrix, 0);
    Property(TJS_W("drawPlane"), &Class::getDrawPlane, &Class::setDrawPlane);
    Property(TJS_W("frontIndex"), &Class::getFrontIndex, &Class::setFrontIndex);
    Property(TJS_W("backIndex"), &Class::getBackIndex, &Class::setBackIndex);
    Variant(TJS_W("DrawPlaneBoth"), static_cast<tjs_int>(Class::Both));
    Variant(TJS_W("DrawPlaneFront"), static_cast<tjs_int>(Class::Front));
    Variant(TJS_W("DrawPlaneBack"), static_cast<tjs_int>(Class::Back));
    Property(TJS_W("__plainFiles"), &Class::plainFiles, 0);
    Property(TJS_W("__lateControls"), &Class::lateControls, 0);
    RawCallback(TJS_W("__place"), &Class::place, 0);
    RawCallback(TJS_W("__figure"), &Class::figure, 0);
}

NCB_REGISTER_CLASS(D3DImage) {
    Factory(&Class::factory);
    RawCallback(TJS_W("missing"), &D3DTrace::missing, 0); // EffectLog.h
    RawCallback(TJS_W("load"), &Class::load, 0);
    Property(TJS_W("width"), &Class::getWidth, 0);
    Property(TJS_W("height"), &Class::getHeight, 0);
}

NCB_REGISTER_CLASS(D3DPicture) {
    Factory(&Class::factory);
    RawCallback(TJS_W("missing"), &D3DTrace::missing, 0); // EffectLog.h
    RawCallback(TJS_W("assignImageRange"), &Class::assignImageRange, 0);
    RawCallback(TJS_W("setCoord"), &Class::setCoord, 0);
    Property(TJS_W("blendMode"), &Class::getBlendMode, &Class::setBlendMode);
    Property(TJS_W("opacity"), &Class::getOpacity, &Class::setOpacity);
}

NCB_GET_INSTANCE_HOOK(LayerOfD3D) {
    NCB_GET_INSTANCE_HOOK_CLASS() {}
    ~NCB_GET_INSTANCE_HOOK_CLASS() {}
    NCB_INSTANCE_GETTER(objthis) {
        ClassT *own = GetNativeInstance(objthis);
        if(!own) SetNativeInstance(objthis, own = new ClassT(objthis));
        return own;
    }
};
NCB_ATTACH_CLASS_WITH_HOOK(LayerOfD3D, Layer) {
    Property(TJS_W("drawPlane"), &Class::getDrawPlane, &Class::setDrawPlane);
    Property(TJS_W("frontIndex"), &Class::getFrontIndex, &Class::setFrontIndex);
    Property(TJS_W("backIndex"), &Class::getBackIndex, &Class::setBackIndex);
}

// D3DEmotePlayer: Motion.EmotePlayer, on a canvas as large as the screen that its D3DLayer lays over its pictures. Time is counted in frames
// of 1/60 s. D3D: the device by itself, without a window, for pictures of a scene.
static const char *const D3DEmotePlayerScript = R"TJS(
class D3DEmotePlayer {
    var _layer, _manager, _player, _canvas, _shown = false, _main, _metadata;
    var __textures = 0; // made ready by load()
    var smoothing = true, meshDivisionRatio = 1.0, bustScale = 1.0, hairScale = 1.0, partsScale = 1.0;
    function D3DEmotePlayer(layer, manager = void) {
        _layer = new global.D3DLayerHandle(layer);
        _manager = manager === void ? new global.Motion.ResourceManager(global.Window.mainWindow, 64 * 1024 * 1024) : manager;
        _player = new global.Motion.EmotePlayer(_manager);
        _player.completionType = 1;
    }
    function finalize() {
        if(_canvas !== void) { _layer.__figure(_canvas, false); if(isvalid _canvas) invalidate _canvas; }
        if(_player !== void && isvalid _player) invalidate _player;
    }
    function load(files*) {
        for(var i = 0; i < files.count; i++) {
            files[i] = _richer(files[i]);
            var file = _manager.load(files[i]), metadata = file === void || file === null ? void : file.metadata;
            if(metadata === void || metadata === null) continue;
            if(_main !== void) _more(metadata);
            else if(typeof metadata.base == "Object" && metadata.base !== null) { _main = files[i]; _metadata = metadata; }
        }
        _start();
        for(var i = 0; i < files.count; i++) __textures += _player.__prepareTextures(files[i]);
    }
    // Not in the source of this file, and off: debug.krkr2.d3dplain 1 opens NAME where a script asks for dx_NAME and both are there. It was a
    // way around the packed meshes (meshCombinator) of dx_NAME, before core/MotionPlayer.h knew them.
    function _richer(name) {
        var file = global.Storages.extractStorageName(name).toLowerCase();
        if(file.substr(0, 3) != "dx_" || !_layer.__plainFiles) return name;
        var plain = file.substr(3), place = global.Storages.getPlacedPath(plain);
        return place != "" && global.Storages.extractStorageName(place).toLowerCase() == plain ? plain : name;
    }
    function _start() {
        if(_main === void) return;
        // The files of a figure can all have a motion of the same name to start with, and only that of the first one goes by way of the
        // window that some figures are cut to. Without its key the first file by name would be asked.
        _player.motionKey = _main;
        _player.chara = _metadata.base.chara;
        _player.play(_metadata.base.motion, global.Motion.PlayFlagForce);
        _player.initPhysics(_whole(_metadata));
    }
    // The controls (eyes, transitions, physics, scale and so on) are those of the file whose motion is played, as in the source of this file, and as
    // scripts did it for Motion.EmotePlayer in the one case that logs tell apart (inferred: drawdeviceD3D.dll itself was never asked). Files of one figure differ in them: with those of the last one a blink of 8 frames took 24, and the eye
    // stayed nearly shut for so much longer. Timelines that only other files have are kept, which is not known of the original.
    // debug.krkr2.d3dmeta 1: the controls of the last file, as it was before.
    function _more(metadata) {
        var late = _layer.__lateControls, has = typeof metadata.eyeControl == "Object", all = [], known = %[], together = %[];
        if(late && !has) return;
        for(var k = 0; k < 2; k++) {
            var list = (late == !k ? metadata : _metadata).timelineControl;
            if(typeof list != "Object" || list === null) continue;
            for(var i = 0; i < list.count; i++) if(known[list[i].label] === void) { known[list[i].label] = true; all.add(list[i]); }
        }
        // A file without any controls takes those of the first one that has some.
        (global.Dictionary.assign incontextof together)(late || (has && typeof _metadata.eyeControl != "Object") ? metadata : _metadata);
        together.timelineControl = all;
        together.base = _metadata.base;
        _metadata = together;
    }
    // initPhysics() of the original throws without one of these lists; a figure that has none of what is in it shows all the same.
    function _whole(metadata) {
        var names = ["bustControl", "hairControl", "partsControl", "eyeControl", "eyebrowControl", "mouthControl", "transitionControl", "clampControl", "mirrorControl", "timelineControl"], full;
        for(var i = 0; i < names.count; i++) {
            var list = metadata[names[i]];
            if(typeof list == "Object" && list !== null) continue;
            if(full === void) { full = %[]; (global.Dictionary.assign incontextof full)(metadata); }
            full[names[i]] = names[i] == "mirrorControl" ? %[] : [];
        }
        return full === void ? metadata : full;
    }
    function _draw() {
        var p = _layer.__place(_shown ? 1 : 0);
        if(p === void) return;
        if(_player.__maskMode != p[9]) _player.__maskMode = p[9];
        if(_canvas !== void && (!isvalid _canvas || _canvas.imageWidth != p[6] || _canvas.imageHeight != p[7])) { _layer.__figure(_canvas, false); if(isvalid _canvas) invalidate _canvas; _canvas = void; }
        if(!_shown) { if(_canvas !== void) _layer.__figure(_canvas, false); return; }
        if(_canvas === void) {
            var root = p[8];
            if(root === void) { try { root = global.Window.mainWindow.primaryLayer; } catch(e) { return; } }
            _canvas = new global.Layer(root.window, root); _canvas.setImageSize(p[6], p[7]); _canvas.setSizeToImageSize(); _canvas.type = global.ltAlpha; _canvas.visible = false; }
        _canvas.fillRect(0, 0, p[6], p[7], 0);
        _player.setDrawAffineTranslateMatrix(p[0], p[1], p[2], p[3], p[4], p[5]);
        _player.draw(_canvas);
        _layer.__figure(_canvas, true);
    }
    function show() { _shown = true; }
    function hide() { _shown = false; _draw(); }
    function clone(layer) {
        var other = new global.D3DEmotePlayer(layer, _manager);
        other._main = _main; other._metadata = _metadata; other._shown = _shown;
        other._start();
        other._player.speed = _player.speed;
        other._player.unserialize(_player.serialize());
        other.smoothing = smoothing; other.meshDivisionRatio = meshDivisionRatio; other.bustScale = bustScale; other.hairScale = hairScale; other.partsScale = partsScale;
        return other;
    }
    function skip() { _player.skip(); }
    function pass() { _player.pass(); }
    function progress(frames) {
        _player.meshDivisionRatio = meshDivisionRatio; _player.bustScale = bustScale; _player.hairScale = hairScale; _player.partsScale = partsScale;
        _player.progress(frames * 1000.0 / 60.0);
        _draw();
    }
    function setCoord(x, y, z = 0, time = 0) { _player.setCoord(x, y, time); }
    function setRot(angle, time = 0, easing = 0) { _player.setRotate(angle, time, easing); }
    function setScale(scale, time = 0, easing = 0) { _player.setScale(scale, time, easing); }
    // 0xRRGGBBAA here, 0x808080FF for nothing: what scripts give (0x808080FF, 0x6060A0FF) has the alpha last. Motion.EmotePlayer has it first, as
    // emoteplayer.dll answers. Taken for that, a figure of the usual colour was half clear and pale. (The source of this file says alpha first.)
    function setColor(color, time = 0, easing = 0) { color = (int)color; _player.setColor((color & 0xFF) << 24 | color >> 8 & 0xFFFFFF, time, easing); }
    function setVariable(name, value, time = 0, easing = 0) { _player.setVariable(name, value, time, easing); }
    function getVariable(name) { return _player.getVariable(name); }
    function startWind(start, goal, speed, powMin, powMax) { _player.startWind(start, goal, speed, powMin, powMax); }
    function stopWind() { _player.stopWind(); }
    function contains(label, x, y) { return _shown && _player.contains(label, x, y); }
    function hitTest(label, x, y) {
        var p = _layer.__place(2); if(p === void) return false;
        var det = p[0] * p[3] - p[1] * p[2]; if(!det) return false;
        x -= p[4]; y -= p[5];
        return contains(label, (p[3] * x - p[2] * y) / det, (p[0] * y - p[1] * x) / det);
    }
    function playTimeline(name, flags = 0) { _player.playTimeline(name, flags); }
    function stopTimeline(name = "") { _player.stopTimeline(name); }
    function fadeOutTimeline(name, time = 0, easing = 0) { _player.fadeOutTimeline(name, time, easing); }
    function setTimelineBlendRatio(name, ratio, time = 0, easing = 0, stop = 0) { _player.setTimelineBlendRatio(name, ratio, time, easing, stop); }
    function isTimelinePlaying(name) { return _player.isTimelinePlaying(name); }
    function getTimelineBlendRatio(name) { return _player.getTimelineBlendRatio(name); }
    function countMainTimelines() { return _player.getMainTimelineLabelList().count; }
    function getMainTimelineLabelAt(i) { return _player.getMainTimelineLabelList()[i]; }
    function countDiffTimelines() { return _player.getDiffTimelineLabelList().count; }
    function getDiffTimelineLabelAt(i) { return _player.getDiffTimelineLabelList()[i]; }
    function countPlayingTimelines() { return _player.getPlayingTimelineInfoList().count; }
    function getPlayingTimelineLabelAt(i) { return _player.getPlayingTimelineInfoList()[i].label; }
    function getPlayingTimelineFlagsAt(i) { return _player.getPlayingTimelineInfoList()[i].flags; }
    property animating { getter { return _player.animating; } setter(v) {} }
}
class D3D extends DrawDeviceD3D {
    function D3D(width, height) { super.DrawDeviceD3D(width, height); }
    function finalize() { super.finalize(...); }
}
)TJS";
