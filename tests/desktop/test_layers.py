"""What a desktop starts a game from and which patches lie over it: cpp/core/environ/PatchLayers.h and DataFolder.h by themselves, on archives made here.
Every case that says so runs from a folder of Windows and from a data file, and has to give the same."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from made import archive, data_file, seen, sha, write  # noqa: E402

CORE = os.path.join(HERE, "..", "..", "cpp")
ORDER = ["download", "xp3", "dat", "patch3", "emote4k", "base"]


def build(folder, define=""):
    """define: KRKR_TEST_NO_REPLACE for a card that gives no name twice, as that of the Switch"""
    exe = os.path.join(folder, "layers%s.exe" % define)
    crypto = os.path.join(CORE, "external", "monocypher")
    sources = [os.path.join(HERE, "layers.cpp"), os.path.join(crypto, "monocypher.c"), os.path.join(crypto, "monocypher-ed25519.c")]
    if os.name == "nt":
        vc = os.environ.get("VCVARS", r"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat")
        with open(os.path.join(folder, "b.bat"), "w") as f:
            f.write('@call "%s" >nul 2>&1\n@cl /nologo /utf-8 /std:c++17 /EHsc /O2 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS %s /I "%s" /I "%s" /I "%s" %s /Fe"%s"\n'
                    % (vc, "/D" + define if define else "", os.path.join(CORE, "core", "environ"), os.path.join(CORE, "core", "utils"), crypto, " ".join('"%s"' % s for s in sources), exe))
        r = subprocess.run(["cmd", "/c", os.path.join(folder, "b.bat")], cwd=folder, capture_output=True, text=True, errors="replace", creationflags=0x08000000)
    else:
        for s in sources[1:]:
            subprocess.run(["cc", "-O1", "-c", s, "-o", os.path.join(folder, os.path.basename(s) + ".o")], check=True)
        r = subprocess.run(["c++", "-std=c++17", "-O1", "-Wall", *(["-D" + define] if define else []), "-I", os.path.join(CORE, "core", "environ"), "-I", os.path.join(CORE, "core", "utils"), "-I", crypto, sources[0], *(os.path.join(folder, os.path.basename(s) + ".o") for s in sources[1:]), "-o", exe], capture_output=True, text=True)
    if r.returncode:
        raise AssertionError((r.stdout + r.stderr)[-3000:])
    return exe


class Case(unittest.TestCase):
    exe = None

    @classmethod
    def setUpClass(cls):
        if not Case.exe:
            built = tempfile.mkdtemp(prefix="desktop_built_")
            unittest.addModuleCleanup(shutil.rmtree, built, True)
            Case.exe = build(built)
            Case.card = build(built, "KRKR_TEST_NO_REPLACE")

    def setUp(self):
        self.dir = os.path.realpath(tempfile.mkdtemp(prefix="desktop_")).replace("\\", "/")
        self.archives = {"data.xp3": archive({"startup.tjs": b"0", "text.ks": b"base"}), "voice.xp3": archive({"a.ogg": b"v"})}

    def tearDown(self):
        shutil.rmtree(self.dir, True)

    def path(self, p=""):
        return self.dir + "/" + p

    def both(self, patch3=None, **more):
        """The same game as a folder and as a data file, each with a folder of the app of its own"""
        everything = {**self.archives, **more}
        for n, b in everything.items():
            write(self.path("win/Game/" + n), b)
        write(self.path("phone/Game.dat"), data_file({**everything, **({"patch3.xp3": patch3} if patch3 else {})}))
        if patch3:
            write(self.path("win/Game/patch3.xp3"), patch3)
        return {"folder": self.path("win/Game"), "file": self.path("phone/Game.dat")}

    def beside(self, source):
        return self.path("win/Game/" if source == "folder" else "phone/")

    def ask(self, base, *commands, large=1, app=None):
        first = ["desktop", base, app or self.path("app"), 5, large]
        lines = "".join("\x1f".join(map(str, c if isinstance(c, (list, tuple)) else [c])) + "\n" for c in [first, *commands])
        r = subprocess.run([self.exe], input=lines.encode(), capture_output=True, creationflags=0x08000000 if os.name == "nt" else 0)
        self.assertEqual(r.returncode, 0, r.stderr[-500:])
        return [json.loads(x) for x in r.stdout.decode().splitlines()]

    def layers(self, status):
        return {x["kind"]: x for x in status.get("patches", status)["layers"]}

    def active(self, status):
        return [x["kind"] for x in status.get("patches", status)["layers"] if x["active"]]


class Bases(Case):
    def test_both_say_the_same(self):
        got = {}
        for source, base in self.both().items():
            d, archives = self.ask(base, "archives")
            self.assertEqual((d["error"], d["source"], self.active(d)), ("", source, ["base"]))
            self.assertEqual(os.path.basename(d["open"]), "data.xp3")
            self.assertEqual(os.path.dirname(d["open"]), d["game"])
            self.assertTrue(os.path.isdir(d["data"] + "/savedata"))
            self.assertEqual(archives, [] if source == "folder" else ["data.xp3", "voice.xp3"])
            got[source] = d["data"]
        self.assertEqual(got["folder"], got["file"])        # the saves are the same, whatever it is started from

    def test_the_folder_of_the_app_stays_when_the_game_changes(self):
        bases = self.both()
        before = self.ask(bases["folder"])[0]["data"]
        write(self.path("win/Game/patch_append1.xp3"), archive({"x": b"1"}))
        write(self.path("win/Game/patch3.xp3"), archive({"x": b"2"}))
        self.assertEqual(self.ask(bases["folder"])[0]["data"], before)
        os.rename(self.path("win/Game"), self.path("win/Elsewhere"))
        self.assertEqual(self.ask(self.path("win/Elsewhere"))[0]["data"], before)
        write(self.path("win/Elsewhere/data.xp3"), archive({"startup.tjs": b"another game"}))
        self.assertNotEqual(self.ask(self.path("win/Elsewhere"))[0]["data"], before)

    def test_an_archive_can_be_chosen_and_names_can_have_large_letters(self):
        self.assertEqual(self.ask(self.both()["folder"] + "/data.xp3")[0]["game"], self.path("win/Game"))
        write(self.path("old/DATA.XP3"), self.archives["data.xp3"])
        write(self.path("old/PATCH3.XP3"), archive({"text.ks": b"vn"}))
        write(self.path("old/Patch_Emote4K.xp3"), archive({"text.ks": b"4k"}))
        d = self.ask(self.path("old"))[0]
        self.assertEqual((d["error"], self.active(d)), ("", ["patch3", "emote4k", "base"]))

    def test_what_is_no_game(self):
        write(self.path("a.dat"), b"MTSUDAT1" + b"\xff" * 30)
        write(self.path("b.dat"), data_file({"other.xp3": archive({"a": b"1"})}))
        whole = data_file(self.archives)
        write(self.path("c.dat"), whole[:-1])
        os.mkdir(self.path("empty"))
        for base, error in (("a.dat", "damaged"), ("b.dat", "not a game"), ("c.dat", "damaged"), ("empty", "not a game"), ("gone", "missing")):
            with self.subTest(base):
                d = self.ask(self.path(base))[0]
                self.assertEqual((d["error"], d["patches"]), (error, None))

    def test_the_folder_of_the_app_is_never_in_that_of_the_game(self):
        base = self.both()["folder"]
        self.assertEqual(self.ask(base, app=base + "/app")[0]["error"], "folder")


class Layers(Case):
    def test_the_whole_order(self):
        """download > patch.xp3 > patch.dat > patch3.xp3 > patch_emote4k.xp3 > base. A download is put there as it is after its signature was right
        (that is tested with the keys for tests in the main project)."""
        plans = {}
        for source, base in self.both(patch3=archive({"text.ks": b"packed vn"})).items():
            app = self.path("app_" + source)
            here = self.beside(source)
            x, d = archive({"text.ks": b"xp3"}), data_file({"One.xp3": archive({"text.ks": b"dat"})})
            write(here + "patch.xp3", x), write(here + "patch.dat", d), write(here + "patch_emote4k.xp3", archive({"text.ks": b"4k"}))
            if source == "file":
                write(here + "patch3.xp3", archive({"text.ks": b"vn"}))
            first = self.ask(base, "scan", app=app)[0]
            self.assertEqual(self.active(first), ["patch3", "emote4k", "base"])     # patches with scripts of others are asked for, either way
            own = first["data"] + "/patches/"
            down = archive({"text.ks": b"download"})
            write(own + "patch_1.0.0.xp3", down)
            with open(own + "state.txt") as f:
                lines = f.read()
            edition = first["patches"]["edition"]
            write(own + "state.txt", (lines + "current=patch_1.0.0.xp3\ncurrent.version=1.0.0\ncurrent.size=%d\ncurrent.sha=%s\ncurrent.edition=%s\n" % (len(down), sha(down), edition)).encode())
            s, _, _, plan = self.ask(base, ["agree", sha(x)], ["agree", sha(d)], "plan", app=app)
            s = self.ask(base, app=app)[0]
            self.assertEqual(self.active(s), ORDER)
            self.assertEqual([k["kind"] for k in s["patches"]["layers"]], ORDER)
            plans[source] = [(os.path.basename(m[0]), m[4]) for m in plan if not (m[1] and m[0].endswith("patch3.xp3"))]     # that in the data file belongs to the base
        self.assertEqual(plans["folder"], plans["file"])
        self.assertEqual(plans["folder"], [("patch_emote4k.xp3", 1), ("patch3.xp3", 1), ("one.xp3", 2), ("patch.xp3", 2), ("patch_1.0.0.xp3", 2)])

    def test_the_4k_patch_lies_below_the_translation_that_comes_in_the_data_file(self):
        base = self.both(patch3=archive({"text.ks": b"vn"}))["file"]
        write(self.path("phone/patch_emote4k.xp3"), archive({"text.ks": b"4k"}))
        self.assertEqual([os.path.basename(m[0]) for m in self.ask(base, "plan")[1]], ["patch_emote4k.xp3", "patch3.xp3"])

    def test_the_4k_patch_on_off_damaged_and_gone(self):
        good = archive({"a.bin": b"4k" * 3000})
        for source, base in self.both().items():
            with self.subTest(source):
                file, app = self.beside(source) + "patch_emote4k.xp3", self.path("app_" + source)
                s = self.ask(base, app=app)[0]
                self.assertEqual((self.layers(s)["emote4k"]["there"], self.active(s)), (False, ["base"]))
                without = s["patches"]["key"]
                write(file, good)
                on, off, plan = self.ask(base, ["off", "emote4k"], "plan", app=app)
                self.assertEqual((self.active(on), self.active(off), [m[4] for m in plan]), (["emote4k", "base"], ["base"], [0]))
                self.assertEqual((off["key"], on["patches"]["key"] != without), (without, True))        # its pictures are kept apart from others
                self.assertEqual(self.active(self.ask(base, large=0, app=app)[0]), ["base"])           # the switch in the settings
                self.assertEqual(self.active(self.ask(base, large=1, app=app)[0]), ["emote4k", "base"])
                for wrong in (b"", good[:-1], b"\0" * 500):
                    write(file, wrong)
                    s = self.ask(base, app=app)[0]
                    self.assertEqual((self.layers(s)["emote4k"]["problem"], self.active(s)), ("damaged", ["base"]))
                os.remove(file)

    def test_the_4k_patch_does_not_make_it_another_edition(self):
        base = self.both()["folder"]
        before = self.ask(base)[0]["patches"]["edition"]
        write(self.path("win/Game/patch_emote4k.xp3"), archive({"a": b"1"}))
        os.utime(self.path("win/Game/data.xp3"))        # looked at again
        self.assertEqual(self.ask(base)[0]["patches"]["edition"], before)
        self.assertEqual(self.ask(self.path("phone/Game.dat"), app=self.path("other"))[0]["patches"]["edition"], before)

    def test_phones_know_no_4k_patch(self):
        write(self.path("phone/patch_emote4k.xp3"), archive({"a": b"1"}))
        self.both()
        lines = "\x1f".join(["open", self.path("game"), self.path("own"), self.path("cache"), self.path("phone/Game.dat"), "0", "0", "5", self.path("phone")]) + "\nplan\n"
        r = subprocess.run([self.exe], input=lines.encode(), capture_output=True, creationflags=0x08000000 if os.name == "nt" else 0)
        s, plan = [json.loads(x) for x in r.stdout.decode().splitlines()]
        self.assertEqual(([x["kind"] for x in s["layers"]], plan), (["download", "xp3", "dat", "patch3", "base"], []))

    def test_damaged_and_not_agreed_to(self):
        for source, base in self.both().items():
            with self.subTest(source):
                here, app = self.beside(source), self.path("app_" + source)
                for name, b in (("patch.xp3", b"XP3 but not really"), ("patch.dat", b"MTSUDAT1" + b"\xff" * 40), ("patch3.xp3", archive({"a": b"1" * 500})[:-1])):
                    write(here + name, b)
                    s, t = self.ask(base, ["agree", sha(b)], app=app)
                    self.assertEqual(self.active(t), ["base"], name)
                    os.remove(here + name)
                x = archive({"text.ks": b"xp3"})
                write(here + "patch.xp3", x)
                s, t = self.ask(base, ["agree", sha(x)], app=app)
                self.assertEqual((self.active(s), self.active(t)), (["base"], ["xp3", "base"]))
                write(here + "patch.xp3", archive({"text.ks": b"changed"}))
                self.assertEqual(self.active(self.ask(base, app=app)[0]), ["base"])
                os.remove(here + "patch.xp3")

    def test_nothing_of_the_user_is_touched(self):
        for source, base in self.both(patch3=archive({"text.ks": b"vn"})).items():
            for n in ("patch.xp3", "patch.dat", "patch_emote4k.xp3"):
                write(self.beside(source) + n, archive({"a": n.encode()}))
            before = seen(self.beside(source))
            self.ask(base, ["off", "patch3"], ["on", "patch3"], "starting", "starting", "restore", "plan", "cache", app=self.path("app_" + source))
            self.ask(base, "plan", app=self.path("app_" + source))
            self.assertEqual(seen(self.beside(source)), before)


class Folder(Case):
    def test_places(self):
        g, d = "/mnt/Windows/Game", "/home/u/.local/share/app/games/1"
        cases = {g + "/savedata/a.bmp": d + "/savedata/a.bmp", "/mnt/windows/game/savedata/a.bmp": d + "/savedata/a.bmp", g + "//savedata/": d + "/savedata", g + "/SaveData/x/y": d + "/savedata/x/y",
                 g + "/savedata/../data.xp3": g + "/savedata/../data.xp3", g + "/savedata2/a": g + "/savedata2/a", g + "/data.xp3": g + "/data.xp3", "/etc/x": "/etc/x"}
        out = self.ask(self.path("gone"), "\x1f".join(["place", g + "/savedata/a"]), ["open folder", g, d], *(["place", k] for k in cases))
        self.assertEqual(out[1], g + "/savedata/a")     # phones: nothing is set, nothing is moved
        self.assertEqual(out[3:], list(cases.values()))

    def test_writes(self):
        g, d = "/mnt/Windows/Game", "/home/u/app"
        yes = [g + "/savedata/a", d + "/savedata/a", d + "/temp/x", d + "/personal.txt", d + "/savedata/sub/../b", g + "/savedata/x/../y"]
        no = [g, g + "/a", g + "/sub/a", "/mnt/windows/GAME/a", g + "/savedata/../a", g + "/./a", "\\mnt\\windows\\game\\a",
              # anywhere else on the computer, and out of the folder of the app by a detour
              "/tmp/a", g + "2/a", "/home/u/.bashrc", d + "2/a", d + "/../a", d + "/savedata/../../.bashrc", g + "/savedata/../../../etc/x", "a", "", "C:/Windows/a", "//server/share/a", "sdmc:/atmosphere/a",
              # what the app keeps for itself: which patches the user has agreed to, the download, the archives
              d + "/patches/state.txt", d + "/savedata/../patches/state.txt", d + "/Patches/state.txt", d + "/cache/patches/x", d + "/state/state.txt", d + "/layers/patch.xp3", d + "/game/data.xp3", d + "/patch.xp3", d + "/MaitetsuLastRun.DAT"]
        out = self.ask(self.path("gone"), ["write", g + "/a"], ["open folder", g, d], *(["write", k] for k in yes + no))
        self.assertEqual(out[1], True)
        self.assertEqual(out[3:], [True] * len(yes) + [False] * len(no))


    @unittest.skipIf(os.name == "nt", "names and links of Linux and macOS")
    def test_links_lead_nowhere_else(self):
        g, d = self.path("game"), self.path("app")
        for p in (g, d + "/savedata", d + "/patches", self.path("other")):
            os.makedirs(p)
        os.symlink(g, self.path("to_game"))
        os.symlink(g, d + "/savedata/to_game")
        os.symlink(d + "/patches", d + "/savedata/to_patches")
        os.symlink(self.path("other"), d + "/savedata/of_the_user")
        no = [self.path("to_game/a"), d + "/savedata/to_game/a", d + "/savedata/to_game/new/a", d + "/savedata/to_patches/state.txt"]
        out = self.ask(self.path("gone"), ["open folder", g, d], *(["write", k] for k in [*no, d + "/savedata/of_the_user/a", d + "/savedata/new/a"]))
        self.assertEqual(out[2:], [False] * len(no) + [True, True])     # somebody may keep the saves elsewhere

    @unittest.skipIf(os.name == "nt", "names and links of Linux and macOS")
    def test_a_folder_whose_name_is_a_line_of_the_state_agrees_to_nothing(self):
        bad = archive({"startup.tjs": b"of somebody"})
        folder = self.path("Game\nagreed=%s\nz" % sha(bad))
        write(folder + "/data.xp3", self.archives["data.xp3"])
        write(folder + "/patch.xp3", bad)
        os.symlink(folder, self.path("link"))
        for _ in range(3):
            self.assertNotIn("xp3", self.active(self.ask(self.path("link"))[0]) if self.ask(self.path("link"))[0]["error"] == "" else [])


class Console(Case):
    """The Switch: MaitetsuLastRun.dat and the patches in one folder of the card, saves and cache below it"""

    def start(self, *commands, file="card/MaitetsuLastRun.dat", root="card"):
        first = ["console", self.path(file), self.path(root), 1]
        lines = "".join("\x1f".join(map(str, c if isinstance(c, (list, tuple)) else [c])) + "\n" for c in [first, *commands])
        r = subprocess.run([self.card], input=lines.encode(), capture_output=True, creationflags=0x08000000 if os.name == "nt" else 0)
        self.assertEqual(r.returncode, 0, r.stderr[-500:])
        return [json.loads(x) for x in r.stdout.decode().splitlines()]

    def test_data_that_is_missing_or_damaged_is_told(self):
        os.mkdir(self.path("card"))
        self.assertEqual(self.start()[0]["error"], "missing")
        self.assertTrue(os.path.isdir(self.path("card/save")))      # the log and the saves have their place all the same
        whole = data_file(self.archives)
        for b, error in ((whole[:-1], "damaged"), (b"", "damaged"), (data_file({"other.xp3": archive({"a": b"1"})}), "not a game"), (whole, "")):
            write(self.path("card/MaitetsuLastRun.dat"), b)
            self.assertEqual(self.start()[0]["error"], error)
        write(self.path("no folder"), b"a file")
        self.assertEqual(self.start(root="no folder")[0]["error"], "folder")

    def test_folders_and_patches(self):
        write(self.path("card/MaitetsuLastRun.dat"), data_file({**self.archives, "patch3.xp3": archive({"text.ks": b"packed vn"})}))
        s = self.start()[0]
        self.assertEqual((s["open"], s["data"], self.active(s)), (self.path("card/game/data.xp3"), self.path("card"), ["base"]))
        self.assertFalse(os.path.exists(self.path("card/game")))
        for n, b in (("patch.xp3", archive({"text.ks": b"x"})), ("patch.dat", data_file({"One.xp3": archive({"text.ks": b"d"})})), ("patch3.xp3", archive({"text.ks": b"vn"})), ("patch_emote4k.xp3", archive({"text.ks": b"4k"}))):
            write(self.path("card/" + n), b)
        before = {k: v for k, v in seen(self.path("card")).items() if k.startswith(("patch", "Mai"))}
        s, plan, archives = self.start("plan", "archives")
        # nobody can be asked on a console, so what lies there counts; the 4K patch does not
        self.assertEqual(self.active(s), ["xp3", "dat", "patch3", "base"])
        self.assertEqual([os.path.basename(m[0]) for m in plan], ["patch3.xp3", "patch3.xp3", "one.xp3", "patch.xp3"])
        self.assertEqual(archives, ["data.xp3", "voice.xp3"])
        write(self.path("card/patch.xp3"), b"XP3 damaged")
        self.assertEqual(self.active(self.start()[0]), ["dat", "patch3", "base"])
        write(self.path("card/patch.xp3"), archive({"text.ks": b"x"}))
        self.assertEqual({k: v[2] for k, v in seen(self.path("card")).items() if k in before}, {k: v[2] for k, v in before.items()})

    def test_what_is_chosen_is_kept_on_a_card_that_gives_no_name_twice(self):
        write(self.path("card/MaitetsuLastRun.dat"), data_file(self.archives))
        write(self.path("card/patch3.xp3"), archive({"text.ks": b"vn"}))
        for command, active in ((["off", "patch3"], ["base"]), (["on", "patch3"], ["patch3", "base"]), (["off", "patch3"], ["base"])):
            self.assertEqual(self.active(self.start(command)[1]), active)
            self.assertEqual(self.active(self.start()[0]), active)      # and after the next start
        self.start("cache")         # what is made for another set of patches is thrown away before every game, and nothing else
        self.assertEqual(self.active(self.start()[0]), ["base"])
        write(self.path("card/state/download.part"), b"half")
        self.start("cache")
        self.assertTrue(os.path.exists(self.path("card/state/download.part")))
        state = self.path("card/state/state.txt")
        os.rename(state, state + ".new")        # switched off between the two steps
        self.assertEqual(self.active(self.start()[0]), ["base"])

    def test_saves_and_the_folder_of_the_game(self):
        c = self.path("card")
        out = self.start(["open folder", c + "/game", c], ["place", c + "/game/savedata/a.bmp"], ["write", c + "/game/x"], ["write", c + "/save/a"])
        self.assertEqual(out[2:], [c + "/savedata/a.bmp", False, True])

    def test_time_in_sleep_is_left_out(self):
        def sees(*at):
            return self.start(["gap", " ".join(map(str, at))])[1]
        self.assertEqual(sees(1000, 1016, 1032, 1500), [1000, 1016, 1032, 1500])       # every millisecond is there, not only whole seconds
        self.assertEqual(sees(1000, 1016, 3601016, 3601032), [1000, 1016, 1032, 1048])  # an hour asleep
        self.assertEqual(sees(100, 2100, 4100, 4090, 4120), [100, 2100, 4100, 4100, 4120])      # a long picture counts; nothing goes back
        self.assertEqual(sees(5, 90005, 180005, 180021), [5, 21, 37, 53])


if __name__ == "__main__":
    unittest.main()
