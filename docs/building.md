# Building from source

Current version: **1.0-dev** (`installer/VERSION`), the work toward 1.0.

## Requirements

**Windows 10/11**

- `clang++`, `llvm-ar` and `windres` on PATH (llvm-mingw / UCRT64). The
  build copies `libc++.dll` and `libunwind.dll` from beside the compiler.
- `NexaC` on PATH.
- Optional: MSVC + CMake to build `filament_bridge.dll`
  (`host/filament_bridge/CMakeLists.txt`, against a Filament build in
  `third_party/filament/out-win`).
- Optional: Python 3 for the MCP server and the icon generators.

**Linux (Debian/Ubuntu)**

```sh
sudo apt install clang llvm pkg-config libx11-dev libcairo2-dev libgl-dev zenity
```

Clone with submodules if you need Filament:

```sh
git clone --recurse-submodules <repo>
```

## Build

```cmd
build.cmd
```

1. Builds Box2D into `bin\box2d.lib`, Jolt into `bin\jolt.lib` and ufbx into
   `bin\ufbx.lib`. This happens only once; delete the `.lib` to rebuild.
2. Compiles `host\engine.cpp` into `bin\engine.dll` + `engine.lib` and
   copies them into `build\`.
3. Copies the C++ runtime DLLs, `icons\*.png` and the fonts, and compiles the app icon
   resource.
4. Builds the apps:
   - `build\editor.exe`
   - `build\EyescirePlayer.dll` (from `runtime.nxa`, emitted as C++ and
     linked as a DLL; not `NexaC --dll`)
   - `build\EyescirePlayer3D.exe`
   - `build\EyescirePlayer.exe`
5. Syncs `engine\*.nxa` into `%USERPROFILE%\.nexa\packages\eyescire\`, so
   project scripts' `#include <eyescire/script>` sees the current API.

On Linux, `./build.sh` builds `libengine.so`, and with NexaC installed also
`build/editor` and `libEyescirePlayer.so`. Without NexaC it falls back to
pre-emitted C++ in `build/`, if that's there. To make that C++ on Windows,
flatten `examples/editor.nxa` the way `build.sh` does, then run
`NexaC build\_editor_bundle.nxa -p --source build\_editor_linux.cpp` and
`NexaC examples\runtime.nxa -p --source build\_runtime_linux.cpp`. WSL works
for running `./build.sh`. On Linux a frame is held to 60 per second while
VSync is on.

Packaging:

```cmd
release.cmd      rem copies exactly the files the editor needs into release\
installer.cmd    rem builds EyescireSetup.exe from release\
python installer\test.py    rem installs, updates and uninstalls it
```

The test uses a temporary folder and names of its own, so an Eyescire that is
installed on the computer is not touched. Setup also runs without a window:
`EyescireSetup.exe --silent` (the options are at the top of
`installer/setup.nxa`).

An installed editor keeps its recent projects and Play snapshot in
`%LOCALAPPDATA%\Eyescire`. License texts of the libraries that ship are in
`installer/THIRD_PARTY_LICENSES.txt`; update it when one is added.
