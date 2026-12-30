# Animation

There are two kinds of animation in 3D scenes:

- **Characters and models** play the animations that come in their file.
- **Any object** can move on **keyframes**: doors, lifts, cameras, lights.

For 2D sprites and UI, use **Edit animation** in the Inspector instead.

## Characters

Add a model with bones or moving parts (`.fbx`, `.glb` or `.gltf`; Mixamo
characters work). In the Inspector, **Animation > Plays** says what it does:

- **Nothing**: it stands still until a script plays something.
- **A clip**: it plays that clip from the start of the game.
- **Graph**: its state graph decides (see below).

Animated models need the Filament renderer. With the other renderers they
stand in the pose they were saved in.

### The Animation tab

The **Animation** tab, beside Scene, UI and Play, shows a model alone on a
stage. What you set here is saved beside the model in `<model>.anim`, so every
object using that model shares it.

- **Clips** lists the file's animations. Pick one to play it, drag through it
  on the timeline, and set its speed and whether it loops.
- Drag the ends of a clip on the timeline to cut it.
- **Events** mark a moment in a clip: a footstep, the moment a sword hits. A
  script asks for them with `animation_event`.
- **Clips from other files** can be added when the skeletons match, so one set
  of Mixamo animations serves many characters.

### State graph

The **State graph** page joins states with arrows. A state plays one clip, or
blends several by a value: idle at speed 0, walk at 60, run at 200. An arrow is
taken when all of its rules are true, right away or at the end of the clip.

Rules ask about values:

- `speed`, `up_speed` and `on_ground` fill themselves in.
- Make your own numbers, switches and triggers, and set them from a script.

### Objects held by a bone

Make a sword a child of the character, select it, and pick a bone under **Held
by a bone** in the Inspector. **Put it on the bone** moves it there; then place
it with the usual arrows.

### From a script

```nexa
#include <eyescire/script>

fn script_update() {
    let self: int = eng_self();
    if (key_pressed(VK_SPACE)) trigger_animation(self, "jump");
    if (key_pressed(VK_E)) play_animation_on(self, "Wave", "Spine");
    if (animation_event(self, "footstep")) sfx_play("sfx/step.wav");
}
```

- `play_animation(slot, name)` fades over to a clip or a state.
  `play_animation_fade` takes your own fade, and `restart_animation` starts
  from the first moment.
- `play_animation_on(slot, name, bone)` plays on one part of the body.
- `stop_animation`, `pause_animation`, `resume_animation`,
  `set_animation_speed`, `set_animation_time`
- `current_animation`, `animation_state`, `animation_finished`,
  `animation_time`, `animation_length`
- `set_animation_value`, `animation_value`, `trigger_animation` for the graph
- `bone_x`, `bone_y`, `bone_z` say where a bone is.

## Keyframes

1. Select one object in the 3D view and open the **Keyframes** tab at the
   bottom.
2. Drag the playhead to a time, such as one second.
3. Move, turn or size the object, with the arrows or in the Inspector. That
   sets a key.

**Play** shows the result. Drag a key to change its time, right-click it to
delete it, and use the mouse wheel over the timeline to see more or less time.
**Gets here** says how the object arrives at a key: smoothly, at an even speed,
in one jump, and so on.

With the playhead at the start and no keys yet, moving the object just moves
it. Once it has keys, moving it changes the key at the playhead.

- **Plays**: once, or over and over.
- **Starts**: by itself, or when a script says.

Objects attached to a moving object go along with it. A physics body on
keyframes pushes what is in its way, and a lift carries what stands on it.
Bodies set to Dynamic belong to gravity, so set those to Static or Kinematic.

A door that opens near the player and closes again:

```nexa
#include <eyescire/script>

let open: bool = false;

fn script_update() {
    let self: int = eng_self();
    let player: int = ent_find_by_name("Player");
    if (player < 0) return;
    let dx: int = ent_x(player) - ent_x(self);
    let dz: int = ent_z(player) - ent_z(self);
    let near: bool = dx * dx + dz * dz < 150 * 150;
    if (near && !open) { open = true; play_motion(self); }
    if (!near && open) { open = false; play_motion_backward(self); }
}
```

`stop_motion` holds it where it is, and `motion_playing` says whether it is on
its way.

Blueprints have the same under **Animation**: Play Animation, Set Animation
Value, Trigger Animation and Play Keyframes.
