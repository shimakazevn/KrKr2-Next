#!/bin/bash
# In a container that has nothing (.github/workflows/build_desktop.yml, job smoke). Does what a user does: unpacks, starts, reads what is missing, installs just that,
# and starts again. /package: what was built. /tests: this folder. /smoke: where the logs go.
set -euo pipefail
. /etc/os-release
echo "=== $PRETTY_NAME, glibc $(ldd --version | head -1 | grep -o '[0-9.]*$')"
mkdir -p /opt/app
tar -xzf /package/krkr2next-linux-x64.tar.gz -C /opt/app
app=/opt/app/krkr2next-linux-x64
cat "$app/COMMIT"

starts() {  # tries to start, and keeps what it says; with nothing installed it has to end by itself with 3
  set +e
  timeout 60 "$app/flutter_app" > /tmp/said 2>&1
  code=$?
  set -e
  cat /tmp/said
  echo "exit status $code"
}
has() { grep -qF -- "$1" /tmp/said || { echo "WRONG: it does not say: $1"; exit 1; }; }

echo "=== started with nothing installed"
starts
[ "$code" = 3 ] || { echo "WRONG: exit status $code and not 3"; exit 1; }
if [ "$VERSION_ID" = 12 ]; then
  has "2.38 or newer is needed"
  echo "SMOKE good: too old a system, and it says so"
  exit 0
fi
has "libEGL.so.1"
has "libgtk-3.so.0"

export DEBIAN_FRONTEND=noninteractive
apt-get update -q > /dev/null
echo "=== GTK there, but no EGL: where it aborted before"
apt-get install -yq --no-install-recommends libgtk-3-0 > /dev/null
starts
[ "$code" = 3 ] || { echo "WRONG: exit status $code and not 3"; exit 1; }
has "libEGL.so.1"
if grep -qF libgtk-3 /tmp/said; then echo "WRONG: GTK is there"; exit 1; fi

echo "=== exactly what it asks for"
wanted=$(sed -n 's/^  sudo apt install //p' /tmp/said)
echo "apt install $wanted"
# shellcheck disable=SC2086
apt-get install -yq --no-install-recommends $wanted > /dev/null
"$app/flutter_app" --check-libraries

# A screen that is none, and what this test itself is written in. The app has all it needs before that.
apt-get install -yq --no-install-recommends xvfb xauth x11-utils python3 > /dev/null
useradd -m player
chmod 777 /smoke
echo "=== as a user, on a screen"
su player -c "cd / && xvfb-run -a -s '-screen 0 1600x1000x24' python3 /tests/smoke.py '$app' /smoke"
