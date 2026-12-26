KrKr2 Next for Linux (x86-64)

Start it with ./flutter_app

It needs a system with glibc 2.38 or newer (Ubuntu 24.04, Debian 13, Fedora 39 or later) and these libraries of the system:

  Ubuntu, Debian:  sudo apt install libgtk-3-0 libegl1 libgl1-mesa-dri libgl1 libgles2 libgomp1
  Fedora:          sudo dnf install gtk3 libglvnd-egl mesa-libEGL mesa-dri-drivers libglvnd-glx libglvnd-gles libgomp
  Arch:            sudo pacman -S --needed gtk3 libglvnd mesa gcc-libs

Good to have: PulseAudio, PipeWire or ALSA for sound; zenity or kdialog to choose a game; a font with Japanese letters (fonts-noto-cjk).

  ./flutter_app --check-libraries   shows what is there and what is missing

The graphics libraries are not in this package because they belong to the graphics card and the kernel of the computer.
Keep all files of this folder together; flutter_app.bin is the app itself and is started by flutter_app.
