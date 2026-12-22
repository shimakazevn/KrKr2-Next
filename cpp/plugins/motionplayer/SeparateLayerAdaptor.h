//
// Created by LiDon on 2025/9/15.
//
#pragma once

#include "tjs.h"
#include "../core/base/ScriptMgnIntf.h"
#include "visual/LayerIntf.h"

namespace motion {

    class SeparateLayerAdaptor {
    public:
        explicit SeparateLayerAdaptor(iTJSDispatch2 *owner = nullptr)
            : _owner(owner) {
            if(_owner) {
                _owner->AddRef();
            }
        }

        ~SeparateLayerAdaptor() {
            if(_childLayer) {
                if(_childLayer->IsValid(0, nullptr, nullptr, _childLayer) == TJS_S_TRUE) {
                    try {
                        _childLayer->FuncCall(0, TJS_W("invalidate"), nullptr, nullptr, 0, nullptr, _childLayer);
                    } catch(...) {}
                }
                _childLayer->Release();
                _childLayer = nullptr;
            }
            if(_target) {
                _target->Release();
                _target = nullptr;
            }
            if(_owner) {
                _owner->Release();
                _owner = nullptr;
            }
        }

        SeparateLayerAdaptor(const SeparateLayerAdaptor &) = delete;
        SeparateLayerAdaptor &operator=(const SeparateLayerAdaptor &) = delete;

        iTJSDispatch2 *getOwner() const { return _owner; }
        iTJSDispatch2 *getTarget() const { return _target; }
        void setTarget(iTJSDispatch2 *target) {
            if(target) {
                target->AddRef();
            }
            if(_target) {
                _target->Release();
            }
            _target = target;
        }

        iTJSDispatch2 *getOrCreateChildLayer() {
            if(!_owner || _owner->IsValid(0, nullptr, nullptr, _owner) != TJS_S_TRUE) {
                return nullptr;
            }
            tTJSNI_BaseLayer *ownerBase = nullptr;
            _owner->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                          (iTJSNativeInstance **)&ownerBase);
            tjs_uint ow = ownerBase ? ownerBase->GetWidth() : 1280;
            tjs_uint oh = ownerBase ? ownerBase->GetHeight() : 720;
            if(ow == 0) ow = 1280;
            if(oh == 0) oh = 720;

            if(_childLayer && _childLayer->IsValid(0, nullptr, nullptr, _childLayer) == TJS_S_TRUE) {
                tTJSNI_BaseLayer *childBase = nullptr;
                _childLayer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                                   (iTJSNativeInstance **)&childBase);
                if(childBase) {
                    if(childBase->GetWidth() != ow || childBase->GetHeight() != oh) {
                        childBase->SetSize(ow, oh);
                        childBase->SetImageWidth(ow);
                        childBase->SetImageHeight(oh);
                    }
                    if(childBase->GetType() != ltAlpha) {
                        childBase->SetType(ltAlpha);
                    }
                }
                return _childLayer;
            }
            if(_childLayer) {
                _childLayer->Release();
                _childLayer = nullptr;
            }

            iTJSDispatch2 *global = TVPGetScriptDispatch();
            if(!global) return nullptr;

            tTJSVariant layerClassVar;
            global->PropGet(0, TJS_W("Layer"), nullptr, &layerClassVar, global);

            tTJSVariant windowVar;
            if(TJS_FAILED(_owner->PropGet(0, TJS_W("window"), nullptr, &windowVar, _owner)) ||
               windowVar.Type() != tvtObject || windowVar.AsObjectNoAddRef() == nullptr) {
                global->PropGet(0, TJS_W("kag"), nullptr, &windowVar, global);
            }
            global->Release();
            if(windowVar.Type() != tvtObject || windowVar.AsObjectNoAddRef() == nullptr ||
               layerClassVar.Type() != tvtObject || layerClassVar.AsObjectNoAddRef() == nullptr) {
                return nullptr;
            }

            tTJSVariant ctorArgs[2] = { windowVar, tTJSVariant(_owner, _owner) };
            tTJSVariant *ctorArgv[] = { &ctorArgs[0], &ctorArgs[1] };
            iTJSDispatch2 *newLayer = nullptr;
            auto hr = layerClassVar.AsObjectNoAddRef()->CreateNew(
                0, nullptr, nullptr, &newLayer, 2, ctorArgv, layerClassVar.AsObjectNoAddRef());
            if(TJS_FAILED(hr) || !newLayer) return nullptr;

            tTJSNI_BaseLayer *childBase = nullptr;
            newLayer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                            (iTJSNativeInstance **)&childBase);
            if(childBase) {
                childBase->SetType(ltAlpha);
                childBase->SetPosition(0, 0);
                childBase->SetSize(ow, oh);
                childBase->SetImageWidth(ow);
                childBase->SetImageHeight(oh);
                childBase->SetHitThreshold(256); // event transparent so owner receives hits
                childBase->SetVisible(true);
            }
            _childLayer = newLayer;
            return _childLayer;
        }

    private:
        iTJSDispatch2 *_owner = nullptr;
        iTJSDispatch2 *_target = nullptr;
        iTJSDispatch2 *_childLayer = nullptr;
    };
} // namespace motion

/** When \a base is a SeparateLayerAdaptor, returns its underlying Layer (with layerTreeOwnerInterface).
 *  Otherwise returns \a base. Used so Layer constructor receives an owner that has layerTreeOwnerInterface. */
iTJSDispatch2 *ResolveLayerTreeOwnerBase(iTJSDispatch2 *base);
