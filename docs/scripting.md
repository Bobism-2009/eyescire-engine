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
