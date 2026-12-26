"""What the Mac app loads, and from where: python3 check_macos.py "KrKr2 Next.app"

Looks at every program and library in it with otool: each one it needs has to be in the app or in macOS itself, never in Homebrew or in a folder of the computer it
was built on; it has to be for Apple Silicon; and it must not need a newer macOS than the app says it runs on.

python3 check_macos.py --settle "KrKr2 Next.app" takes out the folders outside the app in which its programs and libraries would look (before it is signed).

python3 check_macos.py --linked build.ninja tells the same before anything is compiled: whether the engine would be linked to a library of Homebrew."""
import ctypes
import os
import plistlib
import re
import subprocess
import sys

MAGIC = {b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"}
SYSTEM = ("/usr/lib/", "/System/Library/")
# Opened by name while it runs, and it goes on without them
OPTIONAL = {"libvulkan.dylib", "libvulkan.1.dylib", "libMoltenVK.dylib", "libEGL.dylib", "libGLESv2.dylib", "libGLESv1_CM.dylib", "libGL.dylib", "libpulse.0.dylib", "libpulse-simple.0.dylib", "libjack.0.dylib",
            "libjack.dylib", "libportaudio.2.dylib", "libudev.0.dylib", "libdbus-1.3.dylib"}


def commands(text):
    """What otool -l says of one file: its own name, what it needs, where it looks, for which macOS it is"""
    out = {"id": None, "needs": [], "rpaths": [], "oldest": None}
    for part in re.split(r"^Load command \d+$", text, flags=re.M)[1:]:
        field = dict(re.findall(r"^\s*(\w+) (.+?)(?: \(offset \d+\))?$", part, re.M))
        cmd = field.get("cmd", "")
        if cmd == "LC_ID_DYLIB":
            out["id"] = field["name"]
        elif cmd in ("LC_LOAD_DYLIB", "LC_REEXPORT_DYLIB", "LC_LOAD_UPWARD_DYLIB", "LC_LAZY_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB"):
            out["needs"].append((field["name"], cmd == "LC_LOAD_WEAK_DYLIB"))
        elif cmd == "LC_RPATH":
            out["rpaths"].append(field["path"])
        elif cmd == "LC_BUILD_VERSION":
            out["oldest"] = field["minos"]
        elif cmd == "LC_VERSION_MIN_MACOSX":
            out["oldest"] = field["version"]
    return out


def place(name, here, main, rpaths, exists):
    """Where a library is found, None when nowhere. here and main are folders."""
    def full(p):
        return os.path.normpath(p.replace("@loader_path", here).replace("@executable_path", main))
    if name.startswith("@rpath/"):
        return next((p for p in (full(r + name[6:]) for r in rpaths) if exists(p)), None)
    if name.startswith("@"):
        return full(name) if exists(full(name)) else None
    return name if name.startswith(SYSTEM) or exists(name) else None        # those of macOS are in its cache, not on the disk


def there(path, cache=None):
    """Whether dyld finds a library there. Those of macOS are no files, only dyld itself knows of them: looking at the disk alone, a search in /usr/lib/swift would seem
    to fail and to end in the next folder, which can be that of Xcode. For places outside macOS only the disk counts."""
    if os.path.exists(path):
        return True
    if not path.startswith(SYSTEM):
        return False
    if cache is None:
        cache = ctypes.CDLL(None)._dyld_shared_cache_contains_path
        cache.restype, cache.argtypes = ctypes.c_bool, [ctypes.c_char_p]
    return bool(cache(path.encode()))


def settle(c, bundled):
    """What to change in one file, as arguments of install_name_tool, one change at a time; none when nothing is left. c: commands(), bundled: names of the libraries in the app.
    FlutterMacOS comes with /usr/local/lib and Xcode writes down its own folder. On another Mac there is nothing, or something else that would be loaded."""
    outside = [r for r in c["rpaths"] if not r.startswith("@") and not (r + "/").startswith("/usr/lib/swift/")]
    if not outside:
        return None
    # Swift itself is in macOS, from 12 on with what is needed to wait for things; whoever looks for it has to look there
    swift = any(n.startswith("@rpath/libswift") and os.path.basename(n) not in bundled for n, _ in c["needs"])
    if swift and "/usr/lib/swift" not in c["rpaths"]:
        return ["-rpath", outside[0], "/usr/lib/swift"]
    return ["-delete_rpath", outside[0]]


def version(text):
    return tuple(int(x) for x in (text.split(".") + ["0", "0"])[:2])


def judge(app, files, archs, oldest, exists):
    """files: {path: commands()}. The list of what is wrong."""
    wrong, main = [], os.path.join(app, "Contents/MacOS")
    own = [c for p, c in files.items() if os.path.dirname(p) == main]
    shared = [r.replace("@loader_path", main) for c in own for r in c["rpaths"]]
    for path, c in sorted(files.items()):
        name = os.path.relpath(path, app).replace(os.sep, "/")
        for need, weak in c["needs"]:
            at = place(need, os.path.dirname(path), main, c["rpaths"] + shared, exists)
            if at is None:
                if not weak:
                    wrong.append("%s needs %s, which is not there" % (name, need))
            elif not at.replace(os.sep, "/").startswith(SYSTEM) and not at.startswith(app + os.sep):
                wrong.append("%s takes %s from outside the app: %s" % (name, need, at))
        for r in c["rpaths"]:
            if not r.startswith(("@", "/usr/lib/swift")):
                wrong.append("%s looks in %s, a folder of the computer it was built on" % (name, r))
        if c["id"] and not c["id"].startswith(("@",) + SYSTEM):
            wrong.append("%s calls itself %s" % (name, c["id"]))
        if "arm64" not in archs.get(path, ""):
            wrong.append("%s is not for Apple Silicon: %s" % (name, archs.get(path)))
        if c["oldest"] is None or version(c["oldest"]) > version(oldest):
            wrong.append("%s needs macOS %s, and the app says that it runs on %s" % (name, c["oldest"], oldest))
    return wrong


def unknown(files):
    """Names in the engine that it may open while it runs. A name proves nothing, so this is only told; that the engine opens and draws is tried in smoke.py."""
    inside = {os.path.basename(p) for p in files}
    return sorted({x for p, c in files.items() if p.endswith("libengine_api.dylib") for x in c.get("by name", []) if x not in inside and x not in OPTIONAL})


def linked(ninja):
    """Libraries of Homebrew, MacPorts or /usr/local in the link lines of a build.ninja: what the engine would need on every Mac"""
    lines = re.sub(r"\$\n\s*", "", ninja).splitlines()
    return sorted({x for line in lines if re.match(r"\s*(LINK_LIBRARIES|LINK_FLAGS|LINK_PATH) =", line) for x in re.findall(r"(?:-L)?(?:/opt/homebrew|/opt/local|/usr/local)/[^\s\"']*", line)
                   if x.startswith("-L") or x.endswith(".dylib")})


def run(*args):
    return subprocess.run(args, capture_output=True, text=True, check=True).stdout


def binaries(app):
    for d, _, names in os.walk(app):
        for n in names:
            p = os.path.join(d, n)
            if not os.path.islink(p):
                with open(p, "rb") as f:
                    if f.read(4) in MAGIC:
                        yield p


def settle_app(app):
    files = list(binaries(app))
    names = {os.path.basename(p) for p in files}
    for p in files:
        for _ in range(20):
            change = settle(commands(run("otool", "-arch", "arm64", "-l", p)), names)
            if not change:
                break
            print("%s: %s" % (os.path.relpath(p, app), " ".join(change)))
            run("install_name_tool", *change, p)
        else:
            raise SystemExit("%s still looks outside the app" % p)


def main(app):
    app = os.path.realpath(app)
    with open(os.path.join(app, "Contents/Info.plist"), "rb") as f:
        info = plistlib.load(f)
    files, archs = {}, {}
    for d, _, names in os.walk(app):
        for n in names:
            p = os.path.join(d, n)
            if os.path.islink(p):
                continue
            with open(p, "rb") as f:
                b = f.read()
            if b[:4] not in MAGIC:
                continue
            archs[p] = run("lipo", "-archs", p).strip()
            c = files[p] = commands(run("otool", "-arch", "arm64", "-l", p) if "arm64" in archs[p] else "")
            c["by name"] = sorted({os.path.basename(x.decode()) for x in re.findall(rb"(?<=\0)(?:@[\w]+/)?lib[A-Za-z0-9_+.-]+?\.dylib(?=\0)", b)} - {os.path.basename(x) for x, _ in c["needs"]} - {os.path.basename(c["id"] or "")})
            print("%s\n  for       %s, macOS %s or newer\n  is        %s\n  needs     %s\n  by name   %s\n  looks in  %s" % (os.path.relpath(p, app), archs[p], c["oldest"], c["id"],
                  "\n            ".join(x + (" (weak)" if w else "") for x, w in c["needs"]), " ".join(c["by name"]) or "-", " ".join(c["rpaths"]) or "-"))
    wrong = judge(app, files, archs, info["LSMinimumSystemVersion"], there)
    if not any(os.path.basename(p) == "libengine_api.dylib" for p in files):
        wrong.append("the engine is not in the app")
    for x in unknown(files):
        print("NOTE: the engine has the name %s, which is in no list" % x)
    for w in wrong:
        print("WRONG:", w)
    print("DEPENDENCIES", "good" if not wrong else "bad", "- %d programs and libraries, the app is for macOS %s or newer" % (len(files), info["LSMinimumSystemVersion"]))
    return 1 if wrong or not files else 0


if __name__ == "__main__":
    if sys.argv[1] == "--linked":
        with open(sys.argv[2], encoding="utf-8") as f:
            found = linked(f.read())
        for x in found:
            print("WRONG: the engine would be linked to %s" % x)
        sys.exit(1 if found else 0)
    if sys.argv[1] == "--settle":
        sys.exit(settle_app(sys.argv[2]))
    sys.exit(main(sys.argv[1]))
