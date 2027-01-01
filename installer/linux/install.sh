#!/usr/bin/env bash
# Installs Eyescire Engine for you, without root:
#
#   ./install.sh            installs or updates it
#   ./install.sh --remove   removes it; your projects and settings stay
#
#   ~/.local/opt/eyescire-engine      the engine
#   ~/.local/bin/eyescire             starts the editor
#   ~/.nexa/packages/eyescire         what scripts are built against
#   ~/.local/share/applications       the menu entry
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
TO="$HOME/.local/opt/eyescire-engine"
BIN="$HOME/.local/bin/eyescire"
PACKAGE="$HOME/.nexa/packages/eyescire"
MENU="$HOME/.local/share/applications/eyescire-engine.desktop"

if pgrep -u "$(id -u)" -f "^$TO/editor" >/dev/null 2>&1; then
  echo "Eyescire is running. Close the editor, then try again." >&2
  exit 1
fi

if [ "${1:-}" = "--remove" ]; then
  rm -rf "$TO" "$PACKAGE"
  rm -f "$BIN" "$MENU"
  echo "Eyescire Engine was removed. Your projects and settings are still there."
  exit 0
fi
[ -z "${1:-}" ] || { echo "Usage: ./install.sh [--remove]" >&2; exit 1; }
[ "$(uname -m)" = "x86_64" ] || { echo "This download is for 64-bit Intel and AMD computers." >&2; exit 1; }

# What it runs with. Missing libraries are named before anything is copied.
lost="$(ldd "$HERE/editor" "$HERE/libengine.so" "$HERE/libfilament_bridge.so" 2>&1 | grep -E 'not found' | sed 's/^[[:space:]]*//' | sort -u || true)"
if [ -n "$lost" ]; then
  echo "This computer is missing something Eyescire runs with:" >&2
  echo "$lost" | sed 's/^/  /' >&2
  if echo "$lost" | grep -q GLIBC; then echo "Your Linux is older than this download supports. You can build Eyescire from source instead." >&2
  elif command -v apt-get >/dev/null 2>&1; then echo "Try:  sudo apt install libx11-6 libxext6 libcairo2 libfontconfig1 libfreetype6 libgl1" >&2
  elif command -v dnf >/dev/null 2>&1; then echo "Try:  sudo dnf install libX11 libXext cairo fontconfig freetype mesa-libGL" >&2
  elif command -v pacman >/dev/null 2>&1; then echo "Try:  sudo pacman -S --needed libx11 libxext cairo fontconfig freetype2 libglvnd" >&2
  fi
  exit 1
fi

# The new copy is complete before the old one goes.
mkdir -p "$(dirname "$TO")" "$(dirname "$BIN")" "$(dirname "$MENU")" "$PACKAGE"
rm -rf "$TO.new"
mkdir "$TO.new"
cp -r "$HERE"/. "$TO.new/"
rm -rf "$TO.new/package"
rm -rf "$TO"
mv "$TO.new" "$TO"
rm -f "$PACKAGE"/*.nxa
cp "$HERE"/package/*.nxa "$PACKAGE/"
ln -sf "$TO/editor" "$BIN"
cat > "$MENU" <<ENTRY
[Desktop Entry]
Type=Application
Name=Eyescire Engine
Comment=Make 2D and 3D games
Exec="$TO/editor"
Path=$TO
Icon=$TO/icons/eyescire.png
Categories=Development;Game;
Terminal=false
ENTRY

echo "Eyescire Engine $(cat "$HERE/VERSION") is installed. Start it from your menu, or with: eyescire"
command -v NexaC >/dev/null 2>&1 || [ -x "$HOME/.local/bin/NexaC" ] ||
  echo "Scripts and blueprints also need NexaC: https://github.com/Bobism-2009/Nexa-Lang/releases/latest"
case ":$PATH:" in *":$HOME/.local/bin:"*) ;; *) echo "Sign out and in again if 'eyescire' is not found: ~/.local/bin is not in your PATH yet." ;; esac
