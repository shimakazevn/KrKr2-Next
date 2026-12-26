#pragma once
// Minimal OpenCV subset for the Switch profile: only the operations the
// engine calls (resize, boxFilter, affine/perspective warp) on 8-bit
// 1/4-channel images, plus 3x3 double transform matrices.
// This is a clean-room implementation, not OpenCV code.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#ifndef CV_8U
#define CV_8U 0
#define CV_8UC1 0
#define CV_8UC3 16
#define CV_8UC4 24
#define CV_64F 6
#define CV_64FC1 6
#endif

namespace cv {

enum InterpolationFlags {
    INTER_NEAREST = 0,
    INTER_LINEAR = 1,
    INTER_CUBIC = 2,
    INTER_AREA = 3,
};

struct Size {
    int width = 0, height = 0;
    Size() = default;
    Size(int w, int h) : width(w), height(h) {}
};

template <typename T>
struct Point_ {
    T x{}, y{};
    Point_() = default;
    Point_(T x_, T y_) : x(x_), y(y_) {}
};
using Point2f = Point_<float>;
using Point2d = Point_<double>;
using Point = Point_<int>;

class Mat {
public:
    int rows = 0, cols = 0;
    Mat() = default;
    Mat(int rows_, int cols_, int type_) { create(rows_, cols_, type_); }
    Mat(int rows_, int cols_, int type_, void *data_, size_t step_)
        : rows(rows_), cols(cols_), type_(type_), data_(static_cast<uint8_t *>(data_)),
          step_(step_) {}
    Mat(Size size, int type_) { create(size.height, size.width, type_); }

    void create(int rows_, int cols_, int type_) {
        rows = rows_;
        cols = cols_;
        type_ = type_;
        step_ = static_cast<size_t>(cols) * elemSize();
        owned_ = std::make_shared<std::vector<uint8_t>>(
            step_ * static_cast<size_t>(std::max(rows, 0)), 0);
        data_ = owned_->data();
    }
    bool empty() const { return rows <= 0 || cols <= 0 || !data_; }
    int type() const { return type_; }
    int depth() const { return type_ & 7; }
    int channels() const { return ((type_ >> 3) & 63) + 1; }
    size_t elemSize1() const { return depth() == CV_64F ? 8 : 1; }
    size_t elemSize() const { return elemSize1() * channels(); }
    size_t step1(int = 0) const { return step_ / elemSize1(); }
    uint8_t *ptr(int row = 0) { return data_ + step_ * row; }
    const uint8_t *ptr(int row = 0) const { return data_ + step_ * row; }
    template <typename T>
    T *ptr(int row = 0) {
        return reinterpret_cast<T *>(ptr(row));
    }
    template <typename T>
    const T *ptr(int row = 0) const {
        return reinterpret_cast<const T *>(ptr(row));
    }
    template <typename T>
    T &at(int row, int col) {
        return reinterpret_cast<T *>(ptr(row))[col];
    }
    template <typename T>
    const T &at(int row, int col) const {
        return reinterpret_cast<const T *>(ptr(row))[col];
    }
    Size size() const { return Size(cols, rows); }
    Mat clone() const {
        Mat out(rows, cols, type_);
        for(int y = 0; y < rows; ++y)
            std::memcpy(out.ptr(y), ptr(y), step_);
        return out;
    }

private:
    int type_ = CV_8UC1;
    uint8_t *data_ = nullptr;
    size_t step_ = 0;
    std::shared_ptr<std::vector<uint8_t>> owned_;
};

namespace detail {
inline float clampf(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}
inline void sample(const Mat &src, float sx, float sy, int flags,
                   uint8_t *out) {
    const int ch = src.channels();
    if(flags == INTER_NEAREST) {
        int x = static_cast<int>(std::floor(sx + 0.5f));
        int y = static_cast<int>(std::floor(sy + 0.5f));
        x = std::max(0, std::min(src.cols - 1, x));
        y = std::max(0, std::min(src.rows - 1, y));
        std::memcpy(out, src.ptr(y) + x * ch, ch);
        return;
    }
    // Bilinear; AREA/CUBIC fall back to bilinear on Switch for now.
    float x0f = std::floor(sx), y0f = std::floor(sy);
    int x0 = static_cast<int>(x0f), y0 = static_cast<int>(y0f);
    float fx = sx - x0f, fy = sy - y0f;
    auto px = [&](int x, int y, int c) -> float {
        x = std::max(0, std::min(src.cols - 1, x));
        y = std::max(0, std::min(src.rows - 1, y));
        return src.ptr(y)[x * ch + c];
    };
    for(int c = 0; c < ch; ++c) {
        float v = px(x0, y0, c) * (1 - fx) * (1 - fy) +
                  px(x0 + 1, y0, c) * fx * (1 - fy) +
                  px(x0, y0 + 1, c) * (1 - fx) * fy +
                  px(x0 + 1, y0 + 1, c) * fx * fy;
        out[c] = static_cast<uint8_t>(clampf(v + 0.5f, 0, 255));
    }
}
inline bool solve_linear(std::vector<std::vector<double>> a,
                         std::vector<double> b, std::vector<double> &x) {
    int n = static_cast<int>(b.size());
    for(int i = 0; i < n; ++i) {
        int piv = i;
        for(int r = i + 1; r < n; ++r)
            if(std::fabs(a[r][i]) > std::fabs(a[piv][i]))
                piv = r;
        if(std::fabs(a[piv][i]) < 1e-12)
            return false;
        std::swap(a[piv], a[i]);
        std::swap(b[piv], b[i]);
        for(int r = 0; r < n; ++r) {
            if(r == i)
                continue;
            double f = a[r][i] / a[i][i];
            for(int c = i; c < n; ++c)
                a[r][c] -= f * a[i][c];
            b[r] -= f * b[i];
        }
    }
    x.assign(n, 0);
    for(int i = 0; i < n; ++i)
        x[i] = b[i] / a[i][i];
    return true;
}
} // namespace detail

inline void resize(const Mat &src, Mat &dst, Size dsize, double = 0,
                   double = 0, int flags = INTER_LINEAR) {
    if(src.empty() || dsize.width <= 0 || dsize.height <= 0)
        return;
    if(dst.rows != dsize.height || dst.cols != dsize.width ||
       dst.type() != src.type())
        dst.create(dsize.height, dsize.width, src.type());
    const int ch = src.channels();
    float scale_x = static_cast<float>(src.cols) / dsize.width;
    float scale_y = static_cast<float>(src.rows) / dsize.height;
    for(int y = 0; y < dsize.height; ++y) {
        float sy = (y + 0.5f) * scale_y - 0.5f;
        uint8_t *row = dst.ptr(y);
        for(int x = 0; x < dsize.width; ++x) {
            float sx = (x + 0.5f) * scale_x - 0.5f;
            detail::sample(src, sx, sy, flags, row + x * ch);
        }
    }
}

inline void boxFilter(const Mat &src, Mat &dst, int, Size ksize) {
    if(src.empty())
        return;
    if(dst.rows != src.rows || dst.cols != src.cols ||
       dst.type() != src.type())
        dst.create(src.rows, src.cols, src.type());
    Mat tmp = src.clone();
    const int ch = src.channels();
    int rx = std::max(0, ksize.width / 2);
    int ry = std::max(0, ksize.height / 2);
    for(int y = 0; y < src.rows; ++y) {
        for(int x = 0; x < src.cols; ++x) {
            for(int c = 0; c < ch; ++c) {
                int sum = 0, count = 0;
                for(int dy = -ry; dy <= ry; ++dy) {
                    int yy = std::max(0, std::min(src.rows - 1, y + dy));
                    for(int dx = -rx; dx <= rx; ++dx) {
                        int xx = std::max(0, std::min(src.cols - 1, x + dx));
                        sum += tmp.ptr(yy)[xx * ch + c];
                        ++count;
                    }
                }
                dst.ptr(y)[x * ch + c] =
                    static_cast<uint8_t>((sum + count / 2) / count);
            }
        }
    }
}

inline Mat getAffineTransform(const Point2f src[3], const Point2f dst[3]) {
    std::vector<std::vector<double>> a(6, std::vector<double>(6, 0));
    std::vector<double> b(6), x;
    for(int i = 0; i < 3; ++i) {
        a[i * 2] = {src[i].x, src[i].y, 1, 0, 0, 0};
        a[i * 2 + 1] = {0, 0, 0, src[i].x, src[i].y, 1};
        b[i * 2] = dst[i].x;
        b[i * 2 + 1] = dst[i].y;
    }
    Mat m(2, 3, CV_64FC1);
    if(detail::solve_linear(a, b, x))
        for(int i = 0; i < 6; ++i)
            m.ptr<double>()[i] = x[i];
    return m;
}

inline Mat getPerspectiveTransform(const Point2f src[4],
                                   const Point2f dst[4]) {
    std::vector<std::vector<double>> a(8, std::vector<double>(8, 0));
    std::vector<double> b(8), x;
    for(int i = 0; i < 4; ++i) {
        double sx = src[i].x, sy = src[i].y, dx = dst[i].x, dy = dst[i].y;
        a[i * 2] = {sx, sy, 1, 0, 0, 0, -dx * sx, -dx * sy};
        a[i * 2 + 1] = {0, 0, 0, sx, sy, 1, -dy * sx, -dy * sy};
        b[i * 2] = dx;
        b[i * 2 + 1] = dy;
    }
    Mat m(3, 3, CV_64FC1);
    double *p = m.ptr<double>();
    if(detail::solve_linear(a, b, x)) {
        for(int i = 0; i < 8; ++i)
            p[i] = x[i];
        p[8] = 1;
    } else {
        p[0] = p[4] = p[8] = 1;
    }
    return m;
}

namespace detail {
inline void warp(const Mat &src, Mat &dst, const Mat &m, Size dsize,
                 int flags, bool perspective) {
    if(src.empty() || dsize.width <= 0 || dsize.height <= 0)
        return;
    if(dst.rows != dsize.height || dst.cols != dsize.width ||
       dst.type() != src.type())
        dst.create(dsize.height, dsize.width, src.type());
    // Invert the 3x3 (affine padded) transform for inverse mapping.
    double a[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const double *mp = m.ptr<double>();
    if(perspective) {
        for(int i = 0; i < 9; ++i)
            a[i] = mp[i];
    } else {
        a[0] = mp[0]; a[1] = mp[1]; a[2] = mp[2];
        a[3] = mp[3]; a[4] = mp[4]; a[5] = mp[5];
    }
    double det = a[0] * (a[4] * a[8] - a[5] * a[7]) -
                 a[1] * (a[3] * a[8] - a[5] * a[6]) +
                 a[2] * (a[3] * a[7] - a[4] * a[6]);
    if(std::fabs(det) < 1e-12)
        return;
    double inv[9];
    inv[0] = (a[4] * a[8] - a[5] * a[7]) / det;
    inv[1] = (a[2] * a[7] - a[1] * a[8]) / det;
    inv[2] = (a[1] * a[5] - a[2] * a[4]) / det;
    inv[3] = (a[5] * a[6] - a[3] * a[8]) / det;
    inv[4] = (a[0] * a[8] - a[2] * a[6]) / det;
    inv[5] = (a[2] * a[3] - a[0] * a[5]) / det;
    inv[6] = (a[3] * a[7] - a[4] * a[6]) / det;
    inv[7] = (a[1] * a[6] - a[0] * a[7]) / det;
    inv[8] = (a[0] * a[4] - a[1] * a[3]) / det;
    const int ch = src.channels();
    for(int y = 0; y < dsize.height; ++y) {
        uint8_t *row = dst.ptr(y);
        for(int x = 0; x < dsize.width; ++x) {
            double w = inv[6] * x + inv[7] * y + inv[8];
            if(std::fabs(w) < 1e-12) {
                std::memset(row + x * ch, 0, ch);
                continue;
            }
            float sx = static_cast<float>((inv[0] * x + inv[1] * y + inv[2]) / w);
            float sy = static_cast<float>((inv[3] * x + inv[4] * y + inv[5]) / w);
            if(sx < -0.5f || sy < -0.5f || sx > src.cols - 0.5f ||
               sy > src.rows - 0.5f) {
                std::memset(row + x * ch, 0, ch);
            } else {
                sample(src, sx, sy, flags, row + x * ch);
            }
        }
    }
}
} // namespace detail

inline void warpAffine(const Mat &src, Mat &dst, const Mat &m, Size dsize,
                       int flags = INTER_LINEAR) {
    detail::warp(src, dst, m, dsize, flags, false);
}
inline void warpPerspective(const Mat &src, Mat &dst, const Mat &m,
                            Size dsize, int flags = INTER_LINEAR) {
    detail::warp(src, dst, m, dsize, flags, true);
}

} // namespace cv
