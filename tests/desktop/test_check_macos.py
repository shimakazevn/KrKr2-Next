"""The rules of check_macos.py, with what otool says written down here: they can be tried without a Mac."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_macos import commands, judge, unknown  # noqa: E402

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

    def test_names_that_are_new_are_told(self):
        self.assertEqual(unknown({ENGINE: {"by name": ["libnew.dylib", "libengine_api.dylib", "libpulse.0.dylib"]}, MAIN: {"by name": ["libother.dylib"]}}), ["libnew.dylib"])


if __name__ == "__main__":
    unittest.main()
