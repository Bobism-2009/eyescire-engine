# Saving, trigger zones and controls

Three things most games need: keeping the player's progress, noticing when
someone walks into an area, and controls the player can change. All of them work
in 2D and 3D, with blueprints or scripts.

- [Saved games](#saved-games)
- [Settings](#settings)
- [Trigger zones](#trigger-zones)
- [Controls](#controls)

## Saved games

A save keeps three things:

- **Which scene** is open.
- **Saved values:** numbers and text under a name, such as `coins`.
- **Objects:** the ones where you ticked **Keep in saves**, under **Saved Games**
  in Details. A save keeps where such an object is, how it looks, how it moves,
  its blueprint's values, and whether it is gone.

Tick the player, doors, and things that can be picked up. Leave walls and
scenery alone, since they come back with the scene.

Saves are numbered, so a game can have several.

### With blueprints

The nodes are in the **Saving** group.

| Node | Does |
| --- | --- |
| Save Number, Save Text | Remembers a value under a name |
| Saved Number, Saved Text | Reads it back. **If None** is what you get when there is none yet |
| Save Game | Writes a numbered save |
| Load Game | Goes back to a numbered save. **No Save** runs when there is none |
| Is There A Save? | For a Continue button. Also gives when it was made |
| Delete Save | Removes a numbered save |
| Forget Saved Values | Empties the values, for a new game |

A checkpoint is a Trigger Zone with a blueprint: **On Zone**, then **Save Game**.

### With scripts

```nexa
fn script_update() {
    if (key_pressed(VK_F5)) {
        save_set("coins", 12.0);
        save_game(1);
    }
    if (key_pressed(VK_F9) && save_exists(1)) load_game(1);
}
```

| Function | Does |
| --- | --- |
| `save_set(name, number)`, `save_set_text(name, text)` | Remembers a value |
| `save_get(name, if_none)`, `save_get_text(name, if_none)` | Reads it back |
| `save_has(name)`, `save_remove(name)`, `save_clear()` | Checks, forgets one, forgets all |
| `save_game(slot)`, `load_game(slot)` | Writes or loads a save. False if it did not work |
| `save_exists(slot)`, `save_delete(slot)` | Checks for a save, or removes it |
| `save_when(slot)`, `save_scene(slot)` | When it was made, and in which scene |
| `ent_set_keep_in_save(object, on)`, `ent_keep_in_save(object)` | The Keep in saves tick |

### Good to know

- `save_set` only remembers. Nothing is on the disk until `save_game`.
- Loading waits until the scripts of that frame are done, then opens the scene
  and puts everything back. **On Start** does not run again for a blueprint whose
  values were in the save.
- Not kept: objects made while playing, and the variables of a script. Put what
  matters in a saved value. Broken glass is whole again after loading.
- Loading a save made inside a Trigger Zone counts as entering the zone, unless
  the zone works only once and was already used.
- Saves are in `%LOCALAPPDATA%\Eyescire\saves\<game>` on Windows and
  `~/.local/share/eyescire/saves/<game>` on Linux. The folder is named after the
  project, so renaming the project starts with no saves.
- Play in the editor uses the same folder. **Project Settings > Project** has
  buttons to open it and to delete every save.
- If a save is damaged, the copy from before it is used.
- The web export does not run scripts or blueprints, so it has no saves.

## Settings

Settings belong to the player, not to one save: volume, difficulty, the best
score. They are written by themselves, with no need for `save_game`.

```nexa
setting_set("volume", 0.5);
let volume: float = setting_get("volume", 1.0);
```

`setting_set_text` and `setting_get_text` do the same for text. In blueprints,
set **Kept in** to **Settings** on **Save Number** and **Saved Number**.

## Trigger zones

A Trigger Zone is an invisible box that notices what comes in and goes out. Add
one with **Add > Zones & Navigation > Trigger Zone**, then move, turn and resize
it like any other object. The outline shows only in the editor.

Select it to set it up in Details:

| Setting | What it does |
| --- | --- |
| Who | The names it watches for, with commas between them. `Enemy` also counts `Enemy 2`. Empty means anything that moves |
| Tells | The name of the object that gets the events |
| On enter | Sent when the first one comes in. `open` unless you change it |
| On leave | Sent when the last one has left. `close` unless you change it |
| Only works once | It works a single time |

The Door example blueprint already listens for `open`. Set **Tells** to the door, and
it opens when the player walks in. There is nothing else to connect.

A hidden zone is switched off.

**Do your own thing.** Put a blueprint on the zone and use **On Zone**. It runs
**entered** and **left** for every object, and **object** is the one it was.
**What Is In Zone** says how many are inside.

In a script on the zone:

```nexa
fn script_update() {
    let who: int = zone_entered(eng_self());
    if (who >= 0) eng_log(ent_name(who) + " came in");
}
```

| Function | Gives |
| --- | --- |
| `zone_entered(zone)`, `zone_left(zone)` | The object that came in or left this frame, or -1. When several come at once, they follow one per frame |
| `zone_has(zone, object)` | Whether that object is inside |
| `zone_count(zone)`, `zone_object(zone, i)` | How many are inside, and each of them |

`ent_set_zone_who`, `ent_set_zone_to`, `ent_set_zone_enter`,
`ent_set_zone_leave` and `ent_set_zone_once` change its settings while playing.

## Controls

An action is a name, such as Jump, with the keys, mouse buttons and gamepad
buttons that do it. Your game asks for the action, so it works on a keyboard and
on a gamepad, and players can change the button.

**Project Settings > Controls** lists them. Every project starts with these:

| Action | Keyboard and mouse | Gamepad |
| --- | --- | --- |
| Left, Right, Forward, Back | A, D, W, S and the arrow keys | Left stick, D-pad |
| Jump | Space | A |
| Use | E | X |
| Attack | Left mouse button | Right trigger |
| Run | Shift | Left bumper |
| Pause | P | Start |

To add a control, press the button beside the action and then the key, mouse
button or gamepad button you want. Esc cancels. You can rename and remove
actions, and add your own.

### Using them

| Blueprint node | Script | Does |
| --- | --- | --- |
| On Action | `action_pressed("Jump")`, `action_released("Jump")` | True in the frame it is pressed or let go |
| Action Is Held | `action_down("Run")`, `action_strength("Run")` | True while held. Strength is 0 to 1, for sticks and triggers |
| Action Axis | `action_axis("Left", "Right")` | One number from -1 to 1 |
| Control For Action | `action_key_text("Jump")`, `action_pad_text("Jump")` | The button's name, for "Press Space to jump" |

### Letting players change them

| Blueprint node | Script | Does |
| --- | --- | --- |
| Change Control | `start_rebind("Jump", 0)` | The next key pressed becomes the control. Use 1 instead of 0 for the gamepad |
| Reset Controls | `reset_controls()` | Back to how the game came |

- If another action already uses that key, the two swap.
- Escape leaves the control as it was. `cancel_rebind()` does that from a script.
- While it waits, `rebinding()` is true and the button's name shows as `...`.
- Changes are kept for the next time the game runs.
- `action_count()` and `action_name(i)` list every action, for a controls menu.
