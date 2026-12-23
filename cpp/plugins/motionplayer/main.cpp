//
// Created by LiDon on 2025/9/13.
// Port of emoteplayer.dll; what is still missing stands in PORT_STATUS.md.
//
#include <spdlog/spdlog.h>
#include "tjs.h"
#include "tjsDictionary.h"
#include "ncbind.hpp"
#include "psbfile/PSBFile.h"

#include "ResourceManager.h"
#include "EmotePlayer.h"
#include "Player.h"
#include "SeparateLayerAdaptor.h"
#include "visual/LayerIntf.h"
#include "visual/LayerBitmapIntf.h"

using namespace motion;
using namespace TJS;

#define NCB_MODULE_NAME TJS_W("motionplayer.dll")
#define LOGGER spdlog::get("plugin")

static motion::SeparateLayerAdaptor *GetSeparateLayerAdaptorInstance(iTJSDispatch2 *objthis) {
    return ncbInstanceAdaptor<motion::SeparateLayerAdaptor>::GetNativeInstance(objthis);
}

static iTJSDispatch2 *GetSeparateAdaptorRenderTarget(motion::SeparateLayerAdaptor *adaptor);

iTJSDispatch2 *ResolveLayerTreeOwnerBase(iTJSDispatch2 *base) {
    if(!base) return nullptr;
    auto *adaptor = ncbInstanceAdaptor<motion::SeparateLayerAdaptor>::GetNativeInstance(base);
    if(adaptor) return GetSeparateAdaptorRenderTarget(adaptor);
    return base;
}

static iTJSDispatch2 *GetSeparateAdaptorRenderTarget(motion::SeparateLayerAdaptor *adaptor) {
    if(!adaptor) return nullptr;
    return adaptor->getOrCreateChildLayer();
}

static tjs_error SeparateLayerAdaptor_getWidth(tTJSVariant *r, tjs_int, tTJSVariant **,
                                               iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
        return TJS_S_OK;
    }
    tTJSVariant value;
    const auto hr = target->PropGet(0, TJS_W("width"), nullptr, &value, target);
    if(r) {
        *r = TJS_SUCCEEDED(hr) ? value : tTJSVariant(static_cast<tjs_int>(0));
    }
    return TJS_S_OK;
}

static tjs_error SeparateLayerAdaptor_getHeight(tTJSVariant *r, tjs_int, tTJSVariant **,
                                                iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
        return TJS_S_OK;
    }
    tTJSVariant value;
    const auto hr = target->PropGet(0, TJS_W("height"), nullptr, &value, target);
    if(r) {
        *r = TJS_SUCCEEDED(hr) ? value : tTJSVariant(static_cast<tjs_int>(0));
    }
    return TJS_S_OK;
}

static tjs_error SeparateLayerAdaptor_loadImages(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                                 iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target || count < 1) return TJS_E_INVALIDPARAM;
    return target->FuncCall(0, TJS_W("loadImages"), nullptr, r, count, p, target);
}

static tjs_error SeparateLayerAdaptor_fillRect(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                               iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target || count < 5) return TJS_E_INVALIDPARAM;
    tTJSNI_BaseLayer *baseLayer = nullptr;
    target->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                  (iTJSNativeInstance **)&baseLayer);
    if(baseLayer && baseLayer->MainImage) {
        tTVPRect rect(static_cast<tjs_int>(p[0]->AsInteger()),
                      static_cast<tjs_int>(p[1]->AsInteger()),
                      static_cast<tjs_int>(p[0]->AsInteger() + p[2]->AsInteger()),
                      static_cast<tjs_int>(p[1]->AsInteger() + p[3]->AsInteger()));
        baseLayer->MainImage->Fill(rect, static_cast<tjs_uint32>(p[4]->AsInteger()));
        baseLayer->SetImageModified(true);
        baseLayer->Update(rect);
        if(r) r->Clear();
        return TJS_S_OK;
    }
    return target->FuncCall(0, TJS_W("fillRect"), nullptr, r, count, p, target);
}

static tjs_error SeparateLayerAdaptor_operateRect(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                                  iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target || count < 9) return TJS_E_INVALIDPARAM;
    tTJSNI_BaseLayer *dstLayer = nullptr;
    target->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                  (iTJSNativeInstance **)&dstLayer);
    iTJSDispatch2 *srcObj = p[2]->AsObjectNoAddRef();
    tTJSNI_BaseLayer *srcLayer = nullptr;
    if(srcObj) {
        srcObj->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                      (iTJSNativeInstance **)&srcLayer);
    }
    if(dstLayer && dstLayer->MainImage && srcLayer && srcLayer->MainImage) {
        tTVPRect srcRect(static_cast<tjs_int>(p[3]->AsInteger()),
                         static_cast<tjs_int>(p[4]->AsInteger()),
                         static_cast<tjs_int>(p[3]->AsInteger() + p[5]->AsInteger()),
                         static_cast<tjs_int>(p[4]->AsInteger() + p[6]->AsInteger()));
        dstLayer->OperateRect(static_cast<tjs_int>(p[0]->AsInteger()),
                              static_cast<tjs_int>(p[1]->AsInteger()),
                              srcLayer->MainImage, srcRect,
                              static_cast<tTVPBlendOperationMode>(p[7]->AsInteger()),
                              static_cast<tjs_int>(p[8]->AsInteger()));
        if(r) r->Clear();
        return TJS_S_OK;
    }
    return target->FuncCall(0, TJS_W("operateRect"), nullptr, r, count, p, target);
}

static tjs_error SeparateLayerAdaptor_getFace(tTJSVariant *r, tjs_int, tTJSVariant **,
                                              iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target) { if(r) *r = tTJSVariant(static_cast<tjs_int>(0)); return TJS_S_OK; }
    tTJSNI_BaseLayer *baseLayer = nullptr;
    target->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                  (iTJSNativeInstance **)&baseLayer);
    if(baseLayer) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(baseLayer->GetFace()));
        return TJS_S_OK;
    }
    tTJSVariant value;
    const auto hr = target->PropGet(0, TJS_W("face"), nullptr, &value, target);
    if(r) *r = TJS_SUCCEEDED(hr) ? value : tTJSVariant(static_cast<tjs_int>(0));
    return TJS_S_OK;
}

static tjs_error SeparateLayerAdaptor_setFace(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                              iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target || count < 1) return TJS_E_INVALIDPARAM;
    tTJSNI_BaseLayer *baseLayer = nullptr;
    target->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                  (iTJSNativeInstance **)&baseLayer);
    if(baseLayer) {
        baseLayer->SetFace(static_cast<tTVPDrawFace>(p[0]->AsInteger()));
        if(r) r->Clear();
        return TJS_S_OK;
    }
    return target->PropSet(TJS_MEMBERENSURE, TJS_W("face"), nullptr, p[0], target);
}

static tjs_error SeparateLayerAdaptor_getImageWidth(tTJSVariant *r, tjs_int, tTJSVariant **,
                                                    iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target) { if(r) *r = tTJSVariant(static_cast<tjs_int>(0)); return TJS_S_OK; }
    tTJSVariant value;
    const auto hr = target->PropGet(0, TJS_W("imageWidth"), nullptr, &value, target);
    if(r) *r = TJS_SUCCEEDED(hr) ? value : tTJSVariant(static_cast<tjs_int>(0));
    return TJS_S_OK;
}

static tjs_error SeparateLayerAdaptor_getImageHeight(tTJSVariant *r, tjs_int, tTJSVariant **,
                                                     iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target) { if(r) *r = tTJSVariant(static_cast<tjs_int>(0)); return TJS_S_OK; }
    tTJSVariant value;
    const auto hr = target->PropGet(0, TJS_W("imageHeight"), nullptr, &value, target);
    if(r) *r = TJS_SUCCEEDED(hr) ? value : tTJSVariant(static_cast<tjs_int>(0));
    return TJS_S_OK;
}

NCB_REGISTER_SUBCLASS_DELAY(SeparateLayerAdaptor) {
    NCB_CONSTRUCTOR((iTJSDispatch2 *));
    NCB_PROPERTY_RAW_CALLBACK_RO(width, SeparateLayerAdaptor_getWidth, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(height, SeparateLayerAdaptor_getHeight, 0);
    NCB_PROPERTY_RAW_CALLBACK(face, SeparateLayerAdaptor_getFace, SeparateLayerAdaptor_setFace, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(imageWidth, SeparateLayerAdaptor_getImageWidth, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(imageHeight, SeparateLayerAdaptor_getImageHeight, 0);
    NCB_METHOD_RAW_CALLBACK(loadImages, SeparateLayerAdaptor_loadImages, 0);
    NCB_METHOD_RAW_CALLBACK(fillRect, SeparateLayerAdaptor_fillRect, 0);
    NCB_METHOD_RAW_CALLBACK(operateRect, SeparateLayerAdaptor_operateRect, 0);
}

// 脚本意图: EmoteVariable.useD3D = (typeof Motion.Player.useD3D === "Object") ? Motion.Player.useD3D : Motion.enableD3D;
// 但 then 分支实际赋的是比较结果 (int)1 而非对象，导致 (int)1 to Object。故让 useD3D 返回整数，
// 使 typeof === "Integer" 走 else，赋 Motion.enableD3D（stub 对象），避免两处 int→Object 报错。
static tjs_error Player_getUseD3D(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
    *r = tTJSVariant(static_cast<tjs_int>(0));
    return TJS_S_OK;
}
static tjs_error Player_setUseD3D(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {
    if (count >= 1 && (*p)->Type() == tvtInteger)
        motion::Player::setUseD3D(static_cast<bool>(**p));
    return TJS_S_OK;
}
static tjs_error Player_getEnableD3D(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
    if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
    return TJS_S_OK;
}
static tjs_error Player_setEnableD3D(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {
    if (count >= 1 && (*p)->Type() == tvtInteger)
        motion::Player::setEnableD3D(static_cast<bool>(**p));
    return TJS_S_OK;
}

static motion::Player *GetPlayerInstance(iTJSDispatch2 *objthis) {
    auto *player = ncbInstanceAdaptor<motion::Player>::GetNativeInstance(objthis);
    if(!player) player = ncbInstanceAdaptor<motion::EmotePlayer>::GetNativeInstance(objthis);
    return player;
}

// ---- arguments and answers of the methods of EmotePlayer

static double Arg(tjs_int count, tTJSVariant **p, tjs_int i, double def = 0.0) {
    return i < count && p[i]->Type() != tvtVoid ? static_cast<double>(p[i]->AsReal()) : def;
}

static std::string TextArg(tjs_int count, tTJSVariant **p, tjs_int i) {
    return i < count && p[i]->Type() != tvtVoid ? ttstr(*p[i]).AsStdString() : std::string();
}

static tTJSVariant ToScript(const core::Variant &v) {
    switch(v.type()) {
        case core::Variant::Int: return tTJSVariant(static_cast<tjs_int64>(v.integer()));
        case core::Variant::Real: return tTJSVariant(static_cast<tjs_real>(v.real()));
        case core::Variant::String: return tTJSVariant(ttstr(v.string().c_str()));
        case core::Variant::Array: {
            iTJSDispatch2 *array = TJSCreateArrayObject();
            for(size_t i = 0; i < v.size(); ++i) {
                tTJSVariant item = ToScript(v[i]);
                array->PropSetByNum(TJS_MEMBERENSURE, static_cast<tjs_int>(i), &item, array);
            }
            tTJSVariant out(array, array);
            array->Release();
            return out;
        }
        case core::Variant::Dictionary: {
            iTJSDispatch2 *dict = TJSCreateDictionaryObject();
            for(size_t i = 0; i < v.size(); ++i) {
                tTJSVariant item = ToScript(v[i]);
                dict->PropSet(TJS_MEMBERENSURE, ttstr(v.key(i).c_str()).c_str(), nullptr, &item, dict);
            }
            tTJSVariant out(dict, dict);
            dict->Release();
            return out;
        }
        default: return tTJSVariant();
    }
}

static core::Variant FromScript(const tTJSVariant &v);

class MemberCollector : public tTJSDispatch {
public:
    core::Variant out = core::Variant::dictionary();
    tjs_error FuncCall(tjs_uint32, const tjs_char *, tjs_uint32 *, tTJSVariant *result, tjs_int count,
                       tTJSVariant **p, iTJSDispatch2 *) override {
        if(count >= 3) out.set(ttstr(*p[0]).AsStdString(), FromScript(*p[2]));
        if(result) *result = static_cast<tjs_int>(1);
        return TJS_S_OK;
    }
};

static core::Variant FromScript(const tTJSVariant &v) {
    switch(v.Type()) {
        case tvtInteger: return core::Variant(static_cast<int64_t>(v.AsInteger()));
        case tvtReal: return core::Variant(static_cast<double>(v.AsReal()));
        case tvtString: return core::Variant(ttstr(v).AsStdString());
        case tvtObject: break;
        default: return {};
    }
    const tTJSVariantClosure &object = v.AsObjectClosureNoAddRef();
    if(!object.Object) return {};
    if(object.IsInstanceOf(0, nullptr, nullptr, TJS_W("Array"), nullptr) == TJS_S_TRUE) {
        core::Variant out = core::Variant::array();
        tTJSVariant size;
        object.PropGet(0, TJS_W("count"), nullptr, &size, nullptr);
        for(tjs_int i = 0; i < static_cast<tjs_int>(size.AsInteger()); ++i) {
            tTJSVariant item;
            object.PropGetByNum(0, i, &item, nullptr);
            out.add(FromScript(item));
        }
        return out;
    }
    auto *collector = new MemberCollector();
    tTJSVariantClosure callback(collector, nullptr);
    object.EnumMembers(TJS_IGNOREPROP, &callback, nullptr);
    core::Variant out = std::move(collector->out);
    collector->Release();
    return out;
}

static tTJSVariant ToScript(const std::vector<std::string> &list) {
    core::Variant out = core::Variant::array();
    for(const auto &s : list) out.add(s);
    return ToScript(out);
}

// A method or property of EmotePlayer: body has emote (core::EmotePlayerCore &), player,
// count, p and r.
#define EMOTE_CALLBACK(name, min, max, ...)                                                        \
    static tjs_error name(tTJSVariant *r, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) { \
        auto *player = GetPlayerInstance(objthis);                                                 \
        if(!player) return TJS_E_NATIVECLASSCRASH;                                                 \
        if(count < (min) || count > (max)) return TJS_E_BADPARAMCOUNT;                             \
        [[maybe_unused]] core::EmotePlayerCore &emote = player->emote();                           \
        __VA_ARGS__                                                                                \
        return TJS_S_OK;                                                                           \
    }
#define EMOTE_ANSWER(value) do { if(r) *r = (value); } while(false)

EMOTE_CALLBACK(Player_setVariable, 2, 4,
    emote.setVariable(TextArg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2), Arg(count, p, 3)); player->poseChanged();)
EMOTE_CALLBACK(Player_getVariable, 1, 99, EMOTE_ANSWER(emote.variable(TextArg(count, p, 0)));)

static tjs_error Player_getPlaying(tTJSVariant *r, tjs_int, tTJSVariant **,
                                   iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(player ? player->getPlaying() : false);
    return TJS_S_OK;
}

static tjs_error Player_getAllplaying(tTJSVariant *r, tjs_int, tTJSVariant **,
                                      iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(player ? player->getAllplaying() : false);
    return TJS_S_OK;
}

static tjs_error Player_getMotion(tTJSVariant *r, tjs_int, tTJSVariant **,
                                  iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(player ? player->getMotion() : ttstr());
    return TJS_S_OK;
}

static tjs_error Player_setMotion(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                  iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setMotion(ttstr(*p[0]));
    return TJS_S_OK;
}

static tjs_error Player_getChara(tTJSVariant *r, tjs_int, tTJSVariant **,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(player ? player->getChara() : ttstr());
    return TJS_S_OK;
}

static tjs_error Player_setChara(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setChara(ttstr(*p[0]));
    return TJS_S_OK;
}

static tjs_error Player_getTickCount(tTJSVariant *r, tjs_int, tTJSVariant **,
                                     iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(static_cast<tjs_int>(player ? player->getTickCount() : 0));
    return TJS_S_OK;
}

static tjs_error Player_setTickCount(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                     iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setTickCount(static_cast<tjs_int>(**p));
    return TJS_S_OK;
}

static tjs_error Player_getLastTime(tTJSVariant *r, tjs_int, tTJSVariant **,
                                    iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(static_cast<tjs_int>(player ? player->getLastTime() : 0));
    return TJS_S_OK;
}

static tjs_error Player_setLastTime(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                    iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setLastTime(static_cast<tjs_int>(**p));
    return TJS_S_OK;
}

static tjs_error Player_getSpeed(tTJSVariant *r, tjs_int, tTJSVariant **,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(static_cast<tjs_real>(player ? player->getSpeed() : 1.0));
    return TJS_S_OK;
}

static tjs_error Player_setSpeed(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setSpeed(static_cast<tjs_real>(p[0]->AsReal()));
    return TJS_S_OK;
}

static tjs_error Player_getCompletionType(tTJSVariant *r, tjs_int, tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(static_cast<tjs_int>(player ? player->getCompletionType() : 0));
    return TJS_S_OK;
}

static tjs_error Player_setCompletionType(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                          iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setCompletionType(static_cast<tjs_int>(**p));
    return TJS_S_OK;
}

static tjs_error Player_play(tTJSVariant *, tjs_int count, tTJSVariant **p,
                             iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    const ttstr motion = ttstr(*p[0]);
    const tjs_int all = count >= 2 ? static_cast<tjs_int>(p[1]->AsInteger()) : 0;
    player->play(motion, all);
    return TJS_S_OK;
}

static tjs_error Player_stop(tTJSVariant *, tjs_int, tTJSVariant **,
                             iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_INVALIDPARAM;
    player->stop();
    return TJS_S_OK;
}

static tjs_error Player_progress(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->progress(static_cast<tjs_real>(p[0]->AsReal()));
    return TJS_S_OK;
}

static tjs_error Player_skip(tTJSVariant *, tjs_int, tTJSVariant **,
                             iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_INVALIDPARAM;
    player->emote().skip();
    player->poseChanged();
    return TJS_S_OK;
}

static tjs_error Player_skipToSync(tTJSVariant *, tjs_int, tTJSVariant **,
                                   iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_INVALIDPARAM;
    player->emote().skip();
    player->poseChanged();
    player->skipToSync();
    return TJS_S_OK;
}

static tjs_error Player_setDrawAffineTranslateMatrix(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                                     iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 6) return TJS_E_INVALIDPARAM;
    player->setDrawAffineTranslateMatrix(
        p[0]->AsReal(), p[1]->AsReal(), p[2]->AsReal(),
        p[3]->AsReal(), p[4]->AsReal(), p[5]->AsReal());
    return TJS_S_OK;
}

static tjs_error Player_setFlip(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 2) return TJS_E_INVALIDPARAM;
    player->setFlip(p[0]->operator bool(), p[1]->operator bool());
    return TJS_S_OK;
}

static tjs_error Player_getFlipX(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = static_cast<tjs_int>(player && player->getFlipX());
    return TJS_S_OK;
}
static tjs_error Player_setFlipX(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setFlipX(p[0]->operator bool());
    return TJS_S_OK;
}
static tjs_error Player_getFlipY(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = static_cast<tjs_int>(player && player->getFlipY());
    return TJS_S_OK;
}
static tjs_error Player_setFlipY(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setFlipY(p[0]->operator bool());
    return TJS_S_OK;
}

static tjs_error Player_setCoord(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 2) return TJS_E_INVALIDPARAM;
    player->setCoord(static_cast<tjs_real>(p[0]->AsReal()),
                     static_cast<tjs_real>(p[1]->AsReal()));
    return TJS_S_OK;
}

static tjs_error Player_contains(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 2) return TJS_E_INVALIDPARAM;
    if(r) *r = tTJSVariant(player->contains(static_cast<tjs_int>(p[0]->AsInteger()),
                                            static_cast<tjs_int>(p[1]->AsInteger())));
    return TJS_S_OK;
}

static tjs_error Player_getCommandList(tTJSVariant *r, tjs_int, tTJSVariant **,
                                       iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_INVALIDPARAM;
    iTJSDispatch2 *obj = player->getCommandList();
    if(r) {
        if(obj) {
            *r = tTJSVariant(obj);
            obj->Release();
        } else {
            *r = tTJSVariant();
        }
    } else if(obj) {
        obj->Release();
    }
    return TJS_S_OK;
}

static tjs_error Player_getLayerMotion(tTJSVariant *r, tjs_int count, tTJSVariant **,
                                       iTJSDispatch2 *objthis) {
    if(count < 1) return TJS_E_INVALIDPARAM;
    if(r) *r = tTJSVariant(objthis);
    return TJS_S_OK;
}

static tjs_error Player_getLayerGetter(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                       iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    ttstr name = ttstr(*p[0]);
    iTJSDispatch2 *obj = player->createLayerGetter(objthis, name);
    if(r) {
        if(obj) {
            *r = tTJSVariant(obj);
            obj->Release();
        } else {
            *r = tTJSVariant();
        }
    } else if(obj) {
        obj->Release();
    }
    return TJS_S_OK;
}

static tjs_error Player_clear(tTJSVariant *, tjs_int count, tTJSVariant **p,
                              iTJSDispatch2 *objthis) {
    static int sClearCount = 0;
    sClearCount++;
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 2) return TJS_E_INVALIDPARAM;
    if(sClearCount <= 5 || sClearCount % 300 == 0) {
        if(auto l = LOGGER) l->info("Player_clear: callCount={}", sClearCount);
    }
    player->clear(p[0]->AsObjectNoAddRef(), static_cast<tjs_int>(p[1]->AsInteger()));
    return TJS_S_OK;
}

static tjs_error Player_draw(tTJSVariant *, tjs_int count, tTJSVariant **p,
                             iTJSDispatch2 *objthis) {
    static int sDrawWrapCount = 0;
    sDrawWrapCount++;
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) {
        if(auto l = LOGGER) l->warn("Player_draw: player={} count={} callCount={}", (void*)player, count, sDrawWrapCount);
        return TJS_E_INVALIDPARAM;
    }
    if(sDrawWrapCount <= 5 || sDrawWrapCount % 300 == 0) {
        if(auto l = LOGGER) l->info("Player_draw: calling draw, target={} callCount={}", (void*)p[0]->AsObjectNoAddRef(), sDrawWrapCount);
    }
    player->draw(p[0]->AsObjectNoAddRef());
    return TJS_S_OK;
}

static tjs_error Player_getStorage(tTJSVariant *r, tjs_int, tTJSVariant **,
                                   iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(player ? player->getStorage() : ttstr());
    return TJS_S_OK;
}

static tjs_error Player_setStorage(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                   iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->setStorage(ttstr(*p[0]));
    return TJS_S_OK;
}

// Timelines and variables
EMOTE_CALLBACK(Player_getVariableKeys, 0, 99, EMOTE_ANSWER(ToScript(emote.variableKeys()));)
EMOTE_CALLBACK(Player_getVariableFrameList, 1, 99,
    const auto &frames = emote.metadata().variableFrames;
    const auto it = frames.find(TextArg(count, p, 0));
    if(it == frames.end()) {
        if(r) r->Clear();
        return TJS_S_OK;
    }
    core::Variant list = core::Variant::array();
    for(const auto &f : it->second) {
        core::Variant d = core::Variant::dictionary();
        d.set("label", f.label);
        d.set("frame", f.frame);
        list.add(d);
    }
    EMOTE_ANSWER(ToScript(list));)
EMOTE_CALLBACK(EmotePlayer_getVariableRange, 1, 99,
    core::EmoteRange range;
    if(r) r->Clear();
    if(!emote.variableRange(TextArg(count, p, 0), range)) return TJS_S_OK;
    core::Variant d = core::Variant::dictionary();
    d.set("min", range.min);
    d.set("max", range.max);
    EMOTE_ANSWER(ToScript(d));)
EMOTE_CALLBACK(EmotePlayer_setVariableBuffer, 2, 99, emote.setVariableBuffer(TextArg(count, p, 0), Arg(count, p, 1));)
EMOTE_CALLBACK(EmotePlayer_getVariableBuffer, 1, 99, EMOTE_ANSWER(emote.variableBuffer(TextArg(count, p, 0)));)
EMOTE_CALLBACK(EmotePlayer_getVariableComposited, 1, 99, EMOTE_ANSWER(emote.variableComposited(TextArg(count, p, 0)));)
EMOTE_CALLBACK(Player_getMainTimelineLabelList, 0, 99, EMOTE_ANSWER(ToScript(emote.timelineLabels(false)));)
EMOTE_CALLBACK(Player_getDiffTimelineLabelList, 0, 99, EMOTE_ANSWER(ToScript(emote.timelineLabels(true)));)
EMOTE_CALLBACK(Player_playTimeline, 1, 2,
    emote.playTimeline(TextArg(count, p, 0), static_cast<int>(Arg(count, p, 1))); player->poseChanged();)
EMOTE_CALLBACK(Player_stopTimeline, 0, 1, emote.stopTimeline(TextArg(count, p, 0));)
EMOTE_CALLBACK(EmotePlayer_fadeInTimeline, 1, 3,
    emote.fadeInTimeline(TextArg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2)); player->poseChanged();)
EMOTE_CALLBACK(Player_fadeOutTimeline, 1, 3,
    emote.fadeOutTimeline(TextArg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2));)
EMOTE_CALLBACK(Player_setTimelineBlendRatio, 2, 5,
    emote.setTimelineBlendRatio(TextArg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2), Arg(count, p, 3),
                                Arg(count, p, 4) != 0.0);)
EMOTE_CALLBACK(Player_getTimelineBlendRatio, 1, 99, EMOTE_ANSWER(emote.timelineBlendRatio(TextArg(count, p, 0)));)
EMOTE_CALLBACK(Player_isTimelinePlaying, 0, 1,
    EMOTE_ANSWER(static_cast<tjs_int>(emote.timelinePlaying(TextArg(count, p, 0))));)
EMOTE_CALLBACK(Player_getLoopTimeline, 1, 99, EMOTE_ANSWER(static_cast<tjs_int>(emote.loopTimeline(TextArg(count, p, 0))));)
EMOTE_CALLBACK(EmotePlayer_getTimelineTotalFrameCount, 1, 99,
    EMOTE_ANSWER(emote.timelineTotalFrameCount(TextArg(count, p, 0)));)
EMOTE_CALLBACK(Player_getAnimating, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(emote.animating()));)

// The place, the colour, the wind
EMOTE_CALLBACK(EmotePlayer_setCoord, 2, 4,
    emote.setCoord(Arg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2), Arg(count, p, 3));)
EMOTE_CALLBACK(Player_setScale, 1, 3, emote.setScale(Arg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2));)
EMOTE_CALLBACK(Player_setRotate, 1, 3, emote.setRotate(Arg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2));)
EMOTE_CALLBACK(EmotePlayer_setColor, 1, 3,
    emote.setColor(static_cast<uint32_t>(p[0]->AsInteger()), Arg(count, p, 1), Arg(count, p, 2));)
EMOTE_CALLBACK(EmotePlayer_setMirror, 1, 99, emote.setMirror(p[0]->operator bool()); player->poseChanged();)
EMOTE_CALLBACK(EmotePlayer_getMirror, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(emote.mirror()));)
EMOTE_CALLBACK(EmotePlayer_startWind, 5, 99,
    emote.startWind(Arg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2), Arg(count, p, 3), Arg(count, p, 4));)
EMOTE_CALLBACK(EmotePlayer_stopWind, 0, 99, emote.stopWind();)
// The original reads the name where x should be, so its first number is y (0x100670e0).
EMOTE_CALLBACK(EmotePlayer_setOuterForce, 3, 5,
    emote.setOuterForce(TextArg(count, p, 0), 0.0, Arg(count, p, 1), Arg(count, p, 3), Arg(count, p, 4));)
#define EMOTE_SCALE(kind)                                                                              \
    EMOTE_CALLBACK(EmotePlayer_get_##kind, 0, 99, EMOTE_ANSWER(static_cast<tjs_real>(emote.kind));) \
    EMOTE_CALLBACK(EmotePlayer_set_##kind, 1, 99, emote.kind = static_cast<float>(Arg(count, p, 0));)
EMOTE_SCALE(hairScale)
EMOTE_SCALE(bustScale)
EMOTE_SCALE(partsScale)
EMOTE_CALLBACK(EmotePlayer_getMeshDivisionRatio, 0, 99, EMOTE_ANSWER(player->meshDivisionRatio);)
EMOTE_CALLBACK(EmotePlayer_setMeshDivisionRatio, 1, 99, player->meshDivisionRatio = Arg(count, p, 0, 1.0);)
EMOTE_CALLBACK(EmotePlayer_getPixelateDivision, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(player->pixelateDivision));)
EMOTE_CALLBACK(EmotePlayer_setPixelateDivision, 1, 99,
    player->pixelateDivision = static_cast<int>(Arg(count, p, 0)); player->poseChanged();)
EMOTE_CALLBACK(EmotePlayer_getDirectEdit, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(emote.directEdit));)
EMOTE_CALLBACK(EmotePlayer_setDirectEdit, 1, 99, emote.directEdit = p[0]->operator bool();)
EMOTE_CALLBACK(EmotePlayer_getBlinkSuspend, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(emote.blinkSuspended));)
EMOTE_CALLBACK(EmotePlayer_setBlinkSuspend, 1, 99, emote.blinkSuspended = p[0]->operator bool();)
EMOTE_CALLBACK(EmotePlayer_getSelectorEnabled, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(emote.selectorEnabled()));)
EMOTE_CALLBACK(EmotePlayer_setSelectorEnabled, 1, 99,
    emote.setSelectorEnabled(p[0]->operator bool()); player->poseChanged();)
EMOTE_CALLBACK(EmotePlayer_isSelectorTarget, 1, 99,
    EMOTE_ANSWER(static_cast<tjs_int>(emote.isSelectorTarget(TextArg(count, p, 0))));)
EMOTE_CALLBACK(EmotePlayer_activateSelectorTarget, 1, 99,
    emote.activateSelectorTarget(TextArg(count, p, 0)); player->poseChanged();)
EMOTE_CALLBACK(EmotePlayer_deactivateSelectorTarget, 1, 99,
    emote.deactivateSelectorTarget(TextArg(count, p, 0)); player->poseChanged();)
// contains(label, x, y): is the point in the shape of that layer (0x10068150)? The only shape
// in the models of the game is the point, and nothing lies in a point.
EMOTE_CALLBACK(EmotePlayer_contains, 3, 99, EMOTE_ANSWER(static_cast<tjs_int>(0));)
EMOTE_CALLBACK(EmotePlayer_skip, 0, 99, emote.skip(); player->poseChanged();)
EMOTE_CALLBACK(EmotePlayer_pass, 0, 99, emote.pass(); player->poseChanged();)

static tjs_error EmotePlayer_initPhysics(tTJSVariant *, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {
    // The argument is the metadata of the file that the player shows.
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    player->initPhysics();
    return TJS_S_OK;
}

static tjs_error EmotePlayer_noop(tTJSVariant *r, tjs_int, tTJSVariant **,
                                  iTJSDispatch2 *) {
    if(r) r->Clear();
    return TJS_S_OK;
}

NCB_REGISTER_SUBCLASS_DELAY(Player) {
    NCB_CONSTRUCTOR(());
    NCB_PROPERTY_RAW_CALLBACK(useD3D, Player_getUseD3D, Player_setUseD3D, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK(enableD3D, Player_getEnableD3D, Player_setEnableD3D, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(playing, Player_getPlaying, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(allplaying, Player_getAllplaying, 0);
    NCB_PROPERTY_RAW_CALLBACK(storage, Player_getStorage, Player_setStorage, 0);
    NCB_PROPERTY_RAW_CALLBACK(motion, Player_getMotion, Player_setMotion, 0);
    NCB_PROPERTY_RAW_CALLBACK(chara, Player_getChara, Player_setChara, 0);
    NCB_PROPERTY_RAW_CALLBACK(tickCount, Player_getTickCount, Player_setTickCount, 0);
    NCB_PROPERTY_RAW_CALLBACK(lastTime, Player_getLastTime, Player_setLastTime, 0);
    NCB_PROPERTY_RAW_CALLBACK(speed, Player_getSpeed, Player_setSpeed, 0);
    NCB_PROPERTY_RAW_CALLBACK(completionType, Player_getCompletionType, Player_setCompletionType, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(variableKeys, Player_getVariableKeys, 0);
    NCB_PROPERTY_RAW_CALLBACK(outline, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(colorWeight, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(onAction, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(tags, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(show, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(smoothing, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(play, Player_play, 0);
    NCB_METHOD_RAW_CALLBACK(stop, Player_stop, 0);
    NCB_METHOD_RAW_CALLBACK(progress, Player_progress, 0);
    NCB_METHOD_RAW_CALLBACK(skip, Player_skip, 0);
    NCB_METHOD_RAW_CALLBACK(skipToSync, Player_skipToSync, 0);
    NCB_METHOD_RAW_CALLBACK(setDrawAffineTranslateMatrix, Player_setDrawAffineTranslateMatrix, 0);
    NCB_METHOD_RAW_CALLBACK(setCoord, Player_setCoord, 0);
    NCB_METHOD_RAW_CALLBACK(setFlip, Player_setFlip, 0);
    NCB_METHOD_RAW_CALLBACK(setRotate, Player_setRotate, 0);
    NCB_METHOD_RAW_CALLBACK(setScale, Player_setScale, 0);
    NCB_PROPERTY_RAW_CALLBACK(flipX, Player_getFlipX, Player_setFlipX, 0);
    NCB_PROPERTY_RAW_CALLBACK(flipY, Player_getFlipY, Player_setFlipY, 0);
    NCB_METHOD_RAW_CALLBACK(contains, Player_contains, 0);
    NCB_METHOD_RAW_CALLBACK(getCommandList, Player_getCommandList, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerMotion, Player_getLayerMotion, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerGetter, Player_getLayerGetter, 0);
    NCB_METHOD_RAW_CALLBACK(clear, Player_clear, 0);
    NCB_METHOD_RAW_CALLBACK(draw, Player_draw, 0);
    NCB_METHOD_RAW_CALLBACK(setVariable, Player_setVariable, 0);
    NCB_METHOD_RAW_CALLBACK(getVariable, Player_getVariable, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableFrameList, Player_getVariableFrameList, 0);
    NCB_METHOD_RAW_CALLBACK(setTimelineBlendRatio, Player_setTimelineBlendRatio, 0);
    NCB_METHOD_RAW_CALLBACK(getTimelineBlendRatio, Player_getTimelineBlendRatio, 0);
    NCB_METHOD_RAW_CALLBACK(fadeOutTimeline, Player_fadeOutTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(clone, EmotePlayer_noop, 0);
}

static tjs_error EmotePlayer_getMaskMode(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {
    auto *player = ncbInstanceAdaptor<motion::EmotePlayer>::GetNativeInstance(objthis);
    if(r) *r = tTJSVariant(player ? player->getMaskMode() : 0);
    return TJS_S_OK;
}
static tjs_error EmotePlayer_setMaskMode(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    auto *player = ncbInstanceAdaptor<motion::EmotePlayer>::GetNativeInstance(objthis);
    if(player && count >= 1) player->setMaskMode((tjs_int)*p[0]);
    return TJS_S_OK;
}

static tjs_error EmotePlayer_getLoopTime(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
    if(r) *r = tTJSVariant(static_cast<tjs_int>(-1));
    return TJS_S_OK;
}

EMOTE_CALLBACK(EmotePlayer_getPlayingTimelineInfoList, 0, 99,
    core::Variant list = core::Variant::array();
    for(const auto &t : emote.playingTimelines()) {
        core::Variant d = core::Variant::dictionary();
        d.set("label", t.label);
        d.set("flags", t.flags);
        d.set("blendRatio", t.blendRatio);
        list.add(d);
    }
    EMOTE_ANSWER(ToScript(list));)
EMOTE_CALLBACK(EmotePlayer_serialize, 0, 99, EMOTE_ANSWER(ToScript(emote.serialize()));)
EMOTE_CALLBACK(EmotePlayer_unserialize, 1, 99,
    if(p[0]->Type() == tvtObject) emote.unserialize(FromScript(*p[0]));
    player->poseChanged();)

NCB_REGISTER_SUBCLASS_DELAY(EmotePlayer) {
    NCB_CONSTRUCTOR((ResourceManager));
    NCB_PROPERTY(useD3D, getUseD3D, setUseD3D);
    NCB_PROPERTY_RAW_CALLBACK(maskMode, EmotePlayer_getMaskMode, EmotePlayer_setMaskMode, 0);

    // Reuse Player methods since EmotePlayer inherits from Player and GetPlayerInstance supports it
    NCB_PROPERTY_RAW_CALLBACK_RO(playing, Player_getPlaying, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(allplaying, Player_getAllplaying, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(animating, Player_getAnimating, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(loopTime, EmotePlayer_getLoopTime, 0);
    NCB_PROPERTY_RAW_CALLBACK(storage, Player_getStorage, Player_setStorage, 0);
    NCB_PROPERTY_RAW_CALLBACK(motion, Player_getMotion, Player_setMotion, 0);
    NCB_PROPERTY_RAW_CALLBACK(chara, Player_getChara, Player_setChara, 0);
    NCB_PROPERTY_RAW_CALLBACK(tickCount, Player_getTickCount, Player_setTickCount, 0);
    NCB_PROPERTY_RAW_CALLBACK(lastTime, Player_getLastTime, Player_setLastTime, 0);
    NCB_PROPERTY_RAW_CALLBACK(speed, Player_getSpeed, Player_setSpeed, 0);
    NCB_PROPERTY_RAW_CALLBACK(completionType, Player_getCompletionType, Player_setCompletionType, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(variableKeys, Player_getVariableKeys, 0);
    NCB_PROPERTY_RAW_CALLBACK(outline, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(colorWeight, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(onAction, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(tags, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(show, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(smoothing, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(play, Player_play, 0);
    NCB_METHOD_RAW_CALLBACK(stop, Player_stop, 0);
    NCB_METHOD_RAW_CALLBACK(progress, Player_progress, 0);
    NCB_METHOD_RAW_CALLBACK(skip, EmotePlayer_skip, 0);
    NCB_METHOD_RAW_CALLBACK(skipToSync, Player_skipToSync, 0);
    NCB_METHOD_RAW_CALLBACK(setDrawAffineTranslateMatrix, Player_setDrawAffineTranslateMatrix, 0);
    NCB_METHOD_RAW_CALLBACK(setCoord, EmotePlayer_setCoord, 0);
    NCB_METHOD_RAW_CALLBACK(contains, EmotePlayer_contains, 0);
    NCB_METHOD_RAW_CALLBACK(getCommandList, Player_getCommandList, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerMotion, Player_getLayerMotion, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerGetter, Player_getLayerGetter, 0);
    NCB_METHOD_RAW_CALLBACK(clear, Player_clear, 0);
    NCB_METHOD_RAW_CALLBACK(draw, Player_draw, 0);
    NCB_METHOD_RAW_CALLBACK(setVariable, Player_setVariable, 0);
    NCB_METHOD_RAW_CALLBACK(getVariable, Player_getVariable, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableFrameList, Player_getVariableFrameList, 0);

    NCB_METHOD_RAW_CALLBACK(getMainTimelineLabelList, Player_getMainTimelineLabelList, 0);
    NCB_METHOD_RAW_CALLBACK(getDiffTimelineLabelList, Player_getDiffTimelineLabelList, 0);
    NCB_METHOD_RAW_CALLBACK(getPlayingTimelineInfoList, EmotePlayer_getPlayingTimelineInfoList, 0);
    NCB_METHOD_RAW_CALLBACK(getLoopTimeline, Player_getLoopTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(getTimelinePlaying, Player_isTimelinePlaying, 0);
    NCB_METHOD_RAW_CALLBACK(getPlayingTimelines, EmotePlayer_getPlayingTimelineInfoList, 0);
    NCB_METHOD_RAW_CALLBACK(isTimelinePlaying, Player_isTimelinePlaying, 0);
    NCB_METHOD_RAW_CALLBACK(timelinePlaying, Player_isTimelinePlaying, 0);
    NCB_METHOD_RAW_CALLBACK(initPhysics, EmotePlayer_initPhysics, 0);
    NCB_METHOD_RAW_CALLBACK(setColor, EmotePlayer_setColor, 0);
    NCB_METHOD_RAW_CALLBACK(pass, EmotePlayer_pass, 0);
    NCB_METHOD_RAW_CALLBACK(startWind, EmotePlayer_startWind, 0);
    NCB_METHOD_RAW_CALLBACK(stopWind, EmotePlayer_stopWind, 0);
    NCB_METHOD_RAW_CALLBACK(serialize, EmotePlayer_serialize, 0);
    NCB_METHOD_RAW_CALLBACK(unserialize, EmotePlayer_unserialize, 0);
    NCB_METHOD_RAW_CALLBACK(stopTimeline, Player_stopTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(playTheLoopTimeline, Player_playTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(playTimeline, Player_playTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(setTimelineBlendRatio, Player_setTimelineBlendRatio, 0);
    NCB_METHOD_RAW_CALLBACK(getTimelineBlendRatio, Player_getTimelineBlendRatio, 0);
    NCB_METHOD_RAW_CALLBACK(fadeOutTimeline, Player_fadeOutTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(clone, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(getSnapshot, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(getScenePointData, EmotePlayer_noop, 0);
    // _drawAffine members (called every frame before draw)
    NCB_METHOD_RAW_CALLBACK(setRotate, Player_setRotate, 0);
    NCB_METHOD_RAW_CALLBACK(setScale, Player_setScale, 0);
    NCB_METHOD_RAW_CALLBACK(setBustScale, EmotePlayer_set_bustScale, 0);
    NCB_METHOD_RAW_CALLBACK(setHairScale, EmotePlayer_set_hairScale, 0);
    NCB_METHOD_RAW_CALLBACK(setPartsScale, EmotePlayer_set_partsScale, 0);
    NCB_PROPERTY_RAW_CALLBACK(bustScale, EmotePlayer_get_bustScale, EmotePlayer_set_bustScale, 0);
    NCB_PROPERTY_RAW_CALLBACK(hairScale, EmotePlayer_get_hairScale, EmotePlayer_set_hairScale, 0);
    NCB_PROPERTY_RAW_CALLBACK(partsScale, EmotePlayer_get_partsScale, EmotePlayer_set_partsScale, 0);
    NCB_PROPERTY_RAW_CALLBACK(meshDivisionRatio, EmotePlayer_getMeshDivisionRatio, EmotePlayer_setMeshDivisionRatio, 0);
    NCB_PROPERTY_RAW_CALLBACK(pixelateDivision, EmotePlayer_getPixelateDivision, EmotePlayer_setPixelateDivision, 0);
    NCB_PROPERTY_RAW_CALLBACK(directEdit, EmotePlayer_getDirectEdit, EmotePlayer_setDirectEdit, 0);
    NCB_PROPERTY_RAW_CALLBACK(blinkSuspend, EmotePlayer_getBlinkSuspend, EmotePlayer_setBlinkSuspend, 0);
    NCB_PROPERTY_RAW_CALLBACK(selectorEnabled, EmotePlayer_getSelectorEnabled, EmotePlayer_setSelectorEnabled, 0);
    NCB_METHOD_RAW_CALLBACK(isSelectorTarget, EmotePlayer_isSelectorTarget, 0);
    NCB_METHOD_RAW_CALLBACK(activateSelectorTarget, EmotePlayer_activateSelectorTarget, 0);
    NCB_METHOD_RAW_CALLBACK(deactivateSelectorTarget, EmotePlayer_deactivateSelectorTarget, 0);
    NCB_METHOD_RAW_CALLBACK(setMirror, EmotePlayer_setMirror, 0);
    NCB_PROPERTY_RAW_CALLBACK(mirror, EmotePlayer_getMirror, EmotePlayer_setMirror, 0);
    NCB_METHOD_RAW_CALLBACK(setOuterForce, EmotePlayer_setOuterForce, 0);
    NCB_METHOD_RAW_CALLBACK(fadeInTimeline, EmotePlayer_fadeInTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(getTimelineTotalFrameCount, EmotePlayer_getTimelineTotalFrameCount, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableRange, EmotePlayer_getVariableRange, 0);
    NCB_METHOD_RAW_CALLBACK(setVariableBuffer, EmotePlayer_setVariableBuffer, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableBuffer, EmotePlayer_getVariableBuffer, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableComposited, EmotePlayer_getVariableComposited, 0);
}

static tjs_error ResourceManager_unload(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                        iTJSDispatch2 *objthis) {
    auto *manager = ncbInstanceAdaptor<motion::ResourceManager>::GetNativeInstance(objthis);
    if(!manager || count < 1) return TJS_E_INVALIDPARAM;
    manager->unload(ttstr(*p[0]));
    return TJS_S_OK;
}

static tjs_error ResourceManager_clearCache(tTJSVariant *, tjs_int, tTJSVariant **,
                                            iTJSDispatch2 *objthis) {
    auto *manager = ncbInstanceAdaptor<motion::ResourceManager>::GetNativeInstance(objthis);
    if(!manager) return TJS_E_INVALIDPARAM;
    manager->clearCache();
    return TJS_S_OK;
}

NCB_REGISTER_SUBCLASS(ResourceManager) {
    NCB_CONSTRUCTOR((iTJSDispatch2 *, tjs_int));
    NCB_METHOD(load);
    NCB_METHOD_RAW_CALLBACK(unload, ResourceManager_unload, 0);
    NCB_METHOD_RAW_CALLBACK(clearCache, ResourceManager_clearCache, 0);
    NCB_METHOD_RAW_CALLBACK(setEmotePSBDecryptSeed,
                            &ResourceManager::setEmotePSBDecryptSeed,
                            TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(setEmotePSBDecryptFunc,
                            &ResourceManager::setEmotePSBDecryptFunc,
                            TJS_STATICMEMBER);
}

class Motion {
public:
    static tjs_error getPlayFlagForce(tTJSVariant *r, tjs_int, tTJSVariant **,
                                      iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(1));
        return TJS_S_OK;
    }

    static tjs_error getShapeTypePoint(tTJSVariant *r, tjs_int, tTJSVariant **,
                                       iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
        return TJS_S_OK;
    }

    static tjs_error getShapeTypeCircle(tTJSVariant *r, tjs_int, tTJSVariant **,
                                        iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(1));
        return TJS_S_OK;
    }

    static tjs_error getShapeTypeRect(tTJSVariant *r, tjs_int, tTJSVariant **,
                                      iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(2));
        return TJS_S_OK;
    }

    static tjs_error getMaskModeAlpha(tTJSVariant *r, tjs_int, tTJSVariant **,
                                      iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
        return TJS_S_OK;
    }

    static tjs_error getMaskModeAdd(tTJSVariant *r, tjs_int, tTJSVariant **,
                                    iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(1));
        return TJS_S_OK;
    }

    static tjs_error getShapeTypeQuad(tTJSVariant *r, tjs_int, tTJSVariant **,
                                      iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(3));
        return TJS_S_OK;
    }

    static tjs_error setEnableD3D(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                  iTJSDispatch2 *) {
        if(count == 1 && (*p)->Type() == tvtInteger) {
            _enableD3D = static_cast<bool>(**p);
            return TJS_S_OK;
        }
        return TJS_E_INVALIDPARAM;
    }

    static tjs_error getEnableD3D(tTJSVariant *r, tjs_int, tTJSVariant **,
                                  iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
        return TJS_S_OK;
    }

private:
    // must default to false so the game routes E-mote through the
    // AffineSourceMotion (software) path instead of Motion.D3DAdaptor
    inline static bool _enableD3D = false;
};

NCB_REGISTER_CLASS(Motion) {
    NCB_PROPERTY_RAW_CALLBACK(enableD3D, Motion::getEnableD3D,
                              Motion::setEnableD3D, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(PlayFlagForce, Motion::getPlayFlagForce, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(ShapeTypePoint, Motion::getShapeTypePoint, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(ShapeTypeCircle, Motion::getShapeTypeCircle, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(ShapeTypeRect, Motion::getShapeTypeRect, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(ShapeTypeQuad, Motion::getShapeTypeQuad, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(MaskModeAlpha, Motion::getMaskModeAlpha, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(MaskModeAdd, Motion::getMaskModeAdd, TJS_STATICMEMBER);
    NCB_SUBCLASS(ResourceManager, ResourceManager);
    NCB_SUBCLASS(Player, Player);
    NCB_SUBCLASS(EmotePlayer, EmotePlayer);
    NCB_SUBCLASS(SeparateLayerAdaptor, SeparateLayerAdaptor);
}

static void PreRegistCallback() {}

static void PostUnregistCallback() {}

NCB_PRE_REGIST_CALLBACK(PreRegistCallback);
NCB_POST_UNREGIST_CALLBACK(PostUnregistCallback);
