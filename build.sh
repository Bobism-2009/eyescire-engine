#!/usr/bin/env bash
# -----------------------------------------------------------------------
# Eyescire Engine - one-shot build for Linux (X11 + Cairo + GLX).
#
# Dependencies (Debian/Ubuntu):
#   sudo apt install clang llvm pkg-config libx11-dev libcairo2-dev libgl-dev zenity
#
# 1. Build Box2D (third_party/box2d) into bin/libbox2d.a (once) — 2D physics.
# 2. Build Jolt  (third_party/jolt)  into bin/libjolt.a  (once) — 3D physics.
# 3. Compile the native engine (host/engine_linux.cpp) to build/libengine.so.
# 4. Build each .nxa app against build/libengine.so (when NexaC is installed).
# -----------------------------------------------------------------------
set -euo pipefail

cd "$(dirname "$0")"
mkdir -p build bin scenes

CXX="${CXX:-clang++}"
AR="${AR:-llvm-ar}"
if ! command -v "$AR" >/dev/null 2>&1; then AR="ar"; fi

BOX2D_INC="-Ithird_party/box2d/include"
JOLT_INC="-Ithird_party/jolt"
JOLT_DEFS="-DNDEBUG -DJPH_DISABLE_CUSTOM_ALLOCATOR"

echo "== building Box2D (bin/libbox2d.a)"
if [ ! -f bin/libbox2d.a ]; then
  mkdir -p third_party/box2d/obj_linux
  for f in third_party/box2d/src/*.c third_party/box2d/src/*.cpp; do
    [ -e "$f" ] || continue
    base="$(basename "${f%.*}")"
    "$CXX" -std=c++17 -O2 -fPIC -c -Ithird_party/box2d/include -Ithird_party/box2d/src "$f" -o "third_party/box2d/obj_linux/${base}.o"
  done
  "$AR" rcs bin/libbox2d.a third_party/box2d/obj_linux/*.o
fi

echo "== building Jolt (bin/libjolt.a)"
if [ ! -f bin/libjolt.a ]; then
  mkdir -p third_party/jolt/obj_linux
  while IFS= read -r -d '' f; do
    rel="${f#third_party/jolt/Jolt/}"
    obj="third_party/jolt/obj_linux/${rel//\//_}.o"
    "$CXX" -std=c++17 -O2 -fPIC -c $JOLT_INC $JOLT_DEFS "$f" -o "$obj"
  done < <(find third_party/jolt/Jolt -name '*.cpp' -print0)
  "$AR" rcs bin/libjolt.a third_party/jolt/obj_linux/*.o
fi

X11_CFLAGS="$(pkg-config --cflags x11 cairo gl 2>/dev/null || echo '-I/usr/include/cairo')"
X11_LIBS="$(pkg-config --libs x11 cairo gl 2>/dev/null || echo '-lX11 -lcairo -lGL')"

if [ ! -f bin/libufbx.a ]; then
  echo "== building ufbx (bin/libufbx.a)"
  "$CXX" -x c -O2 -fPIC -c third_party/ufbx/ufbx.c -o third_party/ufbx/ufbx_linux.o
  "$AR" rcs bin/libufbx.a third_party/ufbx/ufbx_linux.o
fi

echo "== compiling build/libengine.so"
"$CXX" -std=c++17 -O2 -fPIC -shared -DEYESCIRE_BUILDING=1 \
  $BOX2D_INC $JOLT_INC $JOLT_DEFS $X11_CFLAGS \
  host/engine.cpp bin/libbox2d.a bin/libjolt.a bin/libufbx.a \
  -o build/libengine.so \
  $X11_LIBS -ldl -lpthread -lm
cp -f build/libengine.so bin/libengine.so

echo "== copying editor icons"
mkdir -p build/icons
cp -f icons/*.png build/icons/

echo "== copying fonts"
mkdir -p build/fonts
cp -f fonts/* build/fonts/

echo "== copying project templates"
rm -rf build/templates
cp -r templates build/templates

if command -v NexaC >/dev/null 2>&1; then
  echo "== compiling editor"
  python3 - <<'PY'
import os, re
seen = set()
inc_re = re.compile(r'^\s*#include\s+"([^"]+)"')
def flatten(path):
    ap = os.path.abspath(path)
    if ap in seen: return ''
    seen.add(ap)
    d = os.path.dirname(ap)
    out = []
    with open(ap, 'r', encoding='utf-8') as f:
        for line in f:
            m = inc_re.match(line)
            if m:
                out.append(flatten(os.path.join(d, m.group(1))))
            else:
                out.append(line)
    return ''.join(out)
with open('build/_editor_bundle.nxa', 'w', encoding='utf-8') as f:
    f.write(flatten('examples/editor.nxa'))
PY
  NexaC build/_editor_bundle.nxa --link build/libengine.so -p -o build/editor
  rm -f build/_editor_bundle.nxa

  echo "== compiling libEyescirePlayer.so"
  NexaC examples/runtime.nxa -p --source bin/EyescirePlayer.cpp
  "$CXX" -std=c++20 -O2 -w -fPIC -shared \
    '-D__declspec(x)=__attribute__((visibility("default")))' \
    bin/EyescirePlayer.cpp -Lbuild -lengine \
    -Wl,-rpath,'$ORIGIN' -lpthread -ldl -lm -o build/libEyescirePlayer.so
else
  if [ -f build/_editor_linux.cpp ]; then
    echo "== compiling build/editor (from pre-emitted C++)"
    "$CXX" -std=c++20 -O2 -w build/_editor_linux.cpp -Lbuild -lengine \
      -Wl,-rpath,'$ORIGIN' -lpthread -ldl -lm -o build/editor
  else
    echo "Note: NexaC not found in PATH — libengine.so built, skipping editor compilation."
  fi
  if [ -f build/_runtime_linux.cpp ]; then
    echo "== compiling build/libEyescirePlayer.so (from pre-emitted C++)"
    "$CXX" -std=c++20 -O2 -w -fPIC -shared \
      '-D__declspec(x)=__attribute__((visibility("default")))' \
      build/_runtime_linux.cpp -Lbuild -lengine \
      -Wl,-rpath,'$ORIGIN' -lpthread -ldl -lm -o build/libEyescirePlayer.so
  fi
fi

echo "== compiling build/EyescirePlayer"
"$CXX" -std=c++17 -O2 host/player_launcher_linux.cpp -ldl -o build/EyescirePlayer

echo
echo "Linux build complete:"
ls -lh build/libengine.so build/editor build/libEyescirePlayer.so build/EyescirePlayer 2>/dev/null || ls -lh build/libengine.so build/EyescirePlayer
