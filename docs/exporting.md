# Exporting

**Project > Export...** (Ctrl+E) has three presets:

- **Windows Desktop:** `EyescirePlayer.exe` + `EyescirePlayer.dll` for 2D,
  `EyescirePlayer3D.exe` for 3D, plus `engine.dll` and the runtime DLLs.
  `filament_bridge.dll` and the Visual C++ runtime it needs (`msvcp140*.dll`,
  `vcruntime140*.dll`) ship only with 3D games.
- **Linux Desktop:** `EyescirePlayer` + `libEyescirePlayer.so` for 2D,
  `EyescirePlayer3D` for 3D, plus `libengine.so` and, for 3D,
  `libfilament_bridge.so`. Start the game itself or `run.sh`. On Linux this works
  from the editor directly; on Windows it needs the files of a `build.sh` run
  beside the editor, and WSL to compile the scripts.
- **Web (HTML):** the real engine and your scripts and blueprints, compiled to
  WebAssembly, for 2D and 3D games. See [Web games](#web-games).

## Web games

Exporting for the web needs [Emscripten](https://emscripten.org/docs/getting_started/downloads.html)
once, to compile the game's scripts. Install it in `emsdk` in your user folder, or
set `EMSDK` to where it is. The Export window says so when it is missing.

- **Try it:** double-click `index.html` in the exported folder. It needs no web server.
- **Publish it:** upload the whole folder, for example to itch.io as a zip with
  `index.html` at its top.
- **Browsers:** current Chrome, Edge and other browsers with WebGL 2 and
  WebAssembly exceptions. The page says so when a browser can't run it.
- **Size:** the engine is about 9 MB for 2D games and 21 MB for 3D games, before
  the web server compresses it. Everything loads before the game starts, so
  keep music and textures small.
- **First start:** the browser compiles the 3D shaders behind the "Preparing
  shaders" screen. That can take 10 to 20 seconds on Windows, where browsers
  translate them for DirectX. Later visits are faster.
- **Saves and settings** stay in that browser, for that page.
- **Sound and holding the mouse** start with the player's first click or key,
  which is a rule of browsers.
- Not there: content protection, extensions, and quitting the game. Anti-aliasing and
  effects are the same as on desktop, but everything runs on one processor core,
  so big 3D scenes are slower.

## Options

- **Only used files:** ship just the launch scene and what it references.
- **Console window:** on or off.
- **Content protection** for Windows exports:

| Tier | What it does |
|------|--------------|
| Off | Plain files. Anyone can open and edit them. |
| Standard | AES-256-GCM (Windows CNG). Any edit, swap or truncation of a file is detected and refused. The key is stored masked in the `.exe` trailer. |
| Strong | Standard, plus a per-file key and the key split across the `.exe` and `engine.dll`. Copying one file alone is not enough. |
| Secure | Strong, plus a seal over the `.exe`, `engine.dll` and `EyescirePlayer.dll`. At startup, a patched binary won't load any content. While the game runs, a low-priority background thread re-checks every 2.5 s that those files on disk, their code in memory, and the code of every loaded game-script DLL are unchanged, and that no debugger is attached. On any failure it wipes the key and closes the game. |

- **Per-build keys:** every export hides its key differently (a random
  per-build schedule drives the key derivation), so a tool written to crack
  one game does not generally work on another.

- **Encrypted files:** `project.eye`, scenes, prefabs, `assets/`, script and
  extension DLLs, and `game.cfg` / `splash.cfg` / `input.cfg` /
  `extensions.cfg`. Each file
  is bound to its own path, so files can't be swapped between paths.
- **Strict loading:** a protected game refuses plain files in those paths.
  Plain files elsewhere (for example `icons/`) still load.
- **Never shipped:** script sources, blueprints, `editor.cfg` and extension
  metadata.
- **Code signing:** you can Authenticode-sign the exported `.exe` and
  `engine.dll` after export. The trailer and seal ignore the signature.
- **Decrypted data:**
  - Images, fonts, sound effects and WAV music are decrypted in memory only.
  - Script and extension DLLs are decrypted and mapped **straight from memory**
    — the plaintext never touches the disk. (They ship built with emulated TLS
    so the engine's own loader can map them without the OS loader.)
  - Only non-WAV music (MP3, WMA and so on) still needs a real file: it goes
    into a private, hidden per-run folder under `%TEMP%` and is deleted as soon
    as it is opened. If the game crashes, the folder is cleared the next time a
    protected game starts.
- **Speed:** loading and decrypting runs at about 800 MB/s. Secure's
  re-checks run on a low-priority background thread, so they never stall a
  frame.
- **Anti-cheat helpers (opt-in):** scripts can call `eng_anticheat_debugger()`
  / `eng_anticheat_tripped()`, and store values a memory scanner can't find
  with `eng_guard_int_new` / `_get` / `_set` (an external edit is caught on
  the next read). These are deterrents against casual tools, not a kernel
  anti-cheat.
- **Limits:** protection deters copying, editing and casual cheating. It is
  not DRM and not a substitute for server authority. The key has to be in the
  shipped files for the game to run, so a determined attacker with a debugger
  can still recover it or stop the check thread; per-build keys mean the work
  must be redone for each game rather than once for all. Value-editing cheats
  that only change data (not code) are not detected unless the script opts
  into guarded values.
