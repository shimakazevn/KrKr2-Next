"""What a release must have and must not have, read from the files of this repository."""
import os
import re
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read(path):
    with open(os.path.join(ROOT, path), encoding="utf-8", errors="replace") as f:
        return f.read()


class Release(unittest.TestCase):
    def test_every_platform_has_the_version_of_the_file(self):
        name, code = read("VERSION").split()
        self.assertRegex(name, r"^\d+\.\d+\.\d+$")
        self.assertGreater(int(code), 1)
        self.assertLess(int(code), 2100000000)      # the most that Android takes
        self.assertIn('readLines()', read("apps/maitetsu_android/app/build.gradle.kts"))
        self.assertNotRegex(read("apps/maitetsu_android/app/build.gradle.kts"), r"versionCode = \d|versionName = \"")
        ios = read("apps/maitetsu_ios/project.yml")
        self.assertIn('CFBundleShortVersionString: "%s"' % name, ios)
        self.assertIn('CFBundleVersion: "%s"' % code, ios)
        self.assertRegex(read("apps/flutter_app/pubspec.yaml"), r"(?m)^version: %s\+%s$" % (re.escape(name), code))
        self.assertIn("version: '%s'" % name, read("apps/flutter_app/lib/main.dart"))
        self.assertIn("../../VERSION", read("platforms/switch/CMakeLists.txt"))

    def test_only_tests_take_the_key_for_tests(self):
        config = read("cpp/core/environ/PatchConfig.h")
        for part in re.findall(r"\{ \"([\w-]+)\"", re.sub(r"#ifdef MAITETSU_TEST_KEYS.*?#endif", "", config, flags=re.S)):
            self.assertEqual(part, "maitetsu-2026")
        self.assertIn('MAITETSU_TEST_KEYS=${if (engineTest) "ON" else "OFF"}', read("apps/maitetsu_android/app/build.gradle.kts"))
        for f in (".github/workflows/build_apple.yml", ".github/workflows/build_desktop.yml", ".github/workflows/build_switch.yml", ".github/workflows/build_android.yml", "build/build_ios.sh", "build/build_macos.sh"):
            self.assertNotIn("TEST_KEYS", read(f), f)

    def test_diagnostics_are_off(self):
        self.assertIn('PERF_SWITCH("log", 0)', read("bridge/engine_api/src/engine_api.cpp"))
        self.assertIn('PERF_SWITCH("effectlog", 0)', read("cpp/core/visual/D3DTrace.h"))
        self.assertIn('PERF_SWITCH("glcheck", 0)', read("cpp/core/visual/ogl/RenderManager_ogl.cpp"))

    @unittest.skipIf(os.name == "nt", "needs a shell")
    def test_a_source_that_is_not_the_right_one_is_not_put_in_place(self):
        name = "freetype-freetype-VER-2-13-3.tar.gz"
        for curl in ('while [ "$1" != -o ]; do shift; done; echo other > "$2"', "exit 22"):       # another file, and none
            with self.subTest(curl=curl), tempfile.TemporaryDirectory() as d:
                with open(d + "/curl", "w") as f:
                    f.write("#!/bin/sh\n" + curl + "\n")
                os.chmod(d + "/curl", 0o755)
                r = subprocess.run(["bash", os.path.join(ROOT, "build/fetch_sources.sh"), d + "/downloads"], env={**os.environ, "PATH": d + ":" + os.environ["PATH"]}, capture_output=True, text=True)
                self.assertEqual((r.returncode, os.listdir(d + "/downloads")), (0, []), r.stderr)       # vcpkg then says itself what it misses
                self.assertIn(name + " could not be had", r.stdout)

    def test_no_folder_of_somebodys_computer_is_in_the_sources(self):
        looks = re.compile(rb"[A-Za-z]:(?:\\\\|\\|/)(?:Users|MaitetsuProject)|/Users/[a-z][a-z0-9_]+/", re.I)
        for n in subprocess.run(["git", "ls-files", "-z", "cpp", "bridge", "platforms", "apps", "build", "cmake"], cwd=ROOT, capture_output=True, check=True).stdout.decode().split("\0"):
            p = os.path.join(ROOT, n)
            if n and os.path.isfile(p) and os.path.getsize(p) < 4 << 20:
                with open(p, "rb") as f:
                    self.assertIsNone(looks.search(f.read()), n)

    def test_no_secret_is_in_the_repository(self):
        looks = re.compile(rb"-----BEGIN [A-Z ]*PRIVATE KEY|gh[pousr]_[A-Za-z0-9]{36}|github_pat_[A-Za-z0-9_]{40}|AKIA[0-9A-Z]{16}|AIza[0-9A-Za-z_-]{35}|xox[abp]-[0-9A-Za-z-]{20}")
        for n in subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, capture_output=True, check=True).stdout.decode().split("\0"):
            p = os.path.join(ROOT, n)
            self.assertNotRegex(n, r"(?i)\.(jks|keystore|p12|pem|mobileprovision|psb|mtn|xp3|dat)$")
            if n and os.path.isfile(p) and os.path.getsize(p) < 4 << 20:
                with open(p, "rb") as f:
                    self.assertIsNone(looks.search(f.read()), n)


if __name__ == "__main__":
    unittest.main()
