//
// How to draw pictures that shapes cut (EmotePose::clips) with few changes of the picture
// that is drawn to: neighbours with the same shape are drawn apart once, multiplied by the
// shape and laid on what is below them.
//
#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

#include "EmotePose.h"

namespace motion::core {

    struct EmoteBox {
        int left = 0, top = 0, right = 0, bottom = 0;
        bool empty() const { return left >= right || top >= bottom; }
        EmoteBox in(const EmoteBox &o) const {
            return { std::max(left, o.left), std::max(top, o.top), std::min(right, o.right), std::min(bottom, o.bottom) };
        }
        EmoteBox with(const EmoteBox &o) const {
            return { std::min(left, o.left), std::min(top, o.top), std::max(right, o.right), std::max(bottom, o.bottom) };
        }
    };

    struct EmoteCut {
        size_t first = 0, last = 0;  // what lies between and shows belongs to it, too
        std::vector<int> clips;      // several only when their shapes lie apart
        EmoteBox box;
        std::vector<EmoteCut> inner; // clips within these clips
        bool holds(size_t i) const { return i >= first && i <= last; }
    };

    class EmoteCutter {
    public:
        // boxes: around the shape of each clip. An empty one hides what is inside of it.
        EmoteCutter(const std::vector<EmoteClip> &clips, std::vector<EmoteBox> boxes)
            : _clips(clips), _boxes(std::move(boxes)), _paths(clips.size()) {
            for(size_t c = 0; c < clips.size(); ++c) {
                for(int at = static_cast<int>(c); at >= 0; at = clips[at].parent) _paths[c].insert(_paths[c].begin(), at);
            }
        }

        // from the outermost clip to the one of the piece
        const std::vector<int> &path(int clip) const { return _paths[static_cast<size_t>(clip)]; }
        const EmoteBox &box(int clip) const { return _boxes[static_cast<size_t>(clip)]; }

        bool hidden(int clip) const {
            if(clip < 0) return false;
            for(int c : path(clip)) {
                if(_clips[c].bounded() && _boxes[c].empty()) return true;
            }
            return false;
        }

        // clipOf: the clip of each piece, -1 without. shown: whether it is drawn at all.
        // single: every piece is cut apart from the others. Where a shape is half transparent, pieces that lie on each other
        // look different when they are cut together.
        std::vector<EmoteCut> split(const std::vector<int> &clipOf, const std::vector<char> &shown, const EmoteBox &area, bool single = false) {
            _single = single;
            return clipOf.empty() ? std::vector<EmoteCut>() : split(clipOf, shown, 0, clipOf.size() - 1, 0, area);
        }

    private:
        std::vector<EmoteCut> split(const std::vector<int> &clipOf, const std::vector<char> &shown, size_t first,
                                    size_t last, size_t level, const EmoteBox &area) const {
            std::vector<EmoteCut> out;
            bool open = false, deeper = false;
            for(size_t i = first; i <= last; ++i) {
                if(!shown[i]) continue;
                if(clipOf[i] < 0 || path(clipOf[i]).size() <= level) {
                    open = false;
                    continue;
                }
                const auto &way = path(clipOf[i]);
                const int clip = way[level];
                const bool leaf = way.size() == level + 1;
                deeper = deeper || !leaf;
                if(open && has(out.back().clips, clip)) {
                    out.back().last = i;
                    continue;
                }
                EmoteBox b = area;
                if(_clips[clip].bounded()) b = b.in(box(clip));
                for(size_t k = 0; k < level; ++k) {
                    if(_clips[way[k]].bounded()) b = b.in(box(way[k]));
                }
                if(open && leaf && apart(out.back(), clip)) {
                    out.back().clips.push_back(clip);
                    out.back().last = i;
                    out.back().box = out.back().box.with(b);
                    continue;
                }
                EmoteCut c;
                c.first = c.last = i;
                c.clips.push_back(clip);
                c.box = b;
                out.push_back(std::move(c));
                open = !_single;
            }
            for(EmoteCut &c : out) {
                if(deeper) c.inner = split(clipOf, shown, c.first, c.last, level + 1, c.box);
            }
            return out;
        }
        static bool has(const std::vector<int> &list, int v) { return std::find(list.begin(), list.end(), v) != list.end(); }
        bool apart(const EmoteCut &cut, int clip) const {
            if(!_clips[clip].bounded()) return false;
            for(int c : cut.clips) {
                if(!_clips[c].bounded() || !box(c).in(box(clip)).empty()) return false;
            }
            return true;
        }

        const std::vector<EmoteClip> &_clips;
        std::vector<EmoteBox> _boxes;
        std::vector<std::vector<int>> _paths;
        bool _single = false;
    };

} // namespace motion::core
