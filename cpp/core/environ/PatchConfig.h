// Where the published patch comes from, who may sign it, and the secret that its keys are wrapped with. Everything that is to be filled in before the
// first release stands here; until then kOwner is empty and no app asks anybody.
//
// The keys here are for tests: their private half is in mobile/asset_pack/patchtool/test_keys.json for everyone to read. Real ones are made with
// "patchtool keygen"; the private half never goes into this repository, the app or GitHub.
#pragma once
#include <map>
#include <string>
#include "PatchCrypto.h"

namespace patches {
    struct Config {
        static constexpr const char *kOwner = "", *kRepo = "", *kChannel = "stable";
        static std::string channel() { return kChannel; }
        // One small file that is always that of the newest release. Empty: there is none yet.
        static std::string manifest() {
            return !*kOwner || !*kRepo ? std::string() : std::string("https://github.com/") + kOwner + "/" + kRepo + "/releases/latest/download/manifest.json";
        }
        static const std::map<std::string, Key> &signers() {
            static const std::map<std::string, Key> m{ { "test-1", hex("1c46c297bf1dbb6774fcfa1391c072e6994eedbd882b2f19477e0c5a7b1e6da6") } };
            return m;
        }
        // In two halves that mean nothing by themselves. This hides it from a look into the file, not from somebody who takes the app apart.
        static const std::map<std::string, Key> &secrets() {
            static const std::map<std::string, Key> m = [] {
                const Key a = hex("92673bf552c0ff3539f7f614c8c4e0fa7892b192adff0318d450d685db49c72d"), b = hex("9bfc1ef1ef2cf035b6c2d350d15dc5534ae9e6184d07c738d28de76ccdfb398f");
                Key k;
                for(size_t i = 0; i < k.size(); ++i) k[i] = static_cast<uint8_t>(a[i] ^ b[(i * 7 + 3) % 32]);
                return std::map<std::string, Key>{ { "test-1", k } };
            }();
            return m;
        }

    private:
        static Key hex(const char *s) {
            Key k{};
            const auto d = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
            for(size_t i = 0; i < k.size() && s[2 * i]; ++i) k[i] = static_cast<uint8_t>(d(s[2 * i]) << 4 | d(s[2 * i + 1]));
            return k;
        }
    };
} // namespace patches
