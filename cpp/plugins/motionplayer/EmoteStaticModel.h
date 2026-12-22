//
// EmoteStaticModel.h — Phase-1 static renderer for E-mote character
// models inside krkr2_next's motionplayer plugin.
//
// Parses an E-mote model PSB (body/head/face parts, motion timelines,
// texture atlases) and produces a flat, z-sorted sprite list that
// Player::draw can composite onto a Kirikiri layer via operateRect.
//
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "psbfile/PSBFile.h"
#include "psbfile/PSBValue.h"
#include "tjs.h"
#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace motion {

    struct EmoteKeyframe {
        float time = 0.0f;
        float value = 0.0f;
        int type = 0; // 0=end/null, 2=step/ease, 3=linear
    };

    struct EmoteTimelineTrack {
        std::string varId;
        std::vector<EmoteKeyframe> keyframes;
    };

    struct EmoteTimelineDef {
        std::string label;
        bool isDiff = false;
        float loopBegin = -1.0f;
        float loopEnd = -1.0f;
        float lastTime = -1.0f;
        std::vector<EmoteTimelineTrack> tracks;
    };

    struct EmoteVariableFrameItem {
        std::string label;
        float frame = 0.0f;
    };

    struct EmoteEyeControlDef {
        bool enabled = false;
        std::string label;
        float beginFrame = 0.0f;
        float endFrame = 10.0f;
        float blinkFrameCount = 48.0f;
        float blinkIntervalMin = 120.0f;
        float blinkIntervalMax = 400.0f;
    };

    // metadata.selectorControl: one variable (arm_type) that picks which of
    // several parts is visible. The parts cross-fade, the variable jumps.
    struct EmoteSelectorDef {
        struct Option {
            std::string label;
            float on = 0.0f;
            float off = 1.0f;
        };
        std::string label;
        std::vector<Option> options;
    };

    struct EmoteModelMetadata {
        std::vector<EmoteSelectorDef> selectors;
        std::vector<std::string> mouthLabels; // changed at once, never by sliding
        std::vector<EmoteTimelineDef> timelines;
        std::unordered_map<std::string, std::vector<EmoteVariableFrameItem>> variableFrames;
        std::vector<std::string> variableKeys;
        EmoteEyeControlDef eyeControl;
    };

    class EmoteStaticModel {
    public:
        EmoteStaticModel() = default;
        // Decoded nodes point into the model itself.
        EmoteStaticModel(const EmoteStaticModel &) = delete;
        EmoteStaticModel &operator=(const EmoteStaticModel &) = delete;

        struct MeshDeformStep {
            float x = 0.0f;
            float y = 0.0f;
            float w = 0.0f;
            float h = 0.0f;
            float ox = 0.0f;
            float oy = 0.0f;
            float angle = 0.0f;
            int meshDiv = 20;
            float bp[32] = {
                0.0f, 0.0f, 1.0f/3.0f, 0.0f, 2.0f/3.0f, 0.0f, 1.0f, 0.0f,
                0.0f, 1.0f/3.0f, 1.0f/3.0f, 1.0f/3.0f, 2.0f/3.0f, 1.0f/3.0f, 1.0f, 1.0f/3.0f,
                0.0f, 2.0f/3.0f, 1.0f/3.0f, 2.0f/3.0f, 2.0f/3.0f, 2.0f/3.0f, 1.0f, 2.0f/3.0f,
                0.0f, 1.0f, 1.0f/3.0f, 1.0f, 2.0f/3.0f, 1.0f, 1.0f, 1.0f
            };
        };

        // The strings belong to the model and stay valid until the next parse().
        struct Sprite {
            const std::string *atlasKey = nullptr;  // "tex", "tex#000", ...
            const std::string *uniqueKey = nullptr; // file + "/" + atlasKey
            float destX = 0;        // model-space anchor position
            float destY = 0;
            float z = 0;            // accumulated 3D Z-depth
            float opacity = 1.0f;
            float angle = 0.0f;
            bool hasRect = false;   // the icon exists and is not empty
            float left = 0, top = 0, width = 0, height = 0; // atlas rect
            float originX = 0, originY = 0;
            int pri = 0;            // objTriPriority
            int zorder = 0;         // icon metadata.zorder
            int treeOrder = 0;      // stable DFS counter
            PSB::PSBFile *ownerPsb = nullptr;
            bool isMask = false;
            int stencilType = 0;
            bool trimmed = false;    // cut out by the model's trimming frame
            bool isTrimMask = false; // the trimming frame itself, never visible
            int meshDiv = 20;
            // [meshBegin, meshBegin + meshCount) of the steps that
            // collectSprites() returns, innermost -> outermost
            int meshBegin = 0;
            int meshCount = 0;
        };

        struct AtlasInfo {
            std::string texturePixelId;     // "#resource#N"
            int width = 0;
            int height = 0;
        };

        struct ModelContext {
            PSB::PSBFile *psb = nullptr;
            std::string storageKey;
            PSB::PSBDictionary *root = nullptr;
            PSB::PSBDictionary *object = nullptr;
            PSB::PSBDictionary *source = nullptr;
            std::unordered_map<std::string, AtlasInfo> atlasInfo;
        };

        bool parse(PSB::PSBFile *psb, const std::string &storageKey = "") {
            if(!psb) return false;
            auto rootConst = psb->getObjects();
            if(!rootConst) return false;
            auto root = std::const_pointer_cast<PSB::PSBDictionary>(rootConst);

            auto object = getDict(*root, "object");
            auto source = getDict(*root, "source");
            if(!object || !source) return false; // not an E-mote model

            _primaryPsb = psb;
            _primaryKey = storageKey;
            // Everything below is keyed by nodes owned by the previous files.
            _contexts.clear();
            _nodes.clear();
            _params.clear();
            _layers.clear();
            _selectors.clear();
            _fallback.clear();
            _rootReady = false;

            float modelScale = 1.0f;
            if(auto meta = getDict(*root, "metadata")) {
                modelScale = getNumber(*meta, "scale", 1.0f);
            }
            _scale = modelScale;

            _atlasInfo.clear();
            _atlasKeys.clear();
            for(auto &[key, val] : *source) {
                auto atlasDict = std::dynamic_pointer_cast<PSB::PSBDictionary>(val);
                if(!atlasDict) continue;
                auto texDict = getDict(*atlasDict, "texture");
                if(!texDict) continue;
                auto pixelObj = (*texDict)["pixel"];
                auto pixelRes = std::dynamic_pointer_cast<PSB::PSBResource>(pixelObj);
                auto pixelStr = getString(*texDict, "pixel");
                if(!pixelRes && (!pixelStr || pixelStr->empty())) continue;

                AtlasInfo info;
                info.width = (int)getNumber(*texDict, "width", 0);
                info.height = (int)getNumber(*texDict, "height", 0);
                if(pixelStr) {
                    info.texturePixelId = *pixelStr;
                } else if(pixelRes && pixelRes->index.has_value()) {
                    info.texturePixelId = "#resource#" + std::to_string(*pixelRes->index);
                }
                _atlasInfo[key] = info;
                _atlasKeys.push_back(key);
            }

            _canvasW = 320;
            _canvasH = 432;
            if(auto screen = getDict(*root, "screenSize")) {
                _canvasW = (int)getNumber(*screen, "width", 320);
                _canvasH = (int)getNumber(*screen, "height", 432);
            }

            _model = root.get();
            return true;
        }

        static EmoteModelMetadata extractMetadata(
                const std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>> &files) {
            EmoteModelMetadata meta;
            std::unordered_map<std::string, bool> seenTimelines;
            std::unordered_map<std::string, bool> seenVarKeys;

            for(const auto &[path, f] : files) {
                if(!f) continue;
                auto rootConst = f->getObjects();
                if(!rootConst) continue;
                auto md = getDict(*rootConst, "metadata");
                if(!md) continue;

                if(auto tlList = getList(*md, "timelineControl")) {
                    for(const auto &tlVal : *tlList) {
                        auto tlDict = asDict(tlVal);
                        if(!tlDict) continue;
                        auto lbl = getString(*tlDict, "label");
                        if(!lbl || lbl->empty()) continue;
                        if(seenTimelines.count(*lbl)) continue;
                        seenTimelines[*lbl] = true;

                        EmoteTimelineDef def;
                        def.label = *lbl;
                        def.isDiff = (getNumber(*tlDict, "diff", 0.0f) != 0.0f);
                        def.loopBegin = getNumber(*tlDict, "loopBegin", -1.0f);
                        def.loopEnd = getNumber(*tlDict, "loopEnd", -1.0f);
                        def.lastTime = getNumber(*tlDict, "lastTime", -1.0f);

                        if(auto varList = getList(*tlDict, "variableList")) {
                            for(const auto &vVal : *varList) {
                                auto vDict = asDict(vVal);
                                if(!vDict) continue;
                                auto vLbl = getString(*vDict, "label");
                                if(!vLbl || vLbl->empty()) vLbl = getString(*vDict, "id");
                                if(!vLbl || vLbl->empty()) continue;

                                EmoteTimelineTrack track;
                                track.varId = *vLbl;
                                if(auto fList = getList(*vDict, "frameList")) {
                                    for(const auto &fVal : *fList) {
                                        auto fDict = asDict(fVal);
                                        if(!fDict) continue;
                                        EmoteKeyframe kf;
                                        kf.time = getNumber(*fDict, "time", 0.0f);
                                        kf.type = static_cast<int>(getNumber(*fDict, "type", 0.0f));
                                        if(auto content = getDict(*fDict, "content")) {
                                            kf.value = getNumber(*content, "value", 0.0f);
                                        } else {
                                            kf.type = 0;
                                        }
                                        track.keyframes.push_back(kf);
                                        if(kf.time > def.lastTime) {
                                            def.lastTime = kf.time;
                                        }
                                    }
                                }
                                if(!track.keyframes.empty()) {
                                    std::sort(track.keyframes.begin(), track.keyframes.end(),
                                              [](const EmoteKeyframe &a, const EmoteKeyframe &b) {
                                                  return a.time < b.time;
                                              });
                                    def.tracks.push_back(std::move(track));
                                }
                            }
                        }
                        meta.timelines.push_back(std::move(def));
                    }
                }

                if(auto mvList = getList(*md, "variableList")) {
                    for(const auto &mvVal : *mvList) {
                        auto mvDict = asDict(mvVal);
                        if(!mvDict) continue;
                        auto vLbl = getString(*mvDict, "label");
                        if(!vLbl || vLbl->empty()) vLbl = getString(*mvDict, "id");
                        if(!vLbl || vLbl->empty()) continue;

                        if(!seenVarKeys.count(*vLbl)) {
                            seenVarKeys[*vLbl] = true;
                            meta.variableKeys.push_back(*vLbl);
                        }

                        if(meta.variableFrames.find(*vLbl) != meta.variableFrames.end()) continue;
                        std::vector<EmoteVariableFrameItem> items;
                        if(auto fList = getList(*mvDict, "frameList")) {
                            for(const auto &fVal : *fList) {
                                auto fDict = asDict(fVal);
                                if(!fDict) continue;
                                auto fLbl = getString(*fDict, "label");
                                float frameVal = getNumber(*fDict, "frame", 0.0f);
                                if(!fLbl || fLbl->empty()) {
                                    if(auto content = getDict(*fDict, "content")) {
                                        fLbl = getString(*content, "label");
                                        frameVal = getNumber(*fDict, "time", frameVal);
                                    }
                                }
                                if(fLbl && !fLbl->empty()) {
                                    items.push_back({*fLbl, frameVal});
                                }
                            }
                        }
                        meta.variableFrames[*vLbl] = std::move(items);
                    }
                }
                if(auto scList = getList(*md, "selectorControl")) {
                    for(const auto &item : *scList) {
                        auto dict = asDict(item);
                        if(!dict || getNumber(*dict, "enabled", 1.0f) == 0.0f) continue;
                        auto label = getString(*dict, "label");
                        auto options = getList(*dict, "optionList");
                        if(!label || label->empty() || !options) continue;
                        const auto same = [&](const EmoteSelectorDef &s) { return s.label == *label; };
                        if(std::any_of(meta.selectors.begin(), meta.selectors.end(), same)) continue;
                        EmoteSelectorDef sel;
                        sel.label = *label;
                        for(const auto &opt : *options) {
                            auto od = asDict(opt);
                            auto ol = od ? getString(*od, "label") : nullptr;
                            // an option without a name still counts as a position
                            if(!od || !ol) sel.options.emplace_back();
                            else sel.options.push_back({ *ol, getNumber(*od, "onValue", 0.0f),
                                                         getNumber(*od, "offValue", 1.0f) });
                        }
                        meta.selectors.push_back(std::move(sel));
                    }
                }
                if(auto mcList = getList(*md, "mouthControl")) {
                    for(const auto &item : *mcList) {
                        auto dict = asDict(item);
                        auto label = dict ? getString(*dict, "label") : nullptr;
                        if(label && !label->empty()) meta.mouthLabels.push_back(*label);
                    }
                }

                if(!meta.eyeControl.enabled) {
                    if(auto ecList = getList(*md, "eyeControl")) {
                        for(size_t i = 0; i < ecList->size(); ++i) {
                            auto d = asDict((*ecList)[i]);
                            if(!d) continue;
                            float enabled = getNumber(*d, "enabled", 0.0f);
                            float blinkEnabled = getNumber(*d, "blinkEnabled", 0.0f);
                            if(enabled == 0.0f || blinkEnabled == 0.0f) continue;
                            auto lbl = getString(*d, "label");
                            if(!lbl || lbl->empty()) continue;
                            EmoteEyeControlDef ec;
                            ec.enabled = true;
                            ec.label = *lbl;
                            ec.beginFrame = getNumber(*d, "beginFrame", 0.0f);
                            ec.endFrame = getNumber(*d, "endFrame", 10.0f);
                            ec.blinkFrameCount = std::max(4.0f, getNumber(*d, "blinkFrameCount", 48.0f));
                            ec.blinkIntervalMin = std::max(15.0f, getNumber(*d, "blinkIntervalMin", 120.0f));
                            ec.blinkIntervalMax = std::max(ec.blinkIntervalMin, getNumber(*d, "blinkIntervalMax", 400.0f));
                            meta.eyeControl = std::move(ec);
                            break;
                        }
                    }
                }
            }
            return meta;
        }

        // One context per loaded PSB file, primary model first.
        void buildContexts(PSB::PSBDictionary *object,
                           const std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>> &allLoadedFiles) {
            std::vector<ModelContext> &allContexts = _contexts;
            ModelContext primaryCtx;
            primaryCtx.psb = _primaryPsb;
            primaryCtx.storageKey = _primaryKey;
            primaryCtx.root = _model;
            primaryCtx.object = object;
            primaryCtx.source = getDict(*_model, "source");
            primaryCtx.atlasInfo = _atlasInfo;
            allContexts.push_back(primaryCtx);

            for(auto &[path, f] : allLoadedFiles) {
                if(!f || f.get() == _primaryPsb) continue;
                auto r = f->getObjects();
                if(!r) continue;
                auto rootDict = std::const_pointer_cast<PSB::PSBDictionary>(r);
                if(!rootDict) continue;
                auto obj = getDict(*rootDict, "object");
                if(!obj) continue;
                auto src = getDict(*rootDict, "source");

                ModelContext ctx;
                ctx.psb = f.get();
                ctx.storageKey = path;
                ctx.root = rootDict.get();
                ctx.object = obj;
                ctx.source = src;
                if(src) {
                    for(auto &[k, val] : *src) {
                        auto ad = std::dynamic_pointer_cast<PSB::PSBDictionary>(val);
                        if(!ad) continue;
                        auto td = getDict(*ad, "texture");
                        if(!td) continue;
                        auto pixObj = (*td)["pixel"];
                        auto pixRes = std::dynamic_pointer_cast<PSB::PSBResource>(pixObj);
                        auto pixStr = getString(*td, "pixel");
                        if(!pixRes && (!pixStr || pixStr->empty())) continue;
                        AtlasInfo inf;
                        inf.width = (int)getNumber(*td, "width", 0);
                        inf.height = (int)getNumber(*td, "height", 0);
                        if(pixStr) {
                            inf.texturePixelId = *pixStr;
                        } else if(pixRes && pixRes->index.has_value()) {
                            inf.texturePixelId = "#resource#" + std::to_string(*pixRes->index);
                        }
                        ctx.atlasInfo[k] = inf;
                    }
                }
                allContexts.push_back(ctx);
            }
        }

        // Traverse the composition hierarchy and collect the pose sprite list.
        // Runs for every animated frame, so everything that does not depend on
        // the variables is decoded once and kept.
        void collectSprites(std::vector<Sprite> &out, std::vector<MeshDeformStep> &steps,
                            const std::vector<std::pair<std::string, std::shared_ptr<PSB::PSBFile>>> &allLoadedFiles,
                            const std::string &requestedMotion,
                            const std::unordered_map<std::string, float> &variables) {
            out.clear();
            steps.clear();
            if(!_model) return;
            if(_contexts.empty()) {
                auto object = getDict(*_model, "object");
                if(!object) return;
                buildContexts(object, allLoadedFiles);
                compileSelectors();
            }
            if(!_rootReady || _rootMotion != requestedMotion) findRoot(requestedMotion);

            _treeCounter = 0;
            _trimDepth = 0;
            _steps = &steps;
            ++_stamp;
            _effVars = variables;
            applySelectors();

            // 1. Traverse master layout graph: all_parts -> 背景構造 / 全体構造 -> body_parts -> head_parts -> face_parts
            _visited.clear();
            if(_root.motion) {
                _visited.push_back({ &_root.part, &_root.key });
                walkLayers(_root, out);
            }

            // 2. Fallback to individual part models if all_parts produced no sprites
            if(out.empty()) {
                if(_fallback.empty()) findFallbackParts();
                for(auto &part : _fallback) {
                    _visited.clear();
                    _visited.push_back({ &part.part, &part.key });
                    walkLayers(part, out);
                }
            }

            // z-sort: primarily by 3D Z-depth, secondarily by priority, thirdly by DFS order
            std::stable_sort(out.begin(), out.end(),
                             [](const Sprite &a, const Sprite &b) {
                                 if(std::abs(a.z - b.z) > 0.001f) return a.z < b.z;
                                 if(a.pri != b.pri) return a.pri < b.pri;
                                 if(a.zorder != b.zorder) return a.zorder < b.zorder;
                                 return a.treeOrder < b.treeOrder;
                             });
        }

        const std::unordered_map<std::string, AtlasInfo> &atlasInfo() const {
            return _atlasInfo;
        }

        float scale() const { return _scale; }
        int canvasW() const { return _canvasW; }
        int canvasH() const { return _canvasH; }

        static bool getIconRect(PSB::PSBDictionary *source, const std::string &atlasKey,
                                const std::string &iconId, float &left, float &top,
                                float &w, float &h, float &ox, float &oy, int &zorder) {
            if(!source) return false;
            auto srcDict = getDict(*source, atlasKey);
            if(!srcDict) return false;
            auto icons = getDict(*srcDict, "icon");
            if(!icons) return false;
            auto icon = getDict(*icons, iconId);
            if(!icon) return false;
            left = getNumber(*icon, "left", 0);
            top = getNumber(*icon, "top", 0);
            w = getNumber(*icon, "width", 0);
            h = getNumber(*icon, "height", 0);
            ox = getNumber(*icon, "originX", 0);
            oy = getNumber(*icon, "originY", 0);
            zorder = 0;
            if(auto md = getDict(*icon, "metadata")) {
                zorder = (int)getNumber(*md, "zorder", 0);
            }
            return w > 0 && h > 0;
        }

        static PSB::PSBDictionary *getDict(const PSB::PSBDictionary &d, const std::string &key) {
            auto v = d[key];
            if(!v) return nullptr;
            return std::dynamic_pointer_cast<PSB::PSBDictionary>(v).get();
        }
        static PSB::PSBList *getList(const PSB::PSBDictionary &d, const std::string &key) {
            auto v = d[key];
            if(!v) return nullptr;
            return std::dynamic_pointer_cast<PSB::PSBList>(v).get();
        }
        static std::shared_ptr<PSB::PSBDictionary> asDict(const std::shared_ptr<PSB::IPSBValue> &v) {
            if(!v) return nullptr;
            return std::dynamic_pointer_cast<PSB::PSBDictionary>(v);
        }
        static float getNumber(const PSB::PSBDictionary &d, const std::string &key, float def) {
            auto v = d[key];
            if(!v) return def;
            auto n = std::dynamic_pointer_cast<PSB::PSBNumber>(v);
            if(!n) return def;
            return n->getFloatValue();
        }
        static std::shared_ptr<std::string> getString(const PSB::PSBDictionary &d, const std::string &key) {
            auto v = d[key];
            if(!v) return nullptr;
            auto s = std::dynamic_pointer_cast<PSB::PSBString>(v);
            if(!s) return nullptr;
            return std::make_shared<std::string>(s->value);
        }

    private:
        struct EvaluatedFrame {
            bool valid = false;
            std::string src;
            std::string icon;
            float dx = 0.0f;
            float dy = 0.0f;
            float dz = 0.0f;
            float angle = 0.0f;
            float opa = 1.0f;
            bool hasMeshBp = false;
            float meshBp[32] = {
                0.0f, 0.0f, 1.0f/3.0f, 0.0f, 2.0f/3.0f, 0.0f, 1.0f, 0.0f,
                0.0f, 1.0f/3.0f, 1.0f/3.0f, 1.0f/3.0f, 2.0f/3.0f, 1.0f/3.0f, 1.0f, 1.0f/3.0f,
                0.0f, 2.0f/3.0f, 1.0f/3.0f, 2.0f/3.0f, 2.0f/3.0f, 2.0f/3.0f, 1.0f, 2.0f/3.0f,
                0.0f, 1.0f, 1.0f/3.0f, 1.0f, 2.0f/3.0f, 1.0f, 1.0f, 1.0f
            };
        };

        static bool parseBlankIconRect(const std::string &icon, float &w, float &h, float &ox, float &oy) {
            // Format: "W:H:OX:OY"
            float vals[4] = {0, 0, 0, 0};
            int part = 0;
            size_t start = 0;
            while(part < 4 && start <= icon.size()) {
                size_t colon = icon.find(':', start);
                std::string tok = (colon == std::string::npos) ? icon.substr(start) : icon.substr(start, colon - start);
                if(tok.empty()) return false;
                char *endp = nullptr;
                vals[part++] = std::strtof(tok.c_str(), &endp);
                if(endp == tok.c_str()) return false;
                if(colon == std::string::npos) break;
                start = colon + 1;
            }
            if(part < 4 || vals[0] <= 0.0f || vals[1] <= 0.0f) return false;
            w = vals[0];
            h = vals[1];
            ox = vals[2];
            oy = vals[3];
            return true;
        }

        struct Transform {
            float x = 0, y = 0, z = 0, angle = 0, opa = 1.0f;

            Transform child(const EvaluatedFrame &ef) const {
                Transform t;
                if(std::abs(angle) > 1e-4f) {
                    float rad = angle * (float)(M_PI / 180.0);
                    float cosA = std::cos(rad);
                    float sinA = std::sin(rad);
                    t.x = x + (ef.dx * cosA - ef.dy * sinA);
                    t.y = y + (ef.dx * sinA + ef.dy * cosA);
                } else {
                    t.x = x + ef.dx;
                    t.y = y + ef.dy;
                }
                t.z = z + ef.dz;
                t.angle = angle + ef.angle;
                t.opa = opa * ef.opa;
                return t;
            }

            static float getListNodeFloat(PSB::PSBList *list, int idx) {
                auto v = (*list)[idx];
                if(!v) return 0;
                auto n = std::dynamic_pointer_cast<PSB::PSBNumber>(v);
                return n ? n->getFloatValue() : 0;
            }
        };

        // A layer node decoded from its PSB dictionary. Walking the raw PSB for every
        // pose cost thousands of string lookups, dynamic casts and allocations.
        struct Keyframe {
            float time = 0.0f;
            int type = 0;
            bool hasContent = false;
            int mask = 0;
            bool hasCoord = false;
            EvaluatedFrame value;
        };
        struct Node;
        struct Param {
            std::string id;
            float rangeBegin = 0.0f;
            float rangeEnd = 0.0f;
            float division = 0.0f;
            bool valid = false;
            unsigned stamp = 0; // of the pass that computed time
            float time = 0.0f;  // position on the frame lists it drives
        };
        struct Child {
            PSB::PSBDictionary *dict = nullptr;
            Node *node = nullptr; // decoded on the first visit
        };
        // What the src/icon pair of a node stands for.
        struct Reference {
            bool ready = false;
            std::string src;
            std::string icon;
            // a picture of an atlas
            const ModelContext *atlas = nullptr;
            std::string uniqueKey;
            bool hasRect = false;
            float left = 0, top = 0, width = 0, height = 0, originX = 0, originY = 0;
            int zorder = 0;
            // "blank": only a box, whose geometry is spelled out in the icon
            bool isBlank = false;
            // a motion of a part of any file
            const ModelContext *part = nullptr;
            std::string motionKey;
            int eyeSide = 0; // 0 = as outside
            std::vector<Child> *layers = nullptr;
            std::vector<Param> *params = nullptr;
        };
        struct Node {
            int type = 0;
            int stencilType = 0;
            int inheritMask = 0x20007fc;
            int meshTransform = 0;
            int meshDivision = 20;
            int meshSyncChildMask = 0;
            int priority = 0;
            bool hasParameterize = false;
            int parameterize = -1;
            bool hasNeutralZero = false; // has a mask==0 "neutral reset" keyframe
            bool trimsChildren = false; // stencil whose mask is the trimming frame
            std::vector<Keyframe> frames;
            std::vector<Child> children;
            // from the label
            bool skipped = false;       // invisible mask-definition subtree
            bool alternateArm = false;
            bool eyeStencil = false;    // container that clips the pupils
            bool isTrimFrame = false;
            bool isSclera = false;
            bool labelHasR = false;
            int eyeSide = 0;            // 1 = left, 2 = right
            // the pose of the last visit
            bool evaluated = false;
            float evalTime = 0.0f;
            EvaluatedFrame eval;
            Reference ref;
        };
        struct MotionRef {
            std::string part;
            std::string key;
            const ModelContext *ctx = nullptr;
            PSB::PSBDictionary *motion = nullptr;
            std::vector<Child> *layers = nullptr;
            std::vector<Param> *params = nullptr;
        };
        struct Selector {
            struct Option {
                std::string label;
                int index;
                float on, off;
            };
            std::string label;
            int count = 0;
            std::vector<Option> options;
        };
        // Mesh deformations inherited from the ancestors, innermost first.
        struct ChainLink {
            MeshDeformStep step;
            const ChainLink *next = nullptr;
        };

        // トリミング枠: the shape (a disc for portraits, the screen for scenes) that
        // everything below the "stencil" node of 背景構造 is cut out with.
        static constexpr const char *kTrimmingFrame =
            "\xE3\x83\x88\xE3\x83\xAA\xE3\x83\x9F\xE3\x83\xB3\xE3\x82\xB0\xE6\x9E\xA0";

        Node &compiledNode(PSB::PSBDictionary *dict) {
            auto it = _nodes.find(dict);
            if(it != _nodes.end()) return it->second;

            Node n;
            if(auto l = getString(*dict, "label")) describeLabel(n, *l);
            n.type = static_cast<int>(getNumber(*dict, "type", 0));
            n.stencilType = static_cast<int>(getNumber(*dict, "stencilType", 0));
            n.meshTransform = static_cast<int>(getNumber(*dict, "meshTransform", 0.0f));
            n.meshDivision = std::max(1, static_cast<int>(getNumber(*dict, "meshDivision", 20.0f)));
            n.meshSyncChildMask = static_cast<int>(getNumber(*dict, "meshSyncChildMask", 0.0f));
            n.inheritMask = static_cast<int>(getNumber(*dict, "inheritMask", static_cast<float>(0x20007fc)));
            n.priority = static_cast<int>(getNumber(*dict, "objTriPriority", 0));
            if(auto p = std::dynamic_pointer_cast<PSB::PSBNumber>((*dict)["parameterize"])) {
                n.hasParameterize = true;
                n.parameterize = static_cast<int>(p->getLongValue());
            }
            if(n.stencilType != 0) {
                if(auto masks = getList(*dict, "stencilCompositeMaskLayerList")) {
                    for(auto &m : *masks) {
                        auto name = std::dynamic_pointer_cast<PSB::PSBString>(m);
                        if(name && name->value == kTrimmingFrame) n.trimsChildren = true;
                    }
                }
            }
            if(auto fl = getList(*dict, "frameList")) {
                for(auto &fr : *fl) {
                    auto fd = asDict(fr);
                    if(!fd) continue;
                    Keyframe kf;
                    kf.time = getNumber(*fd, "time", 0.0f);
                    kf.type = static_cast<int>(getNumber(*fd, "type", 0.0f));
                    if(auto content = getDict(*fd, "content")) {
                        kf.hasContent = true;
                        kf.mask = static_cast<int>(getNumber(*content, "mask", 0.0f));
                        kf.hasCoord = content->find("coord") != content->end();
                        kf.value = extractContentFields(content);
                        if(static_cast<int>(getNumber(*content, "mask", -1.0f)) == 0 && !kf.hasCoord &&
                           content->find("angle") == content->end() &&
                           content->find("src") == content->end()) {
                            n.hasNeutralZero = true;
                        }
                    }
                    n.frames.push_back(std::move(kf));
                }
            }
            if(auto children = getList(*dict, "children")) {
                for(auto &c : *children) {
                    if(auto d = asDict(c)) n.children.push_back({ d.get(), nullptr });
                }
            }
            n.eyeStencil = n.eyeStencil && n.stencilType == 5;
            return _nodes.emplace(dict, std::move(n)).first->second;
        }

        std::vector<Param> &compiledParams(PSB::PSBList *list) {
            auto it = _params.find(list);
            if(it != _params.end()) return it->second;
            std::vector<Param> out;
            for(auto &v : *list) {
                Param p;
                if(auto d = asDict(v)) {
                    p.valid = true;
                    p.rangeBegin = getNumber(*d, "rangeBegin", 0.0f);
                    p.rangeEnd = getNumber(*d, "rangeEnd", 0.0f);
                    p.division = getNumber(*d, "division", 0.0f);
                    auto id = getString(*d, "id");
                    if(!id || id->empty()) id = getString(*d, "label");
                    if(id) p.id = *id;
                }
                out.push_back(std::move(p));
            }
            return _params.emplace(list, std::move(out)).first->second;
        }

        std::vector<Child> &compiledLayers(PSB::PSBList *list) {
            auto it = _layers.find(list);
            if(it != _layers.end()) return it->second;
            std::vector<Child> out;
            for(auto &v : *list) {
                if(auto d = asDict(v)) out.push_back({ d.get(), nullptr });
            }
            return _layers.emplace(list, std::move(out)).first->second;
        }

        // Layers and parameters of a motion; false when it has no layers.
        bool compiledMotion(PSB::PSBDictionary *motion, std::vector<Child> *&layers,
                            std::vector<Param> *&params) {
            auto pl = getList(*motion, "parameter");
            params = pl ? &compiledParams(pl) : nullptr;
            auto ll = getList(*motion, "layer");
            layers = ll ? &compiledLayers(ll) : nullptr;
            return layers != nullptr;
        }

        static void describeLabel(Node &n, const std::string &l) {
            auto has = [&](const char *s) { return l.find(s) != std::string::npos; };
            // □*マスク配置_le / add_mask
            n.skipped = l == "add_mask" ||
                has("\xE3\x83\x9E\xE3\x82\xB9\xE3\x82\xAF\xE9\x85\x8D\xE7\xBD\xAE");
            n.alternateArm = !l.empty() && isAlternateArmLayer(l);
            if(l == "\xE7\x99\xBD\xE7\x9B\xAE" "L_le" || l == "\xE7\x9E\xB3l_le" ||
               l == "hi_l" || l == "\xE7\x9E\xB3L") {
                n.eyeSide = 1;
            } else if(l == "\xE7\x99\xBD\xE7\x9B\xAE" "R_le" || l == "\xE7\x9E\xB3r_le" ||
                      l == "hi_r" || l == "\xE7\x9E\xB3R") {
                n.eyeSide = 2;
            }
            // Only eye-sclera stencil containers (e.g. ステンシル(shirome)) clip pupils to eyeMaskBmp.
            // Do NOT match 'r' in "shirome"; rely on tracked eye side or explicit uppercase 'R'.
            n.eyeStencil = has("shirome") || has("\xE7\x99\xBD\xE7\x9B\xAE");
            n.labelHasR = l.find('R') != std::string::npos;
            n.isTrimFrame = l == kTrimmingFrame;
            n.isSclera = (l == "shirome" || l.rfind("\xE7\x99\xBD\xE7\x9B\xAE", 0) == 0) &&
                !has("\xE3\x82\xB9\xE3\x83\x86\xE3\x83\xB3\xE3\x82\xB7\xE3\x83\xAB");
        }

        // metadata.selectorControl of all files (e.g. arm_type -> fade_a..fade_e)
        void compileSelectors() {
            _hasSelectorFadeControl = false;
            for(const auto &ctx : _contexts) {
                if(!ctx.root) continue;
                auto md = getDict(*ctx.root, "metadata");
                auto scList = md ? getList(*md, "selectorControl") : nullptr;
                if(!scList) continue;
                for(const auto &scVal : *scList) {
                    auto scDict = asDict(scVal);
                    if(!scDict) continue;
                    if(static_cast<int>(getNumber(*scDict, "enabled", 1.0f)) == 0) continue;
                    auto selLbl = getString(*scDict, "label");
                    auto optList = getList(*scDict, "optionList");
                    if(!selLbl || selLbl->empty() || !optList || optList->size() == 0) continue;
                    if(*selLbl == "arm_type") _hasSelectorFadeControl = true;
                    Selector sel;
                    sel.label = *selLbl;
                    sel.count = static_cast<int>(optList->size());
                    for(int oi = 0; oi < sel.count; ++oi) {
                        auto optDict = asDict((*optList)[oi]);
                        if(!optDict) continue;
                        auto optLbl = getString(*optDict, "label");
                        if(!optLbl || optLbl->empty()) continue;
                        if(*optLbl == "fade_a") _hasSelectorFadeControl = true;
                        sel.options.push_back({ *optLbl, oi, getNumber(*optDict, "onValue", 0.0f),
                                                getNumber(*optDict, "offValue", 1.0f) });
                    }
                    _selectors.push_back(std::move(sel));
                }
            }
        }

        void applySelectors() {
            for(const auto &sel : _selectors) {
                const auto it = _effVars.find(sel.label);
                const bool isExplicit = it != _effVars.end();
                const int idx = std::max(0, std::min(sel.count - 1,
                    static_cast<int>(std::lround(isExplicit ? it->second : 0.0f))));
                for(const auto &opt : sel.options) {
                    // set by the player while the parts cross-fade
                    if(_effVars.find(opt.label) != _effVars.end()) continue;
                    _effVars[opt.label] = opt.index == idx ? opt.on : opt.off;
                }
            }
        }

        // Determine root model context and composition timeline:
        // Priority order: requestedMotion -> 背景構造 -> タイムライン構造 -> 全体 -> 全 -> any
        void findRoot(const std::string &requestedMotion) {
            _rootReady = true;
            _rootMotion = requestedMotion;
            _fallback.clear();
            _root = MotionRef();
            _root.part = "all_parts";
            _root.ctx = &_contexts.front();

            auto tryFind = [&](const std::function<bool(const std::string &)> &pred) -> bool {
                for(const auto &ctx : _contexts) {
                    if(!ctx.object) continue;
                    auto ap = getDict(*ctx.object, "all_parts");
                    auto am = ap ? getDict(*ap, "motion") : nullptr;
                    if(!am || am->size() == 0) continue;
                    for(auto &[k, v] : *am) {
                        if(!pred(k)) continue;
                        if(auto tl = getDict(*am, k)) {
                            _root.ctx = &ctx;
                            _root.motion = tl;
                            _root.key = k;
                            return true;
                        }
                    }
                }
                return false;
            };
            static const std::string kBackground = "\xE8\x83\x8C\xE6\x99\xAF\xE6\xA7\x8B\xE9\x80\xA0"; // 背景構造
            static const std::string kTimeline = "\xE3\x82\xBF\xE3\x82\xA4\xE3\x83\xA0\xE3\x83\xA9\xE3\x82\xA4\xE3\x83\xB3\xE6\xA7\x8B\xE9\x80\xA0"; // タイムライン構造
            // 背景構造 contains background framing & angled postures like title screen 308 deg
            const bool found =
                (!requestedMotion.empty() &&
                 tryFind([&](const std::string &k) { return k == requestedMotion; })) ||
                tryFind([](const std::string &k) { return k == kBackground; }) ||
                tryFind([](const std::string &k) { return k == kTimeline; }) ||
                tryFind([](const std::string &k) { return k.find("\xE5\x85\xA8\xE4\xBD\x93") != std::string::npos; }) || // 全体
                tryFind([](const std::string &k) { return k.find("\xE5\x85\xA8") != std::string::npos; }) || // 全
                tryFind([](const std::string &) { return true; });
            if(found) compiledMotion(_root.motion, _root.layers, _root.params);
        }

        void findFallbackParts() {
            auto targetObj = _root.ctx->object ? _root.ctx->object : _contexts.front().object;
            std::vector<std::string> order;
            for(auto &[name, val] : *targetObj) {
                if(name == "all_parts" || name == "parts_add" || name == "test")
                    continue;
                order.push_back(name);
            }
            std::stable_sort(order.begin(), order.end(), [](const std::string &a, const std::string &b) {
                auto rank = [](const std::string &n) -> int {
                    if(n == "body_parts") return 0;
                    if(n.rfind("ex_body", 0) == 0) return 1;
                    if(n == "head_parts") return 2;
                    if(n.rfind("ex_parts", 0) == 0) return 3;
                    if(n == "face_parts") return 4;
                    return 5;
                };
                return rank(a) < rank(b);
            });

            for(auto &name : order) {
                auto part = getDict(*targetObj, name);
                auto motion = part ? getDict(*part, "motion") : nullptr;
                if(!motion) continue;
                MotionRef best;
                int bestCount = -1;
                for(auto &[tk, tv] : *motion) {
                    auto z = getDict(*motion, tk);
                    if(!z) continue;
                    const int c = countNodes(z);
                    if(c > bestCount) {
                        bestCount = c;
                        best.key = tk;
                        best.motion = z;
                    }
                }
                if(!best.motion) continue;
                best.part = name;
                best.ctx = _root.ctx;
                if(compiledMotion(best.motion, best.layers, best.params)) _fallback.push_back(std::move(best));
            }
        }

        static int countNodes(PSB::PSBDictionary *node) {
            int n = 1;
            if(auto children = getList(*node, "children")) {
                for(auto &c : *children) {
                    if(auto d = asDict(c)) n += countNodes(d.get());
                }
            }
            return n;
        }

        static bool isAlternateArmLayer(const std::string &lbl) {
            if(lbl == "fade_b" || lbl == "fade_c" || lbl == "fade_d" || lbl == "fade_e")
                return true;
            if(lbl.find("\xE8\x85\x95RB") != std::string::npos || // 腕RB
               lbl.find("\xE8\x85\x95RC") != std::string::npos || // 腕RC
               lbl.find("\xE8\x85\x95RD") != std::string::npos || // 腕RD
               lbl.find("\xE8\x85\x95RE") != std::string::npos || // 腕RE
               lbl.find("\xE8\x85\x95LB") != std::string::npos || // 腕LB
               lbl.find("\xE8\x85\x95LC") != std::string::npos || // 腕LC
               lbl.find("\xE8\x85\x95LD") != std::string::npos || // 腕LD
               lbl.find("\xE8\x85\x95LE") != std::string::npos)   // 腕LE
                return true;
            return false;
        }

        // Finds out what src/icon of the evaluated node means. A node belongs to one
        // file, so the answer only depends on those two strings.
        const Reference &resolve(Node &node, const ModelContext &currentCtx) {
            Reference &ref = node.ref;
            const EvaluatedFrame &ef = node.eval;
            if(ref.ready && ref.src == ef.src && ref.icon == ef.icon) return ref;
            ref = Reference();
            ref.ready = true;
            ref.src = ef.src;
            ref.icon = ef.icon;
            if(ref.src.empty()) return ref;
            if(ref.src == "blank") {
                ref.isBlank = true;
                ref.hasRect = parseBlankIconRect(ref.icon, ref.width, ref.height, ref.originX, ref.originY);
                return ref;
            }

            // 1. Direct atlas sprite reference in current context or any loaded context (e.g. 12a.psb)
            auto hasAtlas = [&](const ModelContext &c) {
                return c.source && c.source->find(ref.src) != c.source->end();
            };
            if(hasAtlas(currentCtx)) {
                ref.atlas = &currentCtx;
            } else {
                for(const auto &c : _contexts) {
                    if(hasAtlas(c)) {
                        ref.atlas = &c;
                        break;
                    }
                }
            }
            if(ref.atlas) {
                ref.hasRect = getIconRect(ref.atlas->source, ref.src, ref.icon, ref.left, ref.top,
                                          ref.width, ref.height, ref.originX, ref.originY, ref.zorder);
                ref.uniqueKey = (ref.atlas->storageKey.empty()
                    ? "emote_" + std::to_string(reinterpret_cast<uintptr_t>(ref.atlas->psb))
                    : ref.atlas->storageKey) + "/" + ref.src;
                return ref;
            }

            // 2. Nested part reference across current context or any loaded modular PSB
            std::string candIcon = ref.icon;
            const size_t colon = candIcon.find(':');
            if(colon != std::string::npos) candIcon = candIcon.substr(colon + 1);

            std::vector<const ModelContext *> searchContexts;
            searchContexts.reserve(_contexts.size() + 1);
            searchContexts.push_back(&currentCtx);
            for(const auto &ctx : _contexts) {
                if(ctx.psb != currentCtx.psb) searchContexts.push_back(&ctx);
            }
            auto match = [&](int pass) -> bool {
                for(const ModelContext *ctx : searchContexts) {
                    if(!ctx->object) continue;
                    auto part = getDict(*ctx->object, ref.src);
                    auto mot = part ? getDict(*part, "motion") : nullptr;
                    if(!mot || mot->size() == 0) continue;
                    const std::string *key = nullptr;
                    if(pass == 0 && !candIcon.empty()) {
                        if(mot->find(candIcon) != mot->end()) key = &candIcon;
                        else if(mot->find(ref.icon) != mot->end()) key = &ref.icon;
                    } else if(pass == 1 && !candIcon.empty()) {
                        for(auto &[k, v] : *mot) {
                            if(k.find(candIcon) != std::string::npos ||
                               candIcon.find(k) != std::string::npos) {
                                key = &k;
                                break;
                            }
                        }
                    } else if(pass == 2) {
                        key = &mot->begin()->first;
                    }
                    if(!key) continue;
                    ref.part = ctx;
                    ref.motionKey = *key;
                    if(auto motion = getDict(*mot, ref.motionKey))
                        compiledMotion(motion, ref.layers, ref.params);
                    return true;
                }
                return false;
            };
            if(match(0) || match(1) || match(2)) {
                const std::string &k = ref.motionKey;
                if(k == "\xE7\x9B\xAE" "L" || k == "\xE7\x9E\xB3L" ||
                   k == "\xE3\x83\x8F\xE3\x82\xA4\xE3\x83\xA9\xE3\x82\xA4\xE3\x83\x88L") {
                    ref.eyeSide = 1;
                } else if(k == "\xE7\x9B\xAE" "R" || k == "\xE7\x9E\xB3R" ||
                          k == "\xE3\x83\x8F\xE3\x82\xA4\xE3\x83\xA9\xE3\x82\xA4\xE3\x83\x88R") {
                    ref.eyeSide = 2;
                }
            }
            return ref;
        }

        void walkLayers(MotionRef &m, std::vector<Sprite> &out) {
            if(m.layers) walkChildren(*m.layers, Transform(), out, *m.ctx, m.params, 0, 0, nullptr);
        }

        void walkChildren(std::vector<Child> &children, const Transform &tf, std::vector<Sprite> &out,
                          const ModelContext &ctx, std::vector<Param> *params,
                          int stencilType, int eyeSide, const ChainLink *chain) {
            for(auto &c : children) {
                if(!c.node) c.node = &compiledNode(c.dict); // nodes never move
                walkNode(*c.node, tf, out, ctx, params, stencilType, eyeSide, chain);
            }
        }

        void walkNode(Node &def, const Transform &tf, std::vector<Sprite> &out,
                      const ModelContext &currentCtx, std::vector<Param> *params,
                      int activeStencilType, int activeEyeSide, const ChainLink *activeChain) {
            if(def.skipped || (def.alternateArm && !_hasSelectorFadeControl)) return;
            if(def.eyeSide) activeEyeSide = def.eyeSide;
            const int stencilOfSide = (activeEyeSide == 2 || def.labelHasR) ? 6 : 5;
            if(def.eyeStencil) activeStencilType = stencilOfSide;

            const float time = targetTime(def, params);
            if(!def.evaluated || def.evalTime != time) {
                evalNodeFrame(def, time, def.eval);
                def.evaluated = true;
                def.evalTime = time;
            }
            const EvaluatedFrame &ef = def.eval;
            if(!ef.valid) return;

            Transform ctf = tf.child(ef);
            // The frame has opacity 0: only its shape counts.
            if(def.isTrimFrame) ctf.opa = 1.0f;
            if(ctf.opa <= 0.001f) return;

            struct TrimScope {
                int &depth;
                const bool active;
                TrimScope(int &d, bool a) : depth(d), active(a) { depth += active; }
                ~TrimScope() { depth -= active; }
            } trimScope(_trimDepth, def.trimsChildren);

            const Reference &ref = resolve(def, currentCtx);

            // Bit 25 of inheritMask enables inheriting parent mesh deformations (emotedriver 0x100441e6).
            if((def.inheritMask & 0x2000000) == 0) activeChain = nullptr;

            ChainLink own;
            const bool hasOwnMeshStep = ef.hasMeshBp && (def.meshTransform != 0 || ref.isBlank) &&
                (ref.isBlank || ref.atlas) && ref.hasRect;
            if(hasOwnMeshStep) {
                own.next = activeChain;
                own.step.x = ctf.x;
                own.step.y = ctf.y;
                own.step.w = ref.width;
                own.step.h = ref.height;
                own.step.ox = ref.originX;
                own.step.oy = ref.originY;
                own.step.angle = ctf.angle;
                own.step.meshDiv = def.meshDivision;
                std::copy(std::begin(ef.meshBp), std::end(ef.meshBp), std::begin(own.step.bp));
            }
            // The innermost ancestor is applied first, matching emotedriver 0x10044c04.
            const ChainLink *childChain =
                hasOwnMeshStep && (def.meshSyncChildMask & 8) != 0 ? &own : activeChain;

            if(ref.atlas && !ref.icon.empty()) {
                Sprite s;
                s.atlasKey = &ref.src;
                s.uniqueKey = &ref.uniqueKey;
                s.destX = ctf.x;
                s.destY = ctf.y;
                s.z = ctf.z;
                s.opacity = ctf.opa;
                s.angle = ctf.angle;
                s.hasRect = ref.hasRect;
                s.left = ref.left;
                s.top = ref.top;
                s.width = ref.width;
                s.height = ref.height;
                s.originX = ref.originX;
                s.originY = ref.originY;
                s.pri = def.priority;
                s.zorder = ref.zorder;
                s.treeOrder = _treeCounter++;
                s.ownerPsb = ref.atlas->psb;
                s.stencilType = activeStencilType;
                s.trimmed = _trimDepth > 0;
                s.isTrimMask = def.isTrimFrame;
                if(def.isSclera) {
                    s.isMask = true;
                    s.stencilType = stencilOfSide;
                }
                if(hasOwnMeshStep) {
                    s.meshDiv = own.step.meshDiv;
                } else if(activeChain) {
                    const MeshDeformStep &anc = activeChain->step;
                    const float ancSum = anc.w + anc.h;
                    s.meshDiv = (ref.hasRect && ancSum > 1.0f)
                        ? std::max(4, static_cast<int>(std::lround(static_cast<float>(anc.meshDiv) *
                                                                   (ref.width + ref.height) / ancSum)))
                        : anc.meshDiv;
                }
                s.meshBegin = static_cast<int>(_steps->size());
                for(const ChainLink *l = hasOwnMeshStep ? &own : activeChain; l; l = l->next)
                    _steps->push_back(l->step);
                s.meshCount = static_cast<int>(_steps->size()) - s.meshBegin;
                out.push_back(s);
            } else if(ref.part) {
                for(const auto &v : _visited) {
                    if(*v.first == ref.src && *v.second == ref.motionKey) return; // Cycle guard
                }
                if(ref.layers) {
                    _visited.push_back({ &ref.src, &ref.motionKey });
                    walkChildren(*ref.layers, ctf, out, *ref.part, ref.params, activeStencilType,
                                 ref.eyeSide ? ref.eyeSide : activeEyeSide, childChain);
                    _visited.pop_back();
                }
            }

            // Child nodes (e.g. shirome inside mabuta, uniform overlays attached to torso/arms)
            walkChildren(def.children, ctf, out, currentCtx, params, activeStencilType,
                         activeEyeSide, childChain);
        }

        static EvaluatedFrame extractContentFields(PSB::PSBDictionary *content) {
            EvaluatedFrame ef;
            if(!content) return ef;
            ef.valid = true;
            if(auto s = getString(*content, "src")) ef.src = *s;
            if(auto i = getString(*content, "icon")) ef.icon = *i;
            if(auto coord = getList(*content, "coord")) {
                if(coord->size() >= 1) ef.dx = Transform::getListNodeFloat(coord, 0);
                if(coord->size() >= 2) ef.dy = Transform::getListNodeFloat(coord, 1);
                if(coord->size() >= 3) ef.dz = Transform::getListNodeFloat(coord, 2);
            }
            auto angV = content->find("angle");
            if(angV != content->end()) {
                if(auto n = std::dynamic_pointer_cast<PSB::PSBNumber>(angV->second)) {
                    float a = n->getFloatValue();
                    while(a > 180.0f) a -= 360.0f;
                    while(a < -180.0f) a += 360.0f;
                    ef.angle = a;
                }
            }
            auto opaV = content->find("opa");
            if(opaV != content->end()) {
                if(auto n = std::dynamic_pointer_cast<PSB::PSBNumber>(opaV->second)) {
                    float o = n->getFloatValue();
                    ef.opa = (o > 1.001f) ? o / 255.0f : o;
                }
            }
            if(auto meshD = getDict(*content, "mesh")) {
                if(auto bpL = getList(*meshD, "bp")) {
                    if(bpL->size() == 32) {
                        ef.hasMeshBp = true;
                        for(int i = 0; i < 32; ++i) {
                            ef.meshBp[i] = Transform::getListNodeFloat(bpL, i);
                        }
                    }
                }
            }
            return ef;
        }

        // Where on its frame list the node is, driven by its parameter.
        float targetTime(const Node &node, std::vector<Param> *params) {
            if(!params) return 0.0f;
            int idx = -1;
            if(node.hasParameterize) idx = node.parameterize;
            else if(params->size() == 1) idx = 0;
            if(idx < 0 || static_cast<size_t>(idx) >= params->size()) return 0.0f;
            Param &p = (*params)[idx];
            if(p.stamp == _stamp) return p.time;
            p.stamp = _stamp;
            p.time = 0.0f;
            if(p.valid && p.rangeEnd > p.rangeBegin && p.division > 0.0f) {
                float val = 0.0f;
                if(!p.id.empty()) {
                    auto it = _effVars.find(p.id);
                    if(it != _effVars.end()) val = it->second;
                }
                const float clamped = std::max(p.rangeBegin, std::min(p.rangeEnd, val));
                p.time = (clamped - p.rangeBegin) * p.division / (p.rangeEnd - p.rangeBegin);
            }
            return p.time;
        }

        static void evalNodeFrame(const Node &node, float targetTime, EvaluatedFrame &out) {
            out = EvaluatedFrame();
            // Layout group nodes (type == 2, e.g. ■下半身セット) are valid identity
            // containers even without content.
            const bool isGroup = node.type == 2;
            if(node.frames.empty()) {
                out.valid = isGroup;
                return;
            }

            const Keyframe *prev = nullptr, *next = nullptr;
            for(const auto &kf : node.frames) {
                if(kf.time <= targetTime + 0.001f) {
                    if(!prev || kf.time >= prev->time) prev = &kf;
                } else if(!next || kf.time < next->time) {
                    next = &kf;
                }
            }
            if(!prev) return;
            if(!prev->hasContent) {
                out.valid = isGroup;
                return;
            }

            out = prev->value;
            auto definesCoord = [](const Keyframe &kf) { return (kf.mask & 2) != 0 || kf.hasCoord; };
            // PSB keyframe bitmask: bit 1 (2) = coord, bit 4 (16) = angle.
            // Some slant keyframes (e.g. all_SL at t=0/t=60 with mask=16) omit coord and inherit
            // the base anchor coord from the nearest keyframe that defines it, unless the node
            // has a mask==0 neutral reset at its center.
            if(!definesCoord(*prev) && !node.hasNeutralZero) {
                const Keyframe *source = nullptr;
                for(const auto &kf : node.frames) {
                    if(kf.hasContent && definesCoord(kf) &&
                       (!source || std::abs(kf.time - prev->time) < std::abs(source->time - prev->time))) {
                        source = &kf;
                    }
                }
                if(source) {
                    out.dx = source->value.dx;
                    out.dy = source->value.dy;
                    out.dz = source->value.dz;
                }
            }

            if(prev->type == 3 && next && next->hasContent && next->time > prev->time + 0.0001f) {
                const EvaluatedFrame &to = next->value;
                // Keep prev coord when next keyframe only animates angle (e.g. all_SL t=30 -> t=60)
                const bool keepCoord = !definesCoord(*next) && definesCoord(*prev) && !node.hasNeutralZero;
                const float alpha = std::max(0.0f, std::min(1.0f, (targetTime - prev->time) / (next->time - prev->time)));
                if(!keepCoord) {
                    out.dx += (to.dx - out.dx) * alpha;
                    out.dy += (to.dy - out.dy) * alpha;
                    out.dz += (to.dz - out.dz) * alpha;
                }
                out.opa += (to.opa - out.opa) * alpha;
                float diffAngle = to.angle - out.angle;
                while(diffAngle > 180.0f) diffAngle -= 360.0f;
                while(diffAngle < -180.0f) diffAngle += 360.0f;
                out.angle += diffAngle * alpha;
                if(out.hasMeshBp || to.hasMeshBp) {
                    // meshBp holds the identity patch when a keyframe has no mesh.
                    float maxDiff = 0.0f;
                    for(int i = 0; i < 32; ++i) {
                        out.meshBp[i] += (to.meshBp[i] - out.meshBp[i]) * alpha;
                        const float idVal = static_cast<float>((i & 1) == 0 ? (i / 2) % 4 : (i / 2) / 4) / 3.0f;
                        maxDiff = std::max(maxDiff, std::abs(out.meshBp[i] - idVal));
                    }
                    out.hasMeshBp = (maxDiff > 1e-3f);
                }
                if(out.src.empty()) out.src = to.src;
                if(out.icon.empty()) out.icon = to.icon;
            }
        }

        std::vector<ModelContext> _contexts;
        std::unordered_map<const PSB::PSBDictionary *, Node> _nodes;
        std::unordered_map<const PSB::PSBList *, std::vector<Param>> _params;
        std::unordered_map<const PSB::PSBList *, std::vector<Child>> _layers;
        std::vector<Selector> _selectors;
        bool _hasSelectorFadeControl = false;
        bool _rootReady = false;
        std::string _rootMotion; // the request _root was found for
        MotionRef _root;
        std::vector<MotionRef> _fallback;
        // state of the pass that is running
        std::unordered_map<std::string, float> _effVars;
        std::vector<std::pair<const std::string *, const std::string *>> _visited;
        std::vector<MeshDeformStep> *_steps = nullptr;
        unsigned _stamp = 0;
        PSB::PSBFile *_primaryPsb = nullptr;
        std::string _primaryKey;
        PSB::PSBDictionary *_model = nullptr;
        std::unordered_map<std::string, AtlasInfo> _atlasInfo;
        std::vector<std::string> _atlasKeys;
        float _scale = 1.0f;
        int _canvasW = 320;
        int _canvasH = 432;
        int _treeCounter = 0;
        int _trimDepth = 0; // > 0 while walking what the trimming frame cuts
    };

} // namespace motion
