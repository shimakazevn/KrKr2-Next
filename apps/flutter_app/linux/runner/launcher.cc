// What the user starts. It needs nothing but the C library, looks whether everything is there that the app loads, and says in plain words what to install.
// Without it the dynamic loader or libepoxy (which GTK draws with) end the app with a line that only a terminal shows.
//   flutter_app --check-libraries     says what is there and what is missing, and starts nothing
//
// The libraries of the graphics card are not in the package on purpose: they belong to the kernel and the card of the computer (Mesa, NVIDIA), and a copy of
// the part that chooses between them would hide the one of the system. tests/desktop/check_linux.py has the list of everything that is loaded.
#include <dlfcn.h>
#include <gnu/libc-version.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <initializer_list>

namespace {

struct Library {
  const char* file;
  const char* what;
  const char* debian;
  const char* fedora;
  const char* arch;
};

const Library kNeeded[] = {
    {"libgtk-3.so.0", "the window (GTK 3)", "libgtk-3-0", "gtk3", "gtk3"},
    {"libEGL.so.1", "graphics (EGL)", "libegl1 libgl1-mesa-dri", "libglvnd-egl mesa-libEGL mesa-dri-drivers", "libglvnd mesa"},
    {"libGL.so.1", "graphics (OpenGL)", "libgl1", "libglvnd-glx", "libglvnd"},
    {"libGLESv2.so.2", "graphics (OpenGL ES)", "libgles2", "libglvnd-gles", "libglvnd"},
    {"libgomp.so.1", "the engine (OpenMP)", "libgomp1", "libgomp", "gcc-libs"},
    {"libstdc++.so.6", "the engine (C++)", "libstdc++6", "libstdc++", "gcc-libs"},
};

const Library kUseful[] = {
    {"libpulse.so.0", "sound (PulseAudio or PipeWire)", "libpulse0", "pulseaudio-libs", "libpulse"},
    {"libasound.so.2", "sound (ALSA)", "libasound2t64", "alsa-lib", "alsa-lib"},
    {"libudev.so.1", "game pads", "libudev1", "systemd-libs", "systemd-libs"},
    {"libdbus-1.so.3", "game pads and text input", "libdbus-1-3", "dbus-libs", "dbus"},
};

constexpr int kGlibc = 38;  // 2.38: Ubuntu 24.04, Debian 13, Fedora 39

struct Text {
  char s[4096];
  size_t n;
  void add(const char* t) {
    const size_t l = strlen(t);
    if (n + l + 1 >= sizeof(s)) return;
    memcpy(s + n, t, l + 1);
    n += l;
  }
};

bool is_there(const char* file) {
  void* library = dlopen(file, RTLD_LAZY | RTLD_LOCAL);
  if (library == nullptr) return false;
  dlclose(library);
  return true;
}

// Does |file| open, with everything it needs? In a process of its own: the engine starts things when it is loaded.
bool opens(const char* file) {
  fflush(nullptr);
  const pid_t child = fork();
  if (child < 0) return true;
  if (child == 0) {
    if (dlopen(file, RTLD_LAZY | RTLD_LOCAL) != nullptr) _exit(0);
    fprintf(stderr, "%s\n", dlerror());
    fflush(stderr);
    _exit(1);
  }
  int status = 0;
  waitpid(child, &status, 0);
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// On the terminal, and in a window when it was started from the desktop
void tell(const char* text) {
  fprintf(stderr, "%s", text);
  fflush(stderr);
  if (isatty(STDERR_FILENO) || (getenv("DISPLAY") == nullptr && getenv("WAYLAND_DISPLAY") == nullptr)) return;
  const pid_t child = fork();
  if (child != 0) {
    if (child > 0) waitpid(child, nullptr, 0);
    return;
  }
  char zenity[4200];
  snprintf(zenity, sizeof(zenity), "--text=%s", text);
  execlp("zenity", "zenity", "--error", "--no-markup", "--title=KrKr2 Next", zenity, static_cast<char*>(nullptr));
  execlp("kdialog", "kdialog", "--title", "KrKr2 Next", "--error", text, static_cast<char*>(nullptr));
  execlp("xmessage", "xmessage", "-center", text, static_cast<char*>(nullptr));
  execlp("notify-send", "notify-send", "KrKr2 Next", text, static_cast<char*>(nullptr));
  _exit(127);
}

}  // namespace

int main(int argc, char** argv) {
  const bool check = argc > 1 && strcmp(argv[1], "--check-libraries") == 0;
  static Text missing, debian, fedora, arch, all;

  int major = 0, minor = 0;
  // By hand: compiled on a new system, sscanf and strtol are functions that an old one does not have, and this has to run there. check_linux.py looks at it.
  const char* c = gnu_get_libc_version();
  for (; *c >= '0' && *c <= '9'; ++c) major = major * 10 + (*c - '0');
  if (*c == '.') ++c;
  for (; *c >= '0' && *c <= '9'; ++c) minor = minor * 10 + (*c - '0');
  if (major == 2 && minor < kGlibc) {
    char line[256];
    snprintf(line, sizeof(line), "KrKr2 Next cannot start: this system has version 2.%d of the C library (glibc), and 2.%d or newer is needed.\n", minor, kGlibc);
    all.add(line);
    all.add("That comes with Ubuntu 24.04, Debian 13, Fedora 39 or newer. It cannot be installed by itself.\n");
    tell(all.s);
    return 3;
  }

  for (const Library& l : kNeeded) {
    const bool there = is_there(l.file);
    if (check) printf("%s %s: %s\n", there ? "there  " : "MISSING", l.file, l.what);
    if (there) continue;
    missing.add("  ");
    missing.add(l.file);
    missing.add("  for ");
    missing.add(l.what);
    missing.add("\n");
    const char* names[] = {l.debian, l.fedora, l.arch};
    Text* lines[] = {&debian, &fedora, &arch};
    for (int i = 0; i < 3; ++i) {
      lines[i]->add(" ");
      lines[i]->add(names[i]);
    }
  }
  if (missing.n != 0) {
    all.add("KrKr2 Next cannot start, because these libraries of the system are missing:\n");
    all.add(missing.s);
    all.add("Install them, then start it again.\nUbuntu, Debian:\n  sudo apt install");
    all.add(debian.s);
    all.add("\nFedora:\n  sudo dnf install");
    all.add(fedora.s);
    all.add("\nArch:\n  sudo pacman -S --needed");
    all.add(arch.s);
    all.add("\n");
    tell(all.s);
    return 3;
  }

  static char real[4096];
  const ssize_t length = readlink("/proc/self/exe", real, sizeof(real) - 64);
  char* end = length > 0 ? strrchr(real, '/') : nullptr;
  if (end == nullptr) {
    fprintf(stderr, "KrKr2 Next cannot find its own folder\n");
    return 3;
  }

  if (check) {
    for (const Library& l : kUseful) printf("%s %s: %s\n", is_there(l.file) ? "there  " : "missing (not needed to start)", l.file, l.what);
    bool good = true;
    for (const char* file : {"/lib/libflutter_linux_gtk.so", "/lib/libengine_api.so"}) {
      strcpy(end, file);
      const bool opened = opens(real);
      printf("%s %s\n", opened ? "opens  " : "FAILS  ", file + 5);
      good = good && opened;
    }
    printf("%s\n", good ? "everything that is needed is there" : "not everything can be opened");
    return good ? 0 : 3;
  }

  strcpy(end, "/flutter_app.bin");
  argv[0] = real;
  execv(real, argv);
  perror(real);
  return 3;
}
