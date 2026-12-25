# Maitetsu Last Run for Android

The game as an app of its own. It opens straight into the game and the engine draws
directly into the window; there is no Flutter and no list of games.

| File | Purpose |
|---|---|
| `MaitetsuActivity.kt` | Window, touch, finding the game data, dialogs |
| `EngineHost.kt` | Calls into the engine (`platforms/android/cpp/game_host_jni.cpp`) |
| `Patches.kt`, `PatchesActivity.kt` | Patches in layers and translation updates; the rules are in `cpp/core/environ/PatchLayers.h` |
| `KR2Activity.kt` | What the engine itself asks of its activity |

## Build

Needs JDK 17+, the Android SDK, NDK 29.0.14206865 and vcpkg in `krkr2_next/.devtools/vcpkg`.

```
gradlew assembleRelease                          # phones, arm64-v8a
gradlew assembleRelease -PkrkrAbis=x86_64        # emulators
gradlew assembleRelease -PpatchUrl=http://127.0.0.1:8123/   # test update server
```

Release builds are signed with the debug key for now. Make a key of your own before giving
the app to others: an app signed with another key cannot be installed over this one.

## Where the game data comes from

In this order:

1. Archives inside the APK (`assets/game/`, made by `mobile/asset_pack/build_app.py`).
2. `MaitetsuLastRun.dat` in the folder the user chose, the top of the storage, `Download`,
   or the app's own folder (made by `mobile/asset_pack/build_data.py`).
3. A folder with `data.xp3`.

Nothing is unpacked. `TVPAddEmbeddedFile` tells the engine that a path is really a range of
another file. With the data file, the archives appear in the folder next to it, for example
`Download/MaitetsuLastRun/`. The saves are kept there, and a real file in that folder
replaces the one of the package.

### MaitetsuLastRun.dat (little endian)

| Part | Content |
|---|---|
| 8 bytes | `MTSUDAT1` |
| u32 | size of the index |
| index | per archive: u16 name length, UTF-8 name, u64 offset, u64 size |
| data | the archives, each starting at a multiple of 4096 |

## Translation updates

At every start, before the engine opens, `PatchUpdater`

1. installs a newer `patch3*.xp3` found in `Download` or the top of the storage,
2. deletes an installed patch that is older than the one in the data file,
3. reads `patch3.json` from the GitHub release `mobile-patch` and offers a newer version.

Downloads continue after a broken connection. The old patch is replaced only when the new
one has the right SHA-256. Without a connection the game simply starts.

A patch ends with a 24 byte stamp: `MTSUPAT1`, u32 version (`YYYYMMDDnn`), u32 zero,
u64 size of the whole file. A patch without a valid stamp has version 0: it is never
installed from `Download`, but one that lies in the game folder is used.
