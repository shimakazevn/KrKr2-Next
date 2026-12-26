"""Whether every plugin of the sources is in a finished program or library: check_plugins.py FILE. They register themselves before main() and nothing refers
to them, so a linker leaves them out without a word, and the game then finds functions missing. The names stand in the file as UTF-16."""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
NOT_BUILT = {"json.dll", "krkrsteam.dll", "steam_api.dll", "DrawDeviceForSteam.dll",  # left out on purpose, bridge/engine_api/CMakeLists.txt
             "krkrlive2d.dll"}  # only with ENABLE_CUBISM, on no platform now


def names():
    out = set()
    for folder, _, files in os.walk(os.path.join(HERE, "..", "cpp", "plugins")):
        for f in files:
            if f.endswith(".cpp"):
                with open(os.path.join(folder, f), encoding="utf-8", errors="ignore") as s:
                    out.update(re.findall(r'NCB_MODULE_NAME\s+TJS_W\("([^"]+)"\)', s.read()))
    return sorted(out - NOT_BUILT)


if __name__ == "__main__":
    with open(sys.argv[1], "rb") as f:
        data = f.read()
    want = names()
    missing = [n for n in want if n.encode("utf-16-le") not in data]
    print("%d of %d plugins are in %s" % (len(want) - len(missing), len(want), os.path.basename(sys.argv[1])), "missing: " + ", ".join(missing) if missing else "")
    sys.exit(bool(missing) or not want)
