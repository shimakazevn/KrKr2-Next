"""The rules of check_macos.py, with what otool says written down here: they can be tried without a Mac."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_macos import commands, judge, linked, settle, there, unknown  # noqa: E402

APP = os.sep + os.path.join("x", "K.app")
MAIN, ENGINE = os.path.join(APP, "Contents", "MacOS", "K"), os.path.join(APP, "Contents", "Frameworks", "libengine_api.dylib")


def says(*needs, own=None, rpaths=(), oldest="13.3", weak=()):
    parts = ["cmd LC_BUILD_VERSION\n  cmdsize 32\n platform 1\n    minos %s\n      sdk 15.5" % oldest]
    parts += ["cmd LC_ID_DYLIB\n  cmdsize 80\n         name %s (offset 24)" % own] if own else []
    parts += ["cmd LC_LOAD_DYLIB\n  cmdsize 56\n         name %s (offset 24)\n   time stamp 2 Thu Jan  1 01:00:02 1970\n      current version 1.0.0" % n for n in needs]
    parts += ["cmd LC_LOAD_WEAK_DYLIB\n  cmdsize 56\n         name %s (offset 24)" % n for n in weak]
    parts += ["cmd LC_RPATH\n  cmdsize 48\n         path %s (offset 12)" % r for r in rpaths]
    return "file:\n" + "".join("Load command %d\n      %s\n" % (i, p) for i, p in enumerate(parts))


class Check(unittest.TestCase):
    def wrong(self, engine, main=None, archs="arm64", there=(), **more):
        files = {MAIN: commands(main or says("/usr/lib/libSystem.B.dylib", "@rpath/libengine_api.dylib", rpaths=["@executable_path/../Frameworks"])), ENGINE: {**commands(engine), **more}}
        return judge(APP, files, {MAIN: "arm64", ENGINE: archs}, "13.3", lambda p: p in {*files, *there})

    def test_a_good_app(self):
        own = "@executable_path/../Frameworks/libengine_api.dylib"
        self.assertEqual(self.wrong(says("/System/Library/Frameworks/Metal.framework/Versions/A/Metal", "/usr/lib/libc++.1.dylib", own=own, weak=["@rpath/gone.dylib"])), [])

    def test_a_name_with_a_space_and_the_version_are_read(self):
        c = commands(says("@rpath/A B.framework/A B", own="@rpath/x.dylib", rpaths=["@loader_path/a b"], oldest="12.0"))
        self.assertEqual(c, {"id": "@rpath/x.dylib", "needs": [("@rpath/A B.framework/A B", False)], "rpaths": ["@loader_path/a b"], "oldest": "12.0"})

    def test_what_is_wrong(self):
        brew = "/opt/homebrew/opt/libb2/lib/libb2.1.dylib"
        for engine, more, want in ((says(brew), dict(there=[brew]), "from outside the app"), (says(brew), {}, "which is not there"), (says("@rpath/libb2.dylib"), {}, "which is not there"),
                                   (says(rpaths=["/Users/builder/clone/out/lib"]), {}, "was built on"), (says(own="/Users/builder/libengine_api.dylib"), {}, "calls itself"),
                                   (says(oldest="15.5"), {}, "needs macOS 15.5"), (says(), dict(archs="x86_64"), "not for Apple Silicon")):
            with self.subTest(want):
                got = self.wrong(engine, **more)
                self.assertEqual(len(got), 1, got)
                self.assertIn(want, got[0])

    def test_homebrew_through_a_search_path(self):
        """How FFmpeg brought in the XCB of Homebrew: by @rpath, once found there and once not"""
        for lib in ("libxcb-shm.0.dylib", "libxcb.1.dylib"):
            engine = says("@rpath/" + lib, rpaths=["/opt/homebrew/lib"])
            got = "\n".join(self.wrong(engine, there=[os.path.normpath("/opt/homebrew/lib/" + lib)]))
            self.assertIn("takes @rpath/%s from outside the app" % lib, got)
            self.assertIn("looks in /opt/homebrew/lib", got)
            self.assertIn("needs @rpath/%s, which is not there" % lib, "\n".join(self.wrong(engine)))

    FLUTTER = os.path.join(APP, "Contents", "Frameworks", "FlutterMacOS.framework", "Versions", "A", "FlutterMacOS")
    XCODE = "/Applications/Xcode-26.2.0.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib/swift-5.5/macosx"

    def app(self, main, flutter=None, disk=(), cache=("/usr/lib/swift/libswift_Concurrency.dylib",), settled=False):
        """An app with Flutter in it, judged as it is or after settle(); disk: what else this computer has"""
        files = {MAIN: commands(main), ENGINE: commands(says(own="@executable_path/../Frameworks/libengine_api.dylib"))}
        if flutter:
            files[self.FLUTTER] = commands(flutter)
        for c in files.values() if settled else ():
            while change := settle(c, {os.path.basename(p) for p in files}):
                at = c["rpaths"].index(change[1])
                c["rpaths"][at:at + 1] = change[2:]
        on_disk = {*files, *(os.path.normpath(x) for x in disk)}
        exists = lambda p: p in on_disk or p.replace(os.sep, "/") in cache          # noqa: E731
        return judge(APP, files, dict.fromkeys(files, "x86_64 arm64"), "13.3", exists)

    def flutter(self):
        """The load commands of FlutterMacOS as Google gives it out with Flutter 3.44.7"""
        return says("/usr/lib/libSystem.B.dylib", "/usr/lib/swift/libswiftCore.dylib", own="@rpath/FlutterMacOS.framework/Versions/A/FlutterMacOS", rpaths=["@loader_path/.", "/usr/local/lib/.", "@loader_path/../../.."], oldest="11.0")

    def test_flutter_is_taken_from_the_app_and_nowhere_else(self):
        need, frameworks = "@rpath/FlutterMacOS.framework/Versions/A/FlutterMacOS", "@executable_path/../Frameworks"
        got = self.app(says(need, rpaths=[frameworks]), self.flutter())
        self.assertEqual(len(got), 1, got)
        self.assertIn("looks in /usr/local/lib/.", got[0])
        self.assertEqual(self.app(says(need, rpaths=[frameworks]), self.flutter(), settled=True), [])
        # Not in the app, but on this computer: that is no app for another one, also not after settle()
        other = "/usr/local/Frameworks/FlutterMacOS.framework/Versions/A/FlutterMacOS"
        self.assertIn("from outside the app", "\n".join(self.app(says(need, rpaths=[frameworks, "/usr/local/Frameworks"]), disk=[other])))
        self.assertIn("which is not there", "\n".join(self.app(says(need, rpaths=[frameworks, "/usr/local/Frameworks"]), disk=[other], settled=True)))

    def test_swift_is_taken_from_macos_and_not_from_xcode(self):
        need, xcode = "@rpath/libswift_Concurrency.dylib", [self.XCODE + "/libswift_Concurrency.dylib"]
        # Both folders written down: dyld takes the first. That of Xcode has to go all the same.
        got = self.app(says(need, rpaths=["/usr/lib/swift", self.XCODE]), disk=xcode)
        self.assertEqual(len(got), 1, got)
        self.assertIn("looks in " + self.XCODE, got[0])
        for rpaths in (["/usr/lib/swift", self.XCODE], [self.XCODE], [self.XCODE, "/usr/local/lib/."]):
            with self.subTest(rpaths):
                self.assertIn("looks in", "\n".join(self.app(says(need, rpaths=rpaths), disk=xcode)))
                self.assertEqual(self.app(says(need, rpaths=rpaths), disk=xcode, settled=True), [])
        self.assertIn("from outside the app", "\n".join(self.app(says(need, rpaths=[self.XCODE]), disk=xcode)))
        # A macOS without it
        self.assertIn("which is not there", "\n".join(self.app(says(need, rpaths=[self.XCODE]), disk=xcode, cache=(), settled=True)))

    def test_only_macos_is_asked_of_dyld(self):
        yes = lambda p: True        # noqa: E731
        self.assertTrue(there("/usr/lib/swift/libswift_Concurrency.dylib", yes))
        self.assertFalse(there("/usr/lib/swift/libswift_Concurrency.dylib", lambda p: False))
        for p in (self.XCODE + "/none.dylib", "/usr/local/lib/none.dylib", "/opt/homebrew/lib/none.dylib"):
            self.assertFalse(there(p, yes), p)

    def test_homebrew_is_seen_before_it_is_compiled(self):
        rule = "build bridge/engine_api/libengine_api.dylib: CXX_SHARED_LIBRARY_LINKER__engine_api_Release a.o\n"
        good = "  LINK_LIBRARIES = vcpkg_installed/arm64-osx/lib/libavutil.a  -framework Metal  /usr/lib/libz.tbd\n"
        self.assertEqual(linked(rule + good + "  COMMAND = /opt/homebrew/bin/ccache clang\n"), [])
        self.assertEqual(linked(rule + "  LINK_LIBRARIES = a.a  /opt/homebrew/lib/libxcb-shm.dylib $\n    /opt/homebrew/lib/libxcb.dylib  /usr/local/lib/libb2.dylib\n"),
                         ["/opt/homebrew/lib/libxcb-shm.dylib", "/opt/homebrew/lib/libxcb.dylib", "/usr/local/lib/libb2.dylib"])
        self.assertEqual(linked(rule + "  LINK_FLAGS = -L/opt/homebrew/lib -lxcb\n"), ["-L/opt/homebrew/lib"])

    def test_the_ports_do_not_look_for_what_homebrew_has(self):
        ports = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../vcpkg/ports")
        for port, wanted in (("ffmpeg", ("--disable-libxcb", "--disable-sdl2", "--disable-avdevice")), ("libarchive", ("-DENABLE_LIBB2=OFF",))):
            with open(os.path.join(ports, port, "portfile.cmake"), encoding="utf-8") as f:
                said = "\n".join(x for x in f.read().splitlines() if not x.lstrip().startswith("#"))
            for x in wanted:
                self.assertIn(x, said, port)

    def test_names_that_are_new_are_told(self):
        self.assertEqual(unknown({ENGINE: {"by name": ["libnew.dylib", "libengine_api.dylib", "libpulse.0.dylib"]}, MAIN: {"by name": ["libother.dylib"]}}), ["libnew.dylib"])


if __name__ == "__main__":
    unittest.main()
