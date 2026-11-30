#pragma once
// Monitors, the single virtual-desktop canvas, and per-monitor layouts of docking slots.
// Pure geometry (no raylib): the GUI feeds in what raylib reports, so all of this is tested
// with synthetic monitor configurations.
//
//   desktop coordinates : what the OS reports (can be negative)
//   canvas coordinates  : pixels inside the one raylib window (origin at its top-left)
//   normalized          : 0..1 relative to a monitor region (layouts, window geometry)

#include <stdbool.h>
#include "util.h"
#include "viewport.h"

#define LAYOUT_MAX_SLOTS    16
#define LAYOUT_MAX_MONITORS 16

typedef struct {
    char        id[ID_LEN];         // Stable key (monitor01...), kept across sessions
    char        name[NAME_LEN];     // As reported by the OS (e.g. "DP-3")
    int         index;              // Current OS index, -1 when not connected
    bool        connected;
    bool        enabled;            // Covered by the desktop workspace
    char        layout[ID_LEN];
    View_Rect   desktop;            // Desktop coordinates (last known when disconnected)
    View_Rect   canvas;             // Canvas coordinates, clipped to the real window size
} Layout_Monitor;

typedef struct {
    char        id[ID_LEN];
    View_Rect   rect;               // Normalized to the monitor region
} Layout_Slot;

typedef struct {
    char        id[ID_LEN];
    char        name[NAME_LEN];
    Layout_Slot slots[LAYOUT_MAX_SLOTS];
    int         slot_count;
    bool        builtin;
} Layout;

// > MONITORS
// Bounding rectangle (desktop coordinates) of the enabled, connected monitors.
View_Rect   Layout_DesktopBounds(const Layout_Monitor *monitors, int count);
// Sets every monitor's canvas rectangle for a raylib window at `window_desktop` (desktop
// position and the size the window really got). Areas outside a monitor are never a region.
void        Layout_ToCanvas(Layout_Monitor *monitors, int count, View_Rect window_desktop);
// Matches detected monitors to saved ones (same name and geometry, then same name, then same
// geometry). Saved monitors that are not detected are kept, marked disconnected. New monitors
// get fresh ids. `saved` is updated in place; returns the new count.
int         Layout_MatchMonitors(Layout_Monitor *saved, int saved_count, const Layout_Monitor *detected, int detected_count);
// Region (monitor index in the array) containing the canvas point, or -1. Only connected and
// enabled monitors with a canvas area count.
int         Layout_RegionAt(const Layout_Monitor *monitors, int count, float x, float y);
// The usable region with the largest overlap with `rect`, else the nearest one, else -1.
int         Layout_BestRegion(const Layout_Monitor *monitors, int count, View_Rect rect);
bool        Layout_RegionUsable(const Layout_Monitor *monitor);
int         Layout_FindMonitor(const Layout_Monitor *monitors, int count, const char *id);

// > RECTANGLES
View_Rect   Layout_FromNormalized(View_Rect normalized, View_Rect region);
View_Rect   Layout_ToNormalized(View_Rect rect, View_Rect region);
// Moves (and shrinks if needed) `rect` so it lies inside `region`.
View_Rect   Layout_KeepInside(View_Rect rect, View_Rect region);

// > LAYOUTS
int         Layout_BuiltinCount(void);
const Layout *Layout_Builtin(int index);
bool        Layout_LoadFile(const char *path, Layout *layout);
bool        Layout_SaveFile(const char *path, const Layout *layout);
bool        Layout_Check(const Layout *layout);
int         Layout_FindSlot(const Layout *layout, const char *slot_id);
// Slot under a canvas point inside `region`, or -1.
int         Layout_SlotAt(const Layout *layout, View_Rect region, float x, float y);
// Inner target area of a slot (where a drop docks the window).
View_Rect   Layout_SlotTarget(View_Rect slot_canvas);
