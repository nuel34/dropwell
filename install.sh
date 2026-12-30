#!/bin/bash
# Builds Dropwell and installs it for you alone, without administrator rights.
#   ./install.sh            install or update
#   ./install.sh --remove   remove it again; the apps you installed stay
set -euo pipefail

root="$(cd "$(dirname "$0")" && pwd)"
prefix="$HOME/.local"
data="${XDG_DATA_HOME:-$prefix/share}"
entry="$data/applications/dropwell.desktop"
icon="$data/icons/hicolor/scalable/apps/dropwell.svg"

if [[ "${1:-}" == --remove ]]; then
  rm -f "$prefix/bin/dropwell" "$entry" "$icon"
  echo "Dropwell is removed. The apps you installed with it are still in ~/Applications."
  exit 0
elif [[ $# -gt 0 ]]; then
  echo "Usage: ./install.sh [--remove]" >&2
  exit 2
fi

for tool in cmake c++ unsquashfs; do
  if ! command -v "$tool" >/dev/null; then
    echo "\"$tool\" is missing. See \"Install the requirements\" in README.md." >&2
    exit 1
  fi
done

cmake -S "$root" -B "$root/build/install" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF >/dev/null
cmake --build "$root/build/install" -j"$(nproc)" --target dropwell

install -Dm755 "$root/build/install/dropwell" "$prefix/bin/dropwell"
install -Dm644 "$root/share/dropwell.svg" "$icon"
mkdir -p "$(dirname "$entry")"
# The full path, since not every desktop looks for programs in ~/.local/bin.
sed "s|^Exec=dropwell|Exec=\"$prefix/bin/dropwell\"|" "$root/share/dropwell.desktop" >"$entry"
if command -v update-desktop-database >/dev/null; then
  update-desktop-database -q "$data/applications" || true
fi
if command -v xdg-mime >/dev/null; then
  xdg-mime default dropwell.desktop application/vnd.appimage application/x-iso9660-appimage
fi
echo "Dropwell is installed. Open an AppImage in your file manager to try it."
