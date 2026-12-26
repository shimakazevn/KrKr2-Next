"""The licences of everything that is linked into a build, in one file: notices.py FOLDER OUT

FOLDER: vcpkg_installed/<triplet>/share (each library has a folder with its text in "copyright"), or licenses of the portlibs of devkitPro. What lies in this
repository itself (cpp, platforms) is added. docs/RELEASE_CHECKLIST.md says what else a release needs."""
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def text(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read().strip()


def libraries(folder):
    for name in sorted(os.listdir(folder)):
        d = os.path.join(folder, name)
        if not os.path.isdir(d):
            continue
        files = [os.path.join(d, "copyright")] if os.path.isfile(os.path.join(d, "copyright")) else sorted(os.path.join(a, n) for a, _, b in os.walk(d) for n in b if re.match(r"(?i)(licen[cs]e|copying|copyright|notice)", n))
        spec, version = os.path.join(d, "vcpkg.spdx.json"), ""
        if os.path.isfile(spec):
            version = next((p.get("versionInfo", "") for p in json.loads(text(spec)).get("packages", []) if p.get("name") == name), "")
        if files:
            yield name + (" " + version if version else ""), "\n\n".join(text(f) for f in files)


def ours():
    names = subprocess.run(["git", "-c", "safe.directory=*", "ls-files", "cpp", "platforms"], cwd=ROOT, capture_output=True, text=True, check=True).stdout.splitlines()
    for n in names:
        if re.match(r"(?i)(licen[cs]e|copying|copyright)[^/]*$", os.path.basename(n)):
            yield n, text(os.path.join(ROOT, n))


def main(folder, out):
    found = [*libraries(folder), *ours()]
    if len(found) < 5:
        sys.exit("only %d licences below %s" % (len(found), folder))
    line = "=" * 100
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("KrKr2 Next is free software under the GNU General Public License, version 3 or later; see LICENSE.\nIt contains the work of others, with these licences:\n\n")
        f.write("\n".join("  " + n for n, _ in found) + "\n")
        for n, t in found:
            f.write("\n%s\n%s\n%s\n\n%s\n" % (line, n, line, t))
    print("%d licences in %s, %d bytes" % (len(found), out, os.path.getsize(out)))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
