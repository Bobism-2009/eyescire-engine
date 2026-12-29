# Eyescire Engine

A 2D and 3D game editor and runtime in the spirit of Unity and Godot, written
in [Nexa](https://github.com/bobism-2009/Nexa-Lang) on top of a native C++
engine. You build scenes in the editor, write game logic as Nexa scripts or
visual blueprints, press Play, and export to Windows, Linux or the web.

Current version: **1.0-dev** (`installer/VERSION`), the work toward 1.0. What is
new is in [CHANGELOG.md](CHANGELOG.md).

## How it fits together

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
  physics_jolt.inl          Jolt Physics for 3D scenes
  blueprint.inl             blueprint graph -> Nexa code generator
  blueprint_tools.inl       blueprint undo, clipboard, problem checks, MCP calls
  content_crypt.inl         export encryption (see "Content protection")
  raycast.inl               raycasts for scripts
  fbx_model.inl             loads .fbx models (with ufbx)
  nav.inl                   navigation: nav area baking, A* paths, agents
  mcp_bridge.inl            localhost JSON bridge for AI agents
  text_edit.inl             script text buffer: selection, undo, clipboard, find
  build_errors.inl          compiler errors as script lines, marks and links
  script_search.inl         search through every script
  code_editor.inl           opens a script in VS Code or Cursor
  sfx.inl, sky.inl, environ.inl, particles.inl
  engine_linux_2d.inl, platform_linux.h, win32_compat_linux.h,
  player_launcher_linux.cpp Linux (X11 + Cairo + GLX) port
engine/                     Nexa engine layer
  api.nxa                   extern "C" declarations + eng_* wrappers
  engine.nxa                umbrella include for apps
  script.nxa                slim include for game scripts and extensions
  color, rect, input, timing, draw, ui_canvas, shape3d, scene_util, theme
examples/
  editor.nxa                editor entry point (main() only)
  editor_body.nxa           the editor itself
  blueprint.nxa             blueprint editor
  runtime.nxa               2D player -> EyescirePlayer.dll
  player_launcher.nxa       EyescirePlayer.exe (loads the player DLL)
  player3d.nxa              EyescirePlayer3D.exe (std/gfx3d)
  smoke.nxa, ext_hello.nxa, dll_probe.nxa   samples and probes
mcp/eyescire_mcp.py         MCP server (stdio) for Cursor, Claude, etc.
export/web/                 web player template (canvas + planck.js)
installer/                  setup.nxa (GUI installer), pack.nxa, VERSION
icons/                      editor icons, app icon, icon generators (Python)
test/jolt-demo/             sample 3D project
test/modern-ui/             UI skin experiments
third_party/                box2d, jolt, ufbx, stb, filament (submodule)
backup/                     snapshots from before the UI rework
build.cmd / build.sh        build for Windows / Linux
release.cmd                 assemble release\ from build\
installer.cmd               build EyescireSetup.exe from release\
```

`editor.nxa` contains only `main()`. NexaC only resolves names across
*included* files: anything defined in the main file is invisible to the
files it includes. That's why the editor body is a separate file.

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
3. Copies the C++ runtime DLLs and `icons\*.png`, and compiles the app icon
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
```

## Projects

A project is a folder with a `project.eye` manifest:

```
EYESCIRE_PROJECT 1
NAME Jolt Demo
START scenes/main.scene
SCENE scenes/main.scene
```

| Path | What it holds |
|------|---------------|
| `scenes/*.scene` | scenes |
| `prefabs/` | prefabs |
| `assets/` | images, models (.obj, .fbx), textures, sounds, fonts |
| `scripts/*.nxa` | game scripts (source of truth while editing) |
| `bin/` | compiled script DLLs |
| `extensions/<id>/` | plugin DLLs |
| `editor.cfg` | editor-only preferences (never shipped) |
| `game.cfg` | runtime preferences written at export |
| `splash.cfg` | splash screen layers |

**New Project** on the start screen shows the templates as cards, with All /
2D / 3D filters and a search box. The panel on the right shows the chosen
template, a project name, and the folder to create it in; the project goes in
`<folder>\<name>`, and Create stays off while the name is invalid or a
project already exists there.

| Template | What you get |
|----------|--------------|
| Empty 2D (`empty`) | a blank 2D scene |
| Empty 3D (`empty3d`) | a 3D scene with a camera, sun, day sky, floor and one cube |

The MCP `create_project` call also takes the sample templates `topdown` and
`3d`. Template pictures are `icons/tpl_*.png`, made by
`python icons/make_template_previews.py`.

### Scene format

Scenes are line-based UTF-8 text, currently **version 9**:

```
EYESCIRE_SCENE 9
NEXT_ID 11
GRAVITY 0 2940
PPM 150
CLEAR r g b
FOV 60
SKY day|sunset|night|solid|live|custom f0|f1|...|f5
RENDER 3D                     (3D scenes only)
...environment lines...
ENTITY id|name|kind|x|y|w|h|r|g|b|sprite|text|script|parent|rot|...
```

Each `ENTITY` line holds every entity field, separated by `|` (escaped
inside strings). The fields cover:

- **Transform:** parent, z/depth, x/y rotation
- **Physics:** body type, density, friction, restitution, gravity scale, CCD.
  2D and 3D physics run in fixed 1/60 s steps with smoothing in between, so a jump
  is the same height at any frame rate
- **Rendering:** model, lights, PBR texture maps and material values,
  sprite animation
- **UI:** button colors and states, font, alignment
- **Audio and particles:** sound, particle emitter
- **Scripting:** public script variables

`engine_scene_save` in `host/engine.cpp` is the reference for field order.
Older versions still load.

## The editor

- **Toolbar:** select, move, rotate and scale tools; local/world space; grid
  snapping; Play / Pause / Stop.
- **Hierarchy:** entities and their parent/child tree. Supports multi-select
  (Ctrl+click) and box select.
- **Viewport:** 2D, or 3D with gizmos. Play runs in its own tab, so you can
  switch back to the scene view.
- **Inspector:** per-kind properties, physics, lights, materials, audio,
  particles, UI styling, and a script's public variables.
- **Undo:** Ctrl+Z / Ctrl+Shift+Z (or Ctrl+Y) cover objects and the scene
  settings (sky, clouds, weather, fog, wind, shadows, gravity, day and
  night). A slider drag or a typed value is one step.
- **Safe saving:** scenes, scripts, blueprints, prefabs and project files are
  written to a temporary file and swapped in whole, so a crash or a full disk
  keeps the last good copy. A save that fails says why in the console.
- **Project panel:** scenes, prefabs, assets, scripts and blueprints, with a
  built-in script editor.
- **Script editor:** select by dragging, Shift+click, Shift+arrows,
  double-click (word) or triple-click (line), then Ctrl+C / X / V. Ctrl+A
  selects all, and Ctrl+Left / Right moves by word. Ctrl+Z and Ctrl+Y (or
  Ctrl+Shift+Z) undo and redo a word, paste or line at a time. Ctrl+F finds
  and Ctrl+H replaces, with match case and whole words; F3 / Shift+F3 (or
  Enter) step through the matches. Tab and Shift+Tab indent the selected
  lines, and Ctrl+/ comments them in or out. Ctrl+G goes to a line, and the
  bracket at the cursor is highlighted with its partner (red when it has
  none). When a build fails, click an error in the console to open the
  script on that line; the error is underlined there until the line changes,
  with its message on hover. Ctrl+Shift+F searches every script and
  extension of the project in the Search tab. "Open in VS Code" and "Open in
  Cursor" (when installed) open the script there at the same line, and what
  another program saves is loaded again here. If both have changes you pick
  one; saving first keeps the other version as `<name>.outside`. The Edit menu and the toolbar
  arrows act on the script while one is open.
- **Settings:** display, VSync, anti-aliasing, renderer, post-processing,
  reflections, UI scale, autosave, extensions.
- **Loading and building in the background:** scripts build on worker
  threads, up to four at once, while the editor keeps drawing. Textures and
  trees load in the background too, and appear once they are ready.
  Compiled Filament materials are kept in
  `%LOCALAPPDATA%\Eyescire\shader-cache`, so only the first 3D scene after
  a new `filament_bridge.dll` compiles them. Deleting that folder is safe.

### 3D

To render a scene in 3D, select nothing, then set **Rendering** to **3D** in
the Inspector.

- The editor draws the 3D view inside `engine.dll`, using OpenGL with a
  software fallback, or Filament when `filament_bridge.dll` is present.
- Play and 3D exports run through `EyescirePlayer3D.exe`.
- The 2D layout is the front view, and x/y stay Box2D's physics plane. In 3D
  scenes, Jolt takes over physics.
- Every entity has **Z** (px into the screen) and **Depth**.
- **Right-click > Create > 3D Object** adds:
  - shapes: Cube, Sphere, Cylinder, Capsule, Model (.obj or .fbx)
  - lights: Directional, Point, Spot, Ambient
  - reflection & water: Mirror, Reflection Probe, Water
- **Models** can be `.obj` or `.fbx`. An `.fbx` keeps its materials' colors and
  pictures (color, normal, roughness, metallic), several materials included.
  - Pictures saved inside the file work as they are. Separate ones are found
    beside the model or in a `textures` folder; importing copies them to
    `<model>.fbm` next to the model, and exported games include them.
  - Mesh hitboxes follow the model's shape.
  - Not supported: animations (a character stands in the pose it was saved
    in), see-through and glowing materials, and `.psd`, `.tif` or `.dds`
    pictures. The Console names any picture that couldn't be found.
- Navigation:
  - Hold the right mouse button to look around, with WASD/QE to fly
    (Shift is 4x). The wheel changes the fly speed while flying; a small
    pill shows the new speed in m/s for a moment.
  - Alt+drag orbits, middle-drag pans, the wheel zooms, and F frames the
    selection.
  - Ctrl+drag moves the selection in depth.
- Scenes can use skyboxes (built-in or a custom cube), a live sky, a
  day/night cycle, rain and snow.
- **Glow (emissive materials)** (Filament only, Inspector > Glow): a glow
  color and a strength from 0 to 10x for any 3D object. Past 1x the glow
  feeds bloom. **Cast light** adds a point light in the glow color at the
  object's center, and a **Glow Map** limits the glow to the map's bright
  parts. Scripts can drive it with `ent_set_emissive`, `ent_set_emissive_color`
  and `ent_set_emissive_light` (and the matching getters).
- **Post-processing** (Filament only, Settings > Graphics): bloom, ambient
  occlusion, color grading (tone mapper, exposure, contrast, saturation,
  vignette) and the anti-aliasing type (MSAA, FXAA or TAA). These are project
  settings: Play and exported games use them too. Every effect starts off.
  The 2D UI and HUD are drawn in a separate Filament view, so post-processing
  never changes them.
- **Surface detail** (Filament only, Inspector > Materials > Surface). Pick
  a built-in surface (brick, stone, cobblestone, concrete, plaster, wood,
  tiles, metal, rusty metal, rock, fabric or gravel) and the engine draws
  its color, bumps, shine, ambient occlusion and height for you; Tiling sets
  how many times it repeats on each face. **Depth** makes grooves and gaps
  sink in as the camera moves, with small shadows from the sun (parallax);
  it also works on your own Height map. **Wear** adds dirt in the cracks,
  chips, stains, moss or rust, and **Tint** recolors the surface with the
  object's color. Your own AO map now darkens only the light from the sky
  and the room, not direct sunlight. Scripts: `ent_set_surface(slot,
  "brick")`, `ent_surface`, `ent_set_surface_depth`, `ent_set_surface_wear`,
  `ent_set_surface_tint`; MCP: `surface`, `surface_depth`, `surface_wear`,
  `surface_tint`. The front and back faces of a cube now map textures
  upright like the sides.
- **Reflections** (Filament only). How shiny a surface looks comes from its
  Roughness and Metallic (Inspector > Materials), and plain objects now use
  those too.
  - **Sky reflections** and **screen-space reflections** are switches in
    Settings > Graphics > Reflections. Both start off.
  - A **Reflection Probe** captures the scene around it when the scene loads,
    and again when you press **Bake** in its Inspector (or call
    `refl_probe_bake()` from a script). Shiny surfaces then reflect that
    capture instead of the sky. Only the first probe in a scene is used, and
    it is invisible in Play.
  - A **Mirror** is a framed pane whose front (+Z) face shows a live
    reflection. At most four mirrors on screen get one, nearest first; any
    others show the sky or probe.
- **Water** (Filament only). Create > 3D Object > Water makes a pool whose top
  face is the surface. It moves in slow swells with fine ripples on top,
  shows a live reflection that the ripples bend, and glints in the sun. The
  object's Color is the water color; Inspector > Water sets Clarity (murky to
  clear), Waves, Wave speed, Flow and its Direction. Scripts can change them
  while the game runs (`ent_set_water_waves`, `ent_set_water_clarity`,
  `ent_set_water_speed`, `ent_set_water_flow`, `ent_set_water_flow_dir`).
  You can see into it: the bottom and anything under the surface show
  through, bent by the waves, and fade to a **Deep color** the further you
  look through the water, so shallows stay clear and deep water darkens.
  Sunlight under the water makes moving light patterns (caustics) on the
  bottom and on submerged objects, which take the water's tint and darken
  with depth; walls, rocks and hulls just above the surface catch a faint
  dancing light thrown back off the water. Inspector > Water sets **See (m)**
  (how far you can see through it), **Caustics**, **Bend** and the Deep color;
  scripts use `ent_set_water_visibility`, `ent_set_water_caustics`,
  `ent_set_water_bend` and `ent_set_water_deep_color`, and MCP the
  `water_visibility`, `water_caustics`, `water_bend` and `water_deep_r/g/b`
  fields. **Clear water** (a switch at the top of Inspector > Water) draws it
  as clear as it goes without touching those sliders, so turning it off
  brings their look back; scripts use `ent_set_water_clear` /
  `ent_water_clear`, MCP the `water_clear` field. **Foam** gathers along shores and round anything standing in the
  water, whitens the crests of choppy waves and trails downstream behind
  rocks and posts when the water flows; **Foam width** sets how far from the
  shore it reaches, and **Wet shore** darkens and glosses the ground and
  walls just above the waterline (scripts: `ent_set_water_foam`,
  `ent_set_water_foam_width`, `ent_set_water_wet_shore`; MCP: `water_foam`,
  `water_foam_width`, `water_wet_shore`). Turn on **Ocean** for sea waves
  instead of pond swells: sharp-peaked swells with wide troughs that roll
  toward the **Wind** direction, whitecaps on the steepest crests, and a
  **Wave size** from short chop (about 4 m between crests) to long rolling
  swells (about 120 m); Waves sets how high. A big sea keeps its detail up
  close and calms smoothly toward the horizon, and the waves shrink and slow
  where the water is shallow, so a beach is calm while open water is rough
  (the box's own floor does not count, only terrain and things standing in
  the water, so a thin box makes an open sea). `water_height_at(slot, x, z)`
  gives the moving surface's scene y under a point, the same waves that are
  drawn, for floating things (scripts: `ent_set_water_ocean`,
  `ent_set_water_wind`, `ent_set_water_wave_size`; MCP: `water_ocean`,
  `water_wind`, `water_wave_size`, and `get_entity` with `probe_x`/`probe_z`
  returns `water_y`). Dynamic 3D physics bodies float: they bob, roll and
  pitch on the waves that are drawn, drift with the Flow and an ocean's
  wind, and are slowed by the water, so heavy things sink at a walking pace
  and settle on the bottom. Inspector > Physics sets **Buoyancy** (0 ignores
  water, 100 floats about half under like wood, 200 very floaty; a higher
  Density sinks it) and **Water drag** (scripts: `ent_set_buoyancy`,
  `ent_set_water_drag`, and `ent_in_water` / `ent_water_depth` to ask
  whether and how deep something is in the water; MCP: `buoyancy`,
  `water_drag`, and `get_entity` reports `water_depth`). Things that fall
  in throw up spray and leave a foam patch and a spreading ring; things
  moving or bobbing at the surface trail rings behind them, and rain dots
  the water with small drop rings. Inspector > Water sets **Splashes** and
  **Ripples** (0 turns each off; scripts: `ent_set_water_splashes`,
  `ent_set_water_ripples`, and `water_splash(x, z, strength)` to make one
  anywhere; MCP: `water_splashes`, `water_ripples`, and `water_splash_at`
  with `"x,z,strength;..."`). Water shares the
  four live reflections with mirrors; without one it reflects a flat sky.
- **Grass and rocks** (Filament only). Turn on Inspector > Scatter on a cube or
  cylinder and its top face fills with real 3D grass blades and generated
  rocks. Grass has Density, Height, Flowers (a mix of wildflowers) and Dry
  (straw-colored blades); rocks have Density and Size and cast shadows.
  - **Paint in the view** turns on a brush: drag on the surface in the 3D view
    to add or erase grass or rocks, with a size and strength. **Fill** and
    **Clear** set a whole layer at once. An unpainted surface is covered
    everywhere; once painted, things grow only where you painted. Painting
    can be undone and is saved with the scene.
  - Grass sways in the scene's **Wind** (Inspector with nothing selected >
    Wind: Strength and Direction), and is pushed aside and flattened by
    moving objects standing in it (anything with a script or a non-static
    body), nearest eight first.
  - Grass is drawn in detail near the camera and with fewer, wider blades
    farther out, to about 200 units away.
  - Scripts can change all of it while the game runs: `ent_set_scatter`,
    `ent_set_grass_density`, `ent_set_grass_height`, `ent_set_grass_flowers`,
    `ent_set_grass_dry`, `ent_set_rock_density`, `ent_set_rock_size`,
    `ent_scatter_fill`, `scatter_paint`, `set_wind_strength`, `set_wind_dir`.
- **Trees, bushes and ferns** (Filament only). The engine grows them itself;
  there is nothing to import.
  - **Single plants**: Create > 3D Object > Nature > Tree, Bush or Fern. Each
    appears at its natural size, standing on the surface you clicked.
    Inspector > Tree sets the **Species** (Oak, Pine, Birch, Bush, Fern),
    **Look** (four shapes per species) and **Leaves** (0-100%). Scale the box
    to make a plant bigger or smaller.
  - **Forests**: Inspector > Scatter > Trees on a cube or cylinder sets how
    dense the **Trees** and the **Bushes** (bushes and ferns) are, their
    **Size**, and their **Kind**: Mixed grows stands of oak, pine and birch;
    Broad, Pine or Birch grows only that species. The brush paints the
    Trees and Bushes layers like grass and rocks, with Fill and Clear.
  - **Distance**: plants are drawn in full detail close to the camera, then
    with fewer branches, then as flat cards (billboards) far away, and blend
    smoothly between these levels. Large forests stay fast.
  - **Wind**: leaves and branches sway in the scene's Wind.
  - **Season** (Inspector with nothing selected > Season, 0-99): spring
    green, summer, autumn colors with falling leaves, then bare winter
    branches (pines stay green). Snow weather whitens their tops.
  - **Collision**: trunks of oaks, pines and birches are solid in Play, both
    single trees and forest trees. Leaves, bushes and ferns can be walked
    through.
  - Scripts: `ent_set_tree_species`, `ent_set_tree_look`,
    `ent_set_tree_leaves`, `ent_set_forest_trees`, `ent_set_forest_bushes`,
    `ent_set_forest_size`, `ent_set_forest_kind`, `ent_forest_painted`,
    `set_season` (and the matching getters). `ent_scatter_fill` and
    `scatter_paint` take layer 3 for trees and 4 for bushes. MCP: the
    `tree_*` and `forest_*` fields of `update_entity`, and `season` in the
    scene settings.
- **Bounce light for indoor scenes** (Filament only). Create > 3D Object >
  Light Probe Volume and fit the box around a room (loosely is fine). Probes
  in a grid look around the room, so inside it light bounces off sunlit
  floors, walls and glowing (emissive) objects, several bounces deep, and sky
  light only comes in through windows and other openings. Probes that end up
  inside a wall are left out and probes do not light what they cannot see, so
  light does not leak through walls into the next room. Walls and roofs that
  touch a volume also cast sun shadows (thin slabs elsewhere are still treated
  as floors that cast none).
  - Inspector > Bounce Light: **Strength** (0-300%), **Baked** or **Live**,
    **Detail** (Coarse, Normal, Fine probe spacing) and **Probes** shown in
    the editor while the volume is selected.
  - **Baked**: worked out once, nearest room first (about 10-15 s for a room;
    the old light stays up while a change re-bakes). The editor re-bakes by
    itself when the room changes. The result is saved next to the scene as
    `<scene>.light` and ships with an export, so a game opens with its light
    ready and starting Play costs nothing.
  - **Live**: keeps updating near whatever changed (a moving light, a door, a
    glowing object), close to the camera first; a still scene costs about
    1-2 fps.
  - Up to 16 volumes at a time, each up to 32 probes a side (4096 probes).
    The volume is invisible in Play; the editor draws its outline, its probes
    and a diamond at its center to select it by.
  - Scripts: `gi_bake`, `ent_gi_progress` (0-100), `ent_set_gi_strength`,
    `ent_set_gi_live`, `ent_set_gi_detail`, `ent_set_gi_show` (and the matching
    getters). MCP: `eyescire_bake_light_probes`, the `gi_*` fields of
    `update_entity` and `gi_progress` on entities.
- **Volumetric fog and light beams** (Filament only). Inspector (nothing
  selected) > Volumetric Fog > On. Fog fills the air between the camera and
  the scene: sunlight through windows, gaps and trees shows as beams, lamps
  and spot lights (and the lights of glowing objects) get a halo, and ground
  fog settles in low places.
  - **Haze** (even fog everywhere), **Ground fog** and **Fog height** (fog
    that thins with height above the floor), **Floor** (where ground fog
    sits, in units from the top of the biggest ground object), **Light** (how
    much light the fog scatters, 0-300%), **Sun beams** (how much brighter
    looking towards the sun and lamps), **Patchy** (breaks the fog into
    drifting patches that move with the wind), **Reach** (how far it goes)
    and the fog's color.
  - Indoors the fog takes its sky light from Light Probe Volumes, so a
    closed room's fog stays dark apart from the light coming in.
  - While it is on, rain and snow add haze, and with day and night on,
    mornings are misty.
  - **Fog Volume** (Create > 3D Object > Probes & Water): a box of fog with
    soft edges, colored by the entity color. Inspector > Fog sets its
    **Density** and **Soft edge**. It works whether or not the scene fog is
    on. The editor draws its outline and a diamond to select it by.
  - Project Settings > Volumetric Fog sets the quality (Low, Medium, High).
    Medium costs a few fps.
  - Scripts: `set_fog_volumetric`, `set_fog_haze`, `set_fog_ground`,
    `set_fog_height`, `set_fog_floor`, `set_fog_color`, `set_fog_light`,
    `set_fog_beams`, `set_fog_patchy`, `set_fog_reach`, `ent_set_fog_density`,
    `ent_set_fog_edge` (and the matching getters). MCP: the `vfog_*` scene
    settings, the `fog_density` and `fog_edge` fields of `update_entity`, and
    `fog_quality` in the project settings.
- **Shadows** (Filament only). Sun shadows have soft edges: sharp where an
  object meets the ground, softer as the shadow stretches away from it.
  - Inspector (nothing selected) > Shadows: **Softness** (100% is natural),
    **Distance** (how far from the camera shadows reach, in meters; they fade
    out before it), **Contact** shadows (small shadows where things touch,
    like a ball on the floor or a box on a table) and their **Contact reach**.
    Contact shadows show on regular objects, not on grass or trees.
  - Inspector > Light > **Shadows**: Auto (the first sun casts shadows, lamps
    do not), Off or On, and the light's own **Softness**. Point and spot
    lights can cast shadows too; only the shadowed lamps nearest the camera
    keep them.
  - Project Settings > Shadow Quality: Low (hard edges, 1 lamp shadow),
    Medium (soft edges, 3 lamps) or High (sharper up close, 6 lamps). Medium
    costs a few fps.
  - Scripts: `set_shadow_softness`, `set_shadow_distance`,
    `set_contact_shadows`, `set_contact_shadow_reach`, `ent_set_light_shadow`,
    `ent_set_light_softness` (and the matching getters). MCP: the `shadow_*`
    scene settings, the `light_shadow` and `light_soft` fields of
    `update_entity`, and `shadow_quality` in the project settings.
- **Trail 3D** (Filament only). Leaves a ribbon or tube behind a moving
  object, or draws a straight beam such as a laser.
  - Create > 3D Object > Trail 3D. Right-click an object first to put the
    trail under it at its center, so it follows the object (movement from
    physics, scripts and Motion animations all count).
  - Inspector > Trail: **Presets** (Sword slash, Rocket smoke, Laser, Magic,
    Tire marks); **Type** (Trail, or Beam); **Shape** (Ribbon facing the
    camera, Flat across the object's up axis, or a round Tube); **Width**
    and **End width** (over 100% widens, like smoke); **Life** and **Min
    speed** (slower lays no new trail, so it shows only while moving); a
    beam's **Length** or **Target** (the name of the object it ends at;
    without one it points along the object's +X); **Glow** (adds light and
    feeds bloom); **Soft edges**; **Lit by scene**; and the **End color** and
    **End opacity** it fades to. The object's Color is the head color.
  - Scripts: `ent_trail_preset`, `ent_set_trail_shape`, `ent_set_trail_beam`,
    `ent_set_trail_life`, `ent_set_trail_width`, `ent_set_trail_end_width`,
    `ent_set_trail_end_color`, `ent_set_trail_glow`, `ent_set_trail_lit`,
    `ent_set_trail_min_speed`, `ent_set_trail_soft`, `ent_set_trail_length`,
    `ent_set_trail_target`, `ent_trail_clear` (and the matching getters).
    MCP: create kind `trail3d`, and the `trail_*` fields of `update_entity`
    (`trail_preset`, `trail_clear` and the settings above).
- **Terrain** (Filament only). Hills, mountains and valleys over a large box
  (100 x 100 m to start; the box height is the tallest hill). It is solid
  for physics, and the FPS player walks on it.
  - Create > 3D Object > Nature > Terrain. It starts as generated hills with
    grass on them.
  - Inspector > Terrain > Generate: **Style** (Hills, Mountains, Plateaus,
    Valleys, Island, Flat), **Roughness**, **Hill size**, **Erosion** (water
    cut gullies), **New seed** and **Generate**. Generating replaces the
    hills and clears the paint.
  - **Sculpt & paint**: pick a tool, then drag on the ground in the 3D view.
    Raise, Lower, Smooth, Flatten (holds the height where the stroke
    started), Noise, Erode and Path (a smooth track that follows the land).
    Shift smooths and Ctrl turns Raise into Lower. Paint Grass, Dirt, Rock,
    Sand or Snow, or Auto to go back to the rules. **Brush size** (meters)
    and **Strength**.
  - **Ground rules** cover the terrain until you paint: rock on slopes
    steeper than **Rock slope**, sand below **Sand below**, snow above
    **Snow above**, and **Dirt** patches in the grass. Layers meet with a
    natural, broken edge.
  - **Layer pictures**: give any layer your own picture in place of its
    built-in look. **Picture size** is how many meters one copy covers;
    cliffs take the picture from the side, so it does not stretch.
  - **Detail**: 65, 129, 257 or 513 points a side. Far parts of the terrain
    draw with fewer triangles, so even 513 stays quick.
  - Inspector > Grass, rocks, trees: grass grows on grass and dirt, rocks
    and trees on the ground (no trees on steep slopes); paint and density
    work as on a cube's top.
  - Heights, paint and settings are saved with the scene; undo and
    duplicate keep them.
  - Scripts: `terrain_generate`, `terrain_height_at` (the ground's y under
    an x, z), `terrain_find`, `terrain_brush` and `terrain_stroke` (sculpt or
    paint from a script), `terrain_fill`, `ent_set_terrain_style`,
    `ent_set_terrain_seed`, `ent_set_terrain_rough`, `ent_set_terrain_scale`,
    `ent_set_terrain_erode`, `ent_set_terrain_rock_slope`,
    `ent_set_terrain_sand`, `ent_set_terrain_snow`, `ent_set_terrain_dirt`,
    `ent_set_terrain_tile`, `ent_set_terrain_detail`, `ent_set_terrain_tex`
    (and the matching getters). MCP: create kind `terrain`; the `terrain_*`
    fields of `update_entity`, including `terrain_generate`, `terrain_fill`
    and `terrain_brush` (dabs as `tool,x,z,radius,strength;...`); and
    `probe_x` / `probe_z` on `get_entity` to read the ground height.
- **Live sky and clouds** (clouds and the sun, moon and stars need
  Filament; the other renderers show the sky's colours). The sky's colour
  comes from where the sun is: blue by day, orange and purple round sunset,
  dark blue with stars and the moon at night. It follows the scene's sun,
  or the time of day when the day/night cycle is on.
  - Inspector (nothing selected) > Sky > **Live**, or Scene settings > Sky >
    Live. If the cycle is off and the sun is below the horizon (as the 3D
    starter's low sun is), the sun is moved up to mid-afternoon first.
  - **Cover** (how much of the sky), **Density** (thin and wispy to solid
    and grey), **Height** (the cloud base, in meters), **Speed** (how fast
    they drift with the scene's wind), **Change** (how much the cover forms
    and breaks up by itself over a few minutes), **Shadows** (cloud shadows
    passing over the ground, grass and trees), **Moon** (phase, 50 full; -1
    goes through the phases over eight days) and a **Red / Green / Blue**
    tint for the clouds.
  - **Clouds**: Flat (one cloud layer, the cheapest), 3D (raymarched heaps
    with dark bases and sunlit tops) or 3D High (more steps, finer detail).
  - Rain and snow bring a grey overcast over a few seconds and dim the sun;
    clearing weather lets the clouds break up again. With the cycle on, the
    sun crosses the sky from east to west and the moon lights the night.
  - Saved with the scene. Scripts: `set_sky_live`, `set_cloud_cover`,
    `set_cloud_density`, `set_cloud_height`, `set_cloud_speed`,
    `set_cloud_tint`, `set_cloud_quality`, `set_cloud_change`,
    `set_cloud_shadows`, `set_moon_phase` (and the matching getters, or
    `cloud_get` / `cloud_set` by index). MCP: `update_scene_settings` with
    `sky` 5 and the `cloud_*` and `moon_phase` fields, plus `day_cycle`,
    `day_time`, `day_length`, `day_paused`, `weather` and
    `weather_intensity`.
- **Weather** (surfaces, storms and the bolt need Filament). Inspector
  (nothing selected) > Weather: **Clear**, **Rain** or **Snow** and how
  hard. The editor shows the settled look; in Play it builds up and wears
  off over time.
  - Rain wets everything it falls on: porous stuff darkens and everything
    turns glossy, water runs down walls in streaks, and **Puddles** collect
    on upward faces, reflecting the scene, with rings where drops land.
    When the rain stops, things dry and the puddles shrink.
  - Snow settles on whatever faces up, in drifts, and builds up to
    **Snow max**; it melts (leaving things wet) when the snow stops.
    Grass, rocks and trees darken in the rain and whiten in the snow.
  - **Shelter**: roofs and overhangs keep the rain and snow off what is
    under them (the drops stop on the roof), with the dry patch moved
    downwind.
  - **Speed** (how fast things wet, puddle, gather snow, dry and melt),
    **Storms** (lightning in heavy rain: a bolt, a flash that lights the
    scene and the clouds, thunder later the further away it is), **Gusts**
    (bursts of wind that slant the rain and snow and shake the plants),
    **Haze** (rain and snow hiding the distance), **Sounds** (rain, wind and
    thunder, made by the engine) and a **Lightning** button to strike now.
  - **Cycle**: the weather changes by itself in Play every **Change every**
    seconds or so, between clear, cloudy, rain and storms (snow in the
    winter season), easing from one to the next.
  - Saved with the scene. Scripts: `set_weather_puddles`,
    `set_weather_snow_max`, `set_weather_speed`, `set_weather_storms`,
    `set_weather_gusts`, `set_weather_cycle`, `set_weather_cycle_seconds`,
    `set_weather_shelter`, `set_weather_haze`, `set_weather_sounds` (and the
    matching getters, or `weather_setting_get` / `weather_setting_set` by
    index), `weather_lightning()`, and `weather_now()`,
    `weather_now_intensity()` and `puddles_now()` for what the weather is
    doing this moment. MCP: `update_scene_settings` with `weather_puddles`,
    `weather_snow`, `weather_speed`, `weather_storms`, `weather_gusts`,
    `weather_cycle`, `weather_cycle_seconds`, `weather_shelter`,
    `weather_haze`, `weather_sounds` and `lightning: 1`; the reply also has
    `weather_now`, `weather_now_intensity`, `puddles_now`, `wetness_now`
    and `snow_now`.
- **Glass** (Filament; the other renderers show it as a see-through
  tint). Inspector > Glass on any 3D shape: it shows what is behind it, bent
  by the glass, with reflections that grow toward the edges; the object's
  colour tints it. **Frost** goes from clear to a soft, milky blur, **Bend**
  sets how much it bends what is seen through it (a glass ball is a lens),
  **Tint** how strongly the colour shows. The edges of a pane look green,
  as thick glass does. Out in the rain, drops bead on it and run down it.
  - **Breakable** (cubes; the thinnest side is the thickness): while
    playing, hits from physics objects crack it (lines out from the point,
    joined by rings, and a crushed spot where it was hit) and, hard enough
    or after enough cracks, shatter it. The pieces are physics bodies, small
    near the hit and larger further out. Pieces near the hit fly on, and
    some at the edges hang on for a moment before they drop; whatever broke
    it carries on through. The pieces clink as they land, then shrink away.
    A falling glass block breaks when it lands. Shatter, crack and clink
    sounds are made by the engine.
  - **Strength** (at 50 a 1 kg ball at about 11 m/s shatters it; slower or
    lighter hits crack it), **Shards** (how many pieces) and **Pieces stay**
    (seconds, 120 = forever). Playing again starts with whole glass.
  - Saved with the scene. Scripts: `ent_set_glass`, `ent_set_glass_frost`,
    `ent_set_glass_bend`, `ent_set_glass_tint`, `ent_set_glass_breakable`,
    `ent_set_glass_strength`, `ent_set_glass_shards`,
    `ent_set_glass_stay` (and the getters, or `ent_glass_get` /
    `ent_glass_set` by index), and while playing `glass_hit(slot, x, y, z,
    power)` (power in percent of what it takes: 100 or more shatters, less
    cracks), `glass_break`, `glass_repair`, `glass_broken`, `glass_damage`
    and `glass_shard_count`. MCP: `update_entity` with `glass`,
    `glass_frost`, `glass_bend`, `glass_tint`, `glass_breakable`,
    `glass_strength`, `glass_shards`, `glass_stay`, and `glass_hit` (with
    `hit_x`, `hit_y`, `hit_z`), `glass_break: 1` and `glass_repair: 1`; the
    entity also reports `glass_broken` and `glass_damage`.
- **Navigation (pathfinding)**, 2D and 3D. Add > Navigation > **Nav Area**:
  a box; everything solid inside it (Static or Kinematic bodies, terrain,
  tree trunks, glass) is baked into where an agent can walk, shown in
  green. In 3D that means floors with enough headroom, stairs no taller
  than **Step height** and slopes up to **Max slope**; agents keep **Agent
  radius** away from walls. **Fit to scene** sizes the box over every
  solid; it rebakes by itself a moment after something moves in the
  editor, and **Update while playing** rebakes during Play too. Areas are
  axis-aligned (their rotation is ignored).
  - **Waypoint** (Add > Navigation): a named spot, dropped on the surface
    under the mouse.
  - **Agents:** Inspector > Navigation > **Make it walk** on any object.
    **Speed**, **Turn speed**, **Stop within**, **Steer round others**
    (agents slow and sidestep instead of walking into each other),
    **Face where it walks**, **Follow** (an object's name), **Route**
    (waypoint names, comma separated; **Add waypoint** makes one and adds
    it), **Loop** / **Back and forth** / **Once**, **Wait at each** and
    **Start when Play starts**. Dynamic rigidbodies are steered by velocity
    (gravity still pulls, and they hop up steps); anything else is placed
    on the ground. Selected agents show their route; during Play the
    editor draws every agent's path.
  - Scripts: `nav_move_to(slot, x, y, z)` (2D: x, y), `nav_follow`,
    `nav_patrol`, `nav_wander(slot, radius_m)`, `nav_stop`,
    `nav_status` (0 idle, 1 moving, 2 arrived, 3 as near as it can get,
    4 no way there), `nav_arrived`, `nav_moving`, `nav_take_event`
    (1 arrived, 2 failed), `nav_distance_left`, `nav_route_index`;
    `nav_find_path` with `nav_path_x/y/z`, `nav_nearest_point`,
    `nav_random_point` and `nav_rebuild`; `ent_set_nav` for the settings.
    Blueprints: Move To, Follow, Patrol, Wander, Stop Moving, On Arrived
    and Nav Status (an order in Init with no entity goes to every object
    using that blueprint). MCP: `eyescire_navigation` (info, rebuild, path,
    nearest, random, fit, move_to, follow, patrol, wander, stop, status)
    and `update_entity` with the `nav_*` fields. Not in web exports yet.
- **Senses (AI sight and hearing)**, 2D and 3D. Inspector > Senses >
  **Give it senses** on any object. **Watch for** takes names, comma
  separated; a name also matches names that start with it ("Player"
  matches "Player 2").
  - **Sight:** it sees a watched object inside its view cone (**View
    angle**, **Sight range**) when nothing solid is in the way (walls,
    terrain, tree trunks; glass does not hide anything). Within 1 m it
    notices in any direction. It grows sure over **Notice time**, faster
    up close.
  - **Hearing:** it hears watched objects moving (faster is louder;
    sneaking under 0.6 m/s is silent), sounds that start playing nearby,
    and noises from scripts and blueprints. Walls halve how far a noise
    carries. **Hearing** scales it (100% normal).
  - **States:** calm, suspicious, alert (sees its target), searching
    (lost it, or checking a noise, for **Search time** seconds).
  - **Reaction:** **Nothing** only raises events. **Chase** goes after
    what it sees; where it lost it or heard something, it looks round,
    then goes back to its route or follow. **Flee** runs from what it sees
    or hears, then goes back. Both walk as a nav agent, so they need a Nav
    Area.
  - In the editor the selected object shows its cone (yellow) and how far
    it hears footsteps (blue); neither shows in Play.
  - Scripts: `sense_state`, `sense_can_see`, `sense_awareness` (0..100),
    `sense_target`, `sense_last_x/y/z`, `sense_take_event` (1 seen,
    2 lost, 3 heard), `make_noise(x, y, z, radius_m)`; `ent_set_sense`
    and `ent_set_sense_watch` for the settings. Blueprints: On Sense (seen,
    lost, heard, who), Senses and Make Noise. MCP: `update_entity` with
    the `sense_*` fields, and `eyescire_navigation` actions `senses` and
    `noise`.
- **Game UI layout**, 2D and 3D. UI is designed on a 1280 x 720 canvas. On
  screen the canvas always stays 720 units tall, so text keeps its size:
  wider screens get more room across, narrower ones less.
  - **Anchors** (Inspector > Layout): **Across** Left / Center / Right /
    Stretch and **Down** Top / Middle / Bottom / Stretch say where an
    element stays when the screen (or its parent panel) is wider or
    narrower than designed. Stretch grows it with the parent. Older
    scenes and new elements get anchors from where they sit (by thirds;
    an element spanning most of its parent stretches).
  - **Screen preview:** the button at the top right of the UI tab previews
    16:9, 16:10, 4:3, 21:9 and a 9:16 phone. Yellow marks show each
    selected element's anchor.
  - **Panel layouts:** a panel's **Children** can be **Free** (placed by
    hand), **Row**, **Column** or **Grid** (**Columns**), with
    **Spacing**, **Padding**, **Align** start / center / end and **Fill
    across**. Children are placed in depth order; hidden ones leave no gap.
    Elements a layout places can't be dragged; change the panel instead.
  - **Scroll:** a panel with **Scroll** on clips its children and scrolls
    them with the mouse wheel (a Row panel scrolls sideways), with a thin
    scrollbar.
  - The desktop 2D player and web exports show the game at 16:9 with bars,
    so anchors only change things in the 3D player, which fills the
    window. Layouts and scrolling work everywhere.
  - Scripts: `ui_rx/ry/rw/rh(slot)` (the rect on screen, in canvas units),
    `ent_ui_layout` / `ent_set_ui_layout(slot, which, v)` (0 anchor across,
    1 anchor down, 2 layout, 3 spacing, 4 padding, 5 align, 6 columns,
    7 fill, 8 scroll), `ui_scroll_y` / `ui_set_scroll_y` / `ui_scroll_max_y` (and `_x`).
    MCP: `update_entity` with `ui_anchor_x/y`, `ui_layout`, `ui_gap`,
    `ui_pad`, `ui_layout_align`, `ui_columns`, `ui_fill`, `ui_scroll` and
    `ui_scroll_y`; `get_entity` also returns `ui_rect`.
- **Game UI looks** (Inspector > Looks), 2D and 3D, desktop and web.
  - **Themes:** named looks saved in the project (`ui_themes.cfg`). A theme
    sets the panel, button, accent (bars, sliders, checks, toggles, fields),
    track and text colors, corners, border, gradient, font, text outline,
    text shadow or glow, and box glow. An element picks a theme, or **None**,
    or takes its parent's, so a theme on a panel styles everything inside.
    Start from Dark (the clean modern default: quiet dark panels, thin
    borders, a blue accent), Light, Fantasy or Sci-fi, or copy another
    theme; edit
    it with **Edit theme** and every element using it changes. Values set
    on an element win over its theme. Theme edits undo with Ctrl+Z.
  - **Fonts:** pick a `.ttf` / `.otf` from the project's assets per element
    (default: the theme's font). Fonts used are shipped in exports,
    including web. Without a font file, game UI text uses a clean sans
    (Segoe UI on Windows, the system sans on web), in 2D and 3D.
  - **Effects:** gradient fill (down, across or diagonal, with an end color
    or a shade), text outline, text drop shadow or glow, and a soft glow
    around a box. They start subtle; use them sparingly.
  - Dark buttons get lighter on hover and press; light ones darker.
  - Panels and buttons sit on a soft shadow (Inspector shadow setting),
    buttons have a faint top highlight, and captions use the semibold cut
    at about 44% of the box height. Game UI text is drawn with ClearType
    so small sizes stay crisp.
  - **Nine-slice:** an image on a panel or button stretches without blurring
    its corners. Set the four cut lines by dragging the yellow guides over
    the picture preview.
  - Scripts: `ent_ui_style` / `ent_set_ui_style(slot, which, v)`,
    `ent_ui_theme` / `ent_set_ui_theme`, `ent_ui_font` / `ent_set_ui_font`,
    `ui_style(slot, which)` (the resolved value), and `ui_theme_count`,
    `ui_theme_name`, `ui_theme_add`, `ui_theme_get` / `ui_theme_set`,
    `ui_theme_rename`, `ui_theme_remove`. MCP: `update_entity` with
    `ui_theme`, `ui_font`, `ui_nine*`, `ui_gradient*`, `ui_text_*`,
    `ui_glow*`; `eyescire_ui_theme` lists, adds, sets, renames and removes
    themes. Colors are `0xRRGGBB` or `'#rrggbb'`.
  - Linux builds draw gradients as a flat average and skip glows and text
    effects.
- **Game UI behavior** (Inspector > Behavior), 2D and 3D, desktop and web.
  - **Show and hide animations:** each element can fade, slide in from a
    side, grow or shrink when it appears and when it hides, with its own
    time and easing (smooth, in-out, overshoot, bounce, speed up, linear).
    Children move and fade with their parent. **Preview appear** /
    **Preview hide** play the animation in the editor without changing
    anything.
  - **Screens:** mark a top-level panel as a Screen. Opening one hides the
    other screens and remembers where you came from, so Back or Escape
    returns to the previous screen with focus where it was. A screen can
    name its first focused element.
  - **On click** (buttons): open a screen, go back, or show / hide an
    element, with no script.
  - **Keyboard and gamepad focus:** in a screen, the arrow keys, WASD, the
    d-pad or the left stick move focus to the nearest element in that
    direction (an accent ring shows it); Tab / Shift+Tab work anywhere.
    Enter, Space or A press; Left/Right change a slider; Escape or B go
    back. Any element can name where Up/Down/Left/Right go instead. Moving
    the mouse hides the ring.
  - **Gamepad:** XInput on Windows, `/dev/input/js*` on Linux, the browser
    Gamepad API on web, up to 4 pads.
  - Scripts: `ui_show(slot)` / `ui_hide` / `ui_toggle` (animated),
    `ui_show_named(name)` / `ui_hide_named` / `ui_toggle_named`,
    `ui_animating`; `open_screen(name)`, `screen_back()`,
    `current_screen()`, `screen_depth()`; `tween(slot, what, to, seconds,
    ease)` for x, y, w, h, rot, alpha, color, value, offset_x, offset_y,
    scale, opacity and text_size, with `tween_stop` and `tweening`;
    `ui_focused()` / `ui_focus_on(slot)`. Gamepad: `pad_connected(pad)`,
    `pad_down` / `pad_pressed` / `pad_released(pad, PAD_A ... PAD_RIGHT)`
    and `pad_axis(pad, PAD_LX ... PAD_RT)`; pad -1 means any pad.
    MCP: `update_entity` with `ui_show_anim`, `ui_show_ms`, `ui_show_ease`,
    `ui_hide_anim`, `ui_hide_ms`, `ui_hide_ease`, `ui_slide_by`,
    `ui_screen`, `ui_click_action`, `ui_click_target`, `ui_first_focus`,
    `ui_focus_up/down/left/right`; `get_entity` also returns `ui_opacity`,
    `ui_scale`, `ui_animating` and `ui_focused`.
- **Game UI widgets**, 2D and 3D, desktop and web.
  - **Dropdown** (Add > UI > Dropdown): the choices are typed in the
    Inspector one per row; the dot marks the one chosen at the start.
    In Play it opens a list (above the box when there is no room below)
    that takes the mouse, the wheel and the arrow keys; picking runs
    On click.
  - **Tabs** (Add > UI > Tabs): a tab bar that comes with one page panel
    per tab as its children. Each tab shows its own page and hides the
    others; Left/Right switch tabs when the bar has focus.
  - Dropdowns and tabs sit on the theme's track color (dark by default);
    the element's own color is the accent (the open edge and the check
    mark beside the chosen option).
  - **Dialogs:** set Dialog to Yes on a top-level panel (Inspector >
    Behavior). When shown it dims everything behind it, takes the clicks
    and the keyboard / gamepad focus, and Escape or B closes it. New
    dialogs grow in. Scripts can also pop up a ready-made one:
    `dialog("Quit?", "Your progress is saved.", "Quit,Stay")`, then
    `dialog_answer()` gives the button pressed (once).
  - **Tooltips:** any element can have one; it shows after half a second
    of the mouse resting on it, or under the element that has focus.
  - **Disabled:** a button or control can be greyed out; clicks and focus
    skip it.
  - **Button pictures per state:** Hover, Pressed and Disabled pictures
    swap in for the Sprite (Pressed falls back to Hover), nine-slice
    included, plus an optional **Icon** beside the text. Once a button
    has any of these, its picture is the whole face: no colored box is
    drawn behind it, so rounded or see-through edges stay clean. A
    disabled button with a Disabled picture keeps the picture and fades
    its words and icon.
  - Scripts: `ui_selected(slot)`, `ui_select(slot, i)`,
    `ui_selected_text(slot)`, `ui_options` / `ui_set_options(slot,
    "Easy\nNormal\nHard")`, `ui_set_disabled(slot, on)` / `ui_disabled`,
    `ui_set_tooltip(slot, text)`, `dialog`, `dialog_open()`,
    `dialog_answer()`. MCP: `update_entity` with `ui_options`,
    `ui_selected`, `ui_tooltip`, `ui_disabled`, `ui_dialog`,
    `ui_image_hover`, `ui_image_pressed`, `ui_image_disabled` and
    `ui_icon`; `get_entity` also returns `ui_selected_text` and
    `ui_dialog_open`.
- **Rich text** in every UI text (labels, buttons, tooltips, dialogs,
  radial options), desktop and web. Text with no markers draws as before.
  - `[b]bold[/b]`, `[i]italic[/i]`, `[color=yellow]...[/color]` (a name
    or `#rgb` / `#rrggbb`), `[size=28]...[/size]`, `[img=icons/coin.png]`
    for a small picture inside the line, and `[[` for a literal `[`.
  - Example: `Press [b]E[/b] to buy [color=gold]50[/color] [img=coin.png]`.
  - Outlines, shadows and the other text effects apply to every piece.
    Text fields show what the player typed as it is.
- **Inventory** (Add > UI > Inventory slot / Inventory grid). A slot shows
  an item picture and a count; the grid is a panel with ten slots in a
  Grid layout.
  - In Play, drag an item onto another slot to move it; the same item
    stacks (up to the slot's Stack limit), a different one swaps. With
    the keyboard or gamepad, press on a slot to pick an item up and press
    on another to put it down; Escape or B puts it back. Hovering a slot
    shows the item's name.
  - Inspector: Item id, Name, Picture, Count, Stack limit, On click.
  - Scripts (where = a slot, or a panel holding slots):
    `slot_give(where, "potion", "potion.png", 3)` (returns how many did
    not fit), `slot_give_named(..., "Health potion", 3)`,
    `slot_take(where, "potion", 1)`, `slot_total(where, "potion")`,
    `slot_set`, `slot_clear`, `slot_move(from, to)`, `slot_item`,
    `slot_count`, `slot_picture`, `slot_name`, `slot_set_name`, and
    `slot_changed(slot)` (1 once after the player moved items in or out).
- **Radial menu** (Add > UI > Radial menu): options one per line (an
  `[img=]` marker gives an option an icon). Pick a key and a gamepad
  button in the Inspector; in Play, hold it to open the wheel over the
  element, aim with the mouse or the left stick, and let go to pick (On
  click runs). Escape, B or a right click cancels. The wheel is hidden
  until it opens.
  - Scripts: `radial_open(slot)` (then a click picks), `radial_close()`,
    `radial_is_open(slot)`, `radial_picked(slot)` (1 once after a pick),
    `radial_choice(slot)`, `radial_choice_text(slot)`.
  - MCP: `update_entity` with `ui_item`, `ui_item_image`, `ui_item_name`,
    `ui_item_count`, `ui_stack_max`, `ui_radial_key`, `ui_radial_pad`;
    `get_entity` also returns `ui_radial_open`.

## Scripting

Game scripts are Nexa files in the project's `scripts/` folder:

```nexa
#include <eyescire/script>

fn script_init() {
    eng_log("hello");
}

fn script_update() {
    /* runs every frame while playing */
}
```

- On Play, each script is compiled with `NexaC --dll --link engine.lib` and
  loaded into the editor. The entity API is `ent_*` (create, find,
  position, z/depth, physics, ...); the rest is `eng_*`.
- **Raycasts** tell a script what is in front of something: what the player
  looks at, whether a shot hit, whether there is ground below.
  - `raycast(x, y, z, dir_x, dir_y, dir_z, distance)`, `raycast_2d(x, y,
    dir_x, dir_y, distance)` for 2D scenes, and `raycast_from_camera(distance)`
    for what the main camera looks at in 3D. Each is true when it hit
    something.
  - Then `ray_hit_object()`, `ray_hit_x()`, `ray_hit_y()`, `ray_hit_z()`,
    `ray_hit_distance()` and `ray_hit_normal_x()` / `_y()` / `_z()` (the way
    the surface faces) describe the nearest hit.
  - They hit objects with a physics body, terrain, forest trunks and
    breakable glass, and pass through the script's own object and anything
    attached to it. Positions and distances are scene pixels.

```nexa
fn script_update() {
    if (key_pressed(VK_E) && raycast_from_camera(300.0)) {
        eng_log("looking at " + ent_name(ray_hit_object()));
    }
}
```

- Variables a script marks as public appear in the Inspector of the entity
  using it.
- **Blueprints** are node graphs saved in their own format and translated
  into Nexa when the game runs or is built.
  - **Nodes:** events (Key pressed/released/held, Every N seconds,
    Collision start/end), flow (For Loop, Delay, Do Once, Flip Flop), math
    and logic (Random, Compare, And/Or/Xor, Not, Abs/Sqrt/Round/Sin/...,
    Min/Max/Power/Modulo/Atan2, Clamp, Lerp), text (Join, Number To Text),
    objects (Find by name, Distance, position/rotation/size, Self),
    navigation (Move To, Follow, Patrol, Wander, Stop Moving, On Arrived,
    Nav Status), plus comment boxes and reroute points.
  - **Editing:** Ctrl+Z / Ctrl+Shift+Z (or Ctrl+Y), Ctrl+C / X / V, Ctrl+D,
    Ctrl+A, Delete. Drag on empty space to box-select; Ctrl-click adds or
    removes a node. C wraps the selection in a comment, which carries its
    nodes when dragged by its title. Double-click a wire to add a reroute.
    Ctrl+F finds a node by name; the minimap jumps the view.
  - **Problems:** nodes that never run, unused results, missing functions or
    values and loops get a badge; the chip next to the title jumps to the
    first one.
  - **Debugging:** during Play, nodes and wires that run light up and value
    pins show their current numbers.
  - **MCP:** `eyescire_bp_list`, `bp_node_types`, `bp_create`, `bp_delete`,
    `bp_get` / `bp_set` (whole graph as JSON), `bp_add_node`, `bp_set_node`,
    `bp_remove_node`, `bp_connect`, `bp_disconnect`, `bp_set_variable`,
    `bp_remove_variable`, `bp_set_function`, `bp_remove_function`,
    `bp_validate`, `bp_build` (translate and compile without Play) and
    `bp_attach`. Edits to the blueprint open in the editor show at once and
    can be undone there.

## Extensions

Extensions are native DLLs in `extensions/<id>/`, with hooks `ext_init`,
`ext_editor`, `ext_update` and `ext_shutdown` (see `examples/ext_hello.nxa`).

- **Installing:** use Settings > Extensions > Install DLL. **New Extension**
  creates a local starter project and builds it.
- **Permissions:** installed DLLs start **Sandboxed**, which blocks the
  engine's process, DLL-loading and out-of-project file APIs. **Full**
  removes those blocks.
- **This is not a security boundary.** The sandbox only gates calls into
  the engine API. An extension is native code in the editor process and can
  call Windows directly. Only install extensions you trust.

## Exporting

**Project > Export...** (Ctrl+E) has three presets:

- **Windows Desktop:** `EyescirePlayer.exe` + `EyescirePlayer.dll` for 2D,
  `EyescirePlayer3D.exe` for 3D, plus `engine.dll` and the runtime DLLs.
  `filament_bridge.dll` ships only with 3D games.
- **Linux Desktop:** the matching `.so` builds.
- **Web (HTML):** `export/web/` with planck.js. 3D scenes are flattened to
  2D for now. Splash screens (the "Made with Eyescire Engine" card and the
  project's own images) play before the game, as on desktop.

Export options:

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
  extension DLLs, and `game.cfg` / `splash.cfg` / `extensions.cfg`. Each file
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

## AI agents (MCP)

The editor can be driven by AI coding agents.

- `engine.dll` listens on `127.0.0.1:47621` (override with
  `EYESCIRE_MCP_PORT`) and accepts one JSON command per line. It's polled
  once per frame on the main thread.
- The bridge runs only in the editor, which turns it on at startup with
  `eng_mcp_enable(1)`. Exported games never open the port.
- Rules for turning the bridge on:
  - The call must come from the main executable.
  - It must happen before the first `engine_pump()`, so script and
    extension DLLs, which load later, can't open it.
  - Both players call `eng_mcp_lockout()` first thing. After that, any
    attempt to enable the bridge logs a message and closes the game.
- Each request line must be a JSON object. Any other line, such as an HTTP
  request from a web page, closes the connection without running anything.
- `mcp/eyescire_mcp.py` is a dependency-free MCP server (JSON-RPC over
  stdio) that wraps the bridge. It exposes about 40 `eyescire_*` tools:
  - entities and scenes
  - scripts: read, write, and compile-check
  - projects, prefabs, assets, settings, undo/redo
  - export
  - play control, key and mouse input, frame waits, screenshots

Cursor config (`.cursor/mcp.json`):

```json
{
  "mcpServers": {
    "eyescire": {
      "command": "python",
      "args": ["mcp/eyescire_mcp.py"],
      "env": { "EYESCIRE_MCP_PORT": "47621" }
    }
  }
}
```

Start the editor first; the MCP server connects to it when it is called.

## License

Eyescire Engine is under the [MIT License](LICENSE): use it, change it and sell
what you make with it. Games you make are yours.

It includes other people's work under their own licenses: Box2D, Jolt Physics,
ufbx, stb_image and planck.js (MIT), and Filament (Apache 2.0). Their license
texts are with their code in `third_party/`, or inside the file itself.
