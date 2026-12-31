# Scripting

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

- **Smooth following in 3D:** `ent_x`, `ent_y` and `ent_z` are whole pixels.
  For a camera that follows something, read the object with `exact_x(slot)`,
  `exact_y(slot)` and `exact_z(slot)`, and place the camera with
  `set_exact_position(slot, x, y, z)`. `ent_set_look(slot, yaw, pitch)` turns
  with fractions of a degree. These count while a 3D scene is playing.

- **Saving, trigger zones and controls** have their own page:
  [Saving, trigger zones and controls](saving-zones-controls.md).

- **Effects** such as an explosion: `play_effect("Explosion", x, y, z)`. See
  [Effects](effects.md).

- Variables a script marks as public appear in the Details panel of the entity
  using it.

## Blueprints

Blueprints are scripts made of nodes and wires, with no code to write. They are
translated into Nexa when the game runs or is built.
**[The blueprint guide](blueprints.md)** explains them from the start.

### Talking to blueprints

A script can send events to blueprints and other scripts, hear them, and call a
blueprint's functions. The object is a slot, as `ent_find_by_name` returns it.

| Function | Does |
| --- | --- |
| `send_event(object, "open", 1.0)` | Sends an event, with a number, to one object. Gives 1 if the object has a script or blueprint |
| `send_event_to_all("alarm", 0.0)` | Sends it to every object |
| `call_blueprint(object, "Take Damage", 10.0, 0.0, 0.0, 0.0)` | Runs a function of the object's blueprint and gives back its answer |

To hear events, add `script_event` to the script:

```nexa
fn script_event() {
    if (event_is("open")) {
        eng_log("opened by " + ent_name(event_sender()));
    }
}
```

Inside it, `event_name()`, `event_value()` and `event_sender()` tell you more.

### For AI agents (MCP)

`eyescire_bp_list`, `bp_node_types`, `bp_create` (also from an example),
`bp_delete`, `bp_get` / `bp_set` (whole graph as JSON), `bp_add_node`,
`bp_set_node`, `bp_remove_node`, `bp_connect`, `bp_disconnect`,
`bp_set_variable`, `bp_remove_variable`, `bp_set_function`,
`bp_remove_function`, `bp_tidy`, `bp_collapse`, `bp_validate`, `bp_build`
(translate and compile without Play) and `bp_attach`. Edits to the blueprint
open in the editor show at once and can be undone there.
