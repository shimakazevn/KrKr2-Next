# Switch dependency profile (checked 2026-12-26)

Checked against the actual devkitPro portlibs extracted locally
(`devkitpro/devkita64` image), not assumed. The picture is better than the
first audit feared: the heavy native libraries are already ported.

## Already in Switch portlibs

Engine dependencies from `vcpkg.json` that exist as static libs + headers:

- SDL2, Mesa EGL/GLESv2, libdrm_nouveau
- FFmpeg (libavcodec/libavformat/libavfilter/libavutil/libswscale/
  libswresample/libpostproc) — movie decode does not need a from-scratch port;
  CPU decode cost on Tegra X1 still needs device measurement
- OpenAL (`libopenal.a`, `AL/` headers) — audio backend candidate, no need
  to start from audren/SDL audio
- libarchive, minizip, zstd, lz4, zlib, bz2, lzma
- libpng16, libjpeg-turbo, libwebp (+demux), freetype, harfbuzz
- libogg, libvorbis(+file/enc), opus, opusfile, FLAC
- oniguruma, tinyxml2, libxml2, expat
- libavif + dav1d
- Bullet3

## Missing from portlibs — small or header-only

- `fmt` / `spdlog` — used in ~49 engine files; both build from source
  easily, or vendor header-only. Not a blocker.
- `boost-phoenix` / `boost-spirit` — header-only, vendor the headers.
- `boost-iostreams` / `boost-locale` — need a check of what the engine
  actually calls; locale conversion may be replaceable.
- `uchardet` — small C++ lib, build from source.
- `highway` — SIMD helper; check call sites, scalar fallback likely fine
  on Tegra X1 (NEON path exists upstream if needed).

## Missing — stub or cut for Maitetsu-only profile

- `opencv4` — referenced in TextStream/RenderManager paths; needs a
  call-site audit to stub or replace the few operations used.
- `libgdiplus` — only the `layerex_draw` plugin; stub the plugin or
  reimplement its drawing calls on SDL/freetype later.
- `jxrlib`, `7zip`, `unrar` — archive/image extras; cut unless DAT/patch
  loading proves a need.
- `argparse`, `catch2`, `breakpad`, `oboe`, `angle` — desktop/Android/iOS
  only, not applicable.

## Consequence

The dependency diet is no longer the hardest part. Remaining order:

1. Shell test on device (handheld/docked/input/sleep/log).
2. Vendor/build fmt+spdlog+uchardet+boost headers, stub opencv/gdiplus
   call sites, CMake profile linking portlibs instead of vcpkg.
3. `KRKR_SWITCH` EGL backend adopting the shell SDL/EGL context.
4. Boot to title from SD DAT, measure docked 1080p / handheld 720p.

## Implemented profile (2026-12-26)

Root build now has a real `KRKR_SWITCH` path: no vcpkg, devkitPro toolchain
supplied by the caller, dependencies from `cmake/switch_deps.cmake`.

- Portlibs: SDL2, Mesa EGL/GLESv2, FFmpeg, OpenAL, libarchive, libxml2,
  minizip, tinyxml2, zstd, lz4, PNG, JPEG-turbo, WebP, AVIF/dav1d,
  FreeType, Vorbis, Opus/OpusFile, Oniguruma.
- Fetched pinned at configure time: fmt 11.2.0 and spdlog 1.15.3
  (header-only), uchardet 0.0.8 (source), Highway 1.2.0 (CMake).
- Compat headers under `platforms/switch/compat/include`: Boost.Locale
  conversion subset, Boost algorithm/regex/lexical_cast/mapped_file subset,
  OpenCV resize/boxFilter/affine/perspective subset.
- Stubbed for Maitetsu-only boot: 7zip, unrar, JPEG XR, BPG, PSD storage,
  layerExDraw/GDI+. These fail or register empty classes; they are not
  claimed as working features. layerExDraw needs a software/FreeType
  backend before any script path that calls it can be called correct.
- EGL: engine adopts the shell SDL/Mesa current context and renders to the
  default framebuffer; shell swaps after `engine_tick()`. Dock/undock resize
  updates stored surface size and marks the picture lost.

Build (host with devkitPro rootfs or a real devkitPro install):

```sh
export DEVKITPRO=/opt/devkitpro
cmake -S . -B build-switch-engine -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
  -DKRKR_SWITCH=ON -DKRKR_SWITCH_SHELL_TEST=OFF \
  -DENABLE_TESTS=OFF -DBUILD_TOOLS=OFF -DBUILD_ENGINE_API=ON \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-switch-engine --target maitetsu_switch -j4
```
