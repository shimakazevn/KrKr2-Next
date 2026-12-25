// DrawDeviceD3D of drawdeviceD3D.dll: a draw device that lays several primary layers over each other in one window. The names and what
// they do are those of the public manual of that plugin (krkr2, src/plugins/win32/drawdeviceD3D/manual.tjs); there is no Direct3D
// here, the pictures are composed by the render manager of the engine and shown as those of the device of every window.
//
// - A window that takes this device shows all primary layers that are made afterwards, the first one lowest, on black.
// - Each is stretched over the whole picture of width x height, whatever its own size, and covers by its alpha.
// - The mouse and the keys go to the first one, in its own size.
//
// Later versions of the plugin than the one with the manual have more. What is here of them, because a game asks for it while it
// starts, by their names in other open versions and by what the game can be seen to do with them:
// - clearColor: 0xAARRGGBB, what lies below all layers.
// - forceRenderTexture: always by way of a picture of its own, also when one layer alone would do.
// - checkEnable(name): whether a part of the device works here. "emote" are figures that the device draws itself (D3DEmotePlayer);
//   without that class the answer is no, and figures are drawn on layers by motionplayer.dll.
// - what has to do with D3DLayer and the two pages: d3dLayerCompat.h.
#include "ncbind.hpp"
#include "DrawDevice.h"
#include "LayerIntf.h"
#include "LayerManager.h"
#include "WindowIntf.h"
#include "WindowImpl.h"
#include "visual/PerfSwitch.h"
#include "visual/FilmLayers.h"
#include "visual/D3DTrace.h" // EffectLog.h
#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#define NCB_MODULE_NAME TJS_W("drawdeviceD3D.dll")
#include "d3dLayerCompat.h" // GPL-3.0-or-later, see there

extern bool TVPWindowPictureChanged;

class DrawDeviceD3D : public tTVPDrawDevice {
    typedef tTVPDrawDevice inherited;

public:
    DrawDeviceD3D(tjs_int w, tjs_int h) : _width(w), _height(h) { _pages.link->device = this; }
    ~DrawDeviceD3D() override { _pages.link->device = nullptr; }
    const std::shared_ptr<D3DLink> &link() const { return _pages.link; }
    void redraw() { changed(); }

    static tjs_error factory(DrawDeviceD3D **result, tjs_int count, tTJSVariant **param, iTJSDispatch2 *objthis) {
        if(count < 2) return TJS_E_BADPARAMCOUNT;
        *result = new DrawDeviceD3D(static_cast<tjs_int>(*param[0]), static_cast<tjs_int>(*param[1]));
        D3DTrace::watch(objthis); // EffectLog.h
        return TJS_S_OK;
    }

    // ---- what a script sees
    static tjs_error getInterface(tTJSVariant *result, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<DrawDeviceD3D>::GetNativeInstance(objthis);
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(result) *result = reinterpret_cast<tjs_int64>(static_cast<iTVPDrawDevice *>(self));
        return TJS_S_OK;
    }
    tjs_int getWidth() const { return _width; }
    void setWidth(tjs_int v) { setSize(v, _height); }
    tjs_int getHeight() const { return _height; }
    void setHeight(tjs_int v) { setSize(_width, v); }
    void setSize(tjs_int w, tjs_int h) {
        _width = w, _height = h;
        iTVPWindow *window = open();
        if(!window) return;
        window->NotifySrcResize();
        changed();
    }
    tjs_int getDestWidth() const { return DestRect.get_width(); }
    tjs_int getDestHeight() const { return DestRect.get_height(); }
    bool getDefaultVisible() const { return _defaultVisible; }
    void setDefaultVisible(bool v) { _defaultVisible = v; }
    bool getVisible(tjs_int id) const { return id >= 0 && static_cast<size_t>(id) < _visible.size() && _visible[id]; }
    void setVisible(tjs_int id, bool v) {
        if(id < 0 || static_cast<size_t>(id) >= _visible.size() || _visible[id] == static_cast<char>(v)) return;
        _visible[id] = v;
        changed();
    }
    tjs_int64 getClearColor() const { return _clear; }
    void setClearColor(tjs_int64 v) {
        if(_clear == static_cast<tjs_uint32>(v)) return;
        _clear = static_cast<tjs_uint32>(v);
        changed();
    }
    bool getForceRenderTexture() const { return _always; }
    void setForceRenderTexture(bool v) {
        if(_always == v) return;
        _always = v;
        changed();
    }
    bool checkEnable(ttstr name) const {
        const bool yes = name == TJS_W("emote") && has(TJS_W("D3DEmotePlayer")) && PERF_SWITCH("d3demote", 1); // debug.krkr2.d3demote 0: figures on layers
        D3DTrace::asked(name, yes); // EffectLog.h
        return yes;
    }
    // ---- pages and layers of Direct3D
    tjs_int getLayerManagerIndex() const { return static_cast<tjs_int>(PrimaryLayerManagerIndex); }
    void setLayerManagerIndex(tjs_int i) {
        ++_indexSets; // EffectLog.h
        D3DTrace::set("DrawDeviceD3D", "layerManagerIndex", i, i >= 0 && static_cast<size_t>(i) < Managers.size() ? "taken" : "NO SUCH LAYER"); // EffectLog.h
        if(i >= 0 && static_cast<size_t>(i) < Managers.size()) PrimaryLayerManagerIndex = static_cast<size_t>(i);
    }
    tjs_int getMaskMode() const { return _maskMode; } // Motion.MaskModeStencil or MaskModeAlpha, for the figures
    void setMaskMode(tjs_int v) {
        _maskMode = v;
        changed();
        D3DTrace::set("DrawDeviceD3D", "maskMode", v, "kept"); // EffectLog.h
    }
    tjs_real getTransState() const { return _pages.transState; }
    void setTransState(tjs_real v) {
        _pages.transState = v;
        if(_pages.turning()) changed();
    }
    void setOffset(tjs_int x, tjs_int y) {
        _pages.offsetX = x, _pages.offsetY = y;
        changed();
    }
    void recreate() {
        _pages.stop();
        changed();
    }
    static tjs_error update(tTJSVariant *, tjs_int count, tTJSVariant **param, DrawDeviceD3D *self) {
        D3DTrace::called("DrawDeviceD3D.update", count, param); // EffectLog.h
        if(!self) return TJS_E_NATIVECLASSCRASH;
        self->_pages.update(count > 0 ? *param[0] : tTJSVariant(0));
        self->changed();
        return TJS_S_OK;
    }
    static tjs_error startTransition(tTJSVariant *, tjs_int count, tTJSVariant **param, DrawDeviceD3D *self) {
        D3DTrace::called("DrawDeviceD3D.startTransition", count, param); // EffectLog.h
        if(count > 0) D3DTrace::transition(*param[0]); // EffectLog.h
        if(!self) return TJS_E_NATIVECLASSCRASH;
        self->Update();
        self->_pages.start(self->compose());
        self->changed();
        return TJS_S_OK;
    }
    static tjs_error stopTransition(tTJSVariant *, tjs_int count, tTJSVariant **param, DrawDeviceD3D *self) {
        D3DTrace::called("DrawDeviceD3D.stopTransition", count, param); // EffectLog.h
        if(!self) return TJS_E_NATIVECLASSCRASH;
        self->_pages.stop();
        self->changed();
        return TJS_S_OK;
    }
    // capture(layer, limit): what lies on the front page below that frontIndex, pictures, figures and primary layers alike; 0 is no limit.
    // A game asks for 5000003 where its uppermost primary layer has that index (all but that one), and for 99999999 of a device
    // without a window. The layers are told of a step of no time first, so that they stand where they belong.
    static tjs_error capture(tTJSVariant *, tjs_int count, tTJSVariant **param, DrawDeviceD3D *self) {
        D3DTrace::called("DrawDeviceD3D.capture", count, param); // EffectLog.h
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(count < 1) return TJS_E_BADPARAMCOUNT;
        tTJSNI_BaseLayer *layer = param[0]->Type() == tvtObject ? D3DLayerOf(param[0]->AsObjectNoAddRef()) : nullptr;
        if(!layer) return TJS_S_OK;
        const tjs_int limit = count > 1 ? static_cast<tjs_int>(*param[1]) : 0;
        self->_pages.update(tTJSVariant(static_cast<tjs_int>(0)));
        D3DTrace::count("capture below " + std::to_string(limit) + " of P=" + std::to_string(self->Managers.size()) + " L=" + std::to_string(self->_pages.link->layers.size())); // EffectLog.h
        self->Update();
        if(iTVPBaseBitmap *picture = self->compose(true, limit)) layer->AssignMainImageWithUpdate(picture);
        self->_laid = false; // that was not the picture of the screen
        return TJS_S_OK;
    }
    static tjs_error setScreenRect(tTJSVariant *, tjs_int count, tTJSVariant **param, DrawDeviceD3D *) { // the window decides where the picture goes
        D3DTrace::called("DrawDeviceD3D.setScreenRect", count, param); // EffectLog.h
        return TJS_S_OK;
    }
    static tjs_error getModule(tTJSVariant *result, tjs_int count, tTJSVariant **param, DrawDeviceD3D *self) {
        D3DTrace::called("DrawDeviceD3D.getModule", count, param); // EffectLog.h
        if(!result) return TJS_S_OK;
        result->Clear();
        if(!self || count < 1 || !self->checkEnable(*param[0])) return TJS_S_OK;
        if(self->_module.Type() != tvtObject) {
            iTJSDispatch2 *module = TJSCreateDictionaryObject();
            tTJSVariant mode(self->_maskMode);
            module->PropSet(TJS_MEMBERENSURE, TJS_W("maskMode"), nullptr, &mode, module);
            self->_module = tTJSVariant(module, module);
            module->Release();
        }
        *result = self->_module;
        return TJS_S_OK;
    }
    static tjs_error getPrimaryLayers(tTJSVariant *result, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<DrawDeviceD3D>::GetNativeInstance(objthis);
        if(!self) return TJS_E_NATIVECLASSCRASH;
        std::vector<iTJSDispatch2 *> list;
        for(auto *m : self->Managers)
            if(const auto *layer = m->GetPrimaryLayer()) list.push_back(layer->GetOwnerNoAddRef());
        return listed(result, list);
    }
    static tjs_error getChildren(tTJSVariant *result, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<DrawDeviceD3D>::GetNativeInstance(objthis);
        if(!self) return TJS_E_NATIVECLASSCRASH;
        std::vector<iTJSDispatch2 *> list;
        D3DTrace::count("DrawDeviceD3D.children asked for"); // EffectLog.h
        for(auto *l : self->_pages.link->layers) list.push_back(l->object);
        return listed(result, list);
    }
    static tjs_error press(tTJSVariant *, tjs_int count, tTJSVariant **param, iTJSDispatch2 *objthis) { // EffectLog.h: for tests, a click by the places of the primary layer
        auto *self = ncbInstanceAdaptor<DrawDeviceD3D>::GetNativeInstance(objthis); // EffectLog.h
        if(!self || count < 2) return TJS_E_BADPARAMCOUNT; // EffectLog.h
        tjs_int x = *param[0], y = *param[1]; // EffectLog.h
        if(!self->TransformFromPrimaryLayerManager(x, y)) return TJS_S_OK; // EffectLog.h
        self->OnMouseMove(x, y, 0), self->OnMouseDown(x, y, mbLeft, 0), self->OnMouseUp(x, y, mbLeft, 0), self->OnClick(x, y); // EffectLog.h: as EngineLoop.cpp does
        return TJS_S_OK; // EffectLog.h
    } // EffectLog.h
    // For tests: what is shown, as the picture of a layer. Not in the original.
    static tjs_error copyTo(tTJSVariant *, tjs_int count, tTJSVariant **param, iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<DrawDeviceD3D>::GetNativeInstance(objthis);
        if(!self) return TJS_E_NATIVECLASSCRASH;
        if(count < 1) return TJS_E_BADPARAMCOUNT;
        iTJSDispatch2 *object = param[0]->AsObjectNoAddRef();
        tTJSNI_BaseLayer *layer = nullptr;
        if(!object || TJS_FAILED(object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, reinterpret_cast<iTJSNativeInstance **>(&layer))) || !layer)
            return TJS_E_INVALIDPARAM;
        self->Update();
        if(iTVPBaseBitmap *picture = self->compose()) layer->AssignMainImageWithUpdate(picture);
        return TJS_S_OK;
    }

    // ---- the primary layers, one manager each
    void AddLayerManager(iTVPLayerManager *manager) override {
        inherited::AddLayerManager(manager);
        _visible.push_back(_defaultVisible);
        changed();
    }
    void RemoveLayerManager(iTVPLayerManager *manager) override {
        const auto at = std::find(Managers.begin(), Managers.end(), manager);
        if(_over == manager) _over = nullptr;
        if(_pressed == manager) _pressed = nullptr;
        if(at != Managers.end() && Managers.size() > 1) D3DTrace::count(std::string("primary layer removed ") + (static_cast<size_t>(at - Managers.begin()) < PrimaryLayerManagerIndex ? "below" : static_cast<size_t>(at - Managers.begin()) == PrimaryLayerManagerIndex ? "at" : "above") + " the one with the mouse"); // EffectLog.h
        if(at != Managers.end()) _visible.erase(_visible.begin() + (at - Managers.begin()));
        inherited::RemoveLayerManager(manager);
        changed();
    }
    // ---- the mouse. The script says which primary layer has it (layerManagerIndex). A game gives it to the uppermost one, which lies over the
    // page with the text and its buttons: where that one has nothing but its own transparent ground, the mouse goes on to what is seen there
    // on a page below. Something modal, or a ground that covers, holds it. (Found by what a game needs; the original is not at hand.)
    void OnMouseDown(tjs_int x, tjs_int y, tTVPMouseButton mb, tjs_uint32 flags) override {
        iTVPLayerManager *to = below(x, y);
        if(D3DTrace::on()) pressed("press", x, y, to); // EffectLog.h
        over(to);
        _pressed = to;
        if(!to) return inherited::OnMouseDown(x, y, mb, flags);
        if(placed(to, x, y)) to->NotifyMouseDown(x, y, mb, flags);
    }
    void OnMouseUp(tjs_int x, tjs_int y, tTVPMouseButton mb, tjs_uint32 flags) override { // to the one that was pressed
        iTVPLayerManager *to = _pressed;
        if(!to) return inherited::OnMouseUp(x, y, mb, flags);
        if(placed(to, x, y)) to->NotifyMouseUp(x, y, mb, flags);
    }
    void OnClick(tjs_int x, tjs_int y) override { // comes after the button is up
        iTVPLayerManager *to = std::exchange(_pressed, nullptr);
        if(D3DTrace::on()) pressed("click", x, y, to); // EffectLog.h
        if(!to) return inherited::OnClick(x, y);
        if(placed(to, x, y)) to->NotifyClick(x, y);
    }
    void OnDoubleClick(tjs_int x, tjs_int y) override {
        iTVPLayerManager *to = below(x, y);
        if(!to) return inherited::OnDoubleClick(x, y);
        if(placed(to, x, y)) to->NotifyDoubleClick(x, y);
    }
    void OnMouseMove(tjs_int x, tjs_int y, tjs_uint32 flags) override {
        iTVPLayerManager *to = _over && holds(_over) ? _over : below(x, y);
        over(to);
        if(!to) return inherited::OnMouseMove(x, y, flags);
        if(placed(to, x, y)) to->NotifyMouseMove(x, y, flags);
    }
    void OnKeyDown(tjs_uint key, tjs_uint32 shift) override { // EffectLog.h
        if(D3DTrace::on()) { // EffectLog.h
            std::string all; // EffectLog.h
            for(size_t i = 0; i < Managers.size(); ++i) all += " P" + std::to_string(i) + (i == PrimaryLayerManagerIndex ? "*" : "") + (_visible[i] ? "" : "-") + (Managers[i]->GetFocusedLayer() ? "f" : ""); // EffectLog.h
            D3DTrace::say("key " + std::to_string(key) + all); // EffectLog.h
        } // EffectLog.h
        inherited::OnKeyDown(key, shift); // EffectLog.h
    } // EffectLog.h
    void OnReleaseCapture() override {
        if(_over) _over->ReleaseCapture();
        inherited::OnReleaseCapture();
    }
    void OnMouseOutOfWindow() override {
        over(nullptr);
        inherited::OnMouseOutOfWindow();
    }
    // Layers of every page ask where the mouse is (Layer.cursorX, cursorY), not only those that it goes to. The device of a plain window has one
    // page and answers 0, 0 to all others, which is the upper edge: a bar that waits for the mouse there would never go away.
    void GetCursorPos(iTVPLayerManager *manager, tjs_int &x, tjs_int &y) override {
        x = y = 0;
        iTVPWindow *window = open();
        if(!window) return;
        window->GetCursorPos(x, y);
        if(!placed(manager, x, y)) x = y = 0;
    }
    void SetCursorPos(iTVPLayerManager *manager, tjs_int x, tjs_int y) override {
        const auto at = std::find(Managers.begin(), Managers.end(), manager);
        iTVPWindow *window = open();
        if(!window || at == Managers.end()) return;
        const size_t chosen = std::exchange(PrimaryLayerManagerIndex, static_cast<size_t>(at - Managers.begin()));
        const bool there = TransformFromPrimaryLayerManager(x, y);
        PrimaryLayerManagerIndex = chosen;
        if(there) window->SetCursorPos(x, y);
    }
    void GetSrcSize(tjs_int &w, tjs_int &h) override { w = _width, h = _height; }
    void NotifyLayerResize(iTVPLayerManager *) override { changed(); }
    void NotifyLayerImageChange(iTVPLayerManager *) override {
        if(iTVPWindow *window = open()) window->RequestUpdate();
    }
    void RequestInvalidation(const tTVPRect &rect) override {
        const tjs_int w = DestRect.get_width(), h = DestRect.get_height();
        for(size_t i = 0; i < Managers.size(); ++i) {
            tjs_int pw, ph;
            if(!_visible[i] || w <= 0 || h <= 0 || !Managers[i]->GetPrimaryLayerSize(pw, ph)) continue;
            Managers[i]->RequestInvalidation(tTVPRect((rect.left - DestRect.left) * pw / w, (rect.top - DestRect.top) * ph / h, (rect.right - DestRect.left) * pw / w + 1, (rect.bottom - DestRect.top) * ph / h + 1));
        }
    }

    // ---- the picture
    void StartBitmapCompletion(iTVPLayerManager *) override {}
    void NotifyBitmapCompleted(iTVPLayerManager *, tjs_int, tjs_int, tTVPBaseTexture *, const tTVPRect &, tTVPLayerType, tjs_int) override {}
    void EndBitmapCompletion(iTVPLayerManager *) override {}
    void Show() override {
        iTVPWindow *window = open();
        iWindowLayer *form = window ? window->GetForm() : nullptr;
        if(!form) return;
        // Several updates come for one picture: what was laid together is still right then.
        iTVPBaseBitmap *picture = !TVPWindowPictureChanged && _laid ? _picture.get() : compose();
        if(picture) form->UpdateDrawBuffer(picture->GetTexture());
    }

private:
    static bool holds(iTVPLayerManager *manager) {
        const auto *m = dynamic_cast<tTVPLayerManager *>(manager);
        return m && m->HasCapture();
    }
    // from the window to the primary layer of that manager; each has its own size
    bool placed(iTVPLayerManager *manager, tjs_int &x, tjs_int &y) {
        const auto at = std::find(Managers.begin(), Managers.end(), manager);
        if(at == Managers.end()) return false;
        const size_t chosen = std::exchange(PrimaryLayerManagerIndex, static_cast<size_t>(at - Managers.begin()));
        const bool there = TransformToPrimaryLayerManager(x, y);
        PrimaryLayerManagerIndex = chosen;
        return there;
    }
    // What the mouse left is told so, as when it leaves the window.
    void over(iTVPLayerManager *to) {
        iTVPLayerManager *from = std::exchange(_over, to);
        if(from == to) return;
        if(from) from->NotifyMouseOutOfWindow();
        else inherited::OnMouseOutOfWindow();
    }
    // The manager below the chosen one that the mouse goes on to, or nullptr
    iTVPLayerManager *below(tjs_int x, tjs_int y) {
        const size_t chosen = PrimaryLayerManagerIndex;
        auto *top = chosen < Managers.size() ? dynamic_cast<tTVPLayerManager *>(Managers[chosen]) : nullptr;
        auto *ground = top ? top->GetPrimaryLayer() : nullptr;
        tjs_int gx = x, gy = y;
        if(!ground || ground->GetType() == ltOpaque || top->HasCapture() || top->GetCurrentModalLayer() || !placed(top, gx, gy) || top->GetMostFrontChildAt(gx, gy) != ground) return nullptr;
        const auto list = _pages.pieces(Managers.size(), [&](size_t i) { return _visible[i] != 0; }, [&](size_t i) { return Managers[i]->GetPrimaryLayer(); });
        auto p = std::find_if(list.rbegin(), list.rend(), [&](const auto &q) { return q.floor == 1 && q.at == chosen; });
        for(; p != list.rend(); ++p) {
            if(p->floor != 1 || p->at == chosen || p->at >= Managers.size()) continue;
            auto *m = dynamic_cast<tTVPLayerManager *>(Managers[p->at]);
            tjs_int px = x, py = y;
            if(!m || !placed(m, px, py)) continue;
            const auto *hit = m->GetMostFrontChildAt(px, py);
            if(!hit) hit = m->GetMostFrontChildAt(px, py, nullptr, true); // what is disabled there takes it and does nothing, as in one tree
            if(!hit || hit == m->GetPrimaryLayer()) continue;
            const auto *picture = ground->GetMainImage(); // read last: it may have to come from the graphics card
            const bool covers = picture && gx >= 0 && gy >= 0 && gx < static_cast<tjs_int>(picture->GetWidth()) && gy < static_cast<tjs_int>(picture->GetHeight()) && picture->GetPoint(gx, gy) >> 24;
            return covers ? nullptr : m;
        }
        return nullptr;
    }
    // Where the mouse goes, by kinds and counts only: which primary layer has it, whether that one shows, and what is hit there.
    // Each press and click by itself (no more than 300): what lies at that place on every primary layer that shows, the uppermost first, and
    // which one of them the mouse goes to (*). small: less than a twentieth of the screen, as buttons are.
    void pressed(const char *what, tjs_int sx, tjs_int sy, iTVPLayerManager *to) { // EffectLog.h
        static int n = 0; // EffectLog.h
        if(++n > 300) return; // EffectLog.h
        const size_t index = PrimaryLayerManagerIndex; // EffectLog.h
        auto list = _pages.pieces(Managers.size(), [&](size_t i) { return _visible[i] != 0; }, [&](size_t i) { return Managers[i]->GetPrimaryLayer(); }); // EffectLog.h
        std::string all; // EffectLog.h
        bool shown = false; // EffectLog.h
        for(auto p = list.rbegin(); p != list.rend(); ++p) { // EffectLog.h
            if(p->floor != 1) continue; // EffectLog.h
            shown = shown || p->at == index; // EffectLog.h
            all += " P" + std::to_string(p->at) + (p->at == index ? "*=" : "=") + lies(p->at, sx, sy); // EffectLog.h
        } // EffectLog.h
        if(!shown) all += " (not on the screen) P" + std::to_string(index) + "*=" + lies(index, sx, sy); // EffectLog.h
        D3DTrace::say(std::string(what) + " " + std::to_string(n) + ":" + all + (what[0] == 'c' && _pressedIndex != index ? " pressed on P" + std::to_string(_pressedIndex) : "") + " index set " + std::to_string(_indexSets) + (to ? " given to P" + std::to_string(std::find(Managers.begin(), Managers.end(), to) - Managers.begin()) : "") + (_pages.turning() ? " turning" : "")); // EffectLog.h
        if(what[0] == 'p') _pressedIndex = index; // EffectLog.h
    } // EffectLog.h
    std::string lies(size_t at, tjs_int x, tjs_int y) { // EffectLog.h
        auto *manager = at < Managers.size() ? dynamic_cast<tTVPLayerManager *>(Managers[at]) : nullptr; // EffectLog.h
        auto *root = manager ? manager->GetPrimaryLayer() : nullptr; // EffectLog.h
        if(!root) return "gone"; // EffectLog.h
        const size_t index = std::exchange(PrimaryLayerManagerIndex, at); // each has its own size // EffectLog.h
        const bool there = TransformToPrimaryLayerManager(x, y); // EffectLog.h
        PrimaryLayerManagerIndex = index; // EffectLog.h
        if(!there) return "no place"; // EffectLog.h
        std::string s; // EffectLog.h
        if(auto *l = manager->GetMostFrontChildAt(x, y)) { // EffectLog.h
            const double share = static_cast<double>(l->GetWidth()) * l->GetHeight() / std::max(1.0, static_cast<double>(root->GetWidth()) * root->GetHeight()); // EffectLog.h
            s = l == root ? "root" : share < 0.05 ? "small" : share < 0.9 ? "large" : "full"; // EffectLog.h
        } else s = manager->GetMostFrontChildAt(x, y, nullptr, true) ? "disabled" : "none"; // EffectLog.h
        if(manager->HasCapture()) s += ",held"; // EffectLog.h
        if(manager->GetCurrentModalLayer()) s += ",modal"; // EffectLog.h
        if(static_cast<tjs_int>(root->GetWidth()) != _width || static_cast<tjs_int>(root->GetHeight()) != _height) s += ",other size"; // EffectLog.h
        return s; // EffectLog.h
    } // EffectLog.h
    size_t _pressedIndex = 0; // EffectLog.h
    int _indexSets = 0; // EffectLog.h
    static tjs_error listed(tTJSVariant *result, const std::vector<iTJSDispatch2 *> &list) {
        if(!result) return TJS_S_OK;
        iTJSDispatch2 *array = TJSCreateArrayObject();
        tjs_int n = 0;
        for(auto *o : list) {
            if(!o) continue;
            tTJSVariant v(o, o);
            array->PropSetByNum(TJS_MEMBERENSURE, n++, &v, array);
        }
        *result = tTJSVariant(array, array);
        array->Release();
        return TJS_S_OK;
    }
    static bool has(const tjs_char *member) {
        iTJSDispatch2 *global = TVPGetScriptDispatch();
        if(!global) return false;
        tTJSVariant value;
        D3DTrace::quiet() = true; // EffectLog.h
        const bool there = TJS_SUCCEEDED(global->PropGet(TJS_MEMBERMUSTEXIST, member, nullptr, &value, global)) && value.Type() == tvtObject;
        D3DTrace::quiet() = false; // EffectLog.h
        global->Release();
        return there;
    }
    // The window, while there is one: nobody tells its device that it was closed, and layers, those of Direct3D too, may go later.
    iTVPWindow *open() const {
        for(tjs_int i = 0; Window && i < TVPGetWindowCount(); ++i)
            if(static_cast<iTVPWindow *>(TVPGetWindowListAt(i)) == Window) return Window;
        return nullptr;
    }
    tjs_uint32 ground() const { return _clear | 0xFF000000; } // the screen has no alpha
    void changed() {
        TVPWindowPictureChanged = true;
        if(iTVPWindow *window = open()) window->RequestUpdate();
    }
    // One primary layer with its children, as it is before it goes on the screen. An opaque one is in the draw buffer of its manager.
    // That buffer is black below and has no alpha, so another kind is completed as for Layer.piledCopy, which keeps it.
    struct Whole {
        tTJSNI_BaseLayer *layer;
        iTVPBaseBitmap *picture;
        bool opaque;
        explicit Whole(iTVPLayerManager *manager) : layer(manager->GetPrimaryLayer()), picture(nullptr), opaque(layer && layer->GetType() == ltOpaque) {
            if(opaque) picture = manager->GetDrawBuffer();
            else if(layer) layer->IncCacheEnabledCount(), picture = layer->Complete();
        }
        ~Whole() {
            if(!opaque && layer) layer->DecCacheEnabledCount();
        }
        Whole(const Whole &) = delete;
    };
    // A film, as large as it was told to be, in the measure of the first primary layer
    void film(tTJSNI_BaseLayer *f) {
        const tTJSNI_BaseLayer *root = f->GetManager()->GetPrimaryLayer();
        const auto *picture = f->GetMainImage();
        if(!root || !root->GetWidth() || !root->GetHeight()) return;
        const tjs_int64 w = root->GetWidth(), h = root->GetHeight();
        const auto x = [&](tjs_int64 v) { return static_cast<tjs_int>(v * _width / w); };
        const auto y = [&](tjs_int64 v) { return static_cast<tjs_int>(v * _height / h); };
        const tTVPRect all(0, 0, _width, _height), from(0, 0, static_cast<tjs_int>(picture->GetWidth()), static_cast<tjs_int>(picture->GetHeight()));
        const tTVPRect to(x(f->GetLeft()), y(f->GetTop()), x(f->GetLeft() + static_cast<tjs_int64>(f->GetWidth())), y(f->GetTop() + static_cast<tjs_int64>(f->GetHeight())));
        if(to.right <= to.left || to.bottom <= to.top) return;
        _picture->StretchBlt(all, to, picture, from, bmCopy, 255, false, stLinear);
    }
    // front: the front page alone, also while the page turns, and of that what lies below limit, if it is not 0
    iTVPBaseBitmap *compose(bool front = false, tjs_int limit = 0) {
        _laid = false;
        if(_width <= 0 || _height <= 0) return nullptr;
        _pages.settle();
        const auto w = static_cast<tjs_uint>(_width), h = static_cast<tjs_uint>(_height);
        const tTVPRect all(0, 0, _width, _height);
        auto list = _pages.pieces(Managers.size(), [&](size_t i) { return _visible[i] != 0; }, [&](size_t i) { return Managers[i]->GetPrimaryLayer(); }, front);
        if(limit) list.erase(std::remove_if(list.begin(), list.end(), [&](const auto &p) { return p.index >= limit; }), list.end());
        D3DTrace::laid(list, Managers.size(), _pages.link->layers, _pages.turning()); // EffectLog.h
        std::vector<tTJSNI_BaseLayer *> films; // above everything, as the window that a film has in the original engine; no part of a page that is captured
        if(!front) for(auto *f : TVPFilmLayers())
            if(f->GetVisible() && f->GetMainImage() && std::find(Managers.begin(), Managers.end(), static_cast<iTVPLayerManager *>(f->GetManager())) != Managers.end()) films.push_back(f);
        size_t first = 0; // nothing shows from below an opaque one
        for(size_t i = 0; i < list.size(); ++i)
            if(list[i].floor == 1 && Managers[list[i].at]->GetPrimaryLayer() && Managers[list[i].at]->GetPrimaryLayer()->GetType() == ltOpaque) first = i;
        const auto room = [&] {
            if(!_picture || _picture->GetWidth() != w || _picture->GetHeight() != h) _picture = std::make_unique<tTVPBaseTexture>(w, h);
        };
        bool any = false;
        const auto below = [&](bool covered) { // what lies below all, once
            room();
            if(!any && !covered) _picture->Fill(all, ground());
            any = true;
        };
        for(size_t i = first; i < list.size(); ++i) {
            if(list[i].floor == 0) {
                below(false);
                _pages.link->layers[list[i].at]->draw(_picture.get(), _pages.offsetX, _pages.offsetY);
                continue;
            }
            if(!Managers[list[i].at]->GetPrimaryLayer()) continue;
            const Whole one(Managers[list[i].at]);
            if(!one.picture) continue;
            const tTVPRect from(0, 0, static_cast<tjs_int>(one.layer->GetWidth()), static_cast<tjs_int>(one.layer->GetHeight()));
            const bool same = from.right == _width && from.bottom == _height;
            // The only one that shows, opaque and as large as all, needs no second picture.
            if(films.empty() && !_always && (front || !_pages.turning()) && first + 1 == list.size() && one.opaque && same && one.picture->GetWidth() == w && one.picture->GetHeight() == h) return one.picture;
            below(one.opaque);
            const tTVPBBBltMethod how = one.opaque ? bmCopy : bmAlpha;
            if(same) _picture->Blt(0, 0, one.picture, from, how, 255, !one.opaque);
            else _picture->StretchBlt(all, all, one.picture, from, how, 255, !one.opaque, stLinear);
        }
        below(false);
        if(!front) _pages.fade(_picture.get());
        for(auto *f : films) film(f);
        _laid = true;
        return _picture.get();
    }

    tjs_int _width, _height;
    tjs_uint32 _clear = 0xFF000000;
    bool _always = false;
    bool _defaultVisible = true;
    std::vector<char> _visible; // of Managers
    D3DPages _pages;
    tjs_int _maskMode = 0;
    iTVPLayerManager *_over = nullptr, *_pressed = nullptr; // below the chosen one: that the mouse is over, that was pressed
    tTJSVariant _module; // of "emote"
    std::unique_ptr<tTVPBaseTexture> _picture;
    bool _laid = false; // _picture is what shows
};

NCB_REGISTER_CLASS(DrawDeviceD3D) {
    Factory(&Class::factory);
    RawCallback(TJS_W("missing"), &D3DTrace::missing, 0); // EffectLog.h
    RawCallback(TJS_W("interface"), &Class::getInterface, 0, 0);
    Property(TJS_W("width"), &Class::getWidth, &Class::setWidth);
    Property(TJS_W("height"), &Class::getHeight, &Class::setHeight);
    Method(TJS_W("setSize"), &Class::setSize);
    Property(TJS_W("destWidth"), &Class::getDestWidth, 0);
    Property(TJS_W("destHeight"), &Class::getDestHeight, 0);
    Property(TJS_W("defaultVisible"), &Class::getDefaultVisible, &Class::setDefaultVisible);
    Property(TJS_W("clearColor"), &Class::getClearColor, &Class::setClearColor);
    Property(TJS_W("forceRenderTexture"), &Class::getForceRenderTexture, &Class::setForceRenderTexture);
    Method(TJS_W("checkEnable"), &Class::checkEnable);
    Method(TJS_W("getVisible"), &Class::getVisible);
    Method(TJS_W("setVisible"), &Class::setVisible);
    Property(TJS_W("layerManagerIndex"), &Class::getLayerManagerIndex, &Class::setLayerManagerIndex);
    Property(TJS_W("maskMode"), &Class::getMaskMode, &Class::setMaskMode);
    Property(TJS_W("transState"), &Class::getTransState, &Class::setTransState);
    RawCallback(TJS_W("primaryLayers"), &Class::getPrimaryLayers, 0, 0);
    RawCallback(TJS_W("children"), &Class::getChildren, 0, 0);
    RawCallback(TJS_W("update"), &Class::update, 0);
    RawCallback(TJS_W("capture"), &Class::capture, 0);
    RawCallback(TJS_W("startTransition"), &Class::startTransition, 0);
    RawCallback(TJS_W("stopTransition"), &Class::stopTransition, 0);
    RawCallback(TJS_W("setScreenRect"), &Class::setScreenRect, 0);
    RawCallback(TJS_W("getModule"), &Class::getModule, 0);
    Method(TJS_W("setPrimarySize"), &Class::setSize);
    Method(TJS_W("setOffset"), &Class::setOffset);
    Method(TJS_W("recreate"), &Class::recreate);
    RawCallback(TJS_W("__copyTo"), &Class::copyTo, 0);
    RawCallback(TJS_W("__press"), &Class::press, 0); // EffectLog.h
}

void D3DLink::changed() const { if(device) device->redraw(); }
void D3DLink::size(tjs_int &w, tjs_int &h) const { w = device ? device->getWidth() : 0, h = device ? device->getHeight() : 0; }
tjs_int D3DLink::maskMode() const { // debug.krkr2.d3dmask 0 or 1: that one, whatever the script says
    const int fixed = PERF_SWITCH("d3dmask", -1);
    return fixed >= 0 ? fixed : device ? device->getMaskMode() : 0;
}
iTJSDispatch2 *D3DLink::primary() const {
    for(size_t i = 0; device; ++i) {
        iTVPLayerManager *manager = device->GetLayerManagerAt(i);
        if(!manager) break;
        if(const auto *layer = manager->GetPrimaryLayer()) return layer->GetOwnerNoAddRef();
    }
    return nullptr;
}
std::shared_ptr<D3DLink> D3DLink::of(iTJSDispatch2 *object) {
    if(auto *device = ncbInstanceAdaptor<DrawDeviceD3D>::GetNativeInstance(object)) return device->link();
    tTJSNI_Window *window = nullptr;
    tTJSVariant own;
    if(TJS_FAILED(object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Window::ClassID, reinterpret_cast<iTJSNativeInstance **>(&window))) || !window) return nullptr;
    if(TJS_FAILED(object->PropGet(0, TJS_W("drawDevice"), nullptr, &own, object)) || own.Type() != tvtObject || !own.AsObjectNoAddRef()) return nullptr;
    auto *device = ncbInstanceAdaptor<DrawDeviceD3D>::GetNativeInstance(own.AsObjectNoAddRef());
    return device ? device->link() : nullptr;
}

// debug.krkr2.d3ddevice 0 (KRKR2_d3ddevice=0): scripts do not find the classes, and go on with plain layers as before.
static void finishDrawDeviceD3D() {
    if(PERF_SWITCH("d3ddevice", 1)) {
        TVPExecuteScript(ttstr(D3DEmotePlayerScript));
        return;
    }
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global) return;
    tTJSVariant layer;
    if(TJS_SUCCEEDED(global->PropGet(0, TJS_W("Layer"), nullptr, &layer, global)) && layer.Type() == tvtObject)
        for(const tjs_char *name : { TJS_W("drawPlane"), TJS_W("frontIndex"), TJS_W("backIndex") }) layer.AsObjectNoAddRef()->DeleteMember(0, name, nullptr, layer.AsObjectNoAddRef());
    for(const tjs_char *name : { TJS_W("DrawDeviceD3D"), TJS_W("D3DLayer"), TJS_W("D3DImage"), TJS_W("D3DPicture") }) global->DeleteMember(0, name, nullptr, global);
    global->Release();
}
NCB_POST_REGIST_CALLBACK(finishDrawDeviceD3D);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_W("drawdeviceD3DZ.dll")
static void sameAsDrawDeviceD3D() {} // the same class under the name that the plugin has for Kirikiri Z
NCB_PRE_REGIST_CALLBACK(sameAsDrawDeviceD3D);
