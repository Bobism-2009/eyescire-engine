# Game UI

## Game UI layout

**Game UI layout**, 2D and 3D. UI is designed on a 1280 x 720 canvas. On
screen the canvas always stays 720 units tall, so text keeps its size:
wider screens get more room across, narrower ones less.

- **Anchors** (Details > Layout): **Across** Left / Center / Right /
  Stretch and **Down** Top / Middle / Bottom / Stretch say where an
  element stays when the screen (or its parent panel) is wider or
  narrower than designed. Stretch grows it with the parent. Older
  scenes and new elements get anchors from where they sit (by thirds;
  an element spanning most of its parent stretches).
- **Screen preview:** the button at the top right of the UI tab previews
  16:9, 16:10, 4:3, 21:9 and a 9:16 phone. Yellow marks show each
  selected element's anchor.
- **Panel layouts:** a panel's **Children** can be **Free** (placed by
  hand), **Row**, **Column** or **Grid** (**Columns**), with
  **Spacing**, **Padding**, **Align** start / center / end and **Fill
  across**. Children are placed in depth order; hidden ones leave no gap.
  Elements a layout places can't be dragged; change the panel instead.
- **Resizing:** with the Scale tool (R), drag a side or corner. The text
  follows the height of the box, as long as a one-line caption still fits
  across; words too tall for the box get room before they grow. A label
  never cuts off its own words. Hold Ctrl to keep the box's shape. **Text size** in Details
  sets the text alone.
- **Scroll:** a panel with **Scroll** on clips its children and scrolls
  them with the mouse wheel (a Row panel scrolls sideways), with a thin
  scrollbar.
- The desktop 2D player and web exports show the game at 16:9 with bars,
  so anchors only change things in the 3D player, which fills the
  window. Layouts and scrolling work everywhere.
- Scripts: `ui_rx/ry/rw/rh(slot)` (the rect on screen, in canvas units),
  `ent_ui_layout` / `ent_set_ui_layout(slot, which, v)` (0 anchor across,
  1 anchor down, 2 layout, 3 spacing, 4 padding, 5 align, 6 columns,
  7 fill, 8 scroll), `ui_scroll_y` / `ui_set_scroll_y` / `ui_scroll_max_y` (and `_x`).
  MCP: `update_entity` with `ui_anchor_x/y`, `ui_layout`, `ui_gap`,
  `ui_pad`, `ui_layout_align`, `ui_columns`, `ui_fill`, `ui_scroll` and
  `ui_scroll_y`; `get_entity` also returns `ui_rect`.

## Game UI looks

**Game UI looks** (Details > Looks), 2D and 3D, desktop and web.

- **Themes:** named looks saved in the project (`ui_themes.cfg`). A theme
  sets the panel, button, accent (bars, sliders, checks, toggles, fields),
  track and text colors, corners, border, gradient, font, text outline,
  text shadow or glow, and box glow. An element picks a theme, or **None**,
  or takes its parent's, so a theme on a panel styles everything inside.
  Start from Dark (the clean modern default: quiet dark panels, thin
  borders, a blue accent), Light, Fantasy or Sci-fi, or copy another
  theme; edit
  it with **Edit theme** and every element using it changes. Values set
  on an element win over its theme. Theme edits undo with Ctrl+Z.
- **Fonts:** pick a `.ttf` / `.otf` from the project's assets per element
  (default: the theme's font). Fonts used are shipped in exports,
  including web. Without a font file, game UI text uses Roboto, the
  editor's own font, in 2D and 3D. Exports carry it in a `fonts` folder
  beside the game; if that folder is missing, the system's sans is used.
- **Built-in look:** new elements match the editor: neutral gray panels
  and flat buttons, near-black fields and tracks, a blue accent and small
  corners. The Dark theme preset is the same look. Elements made before
  this keep the color stored in them: change it in the Details, or give
  the screen a theme to restyle everything on it at once.
- **Effects:** gradient fill (down, across or diagonal, with an end color
  or a shade), text outline, text drop shadow or glow, and a soft glow
  around a box. They start subtle; use them sparingly.
- Dark buttons get lighter on hover and press; light ones darker.
- Panels and buttons sit on a soft shadow (Details shadow setting),
  buttons have a faint top highlight, and captions use the semibold cut
  at about 44% of the box height. Game UI text is drawn with ClearType
  so small sizes stay crisp.
- **Nine-slice:** an image on a panel or button stretches without blurring
  its corners. Set the four cut lines by dragging the yellow guides over
  the picture preview.
- Scripts: `ent_ui_style` / `ent_set_ui_style(slot, which, v)`,
  `ent_ui_theme` / `ent_set_ui_theme`, `ent_ui_font` / `ent_set_ui_font`,
  `ui_style(slot, which)` (the resolved value), and `ui_theme_count`,
  `ui_theme_name`, `ui_theme_add`, `ui_theme_get` / `ui_theme_set`,
  `ui_theme_rename`, `ui_theme_remove`. MCP: `update_entity` with
  `ui_theme`, `ui_font`, `ui_nine*`, `ui_gradient*`, `ui_text_*`,
  `ui_glow*`; `eyescire_ui_theme` lists, adds, sets, renames and removes
  themes. Colors are `0xRRGGBB` or `'#rrggbb'`.
- Linux builds draw gradients as a flat average and skip glows and text
  effects.

## Game UI behavior

**Game UI behavior** (Details > Behavior), 2D and 3D, desktop and web.

- **Show and hide animations:** each element can fade, slide in from a
  side, grow or shrink when it appears and when it hides, with its own
  time and easing (smooth, in-out, overshoot, bounce, speed up, linear).
  Children move and fade with their parent. **Preview appear** /
  **Preview hide** play the animation in the editor without changing
  anything.
- **Screens:** mark a top-level panel as a Screen. Opening one hides the
  other screens and remembers where you came from, so Back or Escape
  returns to the previous screen with focus where it was. A screen can
  name its first focused element.
- **On click** (buttons): open a screen, go back, or show / hide an
  element, with no script.
- **Keyboard and gamepad focus:** in a screen, the arrow keys, WASD, the
  d-pad or the left stick move focus to the nearest element in that
  direction (an accent ring shows it); Tab / Shift+Tab work anywhere.
  Enter, Space or A press; Left/Right change a slider; Escape or B go
  back. Any element can name where Up/Down/Left/Right go instead. Moving
  the mouse hides the ring.
- **Gamepad:** XInput on Windows, `/dev/input/js*` on Linux, the browser
  Gamepad API on web, up to 4 pads.
- Scripts: `ui_show(slot)` / `ui_hide` / `ui_toggle` (animated),
  `ui_show_named(name)` / `ui_hide_named` / `ui_toggle_named`,
  `ui_animating`; `open_screen(name)`, `screen_back()`,
  `current_screen()`, `screen_depth()`; `tween(slot, what, to, seconds,
  ease)` for x, y, w, h, rot, alpha, color, value, offset_x, offset_y,
  scale, opacity and text_size, with `tween_stop` and `tweening`;
  `ui_focused()` / `ui_focus_on(slot)`. Gamepad: `pad_connected(pad)`,
  `pad_down` / `pad_pressed` / `pad_released(pad, PAD_A ... PAD_RIGHT)`
  and `pad_axis(pad, PAD_LX ... PAD_RT)`; pad -1 means any pad.
  MCP: `update_entity` with `ui_show_anim`, `ui_show_ms`, `ui_show_ease`,
  `ui_hide_anim`, `ui_hide_ms`, `ui_hide_ease`, `ui_slide_by`,
  `ui_screen`, `ui_click_action`, `ui_click_target`, `ui_first_focus`,
  `ui_focus_up/down/left/right`; `get_entity` also returns `ui_opacity`,
  `ui_scale`, `ui_animating` and `ui_focused`.

## Game UI widgets

**Game UI widgets**, 2D and 3D, desktop and web.

- **Dropdown** (Add > UI > Dropdown): the choices are typed in the
  Details one per row; the dot marks the one chosen at the start.
  In Play it opens a list (above the box when there is no room below)
  that takes the mouse, the wheel and the arrow keys; picking runs
  On click.
- **Tabs** (Add > UI > Tabs): a tab bar that comes with one page panel
  per tab as its children. Each tab shows its own page and hides the
  others; Left/Right switch tabs when the bar has focus.
- Dropdowns and tabs sit on the theme's track color (dark by default);
  the element's own color is the accent (the open edge, the check mark
  beside the chosen option and the line on top of the chosen tab).
- **Dialogs:** set Dialog to Yes on a top-level panel (Details >
  Behavior). When shown it dims everything behind it, takes the clicks
  and the keyboard / gamepad focus, and Escape or B closes it. New
  dialogs grow in. Scripts can also pop up a ready-made one:
  `dialog("Quit?", "Your progress is saved.", "Quit,Stay")`, then
  `dialog_answer()` gives the button pressed (once).
- **Tooltips:** any element can have one; it shows after half a second
  of the mouse resting on it, or under the element that has focus.
- **Disabled:** a button or control can be greyed out; clicks and focus
  skip it.
- **Button pictures per state:** Hover, Pressed and Disabled pictures
  swap in for the Sprite (Pressed falls back to Hover), nine-slice
  included, plus an optional **Icon** beside the text. Once a button
  has any of these, its picture is the whole face: no colored box is
  drawn behind it, so rounded or see-through edges stay clean. A
  disabled button with a Disabled picture keeps the picture and fades
  its words and icon.
- Scripts: `ui_selected(slot)`, `ui_select(slot, i)`,
  `ui_selected_text(slot)`, `ui_options` / `ui_set_options(slot,
  "Easy\nNormal\nHard")`, `ui_set_disabled(slot, on)` / `ui_disabled`,
  `ui_set_tooltip(slot, text)`, `dialog`, `dialog_open()`,
  `dialog_answer()`. MCP: `update_entity` with `ui_options`,
  `ui_selected`, `ui_tooltip`, `ui_disabled`, `ui_dialog`,
  `ui_image_hover`, `ui_image_pressed`, `ui_image_disabled` and
  `ui_icon`; `get_entity` also returns `ui_selected_text` and
  `ui_dialog_open`.

## Rich text

**Rich text** in every UI text (labels, buttons, tooltips, dialogs,
radial options), desktop and web. Text with no markers draws as before.

- `[b]bold[/b]`, `[i]italic[/i]`, `[color=yellow]...[/color]` (a name
  or `#rgb` / `#rrggbb`), `[size=28]...[/size]`, `[img=icons/coin.png]`
  for a small picture inside the line, and `[[` for a literal `[`.
- Example: `Press [b]E[/b] to buy [color=gold]50[/color] [img=coin.png]`.
- Outlines, shadows and the other text effects apply to every piece.
  Text fields show what the player typed as it is.

## Inventory

**Inventory** (Add > UI > Inventory slot / Inventory grid). A slot shows
an item picture and a count; the grid is a panel with ten slots in a
Grid layout.

- In Play, drag an item onto another slot to move it; the same item
  stacks (up to the slot's Stack limit), a different one swaps. With
  the keyboard or gamepad, press on a slot to pick an item up and press
  on another to put it down; Escape or B puts it back. Hovering a slot
  shows the item's name.
- Details: Item id, Name, Picture, Count, Stack limit, On click.
- Scripts (where = a slot, or a panel holding slots):
  `slot_give(where, "potion", "potion.png", 3)` (returns how many did
  not fit), `slot_give_named(..., "Health potion", 3)`,
  `slot_take(where, "potion", 1)`, `slot_total(where, "potion")`,
  `slot_set`, `slot_clear`, `slot_move(from, to)`, `slot_item`,
  `slot_count`, `slot_picture`, `slot_name`, `slot_set_name`, and
  `slot_changed(slot)` (1 once after the player moved items in or out).

## Radial menu

**Radial menu** (Add > UI > Radial menu): options one per line (an
`[img=]` marker gives an option an icon). Pick a key and a gamepad
button in Details; in Play, hold it to open the wheel over the
element, aim with the mouse or the left stick, and let go to pick (On
click runs). Escape, B or a right click cancels. The wheel is hidden
until it opens.

- Scripts: `radial_open(slot)` (then a click picks), `radial_close()`,
  `radial_is_open(slot)`, `radial_picked(slot)` (1 once after a pick),
  `radial_choice(slot)`, `radial_choice_text(slot)`.
- MCP: `update_entity` with `ui_item`, `ui_item_image`, `ui_item_name`,
  `ui_item_count`, `ui_stack_max`, `ui_radial_key`, `ui_radial_pad`;
  `get_entity` also returns `ui_radial_open`.
