# Eyescire Engine

<p align="center">
  <img src="icons/eyescire.png" width="140" alt="Eyescire Engine logo">
</p>

## 2D and 3D game engine

**Eyescire Engine is a free and open source engine for making 2D and 3D games.**
Build scenes in a visual editor, add game logic with scripts or visual
blueprints, press Play, and export to Windows, Linux or the web.

<p align="center">
  <img src="docs/images/editor.png" alt="The Eyescire editor with a 3D island scene open">
</p>

## Features

- **An editor with everything in one place:** scenes, inspector, script editor,
  assets and a Play tab.
- **Scripts or blueprints:** write [Nexa](https://github.com/bobism-2009/Nexa-Lang)
  code, or connect nodes and watch them light up while the game runs.
- **Worlds:** terrain, forests, grass, oceans, live skies and weather, all made
  by the engine.
- **Modern 3D:** soft shadows, reflections, bounce light, volumetric fog and
  breakable glass.
- **Physics:** Box2D for 2D and Jolt for 3D, the same at every frame rate.
- **Game UI:** themes, animations, dialogs, inventories and gamepad support.
- **AI for your characters:** pathfinding, sight and hearing.

See [what is new](CHANGELOG.md) in each version.

## Free and open source

Eyescire Engine is under the [MIT License](LICENSE). No fees and no royalties:
the games you make are yours.

## Getting the engine

The next release is **1.0**, and it has no download yet. Until then, build the
engine from source: see [Building from source](docs/building.md) for what you
need on Windows and Linux.

Windows has every feature. On Linux, the editor and 2D games run, but there is
no 3D player yet. Web export shows 3D scenes in 2D.

## Start from a small game

**New Project** can start you from a finished game instead of an empty scene:

- **Topple:** a 2D physics puzzle. Fling a ball at stacks of planks, stone and
  ice to break the gems.
- **Marble Run:** a 3D race. Roll a marble over ramps, gaps and moving platforms
  against the clock.

[How they work and how to change them](docs/projects.md#small-games-to-start-from).

## Documentation

**Making games**

- [The editor](docs/editor.md)
- [Projects and scenes](docs/projects.md)
- [Scripting and blueprints](docs/scripting.md)
- [3D graphics and worlds](docs/3d.md)
- [Animation](docs/animation.md)
- [Game UI](docs/game-ui.md)
- [Navigation and AI senses](docs/navigation-and-senses.md)
- [Exporting your game](docs/exporting.md)
- [Extensions](docs/extensions.md)
- [Using AI agents with the editor](docs/ai-agents.md)

**Working on the engine**

- [Building from source](docs/building.md)
- [How the engine works](docs/architecture.md)

## Contributing

Found a bug, or have an idea? [Open an issue](https://github.com/Bobism-2009/eyescire-engine/issues).
For code changes, start with [How the engine works](docs/architecture.md), then
send a pull request.

## Third-party software

Eyescire Engine includes Box2D, Jolt Physics, ufbx, cgltf, stb_image and planck.js
(MIT), and Filament (Apache 2.0). Their license texts are with their code in
`third_party/`, or inside the file itself.
