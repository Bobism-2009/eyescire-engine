# Looks

A look changes the colors of the whole 3D picture with one click: an old film,
a horror game, a dream. Looks need Filament, and work in the editor, in Play
and in exported games. The interface keeps its own colors.

## Pick one

Open **World Settings > Look** and click one. The strip on each button shows what
it does to sky, skin, grass and shade.

| | |
| --- | --- |
| Film | Film, Blockbuster, Black and White, Old Film |
| Dark | Horror, Night, Gritty, Noir |
| Bright | Dream, Golden Hour, Vivid, Pastel |
| Themed | Cold Winter, Desert Heat, Toxic, Neon |

- **Strength** mixes it with the plain colors.
- **Fine-tune** opens the sliders: brightness, contrast, color, warmth, green to
  pink, a hue and how much of it for the dark and for the light parts, faded
  black, dark edges, grain and soft glow. The small arrow puts the look back as
  it was.

Each scene has its own look. It works on top of bloom and color grading in
Settings > Graphics, which belong to the whole project.

## Look Zones

A Look Zone is an invisible box with a look of its own. Add one with
**Add > World > Look Zone** and fit it around a cave, a house or a swamp.

- The picture fades to the zone's look on the way in and back on the way out.
  **Fade** is in tenths of a second.
- It shows while the **camera** is inside. With **Who** filled in, such as
  `Player`, it shows while an object whose name starts like that is inside. Use
  that when the camera hangs far behind or above.
- A small zone inside a big one wins.
- In split screen every player sees the look of the place they are in.
- Fly into the box to see it while editing.

## From blueprints and scripts

**Set Look** fades the scene to a look, and **Look Now** tells which one is on the
screen. In a script:

```
set_look("Horror", 100, 2.0);   // name, strength 0 to 100, seconds
set_look("", 0, 2.0);           // plain colors again
if (look_now() == "Dream") { ... }
```

Look Zones win over Set Look. What a script changes lasts until Play stops or
another scene loads.
