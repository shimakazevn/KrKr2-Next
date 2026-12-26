"""The rules of check_macos.py, with what otool says written down here: they can be tried without a Mac."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_macos import commands, judge, linked, unknown  # noqa: E402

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

    def test_bundled_flutter_and_swift_win_over_build_machine_rpaths(self):
        """Codemagic macOS #7: both libraries were in the app, but earlier
        absolute rpaths also found build-machine copies. Those rpaths remain
        wrong; the libraries themselves must resolve inside the app."""
        flutter = os.path.join(APP, "Contents", "Frameworks", "FlutterMacOS.framework", "FlutterMacOS")
        swift = os.path.join(APP, "Contents", "Frameworks", "libswift_Concurrency.dylib")
        main = says(
            "@rpath/FlutterMacOS.framework/FlutterMacOS",
            "@rpath/libswift_Concurrency.dylib",
            rpaths=[
                "/usr/local/Frameworks",
                "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib/swift-5.5/macosx",
                "@executable_path/../Frameworks",
                "/usr/lib/swift",
            ],
        )
        got = self.wrong(
            says("/usr/lib/libSystem.B.dylib"),
            main=main,
            there=[
                flutter,
                swift,
                os.path.normpath("/usr/local/Frameworks/FlutterMacOS.framework/FlutterMacOS"),
                os.path.normpath("/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib/swift-5.5/macosx/libswift_Concurrency.dylib"),
            ],
        )
        self.assertEqual(len(got), 2, got)
        self.assertTrue(all("looks in" in x for x in got), got)
        self.assertNotIn("from outside the app", "\n".join(got))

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
