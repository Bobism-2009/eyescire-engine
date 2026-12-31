# Blueprints

A blueprint is a script made of boxes and wires. Each box, called a node, does
one small thing. The wires say what happens next and where numbers come from.
You never have to write code.

![A blueprint open in the editor](images/blueprint.png)

- [Your first blueprint](#your-first-blueprint)
- [How wires work](#how-wires-work)
- [Adding nodes](#adding-nodes)
- [Keeping a graph readable](#keeping-a-graph-readable)
- [Values, and setting them in Details](#values-and-setting-them-in-details)
- [Blueprints that talk to each other](#blueprints-that-talk-to-each-other)
- [Making your own nodes](#making-your-own-nodes)
- [Ready-made examples](#ready-made-examples)
- [When something does not work](#when-something-does-not-work)
- [Shortcuts](#shortcuts)

## Your first blueprint

This makes a box move left and right with A and D, in a 2D scene.

1. In the bottom panel open **Project > Scripts**. Type `mover` in the box above
   **+ Script**, press **+ Blueprint** and pick **Empty**.
2. Find the node **Every Frame**. Drag from its **then** pin into empty space.
   A menu opens. Type `move by` and press Enter. The new node is already wired.
3. With **Move By** selected, set **Speed** to `300` in the side panel.
4. Drag from the **x** pin of Move By into empty space, type `axis` and press
   Enter. **Two-Key Axis** gives 1 while D is held and -1 while A is held.
   Pick other keys in the side panel if you like.
5. Press **Save**. Select a box in the scene, open **Script** in Details
   and give it `mover.nxa`. That is the script the blueprint turns into.
6. Press **Play**, and hold A or D.

## How wires work

There are two kinds of wires.

- **White wires are order.** They go from one step to the next. A step with no
  white wire going in never runs.
- **Colored wires carry something**, from the right side of one node to the left
  side of another.

| Color | Carries |
| --- | --- |
| White | Flow: what runs next |
| Green | A number |
| Red | True or false |
| Yellow | Text |
| Blue | An object from the scene |

An input with no wire uses the value you type in the side panel.

Every chain starts at an **event**, a node that runs by itself: **On Start**,
**Every Frame**, **On Key**, **On Touch**, **Every Few Seconds** and so on.

**On Start** normally runs once for every object that has the blueprint. Select it
and choose **Once In All** to run it a single time however many objects there are.
Blueprints from older versions keep that older way until you change them.

## Adding nodes

- **Right-click** empty space, or
- **drag a wire into empty space** to see only the nodes that fit that wire.

![The add menu](images/blueprint-add.png)

Type to search. Everyday words work too: `jump`, `timer` and `score` all find
something. Up and Down move through the list, Enter adds the node, and Esc closes
the menu. The card beside the list says what the highlighted node does, and the
side panel says it again whenever a node is selected.

You can also drag an object from the Outliner into the graph to use that object.

## Keeping a graph readable

- **Tidy** (or T) lines everything up from left to right. With a few nodes
  selected it only moves those. Undo brings the old places back.
- **C** puts a comment box around the selected nodes. Dragging its title moves
  everything inside.
- **Double-click a wire** to add a bend you can drag.
- **Functions** (the **+** beside the Event tab) hold steps you want to run from
  several places in one blueprint.

## Values, and setting them in Details

A value is something the blueprint remembers, such as lives or a speed. Click
empty space, then press **+ Value** in the side panel. Use **Get Value** to read it and
**Set Value** to change it. Every object keeps its own copy.

Turn on **Show in Details** for the ones you want to set per object. Then select
an object that uses the blueprint and look under **Script** in Details. One
enemy can have a speed of 80 and the next one 200, with the same blueprint.

## Blueprints that talk to each other

There are two ways.

**Send an event.** Good when you just want to say that something happened.

1. In the door's blueprint, add **On Event** and name it `open`.
2. In the button's blueprint, add **Send Event**, name it `open`, and wire the door
   into **to**. **Find Object** gets an object by its name.

The names have to be the same. **value** sends a number along, and **from** on the
other side is the object that sent it. **Send Event To Everyone** reaches every
object in the scene.

**Call a function.** Good when you want an answer back. Make a function in the other
blueprint, then add **Call On Object** and pick that blueprint and function.

Scripts can join in. See
[Talking to blueprints](scripting.md#talking-to-blueprints).

**Without any wires.** A [Trigger Zone](saving-zones-controls.md#trigger-zones) can send
`open` and `close` to an object when the player walks in and out.

## Saving the player's progress

The **Saving** group has nodes that write a save, load it, and remember numbers and
text. See [Saving, trigger zones and controls](saving-zones-controls.md).

## Playing effects

**Play Effect** plays an explosion, a puff of dust or any other effect where an object is.
**Start Particles** and **Stop Particles** work on one in the scene. See
[Effects](effects.md).

## Making your own nodes

Select a few nodes and press **Collapse Into One Node** in the side panel. Give it
a name. It is now a single node, and you find it under **My Nodes** in every
blueprint of the project.

Double-click it to look inside. What you change there changes it everywhere it is
used. Select **Inputs** or **Outputs** inside to add, rename or remove its pins.
**Back** returns to where you were.

Your nodes are saved in the project's `nodes` folder.

## Ready-made examples

**+ Blueprint** also offers working blueprints to start from. You get your own
copy, with comments, to change as you like.

| Example | What it does |
| --- | --- |
| Door | Slides open when the player is near, or when it is sent `open` |
| Pickup | Spins. When the player touches it, it sends everyone `picked up` and is gone |
| Enemy | Goes after the player when they come close, and sends them `hurt` on touch |
| Moving Platform | Glides between where you put it and a spot further on |
| Player | Moves with the Left, Right, Forward and Back [controls](saving-zones-controls.md#controls), keeps a score from pickups and loses health to enemies |

Door, Pickup and Enemy look for an object named `Player`. Speeds and distances are in the
Details.

## When something does not work

- **Look for badges.** A yellow or red mark on a node means a problem. Select the
  node to read what it is. The chip beside the blueprint's name jumps to the
  first one.
- **Watch it run.** Keep the blueprint open during Play. Nodes and wires light up as
  they run, and pins show their current numbers.
- **Use Log Message** to write a line in the Log and see whether a step is reached.
- **Check the object.** The blueprint only runs on objects that have it under
  Script in Details.

## Shortcuts

| Key | Does |
| --- | --- |
| Right-click | Add a node |
| T | Tidy |
| C | Comment around the selected nodes |
| Delete | Delete the selected nodes |
| Ctrl+Z, Ctrl+Y | Undo, redo |
| Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+D | Copy, cut, paste, duplicate |
| Ctrl+A | Select everything |
| Ctrl+F | Find a node |
| Ctrl-click | Add a node to the selection, or take it out |
| Drag empty space | Select several nodes |
| Mouse wheel | Zoom |
