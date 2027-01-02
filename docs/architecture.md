# How the engine works

The engine has two layers:

- **`engine.dll`** (`libengine.so` on Linux), built from `host/engine.cpp`.
  It owns everything stateful: the window and back buffer, input, the entity
  store, undo/redo, the console, scene and project files, 2D physics (Box2D),
  3D physics (Jolt), 3D rendering, audio, particles, sky and weather, script
  and extension DLL loading, export content protection and the MCP bridge.
  Its public surface is a flat C ABI declared in `host/engine.h`.
- **Nexa code** in `engine/` and `examples/`. `engine/api.nxa` is the only
  file that declares the `extern "C"` functions (in one `inline_cpp!` block)
  and wraps each one as a Nexa `eng_*` function. Everything else is plain
  Nexa built on those wrappers.

The editor, the players and every game script link against the same
`engine.lib`, so a script calls the same API the editor does and sees the
same state.

Nexa can't put structs in arrays, so the Nexa side reads and writes
entities through slot-indexed accessors (`ent_x(slot)`, `ent_set_x(...)`).
The `Entity` structs themselves live in `engine.dll`.

## Repository layout

```
host/                       native engine (C++17)
  engine.cpp                core: window, drawing, input, entities, scenes,
                            Box2D, files, DLL loading, projects, tilemap
  engine.h                  public C ABI shared by editor, players, scripts
  render3d.inl              editor 3D view: OpenGL (MSAA FBO) + software fallback
  render3d33.inl            OpenGL 3.3 path
  render3d_vk.inl           Vulkan path
  filament_bridge.cpp/.h    Filament renderer, built separately with MSVC
  filament_draw.inl, filament_load.inl
  filament_vertex.inl       vertex lighting, the look of older 3D games
  physics_jolt.inl          Jolt Physics for 3D scenes
  softbody.inl              soft bodies (jelly) in 3D scenes
  cloth.inl                 cloth in 3D scenes: flags, capes, curtains
  blueprint.inl             blueprint graph -> Nexa code generator
  blueprint_tools.inl       blueprint undo, clipboard, problem checks, MCP calls
  blueprint_catalog.inl     name, group and explanation of every blueprint node
  blueprint_menu.inl        what the Add Node menu lists and its search
  blueprint_nodes.inl, blueprint_own.inl
                            the project's own nodes: made, edited, built in
  blueprint_talk.inl        events and calls between blueprints and scripts
  blueprint_tidy.inl        lines a graph up
  blueprint_examples.inl    the ready-made example blueprints
  content_crypt.inl         export encryption (see docs/exporting.md)
  raycast.inl               raycasts for scripts
  save.inl                  saved games and the player's settings
  zones.inl                 trigger zones
  actions.inl               input actions and changing controls
  players.inl               players on one PC: split screen, devices, joining
  looks.inl                 looks: the colors of the whole 3D picture, Look Zones (math in look_math.h)
  fbx_model.inl             loads .fbx models (with ufbx)
  gltf_model.inl            loads .gltf and .glb models (with cgltf)
  shrink.inl                lighter copies of heavy pictures and models (with meshoptimizer)
  rig.inl                   skeletons, clips, clips from other files
  anim3d.inl, anim3d_api.inl
                            playing clips, state graphs, items on bones
  pose3d.inl                keyframes of objects in 3D scenes
  nav.inl                   navigation: nav area baking, A* paths, agents
  mcp_bridge.inl            localhost JSON bridge for AI agents
  text_edit.inl             script text buffer: selection, undo, clipboard, find
  build_errors.inl          compiler errors as script lines, marks and links
  script_search.inl         search through every script
  code_editor.inl           opens a script in VS Code or Cursor
  sfx.inl, sky.inl, environ.inl, particles.inl, fx.inl
  soft_draw.inl, present.inl
                            pixel drawing and showing frames, for every system
  engine_linux_2d.inl       Linux: the window's frames, shapes and pictures
  text_linux.inl            Linux: text (fontconfig + FreeType through Cairo)
  platform_linux.h, win32_compat_linux.h
                            Linux: X11 window, input, clipboard, file dialogs
  sound_linux.c, .h         Linux: miniaudio, which sfx.inl mixes into
  sound_win.c, .h           Windows: only miniaudio's decoders, for music
  shapes.inl                smooth lines and filled shapes on the 2D layer
  view_marker.inl           the X Y Z marker of a 3D view, as a lit shape
  platform_web.h, text_web.inl, cairo_web.h
                            web: page, input, text and pixel drawing
  web_export.inl            packs a game for the web and compiles its scripts
  jobs.h                    work on several threads, or on one in a browser
  filament_linux/           a header Google's Filament package leaves out
  player_launcher_linux.cpp Linux: starts libEyescirePlayer.so
engine/                     Nexa engine layer
  api.nxa                   extern "C" declarations + eng_* wrappers
  engine.nxa                umbrella include for apps
  script.nxa                slim include for game scripts and extensions
  color, rect, input, timing, draw, ui_canvas, shape3d, scene_util, theme
examples/
  editor.nxa                editor entry point (main() only)
  editor_body.nxa           the editor itself
  blueprint.nxa             blueprint editor
  gizmos.nxa                move, rotate and scale handles
  shrink.nxa                the question, preview and panel for lighter copies
  resize3d.nxa              corners, edges and sides to resize in 3D
  view_marker.nxa           the X Y Z marker of the 3D view
  runtime.nxa               2D player -> EyescirePlayer.dll
  player_launcher.nxa       EyescirePlayer.exe (loads the player DLL)
  player3d.nxa              EyescirePlayer3D.exe (std/gfx3d)
  smoke.nxa, ext_hello.nxa, dll_probe.nxa   samples and probes
docs/                       guides
mcp/eyescire_mcp.py         MCP server (stdio) for Cursor, Claude, etc.
export/web/                 web games: the page (index.html) and build.py, which builds the players
installer/                  setup.nxa (GUI installer), pack.nxa, test.py, VERSION
icons/                      editor icons, app icon, icon generators (Python)
fonts/                      Roboto, the font of the editor and of game UI (Apache License 2.0)
test/jolt-demo/             sample 3D project
templates/                  projects on the New Project screen (Third Person)
test/check_blueprints.py    builds every blueprint node and example
test/modern-ui/             UI skin experiments
third_party/                box2d, jolt, ufbx, cgltf, meshopt, stb, miniaudio, filament (submodule)
backup/                     snapshots from before the UI rework
build.cmd / build.sh        build for Windows / Linux
release.cmd                 assemble release\ from build\
installer.cmd               build EyescireSetup.exe from release\
```

`editor.nxa` contains only `main()`. NexaC only resolves names across
*included* files: anything defined in the main file is invisible to the
files it includes. That's why the editor body is a separate file.
