# Effects

Fire, smoke, sparks, magic, falling leaves: anything made of many small moving
pictures. Effects are for 3D scenes. The graphics card moves the particles, so a
scene can have a hundred thousand of them.

## Put one in a scene

Right-click in the 3D view, or press **+ Add**, and pick one from **Effects**:

| | |
|---|---|
| Fire and smoke | Campfire, Torch, Big Fire, Chimney Smoke, Steam |
| Sparks | Welding Sparks, Explosion, Muzzle Flash, Fireworks |
| Magic | Magic Swirl, Healing Aura, Portal Ring, Pickup Sparkle |
| Nature and dust | Dust Puff, Falling Leaves, Fireflies, Floating Dust, Bubbles |

It plays right away in the editor. Explosions and other bursts play once in a game;
in the editor they repeat while they are selected, and **Play again** starts them over.

To begin with something plain, use **3D Object > Particles**.

## Change it

Select it and open **Particles** in Details.

- **Ready-made effects** swaps it for another one.
- **Plays at the start**: off, and it waits until a script or blueprint starts it.
- **Amount** and **Size of it all** change the whole effect at once.
- **Layers** are what it is made of. A campfire has flames, a glow, smoke, embers
  and a light. The eye hides a layer. The buttons add, copy, move and delete.

Each layer has four pages:

| Page | What is there |
|---|---|
| Look | Shape or your own picture, brightness, size, glow, how the scene lights it, spin |
| Amount | A steady stream or bursts, how many, how long they live, where they appear |
| Motion | Direction, speed, gravity, wind, swirl, turbulence, and what happens at the ground |
| Curves | Color, opacity, size, speed and brightness from birth to end |

On a curve, click to add a point and drag it. Right-click a point to take it away.
Color works the same way on the bar: click a marker, then pick its color below.

The **Light** shape is a lamp instead of particles. The eight nearest to the camera
light the scene.

A layer is left out while its particles are too small to see from the camera: about
150 times their own size away, and never closer than 1600 pixels. So a whole town can
have fires.

## Play one from a script

```nexa
#include <eyescire/script>

fn script_update() {
    if (action_pressed("Fire")) play_effect("Explosion", 0.0, 100.0, 200.0);
}
```

| Function | What it does |
|---|---|
| `play_effect(name, x, y, z)` | Plays an effect once at a place. Gives a number for `stop_effect` |
| `play_effect_sized(name, x, y, z, percent)` | The same, larger or smaller |
| `play_effect_on(object, name, size)` | In the middle of an object. `1.0` is as it was made |
| `stop_effect(id)` | Ends one early. What is in the air lives out its time |
| `start_particles(object)`, `stop_particles(object)` | For an effect that is in the scene |
| `particles_on(object)` | Whether it is playing |
| `set_particles_amount(object, percent)` | More or fewer |
| `set_particles_size(object, percent)` | Larger or smaller |
| `set_particles_effect(object, name)` | Changes it to a ready-made one |

The name is one from the menu, or the name of an effect in your scene. So you can set
up your own, turn off **Plays at the start**, and play it anywhere by its name.

Blueprints have **Play Effect**, **Start Particles** and **Stop Particles**.

## Good to know

- The ground that particles land on is measured around the effect, up to 16 m away.
  Steep and small shapes are not exact.
- Large see-through smoke costs more than many small sparks.
- 2D scenes have the simpler particle spray, with a picture you pick.
