#!/usr/bin/env bash
# -----------------------------------------------------------------------
# Eyescire Engine - pack build/ into a download for Linux (run build.sh first).
#
#   release/eyescire-engine-<version>-linux-x64.tar.gz
#
# The player unpacks it and runs ./install.sh, which needs no root: see
# installer/linux/install.sh. It runs on systems with the glibc of the computer
# it was built on, or a newer one, so build it on the oldest one to support.
# -----------------------------------------------------------------------
set -euo pipefail
cd "$(dirname "$0")"

VER="$(tr -d '[:space:]' < installer/VERSION)"
NAME="eyescire-engine-$VER-linux-x64"
FILES=(editor EyescirePlayer3D EyescirePlayer libEyescirePlayer.so libengine.so libfilament_bridge.so)
for f in "${FILES[@]}"; do
  [ -f "build/$f" ] || { echo "build/$f is missing - run ./build.sh first" >&2; exit 1; }
done
# the web players are the same from every system, so build/export/web may come from another computer
[ -f build/export/web/player3d.wasm.js ] || { echo "build/export/web is missing - run python3 export/web/build.py, see docs/building.md" >&2; exit 1; }

echo "== checking the blueprint nodes"
python3 test/check_blueprints.py | tail -2

D="release/$NAME"
rm -rf "$D" "$D.tar.gz"
mkdir -p "$D/package" "$D/export"
for f in "${FILES[@]}"; do install -m 755 "build/$f" "$D/$f"; done
strip --strip-unneeded "$D/editor" "$D/EyescirePlayer3D" "$D/EyescirePlayer" "$D"/*.so
cp -r build/icons build/fonts build/templates "$D/"
cp -r build/export/web "$D/export/web"
cp engine/*.nxa "$D/package/"
echo "$VER" > "$D/VERSION"   # without a Windows line ending
cp LICENSE "$D/LICENSE.txt"
cp installer/THIRD_PARTY_LICENSES.txt installer/linux/README.txt "$D/"
install -m 755 installer/linux/install.sh "$D/install.sh"

tar -C release --owner=0 --group=0 -czf "$D.tar.gz" "$NAME"
rm -rf "$D"
ls -lh "$D.tar.gz"
