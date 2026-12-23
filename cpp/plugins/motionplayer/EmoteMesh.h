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

        EmoteTriangles tris; // model space -> atlas texels
        double minX = 0, minY = 0, maxX = 0, maxY = 0;
        uint64_t revision = 0; // another number for every other geometry

        bool empty() const { return tris.dst.empty(); }

        // Returns whether the geometry changed.
        bool update(const core::EmotePiece &piece, const Texels &texels) {
            const int nx = piece.columns(), ny = piece.rows();
            const size_t count = static_cast<size_t>(nx + 1) * (ny + 1);
            _next.resize(count);
            for(int j = 0, n = 0; j <= ny; ++j) {
                for(int i = 0; i <= nx; ++i, ++n) _next[n] = piece.point(i, j);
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
            // Corner offsets of the two triangles of a cell, as in EmoteTriangles::addQuad().
            static constexpr int cx[6] = { 0, 1, 0, 1, 0, 1 };
            static constexpr int cy[6] = { 0, 0, 1, 0, 1, 1 };
            const size_t count = static_cast<size_t>(nx) * ny * 6;
            tris.dst.resize(count);
            tris.src.resize(count);
            tTVPPointD *d = tris.dst.data(), *t = tris.src.data();
            for(int j = 0; j < ny; ++j) {
                for(int i = 0; i < nx; ++i, d += 6) {
                    for(int k = 0; k < 6; ++k) {
                        const auto &p = _points[static_cast<size_t>(j + cy[k]) * (nx + 1) + i + cx[k]];
                        d[k].x = p.x;
                        d[k].y = p.y;
                    }
                }
            }
            if(sameTexels) return;
            for(int j = 0; j < ny; ++j) {
                for(int i = 0; i < nx; ++i, t += 6) {
                    for(int k = 0; k < 6; ++k) {
                        t[k].x = texels.left + static_cast<double>(i + cx[k]) / nx * texels.width;
                        t[k].y = texels.top + static_cast<double>(j + cy[k]) / ny * texels.height;
                    }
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
