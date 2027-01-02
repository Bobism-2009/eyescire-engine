# Changelog

What is new in each published release of Eyescire Engine. Numbers change when
a release comes out: 1.1 brings features, 1.1.1 only fixes, and 2.0 would be a
new generation. A version ending in `-dev` is work toward that release.

## 1.1 (not released yet)

### Web games

- Web games are now the real engine, compiled to WebAssembly, instead of a separate
  player written in JavaScript. Scripts, blueprints, physics, saves, sound, gamepads
  and the whole 3D renderer work in the browser.
- 3D scenes are 3D on the web. They used to be flattened to 2D.
- An exported web game still opens with a double-click on `index.html`.
- Exporting for the web needs Emscripten. The Export window explains how to get it.
- A project that was never built before is exported with its scripts.

### 3D

- Vertex lighting, for games in an older style: World Settings > Vertex Lighting lights
  a 3D scene at the corners of triangles instead of at every pixel. Grid size sets how
  rough it looks. Scripts can switch it with `set_vertex_lighting`.
- Your own trees, rocks and grass over a whole world: a model object with a `.plants`
  file draws tens of thousands of trees and dense grass near the camera, with wind,
  levels of detail, shadows and solid trunks and rocks.
- Effects that are too far away to see cost nothing. A world with a fire in every house
  runs as fast as one without: 24 fps became 44 in a test with 160 fires.
- Scripts can make the day cycle's sunlight and skylight stronger or weaker with
  `set_day_light`: brighter nights, or a darker room.
- Trees of a `.plants` file cast shadows with far fewer triangles. A dense forest went
  from 28 to 34 fps in a test.
- The sky at sunset is a dusty blue instead of violet.
- Thin high haze for the live sky: `set_sky_haze` fades the blue to a pale grey.
- The edges of live clouds are soft. They used to show rows of dots.
- Far trees of a `.plants` file no longer turn into holes that show the sky.
- Under the trees of a `.plants` file the ground is needles and shade, with less grass,
  and bushes darken the land from afar. Rock walls keep gullies and ledges at a distance.
- Characters can be solid as an upright capsule instead of a box: hitbox level 6. They no
  longer get stuck on doorsills and door posts.
- Leaves of a `.plants` file right in front of the camera fade away instead of filling the
  picture, and the wet edge of lakes and rivers is soft and uneven instead of a black rim.
- Volumetric fog can leave the air near the camera clear: `set_fog_clear`.
- A light in fog has a soft glow. It used to look like a small hard ball.
- Terrain pictures can have relief: put `<name>_normal` and `<name>_rough` beside a
  layer's picture. They are sharper up close too.
- Terrain from height maps: Details > Terrain > Height map makes the land from a grayscale
  picture, where white is high and black is low. It reads 8 and 16-bit pictures and the
  `.raw` and `.r16` files of terrain programs. Scripts can use `terrain_load_heightmap`.
- Terrain pictures no longer have to look like a grid from afar: Details > Terrain > Break
  up mixes shifted copies of each picture. Scripts can use `ent_set_terrain_vary`.
- Rain and snow reach the ground between the trees or houses of one model. The whole box
  around a model used to keep everything in it dry.
- "Preparing shaders" no longer interrupts a game when it first rains, snows or thunders.
  Those shaders are made at the start, and a short wait later on no longer hides the game.
- A terrain follows when its height is changed. It used to keep its old shape on screen.
- Terrain that a script sculpts, moves or replaces during play is solid in its new shape.
- Bounce light lights up terrain. It only reached other objects before.
- Objects keep their own picture. In a scene with several pictures of the same size, some
  objects could show another object's.
- Mesh hitboxes of still models in a 3D scene are the model's own triangles, whatever its
  shape, so you can walk into buildings and through doors.
- Large worlds: you can see four times as far, and models out of view or too small to see
  are not drawn.
- Models that use the same picture share it in memory. Hundreds of models with one big
  picture used to hold hundreds of copies, which could take many gigabytes.
- "Preparing shaders" in a running game has the scene's background color instead of the
  editor's grey and blue, and no words when the wait is short.

### Sound

- Music on Windows plays through the engine's own mixer. Its volume no longer changes the
  volume of every other sound, some mp3 files that would not open now play, and
  `eng_music_playing` turns to 0 when a song ends.

### Editor

- A scene holds up to 4096 objects. It was 256.
- Scenes with hundreds of objects run several times faster in the editor.
- Large worlds run faster: finding an object by name no longer walks the whole scene, and
  terrain that is out of view and far away is skipped.
- Lighter copies of heavy files: importing a picture over 2048 pixels or a model with more
  than 100,000 triangles offers to make a smaller one, with a before and after preview.
  Right-click a picture or model in the Content Browser and choose Make Lighter Copy for
  one you already have. Bones, animations and pictures stay, and your own file is never
  changed. Settings > Editor turns the question off.
- The export window matches the rest of the editor. It shows what it is doing and how
  long it took, and has a button to play the finished game.
- New move, rotate and scale handles in the style of the rest of the editor, and the one
  under the mouse lights up. Turning shows the angle, scaling shows the percentage.
- Small squares between the move arrows drag an object along two axes at once.
- In 3D, the scale tool marks the corners of the object: drag a corner, an edge or a side
  and the opposite one stays where it is. Ctrl keeps the proportions.
- An X Y Z marker at the top right of the 3D view shows which way you look. Click an arm
  to look from that side, or drag it to turn around the scene.
- Scaling a big object follows the mouse. It used to grow far too fast.
- Turning an object with the rings in Local mode works. It used to stay where it was.
- Scripts can draw smooth lines and filled shapes with `shape_begin`, `shape_point`,
  `shape_stroke` and `shape_fill`.

## 1.0 (2027-01-01)

Everything since 0.1. Builds along the way were numbered up to 0.16; those
numbers were never releases.

The engine is now under the MIT License.

### 3D graphics

- Filament renderer, with bloom, ambient occlusion, color grading and a choice
  of anti-aliasing. The default also smooths leaves and far grass.
- Glowing materials, sky and screen-space reflections, reflection probes and
  mirrors.
- Sixteen one-click looks for the whole picture, such as Film, Horror, Noir and
  Dream, with a strength, sliders and film grain. Each scene has its own, Look
  Zones give places theirs, and scripts and blueprints can fade to another.
- Soft sun shadows, lamp shadows and contact shadows.
- Shadow edges are smooth instead of wavy, most of all behind a character.
- A "Preparing shaders" screen with a progress bar the first time a scene is
  drawn, instead of a frozen view. Games wait behind it until they can be seen.
- Bounce light for the whole scene with one switch: light picks up the color of
  what it hits, so a wall on grass gets a hint of green.
- Baked or live bounce light for single rooms, volumetric fog and light beams.
- Built-in surfaces such as brick, stone and wood, with depth and wear.
- Breakable glass that cracks and shatters.
- Trails, tubes and laser beams.
- Eighteen ready-made effects under Add > Effects: campfire, torch, smoke, steam,
  sparks, explosion, fireworks, magic, falling leaves, fireflies, bubbles and more.
- Effects have layers you can change, with curves for color, opacity, size, speed and
  brightness. The graphics card moves them: 100,000 particles and more at once.
  Scripts and blueprints can play one anywhere, such as an explosion.
- Far grass blends into a smooth lawn that reaches the horizon, instead of dark clumps
  that stop at a hard edge. Grassy scenes run faster, up to about twice as fast.
- Forests run two to three times faster and look the same. With shadows on Low, trees
  close to the camera now cast their shade too.
- Leaves, needles, far grass and reflections in water are smooth instead of grainy,
  and far trees are no longer drawn upside down.
- Big outdoor scenes run about a quarter to a third faster in a full-screen editor.
- 3D runs several times faster: fog, bounce light and the interface over the view
  take far less work for the same picture. The fps counter now counts only frames
  that reach the screen, and turning VSync off works in 3D.
- A third-person character no longer goes missing when the game plays in its own
  window or is exported.
- Large floors and other shapes no longer vanish, or lose their shadow, at some
  camera angles.
- Models can be `.fbx`, `.glb`, `.gltf` or `.obj`, with their materials and pictures.

### Character animation

- Models with bones or moving parts play their animations, with soft fades from
  one to the next.
- Animation tab: look at a model on its own stage, scrub through its clips, cut
  them, set looping and speed, and mark events such as footsteps.
- Things moved by physics in 3D glide instead of hopping from pixel to pixel, and
  turn smoothly. Scripts can do the same with `set_exact_position`.
- State graph: states joined by arrows with rules such as "speed above 50".
  A state can blend clips by a value, like idle, walk and run by speed.
- Clips from other files play on any character with the same bones, so one set of
  Mixamo animations can serve many characters.
- Objects can be held by a bone: a sword in a hand, a hat on a head.
- Script functions such as `play_animation(self, "Wave")`, `trigger_animation`,
  `animation_event` and `play_animation_on` for one part of the body.
- Keyframes for 3D objects: in the Keyframes tab under the 3D view, move the
  playhead and then the object. Doors, lifts, cameras and lights can all move,
  and lifts carry what stands on them. `play_motion` and `play_motion_backward`
  run them from a script.
- Blueprint nodes for animations and keyframes.
- Third Person template on the New Project screen: a character that runs, jumps and
  lands, a camera that follows, and an area to try it in. He comes with 42
  animations and is in the public domain (CC0), so any game can use him.

### Worlds

- Terrain builder with sculpting and painting.
- Grass, rocks, trees, bushes and ferns. Fixed trees and grass jerking back and
  forth in gusts, stray dots around grass, and forests that stayed half empty
  until the camera moved.
- Water you can see into, with natural wind ripples up close, foam, ocean waves,
  floating objects, splashes and rings.
- Live sky with clouds, a sun and moon that follow the day, storms, puddles and
  snow that settles.

### Physics and gameplay

- Jolt physics for 3D scenes.
- Soft bodies: tick Soft body under Physics and a 3D object squashes and wobbles
  like jelly, with Softness and Wobble sliders.
- Cloth: flags, capes, curtains and tarps that fold, blow in the wind and drape
  over things. Add > 3D Object > Cloth.
- 2D and 3D physics run in fixed steps, so games play the same at every frame
  rate.
- Raycasts for scripts, in 2D and 3D.
- Balls with a picture or a surface can be seen rolling.
- Fixed 3D objects with physics staying where they were when a script set
  their z.
- Fixed a crash when playing a 3D scene with a finely detailed model hitbox.
- Navigation: walkable areas, pathfinding, waypoints and routes.
- AI senses: sight and hearing.
- Gamepad input.
- Saved games: tick Keep in saves on the objects that matter, and Save Game and
  Load Game bring back the scene, their places and values, and what is gone.
  Settings such as volume are kept apart from saves.
- Trigger Zones: invisible areas that tell another object when something comes
  in or leaves, such as a door that opens, with no script or blueprint needed.
- Split screen: two to four players on one PC in 3D scenes. Give each camera and
  character a player number and the screen splits by itself. Players join by pressing
  a button, with gamepads or two on one keyboard. See
  [Split screen](docs/split-screen.md).
- Scripts and blueprints that listen to any gamepad now hear it. The Third Person
  template could not be played with one before.
- Input actions: name an action such as Jump and give it keys, mouse and gamepad
  buttons in Project Settings > Controls. Games can let players change them.
- Blueprint nodes and script functions for saved games, zones, players and actions.

### Game UI

- A new built-in look that matches the editor: gray panels, flat buttons, dark
  fields, a blue accent and Roboto text, on desktop and web. Exports carry the
  font. Elements already in a project keep the colors stored in them.
- Text and rounded shapes over a 3D view have clean, soft edges instead of a dark,
  jagged rim, and see-through panels show the 3D scene behind them.
- Themes color the accents of dropdowns, tabs, slots and radial menus, which used
  to take the panel or button color.
- Anchors, scaling with the screen, row, column and grid panels, and scrolling.
- Themes, gradients, outlines, shadows, glow and project fonts.
- Show and hide animations, screens with a way back, and keyboard and gamepad
  focus.
- Dropdowns, tabs, dialogs, tooltips, image buttons, rich text, inventory slots
  and radial menus.

### Editor

- A new look for the whole editor: dark and flat, with tabs across the top, an
  Outliner with a Type column, and a Details panel with one tidy row per
  setting. Search finds a setting by name, and dragging the letter in front of
  a number changes it.
- World Settings has its own tab, so the sky, weather and light of a scene are
  there while an object is selected.
- The Content Browser shows scenes, scripts, assets and prefabs as tiles in
  folders. Panels can be resized, and the sizes are remembered.
- A model, picture or prefab dragged from the Content Browser shows in the scene
  while you hold it, standing on what is under the mouse. Let go to place it, or
  press Esc to cancel. A picture dropped on a 3D object now covers its surface.
- Model viewer: double-click a model to see it in a tab of its own, with its
  textures, wireframe, bones and animations, and without adding it to the scene.
- Blueprints have colored title bars, arrows for the flow and a finer grid.
- Undo works while a number box is still in use, and a typed number is one step.
- New Project screen with templates: empty 2D and 3D scenes, and Third
  Person, a character that runs and jumps with a camera that follows.
- Script editor: undo and redo, selection, find and replace, go to line,
  matching brackets, search across every script, and build errors underlined
  and clickable. Scripts can open in VS Code or Cursor.
- Blueprints: undo, copy and paste, comments, many new nodes, problem badges
  and live debugging.
- The Create menu is split into short groups (2D Object, 3D Object, Light, World,
  Navigation, UI), and a submenu stays open while the mouse moves toward it.
- Undo covers scene settings such as sky, fog and gravity.
- Scenes, scripts and project files are saved safely: a crash or a full disk
  keeps the last good copy.
- Scripts, textures and trees load or build in the background, without
  freezing the editor.
- Scripts and blueprints build about five times as fast with a current NexaC, so Play
  starts sooner after a change, and the built files are much smaller.
- Resizing is exact: a box follows the pointer without jumping, the opposite
  side stays put, and text no longer slides out of a game UI element. The
  text grows and shrinks with its box.
- Labels no longer cut off the bottom of their own words.
- More control for AI agents over MCP.
- Fixed the scale tool doing nothing on light probe volumes, fog volumes and nav
  areas.
- Fixed games exported with "Export used files only" off losing their UI theme.
- Fixed blueprints that would not build: Mouse Button Is Held, Load Scene, and Join
  Text with both texts typed in.
- Duplicate copies every setting of an object. It used to lose some, such as
  materials and physics.
- Crash recovery: after a crash, the editor offers to restore the scene, script or
  blueprint you had not saved.
- Closing the editor or a project with an unsaved script or blueprint asks first.
  Before, closing the editor lost the changes without a word.
- Play and Build save the open script first, whichever tab is showing.
- When NexaC, which builds scripts, is not installed, the editor says so and where to
  get it. One installed a moment ago is found without restarting anything.

### Blueprints

- Drag a wire into empty space to add a node that fits it.
- Every node says what it does, in the add menu and in the side panel.
- The add menu is sorted into clear groups, and its search knows everyday words.
- Clearer names, such as Every Frame, Wait, If True and Walk To. Older blueprints
  open as before.
- Tidy button (or T) that lines up a graph.
- Values can be shown in Details and set for each object.
- Named events between blueprints, and Call On Object to run a function of another
  object's blueprint. Scripts can use `send_event`, `send_event_to_all`,
  `call_blueprint` and `script_event`.
- Collapse several nodes into one of your own, and use it in every blueprint of the
  project.
- Ready-made blueprints to start from: Door, Pickup, Enemy, Moving Platform and
  Player.
- A [blueprint guide](docs/blueprints.md).
- New blueprints run On Start for each object. Older ones still run it once in all,
  and a button switches between the two.
- Large graphs draw about twice as fast.
- Fixed blueprints with long chains of math failing to build, and Move By and Walk
  moving by their speed number when a direction had no wire.

### Export and platforms

- Linux has the whole engine now: 3D with the Filament renderer, a 3D player and
  3D export, sound and music, sharp text and the same look as on Windows, glows
  and text effects, fullscreen, file dialogs, the clipboard and extensions.
  Projects made on Windows open there, also when a script writes paths the Windows
  way or with other capitals.
- A download for Linux that installs without root, with a menu entry.
- 3D works on Windows computers without the Visual C++ runtime, in the editor and in
  exported games.
- 3D no longer stops with an error on graphics drivers without OpenGL 4.5. A driver
  that is too old gets a message and the simple renderer.
- Two editors open at the same time no longer mix up their scenes when Play stops.
- Esc stops Play in a project that was only just created.
- Stronger content protection for Windows games, now with AES-256-GCM.
- Fixed `.obj` models turning into plain boxes in Windows games exported with
  content protection. Their materials and `.tga` pictures load there too.
- Web games play the splash screens, like desktop.
- The installer updates Eyescire where it is installed, removes all of it when
  you uninstall, and leaves your PATH as you wrote it. Web export works in an
  installed copy, and so does Play in one for all users.

## 0.1 (2026-10-14)

The first download: the 2D and 3D editor, scripts and blueprints, Box2D
physics, OpenGL and Vulkan rendering, day and night with rain and snow,
extensions, Windows and web export with content protection, and the installer.
