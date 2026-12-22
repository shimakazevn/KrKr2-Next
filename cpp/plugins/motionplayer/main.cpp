//
// Created by LiDon on 2025/9/13.
// TODO: implement emoteplayer.dll plugin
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

static tjs_error Player_setVariable(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                    iTJSDispatch2 *objthis) {
    auto *player = ncbInstanceAdaptor<motion::Player>::GetNativeInstance(objthis);
    if(!player) player = ncbInstanceAdaptor<motion::EmotePlayer>::GetNativeInstance(objthis);
    if(!player || count < 2) return TJS_E_INVALIDPARAM;
    tjs_real timeFrames = (count >= 3 && p[2]) ? p[2]->AsReal() : 0.0;
    tjs_real easing = (count >= 4 && p[3]) ? p[3]->AsReal() : 0.0;
    player->setVariable(ttstr(*p[0]), *p[1], timeFrames, easing);
    if(r) *r = tTJSVariant();
    return TJS_S_OK;
}

static tjs_error Player_getVariable(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                    iTJSDispatch2 *objthis) {
    auto *player = ncbInstanceAdaptor<motion::Player>::GetNativeInstance(objthis);
    if(!player) player = ncbInstanceAdaptor<motion::EmotePlayer>::GetNativeInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    if(r) *r = player->getVariable(ttstr(*p[0]));
    return TJS_S_OK;
}

static motion::Player *GetPlayerInstance(iTJSDispatch2 *objthis) {
    auto *player = ncbInstanceAdaptor<motion::Player>::GetNativeInstance(objthis);
    if(!player) player = ncbInstanceAdaptor<motion::EmotePlayer>::GetNativeInstance(objthis);
    return player;
}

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
    player->skip();
    return TJS_S_OK;
}

static tjs_error Player_skipToSync(tTJSVariant *, tjs_int, tTJSVariant **,
                                   iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_INVALIDPARAM;
    player->skip();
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

static tjs_error Player_setScale(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(player && count >= 1 && p && p[0]) {
        player->setScale(static_cast<float>(p[0]->AsReal()));
    }
    return TJS_S_OK;
}

static tjs_error Player_setRotate(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                  iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(player && count >= 1 && p && p[0]) {
        player->setRotate(static_cast<float>(p[0]->AsReal()));
    }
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

// Timeline & variable callbacks shared by Player and EmotePlayer
static tjs_error Player_getVariableKeys(tTJSVariant *r, tjs_int, tTJSVariant **,
                                        iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) {
        *r = player ? player->getVariableKeys() : tTJSVariant();
    }
    return TJS_S_OK;
}

static tjs_error Player_getVariableFrameList(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                             iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    if(r) *r = player->getVariableFrameList(ttstr(*p[0]));
    return TJS_S_OK;
}

static tjs_error Player_getMainTimelineLabelList(tTJSVariant *r, tjs_int, tTJSVariant **,
                                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = player ? player->getMainTimelineLabelList() : tTJSVariant();
    return TJS_S_OK;
}

static tjs_error Player_getDiffTimelineLabelList(tTJSVariant *r, tjs_int, tTJSVariant **,
                                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = player ? player->getDiffTimelineLabelList() : tTJSVariant();
    return TJS_S_OK;
}

static tjs_error Player_getLoopTimelineLabelList(tTJSVariant *r, tjs_int, tTJSVariant **,
                                                 iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = player ? player->getLoopTimelineLabelList() : tTJSVariant();
    return TJS_S_OK;
}

static tjs_error Player_getTimelineList(tTJSVariant *r, tjs_int, tTJSVariant **,
                                        iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = player ? player->getTimelineList() : tTJSVariant();
    return TJS_S_OK;
}

static tjs_error Player_playTimeline(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                     iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    tjs_int flags = (count >= 2 && p[1]) ? static_cast<tjs_int>(p[1]->AsInteger()) : 0;
    player->playTimeline(ttstr(*p[0]), flags);
    if(r) r->Clear();
    return TJS_S_OK;
}

static tjs_error Player_setTimeline(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                    iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    player->stopTimeline();
    player->playTimeline(ttstr(*p[0]), 0);
    if(r) r->Clear();
    return TJS_S_OK;
}

static tjs_error Player_stopTimeline(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                     iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) return TJS_E_INVALIDPARAM;
    ttstr label = (count >= 1 && p[0] && p[0]->Type() != tvtVoid) ? ttstr(*p[0]) : ttstr();
    player->stopTimeline(label);
    if(r) r->Clear();
    return TJS_S_OK;
}

static tjs_error Player_fadeOutTimeline(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                        iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    tjs_real timeFrames = (count >= 2 && p[1]) ? p[1]->AsReal() : 0.0;
    tjs_real easing = (count >= 3 && p[2]) ? p[2]->AsReal() : 0.0;
    player->fadeOutTimeline(ttstr(*p[0]), timeFrames, easing);
    if(r) r->Clear();
    return TJS_S_OK;
}

static tjs_error Player_setTimelineBlendRatio(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                              iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 2) return TJS_E_INVALIDPARAM;
    tjs_real ratio = p[1]->AsReal();
    tjs_real timeFrames = (count >= 3 && p[2]) ? p[2]->AsReal() : 0.0;
    tjs_real easing = (count >= 4 && p[3]) ? p[3]->AsReal() : 0.0;
    player->setTimelineBlendRatio(ttstr(*p[0]), ratio, timeFrames, easing);
    if(r) r->Clear();
    return TJS_S_OK;
}

static tjs_error Player_getTimelineBlendRatio(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                              iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) return TJS_E_INVALIDPARAM;
    if(r) *r = tTJSVariant(player->getTimelineBlendRatio(ttstr(*p[0])));
    return TJS_S_OK;
}

static tjs_error Player_isTimelinePlaying(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                          iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
        return TJS_S_OK;
    }
    ttstr label = (count >= 1 && p[0] && p[0]->Type() != tvtVoid) ? ttstr(*p[0]) : ttstr();
    if(r) *r = tTJSVariant(static_cast<tjs_int>(player->isTimelinePlaying(label) ? 1 : 0));
    return TJS_S_OK;
}

static tjs_error Player_getLoopTimeline(tTJSVariant *r, tjs_int count, tTJSVariant **p,
                                        iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1) {
        if(r) *r = tTJSVariant(static_cast<tjs_int>(0));
        return TJS_S_OK;
    }
    if(r) *r = tTJSVariant(static_cast<tjs_int>(player->getLoopTimeline(ttstr(*p[0])) ? 1 : 0));
    return TJS_S_OK;
}

static tjs_error Player_getAnimating(tTJSVariant *r, tjs_int, tTJSVariant **,
                                     iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) *r = tTJSVariant(static_cast<tjs_int>(player && player->getAnimating() ? 1 : 0));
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
    NCB_METHOD_RAW_CALLBACK(setRotate, Player_setRotate, 0);
    NCB_METHOD_RAW_CALLBACK(setScale, Player_setScale, 0);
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

static tjs_error EmotePlayer_getPlayingTimelineInfoList(tTJSVariant *r, tjs_int,
                                                        tTJSVariant **,
                                                        iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(r) {
        if(player) {
            *r = player->getPlayingTimelineInfoList();
        } else {
            iTJSDispatch2 *array = TJSCreateArrayObject();
            *r = tTJSVariant(array, array);
            if(array) array->Release();
        }
    }
    return TJS_S_OK;
}

static tjs_error EmotePlayer_serialize(tTJSVariant *r, tjs_int, tTJSVariant **,
                                       iTJSDispatch2 *objthis) {
    if(!r) return TJS_S_OK;
    auto *player = GetPlayerInstance(objthis);
    const std::string state = player ? player->serializeState() : std::string();
    *r = tTJSVariant(reinterpret_cast<const tjs_uint8 *>(state.data()),
                     static_cast<tjs_uint>(state.size()));
    return TJS_S_OK;
}

static tjs_error EmotePlayer_unserialize(tTJSVariant *, tjs_int count, tTJSVariant **p,
                                         iTJSDispatch2 *objthis) {
    auto *player = GetPlayerInstance(objthis);
    if(!player || count < 1 || p[0]->Type() != tvtOctet) return TJS_S_OK;
    if(const tTJSVariantOctet *octet = p[0]->AsOctetNoAddRef()) {
        player->unserializeState(reinterpret_cast<const char *>(octet->GetData()), octet->GetLength());
    }
    return TJS_S_OK;
}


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
    NCB_METHOD_RAW_CALLBACK(skip, Player_skip, 0);
    NCB_METHOD_RAW_CALLBACK(skipToSync, Player_skipToSync, 0);
    NCB_METHOD_RAW_CALLBACK(setDrawAffineTranslateMatrix, Player_setDrawAffineTranslateMatrix, 0);
    NCB_METHOD_RAW_CALLBACK(setCoord, Player_setCoord, 0);
    NCB_METHOD_RAW_CALLBACK(contains, Player_contains, 0);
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
    NCB_METHOD_RAW_CALLBACK(getLoopTimelineLabelList, Player_getLoopTimelineLabelList, 0);
    NCB_METHOD_RAW_CALLBACK(getTimelineList, Player_getTimelineList, 0);
    NCB_METHOD_RAW_CALLBACK(getTimelinePlaying, Player_isTimelinePlaying, 0);
    NCB_METHOD_RAW_CALLBACK(getPlayingTimelines, EmotePlayer_getPlayingTimelineInfoList, 0);
    NCB_METHOD_RAW_CALLBACK(isTimelinePlaying, Player_isTimelinePlaying, 0);
    NCB_METHOD_RAW_CALLBACK(timelinePlaying, Player_isTimelinePlaying, 0);
    NCB_METHOD_RAW_CALLBACK(getTimeline, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(initPhysics, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(setColor, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(pass, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(startWind, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(stopWind, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(serialize, EmotePlayer_serialize, 0);
    NCB_METHOD_RAW_CALLBACK(unserialize, EmotePlayer_unserialize, 0);
    NCB_METHOD_RAW_CALLBACK(stopTimeline, Player_stopTimeline, 0);
    NCB_METHOD_RAW_CALLBACK(setTimeline, Player_setTimeline, 0);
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
    NCB_METHOD_RAW_CALLBACK(setMeshDivisionRatio, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(setBustScale, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(setHairScale, EmotePlayer_noop, 0);
    NCB_METHOD_RAW_CALLBACK(setPartsScale, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(meshDivisionRatio, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(bustScale, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(hairScale, EmotePlayer_noop, EmotePlayer_noop, 0);
    NCB_PROPERTY_RAW_CALLBACK(partsScale, EmotePlayer_noop, EmotePlayer_noop, 0);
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
