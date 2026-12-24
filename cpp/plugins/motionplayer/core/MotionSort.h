//
// MotionSort.h — sorts by depth with the comparisons of emoteplayer.dll in their order (0x1008c3c0, 0x10099880, 0x1009cdc0, 0x1009ce80).
//
// For ordinary numbers any stable sort gives the same. A depth that is no number is neither before nor behind another one, and then the
// answer depends on what is compared with what: std::stable_sort of Windows, Android and iOS differ there, and the standard leaves it open.
// Runs of 32 are sorted by insertion and merged through a buffer; each half on its own, the two halves at the end.
//
#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace motion::core {

    template <class T, class Less> class MotionSorter {
    public:
        // buffer: kept by the caller, so that a frame needs no memory
        MotionSorter(T *first, size_t count, std::vector<T> &buffer, Less less) : _less(less), _buffer(buffer) {
            if(count <= kRun) {
                insert(first, first + count);
                return;
            }
            const size_t half = (count + 1) / 2;
            if(_buffer.size() < half) _buffer.resize(half);
            sortHalf(first, half);
            sortHalf(first + half, count - half);
            join(first, first + half, first + count);
        }

    private:
        static constexpr size_t kRun = 32;

        void insert(T *first, T *last) {
            if(first == last) return;
            for(T *next = first + 1; next != last; ++next) {
                const T value = *next;
                if(_less(value, *first)) {
                    std::copy_backward(first, next, next + 1);
                    *first = value;
                    continue;
                }
                T *at = next;
                for(; _less(value, at[-1]); --at) *at = at[-1];
                *at = value;
            }
        }
        void sortHalf(T *first, size_t count) {
            size_t done = 0;
            for(; count - done >= kRun; done += kRun) insert(first + done, first + done + kRun);
            insert(first + done, first + count);
            for(size_t run = kRun; run < count; run *= 4) {
                mergeRuns(first, _buffer.data(), run, count);
                mergeRuns(_buffer.data(), first, run * 2, count);
            }
        }
        void mergeRuns(const T *from, T *to, size_t run, size_t count) {
            for(; run * 2 <= count; count -= run * 2, from += run * 2) to = merge(from, from + run, from + run, from + run * 2, to);
            if(count <= run) std::copy(from, from + count, to);
            else merge(from, from + run, from + run, from + count, to);
        }
        T *merge(const T *a, const T *aEnd, const T *b, const T *bEnd, T *to) {
            while(a != aEnd && b != bEnd) *to++ = _less(*b, *a) ? *b++ : *a++;
            return std::copy(b, bEnd, std::copy(a, aEnd, to));
        }
        // The first half is as long as the second one, or longer by one.
        void join(T *first, T *middle, T *last) {
            const size_t left = static_cast<size_t>(middle - first), right = static_cast<size_t>(last - middle);
            if(left <= right) {
                std::copy(first, middle, _buffer.data());
                merge(_buffer.data(), _buffer.data() + left, middle, last, first);
                return;
            }
            std::copy(middle, last, _buffer.data());
            const T *a = middle, *b = _buffer.data() + right; // from behind
            for(T *to = last; b != _buffer.data();) {
                if(a == first) {
                    std::copy_backward(_buffer.data(), const_cast<T *>(b), to);
                    return;
                }
                *--to = _less(b[-1], a[-1]) ? *--a : *--b;
            }
        }

        Less _less;
        std::vector<T> &_buffer;
    };
    template <class T, class Less> void motionSort(std::vector<T> &list, std::vector<T> &buffer, Less less) {
        MotionSorter<T, Less>(list.data(), list.size(), buffer, less);
    }

} // namespace motion::core
