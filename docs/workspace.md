# Workspace

The workspace is how the editor looks: which windows are open, where, what each player shows,
the timeline zoom, the monitors and their layouts. It is stored next to the project in
`workspace/`, separate from media, blocks and timelines, as plain INI files
([workspace-format.md](workspace-format.md)).

## Windows

Every panel is a window inside the editor: **1 Media + 2 Blocks** (the library),
**Inspector**, **3 Compositor** (the timeline, with its clip toolbar), the **Workspace panel**, and any number of **players** ([player.md](player.md)).
Windows are moved by their title bar and resized from their bottom edge. **Window** in the menu
bar opens players and toggles the panels. The first time a project is opened the editor creates
library, player, inspector and timeline in the classic arrangement. Players use imKairos' dark
theme; the Inspector (1 Media, 2 Block, 3 Compositor) and the Workspace panel (General,
Monitors, Presets) group their parts in tabs.

**Windows** in the menu bar lists every open window front to back; a click brings one to the
front. Its last item, **Reorder and edit windows...**, opens the **Windows** manager: the same list
with **Front / Up / Down / Back** buttons, and below it the properties of the selected window
(monitor, docked and slot, maximized, x / y / width / height normalized to the monitor; for players
also mode, volume, speed, mute and A/B repeat). Changes apply at once and are saved like any other
window change; the stacking order is saved as `[window] order`.

Title-bar buttons:

- **Max** fills the window's monitor area; again (or moving the window) restores it.
- **Minimal/Advanced** (`Tab`) and **Dup** on players.
- `x` closes the window; its file is removed from the workspace.

## Saving

- Changes are saved automatically about 0.8 s after the last change, never while a mouse button
  is down, and when the editor closes. Files are written atomically; unknown keys and comments
  survive.
- Player positions and play state are saved with every save. With **Resume playing players on
  open** (Workspace panel, `restore_playback=true`), players that were playing start again.
- The editor checks the workspace files every second. When they change on disk (a script, an
  agent, `video workspace ...`, git), it reloads them. If you had changed something in the last
  second, that change is not saved and the status bar says so.
- Files that cannot be read, or that name unknown sources, monitors, layouts or slots, are
  reported and left untouched (`video workspace validate`).

## Presets

A preset is a named snapshot of the workspace in `workspace/presets/<name>/`, with the same
files. Keep as many as you like.

- The **current preset** is the last one loaded or saved (green in the lists, `[workspace]
  preset` in `active.ini`). **Save preset** overwrites it without asking; with no current
  preset it asks for a name like Save as.
- **Save preset as...** (Window menu, **Save as...** in the Workspace panel) asks for a name,
  filled in with the next free default (`preset01`, `preset02`, ...): press Enter to take it,
  or type any name. A name that is not a valid id becomes one (`My edit` is saved as
  `my_edit`); an empty name takes the default. Saving with the name of an existing preset
  updates it. The saved preset becomes the current one.
- **Load preset: NAME** in the Window menu (the first 8) and **Load: NAME** in the Workspace
  panel (as many as its height fits; make it taller to see more) replace the active workspace
  with that preset.
- **Rename** and **Delete** next to each preset in the Workspace panel. Delete asks for a
  second click (**Sure?**). A deleted preset cannot be recovered.
- Presets change only when saved explicitly; the autosave never touches them.

## Desktop mode

**Desktop mode** (Window menu or Workspace panel) turns the editor into one borderless window
that covers every monitor marked **Used**. On X11 it is fullscreen over them
(`_NET_WM_FULLSCREEN_MONITORS`, `src/x11win.c`): it covers the panels and stays above them while
it is the active window; the launcher (Start / Meta) still opens on top. Each monitor is then a region: windows belong to the
monitor they overlap most and are stored relative to it, so they keep their place when monitors
are rearranged. The menu bar and status bar go to the monitor the editor window is on when
desktop mode starts; windows that belonged to the previous editor monitor go with them.
Leaving desktop mode restores the normal window's position and size, moved and shrunk onto a
connected monitor when monitors differ in size or the saved one is gone. On a monitor smaller
than 1600x900 (the Steam Deck's 1280x800) the first window takes 90% of it. When monitors change
in normal mode, a window left off screen or larger than its monitor is moved onto one.

Monitors are checked every 2 seconds. When one disappears, its windows are shown on the main
monitor but keep their assignment and go back when it returns. A new monitor gets a new id
(see [monitor-layouts.md](monitor-layouts.md)).

## Layouts and docking

Each monitor has a layout: a set of named slots. Drag a window by its title onto the small target
in the middle of a slot to dock it there (the targets appear while dragging; hold `Shift` to move
without docking). Dropping on a slot that is taken swaps the two windows. Moving or resizing a
docked window undocks it. **Dock windows** docks the floating windows of a monitor into its free
slots, front window first. **Layout** cycles the monitor's layouts; windows in slots the new
layout lacks stay where they are, floating.

## Limitations

- The editor runs through XWayland when an X display exists (it sets `XDG_SESSION_TYPE=x11`
  before opening the window). On native Wayland a window cannot be positioned, so desktop mode
  cannot work, and GLFW reports monitor sizes unrotated and unscaled (the Steam Deck screen as
  800x1280) beside logical positions. `VIDEO_WAYLAND=1` keeps native Wayland.
- Without X11 fullscreen, desktop mode depends on the window manager accepting a window larger
  than one monitor; KDE keeps normal windows inside the work area (panels excluded). The editor
  always uses the size it actually gets.
- Multi-monitor behaviour is tested with synthetic monitor configurations (`tst/test_engine.c`)
  and was verified on a Steam Deck screen (1280x800, 100%) beside a 1920x1080 monitor (125%):
  under XWayland they are 1600x1000 and 1920x1080 at different heights.
- A window can be shown on one monitor at a time; there are no separate OS windows.
