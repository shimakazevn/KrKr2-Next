# Maitetsu Last Run for iPhone and iPad

The same idea as `apps/maitetsu_android`: it opens straight into the game, and the engine
draws into the window (a `CAMetalLayer`, through ANGLE) without Flutter.

`IOS_APP=maitetsu bash build/build_ios.sh release` on a Mac with Xcode and XcodeGen builds it.
GitHub Actions does the same and gives an unsigned `Maitetsu-unsigned.ipa`, which has to be
signed when it is installed (Sideloadly, AltStore).

The game data is `MaitetsuLastRun.dat` in the app's own documents, copied with Finder, iTunes,
the Files app or the picker the app shows. Saves are in `MaitetsuLastRun/savedata` next to it.
`log.txt` there holds everything the engine printed in the last run.
