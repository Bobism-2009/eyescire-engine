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
| `input.cfg` | input actions, from Project Settings > Controls. Not there while a project uses the usual ones |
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
| Third Person (`third-person`) | an animated character that runs and jumps, a camera that follows, and an area to try it in |

The MCP `create_project` call also takes the sample templates `topdown` and
`3d`. Template pictures are `icons/tpl_*.png`, made by
`python icons/make_template_previews.py`.

### Third Person

A character in an open area with a ramp, blocks to jump on and cubes to push.
It is copied into your project, so you can change anything in it.

| Control | Keyboard and mouse | Gamepad |
|---------|--------------------|---------|
| Run | WASD | Left stick |
| Look around | Mouse or arrow keys | Right stick |
| Jump, hold for higher | Space | A |
| Walk | Shift | |
| Start over | R | |

- `scripts/player.nxa` does the moving, jumping and the camera. `RUN`, `WALK`
  and `JUMP` near its top change how it feels.
- `assets/mannequin.glb` is the character. Open it in the **Animation** tab to see
  its clips and the state graph that picks between them.
- It comes with 40 more animations: crouch, roll, swim, sit, punch, sword, pistol
  and others. Play one from a script with `play_animation(self, "Roll")`.
- The character is from the [Universal Animation Library](https://quaternius.com/packs/universalanimationlibrary.html)
  by Quaternius, recolored. It is in the public domain (CC0), so you can use it
  in any game without a license or credit.
- It needs the Filament renderer to be animated, and does not run on the web:
  the web export does not run game scripts.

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
- **Physics:** body type, density, friction, restitution, gravity scale, CCD,
  soft body, cloth.
  2D and 3D physics run in fixed 1/60 s steps with smoothing in between, so a jump
  is the same height at any frame rate
- **Rendering:** model, lights, PBR texture maps and material values,
  sprite animation
- **UI:** button colors and states, font, alignment
- **Audio and particles:** sound, particle emitter
- **Scripting:** public script variables
- **Saved games and Trigger Zones:** Keep in saves, then who a zone watches
  for, who it tells, its two events, and whether it works only once

`engine_scene_save` in `host/engine.cpp` is the reference for field order.
Older versions still load.
