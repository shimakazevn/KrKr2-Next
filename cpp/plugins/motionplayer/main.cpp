//
// Created by LiDon on 2025/9/13.
// Port of emoteplayer.dll; what is still missing stands in PORT_STATUS.md.
//
#include <type_traits>
#include <spdlog/spdlog.h>
#include "tjs.h"
#include "tjsDictionary.h"
#include "ncbind.hpp"
#include "psbfile/PSBFile.h"

#include "ResourceManager.h"
#include "LayerMesh.h"
#include "EmotePlayer.h"
#include "Player.h"
#include "SeparateLayerAdaptor.h"
#include "Sources.h"
#include "PsbScript.h"
#include "core/EmoteConverge.h"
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
    if(!target) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    return target->FuncCall(0, TJS_W("loadImages"), nullptr, r, count, p, target);
}

static tjs_error SeparateLayerAdaptor_fillRect(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                               iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    auto *target = GetSeparateAdaptorRenderTarget(adaptor);
    if(!target) return TJS_E_NATIVECLASSCRASH;
    if(count < 5) return TJS_E_BADPARAMCOUNT;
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
    if(!target) return TJS_E_NATIVECLASSCRASH;
    if(count < 9) return TJS_E_BADPARAMCOUNT;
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
    if(!target) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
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

static tjs_error SeparateLayerAdaptor_assign(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    auto *adaptor = GetSeparateLayerAdaptorInstance(objthis);
    if(!adaptor) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    auto *from = p[0]->AsObjectNoAddRef() ? GetSeparateLayerAdaptorInstance(p[0]->AsObjectNoAddRef()) : nullptr;
    if(!from) return TJS_E_INVALIDPARAM;
    adaptor->assign(*from);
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
    NCB_PROPERTY(absolute, getAbsolute, setAbsolute);
    NCB_PROPERTY(targetLayer, getTargetLayer, setTargetLayer);
    NCB_METHOD(clear);
    NCB_METHOD_RAW_CALLBACK(assign, SeparateLayerAdaptor_assign, 0);
}

static motion::Player *GetPlayerInstance(iTJSDispatch2 *objthis);
// A property of each player (0x1002feb0, 0x10067fb0). It only says that Direct3D may be used; without it (getD3DAvailable) the
// original draws to layers, too (0x100496b0). Asked of the class instead of a player the original throws; scripts of the game do
// ask there and want a number, not an object.
static tjs_error Player_getUseD3D(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {
    const auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(static_cast<tjs_int>(player && player->useD3D));
    return TJS_S_OK;
}
static tjs_error Player_setUseD3D(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    if(auto *player = GetPlayerInstance(objthis)) player->useD3D = p[0]->operator bool();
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
        if(motion::EffectLog::on())                                                                \
            player->logCall(count > 0 && p[0]->Type() == tvtVoid ? #name "(void)" : #name, std::strstr(#name, "Timeline") && count > 0 ? 1 : std::strcmp(#name, "Player_setVariable") ? 0 : 2, \
                            count > 0 && p[0]->Type() == tvtString ? TextArg(count, p, 0) : std::string(), count > 2 && Arg(count, p, 2) > 0.0, count > 1 ? Arg(count, p, 1) : 0.0); \
        __VA_ARGS__                                                                                \
        return TJS_S_OK;                                                                           \
    }
#define EMOTE_ANSWER(value) do { if(r) *r = (value); } while(false)

EMOTE_CALLBACK(Player_setVariable, 2, 4,
    if(player->isCharacter()) emote.setVariable(TextArg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2), Arg(count, p, 3));
    else {
        if(count > 3) return TJS_E_BADPARAMCOUNT;
        player->setMotionVariable(TextArg(count, p, 0), Arg(count, p, 1), static_cast<int>(Arg(count, p, 2)));
    }
    player->poseChanged();)
EMOTE_CALLBACK(Player_getVariable, 1, 99,
    if(player->isCharacter()) EMOTE_ANSWER(emote.variable(TextArg(count, p, 0)));
    else EMOTE_ANSWER(player->model() ? player->model()->variableNamed(TextArg(count, p, 0)) : 0.0);)

// ---- the motion of a player and its layers, see LayerAccess.h

// A property of the clock of the motion. before: what players without a motion answer.
#define CLOCK_GETTER(callback, name, before)                                                       \
    static tjs_error callback(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *objthis) {    \
        auto *player = GetPlayerInstance(objthis);                                                 \
        if(!player) return TJS_E_NATIVECLASSCRASH;                                                 \
        tTJSVariant value;                                                                         \
        const auto *model = player->model();                                                       \
        if(!model || !script::getClock(*model, TJS_W(name), value)) value = tTJSVariant(before);   \
        if(r) *r = value;                                                                          \
        return TJS_S_OK;                                                                           \
    }
CLOCK_GETTER(Player_getPlaying, "playing", player->getPlaying())
CLOCK_GETTER(Player_getAllplaying, "allplaying", player->getAllplaying())
CLOCK_GETTER(Player_getTickCount, "tickCount", player->getTickCount())
CLOCK_GETTER(Player_getFrameTickCount, "frameTickCount", player->getTickCount() * 60.0 / 1000.0)
CLOCK_GETTER(Player_getLastTime, "lastTime", player->getLastTime())
CLOCK_GETTER(Player_getLoopTime, "loopTime", static_cast<tjs_int>(-1))
CLOCK_GETTER(Player_getFrameLastTime, "frameLastTime", player->getLastTime() * 60.0 / 1000.0)
CLOCK_GETTER(Player_getFrameLoopTime, "frameLoopTime", static_cast<tjs_int>(-1))
CLOCK_GETTER(Player_getSyncWaiting, "syncWaiting", static_cast<tjs_int>(0))
CLOCK_GETTER(Player_getTags, "tags", tTJSVariant())
#undef CLOCK_GETTER

// A method or property of a player: body has player, count, p and r.
#define PLAYER_CALLBACK(name, min, ...)                                                            \
    static tjs_error name(tTJSVariant *r, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) { \
        auto *player = GetPlayerInstance(objthis);                                                 \
        if(!player) return TJS_E_NATIVECLASSCRASH;                                                 \
        if(count < (min)) return TJS_E_BADPARAMCOUNT;                                              \
        __VA_ARGS__                                                                                \
        return TJS_S_OK;                                                                           \
    }

PLAYER_CALLBACK(Player_setTickCount, 1, player->setTickCount(p[0]->AsReal());)
PLAYER_CALLBACK(Player_setFrameTickCount, 1, player->setTickCount(p[0]->AsReal() * 1000.0 / 60.0);)
PLAYER_CALLBACK(Player_getMotionKey, 0, EMOTE_ANSWER(player->motionKey());)
PLAYER_CALLBACK(Player_setMotionKey, 1, player->setMotionKey(*p[0]);)
PLAYER_CALLBACK(Player_setStealthMotion, 1, const script::FindOf find(*player, objthis); player->setStealthMotion(ttstr(*p[0]));)
PLAYER_CALLBACK(Player_getOnAction, 0, EMOTE_ANSWER(player->onAction);)
PLAYER_CALLBACK(Player_setOnAction, 1, player->onAction = *p[0];)
PLAYER_CALLBACK(Player_getOnSync, 0, EMOTE_ANSWER(player->onSync);)
PLAYER_CALLBACK(Player_setOnSync, 1, player->onSync = *p[0];)
PLAYER_CALLBACK(Player_getStealthChara, 0, EMOTE_ANSWER(player->getStealthChara());)
PLAYER_CALLBACK(Player_setStealthChara, 1, player->setStealthChara(ttstr(*p[0]));)
PLAYER_CALLBACK(Player_getStealthMotion, 0, EMOTE_ANSWER(player->getStealthMotion());)
PLAYER_CALLBACK(Player_getSyncActive, 0, EMOTE_ANSWER(tTJSVariant(static_cast<tjs_int>(!player->model() || player->model()->syncActive)));)
PLAYER_CALLBACK(Player_setSyncActive, 1, if(auto *model = player->model()) model->syncActive = p[0]->operator bool();)
PLAYER_CALLBACK(Player_releaseSyncWait, 0, if(auto *model = player->model()) model->releaseSync();)
PLAYER_CALLBACK(Player_getCommandList, 0,
    auto *model = player->model();
    if(model) model->world().meshDivisionRatio = player->meshDivisionRatio;
    if(model) model->setColor(player->getColorWeight());
    const tTJSVariant commands = model ? script::commandList(*model, player->rootPlace()) : script::list({});
    if(model) model->setColor(0xFF808080u);
    player->poseChanged();
    EMOTE_ANSWER(commands);)
PLAYER_CALLBACK(Player_getOutline, 0, EMOTE_ANSWER(player->outline);)
PLAYER_CALLBACK(Player_setOutline, 1, player->outline = *p[0]; player->linesChanged();)
PLAYER_CALLBACK(Player_getMeshline, 0, EMOTE_ANSWER(player->meshline);)
PLAYER_CALLBACK(Player_setMeshline, 1, player->meshline = *p[0]; player->linesChanged();)
PLAYER_CALLBACK(Player_calcViewParam, 2, p[1]->AsObjectNoAddRef(); script::calcViewParam(*player, p[0]->AsReal(), *p[1]); player->followCamera();)
PLAYER_CALLBACK(Player_getHasCamera, 0, EMOTE_ANSWER(script::whole(player->model() && player->model()->hasCamera()));)
PLAYER_CALLBACK(Player_getCameraAlive, 0, EMOTE_ANSWER(script::whole(player->cameraAlive));)
PLAYER_CALLBACK(Player_getCameraActive, 0, EMOTE_ANSWER(script::whole(player->cameraActive));)
PLAYER_CALLBACK(Player_setCameraActive, 1, player->cameraActive = p[0]->operator bool();)
static const core::MotionPlayer &SeenBy(motion::Player &player) {
    static const core::MotionLibrary none;
    static const core::MotionPlayer nothing(none);
    const auto *model = player.model();
    return model ? *model : nothing;
}
static tTJSVariant ToScript(const std::array<double, 3> &at) {
    return script::list({ script::real(at[0]), script::real(at[1]), script::real(at[2]) });
}
PLAYER_CALLBACK(Player_getCameraFOV, 0, EMOTE_ANSWER(script::real(SeenBy(*player).cameraFOV));)
PLAYER_CALLBACK(Player_getCameraPosition, 0, EMOTE_ANSWER(ToScript(SeenBy(*player).cameraPosition));)
PLAYER_CALLBACK(Player_getCameraTarget, 0, EMOTE_ANSWER(ToScript(SeenBy(*player).cameraTarget));)
PLAYER_CALLBACK(Player_getAngleDeg, 0, EMOTE_ANSWER(script::real(player->getAngle()));)
PLAYER_CALLBACK(Player_setAngleDeg, 1, player->setAngle(p[0]->AsReal());)
PLAYER_CALLBACK(Player_getAngleRad, 0, EMOTE_ANSWER(script::real(player->getAngle() * 6.283185307179586 / 360.0));)
PLAYER_CALLBACK(Player_setAngleRad, 1, player->setAngle(p[0]->AsReal() * 360.0 / 6.283185307179586);)
PLAYER_CALLBACK(Player_setCameraOffset, 2, player->cameraOffset = { p[0]->AsReal(), p[1]->AsReal() };)
PLAYER_CALLBACK(Player_getCameraOffset, 0,
    EMOTE_ANSWER(script::dictionary({ { TJS_W("x"), script::real(player->cameraOffset.x) }, { TJS_W("y"), script::real(player->cameraOffset.y) } }));)
PLAYER_CALLBACK(Player_getColorWeight, 0, EMOTE_ANSWER(tTJSVariant(static_cast<tjs_int64>(player->getColorWeight())));)
PLAYER_CALLBACK(Player_setColorWeight, 1, player->setColorWeight(static_cast<tjs_uint32>(p[0]->AsInteger()));)
PLAYER_CALLBACK(Player_getX, 0, EMOTE_ANSWER(script::real(player->place().x));)
PLAYER_CALLBACK(Player_getY, 0, EMOTE_ANSWER(script::real(player->place().y));)
PLAYER_CALLBACK(Player_setX, 1, player->setCoord(p[0]->AsReal(), player->place().y);)
PLAYER_CALLBACK(Player_setY, 1, player->setCoord(player->place().x, p[0]->AsReal());)

static script::Place PlaceOf(iTJSDispatch2 *objthis) { return script::Place(objthis, GetPlayerInstance); }

PLAYER_CALLBACK(Player_getLayerNames, 1,
    const auto *model = player->model();
    EMOTE_ANSWER(model ? script::layerNames(*model, ttstr(*p[0]).AsStdString()) : script::list({}));)
PLAYER_CALLBACK(Player_getLayerGetterList, 0,
    const auto *model = player->model();
    EMOTE_ANSWER(model ? script::layerGetterList(*model, PlaceOf(objthis)) : script::list({}));)
PLAYER_CALLBACK(Player_getLayerSetter, 1,
    const auto *model = player->model();
    EMOTE_ANSWER(model ? script::layerSetter(*model, PlaceOf(objthis), ttstr(*p[0]).AsStdString()) : tTJSVariant());)
PLAYER_CALLBACK(Player_getLayerMotion, 1,
    // the buttons of pictures without a motion are found in the player itself
    const auto *model = player->model();
    EMOTE_ANSWER(model ? script::layerMotion(*model, PlaceOf(objthis), ttstr(*p[0]).AsStdString())
                       : tTJSVariant(objthis, objthis));)
PLAYER_CALLBACK(Player_getLayerGetter, 1,
    if(const auto *model = player->model()) {
        EMOTE_ANSWER(script::layerGetter(*model, PlaceOf(objthis), ttstr(*p[0]).AsStdString()));
    } else if(iTJSDispatch2 *obj = player->createLayerGetter(objthis, ttstr(*p[0]))) {
        const tTJSVariant value = script::take(obj);
        EMOTE_ANSWER(value);
    })
// 0x1005d350
PLAYER_CALLBACK(Player_contains, 2,
    const auto *model = player->model();
    EMOTE_ANSWER(model ? tTJSVariant(static_cast<tjs_int>(script::contains(*model, player->rootPlace(), p[0]->AsReal(), p[1]->AsReal())))
                       : tTJSVariant(player->contains(static_cast<tjs_int>(p[0]->AsInteger()), static_cast<tjs_int>(p[1]->AsInteger()))));)

static tjs_error Player_getMotion(tTJSVariant *r, tjs_int, tTJSVariant **,
                                  iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(player ? player->getMotion() : ttstr());
    return TJS_S_OK;
}

static tjs_error Player_setMotion(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                  iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    const script::FindOf find(*player, objthis);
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
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    player->setChara(ttstr(*p[0]));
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
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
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
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    player->setCompletionType(static_cast<tjs_int>(**p));
    return TJS_S_OK;
}

static tjs_error Player_play(tTJSVariant *, tjs_int count, tTJSVariant **p,
                             iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 2) return TJS_E_BADPARAMCOUNT;
    const ttstr motion = ttstr(*p[0]);
    const auto all = static_cast<tjs_int>(p[1]->AsInteger());
    const script::FindOf find(*player, objthis);
    script::ManagerOf::hook(*player); // the script may have changed its methods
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
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    const script::GroundOf ground(*player, objthis);
    player->progress(static_cast<tjs_real>(p[0]->AsReal()));
    script::fire(*player, objthis);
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
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 6) return TJS_E_BADPARAMCOUNT;
    player->setDrawAffineTranslateMatrix(
        p[0]->AsReal(), p[1]->AsReal(), p[2]->AsReal(),
        p[3]->AsReal(), p[4]->AsReal(), p[5]->AsReal());
    return TJS_S_OK;
}

static tjs_error Player_setFlip(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 2) return TJS_E_BADPARAMCOUNT;
    player->setFlip(p[0]->operator bool(), p[1]->operator bool());
    return TJS_S_OK;
}

// The original has given its getter the wrong number of arguments: a script can set flipX and flipY, but not read them.
static tjs_error Player_getFlip(tTJSVariant *, tjs_int, tTJSVariant **, iTJSDispatch2 *) { return TJS_E_BADPARAMCOUNT; }
static tjs_error Player_setFlipX(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    player->setFlipX(p[0]->operator bool());
    return TJS_S_OK;
}
static tjs_error Player_setFlipY(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    player->setFlipY(p[0]->operator bool());
    return TJS_S_OK;
}

static tjs_error Player_setCoord(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 2) return TJS_E_BADPARAMCOUNT;
    player->setCoord(static_cast<tjs_real>(p[0]->AsReal()),
                     static_cast<tjs_real>(p[1]->AsReal()));
    return TJS_S_OK;
}

PLAYER_CALLBACK(Player_clear, 2, player->clear(p[0]->AsObjectNoAddRef(), *p[1]);)

static tjs_error Player_draw(tTJSVariant *, tjs_int count, tTJSVariant **p,
                             iTJSDispatch2 *objthis) {
    static int sDrawWrapCount = 0;
    sDrawWrapCount++;
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    if(sDrawWrapCount <= 5 || sDrawWrapCount % 300 == 0) {
        if(auto l = LOGGER) l->info("Player_draw: calling draw, target={} callCount={}", (void*)p[0]->AsObjectNoAddRef(), sDrawWrapCount);
    }
    script::draw(*player, p[0]->AsObjectNoAddRef());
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
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    player->setStorage(ttstr(*p[0]));
    return TJS_S_OK;
}

// Timelines and variables
EMOTE_CALLBACK(Player_getVariableKeys, 0, 99,
    if(player->isCharacter()) {
        EMOTE_ANSWER(player->physicsGiven() ? ToScript(emote.variableKeys()) : player->selectorTouched ? script::list({}) : tTJSVariant());
        return TJS_S_OK;
    }
    std::set<std::string> names; // 0x1002f060: those of the motion that plays
    if(const auto *model = player->model()) model->variables(names);
    std::vector<tTJSVariant> keys;
    for(const auto &n : names) keys.push_back(script::text(n));
    EMOTE_ANSWER(script::list(keys));)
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
PLAYER_CALLBACK(Player_getVariableRange, 1,
    double lo = DBL_MAX, hi = -DBL_MAX;
    if(const auto *model = player->model()) model->variableRange(ttstr(*p[0]).AsStdString(), lo, hi);
    EMOTE_ANSWER(lo <= hi ? script::dictionary({ { TJS_W("min"), script::real(lo) }, { TJS_W("max"), script::real(hi) } }) : tTJSVariant());)
PLAYER_CALLBACK(Player_getBounds, 0,
    double b[4];
    if(!player->bounds(b)) {
        EMOTE_ANSWER(script::dictionary({ { TJS_W("isValid"), script::whole(0) } }));
        return TJS_S_OK;
    }
    EMOTE_ANSWER(script::dictionary({ { TJS_W("left"), script::real(b[0]) }, { TJS_W("top"), script::real(b[1]) }, { TJS_W("right"), script::real(b[2]) },
                                      { TJS_W("bottom"), script::real(b[3]) }, { TJS_W("width"), script::real(b[2] - b[0]) },
                                      { TJS_W("height"), script::real(b[3] - b[1]) }, { TJS_W("isValid"), script::whole(1) } }));)
PLAYER_CALLBACK(Player_getResourceManager, 0, EMOTE_ANSWER(player->resourceManager);)
static bool ExistMotion(const motion::ResourceManager &rm, const ttstr &key, const std::string &path, core::MotionLibrary::Found *out = nullptr) {
    const auto parts = core::MotionLibrary::split(path, '/'); // motion/<chara>/<motion>
    if(parts.size() < 3) return false;
    core::MotionLibrary library;
    for(const auto &f : rm.getInstanceFilesSnapshot()) {
        if(f.second && f.second->getStructure()) library.add(f.first, f.second->getStructure());
    }
    core::MotionLibrary::Found found;
    return library.findMotion(rm.nameOf(key), parts[1], parts[2], out ? *out : found);
}
PLAYER_CALLBACK(Player_isExistMotion, 1,
    const auto *model = player->model();
    if(iTJSDispatch2 *rm = player->resourceManager.Type() == tvtObject ? player->resourceManager.AsObjectNoAddRef() : nullptr; rm && model) {
        // 0x1005afb0 asks the manager, whose method may be one of the script
        tTJSVariant from(model->file().empty() ? ttstr() : ttstr(TVPGetPlacedPath(ttstr(model->file().c_str())))),
            what(ttstr(("motion/" + model->chara + "/" + ttstr(*p[0]).AsStdString()).c_str())), answer, *q[2] = { &from, &what };
        if(TJS_SUCCEEDED(rm->FuncCall(0, TJS_W("isExistMotion"), nullptr, &answer, 2, q, rm))) {
            EMOTE_ANSWER(answer);
            return TJS_S_OK;
        }
    }
    core::MotionLibrary::Found found;
    EMOTE_ANSWER(script::whole(model && model->world().library->findMotion(model->file(), model->chara, ttstr(*p[0]).AsStdString(), found)));)
PLAYER_CALLBACK(Player_frameProgress, 1,
    const script::GroundOf ground(*player, objthis);
    player->progress(p[0]->AsReal() * 1000.0 / 60.0);
    script::fire(*player, objthis);)
PLAYER_CALLBACK(Player_modifyRoot, 0, if(auto *model = player->model()) model->root().poked = true; player->layerChanged();)
#define ROOT_LOOK(name, get, ...)                                                                  \
    PLAYER_CALLBACK(Player_get_##name, 0, const auto &look = player->rootLook(); EMOTE_ANSWER(get);) \
    PLAYER_CALLBACK(Player_set_##name, 1, auto look = player->rootLook(); __VA_ARGS__; player->setRootLook(look);)
ROOT_LOOK(zoomX, script::real(look.zoomX), look.zoomX = p[0]->AsReal())
ROOT_LOOK(zoomY, script::real(look.zoomY), look.zoomY = p[0]->AsReal())
ROOT_LOOK(slantX, script::real(look.slantX), look.slantX = p[0]->AsReal())
ROOT_LOOK(slantY, script::real(look.slantY), look.slantY = p[0]->AsReal())
ROOT_LOOK(opacity, script::whole(static_cast<tjs_int>(look.opacity)), look.opacity = static_cast<uint32_t>(p[0]->AsInteger()))
ROOT_LOOK(visible, script::whole(look.visible), look.visible = p[0]->operator bool())
ROOT_LOOK(coordinate, script::whole(look.coordinate), look.coordinate = static_cast<int>(p[0]->AsInteger()))
#undef ROOT_LOOK
PLAYER_CALLBACK(Player_setZoom, 2, auto look = player->rootLook(); look.zoomX = p[0]->AsReal(); look.zoomY = p[1]->AsReal(); player->setRootLook(look);)
PLAYER_CALLBACK(Player_setSlant, 2, auto look = player->rootLook(); look.slantX = p[0]->AsReal(); look.slantY = p[1]->AsReal(); player->setRootLook(look);)
static tTJSVariant OrderList(const std::array<int, 4> &from) {
    std::vector<tTJSVariant> order;
    for(int step : from) order.push_back(script::whole(step));
    return script::list(order);
}
// Each of the four steps once
static void ReadOrder(const tTJSVariant &from, std::array<int, 4> &to) {
    iTJSDispatch2 *array = from.Type() == tvtObject ? from.AsObjectNoAddRef() : nullptr;
    if(!array) TVPThrowExceptionMessage(TJS_W("illegul variable for transform order"));
    tTJSVariant size;
    array->PropGet(0, TJS_W("count"), nullptr, &size, array);
    if(size.AsInteger() != 4) TVPThrowExceptionMessage(TJS_W("illegul size of transform order"));
    std::array<int, 4> order{};
    unsigned seen = 0;
    for(int i = 0; i < 4; ++i) {
        tTJSVariant v;
        array->PropGetByNum(0, i, &v, array);
        const tjs_int64 step = v.AsInteger();
        if(step < 0 || step > 3 || (seen >> step & 1)) TVPThrowExceptionMessage(TJS_W("illegul variable for transform order"));
        seen |= 1u << step;
        order[i] = static_cast<int>(step);
    }
    to = order;
}
PLAYER_CALLBACK(Player_getTransformOrder, 0, EMOTE_ANSWER(OrderList(player->rootLook().order));)
PLAYER_CALLBACK(Player_setTransformOrder, 1,
    auto look = player->rootLook();
    ReadOrder(*p[0], look.order);
    player->setRootLook(look);)
static tjs_error Player_getDefaultOrder(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
    EMOTE_ANSWER(OrderList(motion::Player::RootLook::defaultOrder));
    return TJS_S_OK;
}
static tjs_error Player_setDefaultOrder(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    ReadOrder(*p[0], motion::Player::RootLook::defaultOrder);
    return TJS_S_OK;
}
static tjs_error Player_getDefaultSync(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
    EMOTE_ANSWER(script::whole(core::MotionPlayer::defaultSyncActive));
    return TJS_S_OK;
}
static tjs_error Player_setDefaultSync(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    core::MotionPlayer::defaultSyncActive = p[0]->operator bool();
    return TJS_S_OK;
}
// These belong to the model, and before there is one to nobody.
#define OF_MODEL(name, missing, get, ...)                                                          \
    PLAYER_CALLBACK(Player_get_##name, 0, const auto *model = player->model(); EMOTE_ANSWER(model ? get : missing);) \
    PLAYER_CALLBACK(Player_set_##name, 1, if(auto *model = player->model()) { __VA_ARGS__; player->layerChanged(); })
OF_MODEL(zFactor, script::real(0.0), script::real(model->zFactor), model->setZFactor(p[0]->AsReal()))
OF_MODEL(independentLayerInherit, script::whole(0), script::whole(model->independentInherit), model->setIndependentInherit(p[0]->operator bool()))
OF_MODEL(preview, script::whole(0), script::whole(model->preview), model->preview = p[0]->operator bool())
#undef OF_MODEL
PLAYER_CALLBACK(Player_getMaskMode, 0, EMOTE_ANSWER(script::whole(player->maskMode));)
PLAYER_CALLBACK(Player_setMaskMode, 1, player->maskMode = static_cast<int>(p[0]->AsInteger()); player->poseChanged(); player->linesChanged();)
PLAYER_CALLBACK(Player_prepareTextures, 1, EMOTE_ANSWER(script::whole(player->prepareTextures(ttstr(*p[0]))));)
PLAYER_CALLBACK(Player_getPriorDraw, 0, EMOTE_ANSWER(script::whole(player->priorDraw));)
PLAYER_CALLBACK(Player_setPriorDraw, 1, player->priorDraw = p[0]->operator bool(); player->poseChanged();)
PLAYER_CALLBACK(Player_getStereovision, 0, EMOTE_ANSWER(script::whole(player->stereovision));)
PLAYER_CALLBACK(Player_setStereovision, 1, player->setStereovision(p[0]->operator bool());)
PLAYER_CALLBACK(Player_setStereovisionCameraPosition, 3, player->stereoCamera = { p[0]->AsReal(), p[1]->AsReal(), p[2]->AsReal() }; player->poseChanged();)
PLAYER_CALLBACK(Player_getMeshNumber, 0, EMOTE_ANSWER(script::whole(player->drawnVertices()));)
PLAYER_CALLBACK(Player_getMeshRatio, 0, EMOTE_ANSWER(script::real(player->meshDivisionRatio));)
PLAYER_CALLBACK(Player_setMeshRatio, 1, player->setMeshDivisionRatio(p[0]->AsReal());)
PLAYER_CALLBACK(Player_getPixelateDivision, 0, EMOTE_ANSWER(script::whole(player->pixelateDivision));)
PLAYER_CALLBACK(Player_setPixelateDivision, 1, player->pixelateDivision = static_cast<int>(p[0]->AsInteger()); player->poseChanged();)
// What a script may put its own function over. onFindMotion gives back what it gets.
static tjs_error Player_onNothing(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
    if(r) r->Clear();
    return TJS_S_OK;
}
static tjs_error Player_onActionDefault(tTJSVariant *r, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    return count < 2 ? TJS_E_BADPARAMCOUNT : Player_onNothing(r, count, p, objthis);
}
static tjs_error Player_onGroundDefault(tTJSVariant *r, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {
    if(count < 2) return TJS_E_BADPARAMCOUNT;
    if(r) *r = *p[0]; // the place as it is
    return TJS_S_OK;
}
static tjs_error Player_onFindMotion(tTJSVariant *r, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    if(r) *r = *p[0];
    return TJS_S_OK;
}
// 0x10066800 and 0x10066820 only keep the value here: without Direct3D there is no other thread to queue for.
#define EMOTE_SWITCH(name, field)                                                                  \
    PLAYER_CALLBACK(EmotePlayer_get_##name, 0, EMOTE_ANSWER(script::whole(player->field));)        \
    PLAYER_CALLBACK(EmotePlayer_set_##name, 1, player->field = p[0]->operator bool();)
EMOTE_SWITCH(debugPrint, debugPrint)
EMOTE_SWITCH(queuing, queuing)
#undef EMOTE_SWITCH
EMOTE_CALLBACK(EmotePlayer_setVariableBuffer, 2, 99, emote.setVariableBuffer(TextArg(count, p, 0), Arg(count, p, 1));)
EMOTE_CALLBACK(EmotePlayer_getVariableBuffer, 1, 99, EMOTE_ANSWER(emote.variableBuffer(TextArg(count, p, 0)));)
EMOTE_CALLBACK(EmotePlayer_getVariableComposited, 1, 99, EMOTE_ANSWER(emote.variableComposited(TextArg(count, p, 0)));)
EMOTE_CALLBACK(Player_getMainTimelineLabelList, 0, 99, EMOTE_ANSWER(ToScript(emote.timelineLabels(false)));)
EMOTE_CALLBACK(Player_getDiffTimelineLabelList, 0, 99, EMOTE_ANSWER(ToScript(emote.timelineLabels(true)));)
EMOTE_CALLBACK(Player_playTimeline, 1, 3, // the third is not used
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
EMOTE_CALLBACK(EmotePlayer_setMeshDivisionRatio, 1, 99, player->setMeshDivisionRatio(Arg(count, p, 0, 1.0));)
EMOTE_CALLBACK(EmotePlayer_getPixelateDivision, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(player->pixelateDivision));)
EMOTE_CALLBACK(EmotePlayer_setPixelateDivision, 1, 99,
    player->pixelateDivision = static_cast<int>(Arg(count, p, 0)); player->poseChanged();)
EMOTE_CALLBACK(EmotePlayer_getDirectEdit, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(emote.directEdit));)
EMOTE_CALLBACK(EmotePlayer_setDirectEdit, 1, 99, emote.directEdit = p[0]->operator bool();)
// It has no getter in the original (0x1009b410).
static tjs_error EmotePlayer_getBlinkSuspend(tTJSVariant *, tjs_int, tTJSVariant **, iTJSDispatch2 *) { return TJS_E_ACCESSDENYED; }
EMOTE_CALLBACK(EmotePlayer_setBlinkSuspend, 1, 99, emote.blinkSuspended = p[0]->operator bool();)
EMOTE_CALLBACK(EmotePlayer_getSelectorEnabled, 0, 99, EMOTE_ANSWER(static_cast<tjs_int>(emote.selectorEnabled()));)
EMOTE_CALLBACK(EmotePlayer_setSelectorEnabled, 1, 99,
    emote.setSelectorEnabled(p[0]->operator bool()); player->poseChanged(); player->selectorTouched = true;
    if(!player->physicsGiven()) { // 0x10078c80 wants the names of the variables, which are not there yet, and throws like this
        tTJSVariant list = script::list({}), none, *with = &none;
        return list.AsObjectNoAddRef()->FuncCall(0, TJS_W("assign"), nullptr, nullptr, 1, &with, list.AsObjectNoAddRef());
    })
EMOTE_CALLBACK(EmotePlayer_isSelectorTarget, 1, 99,
    EMOTE_ANSWER(static_cast<tjs_int>(emote.isSelectorTarget(TextArg(count, p, 0))));)
EMOTE_CALLBACK(EmotePlayer_activateSelectorTarget, 1, 99,
    emote.activateSelectorTarget(TextArg(count, p, 0)); player->poseChanged();)
EMOTE_CALLBACK(EmotePlayer_deactivateSelectorTarget, 1, 99,
    emote.deactivateSelectorTarget(TextArg(count, p, 0)); player->poseChanged();)
// contains(label, x, y): is the point in the shape of that layer (0x10068150)?
PLAYER_CALLBACK(EmotePlayer_contains, 3,
    script::Place found = PlaceOf(objthis);
    const core::MotionPlayer *in = nullptr;
    const auto *model = player->model();
    const std::string label = ttstr(*p[0]).AsStdString();
    const bool known = model && script::findLayer(*model, found, label, label.find('/') != std::string::npos, found, in);
    const auto *layer = known ? found.layer() : nullptr;
    EMOTE_ANSWER(static_cast<tjs_int>(layer && player->rootPlace().apply(core::MotionPlayer::areaOf(*layer))
                                                   .contains(p[1]->AsReal(), p[2]->AsReal())));)
EMOTE_CALLBACK(EmotePlayer_skip, 0, 99, emote.skip(); player->poseChanged();)
EMOTE_CALLBACK(EmotePlayer_pass, 0, 99, emote.pass(); player->poseChanged();)

// Without one of these lists the original throws. The others may be missing.
static const tjs_char *const kNeededForPhysics[] = {
    TJS_W("bustControl"), TJS_W("hairControl"), TJS_W("partsControl"), TJS_W("eyeControl"), TJS_W("eyebrowControl"),
    TJS_W("mouthControl"), TJS_W("transitionControl"), TJS_W("clampControl"), TJS_W("mirrorControl"), TJS_W("timelineControl"),
};
static tjs_error EmotePlayer_initPhysics(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    const tTJSVariantClosure &given = p[0]->AsObjectClosureNoAddRef(); // throws when it is no object
    const auto start = [&] {
        player->givePhysics();
        player->model(); // so that the files are known
        if(const auto *own = script::PsbDispatch::of(*p[0])) player->choosePhysics(own->value());
        else player->choosePhysics(FromScript(*p[0]));
        player->initPhysics();
    };
    try {
        for(const tjs_char *name : kNeededForPhysics) {
            tTJSVariant list;
            if(given.Object) given.PropGet(0, name, nullptr, &list, nullptr);
            list.AsObjectNoAddRef();
        }
    } catch(...) {
        start(); // the original has begun when it finds that a list is missing: what was there is gone, the motion made a step
        throw;
    }
    start();
    return TJS_S_OK;
}

// Functions of the class itself: a player has none of these names. They bring what swings to rest and write that state into the
// entry of the metadata they get, as "param". The last four do nothing in the original either.
template <core::Variant (*Converge)(const core::Variant &)>
static tjs_error EmotePlayer_converge(tTJSVariant *r, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    if(r) r->Clear();
    // The types are compared and not the pointers: with -fno-delete-null-pointer-checks GCC takes it that a function can be at 0.
    using Nothing = std::integral_constant<decltype(Converge), nullptr>;
    if constexpr(!std::is_same_v<std::integral_constant<decltype(Converge), Converge>, Nothing>) {
        if(Converge == core::convergePendulum) { // without these lists the original throws
            for(const tjs_char *name : { TJS_W("length"), TJS_W("scale_x"), TJS_W("scale_y") }) {
                tTJSVariant list;
                p[0]->AsObjectClosureNoAddRef().PropGet(0, name, nullptr, &list, nullptr);
                list.AsObjectNoAddRef();
            }
        }
        tTJSVariant param = ToScript(Converge(FromScript(*p[0])));
        const tTJSVariantClosure &entry = p[0]->AsObjectClosureNoAddRef();
        if(!entry.Object) return TJS_E_NATIVECLASSCRASH;
        entry.PropSet(TJS_MEMBERENSURE, TJS_W("param"), nullptr, &param, nullptr); // that of a file stays as it is
    }
    return TJS_S_OK;
}

// Not in emoteplayer.dll: custom.tjs asks a new player to take over the state of another one.
static tjs_error Player_clone(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    auto *from = count > 0 && p[0]->Type() == tvtObject && p[0]->AsObjectNoAddRef() ? GetPlayerInstance(p[0]->AsObjectNoAddRef()) : nullptr;
    if(!player || !from) return TJS_E_INVALIDPARAM;
    if(player == from) return TJS_S_OK;
    player->emote().unserialize(from->emote().serialize());
    player->poseChanged();
    return TJS_S_OK;
}

template <class T> static tjs_error MakePlayer(T **result, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {
    iTJSDispatch2 *object = count > 0 && p[0]->Type() == tvtObject ? p[0]->AsObjectNoAddRef() : nullptr;
    auto *manager = object ? ncbInstanceAdaptor<motion::ResourceManager>::GetNativeInstance(object) : nullptr;
    if(!manager) return TJS_E_INVALIDPARAM;
    *result = new T(*manager);
    (*result)->resourceManager = *p[0];
    motion::Player::hookModel = &script::ManagerOf::hook;
    return TJS_S_OK;
}
#define PLAYER_BOTH                                                                                \
    NCB_PROPERTY_RAW_CALLBACK_RO(bounds, Player_getBounds, 0);                                     \
    NCB_PROPERTY_RAW_CALLBACK_RO(processedMeshVerticesNum, Player_getMeshNumber, 0);               \
    NCB_PROPERTY_RAW_CALLBACK(maskMode, Player_getMaskMode, Player_setMaskMode, 0);                \
    NCB_PROPERTY_RAW_CALLBACK(priorDraw, Player_getPriorDraw, Player_setPriorDraw, 0);             \
    NCB_METHOD_RAW_CALLBACK(frameProgress, Player_frameProgress, 0);                               \
    NCB_METHOD_RAW_CALLBACK(modifyRoot, Player_modifyRoot, 0);

// Names that the players of the original do not have, "storage" neither of them. What a script puts there is its own and does nothing to the character: "speed" 0 or another
// "storage" stopped the whole figure here. They can be read before, too, because older scripts of this port do so.
#define OWN_OF_SCRIPT(name, before)                                                                \
    static tjs_error EmotePlayer_get_own_##name(tTJSVariant *r, tjs_int n, tTJSVariant **p, iTJSDispatch2 *objthis) { \
        auto *player = GetPlayerInstance(objthis);                                                 \
        if(!player) return TJS_E_NATIVECLASSCRASH;                                                 \
        const auto own = player->ownOfScript.find(#name);                                          \
        if(own == player->ownOfScript.end()) return before(r, n, p, objthis);                      \
        if(r) *r = own->second;                                                                    \
        return TJS_S_OK;                                                                           \
    }                                                                                              \
    static tjs_error EmotePlayer_set_own_##name(tTJSVariant *, tjs_int n, tTJSVariant **p, iTJSDispatch2 *objthis) { \
        auto *player = GetPlayerInstance(objthis);                                                 \
        if(!player) return TJS_E_NATIVECLASSCRASH;                                                 \
        if(n < 1) return TJS_E_BADPARAMCOUNT;                                                      \
        player->ownOfScript[#name] = *p[0];                                                        \
        return TJS_S_OK;                                                                           \
    }
OWN_OF_SCRIPT(storage, Player_getStorage)
OWN_OF_SCRIPT(tickCount, Player_getTickCount)
OWN_OF_SCRIPT(speed, Player_getSpeed)
OWN_OF_SCRIPT(colorWeight, Player_getColorWeight)
OWN_OF_SCRIPT(tags, Player_getTags)
OWN_OF_SCRIPT(mirror, EmotePlayer_getMirror)
#undef OWN_OF_SCRIPT

NCB_REGISTER_SUBCLASS_DELAY(Player) {
    Factory(&MakePlayer<motion::Player>);
    PLAYER_BOTH
    NCB_PROPERTY_RAW_CALLBACK_RO(resourceManager, Player_getResourceManager, 0);
    NCB_PROPERTY_RAW_CALLBACK(preview, Player_get_preview, Player_set_preview, 0);
    NCB_PROPERTY_RAW_CALLBACK(independentLayerInherit, Player_get_independentLayerInherit, Player_set_independentLayerInherit, 0);
    NCB_PROPERTY_RAW_CALLBACK(transformOrder, Player_getTransformOrder, Player_setTransformOrder, 0);
    NCB_PROPERTY_RAW_CALLBACK(defaultTransformOrder, Player_getDefaultOrder, Player_setDefaultOrder, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK(defaultSyncActive, Player_getDefaultSync, Player_setDefaultSync, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK(coordinate, Player_get_coordinate, Player_set_coordinate, 0);
    NCB_PROPERTY_RAW_CALLBACK(zFactor, Player_get_zFactor, Player_set_zFactor, 0);
    NCB_PROPERTY_RAW_CALLBACK(stereovisionActive, Player_getStereovision, Player_setStereovision, 0);
    NCB_METHOD_RAW_CALLBACK(setStereovisionCameraPosition, Player_setStereovisionCameraPosition, 0);
    NCB_METHOD_RAW_CALLBACK(setZoom, Player_setZoom, 0);
    NCB_PROPERTY_RAW_CALLBACK(zoomX, Player_get_zoomX, Player_set_zoomX, 0);
    NCB_PROPERTY_RAW_CALLBACK(zoomY, Player_get_zoomY, Player_set_zoomY, 0);
    NCB_METHOD_RAW_CALLBACK(setSlant, Player_setSlant, 0);
    NCB_PROPERTY_RAW_CALLBACK(slantX, Player_get_slantX, Player_set_slantX, 0);
    NCB_PROPERTY_RAW_CALLBACK(slantY, Player_get_slantY, Player_set_slantY, 0);
    NCB_PROPERTY_RAW_CALLBACK(opacity, Player_get_opacity, Player_set_opacity, 0);
    NCB_PROPERTY_RAW_CALLBACK(visible, Player_get_visible, Player_set_visible, 0);
    NCB_PROPERTY_RAW_CALLBACK(meshDivisionRatio, Player_getMeshRatio, Player_setMeshRatio, 0);
    NCB_PROPERTY_RAW_CALLBACK(pixelateDivision, Player_getPixelateDivision, Player_setPixelateDivision, 0);
    NCB_METHOD_RAW_CALLBACK(isExistMotion, Player_isExistMotion, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableRange, Player_getVariableRange, 0);
    NCB_METHOD_RAW_CALLBACK(onAction, Player_onActionDefault, 0);
    NCB_METHOD_RAW_CALLBACK(onSync, Player_onNothing, 0);
    NCB_METHOD_RAW_CALLBACK(onGroundCorrection, Player_onGroundDefault, 0);
    NCB_METHOD_RAW_CALLBACK(onFindMotion, Player_onFindMotion, 0);
    NCB_PROPERTY_RAW_CALLBACK(meshline, Player_getMeshline, Player_setMeshline, 0);
    NCB_METHOD_RAW_CALLBACK(calcViewParam, Player_calcViewParam, 0);
    NCB_PROPERTY_RAW_CALLBACK(angleDeg, Player_getAngleDeg, Player_setAngleDeg, 0);
    NCB_PROPERTY_RAW_CALLBACK(angleRad, Player_getAngleRad, Player_setAngleRad, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(hasCamera, Player_getHasCamera, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(cameraAlive, Player_getCameraAlive, 0);
    NCB_PROPERTY_RAW_CALLBACK(cameraActive, Player_getCameraActive, Player_setCameraActive, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(cameraFOV, Player_getCameraFOV, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(cameraPosition, Player_getCameraPosition, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(cameraTarget, Player_getCameraTarget, 0);
    NCB_METHOD_RAW_CALLBACK(setCameraOffset, Player_setCameraOffset, 0);
    NCB_METHOD_RAW_CALLBACK(getCameraOffset, Player_getCameraOffset, 0);
    NCB_PROPERTY_RAW_CALLBACK(useD3D, Player_getUseD3D, Player_setUseD3D, 0);
    NCB_PROPERTY_RAW_CALLBACK(enableD3D, Player_getEnableD3D, Player_setEnableD3D, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(playing, Player_getPlaying, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(allplaying, Player_getAllplaying, 0);
    NCB_PROPERTY_RAW_CALLBACK(storage, EmotePlayer_get_own_storage, EmotePlayer_set_own_storage, 0);
    NCB_PROPERTY_RAW_CALLBACK(motion, Player_getMotion, Player_setMotion, 0);
    NCB_PROPERTY_RAW_CALLBACK(chara, Player_getChara, Player_setChara, 0);
    NCB_PROPERTY_RAW_CALLBACK(tickCount, Player_getTickCount, Player_setTickCount, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(lastTime, Player_getLastTime, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(loopTime, Player_getLoopTime, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(frameLastTime, Player_getFrameLastTime, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(frameLoopTime, Player_getFrameLoopTime, 0);
    NCB_PROPERTY_RAW_CALLBACK(motionKey, Player_getMotionKey, Player_setMotionKey, 0);
    NCB_PROPERTY_RAW_CALLBACK(project, Player_getMotionKey, Player_setMotionKey, 0);
    NCB_PROPERTY_RAW_CALLBACK(speed, Player_getSpeed, Player_setSpeed, 0);
    NCB_PROPERTY_RAW_CALLBACK(completionType, Player_getCompletionType, Player_setCompletionType, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(variableKeys, Player_getVariableKeys, 0);
    NCB_PROPERTY_RAW_CALLBACK(outline, Player_getOutline, Player_setOutline, 0);
    NCB_PROPERTY_RAW_CALLBACK(colorWeight, Player_getColorWeight, Player_setColorWeight, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(tags, Player_getTags, 0);
    NCB_PROPERTY_RAW_CALLBACK(frameTickCount, Player_getFrameTickCount, Player_setFrameTickCount, 0);
    NCB_PROPERTY_RAW_CALLBACK(stealthChara, Player_getStealthChara, Player_setStealthChara, 0);
    NCB_PROPERTY_RAW_CALLBACK(stealthMotion, Player_getStealthMotion, Player_setStealthMotion, 0);
    NCB_PROPERTY_RAW_CALLBACK(syncActive, Player_getSyncActive, Player_setSyncActive, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(syncWaiting, Player_getSyncWaiting, 0);
    NCB_METHOD_RAW_CALLBACK(releaseSyncWait, Player_releaseSyncWait, 0);
    NCB_PROPERTY_RAW_CALLBACK(x, Player_getX, Player_setX, 0);
    NCB_PROPERTY_RAW_CALLBACK(y, Player_getY, Player_setY, 0);
    NCB_PROPERTY_RAW_CALLBACK(left, Player_getX, Player_setX, 0);
    NCB_PROPERTY_RAW_CALLBACK(top, Player_getY, Player_setY, 0);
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
    NCB_PROPERTY_RAW_CALLBACK(flipX, Player_getFlip, Player_setFlipX, 0);
    NCB_PROPERTY_RAW_CALLBACK(flipY, Player_getFlip, Player_setFlipY, 0);
    NCB_METHOD_RAW_CALLBACK(contains, Player_contains, 0);
    NCB_METHOD_RAW_CALLBACK(getCommandList, Player_getCommandList, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerMotion, Player_getLayerMotion, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerGetter, Player_getLayerGetter, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerGetterList, Player_getLayerGetterList, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerSetter, Player_getLayerSetter, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerNames, Player_getLayerNames, 0);
    NCB_METHOD_RAW_CALLBACK(clear, Player_clear, 0);
    NCB_METHOD_RAW_CALLBACK(draw, Player_draw, 0);
    NCB_METHOD_RAW_CALLBACK(setVariable, Player_setVariable, 0);
    NCB_METHOD_RAW_CALLBACK(getVariable, Player_getVariable, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableFrameList, Player_getVariableFrameList, 0);
    NCB_METHOD_RAW_CALLBACK(setTimelineBlendRatio, Player_setTimelineBlendRatio, 0);
    NCB_METHOD_RAW_CALLBACK(getTimelineBlendRatio, Player_getTimelineBlendRatio, 0);
    NCB_METHOD_RAW_CALLBACK(fadeOutTimeline, Player_fadeOutTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(clone, Player_clone, 0);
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
    p[0]->AsObjectNoAddRef(); // throws when it is no object
    emote.unserialize(FromScript(*p[0]));
    player->poseChanged();)

EMOTE_CALLBACK(EmotePlayer_setCameraCoord, 2, 4,
    emote.setCameraCoord(Arg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2), Arg(count, p, 3));)
EMOTE_CALLBACK(EmotePlayer_setCameraScale, 1, 3, emote.setCameraScale(Arg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2));)
EMOTE_CALLBACK(EmotePlayer_setCameraRotate, 1, 3, emote.setCameraRotate(Arg(count, p, 0), Arg(count, p, 1), Arg(count, p, 2));)

NCB_REGISTER_SUBCLASS_DELAY(EmotePlayer) {
    Factory(&MakePlayer<motion::EmotePlayer>);
    PLAYER_BOTH
    NCB_PROPERTY_RAW_CALLBACK(debugPrint, EmotePlayer_get_debugPrint, EmotePlayer_set_debugPrint, 0);
    NCB_PROPERTY_RAW_CALLBACK(queuing, EmotePlayer_get_queuing, EmotePlayer_set_queuing, 0);
    NCB_METHOD_RAW_CALLBACK(setCameraCoord, EmotePlayer_setCameraCoord, 0);
    NCB_METHOD_RAW_CALLBACK(setCameraScale, EmotePlayer_setCameraScale, 0);
    NCB_METHOD_RAW_CALLBACK(setCameraRotate, EmotePlayer_setCameraRotate, 0);
    NCB_METHOD_RAW_CALLBACK(setCameraOffset, Player_setCameraOffset, 0);
    NCB_METHOD_RAW_CALLBACK(getCameraOffset, Player_getCameraOffset, 0);
    NCB_PROPERTY_RAW_CALLBACK(useD3D, Player_getUseD3D, Player_setUseD3D, 0);

    // Reuse Player methods since EmotePlayer inherits from Player and GetPlayerInstance supports it
    // no "playing" here: a character of the original does not have it, it has "animating"
    NCB_PROPERTY_RAW_CALLBACK_RO(animating, Player_getAnimating, 0);
    NCB_PROPERTY_RAW_CALLBACK(storage, EmotePlayer_get_own_storage, EmotePlayer_set_own_storage, 0);
    NCB_PROPERTY_RAW_CALLBACK(motion, Player_getMotion, Player_setMotion, 0);
    NCB_PROPERTY_RAW_CALLBACK(chara, Player_getChara, Player_setChara, 0);
    NCB_PROPERTY_RAW_CALLBACK(tickCount, EmotePlayer_get_own_tickCount, EmotePlayer_set_own_tickCount, 0);
    // in frames, unlike those of Motion.Player: 0x100680c0, 0x100680d0
    NCB_PROPERTY_RAW_CALLBACK_RO(lastTime, Player_getFrameLastTime, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(loopTime, Player_getFrameLoopTime, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(frameLastTime, Player_getFrameLastTime, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(frameLoopTime, Player_getFrameLoopTime, 0);
    NCB_PROPERTY_RAW_CALLBACK(__maskMode, Player_getMaskMode, Player_setMaskMode, 0); // for D3DEmotePlayer; the original has none here
    NCB_METHOD_RAW_CALLBACK(__prepareTextures, Player_prepareTextures, 0); // likewise
    NCB_PROPERTY_RAW_CALLBACK(motionKey, Player_getMotionKey, Player_setMotionKey, 0);
    NCB_PROPERTY_RAW_CALLBACK(project, Player_getMotionKey, Player_setMotionKey, 0);
    NCB_PROPERTY_RAW_CALLBACK(speed, EmotePlayer_get_own_speed, EmotePlayer_set_own_speed, 0);
    NCB_PROPERTY_RAW_CALLBACK(completionType, Player_getCompletionType, Player_setCompletionType, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(variableKeys, Player_getVariableKeys, 0);
    NCB_PROPERTY_RAW_CALLBACK(outline, Player_getOutline, Player_setOutline, 0);
    NCB_PROPERTY_RAW_CALLBACK(colorWeight, EmotePlayer_get_own_colorWeight, EmotePlayer_set_own_colorWeight, 0);
    NCB_PROPERTY_RAW_CALLBACK(onAction, Player_getOnAction, Player_setOnAction, 0);
    NCB_PROPERTY_RAW_CALLBACK(onSync, Player_getOnSync, Player_setOnSync, 0);
    NCB_PROPERTY_RAW_CALLBACK(tags, EmotePlayer_get_own_tags, EmotePlayer_set_own_tags, 0);
    NCB_METHOD_RAW_CALLBACK(play, Player_play, 0);
    NCB_METHOD_RAW_CALLBACK(stop, Player_stop, 0);
    NCB_METHOD_RAW_CALLBACK(progress, Player_progress, 0);
    NCB_METHOD_RAW_CALLBACK(skip, EmotePlayer_skip, 0);
    NCB_METHOD_RAW_CALLBACK(skipToSync, EmotePlayer_skip, 0);
    NCB_METHOD_RAW_CALLBACK(setDrawAffineTranslateMatrix, Player_setDrawAffineTranslateMatrix, 0);
    NCB_METHOD_RAW_CALLBACK(setCoord, EmotePlayer_setCoord, 0);
    NCB_METHOD_RAW_CALLBACK(contains, EmotePlayer_contains, 0);
    NCB_METHOD_RAW_CALLBACK(getCommandList, Player_getCommandList, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerMotion, Player_getLayerMotion, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerGetter, Player_getLayerGetter, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerGetterList, Player_getLayerGetterList, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerSetter, Player_getLayerSetter, 0);
    NCB_METHOD_RAW_CALLBACK(getLayerNames, Player_getLayerNames, 0);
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
    NCB_METHOD_RAW_CALLBACK(clone, Player_clone, 0);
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
    NCB_METHOD_RAW_CALLBACK(convergePendControl, EmotePlayer_converge<core::convergePendulum>, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(convergeHairControl, EmotePlayer_converge<core::convergePendulum>, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(convergePartsControl, EmotePlayer_converge<core::convergePendulum>, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(convergeBustControl, EmotePlayer_converge<core::convergeBust>, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(convergeEyeControl, EmotePlayer_converge<nullptr>, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(convergeOrbitControl, EmotePlayer_converge<nullptr>, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(convergeClampControl, EmotePlayer_converge<nullptr>, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(convergeSelectorControl, EmotePlayer_converge<nullptr>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK(mirror, EmotePlayer_get_own_mirror, EmotePlayer_set_own_mirror, 0);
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
    if(!manager) return TJS_E_NATIVECLASSCRASH;
    if(count < 1) return TJS_E_BADPARAMCOUNT;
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

static tjs_error ResourceManager_random(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
    if(r) *r = tTJSVariant(static_cast<tjs_real>(motion::Player::random()));
    return TJS_S_OK;
}

#define MANAGER_CALLBACK(name, min, ...)                                                           \
    static tjs_error name([[maybe_unused]] tTJSVariant *r, tjs_int count, [[maybe_unused]] tTJSVariant **p, iTJSDispatch2 *objthis) { \
        auto *manager = ncbInstanceAdaptor<motion::ResourceManager>::GetNativeInstance(objthis);   \
        if(!manager) return TJS_E_NATIVECLASSCRASH;                                                \
        if(count < (min)) return TJS_E_BADPARAMCOUNT;                                              \
        __VA_ARGS__                                                                                \
        return TJS_S_OK;                                                                           \
    }
static motion::SourceCache &SourcesOf(motion::ResourceManager &manager) {
    if(!manager.sources()) manager.sources() = std::make_shared<motion::SourceCache>(manager.window(), manager.cacheSize());
    return *static_cast<motion::SourceCache *>(manager.sources().get());
}
MANAGER_CALLBACK(ResourceManager_loadSource, 2, p[1]->AsObjectNoAddRef(); EMOTE_ANSWER(SourcesOf(*manager).loadSource(*p[0], *p[1]));)
MANAGER_CALLBACK(ResourceManager_getBufLayer, 0, EMOTE_ANSWER(SourcesOf(*manager).getBufLayer());)
MANAGER_CALLBACK(ResourceManager_unloadAll, 0, manager->unloadAll();)
MANAGER_CALLBACK(ResourceManager_isExistMotion, 2, p[0]->AsStringNoAddRef(); EMOTE_ANSWER(script::whole(ExistMotion(*manager, ttstr(*p[0]), ttstr(*p[1]).AsStdString())));)
MANAGER_CALLBACK(ResourceManager_findMotion, 2,
    p[0]->AsStringNoAddRef(); // throws when it is a number
    core::MotionLibrary::Found found;
    EMOTE_ANSWER(ExistMotion(*manager, ttstr(*p[0]), ttstr(*p[1]).AsStdString(), &found)
                     ? script::list({ script::PsbDispatch::wrap(motion::ResourceManager::getLoadedFile(ttstr(found.file.c_str())), found.motion), tTJSVariant(TVPGetPlacedPath(ttstr(found.file.c_str()))) }) : tTJSVariant());)
// 0x10064ed0: src/<group>/<name> or blank/<width>:<height>:<originX>:<originY>
MANAGER_CALLBACK(ResourceManager_findSource, 2,
    const auto parts = core::MotionLibrary::split(ttstr(*p[1]).AsStdString(), '/');
    tTJSVariant found;
    if(parts.size() >= 2 && parts[0] == "blank") {
        const auto n = core::MotionLibrary::split(parts[1], ':');
        const auto at = [&](size_t i) { return script::whole(i < n.size() ? std::atoi(n[i].c_str()) : 0); };
        found = script::dictionary({ { TJS_W("width"), at(0) }, { TJS_W("height"), at(1) }, { TJS_W("originX"), at(2) }, { TJS_W("originY"), at(3) },
                                     { TJS_W("blank"), script::whole(1) } });
    } else if(parts.size() >= 3 && parts[0] == "src") {
        const auto file = motion::ResourceManager::getLoadedFile(ttstr(manager->nameOf(ttstr(*p[0])).c_str()));
        auto *source = file && file->getStructure() ? new motion::ObjSource(file, parts[1], parts[2]) : new motion::ObjSource();
        found = script::take(ncbInstanceAdaptor<motion::ObjSource>::CreateAdaptor(source));
    }
    EMOTE_ANSWER(found);)
MANAGER_CALLBACK(ResourceManager_requireLayerId, 0, EMOTE_ANSWER(script::whole(manager->requireLayerId()));)
MANAGER_CALLBACK(ResourceManager_releaseLayerId, 1, manager->releaseLayerId(p[0]->AsInteger());)
#undef MANAGER_CALLBACK

NCB_REGISTER_SUBCLASS_DELAY(ObjSource) {
    NCB_CONSTRUCTOR(());
    NCB_PROPERTY_RO(originX, getOriginX);
    NCB_PROPERTY_RO(originY, getOriginY);
    NCB_PROPERTY_RO(width, getWidth);
    NCB_PROPERTY_RO(height, getHeight);
    NCB_PROPERTY(clip, getClip, setClip);
    NCB_METHOD(drawLayer);
}
NCB_REGISTER_SUBCLASS_DELAY(SourceCache) {
    NCB_CONSTRUCTOR((iTJSDispatch2 *, tjs_int));
    NCB_METHOD(loadSource);
    NCB_METHOD(clearCache);
    NCB_PROPERTY_RO(bufLayer, getBufLayer);
}

NCB_REGISTER_SUBCLASS(ResourceManager) {
    NCB_METHOD_RAW_CALLBACK(loadSource, ResourceManager_loadSource, 0);
    NCB_PROPERTY_RAW_CALLBACK_RO(bufLayer, ResourceManager_getBufLayer, 0);
    NCB_METHOD_RAW_CALLBACK(unloadAll, ResourceManager_unloadAll, 0);
    NCB_METHOD_RAW_CALLBACK(isExistMotion, ResourceManager_isExistMotion, 0);
    NCB_METHOD_RAW_CALLBACK(findMotion, ResourceManager_findMotion, 0);
    NCB_METHOD_RAW_CALLBACK(findSource, ResourceManager_findSource, 0);
    NCB_METHOD_RAW_CALLBACK(requireLayerId, ResourceManager_requireLayerId, 0);
    NCB_METHOD_RAW_CALLBACK(releaseLayerId, ResourceManager_releaseLayerId, 0);
    NCB_CONSTRUCTOR((iTJSDispatch2 *, tjs_int));
    NCB_METHOD(load);
    NCB_METHOD_RAW_CALLBACK(unload, ResourceManager_unload, 0);
    NCB_METHOD_RAW_CALLBACK(clearCache, ResourceManager_clearCache, 0);
    NCB_METHOD_RAW_CALLBACK(random, ResourceManager_random, 0);
    NCB_METHOD_RAW_CALLBACK(setEmotePSBDecryptSeed,
                            &ResourceManager::setEmotePSBDecryptSeed,
                            TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(setEmotePSBDecryptFunc,
                            &ResourceManager::setEmotePSBDecryptFunc,
                            TJS_STATICMEMBER);
}

class Motion {
public:
    template <int V> static tjs_error constant(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(V));
        return TJS_S_OK;
    }
    // Only Direct3D 9 of Windows is meant
    static tjs_error getD3DAvailable(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
        return TJS_S_OK;
    }
    // Made by a script, these belong to no layer.
    template <class T> static tjs_error layerClass(tTJSVariant *r, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
        if(r) *r = script::take(new script::ClassOf<T>());
        return TJS_S_OK;
    }
    static tjs_error doAlphaMaskOperation(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) { return script::alphaMask(count, p); }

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
    NCB_PROPERTY_RAW_CALLBACK_RO(PlayFlagForce, Motion::constant<1>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(PlayFlagChain, Motion::constant<2>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(PlayFlagAsCan, Motion::constant<4>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(PlayFlagJoin, Motion::constant<8>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(PlayFlagStealth, Motion::constant<16>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(ShapeTypePoint, Motion::constant<0>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(ShapeTypeCircle, Motion::constant<1>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(ShapeTypeRect, Motion::constant<2>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(ShapeTypeQuad, Motion::constant<3>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(MaskModeStencil, Motion::constant<0>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(MaskModeAlpha, Motion::constant<1>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(CoordinateRecutangularXY, Motion::constant<0>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(CoordinateRecutangularXZ, Motion::constant<1>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(TransformOrderFlip, Motion::constant<0>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(TransformOrderAngle, Motion::constant<1>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(TransformOrderZoom, Motion::constant<2>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(TransformOrderSlant, Motion::constant<3>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(LayerTypeObj, Motion::constant<0>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(LayerTypeShape, Motion::constant<1>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(LayerTypeLayout, Motion::constant<2>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(LayerTypeMotion, Motion::constant<3>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(LayerTypeParticle, Motion::constant<4>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(LayerTypeCamera, Motion::constant<5>, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(getD3DAvailable, Motion::getD3DAvailable, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(doAlphaMaskOperation, Motion::doAlphaMaskOperation, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(LayerGetter, Motion::layerClass<script::LayerGetter>, TJS_STATICMEMBER);
    NCB_PROPERTY_RAW_CALLBACK_RO(LayerSetter, Motion::layerClass<script::LayerSetter>, TJS_STATICMEMBER);
    NCB_SUBCLASS(ObjSource, ObjSource);
    NCB_SUBCLASS(SourceCache, SourceCache);
    NCB_SUBCLASS(ResourceManager, ResourceManager);
    NCB_SUBCLASS(Player, Player);
    NCB_SUBCLASS(EmotePlayer, EmotePlayer);
    NCB_SUBCLASS(SeparateLayerAdaptor, SeparateLayerAdaptor);
}

// ---- BezierPatch, a class of its own beside Motion
class BezierPatch {};
#define PATCH_CALLBACK(name, min, ...)                                                             \
    static tjs_error name(tTJSVariant *r, tjs_int count, tTJSVariant **p, iTJSDispatch2 *) {        \
        if(count < (min)) return TJS_E_BADPARAMCOUNT;                                              \
        const auto n = [p](int i) { return static_cast<double>(p[i]->AsReal()); };                 \
        (void)n;                                                                                   \
        __VA_ARGS__                                                                                \
        return TJS_S_OK;                                                                           \
    }
static tTJSVariant MovedPatch(const tTJSVariant &patch, const core::MotionMatrix &m, double x, double y) {
    auto points = script::pointsOf(patch);
    for(auto &q : points) {
        q = m * q;
        q.x += x;
        q.y += y;
    }
    return script::flat(points);
}
PATCH_CALLBACK(BezierPatch_affinePatch, 5, p[0]->AsObjectNoAddRef(); EMOTE_ANSWER(MovedPatch(*p[0], { n(1), n(3), n(2), n(4) }, 0.0, 0.0));)
PATCH_CALLBACK(BezierPatch_translatePatch, 3, p[0]->AsObjectNoAddRef(); EMOTE_ANSWER(MovedPatch(*p[0], {}, n(1), n(2)));)
PATCH_CALLBACK(BezierPatch_affineTranslatePatch, 7, p[0]->AsObjectNoAddRef(); EMOTE_ANSWER(MovedPatch(*p[0], { n(1), n(3), n(2), n(4) }, n(5), n(6)));)
PATCH_CALLBACK(BezierPatch_calcPatchBounds, 1, p[0]->AsObjectNoAddRef(); EMOTE_ANSWER(script::boundsOf(script::pointsOf(*p[0])));)
PATCH_CALLBACK(BezierPatch_calcMeshBounds, 1, p[0]->AsObjectNoAddRef(); EMOTE_ANSWER(script::boundsOf(script::gridOf(script::patchOf(*p[0]))));)
PATCH_CALLBACK(BezierPatch_calcBezierPatch, 3, p[0]->AsObjectNoAddRef(); EMOTE_ANSWER(script::pair(core::motionBezier(script::patchOf(*p[0]), { n(1), n(2) })));)
PATCH_CALLBACK(BezierPatch_calcBezierPatchList, 2, p[0]->AsObjectNoAddRef(); p[1]->AsObjectNoAddRef();
    const auto patch = script::patchOf(*p[0]);
    auto points = script::pointsOf(*p[1]);
    for(auto &q : points) q = core::motionBezier(patch, q);
    EMOTE_ANSWER(script::flat(points));)
PATCH_CALLBACK(BezierPatch_reverseCalcBezierPatch, 3, p[0]->AsObjectNoAddRef(); EMOTE_ANSWER(script::reversePatch(script::patchOf(*p[0]), { n(1), n(2) }));)
#undef PATCH_CALLBACK

NCB_REGISTER_CLASS(BezierPatch) {
    NCB_METHOD_RAW_CALLBACK(affinePatch, BezierPatch_affinePatch, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(translatePatch, BezierPatch_translatePatch, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(affineTranslatePatch, BezierPatch_affineTranslatePatch, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(calcPatchBounds, BezierPatch_calcPatchBounds, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(calcMeshBounds, BezierPatch_calcMeshBounds, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(calcBezierPatch, BezierPatch_calcBezierPatch, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(calcBezierPatchList, BezierPatch_calcBezierPatchList, TJS_STATICMEMBER);
    NCB_METHOD_RAW_CALLBACK(reverseCalcBezierPatch, BezierPatch_reverseCalcBezierPatch, TJS_STATICMEMBER);
}

// ---- what emoteplayer.dll adds to Layer
#define LAYER_CALLBACK(name, min, ...)                                                             \
    static tjs_error name(tTJSVariant *, tjs_int count, tTJSVariant **p, iTJSDispatch2 *self) { \
        if(!self) return TJS_E_NATIVECLASSCRASH;                                                   \
        if(count < (min)) return TJS_E_BADPARAMCOUNT;                                              \
        __VA_ARGS__                                                                                \
    }
LAYER_CALLBACK(Layer_meshCopy, 8, return script::drawMesh(self, count, p, false, true);)
LAYER_CALLBACK(Layer_operateMesh, 8, return script::drawMesh(self, count, p, false, false);)
LAYER_CALLBACK(Layer_bezierPatchCopy, 8, return script::drawMesh(self, count, p, true, true);)
LAYER_CALLBACK(Layer_operateBezierPatch, 8, return script::drawMesh(self, count, p, true, false);)
// (outline, inner lines, points, divX, divY)
LAYER_CALLBACK(Layer_drawMeshFrame, 5,
    const int x = static_cast<int>(p[3]->AsInteger()), y = static_cast<int>(p[4]->AsInteger());
    const auto points = script::pointsOf(*p[2]);
    if(x > 0 && y > 0 && points.size() >= static_cast<size_t>(x + 1) * (y + 1)) script::LineArt(self, *p[0], *p[1]).grid(points, x, y);
    return TJS_S_OK;)
LAYER_CALLBACK(Layer_drawBezierPatchFrame, 3, script::LineArt(self, *p[0], *p[1]).patch(script::patchOf(*p[2])); return TJS_S_OK;)
LAYER_CALLBACK(Layer_drawBezierPatchMeshFrame, 5,
    const int x = static_cast<int>(p[3]->AsInteger()), y = static_cast<int>(p[4]->AsInteger());
    if(x > 0 && y > 0) script::LineArt(self, *p[0], *p[1]).grid(script::gridOf(script::patchOf(*p[2]), x, y), x, y);
    return TJS_S_OK;)
#undef LAYER_CALLBACK
NCB_ATTACH_FUNCTION(meshCopy, Layer, Layer_meshCopy);
NCB_ATTACH_FUNCTION(operateMesh, Layer, Layer_operateMesh);
NCB_ATTACH_FUNCTION(bezierPatchCopy, Layer, Layer_bezierPatchCopy);
NCB_ATTACH_FUNCTION(operateBezierPatch, Layer, Layer_operateBezierPatch);
NCB_ATTACH_FUNCTION(drawMeshFrame, Layer, Layer_drawMeshFrame);
NCB_ATTACH_FUNCTION(drawBezierPatchFrame, Layer, Layer_drawBezierPatchFrame);
NCB_ATTACH_FUNCTION(drawBezierPatchMeshFrame, Layer, Layer_drawBezierPatchMeshFrame);
using LayerMesh = script::LayerMesh;
NCB_ATTACH_CLASS(LayerMesh, Layer) {
    NCB_PROPERTY(debugMeshApp, getMesh, setMesh);
    NCB_PROPERTY(debugBezierApp, getBezier, setBezier);
}

static void PreRegistCallback() {}

static void PostUnregistCallback() {}

NCB_PRE_REGIST_CALLBACK(PreRegistCallback);
NCB_POST_UNREGIST_CALLBACK(PostUnregistCallback);
