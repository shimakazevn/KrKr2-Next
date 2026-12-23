//
// Variant.h — a value with the shape of a TJS value, for data that goes to scripts.
//
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace motion::core {

    class Variant {
    public:
        enum Type { Void, Int, Real, String, Array, Dictionary };

        Variant() = default;
        Variant(bool v) : _type(Int), _int(v) {}
        Variant(int v) : _type(Int), _int(v) {}
        Variant(int64_t v) : _type(Int), _int(v) {}
        Variant(float v) : _type(Real), _real(v) {}
        Variant(double v) : _type(Real), _real(v) {}
        Variant(const char *v) : _type(String), _string(v) {}
        Variant(std::string v) : _type(String), _string(std::move(v)) {}
        static Variant array() { return Variant(Array); }
        static Variant dictionary() { return Variant(Dictionary); }

        Type type() const { return _type; }
        double real() const { return _type == Int ? static_cast<double>(_int) : _type == Real ? _real : 0.0; }
        float real32() const { return static_cast<float>(real()); }
        int64_t integer() const { return _type == Real ? static_cast<int64_t>(_real) : _type == Int ? _int : 0; }
        const std::string &string() const { return _string; }

        // arrays, and the values of dictionaries
        size_t size() const { return _items.size(); }
        const Variant &operator[](size_t i) const { return i < _items.size() ? _items[i] : nothing(); }
        void add(Variant v) { _items.push_back(std::move(v)); }

        const std::string &key(size_t i) const { return _keys[i]; }
        const Variant &operator[](const char *key) const {
            for(size_t i = 0; i < _keys.size(); ++i) {
                if(_keys[i] == key) return _items[i];
            }
            return nothing();
        }
        void set(std::string key, Variant v) {
            for(size_t i = 0; i < _keys.size(); ++i) {
                if(_keys[i] == key) {
                    _items[i] = std::move(v);
                    return;
                }
            }
            _keys.push_back(std::move(key));
            _items.push_back(std::move(v));
        }

    private:
        explicit Variant(Type t) : _type(t) {}
        static const Variant &nothing() {
            static const Variant v;
            return v;
        }
        Type _type = Void;
        int64_t _int = 0;
        double _real = 0.0;
        std::string _string;
        std::vector<std::string> _keys;
        std::vector<Variant> _items;
    };

} // namespace motion::core
