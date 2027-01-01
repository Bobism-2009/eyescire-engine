# Eyescire Engine

<p align="center">
  <img src="icons/eyescire.png" width="140" alt="Eyescire Engine logo">
</p>

## 2D and 3D game engine

**Eyescire Engine is a free and open source engine for making 2D and 3D games.**
Build scenes in a visual editor, add game logic with scripts or visual
blueprints, press Play, and export to Windows or Linux.

<p align="center">
  <img src="docs/images/editor.png" alt="The Eyescire editor with a 3D island scene open">
</p>

## Features

- **An editor with everything in one place:** scenes, object details, a script
  editor, assets and a Play tab.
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

Download **1.0** for Windows or Linux from
[Releases](https://github.com/Bobism-2009/eyescire-engine/releases/latest).

- **Windows 10 or 11:** unpack the zip and run `EyescireSetup.exe`. Leave
  **Install NexaC** ticked: it builds your scripts. Setup is not signed yet, so
  Windows may show a blue warning; choose **More info > Run anyway**.
- **Linux (64-bit, Ubuntu 24.04 or as new):** unpack the download and run
  `./install.sh`. Scripts also need
  [NexaC](https://github.com/Bobism-2009/Nexa-Lang/releases/latest).

To build it yourself, see [Building from source](docs/building.md).

The editor and your games run on Windows and Linux with the same look, 3D
included. Only Windows games can be exported with content protection, and each
system exports its own desktop games (Windows can also make Linux ones, with
WSL). Games also export to the web, 2D and 3D, as WebAssembly with their scripts
and blueprints.

## Start with a character

**New Project > Third Person** gives you an animated character that runs and
jumps, a camera that follows the mouse, and an area to try it in.

[How it works and how to change it](docs/projects.md#third-person).

## Documentation

**Making games**

- [The editor](docs/editor.md)
- [Projects and scenes](docs/projects.md)
- [Blueprints: making games without code](docs/blueprints.md)
- [Scripting](docs/scripting.md)
- [3D graphics and worlds](docs/3d.md)
- [Animation](docs/animation.md)
- [Game UI](docs/game-ui.md)
- [Navigation and AI senses](docs/navigation-and-senses.md)
- [Saving, trigger zones and controls](docs/saving-zones-controls.md)
- [Looks](docs/looks.md)
- [Split screen](docs/split-screen.md)
- [Effects](docs/effects.md)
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

Eyescire Engine includes Box2D, Jolt Physics, ufbx, cgltf, meshoptimizer,
stb_image, stb_image_write and miniaudio (MIT), Filament and the Roboto font (Apache 2.0). Their license texts are with their code in
`third_party/` and `fonts/`, or inside the file itself.
