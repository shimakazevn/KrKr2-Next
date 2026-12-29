// Functions of the original PackinOne.dll (tjsDataPack etc.) that game scripts
// call without checking for them: the list of favourite voices, face
// thumbnails, random seeds and image sizes.
//
// The packs written here use the engine's own binary struct format, not the
// format of the original DLL.

#include "ncbind.hpp"
#include "GraphicsLoaderIntf.h"
#include "LayerIntf.h"
#include "StorageIntf.h"
#include "UtilStreams.h"
#include "tjsArray.h"
#include "tjsDictionary.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_W("ScriptsEx.dll")

namespace {

bool InstanceOf(const tTJSVariant &value, const tjs_char *name) {
    if(value.Type() != tvtObject || !value.AsObjectNoAddRef())
        return false;
    tTJSVariantClosure object = value.AsObjectClosureNoAddRef();
    return object.IsInstanceOf(0, nullptr, nullptr, name, nullptr) == TJS_S_TRUE;
}

tTJSVariant ReadOctet(const ttstr &storage) {
    std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(storage, TJS_BS_READ));
    std::vector<tjs_uint8> data(static_cast<size_t>(stream->GetSize()));
    if(!data.empty())
        stream->ReadBuffer(data.data(), static_cast<tjs_uint>(data.size()));
    return tTJSVariant(data.data(), static_cast<tjs_uint>(data.size()));
}

// FNV-1a over type tags and contents. Dictionary members are visited in sorted
// order, since their order in memory is not defined.
struct Digest {
    tjs_uint32 hash;

    void bytes(const void *data, size_t size) {
        const auto *p = static_cast<const tjs_uint8 *>(data);
        for(size_t i = 0; i < size; ++i)
            hash = (hash ^ p[i]) * 16777619u;
    }
    void tag(tjs_uint8 value) { bytes(&value, 1); }
    void string(const ttstr &value) {
        const tjs_uint32 length = static_cast<tjs_uint32>(value.length());
        bytes(&length, sizeof(length));
        bytes(value.c_str(), length * sizeof(tjs_char));
    }

    struct Members : public tTJSDispatch {
        std::vector<std::pair<ttstr, tTJSVariant>> list;
        tjs_error FuncCall(tjs_uint32, const tjs_char *, tjs_uint32 *,
                           tTJSVariant *result, tjs_int count, tTJSVariant **param,
                           iTJSDispatch2 *) override {
            if(count >= 3 &&
               !(static_cast<tjs_int>(*param[1]) & TJS_HIDDENMEMBER))
                list.emplace_back(ttstr(*param[0]), *param[2]);
            if(result)
                *result = true;
            return TJS_S_OK;
        }
    };

    void add(const tTJSVariant &value, int depth = 0) {
        tag(static_cast<tjs_uint8>(value.Type()));
        switch(value.Type()) {
            case tvtString:
                string(ttstr(value));
                break;
            case tvtInteger: {
                const tjs_int64 v = value.AsInteger();
                bytes(&v, sizeof(v));
                break;
            }
            case tvtReal: {
                const tjs_real v = value.AsReal();
                bytes(&v, sizeof(v));
                break;
            }
            case tvtOctet:
                if(const tTJSVariantOctet *octet = value.AsOctetNoAddRef())
                    bytes(octet->GetData(), octet->GetLength());
                break;
            case tvtObject: {
                if(depth > 32 || !value.AsObjectNoAddRef())
                    break;
                tTJSVariantClosure object = value.AsObjectClosureNoAddRef();
                if(InstanceOf(value, TJS_W("Array"))) {
                    tTJSVariant count;
                    object.PropGet(0, TJS_W("count"), nullptr, &count, nullptr);
                    for(tjs_int i = 0; i < static_cast<tjs_int>(count); ++i) {
                        tTJSVariant item;
                        object.PropGetByNum(TJS_IGNOREPROP, i, &item, nullptr);
                        add(item, depth + 1);
                    }
                } else if(InstanceOf(value, TJS_W("Dictionary"))) {
                    auto *members = new Members();
                    tTJSVariantClosure callback(members);
                    object.EnumMembers(TJS_IGNOREPROP, &callback, nullptr);
                    auto list = std::move(members->list);
                    members->Release();
                    std::sort(list.begin(), list.end(),
                              [](const auto &a, const auto &b) { return a.first < b.first; });
                    for(const auto &member : list) {
                        string(member.first);
                        add(member.second, depth + 1);
                    }
                }
                break;
            }
            default:
                break;
        }
    }
};

struct dataPackScripts {
    // makeDataPackDigest(data, seed = 0, salt = void, ...) -> 32 bit integer
    static tjs_error TJS_INTF_METHOD makeDataPackDigest(tTJSVariant *result, tjs_int count,
                                                        tTJSVariant **param, iTJSDispatch2 *) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        Digest digest{ 2166136261u };
        if(count >= 2 && param[1]->Type() != tvtVoid)
            digest.hash ^= static_cast<tjs_uint32>(param[1]->AsInteger());
        digest.add(*param[0]);
        if(count >= 3 && param[2]->Type() != tvtVoid)
            digest.add(*param[2]);
        if(result)
            *result = static_cast<tjs_int64>(digest.hash);
        return TJS_S_OK;
    }

    // makeDataPackThumb(layer, extension, quality) -> octet with the image file
    static tjs_error TJS_INTF_METHOD makeDataPackThumb(tTJSVariant *result, tjs_int count,
                                                       tTJSVariant **param, iTJSDispatch2 *) {
        if(count < 2)
            return TJS_E_BADPARAMCOUNT;
        iTJSDispatch2 *object = param[0]->Type() == tvtObject ? param[0]->AsObjectNoAddRef() : nullptr;
        tTJSNI_Layer *layer = nullptr;
        if(!object ||
           TJS_FAILED(object->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                                    reinterpret_cast<iTJSNativeInstance **>(&layer))) ||
           !layer || !layer->GetMainImage())
            TVPThrowExceptionMessage(TJS_W("makeDataPackThumb: no image"));

        ttstr type(*param[1]);
        type.ToLowerCase();
        if(type.length() > 0 && type[0] == TJS_W('.'))
            type = ttstr(type.c_str() + 1);
        tTVPMemoryStream stream;
        if(type == TJS_W("jpg") || type == TJS_W("jpeg")) {
            const tjs_int quality =
                count >= 3 && param[2]->Type() != tvtVoid ? static_cast<tjs_int>(*param[2]) : 90;
            TVPSaveAsJPG(nullptr, &stream, layer->GetMainImage(), ttstr(TJS_W("jpg")) + ttstr(quality),
                         nullptr);
        } else if(type == TJS_W("png")) {
            TVPSaveAsPNG(nullptr, &stream, layer->GetMainImage(), TJS_W("png"), nullptr);
        } else {
            TVPThrowExceptionMessage(TJS_W("makeDataPackThumb: unknown image format %1"), type);
        }
        if(result)
            *result = tTJSVariant(static_cast<const tjs_uint8 *>(stream.GetInternalBuffer()),
                                  static_cast<tjs_uint>(stream.GetSize()));
        return TJS_S_OK;
    }

    static constexpr char kThumbTrailerMagic[8] = { 'K', 'B', 'A', 'D', 'T', 'R', 'L', '1' };

    // saveDataPack(storage, data, options, thumbnail) -> octet with the file.
    // When thumbnail is provided (JPEG/PNG octet), prepend it so Layer.loadImages
    // reads the thumbnail directly and store the KBAD payload offset in a 16-byte trailer.
    static tjs_error TJS_INTF_METHOD saveDataPack(tTJSVariant *result, tjs_int count,
                                                  tTJSVariant **param, iTJSDispatch2 *) {
        if(count < 2)
            return TJS_E_BADPARAMCOUNT;
        const bool isArray = InstanceOf(*param[1], TJS_W("Array"));
        if(!isArray && !InstanceOf(*param[1], TJS_W("Dictionary")))
            TVPThrowExceptionMessage(TJS_W("saveDataPack: neither Array nor Dictionary"));

        tTJSVariant type;
        TVPExecuteExpression(isArray ? TJS_W("Array") : TJS_W("Dictionary"), &type);
        tTJSVariant mode(TJS_W("b"));
        tTJSVariant *params[] = { param[0], &mode };
        const tjs_error error = type.AsObjectClosureNoAddRef().FuncCall(
            0, TJS_W("saveStruct"), nullptr, nullptr, 2, params, param[1]->AsObjectNoAddRef());
        if(TJS_FAILED(error))
            return error;

        if(count >= 4 && param[3]->Type() == tvtOctet) {
            const tTJSVariantOctet *thumb = param[3]->AsOctetNoAddRef();
            if(thumb && thumb->GetLength() > 0) {
                const ttstr storage(*param[0]);
                const tTJSVariant payloadVar = ReadOctet(storage);
                const tTJSVariantOctet *payload = payloadVar.AsOctetNoAddRef();
                if(payload && payload->GetLength() > 0) {
                    std::unique_ptr<tTJSBinaryStream> out(TVPCreateStream(storage, TJS_BS_WRITE));
                    out->WriteBuffer(thumb->GetData(), thumb->GetLength());
                    out->WriteBuffer(payload->GetData(), payload->GetLength());
                    const tjs_uint64 kbadOffset = thumb->GetLength();
                    out->WriteBuffer(&kbadOffset, sizeof(kbadOffset));
                    out->WriteBuffer(kThumbTrailerMagic, sizeof(kThumbTrailerMagic));
                    out.reset();
                }
            }
        }
        if(result)
            *result = ReadOctet(ttstr(*param[0]));
        return TJS_S_OK;
    }

    static tjs_error TJS_INTF_METHOD loadDataPack(tTJSVariant *result, tjs_int count,
                                                  tTJSVariant **param, iTJSDispatch2 *) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        const ttstr storage(*param[0]);
        std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(storage, TJS_BS_READ));
        tTJSVariant value;
        bool loaded = TJS::tTJS::LoadBinaryDictionayArray(stream.get(), &value);
        if(!loaded) {
            const tjs_uint64 size = stream->GetSize();
            if(size >= sizeof(tjs_uint64) + sizeof(kThumbTrailerMagic)) {
                tjs_uint64 kbadOffset = 0;
                char trailerMagic[sizeof(kThumbTrailerMagic)] = {};
                stream->SetPosition(size - (sizeof(tjs_uint64) + sizeof(kThumbTrailerMagic)));
                stream->ReadBuffer(&kbadOffset, sizeof(kbadOffset));
                stream->ReadBuffer(trailerMagic, sizeof(trailerMagic));
                if(std::memcmp(trailerMagic, kThumbTrailerMagic, sizeof(kThumbTrailerMagic)) == 0 &&
                   kbadOffset < size - (sizeof(tjs_uint64) + sizeof(kThumbTrailerMagic))) {
                    const tjs_uint64 payloadSize =
                        (size - (sizeof(tjs_uint64) + sizeof(kThumbTrailerMagic))) - kbadOffset;
                    std::vector<tjs_uint8> buf(static_cast<size_t>(payloadSize));
                    stream->SetPosition(kbadOffset);
                    stream->ReadBuffer(buf.data(), static_cast<tjs_uint>(payloadSize));
                    tTVPMemoryStream mem;
                    mem.WriteBuffer(buf.data(), static_cast<tjs_uint>(payloadSize));
                    mem.SetPosition(0);
                    loaded = TJS::tTJS::LoadBinaryDictionayArray(&mem, &value);
                }
            }
        }
        if(!loaded) {
            // An empty list written by the Windows version is this small.
            constexpr tjs_uint64 kEmptyOriginalPack = 64;
            char magic[7] = {};
            const tjs_uint64 size = stream->GetSize();
            stream->SetPosition(0);
            if(size > sizeof(magic))
                stream->ReadBuffer(magic, sizeof(magic));
            if(std::memcmp(magic, "TJS/4s0", sizeof(magic)) != 0)
                TVPThrowExceptionMessage(TJS_W("not a data pack: %1"), storage);
            if(size > kEmptyOriginalPack)
                TVPThrowExceptionMessage(
                    TJS_W("data pack written by the Windows version cannot be read: %1"), storage);
            iTJSDispatch2 *dict = TJSCreateDictionaryObject();
            value = tTJSVariant(dict, dict);
            dict->Release();
        }
        if(result)
            *result = value;
        return TJS_S_OK;
    }
};

struct dataPackStorages {
    static tjs_error TJS_INTF_METHOD saveOctet(tTJSVariant *, tjs_int count, tTJSVariant **param,
                                               iTJSDispatch2 *) {
        if(count < 2)
            return TJS_E_BADPARAMCOUNT;
        const tTJSVariantOctet *octet = param[1]->AsOctetNoAddRef();
        std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(ttstr(*param[0]), TJS_BS_WRITE));
        if(octet && octet->GetLength() > 0)
            stream->WriteBuffer(octet->GetData(), octet->GetLength());
        delete stream.release(); // written now; a unique_ptr would let no error through
        return TJS_S_OK;
    }

    static tjs_error TJS_INTF_METHOD loadOctet(tTJSVariant *result, tjs_int count,
                                               tTJSVariant **param, iTJSDispatch2 *) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        const tTJSVariant octet = ReadOctet(ttstr(*param[0]));
        if(result)
            *result = octet;
        return TJS_S_OK;
    }
};

struct layerExImageSize {
    // Layer.fetchImageSize(storage) -> [width, height] without decoding the image
    static tjs_error TJS_INTF_METHOD fetchImageSize(tTJSVariant *result, tjs_int count,
                                                    tTJSVariant **param, iTJSDispatch2 *) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        const ttstr name(*param[0]);
        ttstr storage = name;
        if(!TVPIsExistentStorage(storage)) {
            for(const tjs_char *ext : { TJS_W(".tlg"), TJS_W(".png"), TJS_W(".jpg"), TJS_W(".jpeg"),
                                        TJS_W(".bmp"), TJS_W(".webp") }) {
                if(TVPIsExistentStorage(name + ext)) {
                    storage = name + ext;
                    break;
                }
            }
        }
        iTJSDispatch2 *header = nullptr;
        TVPLoadImageHeader(storage, &header);
        if(!header)
            TVPThrowExceptionMessage(TJS_W("fetchImageSize: no image header: %1"), name);
        tTJSVariant size[2];
        header->PropGet(0, TJS_W("width"), nullptr, &size[0], header);
        header->PropGet(0, TJS_W("height"), nullptr, &size[1], header);
        header->Release();

        iTJSDispatch2 *array = TJSCreateArrayObject();
        for(tjs_int i = 0; i < 2; ++i)
            array->PropSetByNum(TJS_MEMBERENSURE, i, &size[i], array);
        if(result)
            *result = tTJSVariant(array, array);
        array->Release();
        return TJS_S_OK;
    }
};

} // namespace

NCB_ATTACH_CLASS(dataPackScripts, Scripts) {
    RawCallback("makeDataPackDigest", &Class::makeDataPackDigest, TJS_STATICMEMBER);
    RawCallback("makeDataPackThumb", &Class::makeDataPackThumb, TJS_STATICMEMBER);
    RawCallback("saveDataPack", &Class::saveDataPack, TJS_STATICMEMBER);
    RawCallback("loadDataPack", &Class::loadDataPack, TJS_STATICMEMBER);
}

NCB_ATTACH_CLASS(dataPackStorages, Storages) {
    RawCallback("saveOctet", &Class::saveOctet, TJS_STATICMEMBER);
    RawCallback("loadOctet", &Class::loadOctet, TJS_STATICMEMBER);
}

NCB_ATTACH_CLASS(layerExImageSize, Layer) {
    RawCallback("fetchImageSize", &Class::fetchImageSize, TJS_STATICMEMBER);
}
