#!/usr/bin/env bash
#
# fetch_sources.sh DOWNLOADS — archives that vcpkg cannot get from where its ports look for them
#
# Since 2026-12-26 gitlab.freedesktop.org answers for freetype-VER-2-13-3.tar.gz with the bzip2 archive. Its hash is not that of the port,
# so freetype is BUILD_FAILED wherever it is not in the binary cache. The mirror of FreeType on GitHub has the archive the port was made with.
# vcpkg takes a file that already lies in its downloads, and checks the hash itself again. Neither a port nor a cached package changes.

set -euo pipefail

fetch() { # name in the downloads, SHA-512 as in the port, address
    local to="$1/$2" part
    if [[ -f "$to" ]] && [[ "$(shasum -a 512 "$to" | cut -d' ' -f1)" == "$3" ]]; then
        echo "[INFO] $2 is there"
        return
    fi
    mkdir -p "$1"
    part="$(mktemp "$1/fetch.XXXXXX")"
    if curl -fsSL --retry 3 --max-time 300 -o "$part" "$4" && [[ "$(shasum -a 512 "$part" | cut -d' ' -f1)" == "$3" ]]; then
        mv -f "$part" "$to"
        echo "[INFO] $2 from $4"
    else
        rm -f "$part"
        echo "[WARN] $2 could not be had from $4; vcpkg will try its own address"
    fi
}

fetch "${1:?folder of the downloads}" freetype-freetype-VER-2-13-3.tar.gz \
    fccfaa15eb79a105981bf634df34ac9ddf1c53550ec0b334903a1b21f9f8bf5eb2b3f9476e554afa112a0fca58ec85ab212d674dfd853670efec876bacbe8a53 \
    https://github.com/freetype/freetype/archive/VER-2-13-3.tar.gz
