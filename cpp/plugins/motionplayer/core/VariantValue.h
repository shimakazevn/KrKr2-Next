//
// VariantValue.h — a Variant read like a value of a PSB file, for readers that take both.
//
#pragma once

#include "PsbObject.h"
#include "Variant.h"

namespace motion::core {

    class VariantValue {
    public:
        enum Type { Void, Number, String, List, Dict };

        VariantValue() = default;
        explicit VariantValue(const Variant &v) : _v(&v) {}

        explicit operator bool() const { return _v && _v->type() != Variant::Void; }
        Type type() const {
            switch(_v ? _v->type() : Variant::Void) {
                case Variant::Int:
                case Variant::Real: return Number;
                case Variant::String: return String;
                case Variant::Array: return List;
                case Variant::Dictionary: return Dict;
                default: return Void;
            }
        }
        bool asBool() const { return type() == String ? asInt() != 0 : type() == Number && _v->real() != 0.0; }
        int asInt() const { return type() == String ? static_cast<int>(asDouble()) : type() == Number ? static_cast<int>(_v->integer()) : 0; }
        double asDouble() const { return type() == String ? psbNumberOf(asString()) : type() == Number ? _v->real() : 0.0; }
        float asFloat() const { return static_cast<float>(asDouble()); }
        const char *asString() const { return type() == String ? _v->string().c_str() : ""; }

        size_t size() const { return type() == List || type() == Dict ? _v->size() : 0; }
        VariantValue operator[](size_t i) const { return type() == List && i < _v->size() ? VariantValue((*_v)[i]) : VariantValue(); }
        VariantValue operator[](const char *key) const { return type() == Dict ? VariantValue((*_v)[key]) : VariantValue(); }

        double number(const char *key, double def = 0.0) const {
            const VariantValue v = (*this)[key];
            return v.type() == Number || v.type() == String ? v.asDouble() : def;
        }
        int integer(const char *key, int def = 0) const {
            const VariantValue v = (*this)[key];
            return v.type() == Number || v.type() == String ? v.asInt() : def;
        }
        std::string text(const char *key) const { return (*this)[key].asString(); }

    private:
        const Variant *_v = nullptr;
    };

} // namespace motion::core
