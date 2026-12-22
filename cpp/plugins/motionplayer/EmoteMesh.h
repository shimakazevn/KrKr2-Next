//
// EmoteMesh.h — geometry of one E-mote sprite: its atlas rectangle as a triangle
// grid, rotated and bent by the bezier patches of the sprite and its ancestors.
//
// The geometry is kept between frames. Most parts of a character rest while a
// few move, so a part is only computed again when one of its inputs changed.
//
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "EmoteGpuCompositor.h"
#include "EmoteStaticModel.h"

namespace motion {

    class EmoteMesh {
    public:
        struct Input {
            float x = 0, y = 0;             // anchor in model space
            float originX = 0, originY = 0; // anchor inside the picture
            float angle = 0;                // degrees
            int sx = 0, sy = 0, width = 0, height = 0; // atlas rectangle
            int meshDiv = 20;

            bool operator==(const Input &o) const {
                return x == o.x && y == o.y && originX == o.originX && originY == o.originY &&
                    angle == o.angle && sx == o.sx && sy == o.sy && width == o.width &&
                    height == o.height && meshDiv == o.meshDiv;
            }
        };
        using Step = EmoteStaticModel::MeshDeformStep;

        EmoteTriangles tris; // model space -> atlas texels
        double minX = 0, minY = 0, maxX = 0, maxY = 0;

        // Returns whether the geometry changed. steps: innermost first.
        bool update(const Input &in, const Step *steps, size_t stepCount) {
            // Step consists of 4-byte members only, so there is no padding.
            static_assert(sizeof(Step) == 40 * 4, "compare the members instead");
            if(_valid && in == _in && stepCount == _steps.size() &&
               (stepCount == 0 || std::memcmp(steps, _steps.data(), stepCount * sizeof(Step)) == 0)) {
                return false;
            }
            _in = in;
            _steps.assign(steps, steps + stepCount);
            _valid = true;

            int nx = 1, ny = 1;
            if(stepCount) {
                const double div = std::max(4, in.meshDiv);
                const double sum = static_cast<double>(in.width) + in.height;
                nx = std::max(2, std::min(kMaxCells, static_cast<int>(std::lround(div * in.width / sum))));
                ny = std::max(2, std::min(kMaxCells, static_cast<int>(std::lround(div * in.height / sum))));
            }
            deform(nx, ny);
            emitTriangles(nx, ny);
            return true;
        }

    private:
        static constexpr int kMaxCells = 24;
        static constexpr int kMaxPoints = (kMaxCells + 1) * (kMaxCells + 1);

        static double radians(float degrees) {
            return std::abs(degrees) > 0.01f ? degrees * (M_PI / 180.0) : 0.0;
        }

        // Exact 4x4 Bicubic Bezier patch evaluation matching emotedriver.dll (0x10059a71),
        // written so that the compiler can work on several points at once.
        static void bend(const Step &st, float *__restrict px, float *__restrict py, int n) {
            const double r = radians(st.angle);
            const float c = static_cast<float>(std::cos(r)), s = static_cast<float>(std::sin(r));
            const float x0 = st.x, y0 = st.y, ox = st.ox, oy = st.oy, w = st.w, h = st.h;
            const float iw = 1.0f / w, ih = 1.0f / h;
            float bp[32];
            std::memcpy(bp, st.bp, sizeof(bp));
            for(int i = 0; i < n; ++i) {
                const float dx = px[i] - x0, dy = py[i] - y0;
                const float u = (dx * c + dy * s + ox) * iw, v = (dy * c - dx * s + oy) * ih;
                const float u1 = 1.0f - u, v1 = 1.0f - v;
                const float a0 = u1 * u1 * u1, a1 = 3.0f * u1 * u1 * u, a2 = 3.0f * u1 * u * u, a3 = u * u * u;
                const float b0 = v1 * v1 * v1, b1 = 3.0f * v1 * v1 * v, b2 = 3.0f * v1 * v * v, b3 = v * v * v;
                const float bu = b0 * (a0 * bp[0] + a1 * bp[2] + a2 * bp[4] + a3 * bp[6]) +
                    b1 * (a0 * bp[8] + a1 * bp[10] + a2 * bp[12] + a3 * bp[14]) +
                    b2 * (a0 * bp[16] + a1 * bp[18] + a2 * bp[20] + a3 * bp[22]) +
                    b3 * (a0 * bp[24] + a1 * bp[26] + a2 * bp[28] + a3 * bp[30]);
                const float bv = b0 * (a0 * bp[1] + a1 * bp[3] + a2 * bp[5] + a3 * bp[7]) +
                    b1 * (a0 * bp[9] + a1 * bp[11] + a2 * bp[13] + a3 * bp[15]) +
                    b2 * (a0 * bp[17] + a1 * bp[19] + a2 * bp[21] + a3 * bp[23]) +
                    b3 * (a0 * bp[25] + a1 * bp[27] + a2 * bp[29] + a3 * bp[31]);
                const float lx = bu * w - ox, ly = bv * h - oy;
                px[i] = x0 + lx * c - ly * s;
                py[i] = y0 + lx * s + ly * c;
            }
        }

        void deform(int nx, int ny) {
            const double r = radians(_in.angle);
            const double c = std::cos(r), s = std::sin(r);
            int n = 0;
            for(int j = 0; j <= ny; ++j) {
                const double ly = static_cast<double>(j) / ny * _in.height - _in.originY;
                for(int i = 0; i <= nx; ++i, ++n) {
                    const double lx = static_cast<double>(i) / nx * _in.width - _in.originX;
                    _px[n] = static_cast<float>(_in.x + lx * c - ly * s);
                    _py[n] = static_cast<float>(_in.y + lx * s + ly * c);
                }
            }
            for(const Step &st : _steps) bend(st, _px, _py, n);

            float l = _px[0], rgt = _px[0], t = _py[0], b = _py[0];
            for(int i = 1; i < n; ++i) {
                l = std::min(l, _px[i]);
                rgt = std::max(rgt, _px[i]);
                t = std::min(t, _py[i]);
                b = std::max(b, _py[i]);
            }
            minX = l;
            maxX = rgt;
            minY = t;
            maxY = b;
        }

        void emitTriangles(int nx, int ny) {
            // Corner offsets of the two triangles of a cell, as in EmoteTriangles::addQuad().
            static constexpr int cx[6] = { 0, 1, 0, 1, 0, 1 };
            static constexpr int cy[6] = { 0, 0, 1, 0, 1, 1 };
            const size_t count = static_cast<size_t>(nx) * ny * 6;
            const bool sameTexels = nx == _nx && ny == _ny && _tex[0] == _in.sx && _tex[1] == _in.sy &&
                _tex[2] == _in.width && _tex[3] == _in.height;
            tris.dst.resize(count);
            tris.src.resize(count);
            tTVPPointD *d = tris.dst.data(), *t = tris.src.data();
            for(int j = 0; j < ny; ++j) {
                for(int i = 0; i < nx; ++i, d += 6) {
                    for(int k = 0; k < 6; ++k) {
                        const int p = (j + cy[k]) * (nx + 1) + i + cx[k];
                        d[k].x = _px[p];
                        d[k].y = _py[p];
                    }
                }
            }
            if(sameTexels) return;
            for(int j = 0; j < ny; ++j) {
                for(int i = 0; i < nx; ++i, t += 6) {
                    for(int k = 0; k < 6; ++k) {
                        t[k].x = _in.sx + static_cast<double>(i + cx[k]) / nx * _in.width;
                        t[k].y = _in.sy + static_cast<double>(j + cy[k]) / ny * _in.height;
                    }
                }
            }
            _nx = nx;
            _ny = ny;
            _tex[0] = _in.sx;
            _tex[1] = _in.sy;
            _tex[2] = _in.width;
            _tex[3] = _in.height;
        }

        bool _valid = false;
        Input _in;
        std::vector<Step> _steps;
        int _nx = 0, _ny = 0;
        int _tex[4] = { 0, 0, 0, 0 };
        // only used while computing
        inline static thread_local float _px[kMaxPoints], _py[kMaxPoints];
    };

} // namespace motion
