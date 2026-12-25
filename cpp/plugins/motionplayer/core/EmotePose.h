//
// What a model shows at this moment, for the renderer: its pictures from the lowest to the
// uppermost, and the shapes that cut some of them.
//
#pragma once

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <utility>
#include <vector>

#include "MotionPlayer.h"
#include "MotionSort.h"

namespace motion::core {

    // What pieces and clips mean, for whoever draws them. Goes up when a field changes its meaning, or when one comes that must not be
    // left out; a renderer that was not looked over then does not compile.
    inline constexpr int kDrawListVersion = 1;

    struct EmotePiece {
        const MotionPlayer::Node *node = nullptr;
        const std::string *file = nullptr; // that holds the picture
        int clip = -1;                     // of EmotePose::clips
        uint32_t opacity = 0;
        std::array<uint32_t, 4> color{};   // of the corners, clockwise from the upper left one
        bool prior = false;                // "priorDraw" of the layer or of one around it
        // The value of a channel that changes nothing, 0x10025950
        uint32_t neutral() const { return (node->current().blend & 0xF0) == 0x10 ? 0x80 : 0xFF; }
        bool colored() const {
            const uint32_t same = neutral() == 0x80 ? 0xFF808080u : 0xFFFFFFFFu;
            return std::any_of(color.begin(), color.end(), [same](uint32_t c) { return c != same; });
        }
        const MotionLibrary::Picture &picture() const { return node->picture; }
        int blend() const { return node->current().blend & 0xFF0F; }
        double blendParam() const { return node->current().blendParam; }
        // For two eyes the picture shrinks or grows towards the point where the eye is, 0x100496b0
        double scale = 1.0;
        MotionPoint shift;

        // The picture as a grid of (columns + 1) * (rows + 1) points, row by row.
        int columns() const { return !node->mesh.empty() ? node->divX : !node->bent.empty() ? node->bentX : 1; }
        int rows() const { return !node->mesh.empty() ? node->divY : !node->bent.empty() ? node->bentY : 1; }
        MotionPoint point(int column, int row) const {
            const MotionPoint &p = !node->mesh.empty() ? node->mesh[static_cast<size_t>(row) * (node->divX + 1) + column]
                : !node->bent.empty() ? node->bent[static_cast<size_t>(row) * (node->bentX + 1) + column]
                                                       : node->corner[row ? (column ? 2 : 3) : column];
            return scale == 1.0 ? p : MotionPoint{ p.x * scale + shift.x, p.y * scale + shift.y };
        }
    };

    // Shows what it cuts only inside, or only outside, of the pictures of its masks.
    struct EmoteClip {
        std::vector<int> masks; // of EmotePose::pieces
        bool outside = false;
        // The alpha m of the shape, or 1 - m when it is reversed, counts as m * scale + offset. That can be more than
        // nothing where the shape is not, so its bounds say nothing.
        bool ramped = false, reversed = false;
        float scale = 1.0f, offset = 0.0f;
        int parent = -1; // cuts the same pieces, too
        bool bounded() const { return !outside && !ramped; } // nothing shows beyond the shape
        bool operator==(const EmoteClip &o) const {
            return masks == o.masks && outside == o.outside && parent == o.parent && ramped == o.ramped && reversed == o.reversed &&
                scale == o.scale && offset == o.offset;
        }
    };

    class EmotePose {
    public:
        std::vector<EmotePiece> pieces;
        std::vector<EmoteClip> clips;

        void take(MotionPlayer &model) {
            model.makeGrids();
            pieces.clear();
            for(auto &c : clips) { // keep their memory
                c.masks.clear();
                _spare.push_back(std::move(c.masks));
            }
            clips.clear();
            _items.clear();
            _ranges.clear();
            _clipOf.clear();
            model.drawItems(_items, &_ranges);
            // 0x1008c3c0: by depth; what is equally deep stays in the order of the priorities
            _sorted.resize(_items.size());
            std::iota(_sorted.begin(), _sorted.end(), size_t{ 0 });
            motionSort(_sorted, _sorting, [&](size_t a, size_t b) { return _items[a].node->now.z < _items[b].node->now.z; });
            _place.resize(_items.size());
            for(size_t i = 0; i < _sorted.size(); ++i) {
                const auto &item = _items[_sorted[i]];
                _place[_sorted[i]] = static_cast<int>(i);
                pieces.push_back({ item.node, item.file, -1, item.node->now.opacity, item.color, item.prior });
            }
            for(size_t i = 0; i < _sorted.size(); ++i) {
                const int index = clip(pieces[i].node->stencil, pieces[i].file); // may add to pieces
                pieces[i].clip = index;
            }
        }

    private:
        // Only the inside (1) and the outside (2) cut; 0 and 3 do nothing. A layer of type 12 cuts by its own picture, if that is not
        // an empty one, and with bit 4 by those that it names as well; without either, and below an empty picture, nothing is cut.
        static bool cuts(const MotionPlayer::Node &s) {
            const int way = s.stencilWay() & 3;
            if(way != 1 && way != 2) return false;
            return (s.type == MotionPlayer::Stencil && (s.stencilWay() & 4)) || (s.picture.valid && !s.picture.blank);
        }
        int clip(const MotionPlayer::Node *stencil, const std::string *file) {
            while(stencil && !cuts(*stencil)) stencil = stencil->stencil;
            if(!stencil) return -1;
            for(const auto &known : _clipOf) {
                if(known.first == stencil) return known.second;
            }
            EmoteClip c;
            if(!_spare.empty()) {
                c.masks = std::move(_spare.back());
                _spare.pop_back();
            }
            c.outside = (stencil->stencilWay() & 3) == 2;
            c.ramped = stencil->fade;
            if(c.ramped) c.scale = static_cast<float>(stencil->fadeScale), c.offset = static_cast<float>(stencil->fadeOffset);
            for(const MotionPlayer::Node *m : stencil->masks) {
                const auto *r = MotionPlayer::rangeOf(_ranges, m);
                if(!r) continue; // not visible now
                for(size_t i = r->first; i < r->last; ++i) c.masks.push_back(_place[i]);
            }
            if(stencil->type == MotionPlayer::Stencil && stencil->picture.valid && !stencil->picture.blank) {
                c.masks.push_back(static_cast<int>(pieces.size())); // it is not drawn itself, so without opacity
                pieces.push_back({ stencil, file, -1, 0, stencil->color, false });
            }
            c.parent = clip(stencil->stencil, file);
            const int index = static_cast<int>(clips.size());
            clips.push_back(std::move(c));
            _clipOf.push_back({ stencil, index });
            return index;
        }

        std::vector<MotionPlayer::Item> _items;
        std::vector<size_t> _sorted, _sorting; // items by depth
        std::vector<int> _place;     // of an item in pieces
        std::vector<MotionPlayer::Range> _ranges;
        std::vector<std::pair<const MotionPlayer::Node *, int>> _clipOf;
        std::vector<std::vector<int>> _spare;
    };

} // namespace motion::core
