//
// EmoteMesh.h — geometry of one E-mote picture: the points that the model gives it as a
// triangle list over its rectangle in the texture.
//
// The geometry is kept between frames. Most parts of a character rest while a few move, so
// a part is only made again when its points changed.
//
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "EmoteGpuCompositor.h"
#include "core/EmotePose.h"

namespace motion {

    class EmoteMesh {
    public:
        struct Texels {
            int left = 0, top = 0, width = 0, height = 0;
            bool operator==(const Texels &o) const {
                return left == o.left && top == o.top && width == o.width && height == o.height;
            }
        };

        // Where the model lies on the target.
        struct Place {
            double xx = 1.0, xy = 0.0, yx = 0.0, yy = 1.0, x = 0.0, y = 0.0;
            tTVPPointD of(double px, double py) const { return { xx * px + yx * py + x, xy * px + yy * py + y }; }
            bool operator==(const Place &o) const {
                return xx == o.xx && xy == o.xy && yx == o.yx && yy == o.yy && x == o.x && y == o.y;
            }
        };

        EmoteTriangles tris; // model space, or the target when update() had a place -> atlas texels
        double minX = 0, minY = 0, maxX = 0, maxY = 0;
        uint64_t revision = 0; // another number for every other geometry

        bool empty() const { return tris.dst.empty(); }

        // Returns whether the geometry changed.
        bool update(const core::EmotePiece &piece, const Texels &texels, const Place *place = nullptr) {
            const int nx = piece.columns(), ny = piece.rows();
            const size_t count = static_cast<size_t>(nx + 1) * (ny + 1);
            _next.resize(count);
            for(int j = 0, n = 0; j <= ny; ++j) {
                for(int i = 0; i <= nx; ++i, ++n) {
                    _next[n] = piece.point(i, j);
                    if(!place) continue;
                    const auto p = place->of(_next[n].x, _next[n].y);
                    _next[n] = { p.x, p.y };
                }
            }
            const bool sameTexels = nx == _nx && ny == _ny && texels == _texels;
            if(revision && sameTexels && std::memcmp(_next.data(), _points.data(), count * sizeof(core::MotionPoint)) == 0)
                return false;
            static uint64_t revisions = 0;
            revision = ++revisions;
            _points.swap(_next);

            minX = maxX = _points[0].x;
            minY = maxY = _points[0].y;
            bool drawn = true;
            for(const auto &p : _points) {
                // The original has places that are no numbers, too, and shows nothing there.
                drawn = drawn && std::isfinite(p.x) && std::isfinite(p.y);
                minX = std::min(minX, p.x);
                maxX = std::max(maxX, p.x);
                minY = std::min(minY, p.y);
                maxY = std::max(maxY, p.y);
            }
            if(!drawn) {
                tris.clear();
                _nx = _ny = 0;
                return true;
            }
            emitTriangles(nx, ny, texels, sameTexels);
            return true;
        }

    private:
        void emitTriangles(int nx, int ny, const Texels &texels, bool sameTexels) {
            const size_t count = static_cast<size_t>(nx + 1) * (ny + 1);
            tris.dst.resize(count);
            for(size_t i = 0; i < count; ++i) tris.dst[i] = tTVPPointD{ _points[i].x, _points[i].y };
            if(sameTexels) return;
            tris.src.resize(count);
            for(int j = 0, n = 0; j <= ny; ++j) {
                for(int i = 0; i <= nx; ++i, ++n) {
                    tris.src[n].x = texels.left + static_cast<double>(i) / nx * texels.width;
                    tris.src[n].y = texels.top + static_cast<double>(j) / ny * texels.height;
                }
            }
            // two triangles for a cell, as in EmoteTriangles::addQuad(); a grid has at most 52 x 52 points
            tris.index.resize(static_cast<size_t>(nx) * ny * 6);
            tjs_uint16 *to = tris.index.data();
            for(int j = 0; j < ny; ++j) {
                for(int i = 0; i < nx; ++i) {
                    const auto a = static_cast<tjs_uint16>(j * (nx + 1) + i), b = static_cast<tjs_uint16>(a + nx + 1);
                    for(const int k : { a + 0, a + 1, b + 0, a + 1, b + 0, b + 1 }) *to++ = static_cast<tjs_uint16>(k);
                }
            }
            _nx = nx;
            _ny = ny;
            _texels = texels;
        }

        std::vector<core::MotionPoint> _points, _next;
        int _nx = 0, _ny = 0;
        Texels _texels;
    };

} // namespace motion
