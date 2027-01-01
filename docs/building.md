# Building from source

Current version: **1.1-dev** (`installer/VERSION`), the work toward 1.1.

## Requirements

The 3D renderer needs a graphics driver with at least the OpenGL version in
`ES_MIN_GL` (`host/filament_bridge.cpp`), 4.1 at the moment. That is not a
promise: it goes up when a feature needs more. Older drivers then get a message
in the Output Log and the much simpler built-in renderer.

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
sudo apt install clang libc++-dev libc++abi-dev pkg-config python3 curl \
                 libx11-dev libxext-dev libcairo2-dev \
                 libfontconfig-dev libfreetype-dev libgl-dev zenity
```

and [NexaC](https://github.com/Bobism-2009/Nexa-Lang) on PATH. The script checks for these
first and, on Debian/Ubuntu, Arch and Fedora, prints the command that installs them. `build.sh`
downloads Google's Filament package (the 3D renderer) by itself. `zenity` (or
`kdialog`) shows the file dialogs. Sound goes through PulseAudio, PipeWire or
ALSA, whichever is there. The window is an X11 one; on a Wayland desktop it
runs through XWayland.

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

On Linux, run `./build.sh`. It makes, in `build/`:

- `editor`, `EyescirePlayer3D` (3D games), and `EyescirePlayer` with
  `libEyescirePlayer.so` (2D games)
- `libengine.so`, and `libfilament_bridge.so` for 3D

Start it with `build/editor`. Scripts are compiled by NexaC and clang to
`bin/<name>.so` in the project, next to the `.dll` files Windows makes, so one
project folder works on both. `EYESCIRE_NO_FILAMENT=1 ./build.sh` skips Filament;
3D is then drawn by the much simpler built-in renderer. An installed editor keeps
its own files in `~/.local/share/eyescire`, compiled shaders are in
`~/.cache/eyescire`.

WSL works for all of it. Its 3D goes through the Windows graphics driver, which
is a good deal slower than Linux on the same computer.

## The web players

```
python export/web/build.py
```

This compiles the engine and the two players for web games to WebAssembly, in
`build/export/web`. It needs [Emscripten](https://emscripten.org), CMake, Ninja, the
`third_party/filament` submodule and a finished desktop build with 3D, whose
renderer makes the shaders. The first run also compiles Filament, which takes about
half an hour. After that it only builds what changed; linking takes a few minutes, or
less with `--quick` while you work on it. `--2d` leaves out the 3D player. The result
is the same on every system. `release.cmd` runs it, and `release.sh` packs what is
in `build/export/web`.

## Checking the blueprint nodes

```
python test/check_blueprints.py
```

This builds every blueprint node, with all of its choices and with and without
wires, and every ready-made example. It takes about 20 seconds, opens no window,
and names each node that does not build, with the compiler's error. Run it after
changing a node, a script function that nodes use, or NexaC. `release.cmd` runs
it too and stops when a node is broken. On Linux it is the same command with
`python3`.

A new node is tried by itself. When it needs something special to work, such as
a name, add that to `FIELDS` at the top of the file.

## Packaging

```cmd
release.cmd      rem copies exactly the files the editor needs into release\
installer.cmd    rem builds EyescireSetup.exe from release\, and the zip to publish
python installer\test.py    rem installs, updates and uninstalls it
```

`build.cmd` also copies the Visual C++ runtime that `filament_bridge.dll` needs
(`msvcp140*.dll`, `vcruntime140*.dll`) into `build\`, from Visual Studio when it is
installed. They ship with the editor and with exported 3D games.

On Linux, `./release.sh` packs `build/` into
`release/eyescire-engine-<version>-linux-x64.tar.gz`, with an `install.sh` that needs
no root. It runs on systems with the glibc it was built with or a newer one.

So that the Windows editor can export Linux games, copy these files from a
Linux build of the same source into `build\` before `release.cmd`: `EyescirePlayer`,
`EyescirePlayer3D`, `libEyescirePlayer.so`, `libengine.so` and
`libfilament_bridge.so`.

The test uses a temporary folder and names of its own, so an Eyescire that is
installed on the computer is not touched. Setup also runs without a window:
`EyescireSetup.exe --silent` (the options are at the top of
`installer/setup.nxa`).

An installed editor keeps its recent projects and Play snapshot in
`%LOCALAPPDATA%\Eyescire`. License texts of the libraries that ship are in
`installer/THIRD_PARTY_LICENSES.txt`; update it when one is added.
