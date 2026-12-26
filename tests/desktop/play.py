"""Plays a small game made here in the engine (libengine_api.so in KRKR_ENGINE_LIB), with fingers that touch it, frame by frame. What was drawn is only told
as numbers: a sum of the picture and what the script has written down."""
import ctypes
import json
import os
import random
import subprocess
import sys
import tempfile
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from made import archive, write  # noqa: E402

LIB = os.environ.get("KRKR_ENGINE_LIB", "")
W, H = 1280, 720
# A window with one layer that fills it. done() ends the test.
BEFORE = r"""
class TestWindow extends Window { function TestWindow() { super.Window(); } function finalize() { super.finalize(...); } }
class TestLayer extends Layer { function TestLayer(w, p) { super.Layer(w, p); }
  function onMouseDown(x, y, b, s) { global.told(this, "down", x, y); } function onMouseUp(x, y, b, s) { global.told(this, "up", x, y); } }
var lines = [], told = function(l, what, x, y) {}, win = new TestWindow(); win.setInnerSize(1280, 720);
var base = new TestLayer(win, null); base.setImageSize(1280, 720); base.setSizeToImageSize(); base.type = ltOpaque; base.fillRect(0, 0, 1280, 720, 0xFF102030); base.visible = true; win.add(base);
win.visible = true; var began = System.getTickCount(); function now() { return System.getTickCount() - began; }
function done() { lines.save(System.dataPath + "lines.txt"); ["done"].save(System.dataPath + "done.txt"); }
"""


class Desc(ctypes.Structure):
    _fields_ = [("size", ctypes.c_uint32), ("version", ctypes.c_uint32), ("writable", ctypes.c_char_p), ("cache", ctypes.c_char_p), ("user", ctypes.c_void_p), ("r", ctypes.c_uint64 * 4), ("p", ctypes.c_void_p * 4)]


class Event(ctypes.Structure):
    _fields_ = [("size", ctypes.c_uint32), ("type", ctypes.c_uint32), ("time", ctypes.c_uint64), ("x", ctypes.c_double), ("y", ctypes.c_double), ("dx", ctypes.c_double), ("dy", ctypes.c_double), ("pointer", ctypes.c_int32), ("button", ctypes.c_int32),
                ("key", ctypes.c_int32), ("mod", ctypes.c_int32), ("code", ctypes.c_uint32), ("r32", ctypes.c_uint32), ("r64", ctypes.c_uint64 * 2), ("p", ctypes.c_void_p * 2)]


class Frame(ctypes.Structure):
    _fields_ = [("size", ctypes.c_uint32), ("w", ctypes.c_uint32), ("h", ctypes.c_uint32), ("stride", ctypes.c_uint32), ("format", ctypes.c_uint32), ("serial", ctypes.c_uint64), ("r", ctypes.c_uint64 * 4), ("p", ctypes.c_void_p * 4)]


def rough(lib, handle, r, at):
    """What no host should do and one does some day: input of any kind, other sizes, away and back between two frames. False when it is over."""
    strange = (0, 1, -1, 5, 700, 1e4, -1e4, 1e9, -1e9, 1e300, float("inf"), float("nan"))
    whole = (0, 1, -1, 2, 7, 13, 27, 112, 255, 256, 65535, 65536, 2**31 - 1, -2**31)
    for _ in range(r.randrange(12)):
        e = Event(ctypes.sizeof(Event), r.choice((0, 1, 1, 2, 2, 3, 3, 4, 5, 6, 7, 8, 99)), r.getrandbits(63), *(r.choice(strange) if r.random() < 0.3 else r.uniform(0, 1300) for _ in range(4)),
                  r.choice(whole), r.choice(whole), r.choice(whole), r.choice(whole), r.choice((0, 13, 65, 0x3042, 0xD800, 0xFFFF, 0x1F600, 0xFFFFFFFF)))
        lib.engine_send_input(handle, ctypes.byref(e))
    if r.random() < 0.1:
        lib.engine_set_surface_size(handle, r.choice((0, 1, 2, 300, 1280, 4000)), r.choice((0, 1, 2, 300, 720, 3000)))
    if r.random() < 0.05:
        lib.engine_pause(handle)
        lib.engine_tick(handle, 16)
        lib.engine_resume(handle)
    if r.random() < 0.1:
        axes = (ctypes.c_float * 6)(*(r.choice((0, 1, -1, 5, float("nan"), float("inf"))) for _ in range(6)))
        lib.engine_set_gamepad(r.choice(whole), r.getrandbits(32), axes)
        lib.engine_remove_gamepad(r.choice(whole))
    small = ctypes.create_string_buffer(r.choice((1, 2, 40)))
    lib.engine_get_renderer_info(handle, small, len(small))
    lib.engine_drain_startup_logs(handle, small, len(small), ctypes.byref(ctypes.c_uint32()))
    if at < 5:
        return True
    assert lib.engine_destroy(handle) == 0
    assert lib.engine_tick(handle, 16) != 0      # nothing is there any more, and nothing falls over
    lib.engine_destroy(handle)
    print("ROUGH over", flush=True)
    print("ANSWER" + json.dumps({"lines": [], "ticks": 0, "ms": 0, "shown": 0, "sums": [], "cpu": 0}), flush=True)
    sys.stdout.flush()
    os._exit(0)


def child(folder, app, plan):
    if plan.get("disk"):        # no file can be larger than that: what a full disk looks like
        import resource
        import signal
        signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        resource.setrlimit(resource.RLIMIT_FSIZE, (plan["disk"], plan["disk"]))
    lib = ctypes.CDLL(LIB, mode=os.RTLD_NOW)
    lib.engine_get_last_error.restype = ctypes.c_char_p
    out, version, handle = ctypes.create_string_buffer(1 << 20), ctypes.c_uint32(), ctypes.c_void_p()
    lib.engine_get_runtime_api_version(ctypes.byref(version))
    desc = Desc(ctypes.sizeof(Desc), version.value)
    assert lib.engine_create(ctypes.byref(desc), ctypes.byref(handle)) == 0
    assert lib.engine_patches(b"desktop", "\n".join([folder, app, "1", "0"]).encode(), out, ctypes.c_size_t(len(out))) == 0
    game = json.loads(out.value.decode())
    assert lib.engine_mount_patches(out, ctypes.c_size_t(len(out))) == 0, game
    w, h = plan.get("size", [W, H])
    assert lib.engine_set_surface_size(handle, w, h) == 0
    r = lib.engine_open_game(handle, game["open"].encode(), None)
    assert r == 0, lib.engine_get_last_error(handle)
    saves, touches, times, shown, sums = game["data"] + "/savedata/", sorted(plan["touches"]), [], 0, []
    begin = time.monotonic()
    noise = random.Random(plan["noise"]) if "noise" in plan else None
    pixels = None
    while time.monotonic() - begin < plan["seconds"] and not os.path.exists(saves + "done.txt"):
        t = time.monotonic()
        while touches and touches[0][0] <= t - begin:
            _, kind, x, y = touches.pop(0)
            e = Event(ctypes.sizeof(Event), {"down": 1, "move": 2, "up": 3}[kind], int(t * 1e6), x, y, 0, 0, 0, 0)
            assert lib.engine_send_input(handle, ctypes.byref(e)) == 0
        if plan.get("resize") and t - begin >= plan["resize"][0]:
            assert lib.engine_set_surface_size(handle, *plan.pop("resize")[1:]) == 0
        if noise and not rough(lib, handle, noise, t - begin):
            break
        a = time.perf_counter()
        r = lib.engine_tick(handle, 16)
        times.append(time.perf_counter() - a)
        if r:
            print("TICK", r, lib.engine_get_last_error(handle), flush=True)
            break
        flag = ctypes.c_uint32()
        lib.engine_get_frame_rendered_flag(handle, ctypes.byref(flag))
        shown += flag.value
        if flag.value and plan.get("sums"):
            f = Frame(ctypes.sizeof(Frame))
            assert lib.engine_get_frame_desc(handle, ctypes.byref(f)) == 0
            if pixels is None or len(pixels) != f.stride * f.h:
                pixels = ctypes.create_string_buffer(f.stride * f.h)
            assert lib.engine_read_frame_rgba(handle, pixels, ctypes.c_size_t(len(pixels))) == 0
            sums.append(zlib.crc32(pixels))
        time.sleep(max(0, 1 / 60 - (time.monotonic() - t)))
    lines = []
    if os.path.exists(saves + "lines.txt"):
        with open(saves + "lines.txt", "rb") as f:
            b = f.read()
        lines = b.decode("utf-16" if b[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig").replace("\r", "").splitlines()
    print("ANSWER" + json.dumps({"lines": lines, "ticks": len(times), "ms": 1000 * sum(times[10:]) / max(1, len(times) - 10), "shown": shown, "sums": sums, "cpu": time.process_time()}), flush=True)
    os._exit(0)


def play(script, files=None, touches=(), seconds=20, switches=None, beside=None, under=(), keep=(), **plan):
    """touches: (second, "down"|"move"|"up", x, y). switches: {name: value} of PerfSwitch.h. under: a program to run it under."""
    with tempfile.TemporaryDirectory(prefix="desktop_play_") as d:
        write(d + "/game/data.xp3", archive({"startup.tjs": (BEFORE + script).encode(), **(files or {})}))
        for n, b in (beside or {}).items():
            write(d + "/game/" + n, b)
        env = {**os.environ, "HOME": d, "XDG_DATA_HOME": d + "/share", **{"KRKR2_" + k: str(v) for k, v in {"log": 1, **(switches or {})}.items()}}
        if os.environ.get("KRKR_ASAN"):
            env.update(LD_PRELOAD=os.environ["KRKR_ASAN"], ASAN_OPTIONS="detect_leaks=0:detect_odr_violation=0:handle_segv=2:handle_abort=2")
        r = subprocess.run([*under, sys.executable, os.path.abspath(__file__), d + "/game", d + "/app", json.dumps({"touches": list(touches), "seconds": seconds, **plan})],
                           capture_output=True, text=True, errors="replace", timeout=seconds + 60, env=env, cwd=d)
        line = [x for x in r.stdout.splitlines() if x.startswith("ANSWER")]
        if not line:
            said = r.stdout.splitlines()
            at = next((i for i, x in enumerate(said) if "FATAL SIGNAL" in x), len(said))      # what came before, and the innermost calls
            raise AssertionError("exit %s\n%s\n%s" % (r.returncode, "\n".join(x[:300] for x in [x for x in said if any(k in x for k in ("EGL", "egl", "GL_", "graphics", "ANGLE"))][:16] + said[max(0, at - 6):at + 12]), r.stderr[-1500:]))
        a = json.loads(line[0][6:])
        a["log"] = r.stdout
        a["err"] = r.stderr
        a["kept"] = {}          # keep: files that the game has saved
        for folder, _, names in os.walk(d + "/app"):
            for n in names:
                if n in keep:
                    with open(os.path.join(folder, n), "rb") as f:
                        a["kept"][n] = f.read()
        return a


if __name__ == "__main__":
    child(sys.argv[1], sys.argv[2], json.loads(sys.argv[3]))
