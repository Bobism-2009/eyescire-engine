# Projects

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
| `assets/` | images, models (.obj, .fbx, .gltf, .glb), textures, sounds, fonts |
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
| Topple (`topple`) | a finished 2D physics puzzle with five levels |
| Marble Run (`marble-run`) | a finished 3D marble race with three courses |

The MCP `create_project` call also takes the sample templates `topdown` and
`3d`. Template pictures are `icons/tpl_*.png`, made by
`python icons/make_template_previews.py`.

### Small games to start from

Topple and Marble Run are copied into your project, so you can change anything
in them. Everything in them was made for Eyescire Engine and is under its
[MIT License](../LICENSE). Export them for Windows Desktop: the web export does
not run game scripts, so they do not work there.

**Topple.** Break every gem before you run out of balls. The more balls you have
left, the more stars you get.

| Control | Mouse | Keyboard | Gamepad |
|---------|-------|----------|---------|
| Aim | Drag the ball back | Arrow keys | Left stick |
| Shoot | Let go | Space | A |
| Restart the level | Restart button | R | |

The whole game is one script, `scripts/game.nxa`. It goes by the names of the
objects in the scene: anything named `gem` has to break, and anything named
`ice` breaks when hit hard. The text of the `game` object is the number of
balls.

**Marble Run.** Roll to the golden finish as fast as you can. If you fall in the
sea, you go back to the last checkpoint.

| Control | Keyboard | Gamepad |
|---------|----------|---------|
| Roll | WASD or arrow keys | Left stick |
| Jump | Space | A |
| Restart the course | R | |

- `scripts/marble.nxa` sits on the marble and does everything else: rolling,
  the camera, the clock, and objects named `gem`, `checkpoint`, `finish` and
  `bounce`.
- `scripts/mover.nxa` moves a platform back and forth. Set how far and how fast
  in the Inspector, with Along X, Along Y, Along Z, Seconds and Start.

## Scene format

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
