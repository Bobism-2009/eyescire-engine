#!/usr/bin/env python3
"""Builds the web players: the engine and the game loop as WebAssembly.

    python export/web/build.py [--quick] [--2d]

Needs NexaC, Emscripten (https://emscripten.org), and for the 3D player CMake,
Ninja, third_party/filament and the desktop's Filament bridge, which makes the
shaders. The first build also builds Filament: about half an hour, once. --2d
leaves the 3D player out. The results go to
build/export/web, beside what the editor copies into a web export:

    player2d.js, player2d.wasm.js    for games with 2D scenes only
    player3d.js, player3d.wasm.js    for games with 3D scenes, with the renderer

A game's scripts are not in them. Each is a small .wasm of its own that the
player loads, as on the desktop, so exporting a game does not build this again.
"""
import base64
import os
import re
import shutil
import subprocess
import sys
import time
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "bin" / "web"
OUT = ROOT / "build" / "export" / "web"
JOBS = int(os.environ.get("JOBS", max(1, min(6, (os.cpu_count() or 2) - 2))))

# Scripts are compiled with the same flags by the editor, and -fPIC.
COMMON = ["-O2", "-w", "-fwasm-exceptions", "-msimd128"]
FILAMENT = ROOT / "third_party/filament"
FIL = WORK / "fil"
SHADERS = WORK / "shaders"
THREE = "--2d" not in sys.argv
QUICK = "--quick" in sys.argv    # a fast link of a slower player, while working on it
SSE = ["-msse4.2", "-DJPH_USE_SSE4_1", "-DJPH_USE_SSE4_2"]
JOLT = ["-Ithird_party/jolt", "-DNDEBUG", "-DJPH_DISABLE_CUSTOM_ALLOCATOR"]


def find_emscripten():
    exe = ".exe" if os.name == "nt" else ""
    homes = [os.environ.get("EMSDK"), Path.home() / "emsdk"]
    for home in homes:
        if home and (Path(home) / "upstream/emscripten" / ("em++" + exe)).exists():
            return Path(home) / "upstream/emscripten" / "em++"
    found = shutil.which("em++")
    return Path(found) if found else None


EMXX = find_emscripten()
if os.name == "nt":
    os.environ.setdefault("EMSDK_PYTHON", sys.executable)   # its own is only known in its own shell


def tool(name):
    return str(EMXX.with_name(name + (".exe" if os.name == "nt" and EMXX.with_name(name + ".exe").exists() else "")))


def run(args):
    r = subprocess.run([str(a) for a in args], cwd=ROOT, capture_output=True, text=True, errors="replace", stdin=subprocess.DEVNULL)
    if r.returncode:
        raise SystemExit(" ".join(str(a) for a in args)[:400] + "\n" + (r.stdout + r.stderr)[-6000:])
    return r.stdout


def newest(*patterns):
    return max((p.stat().st_mtime for pat in patterns for p in ROOT.glob(pat)), default=0)


def stale(target, *patterns):
    return not target.exists() or target.stat().st_mtime < newest(*patterns)


def compile_all(pool, name, sources, flags):
    """A list of jobs for what changed; the objects themselves are returned."""
    folder = WORK / name
    folder.mkdir(parents=True, exist_ok=True)
    objs, jobs = [], []
    for src in sources:
        obj = folder / (re.sub(r"[\\/]", "_", str(src.relative_to(ROOT))) + ".o")
        objs.append(obj)
        if not obj.exists() or obj.stat().st_mtime < src.stat().st_mtime:
            cc = tool("emcc" if src.suffix == ".c" else "em++")
            jobs.append(pool.submit(run, [cc, *COMMON, *flags, "-c", src, "-o", obj]))
    return objs, jobs


def filament_tools():
    """Filament's own tools run on this computer, so they come from its desktop build."""
    exe = ".exe" if os.name == "nt" else ""
    names = ["matc", "cmgen", "filamesh", "mipgen", "resgen", "uberz", "glslminifier"]
    homes = [Path(os.environ.get("FILAMENT_DIR", ROOT / "bin/filament-linux/filament")) / "bin", FILAMENT / "out-win/tools"]
    lines = []
    for name in names:
        found = [p for h in homes for p in (h / (name + exe), h / name / (name + exe)) if p.is_file()]
        if not found:
            raise SystemExit(f"Filament's {name} was not found. Build the desktop engine with 3D first, or set FILAMENT_DIR.")
        lines += [f"add_executable({name} IMPORTED)", f'set_target_properties({name} PROPERTIES IMPORTED_LOCATION "{found[0].resolve().as_posix()}")']
    return "\n".join(lines) + "\n"


def build_filament():
    """Filament as WebAssembly. Ninja only does what is left to do."""
    if not (FILAMENT / "CMakeLists.txt").exists():
        raise SystemExit("third_party/filament is empty. Run: git submodule update --init third_party/filament")
    env = {k: v for k, v in os.environ.items() if k != "MSYSTEM"}   # Filament refuses Git Bash, though it works there
    env["EMCC_CFLAGS"] = "-w"                                        # newer compilers warn about more, and it stops at warnings
    def step(args):
        if subprocess.run([str(a) for a in args], env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT).returncode:
            raise SystemExit(f"Filament did not build, see {log.name}")
    with open(WORK / "filament.log", "w") as log:
        if not (FIL / "build.ninja").exists():
            tools = WORK / "tools"
            tools.mkdir(exist_ok=True)
            (tools / "ImportExecutables-Prebuilt.cmake").write_text(filament_tools())
            step(["cmake", "-S", FILAMENT, "-B", FIL, "-G", "Ninja", "-DCCACHE_PROGRAM=", "-DFILAMENT_IMPORT_PREBUILT_EXECUTABLES_DIR=" + os.path.relpath(tools, FILAMENT).replace("\\", "/"),
                  "-DCMAKE_TOOLCHAIN_FILE=" + (EMXX.parent / "cmake/Modules/Platform/Emscripten.cmake").as_posix(), "-DCMAKE_BUILD_TYPE=Release", "-DWASM=1",
                  "-DFILAMENT_BUILD_FILAMAT=OFF", "-DFILAMENT_SKIP_SAMPLES=ON", "-DFILAMENT_SKIP_SDL2=ON", "-DFILAMENT_BUILD_TESTING=OFF", "-DFILAMENT_SUPPORTS_WEBGPU=OFF"])
        step(["ninja", "-C", FIL, f"-j{JOBS}", "filament", "geometry", "ibl-lite", "mikktspace"])
        # one file keeps addresses of the browser's own functions, which a program
        # that loads modules can only do with -fPIC: a copy of its library gets it
        backend, copy = FIL / "filament/backend/libbackend.a", WORK / "libbackend.a"
        if not copy.exists() or copy.stat().st_mtime < backend.stat().st_mtime:
            target = "filament/backend/CMakeFiles/backend.dir/src/opengl/OpenGLContext.cpp.o"
            line = subprocess.run(["ninja", "-C", str(FIL), "-t", "commands", "-s", target], capture_output=True, text=True, check=True).stdout.strip().splitlines()[-1]
            obj = WORK / "OpenGLContext.cpp.o"
            if subprocess.run(line + f' -fPIC -o "{obj}"', cwd=FIL, env=env, shell=True, stdin=subprocess.DEVNULL, stdout=log, stderr=log).returncode:
                raise SystemExit(f"Filament did not build, see {log.name}")
            shutil.copyfile(backend, WORK / "libbackend.tmp")
            step([tool("emar"), "r", WORK / "libbackend.tmp", obj])
            (WORK / "libbackend.tmp").replace(copy)
    return [copy, *(a for a in sorted(FIL.rglob("*.a")) if a != backend)]


def bake_shaders():
    """The desktop's renderer writes the shaders of web games (fb_bake)."""
    names = ["bin/filament_bridge.dll"] if os.name == "nt" else ["bin/libfilament_bridge.so", "build/libfilament_bridge.so"]
    bridge = next((ROOT / n for n in names if (ROOT / n).exists()), None)
    if bridge is None:
        raise SystemExit(f"{names[0]} is missing. Build the desktop engine with 3D first.")
    if bridge.stat().st_mtime < newest("host/filament_*.inl", "host/filament_bridge.cpp"):
        raise SystemExit(f"{names[0]} is older than its source. Build it first: it makes the shaders.")
    if not stale(SHADERS / "done", str(bridge.relative_to(ROOT))):
        return
    shutil.rmtree(SHADERS, ignore_errors=True)
    SHADERS.mkdir(parents=True)
    code = "import ctypes, os, sys\nn = ctypes.CDLL(sys.argv[1]).fb_bake(sys.argv[2].encode())\nprint('baked', n, flush=True)\nos._exit(0 if n else 1)"
    print("  " + re.search(r"baked \d+", run([sys.executable, "-c", code, bridge, SHADERS]))[0] + " shaders")
    for p in [SHADERS / "leaves", *SHADERS.glob("tree_*")]:   # pictures of trees, see tree_pack
        p.with_suffix(".z").write_bytes(zlib.compress(p.read_bytes(), 9))
        p.unlink()
    (SHADERS / "done").write_text("")


def main():
    os.chdir(ROOT)
    if EMXX is None:
        raise SystemExit("Emscripten was not found. Install it from https://emscripten.org, or set EMSDK to its folder.")
    WORK.mkdir(parents=True, exist_ok=True)
    OUT.mkdir(parents=True, exist_ok=True)
    began = time.time()
    filament = build_filament() if THREE else []
    with ThreadPoolExecutor(JOBS) as pool:
        box2d, j1 = compile_all(pool, "box2d", sorted(ROOT.glob("third_party/box2d/src/**/*.cpp")),
                                ["-std=c++17", "-Ithird_party/box2d/include", "-Ithird_party/box2d/src"])
        jolt, j2 = compile_all(pool, "jolt", sorted(ROOT.glob("third_party/jolt/Jolt/**/*.cpp")), ["-std=c++17", *SSE, *JOLT])
        c, j3 = compile_all(pool, "c", [ROOT / "third_party/ufbx/ufbx.c", ROOT / "host/sound_linux.c"], [])
        jobs = j1 + j2 + j3
        engine = WORK / "engine.o"
        if stale(engine, "host/[!f]*.inl", "host/fbx_model.inl", "host/filament_load.inl", "host/filament_draw.inl", "host/*.h", "host/engine.cpp"):
            jobs.append(pool.submit(run, [tool("em++"), *COMMON, "-std=c++20", *SSE, *JOLT, "-DEYESCIRE_BUILDING=1", "-sUSE_FREETYPE=1",
                                          "-Ithird_party/box2d/include", "-c", "host/engine.cpp", "-o", engine]))

        def player(name):
            obj = WORK / (name + ".o")
            if stale(obj, "engine/*.nxa", "examples/" + name + ".nxa"):
                cpp = WORK / (name + ".cpp")
                run(["NexaC", "examples/" + name + ".nxa", "--wasm", "--source", cpp])
                run([tool("em++"), *COMMON, "-std=c++20", "-fdeclspec", "-c", cpp, "-o", obj])
        jobs.append(pool.submit(player, "runtime"))
        if THREE:
            jobs.append(pool.submit(player, "player3d"))
            jobs.append(pool.submit(bake_shaders))
            bridge = WORK / "bridge.o"
            if stale(bridge, "host/filament_*", "host/filamat_stub.h", "host/jobs.h"):
                inc = ["filament/include", "filament/backend/include", "libs/utils/include", "libs/math/include", "libs/filabridge/include", "libs/geometry/include"]
                jobs.append(pool.submit(run, [tool("em++"), *COMMON, "-std=c++20", "-fno-rtti", "-DES_NO_FILAMAT", "-DFILAMENT_BRIDGE_EXPORTS",
                                              *["-I" + str(FILAMENT / i) for i in inc], "-c", "host/filament_bridge.cpp", "-o", bridge]))
        for j in jobs:
            j.result()
        print(f"compiled in {time.time() - began:.0f} s", flush=True)
        if "--no-link" in sys.argv:
            return
        shutil.copyfile(ROOT / "export/web/index.html", OUT / "index.html")
        rest = [engine, *box2d, *jolt, *c]
        links = [pool.submit(link, "player2d", [WORK / "runtime.o", *rest])]
        if THREE:
            links.append(pool.submit(link, "player3d", [WORK / "player3d.o", bridge, *rest], filament, ["--embed-file", str(SHADERS) + "@/shaders"]))
        for j in links:
            j.result()
    print(f"done in {time.time() - began:.0f} s")


def link(name, objs, libs=(), more=()):
    """Skipped when nothing it is made of is newer."""
    made = WORK / (name + ".wasm")
    stamp = WORK / (name + (".quick" if QUICK else ".full"))
    parts = [*objs, *libs, Path(__file__), *([SHADERS / "done"] if more else [])]
    if stamp.exists() and made.exists() and stamp.stat().st_mtime >= max(Path(p).stat().st_mtime for p in parts):
        return
    for old in (".quick", ".full"):
        (WORK / (name + old)).unlink(missing_ok=True)
    rsp = WORK / (name + ".rsp")
    rsp.write_text("\n".join('"' + str(o).replace("\\", "/") + '"' for o in [*objs, "-Wl,--start-group", *libs, "-Wl,--end-group"]))
    run([tool("em++"), "@" + str(rsp), *more, *(["-O1", "--profiling-funcs"] if QUICK else ["-O3"]), "-fwasm-exceptions", "-sMAIN_MODULE=1", "-sUSE_FREETYPE=1", "-sALLOW_MEMORY_GROWTH=1",
         "-sINITIAL_MEMORY=128MB", "-sSTACK_SIZE=4MB", "-sMAXIMUM_MEMORY=4GB", "-sFORCE_FILESYSTEM=1", "-lidbfs.js", "-sENVIRONMENT=web",
         "-sINCOMING_MODULE_JS_API=canvas,wasmBinary,preRun,onRuntimeInitialized,onAbort,print,printErr", "-sMAX_WEBGL_VERSION=2", "-sMIN_WEBGL_VERSION=2",
         "-sEXPORTED_RUNTIME_METHODS=FS,IDBFS,ENV,UTF8ToString,addRunDependency,removeRunDependency", "-o", WORK / (name + ".js")])
    # a page opened from a folder can't fetch a .wasm, but it can run a script
    shutil.copyfile(WORK / (name + ".js"), OUT / (name + ".js"))
    wasm = (WORK / (name + ".wasm")).read_bytes()
    (OUT / (name + ".wasm.js")).write_text('eyesBytes("' + base64.b64encode(wasm).decode() + '");\n')
    stamp.write_text("")
    print(f"  {name}: {len(wasm) / 1e6:.2f} MB, and {(OUT / (name + '.js')).stat().st_size / 1e6:.2f} MB of loader")


if __name__ == "__main__":
    main()
