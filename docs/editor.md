# The editor

![The editor with a 3D scene open](images/editor.png)

- **Tabs:** the scene, the UI, Play, Animation and every open script or
  blueprint each have a tab at the top.
- **Toolbar:** save, **Add** an object, new blueprint, build, Play / Pause /
  Stop, export, undo and redo, and settings. The select, move, rotate and scale
  tools sit right above the view, with local/world space.
- **Outliner:** every object in the scene, with what kind it is and its
  parent/child tree. Search it by name. Supports multi-select (Ctrl+click) and
  box select.
- **Viewport:** 2D, or 3D with gizmos. Play runs in its own tab, so you can
  switch back to the scene view. The scale tool (R) marks the corners of the
  object: drag a corner, an edge or a side, and hold Ctrl to keep the
  proportions. Models and spheres always keep theirs. The X Y Z marker at
  the top right shows which way you look: click an arm to look from that side,
  click it again for the opposite side, or drag it to turn around the scene.
- **Details:** what is selected: place, turn and size, physics, lights,
  materials, audio, particles, UI styling, and a script's public variables.
  Drag the letter in front of a number to change it, or click to type. The
  search box finds a setting by name, and the small arrow puts a value back.
- **World Settings:** the tab beside Details, for the whole scene: sky,
  weather, fog, wind, shadows, bounce light, gravity, day and night.
- **Undo:** Ctrl+Z / Ctrl+Shift+Z (or Ctrl+Y) cover objects and the scene
  settings (sky, clouds, weather, fog, wind, shadows, gravity, day and
  night). A slider drag or a typed value is one step.
- **Safe saving:** scenes, scripts, blueprints, prefabs and project files are
  written to a temporary file and swapped in whole, so a crash or a full disk
  keeps the last good copy. A save that fails says why in the Output Log.
- **Crash recovery:** while you work, the editor keeps a copy of everything that
  is not saved yet: the scene and the open script or blueprint. It is at most a
  few seconds old. After a crash or a power cut, the next start (or opening that
  project) asks whether to restore it. **Restore** brings the work back into the
  editor, **Later** asks again the next time the project is opened, and
  **Discard** deletes the copy. What the files held before a restore is kept for
  30 days; the Output Log says where. The copies are in the editor's own data
  folder, under `recovery`, not in your project.
- **Closing with unsaved changes:** closing the window or the project while the
  open script or blueprint has unsaved changes asks whether to save them. The
  scene is saved by itself when you close.
- **Content Browser:** scenes, scripts, blueprints, assets and prefabs, in
  folders. Double-click to open one, or drag it onto an object or into the
  scene. **Output Log**, **Find in Scripts** and **Keyframes** are the tabs
  beside it; the buttons at the bottom of the window open and close them.
- **Placing by dragging:** a model, picture or prefab dragged from the Content
  Browser is there in the scene while you still hold it, and follows the mouse.
  In 3D it stands on whatever is under the mouse, or leans against a wall. Let
  go to keep it; press Esc or leave the view to take it away. A picture held
  over an object is shown on that object. To swap the model of an object, drop
  the new one on its Outliner row or in its Details.
- **Model viewer:** double-click a model in the Content Browser to look at it on
  its own, without adding it to the scene. Drag to turn it, Shift+drag to move,
  use the wheel to zoom and F to see it whole. The buttons at the top show it
  plain, as a wireframe, with its bones, or turning. The panel on the right has
  its triangles, textures and animations; click an animation to play it.
  **Add to scene** places it.
- **Layout:** drag the edges between the panels to resize them. The editor
  remembers the sizes. **Window** lists every panel.
- **Script editor:** select by dragging, Shift+click, Shift+arrows,
  double-click (word) or triple-click (line), then Ctrl+C / X / V. Ctrl+A
  selects all, and Ctrl+Left / Right moves by word. Ctrl+Z and Ctrl+Y (or
  Ctrl+Shift+Z) undo and redo a word, paste or line at a time. Ctrl+F finds
  and Ctrl+H replaces, with match case and whole words; F3 / Shift+F3 (or
  Enter) step through the matches. Tab and Shift+Tab indent the selected
  lines, and Ctrl+/ comments them in or out. Ctrl+G goes to a line, and the
  bracket at the cursor is highlighted with its partner (red when it has
  none). When a build fails, click an error in the Output Log to open the
  script on that line; the error is underlined there until the line changes,
  with its message on hover. Ctrl+Shift+F searches every script and
  extension of the project in the Find in Scripts tab. "Open in VS Code" and "Open in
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
- **Preparing shaders:** the first time a scene is drawn, the graphics driver
  also has to build its shaders, which can take several seconds. The 3D view
  then shows "Preparing shaders" with a progress bar, and the rest of the
  editor keeps working. A running game, also an exported one, stands still
  behind the same screen, so nothing happens before the player can see it.
  There it has the scene's Background color, and words only when the wait is long.
  The driver keeps the result, so later starts are quick and skip the screen.

## Lighter copies of heavy files

Downloaded pictures and models are often far more detailed than a game needs.
When you import a picture with a side over 2048 pixels, or a model with more
than 100,000 triangles or pictures that big, the editor asks first:

- **Shrink** or **Make It Lighter** brings in a lighter copy instead.
- **Preview...** opens the Lighter Copy tab, where you choose the size.
- **Keep As It Is** imports the file unchanged.

The file you imported from is never changed. Turn the question off under
**Settings > Editor > Offer lighter copies**.

For a file that is already in the project, right-click it in the Content
Browser and choose **Make Lighter Copy...**. The copy is saved beside it with
`_light` in its name, and the objects of the open scene can switch to it. Other
scenes keep the heavy one, so delete that only when nothing uses it.

In the tab:

- Pictures show before and after on two sides of a line. Drag the line to
  compare, drag the picture to move it, and zoom with the wheel.
- Models switch between before and after with Space. Wireframe shows the
  triangles, and Animate plays the first animation.

Good to know:

- Pictures (`.png`, `.jpg`, `.bmp`, `.tga`) stay the kind of file they were.
- An `.obj` stays an `.obj`. Its pictures are files of their own: shrink those
  one by one.
- An `.fbx`, `.gltf` or `.glb` becomes one `.glb` with its bones, animations
  and pictures inside. What the engine does not show, such as see-through
  materials, is left out.
- 3D objects never draw a picture larger than 2048 pixels, so shrinking to that
  size costs them no detail.
