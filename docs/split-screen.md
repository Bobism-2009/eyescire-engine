# Split screen

Two to four people can play on one PC. Each has a camera, controls and values of
their own, and the screen splits by itself. It works in 3D scenes.

## Setting it up

1. Make the game for one player: a character, and a camera that is the main camera.
2. Select the character and set **Player** to **1** in Details. Do the same for its
   camera.
3. Duplicate both, and set the copies to **2**. Move the second character a little to
   the side.
4. Press Play.

Repeat with **3** and **4** for more. The script or blueprint does not change: each
copy hears only its own player and keeps its own values.

With two players the screen is halved. With three or four it is in quarters, and with
three the last quarter stays empty.

## What the player number does

| Object | With a player number |
| --- | --- |
| Camera | Is that player's part of the screen |
| Character, or anything with a script or blueprint | Hears only that player's keys, mouse and gamepad. The main camera it finds is that player's |
| Text, pictures and other interface | Shows in that player's part of the screen, laid out to fit it |
| Anything inside one of these | Belongs to the same player |

**All** means everyone. Scripts on such an object hear every keyboard and gamepad,
and interface is drawn over the whole screen.

## Who plays with what

Whoever presses a button first is player 1. The next device that is used is player 2,
and so on. A device is a gamepad, or the keyboard with the mouse.

Two people can share a keyboard. When one is already playing with it and there is room,
Enter brings in the second:

| | Left side | Right side |
| --- | --- | --- |
| Move | W, A, S, D | Arrow keys |
| Jump | Space | Enter |
| Use | E | / |
| Attack | Left mouse button | . |
| Run | Left Shift | Right Shift |

The mouse stays with the left side. This works for games that use
[controls](saving-zones-controls.md#controls), such as `action_down("Jump")`. If you
give an action a key on the right side of the keyboard yourself, that one is used
instead of the key above. A script that asks for a certain key, such as
`key_down(VK_W)`, hears it only when it is on its player's side.

## World Settings

Under **Split Screen**:

| Setting | What it does |
| --- | --- |
| Players | **All at once**: everyone is there from the start. **Join**: the game starts with one, and the others come in when they press a button |
| Two players | **Side by side**, or **Stacked**: one above the other |
| Share keyboard | Whether Enter brings in a second player on the keyboard |

Until a player joins, their character, camera and interface are not in the game.

## Blueprints

| Node | Does |
| --- | --- |
| On Player Joined | Runs when someone joins while the game is going, with their number |
| Players In Game | How many are playing, and the most the scene has room for |
| Is Player In Game? | Whether a certain player is |
| Add Player, Remove Player | Lets the next one in, or takes one out |
| Set Player | Gives an object to a player |
| Player Of | Whose object it is, for knowing who touched a coin |

## Scripts

```nexa
fn script_update() {
    let side: float = action_axis("Left", "Right");   // this object's player
    if (player_action_pressed(2, "Pause")) remove_player(2);
}
```

| Function | Does |
| --- | --- |
| `player_of(object)`, `set_player(object, player)` | Whose it is: 1 to 4, or 0 |
| `player_count()`, `player_limit()` | How many are playing, and the most there can be |
| `player_in_game(player)`, `player_joined(player)` | Whether they are in, and whether they came in this frame |
| `add_player()`, `remove_player(player)` | Lets the next one in and gives their number, or takes one out. The last one cannot leave |
| `player_camera(player)` | Their camera |
| `player_device(player)`, `set_player_device(player, device)` | What they play with: 0 nothing yet, 1 keyboard and mouse, 2 left side, 3 right side, 4 to 7 gamepads |
| `player_action_down`, `player_action_pressed`, `player_action_released`, `player_action_strength` | An action of one player: `(player, name)` |
| `player_action_axis(player, minus, plus)` | One number from -1 to 1 |

## Good to know

- Every part is a whole picture of its own, so four players cost much more than one.
  If it gets slow, lower the shadow and cloud quality first.
- Sounds are as loud as they are for the nearest player.
- Rain and snow fall around all of the cameras.
- The values of a script are its own for each player. To share something, such as a
  score for the team, use `save_set` and `save_get`, or send an event.
- 2D scenes do not split yet.
