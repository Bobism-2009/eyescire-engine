# Navigation and AI senses

## Navigation

**Navigation (pathfinding)**, 2D and 3D. Create > Navigation > **Nav Area**:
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

## Senses

**Senses (AI sight and hearing)**, 2D and 3D. Inspector > Senses >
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
