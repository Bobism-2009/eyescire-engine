#!/usr/bin/env bash
# -----------------------------------------------------------------------
# Eyescire Engine - one-shot build for Linux (X11 + Cairo + Filament).
#
# Dependencies (Debian/Ubuntu):
#   sudo apt install clang libc++-dev libc++abi-dev pkg-config python3 curl \
#                    libx11-dev libxext-dev libcairo2-dev \
#                    libfontconfig-dev libfreetype-dev libgl-dev zenity
# and NexaC (https://github.com/Bobism-2009/Nexa-Lang) in PATH.
#
# 1. Build Box2D, Jolt, ufbx and miniaudio into bin/*.a (once).
# 2. Fetch Google's Filament package (once) and build build/libfilament_bridge.so,
#    the 3D renderer. EYESCIRE_NO_FILAMENT=1 skips it (basic 3D only).
# 3. Compile the native engine to build/libengine.so.
# 4. Build the editor and both players against it.
# -----------------------------------------------------------------------
set -euo pipefail

cd "$(dirname "$0")"
mkdir -p build bin

CXX="${CXX:-clang++}"
AR="${AR:-llvm-ar}"
if ! command -v "$AR" >/dev/null 2>&1; then AR="ar"; fi
JOBS="${JOBS:-$(nproc)}"

BOX2D_INC="-Ithird_party/box2d/include"
JOLT_INC="-Ithird_party/jolt"
JOLT_DEFS="-DNDEBUG -DJPH_DISABLE_CUSTOM_ALLOCATOR"

# What this computer still needs, all of it at once and before anything is built.
missing=()
command -v "$CXX" >/dev/null 2>&1 || missing+=("clang (the compiler)")
command -v pkg-config >/dev/null 2>&1 || missing+=("pkg-config")
if command -v pkg-config >/dev/null 2>&1; then
  for lib in x11 xext cairo fontconfig freetype2 gl; do
    pkg-config --exists "$lib" 2>/dev/null || missing+=("$lib (development files)")
  done
fi
if [ -z "${EYESCIRE_NO_FILAMENT:-}" ]; then
  command -v curl >/dev/null 2>&1 || missing+=("curl")
  if command -v "$CXX" >/dev/null 2>&1 && ! printf '#include <map>\n#include <string>\nint main() { std::map<std::string, int> m; m["a"] = 1; return (int)m.size() - 1; }\n' |
      "$CXX" -std=c++20 -stdlib=libc++ ${FILAMENT_CXXFLAGS:-} -x c++ - -x none \
        -static-libstdc++ -Wl,-Bstatic -lc++abi -Wl,-Bdynamic -o bin/check_libcxx >/dev/null 2>&1; then
    missing+=("libc++ and libc++abi (the C++ library the 3D renderer uses)")
  fi
  rm -f bin/check_libcxx
fi
if [ ${#missing[@]} -gt 0 ]; then
  {
    echo "Some things have to be installed first:"
    printf '  - %s\n' "${missing[@]}"
    echo
    if command -v apt-get >/dev/null 2>&1; then
      echo "Run this, then build again:"
      echo "  sudo apt install clang libc++-dev libc++abi-dev pkg-config python3 curl libx11-dev libxext-dev libcairo2-dev libfontconfig-dev libfreetype-dev libgl-dev zenity"
    elif command -v pacman >/dev/null 2>&1; then
      echo "Run this, then build again:"
      echo "  sudo pacman -S --needed clang libc++ libc++abi pkgconf python curl libx11 libxext cairo fontconfig freetype2 libglvnd zenity"
    elif command -v dnf >/dev/null 2>&1; then
      echo "Run this, then build again:"
      echo "  sudo dnf install clang libcxx-devel libcxxabi-devel libcxx-static libcxxabi-static pkgconf-pkg-config python3 curl libX11-devel libXext-devel cairo-devel fontconfig-devel freetype-devel mesa-libGL-devel zenity"
    else
      echo "Install them with your system's package manager, then build again."
    fi
  } >&2
  exit 1
fi
if ! command -v NexaC >/dev/null 2>&1; then
  echo "Note: NexaC is not in PATH. The engine will be built, but not the editor and players." >&2
  echo "      Get it from https://github.com/Bobism-2009/Nexa-Lang" >&2
fi

# compile_lib <archive> <source folder> <flags...>: every .cpp under the folder
compile_lib() {
  local lib="$1" src="$2"; shift 2
  local obj="bin/obj_$(basename "$lib" .a)"
  rm -rf "$obj"; mkdir -p "$obj"
  export CXX
  find "$src" -name '*.cpp' -print0 | xargs -0 -P "$JOBS" -I{} bash -c '
    f="$1"; obj="$2"; root="$3"; shift 3
    rel="${f#"$root"/}"
    "$CXX" -std=c++17 -O2 -fPIC -c "$@" "$f" -o "$obj/${rel//\//_}.o"' _ {} "$obj" "$src" "$@"
  "$AR" rcs "$lib" "$obj"/*.o
  rm -rf "$obj"
}

if [ ! -f bin/libbox2d.a ]; then
  echo "== building Box2D (bin/libbox2d.a)"
  compile_lib bin/libbox2d.a third_party/box2d/src $BOX2D_INC -Ithird_party/box2d/src
fi
if [ ! -f bin/libjolt.a ]; then
  echo "== building Jolt (bin/libjolt.a)"
  compile_lib bin/libjolt.a third_party/jolt/Jolt $JOLT_INC $JOLT_DEFS
  touch bin/libjolt_soft2.txt
fi
# A library from before our fix to Jolt's soft bodies: redo that one file.
if [ ! -f bin/libjolt_soft2.txt ]; then
  jo=bin/Physics_SoftBody_SoftBodyMotionProperties.cpp.o
  "$CXX" -std=c++17 -O2 -fPIC -c $JOLT_INC $JOLT_DEFS third_party/jolt/Jolt/Physics/SoftBody/SoftBodyMotionProperties.cpp -o "$jo"
  "$AR" rcs bin/libjolt.a "$jo"
  rm -f "$jo"
  touch bin/libjolt_soft2.txt
fi
if [ ! -f bin/libufbx.a ]; then
  echo "== building ufbx (bin/libufbx.a)"
  "$CXX" -x c -O2 -fPIC -c third_party/ufbx/ufbx.c -o bin/ufbx_linux.o
  "$AR" rcs bin/libufbx.a bin/ufbx_linux.o
fi
if [ ! -f bin/libsound.a ] || [ -n "$(find host/sound_linux.* -newer bin/libsound.a)" ]; then
  echo "== building miniaudio (bin/libsound.a)"
  "$CXX" -x c -O2 -fPIC -w -c host/sound_linux.c -o bin/sound_linux.o
  "$AR" rcs bin/libsound.a bin/sound_linux.o
fi

# The Filament renderer. Google's Linux package is built with libc++, so it
# only meets the engine through the C functions of this library, and libc++
# is linked into it: players need nothing extra installed.
FILAMENT_VERSION=1.78.0
FILAMENT_DIR="${FILAMENT_DIR:-bin/filament-linux/filament}"
if [ -z "${EYESCIRE_NO_FILAMENT:-}" ]; then
  if [ ! -f "$FILAMENT_DIR/lib/x86_64/libfilament.a" ]; then
    echo "== downloading Filament $FILAMENT_VERSION"
    mkdir -p "$(dirname "$FILAMENT_DIR")"
    curl -fL -o bin/filament-linux.tgz \
      "https://github.com/google/filament/releases/download/v$FILAMENT_VERSION/filament-v$FILAMENT_VERSION-linux.tgz"
    tar xzf bin/filament-linux.tgz -C "$(dirname "$FILAMENT_DIR")"
    rm -f bin/filament-linux.tgz
  fi
  if [ ! -f bin/libfilament_bridge.so ] || [ -n "$(find host/filament_*.cpp host/filament_*.inl host/filament_bridge.h -newer bin/libfilament_bridge.so)" ]; then
    echo "== compiling libfilament_bridge.so"
    FL="$FILAMENT_DIR/lib/x86_64"
    "$CXX" -std=c++20 -stdlib=libc++ ${FILAMENT_CXXFLAGS:-} -O2 -fPIC -shared -fno-rtti -w \
      -fvisibility=hidden -fvisibility-inlines-hidden -DFILAMENT_BRIDGE_EXPORTS \
      -I"$FILAMENT_DIR/include" -Ihost/filament_linux host/filament_bridge.cpp \
      -Wl,--start-group \
      "$FL/libfilament.a" "$FL/libbackend.a" "$FL/libbluegl.a" "$FL/libbluevk.a" \
      "$FL/libfilabridge.a" "$FL/libfilaflat.a" "$FL/libfilamat.a" "$FL/libgeometry.a" \
      "$FL/libutils.a" "$FL/libshaders.a" "$FL/libsmol-v.a" "$FL/libzstd.a" \
      "$FL/libmikktspace.a" "$FL/libmeshoptimizer.a" "$FL/libibl-lite.a" "$FL/libabseil.a" \
      "$FL/libperfetto.a" "$FL/libwebgpu_dawn.a" \
      -Wl,--end-group \
      -static-libstdc++ -Wl,-Bstatic -lc++abi -Wl,-Bdynamic \
      -Wl,--exclude-libs,ALL -Wl,-Bsymbolic -Wl,--gc-sections -Wl,-s \
      -lX11 -lGL -lpthread -ldl -lm -o bin/libfilament_bridge.so
  fi
  cp -f bin/libfilament_bridge.so build/
fi

X11_CFLAGS="$(pkg-config --cflags x11 xext cairo fontconfig freetype2 gl 2>/dev/null || echo '-I/usr/include/cairo -I/usr/include/freetype2')"
X11_LIBS="$(pkg-config --libs x11 xext cairo fontconfig freetype2 gl 2>/dev/null || echo '-lX11 -lXext -lcairo -lfontconfig -lfreetype -lGL')"

echo "== compiling build/libengine.so"
"$CXX" -std=c++17 -O2 -w -fPIC -shared -Wl,-soname,libengine.so -DEYESCIRE_BUILDING=1 \
  $BOX2D_INC $JOLT_INC $JOLT_DEFS $X11_CFLAGS \
  host/engine.cpp bin/libbox2d.a bin/libjolt.a bin/libufbx.a bin/libsound.a \
  -o build/libengine.so \
  $X11_LIBS -ldl -lpthread -lm
cp -f build/libengine.so bin/libengine.so

echo "== copying icons, fonts and project templates"
mkdir -p build/icons build/fonts
cp -f icons/*.png build/icons/
cp -f fonts/* build/fonts/
rm -rf build/templates
cp -r templates build/templates

if ! command -v NexaC >/dev/null 2>&1; then
  echo "NexaC was not found in PATH: libengine.so is built, but not the editor and players." >&2
  exit 1
fi

# game scripts compile against the eyescire package (#include <eyescire/script>):
# keep it in step with engine/ so they see the same API as libengine.so
mkdir -p "$HOME/.nexa/packages/eyescire"
cp -f engine/*.nxa "$HOME/.nexa/packages/eyescire/"

# NexaC writes C++; each app is then one clang++ call, all at the same time
APPFLAGS=(-std=c++20 -O2 -w -Lbuild -Wl,-rpath,'$ORIGIN')
app() {   # app <source.nxa> <output>
  local tmp="bin/linux_$(basename "$2").cpp"
  NexaC "$1" -p --source "$tmp"
  "$CXX" "${APPFLAGS[@]}" "$tmp" -lengine -lpthread -ldl -lm -o "$2"
}
echo "== compiling the editor and the players"
app examples/editor.nxa build/editor & P1=$!
app examples/player3d.nxa build/EyescirePlayer3D & P2=$!
(
  NexaC examples/runtime.nxa -p --source bin/EyescirePlayer_linux.cpp
  "$CXX" "${APPFLAGS[@]}" -fPIC -shared '-D__declspec(x)=__attribute__((visibility("default")))' \
    bin/EyescirePlayer_linux.cpp -lengine -lpthread -ldl -lm -o build/libEyescirePlayer.so
) & P3=$!
"$CXX" -std=c++17 -O2 host/player_launcher_linux.cpp -ldl -o build/EyescirePlayer
wait $P1; wait $P2; wait $P3

echo
echo "Linux build complete:"
ls -lh build/libengine.so build/editor build/EyescirePlayer3D build/libEyescirePlayer.so build/EyescirePlayer
echo
echo "Try:  build/editor"
