# Demo games

Two small, finished games made with Eyescire Engine. To play one, open its
folder with **Open Project** on the editor's start screen and press **Play**.
Everything in them was made for this project, so you may reuse any of it under
the engine's [MIT License](../LICENSE).

Export them for Windows Desktop. The web export does not run game scripts, so
they do not work there.

## Topple

`demos/topple` is a 2D physics puzzle with five levels. Break every gem before
you run out of balls. The more balls you have left, the more stars you get.

| Control | Mouse | Keyboard | Gamepad |
|---------|-------|----------|---------|
| Aim | Drag the ball back | Arrow keys | Left stick |
| Shoot | Let go | Space | A |
| Restart the level | Restart button | R | |

The whole game is one script, `scripts/game.nxa`. It goes by the names of the
objects in the scene: anything named `gem` has to break, and anything named
`ice` breaks when hit hard. The text of the `game` object is the number of
balls.

**Make a level:** copy a scene, move the pieces around, and add it to the
project.

## Marble Run

`demos/marble-run` is a 3D game with three courses. Roll to the golden finish
as fast as you can. If you fall in the sea, you go back to the last checkpoint.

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
