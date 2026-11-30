# Monitors and layouts

`src/layout.c` is pure geometry (no raylib); the GUI passes in what raylib reports. It is tested
with synthetic monitor setups, including negative coordinates, stacked monitors and a window
smaller than requested.

## Coordinates

| Space | Origin | Used for |
|---|---|---|
| desktop | the OS desktop (can be negative) | monitor geometry, the editor window's position |
| canvas | top-left of the editor window | drawing and mouse |
| normalized | 0..1 of a monitor region | saved window rectangles and layout slots |

In desktop mode every used monitor's canvas region is its desktop rectangle clipped to the editor
window as it really is (`Layout_ToCanvas`). Parts of the window outside every monitor are never a
region.

## Monitor ids

Monitors are saved as `[monitor.monitorNN]` in `workspace/active.ini`. At start and whenever the
connected monitors change, detected monitors are matched to saved ones (`Layout_MatchMonitors`):

1. same name and same geometry,
2. same name,
3. same geometry.

Better matches are taken first. A saved monitor that is not detected is kept as disconnected with
its windows. A detected monitor with no match gets the next free id `monitorNN` and the `free`
layout.

## Layouts

A layout is a list of slots, each a normalized rectangle of the monitor region.

| id | Slots |
|---|---|
| `free` | none (windows float) |
| `single` | `main` |
| `two_columns` | `left`, `right` |
| `two_rows` | `top`, `bottom` |
| `grid_2x2` | `top_left`, `top_right`, `bottom_left`, `bottom_right` |
| `three_columns` | `left`, `center`, `right` |
| `left_main` | `main` (left 2/3), `top_right`, `bottom_right` |
| `top_main` | `main` (top 2/3), `bottom_left`, `bottom_right` |

Custom layouts are files in `workspace/layouts/<id>.ini` (a custom layout with the id of a
built-in one replaces it):

```ini
[layout]
id=wide
name=Wide and narrow

[slot.wide]
x=0
y=0
width=0.8
height=1

[slot.narrow]
x=0.8
y=0
width=0.2
height=1
```

Slot ids follow the ID rules; at most 16 slots; rectangles must lie inside 0..1 with a positive
size (`Layout_Check`). `video workspace layouts` lists all layouts; `video workspace monitor ID
layout LAYOUT` sets one.

## Docking rules

- A window is docked when `[window] docked=true` and its monitor's layout has its `slot`. Then
  the slot decides its rectangle; `x y width height` are kept for when it floats again.
- A drop docks only on the target in the middle of a slot (`Layout_SlotTarget`, at most
  260×160 px); a drop elsewhere floats the window and keeps it inside its monitor
  (`Layout_KeepInside`).
- Two windows never share a slot: a drop on a taken slot swaps them; the other window takes the
  dragged window's previous slot, or its previous floating rectangle.
- `maximized=true` fills the monitor region and wins over docking.
