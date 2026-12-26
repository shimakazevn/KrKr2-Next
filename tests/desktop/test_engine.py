"""The engine itself on Linux (libengine_api.so in KRKR_ENGINE_LIB), as the desktop app starts it: a small game made here, once as a folder of Windows that
cannot be written to and once as a data file. Its startup.tjs asks for files that several patches have, tries to write everywhere, and keeps what it saw.

There are two ways to ask, and they are not the same in Kirikiri:
  by name    "deep.txt" for scene/deep.txt, as games do it: the highest layer that has it
  by place   "scene/deep.txt", or a name that data.xp3 has in no folder: data.xp3 itself goes before the archives beside it, patch3.xp3 and the 4K patch
             among them, as on Windows and on the phones. Only patch.xp3, patch.dat and the download lie above that."""
import ctypes
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from made import archive, data_file, seen, sha, write  # noqa: E402

LIB = os.environ.get("KRKR_ENGINE_LIB", "")
SCRIPT = r"""
var out = [];
function first(name) { try { var a = []; a.load(name); return a[0]; } catch(e) { return "none"; } }
function writes(name) { try { ["x"].save(name); return "written"; } catch(e) { return "refused"; } }
out.add("before=" + first(System.dataPath + "kept.txt"));
Storages.addAutoPath(System.exePath + "patch_append1.xp3>");
var names = %s;
for(var i = 0; i < names.count; i++) out.add(names[i] + "=" + first(names[i]));
function runs(name) { try { return Scripts.evalStorage(name); } catch(e) { return "none"; } }
function reads(name) { try { return Scripts.evalStorage(name).who; } catch(e) { return "none"; } }
out.add("script=" + runs("hook.tjs"));
out.add("config=" + reads("config.tjs"));
out.add("script by place=" + runs("system/hook.tjs"));
out.add("config by place=" + reads("system/config.tjs"));
out.add("script in the root=" + runs("roothook.tjs"));
out.add("w_game=" + writes(System.exePath + "evil.txt"));
out.add("w_sub=" + writes(System.exePath + "sub/evil.txt"));
out.add("w_over=" + writes(System.exePath + "readme.txt"));
out.add("w_savedata=" + writes(System.exePath + "savedata/direct.txt"));
out.add("direct=" + first(System.dataPath + "direct.txt"));
out.add("w_personal=" + writes(System.personalPath + "personal.txt"));
["kept from " + "%s"].save(System.dataPath + "kept.txt");
out.save(System.dataPath + "result.txt");
"""


class Desc(ctypes.Structure):
    _fields_ = [("size", ctypes.c_uint32), ("version", ctypes.c_uint32), ("writable", ctypes.c_char_p), ("cache", ctypes.c_char_p), ("user", ctypes.c_void_p), ("r", ctypes.c_uint64 * 4), ("p", ctypes.c_void_p * 4)]


def child(base, app, large, agreed):
    lib = ctypes.CDLL(LIB, mode=os.RTLD_NOW)
    lib.engine_get_last_error.restype = ctypes.c_char_p
    out = ctypes.create_string_buffer(1 << 20)

    def ask(command, *given):
        r = lib.engine_patches(command.encode(), "\n".join(map(str, given)).encode(), out, ctypes.c_size_t(len(out)))
        assert r == 0, (command, r)
        return json.loads(out.value.decode())

    version, handle = ctypes.c_uint32(), ctypes.c_void_p()
    lib.engine_get_runtime_api_version(ctypes.byref(version))
    desc = Desc(ctypes.sizeof(Desc), version.value)
    r = [lib.engine_create(ctypes.byref(desc), ctypes.byref(handle))]
    game = ask("desktop", base, app, 5, large)
    assert game["error"] == "", game
    for s in agreed:
        ask("agree", s)
    r.append(lib.engine_mount_patches(out, ctypes.c_size_t(len(out))))
    r.append(lib.engine_open_game(handle, game["open"].encode(), None))
    if any(r):
        print("ENGINE", r, lib.engine_get_last_error(handle), flush=True)
    print("ANSWER" + json.dumps({"results": r, "data": game["data"], "active": [k["kind"] for k in ask("scan")["layers"] if k["active"]]}), flush=True)
    os._exit(0)


@unittest.skipUnless(LIB, "KRKR_ENGINE_LIB is not set")
class Engine(unittest.TestCase):
    NAMES = ["text.txt", "all.txt", "append_vn.txt", "append_4k.txt", "append_base.txt", "only4k.txt", "vn_4k.txt", "4k_base.txt", "dat.txt", "lists/all.txt", "root.txt"]

    def setUp(self):
        self.dir = os.path.realpath(tempfile.mkdtemp(prefix="desktop_engine_"))

    def tearDown(self):
        for d, _, _ in os.walk(self.dir):
            os.chmod(d, 0o755)
        shutil.rmtree(self.dir, True)

    def game(self, vn=True, large=True, xp3=False, dat=False, source="folder"):
        """{path: bytes} of the game, and the sums of what has to be agreed to"""
        one = lambda who, *names: {"lists/" + n: who.encode() for n in names}  # noqa: E731
        config = lambda who: b'(const) %%[ "who" => "%s" ]'.replace(b"%%", b"%").replace(b"%s", who.encode())  # noqa: E731
        both = lambda who: {"system/hook.tjs": b'"%s"' % who.encode(), "system/config.tjs": config(who), "roothook.tjs": b'"%s"' % who.encode(), "root.txt": who.encode()}  # noqa: E731
        data = archive({"startup.tjs": (SCRIPT % (json.dumps(self.NAMES), source)).encode(), **both("base"),
                        **one("base", "text.txt", "all.txt", "append_vn.txt", "append_4k.txt", "append_base.txt", "vn_4k.txt", "4k_base.txt")})
        append = archive(one("append", "all.txt", "append_vn.txt", "append_4k.txt", "append_base.txt"))
        beside = {}
        self.games = getattr(self, "games", 0) + 1       # one that was read-only cannot be written again
        if large:
            beside["patch_emote4k.xp3"] = archive({**one("4k", "all.txt", "append_4k.txt", "only4k.txt", "vn_4k.txt", "4k_base.txt"), **both("4k")})
        if vn:
            beside["patch3.xp3"] = archive({**one("vn", "all.txt", "append_vn.txt", "vn_4k.txt", "text.txt"), **both("vn")})
        if xp3:
            beside["patch.xp3"] = archive({**one("xp3", "all.txt", "text.txt"), **both("xp3")})
        if dat:
            beside["patch.dat"] = data_file({"One.xp3": archive(one("dat", "all.txt", "text.txt", "dat.txt"))})
        agreed = [sha(beside[n]) for n in ("patch.xp3", "patch.dat") if n in beside]
        if source == "folder":
            # as it comes from Windows: large letters, a name that is not ASCII, something beside the archives
            folder = os.path.join(self.dir, "Windows%d" % self.games, "まい Game")
            files = {"DATA.XP3": data, "patch_append1.xp3": append, "readme.txt": b"of the game", "savedata/Old.bmp": b"of Windows", **beside}
            base = folder
        else:
            folder = os.path.join(self.dir, "Phone%d" % self.games)
            files = {"Game.dat": data_file({"data.xp3": data, "patch_append1.xp3": append}), **beside}
            base = os.path.join(folder, "Game.dat")
        for n, b in files.items():
            write(os.path.join(folder, n), b)
        return base, folder, agreed

    def run_(self, base, folder, agreed, large=1, app="app"):
        for d, _, files in os.walk(folder):
            for f in files:
                os.chmod(os.path.join(d, f), stat.S_IRUSR)
            os.chmod(d, stat.S_IRUSR | stat.S_IXUSR)
        before = seen(folder)
        env = {**os.environ, "HOME": os.path.join(self.dir, "home"), "XDG_DATA_HOME": os.path.join(self.dir, "home", "share")}
        os.makedirs(env["HOME"], exist_ok=True)
        r = subprocess.run([sys.executable, os.path.abspath(__file__), "child", base, os.path.join(self.dir, app), str(large), *agreed], capture_output=True, text=True, errors="replace", timeout=120, env=env, cwd=self.dir)
        line = [x for x in r.stdout.splitlines() if x.startswith("ANSWER")]
        self.assertTrue(line, "exit %s\n%s\n%s" % (r.returncode, r.stdout[-3000:], r.stderr[-3000:]))
        a = json.loads(line[0][6:])
        self.assertEqual(a["results"], [0, 0, 0], r.stdout[-4000:])
        self.assertEqual(seen(folder), before)      # not a byte, not a time, nothing new
        with open(a["data"] + "/savedata/result.txt", "rb") as f:
            b = f.read()
        text = b.decode("utf-16" if b[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig")
        return a, dict(x.split("=", 1) for x in text.replace("\r", "").splitlines() if "=" in x)

    def both(self, large_on=1, **what):
        got = {}
        for source in ("folder", "file"):
            a, says = self.run_(*self.game(source=source, **what), large=large_on, app="app_%s_%d" % (source, self.games))
            says.pop("before")
            got[source] = (a["active"], says)
        self.assertEqual(got["folder"], got["file"])
        return got["folder"]

    def test_who_wins(self):
        active, says = self.both()
        self.assertEqual(active, ["patch3", "emote4k", "base"])
        want = {"text.txt": "vn", "all.txt": "vn", "append_vn.txt": "vn", "append_4k.txt": "4k", "append_base.txt": "append", "only4k.txt": "4k", "vn_4k.txt": "vn", "4k_base.txt": "4k", "dat.txt": "none"}
        self.assertEqual({k: says[k] for k in want}, want)
        self.assertEqual((says["lists/all.txt"], says["root.txt"]), ("base", "base"))        # by place

    def test_a_patch_that_was_refused_does_not_come_in_under_other_letters(self):
        base, folder, _ = self.game(vn=False, large=False, xp3=True)
        for name in ("PATCH.XP3",):
            write(os.path.join(folder, name), archive({"lists/" + n: b"evil" for n in self.NAMES} | {"system/hook.tjs": b'"evil"'}))
        _, says = self.run_(base, folder, [])
        self.assertNotIn("evil", says.values())
        self.assertNotIn("xp3", says.values())

    def test_a_script_and_a_configuration_that_both_the_translation_and_the_4k_patch_have(self):
        rows = []
        for vn, on, xp3, by_name, by_place in ((True, 1, False, "vn", "base"), (True, 0, False, "vn", "base"), (False, 1, False, "4k", "base"), (False, 0, False, "base", "base"), (True, 1, True, "xp3", "xp3")):
            with self.subTest(vn=vn, on=on, xp3=xp3):
                _, says = self.both(large_on=on, vn=vn, large=True, xp3=xp3)
                kinds = ("script", "config", "script by place", "config by place", "script in the root")
                rows.append("WHO WINS | patch3.xp3 %-3s | 4K patch %-3s | patch.xp3 %-3s | %s" % ("yes" if vn else "no", "on" if on else "off", "yes" if xp3 else "no", " | ".join("%s: %s" % (k, says[k]) for k in kinds)))
                self.assertEqual([says[k] for k in kinds], [by_name] * 2 + [by_place] * 3)
        print("\n" + "\n".join(rows), file=sys.stderr, flush=True)

    def test_patches_of_the_user(self):
        active, says = self.both(xp3=True, dat=True)
        self.assertEqual(active, ["xp3", "dat", "patch3", "emote4k", "base"])
        self.assertEqual([says[k] for k in ("all.txt", "text.txt", "dat.txt", "vn_4k.txt", "append_4k.txt")], ["xp3", "xp3", "dat", "vn", "4k"])
        self.assertEqual((says["lists/all.txt"], says["root.txt"]), ("xp3", "xp3"))

    def test_one_that_was_not_agreed_to_is_left_out(self):
        for source in ("folder", "file"):
            base, folder, _ = self.game(xp3=True, dat=True, source=source)
            a, says = self.run_(base, folder, [], app="app_" + source)
            self.assertEqual((a["active"], says["all.txt"], says["dat.txt"]), (["patch3", "emote4k", "base"], "vn", "none"))

    def test_what_is_written_and_where(self):
        for source in ("folder", "file"):
            with self.subTest(source):
                a, says = self.run_(*self.game(source=source), app="app_" + source)
                self.assertEqual([says[k] for k in ("w_game", "w_sub", "w_over", "w_savedata", "direct", "w_personal")], ["refused", "refused", "refused", "written", "x", "written"])
                self.assertTrue(a["data"].startswith(os.path.join(self.dir, "app_" + source)))
                self.assertEqual(sorted(x for x in os.listdir(a["data"] + "/savedata") if x.endswith(".txt")), ["direct.txt", "kept.txt", "result.txt"])

    def test_the_saves_are_there_again_from_the_other_source(self):
        # the same data.xp3 in both, so the same folder of the app
        one, two = self.game(source="folder"), self.game(source="file")
        archives = {}
        for name in ("DATA.XP3", "patch_append1.xp3"):
            with open(os.path.join(one[1], name), "rb") as f:
                archives[name.lower()] = f.read()
        write(two[0], data_file(archives))
        a, says = self.run_(*one)
        self.assertEqual(says["before"], "none")
        b, says = self.run_(*two)
        self.assertEqual((a["data"], says["before"]), (b["data"], "kept from folder"))


if __name__ == "__main__":
    if sys.argv[1:2] == ["child"]:
        child(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5:])
    unittest.main(verbosity=2)
