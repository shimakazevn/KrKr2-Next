"""Starts the packaged desktop app, as a user does, and lets it play small games that are made here.

    smoke.py APP OUT          APP: the folder of the Linux package, or KrKr2 Next.app

The app itself does the driving (apps/flutter_app/lib/smoke/desktop_smoke.dart): it gets the game on its standard input and tells what happened on its standard
output, so nothing here needs a right that the sandbox of macOS does not give. OUT gets the log of every start, what the window showed as a PNG, and
report.json. It proves that the package starts, draws and saves on this computer. It proves nothing about the real game, sound, pads or speed."""
import base64
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from made import archive, data_file  # noqa: E402

MAC = sys.platform == "darwin"
MARK = "KRKR2-SMOKE "
COLOURS = {"left top": 0xC83020, "right top": 0x20A040, "left bottom": 0x3050D0, "right bottom": 0xE0C030}
NAMES = ["all.txt", "vn_4k.txt", "append_vn.txt", "append_4k.txt", "4k_base.txt", "append_base.txt"]
SCRIPT = r"""
class W extends Window { function W() { super.Window(); } function finalize() { super.finalize(...); } }
var win = new W(); win.setInnerSize(1280, 720); var base = new Layer(win, null); base.setImageSize(1280, 720); base.setSizeToImageSize(); base.type = ltOpaque;
base.fillRect(0, 0, 640, 360, 0xFFC83020); base.fillRect(640, 0, 640, 360, 0xFF20A040); base.fillRect(0, 360, 640, 360, 0xFF3050D0); base.fillRect(640, 360, 640, 360, 0xFFE0C030);
base.visible = true; win.add(base); win.visible = true; win.caption = "SMOKE TITLE";
var out = [], names = %s, n = 0;
function first(name) { try { var a = []; a.load(name); return a[0]; } catch(e) { return "none"; } }
function writes(name) { try { ["x"].save(name); return "written"; } catch(e) { return "refused"; } }
Storages.addAutoPath(System.exePath + "patch_append1.xp3>");
for (var i = 0; i < names.count; i++) out.add(names[i] + "=" + first(names[i]));
try { out.add("hook=" + Scripts.evalStorage("hook.tjs")); } catch(e) { out.add("hook=none"); }
out.add("w_game=" + writes(System.exePath + "evil.txt")); out.add("w_over=" + writes(System.exePath + "readme.txt")); out.add("w_save=" + writes(System.dataPath + "saved.txt"));
out.add("save=" + first(System.dataPath + "saved.txt")); out.add("title=" + win.caption);
function tick(t) { if (++n < 20) return; System.removeContinuousHandler(tick); out.save(System.dataPath + "result.txt"); }
System.addContinuousHandler(tick);
"""
BAD = re.compile(r"error while loading shared libraries|Couldn't open lib|cannot open shared object|undefined symbol|symbol lookup error|dyld\[|Library not loaded|Symbol not found|FATAL SIGNAL|Segmentation fault|core dumped")


def game(source):
    one = lambda who, *names: {"lists/" + n: who.encode() for n in names}  # noqa: E731
    hook = lambda who: {"system/hook.tjs": b'"%s"' % who.encode()}  # noqa: E731
    data = archive({"startup.tjs": (SCRIPT % json.dumps(NAMES)).encode(), **one("base", "all.txt", "4k_base.txt", "append_base.txt"), **hook("base")})
    append = archive(one("append", "all.txt", "append_vn.txt", "append_4k.txt", "append_base.txt"))
    files = {"readme.txt": b"of the game", "patch_emote4k.xp3": archive({**one("4k", "all.txt", "vn_4k.txt", "append_4k.txt", "4k_base.txt"), **hook("4k")}),
             "patch3.xp3": archive({**one("vn", "all.txt", "vn_4k.txt", "append_vn.txt"), **hook("vn")}), "patch.xp3": archive({**one("xp3", "all.txt"), **hook("xp3")})}
    if source == "file":
        return {**files, "Game.dat": data_file({"data.xp3": data, "patch_append1.xp3": append})}
    return {**files, "data.xp3": data, "patch_append1.xp3": append, "savedata/Old.bmp": b"of Windows"}


BELOW = {"vn_4k.txt": "vn", "append_vn.txt": "vn", "append_4k.txt": "4k", "4k_base.txt": "4k", "append_base.txt": "append", "w_game": "refused", "w_over": "refused", "w_save": "written", "save": "x",
         "title": "SMOKE TITLE"}
STARTS = {
    "main_screen": dict(plan=dict(hold=5)),
    "windows_folder": dict(plan=dict(open=".", consent="yes"), source="folder", want={"all.txt": "xp3", "hook": "xp3", **BELOW}),
    "windows_folder_patch_refused": dict(plan=dict(open=".", consent="no"), source="folder", want={"all.txt": "vn", "hook": "vn", **BELOW}),
    "data_file": dict(plan=dict(open="Game.dat", consent="yes"), source="file", want={"all.txt": "xp3", "hook": "xp3", **BELOW}),
    "xp3_file": dict(plan=dict(open="data.xp3", consent="yes"), source="folder", want={"all.txt": "xp3", "hook": "xp3", **BELOW}),
    "not_a_game": dict(plan=dict(open=".", fails=True), source="nothing"),
}


class Watch(threading.Thread):
    """While the app runs: its windows as the system sees them, and on Linux every library it has loaded"""

    def __init__(self, process, tool):
        super().__init__(daemon=True)
        self.process, self.tool, self.windows, self.libraries = process, tool, set(), set()

    def run(self):
        while self.process.poll() is None:
            try:
                if MAC:
                    self.windows |= set(subprocess.run([self.tool, str(self.process.pid)], capture_output=True, text=True, timeout=10).stdout.split("\n")) if self.tool else set()
                else:
                    with open("/proc/%d/maps" % self.process.pid) as f:
                        self.libraries |= {x.split(None, 5)[5].strip() for x in f if ".so" in x}
                    if shutil.which("xwininfo"):
                        said = subprocess.run(["xwininfo", "-root", "-tree"], capture_output=True, text=True, timeout=10).stdout
                        self.windows |= {re.sub(r"\s+", " ", x.strip()) for x in said.splitlines() if "flutter_app" in x}
            except (OSError, IndexError, subprocess.SubprocessError):
                pass
            time.sleep(0.5)


def below(folder):
    return {os.path.relpath(os.path.join(d, n), folder) for d, _, files in os.walk(folder) for n in files}


def start(app, out, name, how, tool):
    wrong, home = [], tempfile.mkdtemp(prefix="smoke_home_")
    temp = os.path.join(home, "temp")
    os.makedirs(temp)
    files = {"nothing.txt": b"no game"} if how.get("source") == "nothing" else game(how["source"]) if "source" in how else {}
    plan = {"seconds": 70, "keep": not MAC, "colours": COLOURS, "files": {k: base64.b64encode(b).decode() for k, b in files.items()}, **how["plan"]}
    given = os.path.join(home, "plan.json")
    with open(given, "w") as f:
        json.dump(plan, f)
    # Nothing of the environment of this test but what a login gives, so no DYLD_LIBRARY_PATH and no LD_LIBRARY_PATH either
    env = {k: os.environ[k] for k in ("PATH", "USER", "LOGNAME", "LANG", "DISPLAY", "XAUTHORITY", "TMPDIR" if MAC else "", "HOME" if MAC else "", "__CF_USER_TEXT_ENCODING") if k in os.environ}
    env["KRKR2_DESKTOP_SMOKE"] = "1"
    if not MAC:
        env.update(HOME=home, TMPDIR=temp, XDG_DATA_HOME=home + "/share", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config")
    program = os.path.join(app, "Contents/MacOS/KrKr2 Next") if MAC else os.path.join(app, "flutter_app")
    before, package = set(os.listdir("/tmp")), below(app)
    began = time.monotonic()
    with open(given) as plan_file, open(os.path.join(out, name + ".log"), "w+", encoding="utf-8", errors="replace") as log:
        process = subprocess.Popen([program], stdin=plan_file, stdout=log, stderr=subprocess.STDOUT, env=env, cwd="/")
        watch = Watch(process, tool)
        watch.start()
        try:
            code = process.wait(timeout=100)
        except subprocess.TimeoutExpired:
            process.kill()
            code = "killed after 100 s"
            process.wait()
        watch.join(15)
        took = time.monotonic() - began
        log.seek(0)
        said = log.read()
    steps = {}
    for line in said.splitlines():
        if MARK in line:
            try:
                s = json.loads(line.split(MARK, 1)[1])
            except ValueError:
                wrong.append("a line that cannot be read: " + line[:200])
                continue
            steps.setdefault(s["step"], s)
    # The log without the pictures, which go into files
    with open(os.path.join(out, name + ".log"), "w", encoding="utf-8") as log:
        log.write(re.sub(r'"png":"[^"]*"', '"png":"..."', said))
    for s in steps.values():
        png = (s.get("picture") or {}).pop("png", None)
        if png:
            with open(os.path.join(out, "%s_%s.png" % (name, s["step"].replace(" ", "_"))), "wb") as f:
                f.write(base64.b64decode(png))

    def must(ok, what):
        if not ok:
            wrong.append(what)

    must(code == 0, "exit status %s" % code)
    for line in sorted({m.group(0) for m in BAD.finditer(said)}):
        wrong.append("in the log: " + line)
    must("error" not in steps, "an error of Flutter: %s" % steps.get("error"))
    must("failed" not in steps, "it gave up: %s" % {k: v for k, v in steps.get("failed", {}).items() if k != "log"})
    must(steps.get("end", {}).get("good") is True, "no good end")
    must("first frame" in steps, "no first frame")
    screen = steps.get("main screen", {})
    must(screen.get("title") == "KrKr2 Next" and "KrKr2 Next" in screen.get("texts", []), "no title on the main screen")
    must(screen.get("engine") is True, "the engine is not in the package")
    must(screen.get("picture", {}).get("different colours", 0) > 10, "the main screen is empty")
    if name == "main_screen" and (tool or not MAC):
        must(any(re.search(r"\b\d{3,4}x\d{3,4}", w) for w in watch.windows), "the system shows no window of it")
    if "want" in how:
        must(steps.get("game written", {}).get("read only") is True, "the folder of the game could be written to")
        asked = steps.get("asked", {})
        must(any("patch.xp3" in (t or "") for t in asked.get("texts", [])) and asked.get("mounted before") is False, "it did not ask before it used patch.xp3")
        b = base64.b64decode(steps.get("result", {}).get("bytes", ""))
        text = b.decode("utf-16" if b[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig")
        got = dict(x.split("=", 1) for x in text.replace("\r", "").splitlines() if "=" in x)
        must(got == how["want"], "the game saw %s and not %s" % (got, how["want"]))
        played = steps.get("played", {})
        seen = {k: (played.get(k) or {}).get("colours", {}) for k in ("picture", "frame")}
        right = {k: all(c.get(n, [0])[0] > 0.12 for n in COLOURS) and c["left top"][1] < c["right top"][1] and c["left top"][2] < c["left bottom"][2] for k, c in seen.items()}
        # On a Mac the picture stays in the memory of the graphics card, where the engine cannot read it back; there the window has to show it.
        must(right["picture"], "the window does not show the picture of the game: %s" % seen["picture"])
        must(right["frame"] or MAC, "the engine did not draw the picture of the game: %s" % seen["frame"])
        after = steps.get("after the game", {})
        must(after.get("game unchanged") is True, "the folder of the game has changed")
        must(any(x.endswith("/savedata/result.txt") for x in after.get("written", [])), "nothing was saved in the folder of the app: %s" % after.get("written"))
    if name == "not_a_game":
        must("told that it cannot start" in steps, "it did not tell that there is no game")
    must(below(app) == package, "it wrote into its own package: %s" % sorted(below(app) - package)[:5])
    if not MAC:
        stray = sorted(x for x in below(home) if x != "plan.json" and x.split("/")[0] not in ("share", "cache", "config"))
        must(not stray, "files where they do not belong: %s" % stray[:10])
        new = sorted(x for x in set(os.listdir("/tmp")) - before if "krkr" in x.lower() or "maitetsu" in x.lower())
        must(not new, "files in /tmp: %s" % new)
        shutil.rmtree(home, True)
    print("%-32s %s in %.1f s" % (name, "ok" if not wrong else "WRONG", took), flush=True)
    for w in wrong:
        print("    " + w[:1500], flush=True)
    for x in steps.get("failed", {}).get("log", [])[-12:]:
        print("      | " + x[:300], flush=True)
    return {"good": not wrong, "wrong": wrong, "exit status": code, "seconds": round(took, 1), "steps": {k: v for k, v in steps.items()}, "windows": sorted(w for w in watch.windows if w),
            "libraries": sorted(watch.libraries)}


def main():
    app, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    os.makedirs(out, exist_ok=True)
    tool = None
    if MAC and shutil.which("swiftc"):
        tool = os.path.join(tempfile.mkdtemp(), "windows")
        if subprocess.run(["swiftc", "-o", tool, os.path.join(os.path.dirname(os.path.abspath(__file__)), "windows.swift")]).returncode:
            tool = None
    report = {name: start(app, out, name, how, tool) for name, how in STARTS.items()}
    with open(os.path.join(out, "report.json"), "w", encoding="utf-8") as f:
        json.dump(report, f, indent=1, ensure_ascii=False)
    print("renderer:", report["windows_folder"]["steps"].get("played", {}).get("renderer"), "surface:", report["windows_folder"]["steps"].get("played", {}).get("surface"))
    print("window:", report["main_screen"]["windows"])
    bad = [n for n, r in report.items() if not r["good"]]
    print("SMOKE", "good" if not bad else "FAILED: " + ", ".join(bad))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
