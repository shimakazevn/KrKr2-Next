#include "PSBFile.h"
#include "visual/PerfSwitch.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <memory>
#include <zlib.h>
#include "PSBContainer.h"

#ifdef __ANDROID__
#include <android/log.h>
#endif

#include "EMoteCTX.h"
#include "PSBPacked.h"
#include "ncbind.hpp"

#define LOGGER spdlog::get("plugin")

namespace PSB {

    void PSBFile::resetState() {
        charset = PSBArray();
        namesData = PSBArray();
        nameIndexes = PSBArray();
        names.clear();

        stringOffsets = PSBArray();
        strings.clear();
        _stringSearchCache.clear(); // [OPTIMIZATION] clear string cache

        chunkOffsets = PSBArray();
        chunkLengths = PSBArray();
        resources.clear();

        extraChunkOffsets = PSBArray();
        extraChunkLengths = PSBArray();
        extraResources.clear();

        _root.reset();
        _structure.reset();
        _depth = 0, _values = 0;
        for(auto &k : _known) k.clear();
        _header = PSBHeader{};
        _type = PSBType::PSB;
    }

    void PSBFile::loadKeys(TJS::tTJSBinaryStream *stream) {
        const size_t len = nameIndexes.value.size();
        std::uint64_t all = 0;
        names.reserve(len);
        for(int i = 0; i < len; i++) {
            stream->SetPosition(static_cast<std::uint64_t>(_header.offsetNames) + nameIndexes[i]);
            names.push_back(PSB::Extension::readStringZeroTrim(stream));
            if((all += stream->GetPosition() - _header.offsetNames - nameIndexes[i]) > kMostNames)
                throw std::runtime_error("names of a PSB file lie on each other");
        }
    }

    void PSBFile::loadNames() {
        const size_t len = nameIndexes.value.size();
        size_t all = 0;
        names.reserve(len);
        for(int i = 0; i < len; i++) {
            std::string codepoints;
            const auto of = [](const PSBArray &a, std::uint32_t k) {
                if(k >= a.value.size()) throw std::runtime_error("a name of a PSB file leads out of its table");
                return a.value[k];
            };
            const auto index = nameIndexes[i];
            auto chr = of(namesData, index);
            while(chr != u'\0') {
                if(codepoints.size() > namesData.value.size() || ++all > kMostNames)
                    throw std::runtime_error("a name of a PSB file leads in a circle");
                const auto code = of(namesData, chr);
                const auto d = of(charset, code);
                const auto realChr = chr - d;
                codepoints.push_back(realChr);

                chr = code;
            }

            std::reverse(codepoints.begin(), codepoints.end()); // little endian
            names.push_back(std::move(codepoints));
        }
    }

    void PSBFile::loadString(std::unique_ptr<PSB::PSBString> &str,
                             TJS::tTJSBinaryStream *stream) {
        assert(str->index.has_value() && "Index can not be null");
        auto idx = str->index.value();
        
        // [OPTIMIZATION]: Use a hash map cache instead of std::find_if to turn O(N^2) search into O(1)
        auto cacheIt = _stringSearchCache.find(idx);
        if (cacheIt != _stringSearchCache.end()) {
            str = std::make_unique<PSBString>(strings[cacheIt->second]);
            return;
        }

        if(idx >= stringOffsets.value.size())
            throw std::runtime_error("a text of a PSB file that is not there");
        stream->SetPosition(static_cast<std::uint64_t>(_header.offsetStringsData) + stringOffsets.value[idx]);
        auto strValue = PSB::Extension::readStringZeroTrim(stream);

        str->value = strValue;
        _values += strValue.size() / 16; // long texts that lie on each other
        
        // Save to vector and map cache
        _stringSearchCache[idx] = strings.size();
        strings.emplace_back(*str);
    }

    std::shared_ptr<PSB::PSBList>
    PSBFile::loadList(TJS::tTJSBinaryStream *stream, bool lazyLoad) {
        auto offsets = PSB::PSBList::loadIntoList(
            stream->ReadI8LE() -
                static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
            stream);
        const size_t pos = stream->GetPosition();
        auto list = std::make_shared<PSB::PSBList>(offsets.size());
        std::optional<std::uint32_t> maxOffset{};
        size_t endPos = pos;
        if(lazyLoad && !offsets.empty()) {
            maxOffset = *std::max_element(offsets.cbegin(), offsets.cend());
        }
        for(const auto offset : offsets) {
            stream->SetPosition(pos + offset);
            auto obj = unpack(stream);
            if(obj != nullptr) {
                list->push_back(obj);
            }

            if(lazyLoad && offset == maxOffset) {
                endPos = stream->GetPosition();
            }
        }

        if(lazyLoad) {
            stream->SetPosition(endPos);
        }
        return std::move(list);
    }

    std::shared_ptr<PSB::PSBDictionary>
    PSBFile::loadObjects(TJS::tTJSBinaryStream *stream, bool lazyLoad) {
        const auto names = PSB::PSBList::loadIntoList(
            stream->ReadI8LE() -
                static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
            stream);
        const auto offsets = PSB::PSBList::loadIntoList(
            stream->ReadI8LE() -
                static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
            stream);
        auto pos = stream->GetPosition();
        auto dictionary = std::make_shared<PSB::PSBDictionary>(names.size());
        std::optional<std::uint32_t> maxOffset{};
        auto endPos = pos;
        if(lazyLoad && !offsets.empty()) {
            maxOffset = *std::max_element(offsets.cbegin(), offsets.cend());
        }

        for(size_t i = 0; i < names.size(); i++) {
            const auto nameIdx = names[i];
            if(nameIdx >= PSBFile::names.size()) {
                LOGGER->warn("Bad PSB format: at position:{}, name index {} >= "
                             "Names count ({}), skipping.",
                             pos, nameIdx, PSBFile::names.size());
                continue;
            }
            auto name = PSBFile::names[nameIdx];
            std::shared_ptr<PSB::IPSBValue> obj = nullptr;
            std::uint32_t offset = 0;
            if(i < offsets.size()) {
                offset = offsets[i];
                stream->SetPosition(pos + offset);
                obj = unpack(stream, lazyLoad);
            } else {
                LOGGER->warn("Bad PSB format: at position:{}, offset index {} "
                             ">= offsets count ({}), skipping.",
                             pos, i, offsets.size());
            }

            if(obj != nullptr) {
                if(auto *c = dynamic_cast<IPSBChild *>(obj.get())) {
                    c->parent = dictionary;
                }

                dictionary->emplace(name, obj);
            }

            if(lazyLoad && offset == maxOffset) {
                endPos = stream->GetPosition();
            }
        }

        if(lazyLoad) {
            stream->SetPosition(endPos);
        }
        return std::move(dictionary);
    }

    std::shared_ptr<PSBDictionary>
    PSBFile::loadObjectsV1(TJS::tTJSBinaryStream *stream, bool lazyLoad) {
        auto offsets = PSB::PSBList::loadIntoList(
            stream->ReadI8LE() -
                static_cast<std::uint8_t>(PSBObjType::ArrayN1) + 1,
            stream);
        std::optional<std::uint32_t> maxOffset{};
        if(lazyLoad && !offsets.empty()) {
            maxOffset = *std::max_element(offsets.cbegin(), offsets.cend());
        }
        const auto pos = stream->GetPosition();
        auto endPos = pos;
        auto dictionary = std::make_shared<PSBDictionary>(offsets.size());
        for(const auto offset : offsets) {
            stream->SetPosition(pos + offset);
            PSBNumber nameIdx(static_cast<PSBObjType>(stream->ReadI8LE()),
                              stream);
            const auto nameAt = static_cast<std::uint32_t>(static_cast<int>(nameIdx));
            if(nameAt >= PSBFile::names.size()) throw std::runtime_error("a name of a PSB file that is not there");
            auto name = PSBFile::names[nameAt];
            auto obj = unpack(stream, lazyLoad);
            if(obj != nullptr) {
                if(auto *c = dynamic_cast<IPSBChild *>(obj.get())) {
                    c->parent = dictionary;
                }

                dictionary->emplace(name, obj);
            }

            if(lazyLoad && offset == maxOffset) {
                endPos = stream->GetPosition();
            }
        }

        if(lazyLoad) {
            stream->SetPosition(endPos);
        }

        return std::move(dictionary);
    }

    // A scenario file holds about half a million values, of which a scene reads
    // a few thousand, so its lists and dictionaries are built when first read.
    class PSBFile::LazyParser : public PSBLazySource {
    public:
        LazyParser(const PSBFile &file, const void *data, tjs_uint size) :
            _stream(nullptr, size) {
            memcpy(_stream.GetInternalBuffer(), data, size);
            _parser._header = file._header;
            _parser.names = file.names;
            _parser.stringOffsets = file.stringOffsets;
            _parser.chunkLengths = file.chunkLengths;
            _parser.extraChunkLengths = file.extraChunkLengths;
        }

        ~LazyParser() noexcept override {} // the stream lies in the memory: nothing to go wrong

        static std::shared_ptr<IPSBValue>
        root(const std::shared_ptr<LazyParser> &self) {
            self->_parser._lazySource = self;
            self->_stream.SetPosition(self->_parser._header.offsetEntries);
            return self->_parser.unpack(&self->_stream);
        }

        void fill(PSBDictionary &dict, std::uint32_t pos) override {
            read(pos, [&] {
                dict.take(*(_parser._header.version != 1
                                ? _parser.loadObjects(&_stream)
                                : _parser.loadObjectsV1(&_stream)));
            });
        }

        void fill(PSBList &list, std::uint32_t pos) override {
            read(pos, [&] { list.take(*_parser.loadList(&_stream)); });
        }

    private:
        template <typename F>
        void read(std::uint32_t pos, F &&f) {
            try {
                _stream.SetPosition(pos);
                f();
            } catch(const std::exception &e) {
                LOGGER->error("Bad PSB data at position {}: {}", pos, e.what());
            } catch(const eTJS &e) {
                LOGGER->error("Bad PSB data at position {}: {}", pos, e.GetMessage().AsStdString());
            }
        }

        PSBFile _parser{};
        tTVPMemoryStream _stream;
    };

    std::shared_ptr<PSB::IPSBValue>
    PSBFile::unpack(TJS::tTJSBinaryStream *stream, bool lazyLoad) {
        struct Deeper {
            int &depth;
            explicit Deeper(int &d) : depth(d) { ++depth; }
            ~Deeper() { --depth; }
        } const deeper(_depth);
        // Lists can share what is in them. A few of them in each other are 2^n values then, though the file is small.
        if(_depth > kDeepest || ++_values > stream->GetSize() * 8 + 65536)
            throw std::runtime_error("lists of a PSB file lie too deep in each other");
        return unpackValue(stream, lazyLoad);
    }

    std::shared_ptr<PSB::IPSBValue>
    PSBFile::unpackValue(TJS::tTJSBinaryStream *stream, bool lazyLoad) {

        auto typeByte = stream->ReadI8LE();

        switch(auto type = static_cast<PSB::PSBObjType>(typeByte)) {
            case PSB::PSBObjType::None:
                return nullptr;
            case PSB::PSBObjType::Null:
                return std::make_shared<PSB::PSBNull>();
            case PSB::PSBObjType::False:
            case PSB::PSBObjType::True:
                return std::make_shared<PSB::PSBBool>(type ==
                                                      PSB::PSBObjType::True);
            case PSB::PSBObjType::NumberN0:
            case PSB::PSBObjType::NumberN1:
            case PSB::PSBObjType::NumberN2:
            case PSB::PSBObjType::NumberN3:
            case PSB::PSBObjType::NumberN4:
            case PSB::PSBObjType::NumberN5:
            case PSB::PSBObjType::NumberN6:
            case PSB::PSBObjType::NumberN7:
            case PSB::PSBObjType::NumberN8:
            case PSB::PSBObjType::Float0:
            case PSB::PSBObjType::Float:
            case PSB::PSBObjType::Double:
                return std::make_shared<PSB::PSBNumber>(type, stream);
            case PSB::PSBObjType::ArrayN1:
            case PSB::PSBObjType::ArrayN2:
            case PSB::PSBObjType::ArrayN3:
            case PSB::PSBObjType::ArrayN4:
            case PSB::PSBObjType::ArrayN5:
            case PSB::PSBObjType::ArrayN6:
            case PSB::PSBObjType::ArrayN7:
            case PSB::PSBObjType::ArrayN8:
                return std::make_shared<PSB::PSBArray>(
                    typeByte -
                        static_cast<std::int8_t>(PSB::PSBObjType::ArrayN1) + 1,
                    stream);
            case PSB::PSBObjType::StringN1:
            case PSB::PSBObjType::StringN2:
            case PSB::PSBObjType::StringN3:
            case PSB::PSBObjType::StringN4: {
                auto str = std::make_unique<PSB::PSBString>(
                    typeByte -
                        static_cast<std::int8_t>(PSB::PSBObjType::StringN1) + 1,
                    stream);
                if(lazyLoad) {
                    const auto foundStr = std::find_if(
                        strings.begin(), strings.end(),
                        [&str](const PSB::PSBString &s) {
                            return s.index.has_value() && s.index == str->index;
                        });
                    if(foundStr == strings.end()) {
                        strings.emplace_back(*str);
                    } else {
                        str = std::make_unique<PSB::PSBString>(*foundStr);
                    }
                } else {
                    loadString(str, stream);
                }

                return std::move(str);
            }
            case PSB::PSBObjType::ResourceN1:
            case PSB::PSBObjType::ResourceN2:
            case PSB::PSBObjType::ResourceN3:
            case PSB::PSBObjType::ResourceN4:
            case PSB::PSBObjType::ExtraChunkN1:
            case PSB::PSBObjType::ExtraChunkN2:
            case PSB::PSBObjType::ExtraChunkN3:
            case PSB::PSBObjType::ExtraChunkN4: {
                const bool isExtra = type >= PSB::PSBObjType::ExtraChunkN1;
                auto &resList = isExtra ? extraResources : resources;
                auto res = std::make_shared<PSBResource>(
                    typeByte -
                        static_cast<std::uint8_t>(
                            isExtra ? PSB::PSBObjType::ExtraChunkN1
                                    : PSB::PSBObjType::ResourceN1) +
                        1,
                    stream);
                res->isExtra = isExtra;
                if(res->index.value_or(0) >= (isExtra ? extraChunkLengths : chunkLengths).value.size())
                    throw std::runtime_error("a resource of a PSB file that is not there");
                auto &known = _known[isExtra][*res->index];
                if(!known)
                    resList.push_back(known = res);
                return known;
            }
            case PSB::PSBObjType::List:
                if(auto source = _lazySource.lock()) {
                    return std::make_shared<PSBList>(
                        std::move(source),
                        static_cast<std::uint32_t>(stream->GetPosition()));
                }
                return loadList(stream, lazyLoad);
            case PSB::PSBObjType::Objects:
                if(auto source = _lazySource.lock()) {
                    return std::make_shared<PSBDictionary>(
                        std::move(source),
                        static_cast<std::uint32_t>(stream->GetPosition()));
                }
                return _header.version != 1 ? loadObjects(stream, lazyLoad)
                                            : loadObjectsV1(stream, lazyLoad);
            default:
                LOGGER->error("unknown psbObjType: 0x{:02X} at stream pos {}",
                              static_cast<unsigned>(typeByte),
                              stream->GetPosition());
                return nullptr;
        }
    }

    // A plain file where it lies. While it is being loaded there is one stream; later it is opened for each part, so that no handle stays
    // open for a model that has its textures. (In an archive, opening can mean to unpack megabytes.)
    class StorageSource : public PSB::Container::Source {
    public:
        StorageSource(const ttstr &name, size_t size, TJS::tTJSBinaryStream *loading) : _name(TVPGetPlacedPath(name)), _size(size), _loading(loading) {}
        void loaded() { _loading = nullptr; }
        size_t size() const override { return _size; }
        bool read(size_t at, size_t size, std::uint8_t *out) const override {
            if(at > _size || size > _size - at) return false;
            try {
                const std::unique_ptr<TJS::tTJSBinaryStream> own(_loading || _name.IsEmpty() ? nullptr : TVPCreateStream(_name));
                auto *s = _loading ? _loading : own.get();
                if(!s || s->GetSize() != _size) return false; // another file by now
                if(s->Seek(static_cast<tjs_int64>(at), TJS_BS_SEEK_SET) != at) return false;
                return s->Read(out, static_cast<tjs_uint>(size)) == size;
            } catch(...) { // the storage is gone
                return false;
            }
        }

    private:
        ttstr _name;
        size_t _size;
        TJS::tTJSBinaryStream *_loading;
    };

    bool PSBFile::loadPSBFile(const ttstr &filePath) {
        std::string why;
        try {
            return load(filePath);
        } catch(const std::exception &e) {
            why = e.what();
        } catch(const eTJS &e) {
            why = e.GetMessage().AsStdString();
        }
        LOGGER->warn("damaged PSB file: {} ({})", why, filePath.AsStdString());
        resetState();
        return false;
    }

    bool PSBFile::load(const ttstr &_filePath) {
        ttstr filePath = _filePath;
        if(filePath.StartsWith(TJS_W("lzfs://./"))) {
            filePath = ttstr(filePath.c_str() + 9);
        } else if(filePath.StartsWith(TJS_W("lzfs://"))) {
            filePath = ttstr(filePath.c_str() + 7);
        }
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_INFO, "krkr2-psb",
            "loadPSBFile: %s (orig=%s)", filePath.AsStdString().c_str(), _filePath.AsStdString().c_str());
#endif
        LOGGER->debug("load psb file: {}", filePath.AsStdString());
        resetState();
        const std::unique_ptr<TJS::tTJSBinaryStream> held(TVPCreateStream(filePath));
        auto *s = held.get();
        if(!s)
            return false;

        size_t readSize = s->GetSize();
        if(readSize < 9 || readSize > 0x7FFFFFFF)
            return false;

        // The resources of a model; its bytes come when they are wanted.
        const auto keep = [&](PSB::Container::Model &model) {
            _structure = std::move(model.structure);
            for(const bool extra : { false, true }) {
                auto &from = extra ? model.extra : model.main;
                auto &all = extra ? extraResources : resources;
                all.reserve(from.size());
                for(size_t i = 0; i < from.size(); ++i) {
                    auto res = std::make_shared<PSBResource>();
                    res->isExtra = extra;
                    res->index = static_cast<std::uint32_t>(i);
                    if(model.source) {
                        res->later = [source = model.source, place = (extra ? model.extraAt : model.mainAt)[i]](std::vector<std::uint8_t> &out) -> const char * {
                            const auto e = PSB::Container::fetch(*source, place, out);
                            return e == PSB::Container::Error::None ? nullptr : PSB::Container::text(e);
                        };
                    } else {
                        res->data = std::move(from[i]);
                        if(res->data.empty() && _structure->resourceAt(static_cast<std::uint32_t>(i), extra).second != 0)
                            res->later = [](std::vector<std::uint8_t> &) { return PSB::Container::text(PSB::Container::Error::NoResource); };
                    }
                    all.push_back(std::move(res));
                }
            }
            _type = PSBType::Motion;
        };
        const auto readInParts = [&](const std::shared_ptr<const PSB::Container::Source> &source) {
            PSB::Container::Model model;
            if(!source || !PSB::Container::splitLazily(source, static_cast<std::uint32_t>(_seed), model)) return false;
            keep(model);
            return true;
        };
        const bool inParts = _keepStructure && PERF_SWITCH("lazychunk", 1) && !PERF_SWITCH("psbtree", 0);
        if(inParts) { // a plain file: what is not wanted stays in the storage
            char mark[4] = {};
            s->Read(mark, 4);
            if(std::memcmp(mark, "PSB", 4) == 0) {
                const auto source = std::make_shared<StorageSource>(filePath, readSize, s);
                const bool done = readInParts(source);
                source->loaded();
                if(done)
                    return true;
            }
            s->SetPosition(0);
        }

        PSB::Container::Bytes file(readSize);
        s->ReadBuffer(file.data(), static_cast<tjs_uint>(readSize));

        const auto unpackStart = std::chrono::steady_clock::now();
        const auto refuse = [&](const char *why) {
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_WARN, "krkr2-psb", "%s file=%s", why, filePath.AsStdString().c_str());
#endif
            LOGGER->warn("{}: {}", why, filePath.AsStdString());
            return false;
        };

        if(inParts) {
            if(const auto frame = PSB::Container::Frame::open(file)) {
                if(readInParts(frame)) return true;
                file.resize(frame->size()); // something else is in it: all of it, then
                if(!frame->read(0, file.size(), file.data())) return refuse(PSB::Container::text(PSB::Container::Error::BadFrame));
            }
        }

        // LZ4 frames and MDF come off first (PSBContainer.h), then the pack of the mobile assets (textures as WebP or AVIF, PSBPacked.h).
        if(const auto e = PSB::Container::unwrap(file); e != PSB::Container::Error::None && e != PSB::Container::Error::TooShort)
            return refuse(PSB::Container::text(e));
        if(PSBPacked::isPacked(file.data(), file.size())) {
            if(inParts) {
                if(const auto packed = PSBPacked::Packed::open(file)) {
                    if(readInParts(packed)) return true;
                    file.resize(packed->size()); // something else is in it: all of it, then
                    if(!packed->read(0, file.size(), file.data())) file.clear();
                }
            } else {
                file = PSBPacked::unpack(std::move(file));
            }
            if(file.size() < 16) return refuse("packed PSB is damaged");
        }
        if(file.size() < 16) return refuse("too short for a PSB file");
        if(file.size() != readSize) {
            [[maybe_unused]] const int ms = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - unpackStart).count());
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_INFO, "krkr2-psb", "unpacked: %zu -> %zu bytes, %d ms", readSize, file.size(), ms);
#endif
            LOGGER->debug("unpacked: {} -> {} bytes ({})", readSize, file.size(), filePath.AsStdString());
        }

        // A model is read through its structure only, so no tree of objects is made of it: just the resources.
        if(_keepStructure && !PERF_SWITCH("psbtree", 0)) {
            PSB::Container::Model model;
            if(PSB::Container::split(file, static_cast<std::uint32_t>(_seed), model)) {
                keep(model);
                return true;
            }
        } else if(_keepStructure) {
            _structure = motion::core::PsbObject::structure(file.data(), file.size(), static_cast<std::uint32_t>(_seed));
        }

        // Everything else, and what the structure cannot be read of, goes on with the tree of objects.
        readSize = file.size();
        uint8_t *fileData = file.data();
        const auto freeFileData = [&]() { file = PSB::Container::Bytes(); };
        char sign[4];
        memcpy(sign, fileData, 4);

        // Legacy safety net: some E-mote exporters prepend a small
        // proprietary metadata block before the PSB signature.
        if(std::memcmp(sign, "\x04\x22\x4D\x18", 4) == 0) {
            bool found = false;
            for(size_t skip = 4; skip + 4 <= readSize && skip < 64; skip++) {
                if(std::memcmp(fileData + skip, PsbSignature, 4) == 0) {
                    memmove(fileData, fileData + skip, readSize - skip);
                    readSize -= skip;
                    memcpy(sign, fileData, 4);
                    found = true;
                    break;
                }
            }
            if(!found) {
                LOGGER->warn("E-mote header found but no PSB signature: {}",
                             filePath.AsStdString());
                freeFileData();
                return false;
            }
        }

        bool isMdf = ((sign[0] & ~0x20) == 'M') &&
                     ((sign[1] & ~0x20) == 'D') &&
                     ((sign[2] & ~0x20) == 'F') &&
                     sign[3] == '\0';

        if(!isMdf &&
           std::strcmp(sign, PsbSignature) != 0 &&
           std::strcmp(sign, MflSignature) != 0) {
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_WARN, "krkr2-psb",
                "REJECTED sign=%02x%02x%02x%02x file=%s",
                sign[0], sign[1], sign[2], sign[3],
                filePath.AsStdString().c_str());
#endif
            LOGGER->warn("Not a PSB/MDF/MFL file: {}", filePath.AsStdString());
            freeFileData();
            return false;
        }

        size_t psbSize;
        if(isMdf) {
            uint32_t uncompressedSize;
            memcpy(&uncompressedSize, fileData + 4, 4);
            psbSize = uncompressedSize;
            if(psbSize / 1032 > readSize) return refuse("packed PSB says more than zlib can make of it");
        } else {
            psbSize = readSize;
        }

        tTVPMemoryStream stream{ nullptr, static_cast<tjs_uint>(psbSize) };

        if(isMdf) {
            uLongf destLen = static_cast<uLongf>(psbSize);
            int zResult = uncompress(
                static_cast<Bytef *>(stream.GetInternalBuffer()), &destLen,
                fileData + 8, static_cast<uLong>(readSize - 8));
            freeFileData();

            if(zResult != Z_OK) {
                LOGGER->warn("MDF decompression failed: zlib error {} ({})",
                             zResult, filePath.AsStdString());
                return false;
            }
            LOGGER->debug("MDF decompressed: {} -> {} bytes ({})",
                          readSize, destLen, filePath.AsStdString());
        } else {
            memcpy(stream.GetInternalBuffer(), fileData, readSize);
            freeFileData();
        }

        stream.SetPosition(0);
        _header = PSB::parsePSBHeader(&stream);

        // ----------------------------------------------------------
        // E-mote (EMT) header decryption.
        // Games built on the E-mote SDK ship PSB files whose header
        // offsets are encrypted with a XorShift128 stream cipher keyed
        // by a per-title 32-bit seed. When the TJS side did not provide
        // a seed via setEmotePSBDecryptSeed, try the built-in known
        // seeds and validate them against the Adler32 checksum stored
        // inside the header itself.
        // ----------------------------------------------------------
        const auto fileSize = static_cast<std::uint32_t>(stream.GetSize());
        const bool headerLooksEncrypted =
            _header.version > 1 &&
            (_header.offsetEncrypt >= fileSize ||
             _header.offsetNames >= fileSize ||
             (_header.offsetEncrypt == 0 && _header.offsetNames == 0));

        std::uint32_t effSeed = static_cast<std::uint32_t>(_seed);

        static constexpr std::uint32_t kKnownEmoteSeeds[] = {
            0x174E897Du, // Maitetsu Last Run!! (emotedx.xp3)
        };

        // PSBv2 keeps a clean header but encrypts the body region
        // [offsetEncrypt, offsetChunkOffsets) - the seed is still required.
        const bool v2BodyEncrypted = _header.version == 2 &&
            _header.offsetEncrypt < _header.offsetChunkOffsets &&
            _header.offsetChunkOffsets <= fileSize;

        if(!headerLooksEncrypted && v2BodyEncrypted && effSeed == 0) {
            // probe known seeds: the first decrypted body byte at
            // offsetEncrypt must be a valid PSB array type (names trie)
            const size_t probeLen = std::min<size_t>(
                64, _header.offsetChunkOffsets - _header.offsetEncrypt);
            std::uint8_t probe[64] = {};
            stream.SetPosition(_header.offsetEncrypt);
            stream.ReadBuffer(probe, static_cast<tjs_uint>(probeLen));
            for(const auto seed : kKnownEmoteSeeds) {
                std::uint32_t key[4] = { 0x075BCD15u, 0x159A55E5u,
                                         0x1F123BB5u, seed };
                EMoteCTX probeCtx{};
                init_emote_ctx(&probeCtx, key);
                emote_decrypt(&probeCtx, probe,
                              static_cast<std::uint32_t>(probeLen));
                if(probe[0] >= 0x0D && probe[0] <= 0x14) {
                    effSeed = seed;
#ifdef __ANDROID__
                    __android_log_print(ANDROID_LOG_INFO, "krkr2-psb",
                        "auto-detected EMT seed (v2 body): 0x%08X", seed);
#endif
                    LOGGER->info("auto-detected EMT seed (v2 body): {:#x} ({})",
                                 seed, filePath.AsStdString());
                    break;
                }
            }
        }

        if(headerLooksEncrypted && effSeed == 0) {
            const size_t blockLen = _header.version > 3 ? 48
                : (_header.version > 2 ? 36 : 32);
            std::uint8_t cipher[48] = {};
            std::uint8_t plain[48] = {};
            stream.SetPosition(8);
            bool haveBlock = true;
            if(stream.GetSize() >= 8 + blockLen) {
                stream.ReadBuffer(cipher, static_cast<tjs_uint>(blockLen));
            } else {
                haveBlock = false;
            }
            if(haveBlock) {
                for(const auto seed : kKnownEmoteSeeds) {
                    std::uint32_t key[4] = { 0x075BCD15u, 0x159A55E5u,
                                             0x1F123BB5u, seed };
                    EMoteCTX probe{};
                    init_emote_ctx(&probe, key);
                    std::memcpy(plain, cipher, blockLen);
                    emote_decrypt(&probe, plain,
                                  static_cast<std::uint32_t>(blockLen));

                    // structural check: all offset words must point inside
                    // the file and entries must be before chunk data
                    std::uint32_t w[12] = {};
                    std::memcpy(w, plain, blockLen);
                    bool sane = true;
                    for(size_t i = 0; i < 8; i++) {
                        if(w[i] < 0x28 ||
                           w[i] > static_cast<std::uint32_t>(stream.GetSize())) {
                            sane = false;
                            break;
                        }
                    }
                    if(sane && !(w[7] < w[6])) {
                        sane = false;
                    }
                    // checksum validation (v3+: last word of the block)
                    if(sane && _header.version > 2) {
                        uLong ad = adler32(
                            adler32(0L, Z_NULL, 0), plain, 32);
                        if(_header.version > 3) {
                            // v4 continues over the 3 extra-offset words
                            ad = adler32(ad, plain + 36, 12);
                        }
                        sane = (static_cast<std::uint32_t>(ad) == w[8]);
                    }
                    if(sane) {
                        effSeed = seed;
#ifdef __ANDROID__
                        __android_log_print(ANDROID_LOG_INFO, "krkr2-psb",
                            "auto-detected EMT seed: 0x%08X", seed);
#endif
                        LOGGER->info("auto-detected EMT seed: {:#x} ({})",
                                     seed, filePath.AsStdString());
                        break;
                    }
                }
                if(effSeed == 0) {
#ifdef __ANDROID__
                    __android_log_print(ANDROID_LOG_WARN, "krkr2-psb",
                        "no known EMT seed decrypts this file");
#endif
                    LOGGER->warn("no known EMT seed decrypts header of {}",
                                 filePath.AsStdString());
                }
            }
        }

        if(effSeed > 0) {
            // decrypt

            uint32_t key[4];

            key[0] = 0x075BCD15;
            key[1] = 0x159A55E5;
            key[2] = 0x1F123BB5;
            key[3] = effSeed;
            EMoteCTX emoteCtx{};
            init_emote_ctx(&emoteCtx, key);

            if(headerLooksEncrypted) {

                emote_decrypt(
                    &emoteCtx,
                    reinterpret_cast<std::uint8_t *>(&_header.offsetEncrypt),
                    4);
                emote_decrypt(
                    &emoteCtx,
                    reinterpret_cast<std::uint8_t *>(&_header.offsetNames), 4);
                emote_decrypt(
                    &emoteCtx,
                    reinterpret_cast<std::uint8_t *>(&_header.offsetStrings),
                    4);
                emote_decrypt(&emoteCtx,
                              reinterpret_cast<std::uint8_t *>(
                                  &_header.offsetStringsData),
                              4);
                emote_decrypt(&emoteCtx,
                              reinterpret_cast<std::uint8_t *>(
                                  &_header.offsetChunkOffsets),
                              4);
                emote_decrypt(&emoteCtx,
                              reinterpret_cast<std::uint8_t *>(
                                  &_header.offsetChunkLengths),
                              4);
                emote_decrypt(
                    &emoteCtx,
                    reinterpret_cast<std::uint8_t *>(&_header.offsetChunkData),
                    4);
                emote_decrypt(
                    &emoteCtx,
                    reinterpret_cast<std::uint8_t *>(&_header.offsetEntries),
                    4);

                if(_header.version > 2) {
                    emote_decrypt(
                        &emoteCtx,
                        reinterpret_cast<std::uint8_t *>(&_header.checksum), 4);
                }

                if(_header.version > 3) {
                    emote_decrypt(&emoteCtx,
                                  reinterpret_cast<std::uint8_t *>(
                                      &_header.offsetExtraChunkOffsets),
                                  4);
                    emote_decrypt(&emoteCtx,
                                  reinterpret_cast<std::uint8_t *>(
                                      &_header.offsetExtraChunkLengths),
                                  4);
                    emote_decrypt(&emoteCtx,
                                  reinterpret_cast<std::uint8_t *>(
                                      &_header.offsetExtraChunkData),
                                  4);
                }
            }

            if(_header.version == 2 && !headerLooksEncrypted &&
               _header.offsetEncrypt < _header.offsetChunkOffsets &&
               _header.offsetChunkOffsets <= fileSize) {
                // v2 keeps a clean header and encrypts the body region
                // (names + strings data) between offsetEncrypt and
                // offsetChunkOffsets
                emote_decrypt(
                    &emoteCtx,
                    &static_cast<std::uint8_t *>(
                        stream.GetInternalBuffer())[_header.offsetEncrypt],
                    _header.offsetChunkOffsets - _header.offsetEncrypt);
            }
        }

        if(std::strcmp(_header.signature, PSB::PsbSignature) != 0) {
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_WARN, "krkr2-psb",
                "POST-DECRYPT sign mismatch: %s", _header.signature);
#endif
            LOGGER->warn("Not a valid PSB file ({}): signature='{}'",
                filePath.AsStdString(), _header.signature);
            return false;
        }
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_INFO, "krkr2-psb",
            "PSB loaded OK: %s version=%d", filePath.AsStdString().c_str(),
            _header.version);
#endif

        if(_header.isEncrypted() && headerLooksEncrypted) {
            // header was encrypted and either no seed was available or the
            // seed did not produce sane offsets - refuse to parse garbage
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_WARN, "krkr2-psb",
                "psb header still encrypted (seed=%u)", effSeed);
#endif
            LOGGER->critical("psb file is encrypted and no valid EMT seed "
                             "was found: {}",
                             filePath.AsStdString());
            return false;
        }

        if(_header.version > 3 && _header.offsetExtraChunkData == 0) {
            // v4 without extra chunk table is not supported
            LOGGER->critical("not support psb file format version > 3");
            return false;
        }

        // Partial / merged E-mote files (e.g. standalone *_タイムライン.psb)
        // carry header offsets that point past their own EOF - their string /
        // chunk tables live in a companion model stream we can not resolve
        // here. Reject them gracefully instead of reading out of bounds.
        if(_header.offsetStrings >= fileSize ||
           _header.offsetStringsData >= fileSize ||
           _header.offsetChunkOffsets >= fileSize ||
           _header.offsetChunkLengths >= fileSize ||
           _header.offsetChunkData > fileSize ||
           _header.offsetEntries >= fileSize) {
#ifdef __ANDROID__
            __android_log_print(ANDROID_LOG_WARN, "krkr2-psb",
                "psb offsets exceed file size (partial emote file), skip");
#endif
            LOGGER->warn(
                "psb offsets exceed file size, likely a partial/merged "
                "E-mote stream, skipping: {}",
                filePath.AsStdString());
            return false;
        }

        // Pre Load Strings
        stream.SetPosition(_header.offsetStrings);
        stringOffsets = PSB::PSBArray(
            stream.ReadI8LE() -
                static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
            &stream);

        // Load Names
        if(_header.version == 1) {
            // don't believe HeaderLength
            if(_header.offsetEncrypt >= stream.GetSize()) {
                _header.offsetEncrypt = _header.GetHeaderLength();
            }
            stream.SetPosition(_header.offsetEncrypt);
            nameIndexes = PSB::PSBArray(
                stream.ReadI8LE() -
                    static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
                &stream);
            loadKeys(&stream);
        } else {
            stream.SetPosition(_header.offsetNames);
            charset = PSB::PSBArray(
                stream.ReadI8LE() -
                    static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
                &stream);
            namesData = PSB::PSBArray(
                stream.ReadI8LE() -
                    static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
                &stream);
            nameIndexes = PSB::PSBArray(
                stream.ReadI8LE() -
                    static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
                &stream);
            loadNames();
        }

        // Pre Load Resources (Chunks)
        stream.SetPosition(_header.offsetChunkOffsets);
        chunkOffsets = PSB::PSBArray(
            stream.ReadI8LE() -
                static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
            &stream);
        stream.SetPosition(_header.offsetChunkLengths);
        chunkLengths = PSB::PSBArray(
            stream.ReadI8LE() -
                static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
            &stream);

        resources.reserve(chunkLengths.value.size());

        if(_header.version >= 4) {
            // Pre Load Extra Resources (Chunks)
            stream.SetPosition(_header.offsetExtraChunkOffsets);
            extraChunkOffsets = PSB::PSBArray(
                stream.ReadI8LE() -
                    static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
                &stream);
            stream.SetPosition(_header.offsetExtraChunkLengths);
            extraChunkLengths = PSB::PSBArray(
                stream.ReadI8LE() -
                    static_cast<std::uint8_t>(PSB::PSBObjType::ArrayN1) + 1,
                &stream);
            extraResources.reserve(extraChunkLengths.value.size());
        }
        // Load Entries
        stream.SetPosition(_header.offsetEntries);
        const std::string fileName = filePath.AsStdString();
        const bool lazy = chunkLengths.value.empty() &&
            extraChunkLengths.value.empty() && fileName.size() > 4 &&
            fileName.compare(fileName.size() - 4, 4, ".scn") == 0;
        auto obj = lazy
            ? LazyParser::root(std::make_shared<LazyParser>(
                  *this, stream.GetInternalBuffer(),
                  static_cast<tjs_uint>(stream.GetSize())))
            : unpack(&stream);
        if(!obj) {
            LOGGER->error("Can not parse objects");
        }
        std::uint64_t bytes = 0;
        for(const auto *a : { &chunkLengths, &extraChunkLengths })
            for(const auto n : a->value) bytes += n;
        if(bytes / 16 > stream.GetSize()) // many that are all the same big one
            throw std::runtime_error("resources of a PSB file lie on each other");

        _root = std::move(obj);
        // Load Resource
        for(auto &res : resources) {
            loadResource(*res, &stream);
        }

        if(_header.version >= 4) {
            for(auto &res : extraResources) {
                loadExtraResource(*res, &stream);
            }
        }

        afterLoad();
        return true;
    }

    void PSBFile::readResource(PSBResource &res, TJS::tTJSBinaryStream *stream, const PSBArray &offsets, const PSBArray &lengths, std::uint32_t data) const {
        const size_t index = res.index.value_or(UINT32_MAX);
        if(index >= offsets.value.size() || index >= lengths.value.size())
            throw std::runtime_error("Resource Index invalid");
        const std::uint64_t at = static_cast<std::uint64_t>(data) + offsets.value[index], length = lengths.value[index], size = stream->GetSize();
        if(at > size || length > size - at)
            throw std::runtime_error("a resource of a PSB file lies outside of it");
        stream->SetPosition(at);
        std::vector<std::uint8_t> tmp(static_cast<size_t>(length));
        stream->ReadBuffer(tmp.data(), static_cast<tjs_uint>(length));
        res.data = std::move(tmp);
    }

    void PSBFile::loadResource(PSBResource &res,
                               TJS::tTJSBinaryStream *stream) const {
        readResource(res, stream, chunkOffsets, chunkLengths, _header.offsetChunkData);
    }

    void PSBFile::loadExtraResource(PSBResource &res,
                                    TJS::tTJSBinaryStream *stream) const {
        readResource(res, stream, extraChunkOffsets, extraChunkLengths, _header.offsetExtraChunkData);
    }

    std::string textOf(const PSBDictionary &dictionary, const std::string &key) {
        const auto found = dictionary.find(key);
        if(found == dictionary.end())
            return {};
        const auto text = std::dynamic_pointer_cast<PSBString>(found->second);
        return text ? text->value : std::string();
    }

    void PSBFile::afterLoad() {
        constexpr auto intMax = static_cast<std::uint32_t>(INT_MAX);
        std::sort(strings.begin(), strings.end(),
                  [intMax](const PSB::PSBString &r1, const PSB::PSBString &r2) {
                      return r1.index.value_or(intMax) <
                          r2.index.value_or(intMax);
                  });
        std::sort(resources.begin(), resources.end(),
                  [intMax](const std::shared_ptr<PSBResource> &r1,
                           const std::shared_ptr<PSBResource> &r2) {
                      return r1->index.value_or(intMax) <
                          r2->index.value_or(intMax);
                  });
        std::sort(extraResources.begin(), extraResources.end(),
                  [intMax](const std::shared_ptr<PSBResource> &r1,
                           const std::shared_ptr<PSBResource> &r2) {
                      return r1->index.value_or(intMax) <
                          r2->index.value_or(intMax);
                  });
        if(getObjects()) inferType(); // a file can be just a list or a number
    }
} // namespace PSB
