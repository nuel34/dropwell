#!/bin/sh
# Installs the package from /out on a clean system, with only the dependencies
# it names, installs an app with it and removes the package again. Run in a
# throwaway container.
set -eu
out=${OUT:-/out}
. /etc/os-release
case $ID in
debian|ubuntu)
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -q
    apt-get install -qy --no-install-recommends "$out"/dropwell_*"$ID$VERSION_ID"_*.deb
    ldd /usr/bin/dropwell > /tmp/libraries
    apt-get install -qy --no-install-recommends xvfb desktop-file-utils ;;
fedora)
    dnf -qy install --setopt=install_weak_deps=False "$out"/dropwell-*.fc"$VERSION_ID".*.rpm
    ldd /usr/bin/dropwell > /tmp/libraries
    dnf -qy install --setopt=install_weak_deps=False xorg-x11-server-Xvfb desktop-file-utils util-linux ;;
arch)
    pacman -Syu --noconfirm
    pacman -U --noconfirm "$out"/dropwell-*.pkg.tar.zst
    ldd /usr/bin/dropwell > /tmp/libraries
    pacman -S --noconfirm --needed xorg-server-xvfb desktop-file-utils ;;
esac

if grep 'not found' /tmp/libraries; then exit 1; fi
desktop-file-validate /usr/share/applications/dropwell.desktop
test -f /usr/share/icons/hicolor/scalable/apps/dropwell.svg
test -f /usr/share/folio/plugins/dropwell/manifest.json
dropwell --version

useradd -m tester
mkdir -p /tmp/app/Checker
cp "$(command -v true)" /tmp/app/Checker/checker
tar -C /tmp/app -czf /tmp/checker.tar.gz Checker
chmod 644 /tmp/checker.tar.gz
Xvfb :9 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
as_tester() {
    runuser -u tester -- env HOME=/home/tester DISPLAY=:9 QT_QPA_PLATFORM=xcb QT_QUICK_BACKEND=software \
        OMARCHY_LOOK_SCREENSHOT=/tmp/tester.png OMARCHY_LOOK_DELAY_MS=4000 "$@"
}
# Enter installs the app that is shown.
(cd /home/tester && as_tester OMARCHY_LOOK_KEYS='F1 F1 F1 F1 F1 Return' timeout 60 dropwell /tmp/checker.tar.gz) > /tmp/log 2>&1 \
    || { cat /tmp/log; exit 1; }
cat /tmp/log
test -s /tmp/tester.png
if grep -iE 'is not installed|failed to load|error|cannot open' /tmp/log; then exit 1; fi
test -x /home/tester/Applications/Checker/checker
desktop-file-validate /home/tester/.local/share/applications/dropwell-checker.desktop

case $ID in
debian|ubuntu) apt-get remove -qy dropwell ;;
fedora) dnf -qy remove dropwell ;;
arch) pacman -R --noconfirm dropwell ;;
esac
test ! -e /usr/bin/dropwell
test ! -e /usr/share/folio/plugins/dropwell
test -x /home/tester/Applications/Checker/checker
echo "Dropwell works on $PRETTY_NAME"
