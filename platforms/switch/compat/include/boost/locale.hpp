#pragma once
// Minimal Boost.Locale conversion subset for the Switch profile.
// Only the utf_to_utf / to_utf calls the engine actually makes are provided.
// UTF conversion is implemented directly; legacy encodings go through iconv.
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>
#include <iconv.h>
#include <errno.h>

namespace boost {
namespace locale {
namespace conv {

class conversion_error : public std::runtime_error {
public:
    explicit conversion_error(const std::string &msg) : std::runtime_error(msg) {}
};

namespace detail {
inline void append_codepoint(std::u32string &out, char32_t cp) { out.push_back(cp); }

template <typename Char>
std::u32string decode_utf(const Char *begin, const Char *end) {
    std::u32string out;
    if constexpr(sizeof(Char) == 1) {
        const auto *p = reinterpret_cast<const unsigned char *>(begin);
        const auto *e = reinterpret_cast<const unsigned char *>(end);
        while(p < e) {
            unsigned char c = *p++;
            char32_t cp;
            if(c < 0x80) {
                cp = c;
            } else if((c & 0xE0) == 0xC0 && p < e) {
                cp = ((c & 0x1F) << 6) | (*p++ & 0x3F);
            } else if((c & 0xF0) == 0xE0 && p + 1 < e) {
                cp = ((c & 0x0F) << 12) | ((p[0] & 0x3F) << 6) | (p[1] & 0x3F);
                p += 2;
            } else if((c & 0xF8) == 0xF0 && p + 2 < e) {
                cp = ((c & 0x07) << 18) | ((p[0] & 0x3F) << 12) |
                     ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
                p += 3;
            } else {
                cp = 0xFFFD;
            }
            append_codepoint(out, cp);
        }
    } else if constexpr(sizeof(Char) == 2) {
        const auto *p = reinterpret_cast<const char16_t *>(begin);
        const auto *e = reinterpret_cast<const char16_t *>(end);
        while(p < e) {
            char32_t cp = *p++;
            if(cp >= 0xD800 && cp <= 0xDBFF && p < e && *p >= 0xDC00 &&
               *p <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (*p++ - 0xDC00);
            }
            append_codepoint(out, cp);
        }
    } else {
        for(const Char *p = begin; p < end; ++p)
            append_codepoint(out, static_cast<char32_t>(*p));
    }
    return out;
}

template <typename Char>
std::basic_string<Char> encode_utf(const std::u32string &in) {
    std::basic_string<Char> out;
    for(char32_t cp : in) {
        if constexpr(sizeof(Char) == 1) {
            if(cp < 0x80) {
                out.push_back(static_cast<Char>(cp));
            } else if(cp < 0x800) {
                out.push_back(static_cast<Char>(0xC0 | (cp >> 6)));
                out.push_back(static_cast<Char>(0x80 | (cp & 0x3F)));
            } else if(cp < 0x10000) {
                out.push_back(static_cast<Char>(0xE0 | (cp >> 12)));
                out.push_back(static_cast<Char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<Char>(0x80 | (cp & 0x3F)));
            } else {
                out.push_back(static_cast<Char>(0xF0 | (cp >> 18)));
                out.push_back(static_cast<Char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<Char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<Char>(0x80 | (cp & 0x3F)));
            }
        } else if constexpr(sizeof(Char) == 2) {
            if(cp < 0x10000) {
                out.push_back(static_cast<Char>(cp));
            } else {
                cp -= 0x10000;
                out.push_back(static_cast<Char>(0xD800 + (cp >> 10)));
                out.push_back(static_cast<Char>(0xDC00 + (cp & 0x3FF)));
            }
        } else {
            out.push_back(static_cast<Char>(cp));
        }
    }
    return out;
}
} // namespace detail

template <typename OutChar, typename InChar>
std::basic_string<OutChar> utf_to_utf(const InChar *begin, const InChar *end) {
    return detail::encode_utf<OutChar>(detail::decode_utf<InChar>(begin, end));
}

template <typename OutChar, typename InChar>
std::basic_string<OutChar>
utf_to_utf(const std::basic_string<InChar> &in) {
    return utf_to_utf<OutChar>(in.data(), in.data() + in.size());
}

template <typename OutChar, typename InChar>
std::basic_string<OutChar> utf_to_utf(const InChar *in) {
    size_t len = 0;
    while(in[len] != 0) ++len;
    return utf_to_utf<OutChar>(in, in + len);
}

template <typename OutChar>
std::basic_string<OutChar> to_utf(const char *begin, const char *end,
                                  const std::string &encoding) {
    std::string enc = encoding;
    if(enc == "cp932" || enc == "CP932" || enc == "Shift_JIS" ||
       enc == "SHIFT-JIS")
        enc = "SHIFT_JIS";
    if(enc == "UTF-8" || enc == "utf-8" || enc == "ASCII")
        return utf_to_utf<OutChar>(begin, end);

    iconv_t cd = iconv_open("UTF-32LE", enc.c_str());
    if(cd == reinterpret_cast<iconv_t>(-1))
        throw conversion_error("iconv_open failed for " + encoding);
    std::vector<char> inbuf(begin, end);
    std::vector<char> outbuf(inbuf.size() * 4 + 16);
    char *inptr = inbuf.data();
    size_t inleft = inbuf.size();
    char *outptr = outbuf.data();
    size_t outleft = outbuf.size();
    size_t rc = iconv(cd, &inptr, &inleft, &outptr, &outleft);
    iconv_close(cd);
    if(rc == static_cast<size_t>(-1))
        throw conversion_error("iconv failed for " + encoding);
    size_t produced = outbuf.size() - outleft;
    const auto *cp_begin = reinterpret_cast<const char32_t *>(outbuf.data());
    const auto *cp_end = cp_begin + produced / 4;
    return detail::encode_utf<OutChar>(
        detail::decode_utf<char32_t>(cp_begin, cp_end));
}

template <typename OutChar>
std::basic_string<OutChar> to_utf(const std::string &in,
                                  const std::string &encoding) {
    return to_utf<OutChar>(in.data(), in.data() + in.size(), encoding);
}

} // namespace conv
} // namespace locale
} // namespace boost
