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
folio="$data/folio/plugins/dropwell"
# What opened archives before Dropwell, as "type=app" lines.
previous="${XDG_CONFIG_HOME:-$HOME/.config}/dropwell/previous-apps"
archives=(application/x-compressed-tar application/x-xz-compressed-tar
  application/x-bzip-compressed-tar application/x-bzip2-compressed-tar)

if [[ "${1:-}" == --remove ]]; then
  if command -v xdg-mime >/dev/null && [[ -f "$previous" ]]; then
    while IFS='=' read -r type app; do
      # Only where Dropwell is still the choice.
      [[ -n "$app" && "$(xdg-mime query default "$type")" == dropwell.desktop ]] && xdg-mime default "$app" "$type"
    done <"$previous"
  fi
  rm -f "$prefix/bin/dropwell" "$entry" "$icon" "$previous" "$folio/manifest.json" "$folio/i18n/en.json"
  rmdir "$folio/i18n" "$folio" 2>/dev/null || true
  if command -v update-desktop-database >/dev/null; then
    update-desktop-database -q "$data/applications" || true
  fi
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
# Asked before Dropwell is in the list itself.
if command -v xdg-mime >/dev/null && [[ ! -f "$previous" ]]; then
  mkdir -p "$(dirname "$previous")"
  for type in "${archives[@]}"; do
    echo "$type=$(xdg-mime query default "$type")"
  done >"$previous.new"
fi
# The full path, since not every desktop looks for programs in ~/.local/bin.
# In quotes only if it must be: xdg-mime takes a quoted program for a missing one.
program="$prefix/bin/dropwell"
[[ "$program" =~ ^[A-Za-z0-9/._-]+$ ]] || program="\"$program\""
sed "s|^Exec=dropwell|Exec=$program|" "$root/share/dropwell.desktop" >"$entry"
if command -v update-desktop-database >/dev/null; then
  update-desktop-database -q "$data/applications" || true
fi
if command -v xdg-mime >/dev/null; then
  xdg-mime default dropwell.desktop application/vnd.appimage application/x-iso9660-appimage
  # Once only, so that an update doesn't undo another choice made since.
  if [[ -f "$previous.new" ]]; then
    xdg-mime default dropwell.desktop "${archives[@]}"
    mv "$previous.new" "$previous"
  fi
fi
# Folio unpacks archives itself when they are opened, so it gets a menu entry.
if command -v folio >/dev/null; then
  mkdir -p "$folio/i18n"
  sed "s|\"dropwell\"\]|\"$prefix/bin/dropwell\"]|" "$root/share/folio/manifest.json" >"$folio/manifest.json"
  install -m644 "$root/share/folio/i18n/en.json" "$folio/i18n/en.json"
fi
echo "Dropwell is installed. Open an AppImage or an archive with an app in your file manager to try it."
