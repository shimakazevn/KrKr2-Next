//
// What a model shows at this moment, for the renderer: its pictures from the lowest to the
// uppermost, and the shapes that cut some of them.
//
#pragma once

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <unordered_map>
#include <utility>
#include <vector>

#include "MotionPlayer.h"

namespace motion::core {

    struct EmotePiece {
        const MotionPlayer::Node *node = nullptr;
        const std::string *file = nullptr; // that holds the picture
        int clip = -1;                     // of EmotePose::clips
        uint32_t opacity = 0;
        const MotionLibrary::Picture &picture() const { return node->picture; }
        int blend() const { return node->current().blend & 0xFF0F; }
        double blendParam() const { return node->current().blendParam; }

        // The picture as a grid of (columns + 1) * (rows + 1) points, row by row.
        int columns() const { return node->mesh.empty() ? 1 : node->divX; }
        int rows() const { return node->mesh.empty() ? 1 : node->divY; }
        MotionPoint point(int column, int row) const {
            if(!node->mesh.empty()) return node->mesh[static_cast<size_t>(row) * (node->divX + 1) + column];
            return node->corner[row ? (column ? 2 : 3) : column];
        }
    };

    // Shows what it cuts only inside, or only outside, of the pictures of its masks.
    struct EmoteClip {
        std::vector<int> masks; // of EmotePose::pieces
        bool outside = false;
        int parent = -1; // cuts the same pieces, too
        bool operator==(const EmoteClip &o) const {
            return masks == o.masks && outside == o.outside && parent == o.parent;
        }
    };

    class EmotePose {
    public:
        std::vector<EmotePiece> pieces;
        std::vector<EmoteClip> clips;

        void take(MotionPlayer &model) {
            model.makeGrids();
            pieces.clear();
            clips.clear();
            _items.clear();
            _ranges.clear();
            _clipOf.clear();
            model.drawItems(_items, &_ranges);
            // 0x1008c3c0: by depth; what is equally deep stays in the order of the priorities
            _sorted.resize(_items.size());
            std::iota(_sorted.begin(), _sorted.end(), size_t{ 0 });
            std::stable_sort(_sorted.begin(), _sorted.end(),
                             [&](size_t a, size_t b) { return _items[a].node->now.z < _items[b].node->now.z; });
            _place.resize(_items.size());
            for(size_t i = 0; i < _sorted.size(); ++i) {
                const auto &item = _items[_sorted[i]];
                _place[_sorted[i]] = static_cast<int>(i);
                pieces.push_back({ item.node, item.file, -1, item.node->now.opacity });
            }
            for(size_t i = 0; i < pieces.size(); ++i) pieces[i].clip = clip(pieces[i].node->stencil);
        }

    private:
        int clip(const MotionPlayer::Node *stencil) {
            if(!stencil) return -1;
            const auto known = _clipOf.find(stencil);
            if(known != _clipOf.end()) return known->second;
            EmoteClip c;
            c.outside = (stencil->stencilType & 3) == 2;
            for(const MotionPlayer::Node *m : stencil->masks) {
                const auto r = _ranges.find(m);
                if(r == _ranges.end()) continue; // not visible now
                for(size_t i = r->second.first; i < r->second.second; ++i) c.masks.push_back(_place[i]);
            }
            c.parent = clip(stencil->stencil);
            const int index = static_cast<int>(clips.size());
            clips.push_back(std::move(c));
            _clipOf[stencil] = index;
            return index;
        }

        std::vector<MotionPlayer::Item> _items;
        std::vector<size_t> _sorted; // items by depth
        std::vector<int> _place;     // of an item in pieces
        std::unordered_map<const MotionPlayer::Node *, std::pair<size_t, size_t>> _ranges;
        std::unordered_map<const MotionPlayer::Node *, int> _clipOf;
    };

} // namespace motion::core
