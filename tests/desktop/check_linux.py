"""What the Linux package loads, and from where: python3 check_linux.py FOLDER_OF_THE_PACKAGE

Libraries come in two ways: some stand in the header of a program (readelf, ldd), others are opened by name while it runs, which ldd does not show. Both have to be
in the lists here, so that a new one is noticed before a user does. Names in FATAL have to be known to linux/runner/launcher.cc as well."""
import os
import re
import subprocess
import sys

# Without these the app or the engine does not start; the launcher tells about them.
FATAL = {"libgtk-3.so.0", "libEGL.so.1", "libGL.so.1", "libGLESv2.so.2", "libgomp.so.1", "libstdc++.so.6"}
# They come with GTK or with the C library
WITH_THOSE = {"libc.so.6", "libm.so.6", "libdl.so.2", "libpthread.so.0", "ld-linux-x86-64.so.2", "libgcc_s.so.1", "libgdk-3.so.0", "libgdk_pixbuf-2.0.so.0", "libgio-2.0.so.0", "libglib-2.0.so.0",
              "libgobject-2.0.so.0", "libatk-1.0.so.0", "libcairo.so.2", "libcairo-gobject.so.2", "libpango-1.0.so.0", "libpangocairo-1.0.so.0", "libharfbuzz.so.0", "libz.so.1", "libfontconfig.so.1",
              "libepoxy.so.0"}
# Opened by name, and the program goes on without them
OPTIONAL = {
    "libasound.so.2": "sound", "libpulse.so.0": "sound", "libpulse-simple.so.0": "sound", "libpipewire-0.3.so.0": "sound", "libjack.so.0": "sound", "libsndio.so.7": "sound", "libportaudio.so.2": "sound",
    "libudev.so.1": "game pads", "libudev.so.0": "game pads, old name", "libdbus-1.so.3": "game pads, text input",
    "libOpenGL.so.0": "another name of OpenGL", "libGLESv1_CM.so.1": "OpenGL ES 1, not used", "libGLES_CM.so.1": "OpenGL ES 1, not used", "libvulkan.so.1": "another way to draw", "libvulkan.so": "another way to draw",
    "libOpenCL.so.1": "FFmpeg, not used", "libOpenCL.so": "FFmpeg, not used", "libcuda.so.1": "films on NVIDIA", "libnvcuvid.so.1": "films on NVIDIA", "libnvidia-encode.so.1": "FFmpeg, not used",
    "libX11.so.6": "window", "libX11-xcb.so.1": "window", "libxcb.so.1": "window",
}
LAUNCHER = 34   # what the launcher may need: it has to run on an older system to say that it is too old
NEWEST = 38     # of glibc: Ubuntu 24.04. The launcher says so on an older system (kGlibc).


def main(folder):
    files, wrong = {}, []
    for d, _, names in os.walk(folder):
        for n in names:
            p = os.path.join(d, n)
            with open(p, "rb") as f:
                if f.read(4) == b"\x7fELF":
                    f.seek(0)
                    files[os.path.relpath(p, folder)] = f.read()
    own = {os.path.basename(p) for p in files}
    known = FATAL | WITH_THOSE | set(OPTIONAL) | own
    launcher = files.get("flutter_app", b"")
    for name, b in sorted(files.items()):
        header = subprocess.run(["readelf", "-dW", os.path.join(folder, name)], capture_output=True, text=True, check=True).stdout
        needed = re.findall(r"\(NEEDED\).*\[(.+?)\]", header)
        paths = [x for p in re.findall(r"\((?:RUNPATH|RPATH)\).*\[(.*?)\]", header) for x in p.split(":") if x]
        by_name = {x.decode() for x in re.findall(rb"(?<![\w./-])lib[A-Za-z0-9_+.-]+?\.so(?:\.[0-9]+)*(?=\0)", b)} - set(needed) - {os.path.basename(name)}
        glibc = max([int(x) for x in re.findall(rb"GLIBC_2\.(\d+)", b)] or [0])
        print("%s\n  needs     %s\n  by name   %s\n  looks in  %s\n  glibc     2.%d" % (name, " ".join(needed), " ".join(sorted(by_name)) or "-", " ".join(paths) or "-", glibc))
        for x in sorted((set(needed) | by_name) - known):
            if name.endswith("libapp.so") and x not in needed:
                continue        # names in the Dart code, which looks for them by itself
            wrong.append("%s loads %s, which is in no list" % (name, x))
        wrong += ["%s looks in %s, a folder of the computer it was built on" % (name, p) for p in paths if not p.startswith("$ORIGIN")]
        if glibc > (LAUNCHER if name == "flutter_app" else NEWEST):
            wrong.append("%s needs glibc 2.%d" % (name, glibc))
    if not launcher:
        wrong.append("there is no launcher")
    else:
        header = subprocess.run(["readelf", "-dW", os.path.join(folder, "flutter_app")], capture_output=True, text=True, check=True).stdout
        needed = set(re.findall(r"\(NEEDED\).*\[(.+?)\]", header))
        if needed - {"libc.so.6"}:
            wrong.append("the launcher needs more than the C library: %s" % sorted(needed))
        wrong += ["the launcher does not know " + x for x in sorted(FATAL) if x.encode() not in launcher]
    for w in wrong:
        print("WRONG:", w)
    print("DEPENDENCIES", "good" if not wrong else "bad", "- %d programs and libraries" % len(files))
    return 1 if wrong or not files else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
