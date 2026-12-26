# Before a release is given to anybody

## Version
- [ ] `VERSION`: the name, and the number (year, month, day, build of the day). It only ever goes up. `python3 tests/test_release.py` finds every other place that has to say the same.
- [ ] All artifacts come from one commit; each package has it in `COMMIT` or `SOURCE.txt`.

## Licences
The project is under the GPL, version 3 or later.
- [ ] `LICENSE` and `THIRD_PARTY_NOTICES.txt` (made by `tools/notices.py` from the libraries that were really linked) go with the package. Linux, macOS: in the package. Android, Switch: beside the file, in the artifact.
- [ ] **Open: iOS has neither, and no app shows the notices on a screen.**
- [ ] The source of that very commit stays public for as long as the build is given away (GPL section 6). `SOURCE.txt` has the address.
- [ ] So do the parts that are not in this repository: vcpkg at the commit in the workflows, with the patches in `vcpkg/ports`; the versions of the devkitPro container.
- [ ] **Open, for the owner to decide: UnRAR.** `unrar` (`cpp/core/base/UtilStreams.cpp`) is linked on every platform but Switch. Its licence forbids to use the source for making a RAR
      archiver, a restriction that the GPL does not allow to add. Either leave it out (the engine then does not open .rar files, as on Switch now), or have an exception from every holder of copyright.
- [ ] FFmpeg: still built without `gpl` and `nonfree` parts, or the notices say so.
- [ ] Nothing of a game is in a package: no .xp3, .dat, .psb, no patch.

## Keys and updates
- [ ] The app only takes updates signed with `maitetsu-2026`; `MAITETSU_TEST_KEYS` is off (`tests/test_release.py`, and the tests of the main project).
- [ ] The private key is in no repository, workflow or log.
- [ ] Android: signed with a key of one's own, always the same. The key of the workflow lives for one run only.
- [ ] macOS: signed ad hoc and not notarized; the system stops it when it was downloaded until the user allows it. iOS: unsigned IPA for sideloading.
- [ ] An update was tried on a real device: offered, loaded, broken off, gone on with, applied, taken back.

## Diagnostics
- [ ] Off by default: `log`, `effectlog`, `glcheck` of `PerfSwitch.h`.
