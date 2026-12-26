# Maitetsu on Nintendo Switch (homebrew)

Owner: Muse implements this port directly. Claude Code is not used for the
Switch work.

Target decided by Hieu on 2026-12-26:

- Test device: Nintendo Switch OLED (Mariko), hacked/homebrew, emuMMC on
  firmware 23.6.0 with Atmosphere 1.12.3 as reported 2026-12-26, 200 GB
  class storage. Do not hardcode firmware assumptions; record signature-patch
  and installer versions at first device test. Keep NSP tests on emuMMC and
  offline/blocked from Nintendo services.
- Final deliverable: NSP for hacked/homebrew Switch.
- Development sequence: NRO spike first, NSP forwarder second, full NSP last.
- Docked: 1920x1080 from v1.
- Handheld: native 1280x720.
- Baseline: stock clocks. Overclock profiles are optional extras, never a
  requirement for the target.
- Game data stays outside the NSP on SD:
  - `sdmc:/Maitetsu/MaitetsuLastRun.dat`
  - `sdmc:/Maitetsu/save/`
  - `sdmc:/Maitetsu/cache/`
  - `sdmc:/Maitetsu/switch.log`, and `switch.previous.log` of the time before
  - patches beside the data file: `patch.xp3`, `patch.dat`, `patch3.xp3`, in this order. What lies there counts, for nobody is
    asked on a console; the 4K patch does not
- Data that is missing or damaged, a card that cannot be written to, too little memory (started from the album) and a game that
  stops are told in the error box of the system, and in the log.

## Current milestone

`main.cpp` is the native shell spike. It owns:

- libnx applet lifecycle and RomFS init/exit.
- SDL2 window + GLES3 context.
- Docked/handheld surface switching without restart.
- Joy-Con / Pro Controller through SDL GameController, mapped to the
  existing XInput-bit `engine_set_gamepad` ABI.
- Touch, mouse, wheel and a small USB-keyboard mapping through
  `engine_send_input`.
- SD save/cache/log paths.
- Async engine startup and startup-log draining.

The engine draws into the context of the shell and shows the window itself, only when there is a new picture. The game is opened on
the thread of the window. None of this has run on a console yet: it compiles, links with every plugin (`tests/check_plugins.py`), and
the rules for folders, patches and the clock are tested on a computer (`tests/desktop/test_layers.py`, `Console`).

## Shell-test result

Hieu confirmed on 2026-12-26: first shell-test NRO on OLED emuMMC
23.6.0 / Atmosphere 1.12.3 was OK for handheld 720p, docked 1080p,
dock/undock, A/B/X/Y, left stick, touch, sleep/wake and SD log. Next
milestone is engine boot/title from SD DAT, still NRO before NSP.

## Build direction

Use devkitPro/devkitA64 and the Switch CMake toolchain. Do not use the
current vcpkg manifest for Switch: it pulls desktop/mobile dependencies that
need a Maitetsu-only profile.

Keep first:

- zlib, lz4, libpng, libjpeg-turbo, libwebp
- freetype
- opus/vorbis/ogg
- fmt/spdlog
- oniguruma, uchardet, tinyxml2
- vendored monocypher
- SDL2, Mesa EGL/GLES

Stub/remove first:

- OpenCV
- libgdiplus / layerExDraw desktop path
- libavif/dav1d
- 7zip/unrar/libarchive if the DAT/XP3 path does not need them
- Bullet, Breakpad, Steam, Live2D extras
- FFmpeg movie stack until the shell boots; then minimal FFmpeg or a
  transcoded Switch video route based on device measurement

Audio needs its own spike: OpenAL Soft Switch port if stable, SDL audio
backend, or libnx audren. Do not assume the Android Oboe path translates.

## Acceptance gates

1. NRO boots to title from SD DAT/patch, log written, no applet-mode memory
   shortcut. Use title override or NSP application mode for realistic RAM.
2. Docked 1080p60 and handheld 720p60 measured separately: title,
   dialogue/typewriter/skip, representative E-mote scene, blink, fade/blur,
   photo mode with multiple inserted figures, save/load, opening video or
   agreed fallback.
3. Sleep/wake, dock/undock, controller disconnect/reconnect and save flush
   do not corrupt state.
4. NSP forwarder installs and launches from Home Menu; full NSP only after
   crash/save/update behaviour is stable.
5. Release NSP contains no original game DAT. Include GPL/source notices
   for distributed builds.


## Full engine build

`KRKR_SWITCH=ON` at the repository root builds the real engine_api static
library plus this shell and produces the NRO. Dependencies come from
devkitPro portlibs plus `cmake/switch_deps.cmake`; see DEPENDENCIES.md.
DAT/patch/save stay on SD under `sdmc:/Maitetsu/`, outside the NRO/NSP.
