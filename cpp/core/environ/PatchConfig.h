// Where the published patch comes from, who may sign it, and the secret that its keys are wrapped with. How a patch is published, and what to do when a key
// is lost or known to others: mobile/asset_pack/UPDATES.md of the main project.
//
// The private half of "maitetsu-2026" never goes into a repository, the app or GitHub. Only builds for tests (MAITETSU_TEST_KEYS) take "test-1": its
// private half is there for everyone to read, in mobile/asset_pack/patchtool/test_keys.json.
#pragma once
#include <map>
#include <string>
#include "PatchCrypto.h"

namespace patches {
    struct Config {
        static constexpr const char *kOwner = "shimakazevn", *kRepo = "maitetsu-mobile-update", *kChannel = "stable";
        static std::string channel() { return kChannel; }
        // One small file that is always that of the newest release. Empty: there is none yet.
        static std::string manifest() {
            return !*kOwner || !*kRepo ? std::string() : std::string("https://github.com/") + kOwner + "/" + kRepo + "/releases/latest/download/manifest.json";
        }
        static const std::map<std::string, Key> &signers() {
            static const std::map<std::string, Key> m{
                { "maitetsu-2026", hex("58e1726ec128c7d1c9dc6dc04013e7a4e6ba08213f2bb845f5944ca7d1d7456d") },
#ifdef MAITETSU_TEST_KEYS
                { "test-1", hex("1c46c297bf1dbb6774fcfa1391c072e6994eedbd882b2f19477e0c5a7b1e6da6") },
#endif
            };
            return m;
        }
        // In two halves that mean nothing by themselves. This hides it from a look into the file, not from somebody who reads this or takes the app apart:
        // what keeps a patch closed is that its key also needs the fingerprint of the data file.
        static const std::map<std::string, Key> &secrets() {
            static const std::map<std::string, Key> m{
                { "maitetsu-2026", whole("05087543276bf13c391117bb74f3cd71bd721af73c7604ec4c49eb742f92df13", "7534106cc6dbedc880948b36fd70b066a753d9e360927dafe4cfeffd429cb577") },
#ifdef MAITETSU_TEST_KEYS
                { "test-1", whole("92673bf552c0ff3539f7f614c8c4e0fa7892b192adff0318d450d685db49c72d", "9bfc1ef1ef2cf035b6c2d350d15dc5534ae9e6184d07c738d28de76ccdfb398f") },
#endif
            };
            return m;
        }

    private:
        static Key whole(const char *one, const char *two) {
            const Key a = hex(one), b = hex(two);
            Key k;
            for(size_t i = 0; i < k.size(); ++i) k[i] = static_cast<uint8_t>(a[i] ^ b[(i * 7 + 3) % 32]);
            return k;
        }
        static Key hex(const char *s) {
            Key k{};
            const auto d = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
            for(size_t i = 0; i < k.size() && s[2 * i]; ++i) k[i] = static_cast<uint8_t>(d(s[2 * i]) << 4 | d(s[2 * i + 1]));
            return k;
        }
    };
} // namespace patches
