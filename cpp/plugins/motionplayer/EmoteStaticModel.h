//
// EmoteStaticModel.h — Phase-1 static renderer for E-mote character
// models inside krkr2_next's motionplayer plugin.
//
// Parses an E-mote model PSB (body/head/face parts, motion timelines,
// texture atlases) and produces a flat, z-sorted sprite list that
// Player::draw can composite onto a Kirikiri layer via operateRect.
//
// Port of the reference Python implementation
// (mobile/emote_static_render.py) to the engine's PSB tree API.
//
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

#include "psbfile/PSBFile.h"
#include "psbfile/PSBValue.h"
#include "tjs.h"

namespace motion {

    class EmoteStaticModel {
    public:
        struct Sprite {
            std::string atlasKey;   // "tex", "tex#000", ...
            std::string iconId;     // atlas rect id ("0023", ...)
            float destX = 0;        // model-space anchor position
            float destY = 0;
            float opacity = 1.0f;
            float angle = 0.0f;
            int pri = 0;            // objTriPriority
            int zorder = 0;         // icon metadata.zorder
            int treeOrder = 0;      // stable DFS counter
        };

        struct AtlasInfo {
            std::string texturePixelId;     // "#resource#N"
            int width = 0;
            int height = 0;
        };

        bool parse(PSB::PSBFile *psb) {
            if(!psb) return false;
            auto rootConst = psb->getObjects();
            if(!rootConst) return false;
            auto root = std::const_pointer_cast<PSB::PSBDictionary>(rootConst);

            auto object = getDict(*root, "object");
            auto source = getDict(*root, "source");
            if(!object || !source) return false; // not an E-mote model

            // metadata.scale (global model scale, typically 0.4/0.5)
            float modelScale = 1.0f;
            if(auto meta = getDict(*root, "metadata")) {
                modelScale = getNumber(*meta, "scale", 1.0f);
            }
            _scale = modelScale;

            // atlas tables: source.<key> = { icon: {id: {left,top,w,h,ox,oy}}, texture: {...} }
            _atlasKeys.clear();
            for(auto &[key, val] : *source) {
                auto atlasDict = std::dynamic_pointer_cast<PSB::PSBDictionary>(val);
                if(!atlasDict) continue;
                AtlasInfo info;
                auto texDict = getDict(*atlasDict, "texture");
                if(texDict) {
                    info.width = (int)getNumber(*texDict, "width", 0);
                    info.height = (int)getNumber(*texDict, "height", 0);
                    if(auto pixel = getString(*texDict, "pixel"))
                        info.texturePixelId = *pixel;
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

        // Walk all part models and collect the neutral-pose sprite list.
        // partOrder: body first, then head (back hair), face last so
        // facial features composite on top of the back hair.
        void collectSprites(std::vector<Sprite> &out) {
            if(!_model) return;
            auto object = getDict(*_model, "object");
            if(!object) return;

            std::vector<std::string> order;
            for(auto &[name, val] : *object) {
                if(name == "all_parts" || name == "parts_add" || name == "test")
                    continue;
                order.push_back(name);
            }
            std::stable_sort(order.begin(), order.end(), [](const std::string &a,
                                                            const std::string &b) {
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

            _treeCounter = 0;
            for(auto &name : order) {
                auto part = getDict(*object, name);
                if(!part) continue;
                auto motion = getDict(*part, "motion");
                if(!motion) continue;

                std::vector<std::string> tlKeys;
                for(auto &[tk, tv] : *motion) {
                    if(getDict(*motion, tk))
                        tlKeys.push_back(tk);
                }
                bool multiGroup = tlKeys.size() > 2;

                if(multi_group_filter(name)) {
                    for(auto &tk : tlKeys) {
                        if(skip_face_group(tk)) continue;
                        auto z = getDict(*motion, tk);
                        if(!z) continue;
                        // neutral variant: minimal parameterize per group
                        std::vector<PSB::PSBDictionary *> nodes;
                        int minPz = collectMinPz(z);
                        collectNeutralNodes(z, minPz, nodes);
                        for(auto node : nodes)
                            walkNode(node, Transform(), out, name);
                    }
                } else {
                    const std::string *best = nullptr;
                    int bestCount = -1;
                    for(auto &tk : tlKeys) {
                        auto z = getDict(*motion, tk);
                        if(!z) continue;
                        int c = countNodes(z);
                        if(c > bestCount) {
                            bestCount = c;
                            best = &tk;
                        }
                    }
                    if(best) {
                        auto z = getDict(*motion, *best);
                        if(z) {
                            if(auto layers = getList(*z, "layer")) {
                                for(auto &rl : *layers) {
                                    if(auto d = asDict(rl))
                                        walkNode(d.get(), Transform(), out, name);
                                }
                            }
                        }
                    }
                }
            }

            // z-sort: (objTriPriority, icon zorder, tree order)
            std::stable_sort(out.begin(), out.end(),
                             [](const Sprite &a, const Sprite &b) {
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

        // icon rect lookup: returns true + fills rect fields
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
        struct Transform {
            float x = 0, y = 0, angle = 0, opa = 1.0f;

            Transform child(PSB::PSBDictionary *content) const {
                Transform t;
                t.x = x;
                t.y = y;
                t.angle = angle;
                t.opa = opa;
                if(content) {
                    if(auto coord = getList(*content, "coord")) {
                        if(coord->size() >= 2) {
                            t.x += getListNodeFloat(coord, 0);
                            t.y += getListNodeFloat(coord, 1);
                        }
                    }
                    auto angV = content->find("angle");
                    if(angV != content->end()) {
                        if(auto n = std::dynamic_pointer_cast<PSB::PSBNumber>(angV->second))
                            t.angle += n->getFloatValue();
                    }
                    auto opaV = content->find("opa");
                    if(opaV != content->end()) {
                        if(auto n = std::dynamic_pointer_cast<PSB::PSBNumber>(opaV->second)) {
                            float o = n->getFloatValue();
                            t.opa *= (o > 1.0f) ? o / 255.0f : o;
                        }
                    }
                }
                return t;
            }

            static float getListNodeFloat(PSB::PSBList *list, int idx) {
                auto v = (*list)[idx];
                if(!v) return 0;
                auto n = std::dynamic_pointer_cast<PSB::PSBNumber>(v);
                return n ? n->getFloatValue() : 0;
            }
        };

        static bool multi_group_filter(const std::string &partName) {
            // face_parts has one timeline per feature group
            return partName == "face_parts";
        }

        static bool skip_face_group(const std::string &tl) {
            // skip talk/blink animation timelines
            if(tl.find("\xE3\x83\x91\xE3\x82\xAF") != std::string::npos) // パク
                return true;
            if(tl.rfind("\xE3\x83\x8F\xE3\x82\xA4", 0) == 0) // ハイ...
                return true;
            // mouth: keep only the neutral base group (口_基礎/基底)
            if(tl.rfind("\xE5\x8F\xA3_", 0) == 0) { // 口_
                bool isBase = tl.find("\xE5\x9F\xBA\xE7\xA4\x8E") != std::string::npos // 基礎
                    || tl.find("\xE5\x9F\xBA\xE5\xBA\x95") != std::string::npos;       // 基底
                if(!isBase) return true;
            }
            return false;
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

        static int collectMinPz(PSB::PSBDictionary *timeline) {
            // minimal parameterize among tex-bearing nodes
            int minPz = -1;
            std::vector<PSB::PSBDictionary *> stack{timeline};
            while(!stack.empty()) {
                auto *n = stack.back();
                stack.pop_back();
                bool hasTex = false;
                if(auto fl = getList(*n, "frameList")) {
                    for(auto &fr : *fl) {
                        auto fd = asDict(fr);
                        if(!fd) continue;
                        auto src = getString(*fd, "src");
                        if(src && *src != "blank") {
                            hasTex = true;
                            break;
                        }
                    }
                }
                if(hasTex) {
                    auto pzV = n->find("parameterize");
                    int pz = 0;
                    if(pzV != n->end()) {
                        if(auto num = std::dynamic_pointer_cast<PSB::PSBNumber>(pzV->second))
                            pz = (int)num->getFloatValue();
                    }
                    if(minPz < 0 || pz < minPz) minPz = pz;
                }
                if(auto children = getList(*n, "children")) {
                    for(auto &c : *children) {
                        if(auto d = asDict(c)) stack.push_back(d.get());
                    }
                }
            }
            return minPz;
        }

        static void collectNeutralNodes(PSB::PSBDictionary *timeline, int minPz,
                                        std::vector<PSB::PSBDictionary *> &out) {
            std::vector<PSB::PSBDictionary *> stack{timeline};
            while(!stack.empty()) {
                auto n = stack.back();
                stack.pop_back();
                bool hasTex = false;
                if(auto fl = getList(*n, "frameList")) {
                    for(auto &fr : *fl) {
                        auto fd = asDict(fr);
                        if(!fd) continue;
                        auto src = getString(*fd, "src");
                        if(src && *src != "blank") {
                            hasTex = true;
                            break;
                        }
                    }
                }
                if(hasTex) {
                    auto pzV = n->find("parameterize");
                    int pz = 0;
                    if(pzV != n->end()) {
                        if(auto num = std::dynamic_pointer_cast<PSB::PSBNumber>(pzV->second))
                            pz = (int)num->getFloatValue();
                    }
                    if(pz == minPz) out.push_back(n);
                }
                if(auto children = getList(*n, "children")) {
                    for(auto &c : *children) {
                        if(auto d = asDict(c)) stack.push_back(d.get());
                    }
                }
            }
        }

        void walkNode(PSB::PSBDictionary *node, const Transform &tf,
                      std::vector<Sprite> &out, const std::string &partName) {
            PSB::PSBDictionary *content = get_frame_content(node);
            Transform ctf = tf.child(content);

            if(content) {
                auto srcV = getString(*content, "src");
                if(srcV && srcV->rfind("tex", 0) == 0) {
                    // direct atlas sprite: src = atlas key ("tex"/"tex#N"),
                    // icon = rect id inside that atlas
                    auto iconV = getString(*content, "icon");
                    if(iconV && !iconV->empty()) {
                        Sprite s;
                        s.atlasKey = *srcV;
                        s.iconId = *iconV;
                        s.destX = ctf.x;
                        s.destY = ctf.y;
                        s.opacity = ctf.opa;
                        s.angle = ctf.angle;
                        s.pri = (int)getNumber(*node, "objTriPriority", 0);
                        s.zorder = 0;
                        // real zorder from the icon table
                        auto srcDict = getDict(*_model, "source");
                        if(srcDict) {
                            auto atlasDict = getDict(*srcDict, s.atlasKey);
                            if(atlasDict) {
                                auto icons = getDict(*atlasDict, "icon");
                                if(icons) {
                                    if(auto iconDict = getDict(*icons, s.iconId)) {
                                        if(auto md = getDict(*iconDict, "metadata"))
                                            s.zorder = (int)getNumber(*md, "zorder", 0);
                                    }
                                }
                            }
                        }
                        out.push_back(s);
                        _treeCounter++;
                        (void)partName;
                    }
                    return;
                }
                // nested part refs (src == "face_parts" etc.) are Phase 2
                if(srcV && *srcV != "blank") return;
            }

            if(auto children = getList(*node, "children")) {
                for(auto &c : *children) {
                    if(auto d = asDict(c)) walkNode(d.get(), ctf, out, partName);
                }
            }
        }

        static int iconZorderHint(const std::string &icon) {
            (void)icon;
            return 0; // unused - real zorder resolved from the icon table
        }

        static PSB::PSBDictionary *get_frame_content(PSB::PSBDictionary *node) {
            auto fl = getList(*node, "frameList");
            if(!fl) return nullptr;
            PSB::PSBDictionary *best = nullptr;
            float bestTime = 1e30f;
            for(auto &fr : *fl) {
                auto fd = asDict(fr);
                if(!fd) continue;
                float t = 1e30f;
                auto tV = fd->find("time");
                if(tV != fd->end()) {
                    if(auto n = std::dynamic_pointer_cast<PSB::PSBNumber>(tV->second))
                        t = n->getFloatValue();
                }
                auto content = getDict(*fd, "content");
                if(!content) continue;
                if(t < bestTime) {
                    bestTime = t;
                    best = content;
                }
                if(t == 0) break;
            }
            return best;
        }

        PSB::PSBDictionary *_model = nullptr;
        std::unordered_map<std::string, AtlasInfo> _atlasInfo;
        std::vector<std::string> _atlasKeys;
        float _scale = 1.0f;
        int _canvasW = 320;
        int _canvasH = 432;
        int _treeCounter = 0;
    };

} // namespace motion
