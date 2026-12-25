//
// PsbObject.h — reads a PSB file where it lies in memory.
//
// Port of PSBObject and StructCryptFilter of emoteplayer.dll (0x100bc040 to
// 0x100bdd60, 0x10063630). Values are places in the file; nothing is copied.
//
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace motion::core {

    // XORs with the bytes of xorshift128. One stream runs through all blocks of a file.
    class PsbCipher {
    public:
        static constexpr uint32_t kSeed = 391022973; // built into emoteplayer.dll
        explicit PsbCipher(uint32_t seed = kSeed) : _s{ 123456789u, 362436069u, 521288629u, seed } {}

        void apply(uint8_t *p, size_t size) {
            for(; size; --size) {
                if(_word == 0) { // also when the rest of a word is all zeros
                    const uint32_t t = (_s[0] << 11) ^ _s[0], w = _s[3];
                    _s[0] = _s[1];
                    _s[1] = _s[2];
                    _s[2] = w;
                    _s[3] = ((w >> 11) ^ t) >> 8 ^ w ^ t;
                    _word = _s[3];
                }
                *p++ ^= static_cast<uint8_t>(_word);
                _word >>= 8;
            }
        }

    private:
        uint32_t _s[4];
        uint32_t _word = 0;
    };

    // Some files hold "1" instead of 1, for switches ("enabled") as well as for amounts. The original reads every value as a variable of
    // TJS, which makes a number of such a string (TJSParseNumber). What is no number counts as 0.
    inline double psbNumberOf(const char *s) {
        const bool minus = *s == '-';
        if(minus || *s == '+') {
            ++s;
            while(*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
        }
        double v = 0.0;
        const auto digits = [&](const char *from, int base) { v = static_cast<double>(std::strtoll(from, nullptr, base)); };
        if(std::strncmp(s, "true", 4) == 0) v = 1.0;
        else if(*s == '0' && (s[1] == 'x' || s[1] == 'X')) digits(s + 2, 16);
        else if(*s == '0' && (s[1] == 'b' || s[1] == 'B')) digits(s + 2, 2);
        else if(*s == '0' && s[1] >= '0' && s[1] <= '7') digits(s + 1, 8);
        else if((*s >= '0' && *s <= '9') || *s == '.') v = std::strtod(s, nullptr);
        return minus ? -v : v;
    }

    class PsbObject;

    class PsbValue {
    public:
        // as 0x100bc2b0 numbers them
        enum Type { Void = 0, Bool = 1, Int = 2, Real = 3, String = 4, Resource = 5, List = 6, Dict = 7 };

        PsbValue() = default;
        PsbValue(const PsbObject *file, const uint8_t *at) : _file(file), _at(at) {}

        explicit operator bool() const { return _at != nullptr; } // exists
        const uint8_t *data() const { return _at; }
        const PsbObject *file() const { return _file; }
        inline Type type() const;
        bool isNumber() const {
            const Type t = type();
            return t == Bool || t == Int || t == Real || t == String; // psbNumberOf()
        }

        inline bool asBool() const;
        inline int64_t asInt64() const;
        int asInt() const { return static_cast<int>(asInt64()); }
        inline double asDouble() const;
        float asFloat() const { return static_cast<float>(asDouble()); }
        inline const char *asString() const;
        // the bytes of a resource
        inline std::pair<const uint8_t *, size_t> asResource() const;
        // its number, and whether it is one of the extra ones
        inline std::pair<uint32_t, bool> resource() const;

        // lists and dictionaries
        inline size_t size() const;
        inline PsbValue operator[](size_t index) const;
        inline PsbValue find(const char *key) const; // empty when missing
        PsbValue operator[](const char *key) const { return find(key); }
        inline std::pair<std::string, PsbValue> entry(size_t index) const;

        // what is missing or of another type counts as the default
        double number(const char *key, double def = 0.0) const {
            const PsbValue v = find(key);
            return v && v.isNumber() ? v.asDouble() : def;
        }
        int integer(const char *key, int def = 0) const {
            const PsbValue v = find(key);
            return v && v.isNumber() ? v.asInt() : def;
        }
        std::string text(const char *key) const {
            const PsbValue v = find(key);
            return v && v.type() == String ? v.asString() : std::string();
        }

    private:
        int kind() const;
        const PsbObject *_file = nullptr;
        const uint8_t *_at = nullptr;
    };

    class PsbObject {
    public:
        // Takes a whole file. seed: of the encryption, if there is any.
        PsbObject(std::vector<uint8_t> data, uint32_t seed = PsbCipher::kSeed) : _data(std::move(data)) {
            if(_data.size() < 0x28 || std::memcmp(_data.data(), "PSB\0", 4) != 0)
                throw std::runtime_error("not a PSB file");
            const uint32_t versionWord = read(_data.data() + 4, 4);
            _version = static_cast<int>(versionWord & 0xFFFF);
            _flags = _version < 3 ? 2 : static_cast<int>(versionWord >> 16);
            const size_t headSize = _version < 3 ? 0x28 : _version > 3 ? 0x38 : 0x2C;
            if(_data.size() < headSize) throw std::runtime_error("PSB file is cut off");
            uint8_t head[0x38] = {};
            std::memcpy(head, _data.data(), headSize);
            PsbCipher cipher(seed);
            if(_flags & 1) {
                cipher.apply(head + 8, 0x24);
                if(_version > 3) cipher.apply(head + 0x2C, 0x0C);
            }
            const auto at = [&](int field) {
                const uint32_t offset = read(head + field, 4);
                if(offset > _data.size()) throw std::runtime_error("PSB header is damaged or has another key");
                return offset;
            };
            _keys = at(0x08);
            _names = at(0x0C);
            _stringOffsets = at(0x10);
            _strings = at(0x14);
            _chunkOffsets = at(0x18);
            _chunkSizes = at(0x1C);
            _chunks = at(0x20);
            _root = at(0x24);
            if(_version >= 4) {
                _extraOffsets = at(0x2C);
                _extraSizes = at(0x30);
                _extras = at(0x34);
            }
            const uint32_t bodyEnd = _version < 4 ? _chunkOffsets : _extraOffsets;
            if((_flags & 2) && bodyEnd > _keys) cipher.apply(_data.data() + _keys, bodyEnd - _keys);
            for(_lastZero = _data.size(); _lastZero > 0 && _data[_lastZero - 1] != 0;) --_lastZero; // no word goes on past the file
            if(_root >= _data.size() || _data[_root] != 0x21) throw std::runtime_error("PSB body is damaged or has another key");
        }
        PsbObject(const PsbObject &) = delete;
        PsbObject &operator=(const PsbObject &) = delete;

        // The file without its resources, which are most of its size, so that the rest can
        // be kept next to them. Null when the file cannot be read.
        static std::shared_ptr<const PsbObject> structure(const uint8_t *data, size_t size, uint32_t seed) {
            for(const uint32_t key : { seed ? seed : PsbCipher::kSeed, PsbCipher::kSeed }) {
                try {
                    if(size < 0x28) return nullptr;
                    const size_t part = structureSize(data, size, size, key);
                    return std::make_shared<PsbObject>(std::vector<uint8_t>(data, data + (part ? part : size)), key);
                } catch(const std::exception &) {
                    // the other key, then
                }
            }
            return nullptr;
        }
        // How many bytes from the start hold all but the pictures, when these come last; 0 if they do not. have: so much of
        // the file is there, 0x38 bytes are enough.
        static size_t structureSize(const uint8_t *data, size_t have, size_t size, uint32_t key) {
            uint8_t head[0x38] = {};
            std::memcpy(head, data, std::min<size_t>(have, sizeof head));
            const uint32_t version = read(head + 4, 2);
            if(version >= 3 && (head[6] & 1)) PsbCipher(key).apply(head + 8, version > 3 ? 0x30 : 0x24);
            const uint32_t chunks = read(head + 0x20, 4), root = read(head + 0x24, 4);
            bool last = chunks <= size && root < chunks;
            for(size_t field = 0x08; last && field < 0x20; field += 4) last = read(head + field, 4) <= chunks;
            for(size_t field = 0x2C; last && version > 3 && field < 0x38; field += 4) last = read(head + field, 4) <= chunks;
            return last ? chunks : 0;
        }
        int version() const { return _version; }

        // The resources: how many, and where each of them lies in the whole file.
        uint32_t resourceCount(bool extra) const {
            if(extra && _version < 4) return 0;
            return array(_data.data() + (extra ? _extraSizes : _chunkSizes)).count;
        }
        std::pair<size_t, size_t> resourceAt(uint32_t index, bool extra) const {
            const Array offsets = array(_data.data() + (extra ? _extraOffsets : _chunkOffsets)), sizes = array(_data.data() + (extra ? _extraSizes : _chunkSizes));
            return { static_cast<size_t>(extra ? _extras : _chunks) + offsets[index], sizes[index] };
        }
        PsbValue root() const { return { this, _data.data() + _root }; }

    private:
        friend class PsbValue;

        // A table of unsigned numbers of equal width.
        struct Array {
            uint32_t count = 0;
            uint32_t width = 0;
            const uint8_t *items = nullptr;
            uint32_t bytes = 0; // of the whole table

            uint32_t operator[](uint32_t i) const { return i < count ? read(items + size_t(i) * width, width) : 0; }
        };
        // Is there room for so many bytes? A damaged file may point anywhere; the original reads on until it dies.
        bool holds(const uint8_t *p, uint64_t size) const {
            const uint8_t *from = _data.data();
            return p >= from && p <= from + _data.size() && size <= static_cast<uint64_t>(from + _data.size() - p);
        }
        Array array(const uint8_t *p) const {
            Array a;
            if(!holds(p, 1)) return a;
            const uint32_t n = p[0] - 0x0Cu; // width of the count
            if(n < 1 || n > 4 || !holds(p, n + 2)) return a;
            const uint32_t count = read(p + 1, n), width = p[n + 1] - 0x0Cu;
            const uint64_t bytes = n + 2 + static_cast<uint64_t>(width) * count;
            if(width > 4 || !holds(p, bytes)) return a;
            a.count = count;
            a.width = width;
            a.items = p + n + 2;
            a.bytes = static_cast<uint32_t>(bytes);
            return a;
        }
        const char *word(uint64_t offset) const { return offset < _lastZero ? reinterpret_cast<const char *>(_data.data() + offset) : ""; }
        static uint32_t read(const uint8_t *p, uint32_t width) {
            uint32_t v = 0;
            for(uint32_t i = 0; i < width; ++i) v |= static_cast<uint32_t>(p[i]) << (8 * i);
            return v;
        }

        const uint8_t *base() const { return _data.data(); }

        // The number of a key; false when the file does not use it.
        bool findName(const char *key, uint32_t &index) const {
            if(_version == 1) {
                const Array offsets = array(base() + _keys);
                uint32_t lo = 0, hi = offsets.count;
                while(lo < hi) {
                    const uint32_t mid = (lo + hi) >> 1;
                    const int c = std::strcmp(key, word(uint64_t(_names) + offsets[mid]));
                    if(c == 0) {
                        index = mid;
                        return true;
                    }
                    if(c > 0) lo = mid + 1;
                    else hi = mid;
                }
                return false;
            }
            const Array next = array(base() + _names), parent = array(base() + _names + next.bytes);
            const auto *p = reinterpret_cast<const uint8_t *>(key);
            uint32_t from = 0;
            for(uint32_t at = next[0] + *p; at < next.count; at = next[at] + *p) {
                if(parent[at] != from) return false;
                if(*p == 0) {
                    index = next[at];
                    return true;
                }
                ++p;
                from = at;
            }
            return false;
        }

        std::string name(uint32_t index) const {
            if(_version == 1) {
                return word(uint64_t(_names) + array(base() + _keys)[index]);
            }
            const Array next = array(base() + _names), parent = array(base() + _names + next.bytes),
                        ends = array(base() + _names + next.bytes + parent.bytes);
            std::string out;
            for(uint32_t at = parent[ends[index]]; at != 0 && out.size() < 4096;) {
                const uint32_t up = parent[at];
                out.push_back(static_cast<char>(at - next[up]));
                at = up;
            }
            return { out.rbegin(), out.rend() };
        }

        std::vector<uint8_t> _data;
        size_t _lastZero = 0;
        int _version = 0, _flags = 0;
        uint32_t _keys = 0, _names = 0, _stringOffsets = 0, _strings = 0, _chunkOffsets = 0, _chunkSizes = 0,
                 _chunks = 0, _root = 0, _extraOffsets = 0, _extraSizes = 0, _extras = 0;
    };

    // The table at 0x1011f058.
    inline int PsbValue::kind() const {
        static constexpr uint8_t kKinds[38] = { 0, 1, 2, 2, 3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6,
                                                6, 6, 7, 7, 7, 7, 8, 8, 8, 8, 10, 10, 11, 12, 13, 9, 9, 9, 9 };
        if(!_at || !_file->holds(_at, 1) || *_at >= sizeof kKinds) return 0;
        const int k = kKinds[*_at], type = *_at; // and all bytes of a number have to be there
        const int more = k == 3 || k == 4 ? type - 4 : k == 7 ? type - 0x14 : k == 8 ? type - 0x18 : k == 9 ? type - 0x21 : type == 0x1E ? 4 : type == 0x1F ? 8 : 0;
        return more == 0 || _file->holds(_at, 1 + static_cast<uint64_t>(more)) ? k : 0;
    }

    inline PsbValue::Type PsbValue::type() const {
        switch(kind()) {
            case 2: return Bool;
            case 3:
            case 4: return Int;
            case 7: return String;
            case 8:
            case 9: return Resource;
            case 10:
            case 11: return Real;
            case 12: return List;
            case 13: return Dict;
            default: return Void;
        }
    }

    inline int64_t PsbValue::asInt64() const {
        const auto integer = [&](int bytes) {
            uint64_t v = 0;
            for(int i = 0; i < bytes; ++i) v |= static_cast<uint64_t>(_at[1 + i]) << (8 * i);
            const int shift = 64 - 8 * bytes; // extend the sign
            return bytes ? static_cast<int64_t>(v << shift) >> shift : 0;
        };
        switch(kind()) {
            case 2: return *_at == 2;
            case 3:
            case 4: return integer(*_at - 4);
            case 10:
            case 11: return static_cast<int64_t>(asDouble());
            case 7: return static_cast<int64_t>(psbNumberOf(asString()));
            default: return 0;
        }
    }

    inline double PsbValue::asDouble() const {
        switch(kind()) {
            case 10:
                if(*_at == 0x1E) {
                    float f;
                    std::memcpy(&f, _at + 1, sizeof f);
                    return f;
                }
                return 0.0;
            case 11: {
                double d;
                std::memcpy(&d, _at + 1, sizeof d);
                return d;
            }
            case 7: return psbNumberOf(asString());
            default: return static_cast<double>(asInt64());
        }
    }

    inline bool PsbValue::asBool() const {
        return kind() == 10 || kind() == 11 ? asDouble() != 0.0 : asInt64() != 0;
    }

    inline const char *PsbValue::asString() const {
        if(kind() != 7) return "";
        const uint32_t index = PsbObject::read(_at + 1, *_at - 0x14u);
        return _file->word(uint64_t(_file->_strings) + _file->array(_file->base() + _file->_stringOffsets)[index]);
    }

    inline std::pair<uint32_t, bool> PsbValue::resource() const {
        const int k = kind();
        if(k != 8 && k != 9) return { 0xFFFFFFFFu, false };
        return { PsbObject::read(_at + 1, *_at - (k == 9 ? 0x21u : 0x18u)), k == 9 };
    }

    inline std::pair<const uint8_t *, size_t> PsbValue::asResource() const {
        const int k = kind();
        if(k != 8 && k != 9) return { nullptr, 0 };
        const bool extra = k == 9;
        const uint32_t index = PsbObject::read(_at + 1, *_at - (extra ? 0x21u : 0x18u));
        const uint8_t *b = _file->base();
        const uint32_t offset =
            (extra ? _file->_extras : _file->_chunks) +
            _file->array(b + (extra ? _file->_extraOffsets : _file->_chunkOffsets))[index];
        const uint32_t size = _file->array(b + (extra ? _file->_extraSizes : _file->_chunkSizes))[index];
        if(offset > _file->_data.size() || size > _file->_data.size() - offset) return { nullptr, 0 };
        return { b + offset, size };
    }

    inline size_t PsbValue::size() const {
        const int k = kind();
        return k == 12 || k == 13 ? _file->array(_at + 1).count : 0;
    }

    inline PsbValue PsbValue::operator[](size_t index) const {
        if(kind() != 12 || index >= size()) return {};
        const auto offsets = _file->array(_at + 1);
        return { _file, _at + 1 + offsets.bytes + offsets[static_cast<uint32_t>(index)] };
    }

    inline PsbValue PsbValue::find(const char *key) const {
        uint32_t name;
        if(kind() != 13 || !_file->findName(key, name)) return {};
        const auto first = _file->array(_at + 1);
        uint32_t lo = 0, hi = first.count;
        if(_file->_version == 1) { // each value lies behind the number of its name
            const uint8_t *values = _at + 1 + first.bytes;
            while(lo < hi) {
                const uint32_t mid = (lo + hi) >> 1;
                const uint8_t *p = values + first[mid];
                const uint32_t bytes = _file->holds(p, 1) ? *p - 0x10u : 0u, at = bytes <= 4 && _file->holds(p, 1 + bytes) ? PsbObject::read(p + 1, bytes) : 0u;
                if(at == name) return { _file, p + 1 + bytes };
                if(at < name) lo = mid + 1;
                else hi = mid;
            }
            return {};
        }
        const auto offsets = _file->array(_at + 1 + first.bytes);
        while(lo < hi) {
            const uint32_t mid = (lo + hi) >> 1, at = first[mid];
            if(at == name) return { _file, _at + 1 + first.bytes + offsets.bytes + offsets[mid] };
            if(at < name) lo = mid + 1;
            else hi = mid;
        }
        return {};
    }

    inline std::pair<std::string, PsbValue> PsbValue::entry(size_t index) const {
        if(kind() != 13 || index >= size()) return {};
        const auto first = _file->array(_at + 1);
        const uint32_t i = static_cast<uint32_t>(index);
        if(_file->_version == 1) {
            const uint8_t *p = _at + 1 + first.bytes + first[i];
            const uint32_t bytes = _file->holds(p, 1) ? *p - 0x10u : 5u;
            if(bytes > 4 || !_file->holds(p, 1 + bytes)) return {};
            return { _file->name(PsbObject::read(p + 1, bytes)), { _file, p + 1 + bytes } };
        }
        const auto offsets = _file->array(_at + 1 + first.bytes);
        return { _file->name(first[i]), { _file, _at + 1 + first.bytes + offsets.bytes + offsets[i] } };
    }

} // namespace motion::core
