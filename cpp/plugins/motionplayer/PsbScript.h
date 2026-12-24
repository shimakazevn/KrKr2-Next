//
// PsbScript.h — a value of a PSB file as a script sees it: PSBDispatch of emoteplayer.dll (0x10021cc0 to 0x10022ad0).
//
// Nothing is converted before it is asked for, and nothing can be changed: a script that wants to change the metadata has to
// make a dictionary of its own, as with the original.
//
#pragma once

#include <algorithm>
#include <memory>
#include <utility>

#include "tjs.h"
#include "tjsObject.h"
#include "core/PsbObject.h"
#include "psbfile/PSBFile.h"

namespace motion::script {

    class PsbDispatch : public tTJSDispatch {
    public:
        using File = std::shared_ptr<const PSB::PSBFile>; // the bytes of value belong to it

        PsbDispatch(File file, const core::PsbValue &value) : _file(std::move(file)), _value(value) {}

        const core::PsbValue &value() const { return _value; }
        // The object behind a value of a script, if it is one of these and still valid.
        static const PsbDispatch *of(const tTJSVariant &v) {
            if(v.Type() != tvtObject) return nullptr;
            const auto *d = dynamic_cast<const PsbDispatch *>(v.AsObjectNoAddRef());
            return d && d->_valid ? d : nullptr;
        }

        static tTJSVariant wrap(const File &file, const core::PsbValue &v) {
            switch(v.type()) {
                case core::PsbValue::Void: return tTJSVariant();
                case core::PsbValue::Bool: return tTJSVariant(static_cast<tjs_int>(v.asBool()));
                case core::PsbValue::Int: return tTJSVariant(static_cast<tjs_int64>(v.asInt64()));
                case core::PsbValue::Real: return tTJSVariant(static_cast<tjs_real>(v.asDouble()));
                case core::PsbValue::String: return tTJSVariant(ttstr(v.asString()));
                case core::PsbValue::Resource: {
                    const auto [index, extra] = v.resource(); // the structure is kept without them
                    const auto &all = extra ? file->extraResources : file->resources;
                    // sorted by their numbers; those that nothing uses are missing
                    const auto at = std::lower_bound(all.begin(), all.end(), index, [](const auto &r, uint32_t n) { return r->index.value_or(0) < n; });
                    if(at != all.end() && (*at)->index == index) return tTJSVariant((*at)->bytes().data(), static_cast<tjs_uint>((*at)->bytes().size()));
                    return tTJSVariant();
                }
                default: {
                    auto *object = new PsbDispatch(file, v);
                    tTJSVariant out(object, object);
                    object->Release();
                    return out;
                }
            }
        }

        tjs_error PropGet(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *, tTJSVariant *result, iTJSDispatch2 *) override {
            if(!name) return TJS_E_NOTIMPL;
            if(!_valid) return TJS_E_INVALIDOBJECT;
            if(_value.type() == core::PsbValue::List) {
                if(TJS_strcmp(name, TJS_W("count")) != 0) return TJS_E_MEMBERNOTFOUND;
                if(result) *result = static_cast<tjs_int>(_value.size());
                return TJS_S_OK;
            }
            return answer(_value.find(ttstr(name).AsStdString().c_str()), flag, result);
        }
        tjs_error PropGetByNum(tjs_uint32 flag, tjs_int num, tTJSVariant *result, iTJSDispatch2 *) override {
            if(!_valid) return TJS_E_INVALIDOBJECT;
            if(_value.type() != core::PsbValue::List) return TJS_E_MEMBERNOTFOUND;
            const auto count = static_cast<tjs_int>(_value.size());
            if(num < 0) num += count;
            return answer(num >= 0 && num < count ? _value[static_cast<size_t>(num)] : core::PsbValue(), flag, result);
        }
        tjs_error GetCount(tjs_int *result, const tjs_char *name, tjs_uint32 *, iTJSDispatch2 *) override {
            if(!_valid) return TJS_E_INVALIDOBJECT;
            if(name || _value.type() != core::PsbValue::Dict) return TJS_E_NOTIMPL;
            if(result) *result = static_cast<tjs_int>(_value.size());
            return TJS_S_OK;
        }
        // Name, flags and value of each member; a list gives its numbers as names.
        tjs_error EnumMembers(tjs_uint32 flag, tTJSVariantClosure *callback, iTJSDispatch2 *) override {
            if(!_valid) return TJS_E_INVALIDOBJECT;
            const bool list = _value.type() == core::PsbValue::List, values = !(flag & TJS_ENUM_NO_VALUE);
            for(size_t i = 0; i < _value.size(); ++i) {
                const auto item = list ? std::make_pair(std::string(), _value[i]) : _value.entry(i);
                tTJSVariant name = list ? tTJSVariant(ttstr(static_cast<tjs_int>(i))) : tTJSVariant(ttstr(item.first.c_str())), flags(static_cast<tjs_int>(0)), value, go;
                if(values) value = wrap(_file, item.second);
                tTJSVariant *p[] = { &name, &flags, &value };
                const tjs_error error = callback->FuncCall(0, nullptr, nullptr, &go, values ? 3 : 2, p, nullptr);
                if(TJS_FAILED(error)) return error;
                if(!go.operator bool()) break;
            }
            return TJS_S_OK;
        }
        // Everything that would change it, or call it
        tjs_error FuncCall(tjs_uint32, const tjs_char *, tjs_uint32 *, tTJSVariant *, tjs_int, tTJSVariant **, iTJSDispatch2 *) override { return TJS_E_NOTIMPL; }
        tjs_error FuncCallByNum(tjs_uint32, tjs_int, tTJSVariant *, tjs_int, tTJSVariant **, iTJSDispatch2 *) override { return TJS_E_NOTIMPL; }
        tjs_error PropSet(tjs_uint32, const tjs_char *, tjs_uint32 *, const tTJSVariant *, iTJSDispatch2 *) override { return TJS_E_NOTIMPL; }
        tjs_error PropSetByNum(tjs_uint32, tjs_int, const tTJSVariant *, iTJSDispatch2 *) override { return TJS_E_NOTIMPL; }
        tjs_error DeleteMember(tjs_uint32, const tjs_char *, tjs_uint32 *, iTJSDispatch2 *) override { return TJS_E_NOTIMPL; }
        tjs_error DeleteMemberByNum(tjs_uint32, tjs_int, iTJSDispatch2 *) override { return TJS_E_NOTIMPL; }
        tjs_error Invalidate(tjs_uint32, const tjs_char *name, tjs_uint32 *, iTJSDispatch2 *) override {
            if(name) return TJS_E_NOTIMPL;
            if(!_valid) return TJS_E_INVALIDOBJECT;
            _valid = false;
            return TJS_S_TRUE;
        }
        tjs_error IsValid(tjs_uint32, const tjs_char *, tjs_uint32 *, iTJSDispatch2 *) override { return _valid ? TJS_S_TRUE : TJS_S_FALSE; }
        tjs_error IsInstanceOf(tjs_uint32, const tjs_char *name, tjs_uint32 *, const tjs_char *className, iTJSDispatch2 *) override {
            if(name) return TJS_E_NOTIMPL;
            const tjs_char *own = _value.type() == core::PsbValue::List ? TJS_W("Array") : TJS_W("Dictionary");
            return TJS_strcmp(className, own) == 0 ? TJS_S_TRUE : TJS_S_FALSE;
        }

    private:
        tjs_error answer(const core::PsbValue &v, tjs_uint32 flag, tTJSVariant *result) const {
            if(!v && (flag & TJS_MEMBERMUSTEXIST)) return TJS_E_MEMBERNOTFOUND;
            if(result) *result = v ? wrap(_file, v) : tTJSVariant();
            return TJS_S_OK;
        }

        File _file;
        core::PsbValue _value;
        bool _valid = true;
    };

} // namespace motion::script
