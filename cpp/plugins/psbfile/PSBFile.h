#pragma once

#include <spdlog/spdlog.h>

#include "tjs.h"
#include "PSB.h"
#include "PSBHeader.h"
#include "PSBValue.h"
#include "../motionplayer/core/PsbObject.h"

namespace PSB {

    class PSBFile {
    public:
        PSBArray charset{};
        PSBArray namesData{};
        PSBArray nameIndexes{};
        std::vector<std::string> names{};
        PSBArray stringOffsets{};
        std::vector<PSBString> strings{};

        PSBArray chunkOffsets;
        PSBArray chunkLengths;

        std::vector<std::shared_ptr<PSBResource>> resources;

        PSBArray extraChunkOffsets{};
        PSBArray extraChunkLengths{};
        std::vector<std::shared_ptr<PSBResource>> extraResources;

        explicit PSBFile() = default;
        void resetState();

        void loadKeys(TJS::tTJSBinaryStream *stream);
        void loadNames();

        void setSeed(int seed) { this->_seed = seed; }

        /**
         * file type: *.PIMG
         * @param filePath
         */
        bool loadPSBFile(const ttstr &filePath);
        /**
         * Load a string based on index, lift stream Position
         */
        void loadString(std::unique_ptr<PSBString> &str,
                        TJS::tTJSBinaryStream *stream);

        std::shared_ptr<PSBList> loadList(TJS::tTJSBinaryStream *stream,
                                          bool lazyLoad = false);
        std::shared_ptr<PSBDictionary>
        loadObjects(TJS::tTJSBinaryStream *stream, bool lazyLoad = false);

        std::shared_ptr<PSBDictionary>
        loadObjectsV1(TJS::tTJSBinaryStream *stream, bool lazyLoad = false);
        std::shared_ptr<IPSBValue> unpack(TJS::tTJSBinaryStream *stream,
                                          bool lazyLoad = false);
        void loadResource(PSBResource &res,
                          TJS::tTJSBinaryStream *stream) const;
        void loadExtraResource(PSBResource &res,
                               TJS::tTJSBinaryStream *stream) const;
        void afterLoad();

        [[nodiscard]] std::shared_ptr<const PSBDictionary> getObjects() const {
            return std::dynamic_pointer_cast<const PSBDictionary>(_root);
        }

        [[nodiscard]] const std::shared_ptr<IPSBValue> &getRootValue() const {
            return _root;
        }

        [[nodiscard]] PSBSpec getPlatform() const {
            auto spec = (*getObjects())["spec"];
            std::string specStr = !spec ? "" : spec->toString();
            if(specStr.empty()) {
                return PSBSpec::None;
            }

            // auto p = static_cast<PSBSpec>(spec);
            return /*p ? p : */ PSBSpec::Other;
        }

        [[nodiscard]] IPSBType *getTypeHandler() const {
            auto handler = TypeHandlers.find(_type);
            if(handler != TypeHandlers.end()) {
                return handler->second.get();
            }

            return TypeHandlers.at(PSBType::Motion).get();
        }

        PSBHeader getPSBHeader() const { return this->_header; }

        PSBType getType() const { return _type; }

        // Models: keep the file as emoteplayer.dll reads it, and its resources, but no tree of objects:
        // getObjects() and getRootValue() are empty then. The tree is only made when the file cannot be read that way.
        void setKeepStructure(bool keep) { _keepStructure = keep; }
        [[nodiscard]] const std::shared_ptr<const motion::core::PsbObject> &
        getStructure() const {
            return _structure;
        }

    private:
        class LazyParser;
        // set only in the parser behind lazily built containers
        std::weak_ptr<PSBLazySource> _lazySource{};

        bool _keepStructure = false;
        std::shared_ptr<const motion::core::PsbObject> _structure;
        int _seed = 0;
        PSBHeader _header{};
        std::shared_ptr<IPSBValue> _root{};
        PSBType _type{ PSBType::PSB };

        PSBType inferType() {
            for(const auto &[type, handler] : TypeHandlers) {
                if(handler->isThisType(*this)) {
                    this->_type = type;
                    break;
                }
            }

            return this->_type;
        }
        
        // Cache for string loading to avoid O(N^2) std::find_if
        std::unordered_map<std::uint32_t, size_t> _stringSearchCache;
    };
} // namespace PSB
