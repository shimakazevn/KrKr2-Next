"""Games made here, played in the engine on Linux: two taps on a film, text that appears letter by letter, and how much work a picture that stands costs."""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from play import LIB, play  # noqa: E402

FILM = r"""
var v = new VideoOverlay(win), on = false, over = -1, heard = 0, after = 0;
told = function(l, what, x, y) { if (what == "down") { if (over < 0) heard++; else after++; } };
v.mode = MODE; v.loop = LOOP; v.onStatusChanged = function(s) { if (s == "play") on = true; if (s == "stop" && on && over < 0) over = now(); };
v.open("film.mp4"); var f = new TestLayer(win, base); f.visible = true; f.setPos(0, 0); f.setImageSize(1280, 720); f.setSizeToImageSize(); f.absolute = 1000;
if (MODE == vomLayer) v.layer1 = f; else f.visible = false;
v.setBounds(0, 0, 1280, 720); v.visible = true; v.play(); PLACE
function tick(t) { if (now() < 5500) return; System.removeContinuousHandler(tick); lines.add("over " + over); lines.add("heard " + heard); lines.add("after " + after); v.close(); done(); }
System.addContinuousHandler(tick);
"""
TAP = lambda at, x=900, y=500: [(at, "down", x, y), (at + 0.06, "up", x, y)]  # noqa: E731


@unittest.skipUnless(LIB, "KRKR_ENGINE_LIB is not set")
class Film(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="desktop_film_")
        unittest.addModuleCleanup(shutil.rmtree, cls.dir, True)
        cls.film = {}
        for size in ("1280x720", "320x180"):    # a test card of three seconds
            p = os.path.join(cls.dir, size + ".mp4")
            subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc=size=%s:rate=30:duration=3" % size, "-c:v", "libx264", "-pix_fmt", "yuv420p", p], check=True)
            with open(p, "rb") as f:
                cls.film[size] = f.read()

    def film_(self, mode, touches, loop="false", size="1280x720", place=""):
        a = play(FILM.replace("MODE", mode).replace("LOOP", loop).replace("PLACE", place), {"film.mp4": self.film[size]}, touches, seconds=14)
        got = {k: int(v) for k, v in (x.split(" ") for x in a["lines"])}
        self.assertEqual(sorted(got), ["after", "heard", "over"], a["log"][-3000:])
        return got

    def films(self, *all_):
        """Several at a time: most of each is waiting"""
        with ThreadPoolExecutor(3) as pool:
            return list(pool.map(lambda x: self.film_(*x[0], **x[1]), all_))

    def test_two_taps_end_a_film_in_every_way_to_show_one(self):
        modes, taps = ("vomOverlay", "vomMixer", "vomLayer"), ([], TAP(1.2), TAP(1.2) + TAP(1.45))
        got = self.films(*(((m, t), {}) for m in modes for t in taps))
        for i, mode in enumerate(modes):
            with self.subTest(mode):
                whole, one, two = got[3 * i:3 * i + 3]
                print("FILM", mode, "alone", whole, "one tap", one, "two taps", two, file=sys.stderr)
                self.assertGreater(whole["over"], 2500)
                self.assertGreater(one["over"], 2500)
                self.assertTrue(1000 < two["over"] < 2300, two)
                self.assertEqual([one["heard"], two["heard"], two["after"]], [1, 1, 0])

    def test_a_film_that_does_not_fill_the_screen_or_never_ends_stays(self):
        ways = (("a small one", dict(size="320x180")), ("a loop", dict(loop="true")), ("a hidden one", dict(place="f.visible = false;")), ("a faint one", dict(place="f.opacity = 90;")),
                ("one with a part that repeats", dict(place="v.setSegmentLoop(0, 60);")))
        for (name, _), two in zip(ways, self.films(*((("vomLayer", TAP(1.2) + TAP(1.45)), how) for _, how in ways))):
            with self.subTest(name):
                print("FILM", name, "two taps", two, file=sys.stderr)
                self.assertTrue(two["over"] == -1 or two["over"] > 2500, two)
                self.assertEqual(two["heard"], 2)


# As message windows do it: each letter on two small layers, its edge and its face, that fade in one after the other and are laid on two large ones when they
# are whole. A tap shows the rest at once.
TEXT = r"""
base.setImageSize(1280, 720); var N = 60, all = [], shown = 0, tapped = -1, STEP = 40, FADE = 160;
function layer(p, w, h) { var l = new TestLayer(win, p); l.setImageSize(w, h); l.setSizeToImageSize(); l.type = ltAlpha; l.fillRect(0, 0, w, h, 0); l.visible = true; l.hitThreshold = 256; return l; }
var edge = layer(base, 1280, 200), face = layer(base, 1280, 200), M = new TestLayer(win, base); edge.top = face.top = 480; M.setImageSize(40, 40); M.type = ltAlpha; M.font.height = 30;
for (var i = 0; i < N; i++) { var c = %[]; c.x = 40 + i % 30 * 40; c.y = 10 + i \ 30 * 50; c.laid = false; var s = $(0x41 + i % 26);
  c.b = layer(edge, 40, 40); M.fillRect(0, 0, 40, 40, 0); M.drawText(4, 4, s, 0x203040, 255, true, 512, 0x102030, 2, 0, 0); c.b.assignImages(M); c.b.setPos(c.x, c.y); c.b.opacity = 0;
  c.a = layer(face, 40, 40); M.fillRect(0, 0, 40, 40, 0); M.drawText(4, 4, s, 0xE0C080, 255, true); c.a.assignImages(M); c.a.setPos(c.x, c.y); c.a.opacity = 0; all.add(c); }
told = function(l, what, x, y) { if (what == "down" && tapped < 0) tapped = frame; };
function lay(c) { c.laid = true; edge.operateRect(c.x, c.y, c.b, 0, 0, 40, 40); face.operateRect(c.x, c.y, c.a, 0, 0, 40, 40); invalidate c.a; invalidate c.b; shown++; }
var frame = 0; function tick(t) { frame++; var time = tapped >= 0 ? 1e6 : frame * 16; for (var i = 0; i < N; i++) { var c = all[i]; if (c.laid) continue; var o = (time - i * STEP) * 255 \ FADE; if (o >= 255) lay(c); else if (o > 0) c.a.opacity = c.b.opacity = o; }
  if (frame % 5 == 0) lines.add("f " + frame + " " + shown); if (frame == END) { System.removeContinuousHandler(tick);
    for (var y = 0; y < 100; y += 3) { var h = 7; for (var x = 0; x < 1280; x += 2) h = (h * 33 + face.getMaskPixel(x, y) * 3 + edge.getMaskPixel(x, y)) & 0xFFFFFFFF; lines.add("row " + y + " " + h); } lines.add("tapped " + tapped); done(); } }
System.addContinuousHandler(tick);
"""


@unittest.skipUnless(LIB, "KRKR_ENGINE_LIB is not set")
class Text(unittest.TestCase):
    def text(self, wait, touches=(), end=200):
        return play(TEXT.replace("END", str(end)), touches=touches, seconds=20, switches={"putoff": wait}, sums=True)

    def test_letters_that_wait_show_the_same_as_letters_that_do_not(self):
        one, other = (self.text(w) for w in (0, 1))
        self.assertEqual(one["lines"], other["lines"])
        print("TEXT pictures shown", one["shown"], other["shown"], "different ones", len(set(one["sums"])), len(set(other["sums"])), "the last one", one["sums"][-1:], other["sums"][-1:],
              "of the letters", one["lines"][-36:-26], [x[-160:] for x in one["log"].splitlines() if "font" in x.lower() or "xception" in x][:6], file=sys.stderr)
        self.assertGreater(len(set(one["sums"])), 60)       # it does appear bit by bit
        self.assertEqual(one["sums"][-1], other["sums"][-1])

    def test_a_tap_shows_the_whole_text_at_once(self):
        for wait in (0, 1):
            with self.subTest(wait=wait):
                a, whole = self.text(wait, TAP(1.0), end=120), self.text(wait)
                tapped = int(next(x for x in a["lines"] if x.startswith("tapped")).split(" ")[1])
                shown = {int(x.split(" ")[1]): int(x.split(" ")[2]) for x in a["lines"] if x.startswith("f ")}
                print("REVEAL wait", wait, "heard in frame", tapped, "letters", shown, file=sys.stderr)
                self.assertGreater(tapped, 0)
                self.assertLess(shown[tapped // 5 * 5], 60)
                self.assertEqual(shown[(tapped // 5 + 1) * 5], 60)
                self.assertEqual([x for x in a["lines"] if x.startswith("row")], [x for x in whole["lines"] if x.startswith("row")])
                self.assertEqual(a["sums"][-1], whole["sums"][-1])


@unittest.skipUnless(LIB, "KRKR_ENGINE_LIB is not set")
class Rough(unittest.TestCase):
    """Input, sizes, pauses and an end that come at any time (rough() in play.py), while the game makes, changes and drops layers and a film runs"""

    def test_it_stays_up(self):
        game = r"""
var v = new VideoOverlay(win); v.mode = vomLayer; var f = new TestLayer(win, base); f.setImageSize(320, 180); f.visible = true; v.layer1 = f; v.loop = true; v.open("film.mp4"); v.play();
var some = [], n = 0; win.onKeyDown = function(k, s) { n += k; }; win.onKeyPress = function(k) { n++; };
told = (function(l, what, x, y) { if (some.count > 20) { invalidate some[0]; some.erase(0); } var c = new TestLayer(win, base); c.setImageSize(60, 40); c.setSizeToImageSize(); c.type = ltAlpha; c.fillRect(0, 0, 60, 40, 0x80FF0000); c.setPos(x, y); c.visible = true; some.add(c); } incontextof global);
System.addContinuousHandler(function(t) { base.fillRect(n % 1000, 10, 20, 20, 0xFF000000 | n); n++; });
"""
        if not hasattr(Film, "film"):
            Film.setUpClass()
        runs = [(seed, thread) for seed in range(3) for thread in (1, 0)]
        with ThreadPoolExecutor(3) as pool:
            for (seed, thread), a in zip(runs, pool.map(lambda x: play(game, {"film.mp4": Film.film["320x180"]}, seconds=40, noise=x[0], switches={"tickthread": x[1]}), runs)):
                with self.subTest(seed=seed, thread=thread):
                    self.assertIn("ROUGH over", a["log"])


@unittest.skipUnless(LIB, "KRKR_ENGINE_LIB is not set")
class Work(unittest.TestCase):
    def test_a_picture_that_stands_is_neither_drawn_nor_read_again(self):
        still = 'var n = 0; function tick(t) { if (++n == 20) base.fillRect(100, 100, 50, 50, 0xFFFF0000); if (n == 200) { base.fillRect(300, 100, 50, 50, 0xFF00FF00); } if (n == 320) { System.removeContinuousHandler(tick); done(); } } System.addContinuousHandler(tick);'
        got = {on: play(still, switches={"skipshow": on, "skipread": on, "tickthread": 0}, sums=True, size=[1920, 1080]) for on in (0, 1)}
        for on, a in got.items():
            print("MEASURE still picture 1920x1080, %s: %.2f ms a frame, %d of %d frames read" % ("after" if on else "before", a["ms"], a["shown"], a["ticks"]), "pictures", list(dict.fromkeys(a["sums"])), file=sys.stderr)
        order = {on: [s for i, s in enumerate(a["sums"]) if not i or s != a["sums"][i - 1]] for on, a in got.items()}
        self.assertEqual(order[0], order[1])        # the same pictures in the same order
        self.assertLess(got[1]["shown"], 20)
        self.assertGreater(got[0]["shown"], 250)

    def test_a_picture_that_stands_is_there_again_in_another_size(self):
        still = 'var n = 0; base.fillRect(100, 100, 500, 300, 0xFFFF0000); function tick(t) { if (++n == 150) { System.removeContinuousHandler(tick); done(); } } System.addContinuousHandler(tick);'
        for thread in (0, 1):
            with self.subTest(thread=thread):
                always, later = (play(still, switches={"tickthread": thread}, sums=True, **how) for how in (dict(size=[800, 600]), dict(size=[1280, 720], resize=[1.0, 800, 600])))
                print("SIZE thread", thread, always["sums"][-1:], later["sums"], file=sys.stderr)
                self.assertGreater(len(set(later["sums"])), 1)
                self.assertEqual(later["sums"][-1], always["sums"][-1])

    def test_names_as_the_disk_has_them_are_not_searched_for(self):
        look = 'var there = 0; for (var i = 0; i < 3000; i++) there += Storages.isExistentStorage(System.exePath + "sub/Deep/file" + (i % 600) + ".txt") + Storages.isExistentStorage(System.exePath + "SUB/deep/FILE" + (i % 7) + ".TXT"); lines.add(there); lines.add(first("sub/Deep/file5.txt") + first("SUB/deep/FILE5.TXT") + first("sub/Deep/none.txt")); done(); function first(n) { try { var a = []; a.load(System.exePath + n); return a[0]; } catch(e) { return "none"; } }'
        beside = {"sub/Deep/file%d.txt" % i: b"%d" % i for i in range(300)}
        got = {}
        for on in (0, 1):
            a = play(look, beside=beside, switches={"exactpath": on}, under=["strace", "-f", "-c", "-e", "trace=openat,getdents64,stat,newfstatat"] if shutil.which("strace") else [])
            calls = {m[1]: int(m[0]) for m in re.findall(r"^\s*[\d.]+\s+[\d.]+\s+\d+\s+(\d+)(?:\s+\d+)?\s+(\w+)$", a["err"], re.M)}
            got[on] = a["lines"], calls
            print("MEASURE 6000 names, %s:" % ("after" if on else "before"), calls, file=sys.stderr)
        self.assertEqual(got[0][0], got[1][0])
        self.assertEqual(got[1][0], ["4500", "55none"])
        if got[0][1]:
            self.assertLess(got[1][1].get("getdents64", 0), got[0][1]["getdents64"] / 2)

    def test_a_save_that_fails_is_told_and_leaves_the_old_one(self):
        a = play(r"""
function tried(f) { try { f(); return "nothing"; } catch(e) { return "an error"; } }
function read(n) { var a = []; try { a.load(System.dataPath + n); } catch(e) { return "gone"; } return a[0]; }
["old"].save(System.dataPath + "kept.txt"); ["x"].save(System.dataPath + "folder/x.txt"); base.saveLayerImage(System.dataPath + "kept.bmp", "bmp24");
var big = []; for (var i = 0; i < 400000; i++) big[i] = "" + Math.random();
lines.add("text on a folder: " + tried(function { ["x"].save(System.dataPath + "folder"); }));
lines.add("picture on a folder: " + tried(function { base.saveLayerImage(System.dataPath + "folder", "bmp24"); }));
lines.add("values on a folder: " + tried(function { (Dictionary.saveStruct incontextof %[a: 1])(System.dataPath + "folder"); }));
lines.add("too large: " + tried(function { big.save(System.dataPath + "kept.txt"); })); lines.add("before: " + read("kept.txt"));
lines.add("after: " + tried(function { ["new"].save(System.dataPath + "kept.txt"); }) + " " + read("kept.txt")); done();""", disk=3000000)
        print("SAVE", a["lines"], file=sys.stderr)
        self.assertEqual(a["lines"], ["text on a folder: an error", "picture on a folder: an error", "values on a folder: an error", "too large: an error", "before: old", "after: nothing new"])

    def test_a_script_makes_no_file_and_no_folder_elsewhere(self):
        with tempfile.TemporaryDirectory(prefix="desktop_elsewhere_") as d:
            a = play(r"""
var to = "%s/"; function tried(f) { try { f(); } catch(e) {} }
tried(function { Debug.logLocation = to; Debug.startLogToFile(true); Debug.message("a line"); }); tried(function { Storages.createDirectory(to + "made"); }); tried(function { ["x"].save(to + "a.txt"); });
tried(function { base.saveLayerImage(to + "a.bmp", "bmp24"); }); tried(function { Storages.copyFile(System.exePath + "data.xp3", to + "copy"); }); tried(function { Storages.exportFile(System.exePath + "data.xp3>startup.tjs", to + "export"); });
tried(function { ["x"].save(System.dataPath + "../../../../../a.txt"); }); done();""" % d)
            self.assertEqual(os.listdir(d), [], a["log"][-1500:])

    def test_a_game_that_ends_itself_is_told(self):
        for thread in (0, 1):
            a = play('var n = 0; function tick(t) { if (++n == 20) System.terminate(); } System.addContinuousHandler(tick);', switches={"tickthread": thread}, seconds=8)
            said = [x for x in a["log"].splitlines() if x.startswith("TICK")]
            print("END thread", thread, said, file=sys.stderr)
            self.assertTrue(said and "terminat" in said[0], a["log"][-2000:])

    def test_it_is_quiet_unless_asked(self):
        for on in (0, 1):
            a = play('Debug.message("a line of the script"); done();', switches={"log": on})
            said = [x for x in a["log"].splitlines() if "[debug]" in x]
            print("LOG", on, len(a["log"].splitlines()), "lines,", len(said), "for debugging", file=sys.stderr)
            self.assertEqual(bool(said), bool(on))

    def test_there_is_a_font(self):
        a = play(r"""
var M = new TestLayer(win, base); M.setImageSize(200, 60); M.type = ltAlpha;
function mask(l) { var n = 0; for (var y = 0; y < 60; y++) for (var x = 0; x < 200; x++) n += l.getMaskPixel(x, y) > 128; return n; }
function light(l) { var n = 0; for (var y = 0; y < 60; y++) for (var x = 0; x < 200; x++) n += (l.getMainPixel(x, y) & 255) > 128; return n; }
M.fillRect(0, 0, 200, 60, 0); lines.add("empty " + mask(M)); M.fillRect(0, 0, 100, 60, 0xFFFFFFFF); lines.add("half " + mask(M));
M.fillRect(0, 0, 200, 60, 0); M.font.height = 40; lines.add("face " + M.font.face); lines.add("wide " + M.font.getTextWidth("Ag") + " high " + M.font.getTextHeight("Ag"));
M.drawText(4, 4, "Ag", 0xFFFFFF, 255, true); lines.add("mask " + mask(M)); lines.add("light " + light(M));
M.fillRect(0, 0, 200, 60, 0xFF000000); M.face = dfOpaque; M.drawText(4, 4, "Ag", 0xFFFFFF, 255, true); lines.add("opaque " + light(M));
var S = new TestLayer(win, base); S.setImageSize(50, 60); S.type = ltAlpha; S.fillRect(0, 0, 50, 60, 0xC0FFFFFF); M.face = dfAuto; M.fillRect(0, 0, 200, 60, 0); M.operateRect(0, 0, S, 0, 0, 50, 60); lines.add("operate " + mask(M));
M.fillRect(0, 0, 200, 60, 0); M.colorRect(0, 0, 50, 60, 0xFFFFFF, 200); lines.add("color " + mask(M)); M.fillRect(0, 0, 200, 60, 0x40000000); M.drawText(4, 4, "Ag", 0xFFFFFF, 255, true); lines.add("over " + mask(M));
base.fillRect(0, 0, 200, 60, 0xFF000000); base.font.height = 40; base.drawText(4, 4, "Ag", 0xFFFFFF, 255, true); lines.add("base " + light(base)); done();""", switches={"glcheck": 1})
        print("FONT", a["lines"], *[x[24:] for x in a["log"].splitlines() if "glcheck" in x or "framebuffer fetch" in x][:8], sep="\nFONT ", file=sys.stderr)
        self.assertNotIn("Could not found any font", a["log"])
        got = dict(x.split(" ", 1) for x in a["lines"])
        self.assertGreater(int(got["mask"]), 100)


if __name__ == "__main__":
    unittest.main(verbosity=2)
