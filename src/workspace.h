#pragma once
// Workspace: the presentation state of the GUI, kept apart from media, blocks and timelines.
//
//   workspace/active.ini           [workspace] settings and [monitor.<id>] sections
//   workspace/windows/<id>.ini     one file per window: [window] type and placement, plus
//                                  [player]... for players and [timeline] for timelines
//   workspace/layouts/<id>.ini     custom layouts (built-in layouts need no file)
//   workspace/presets/<name>/      named snapshots with the same active.ini and windows/
//
// Every file is plain INI written with the project's INI layer: unknown keys and comments
// survive saves, and files can be written by hand or by scripts (see docs/workspace-format.md).
// The active workspace is autosaved; presets are only written on explicit request.

#include <stdbool.h>
#include <stdint.h>
#include "layout.h"
#include "project.h"
#include "source.h"
#include "viewport.h"

#define WORKSPACE_DIR       "workspace"
#define WORKSPACE_FILE      "active.ini"
#define WINDOWS_DIR         "windows"
#define LEGACY_PLAYERS_DIR  "players"   // Read for older workspaces; moved to windows/ on save

typedef enum {
    EWs_Player,
    EWs_Library,
    EWs_Inspector,
    EWs_Timeline,
    EWs_Panel,          // Workspace configuration: monitors, layouts, windows, presets
    EWs_Manager,        // Windows: stacking order and the properties of every window
    EWs_Count
} EWs_Type;

typedef struct {
    ESource     source_type;
    char        source[ID_LEN];
    bool        edit_mode;          // false = compact
    int64_t     position_ms;
    bool        playing;
    double      speed;
    float       volume;
    bool        muted;
    bool        repeat;
    int64_t     a_ms;               // -1 when unset
    int64_t     b_ms;
    View_State  view;
    bool        low_quality;        // LQ: decode at most 960x540; HQ (default): at the size on screen
    bool        fsr;                // FidelityFX FSR 1 upscaling and sharpening when drawn
} Ws_Player;

typedef struct {
    char        timeline[ID_LEN];   // Empty: the project's default timeline
    float       px_per_second;      // 0: fit the whole timeline
    int64_t     scroll_ms;
    int64_t     playhead_ms;
    char        player[ID_LEN];     // Player window the playhead drives
} Ws_Timeline;

typedef struct {
    char        id[ID_LEN];
    EWs_Type    type;
    char        monitor[ID_LEN];    // Assigned monitor (kept while that monitor is away)
    bool        docked;
    char        slot[ID_LEN];
    View_Rect   rect;               // Normalized to the monitor region
    bool        maximized;
    int         order;              // 0 = front
    Ws_Player   player;
    Ws_Timeline timeline;
} Ws_Window;

#define WS_LOOP_CACHE_AUTO  (-1)

// Compositor grid (workspace `grid`): lines drawn and snapped to while snap is on.
typedef enum {
    EWs_Grid_Off,
    EWs_Grid_Second,        // 1s
    EWs_Grid_HalfSecond,    // 0.5s
    EWs_Grid_Frame,         // frame: the export fps
    EWs_Grid_Count
} EWs_Grid;

const char *Ws_GridName(EWs_Grid grid);

typedef struct {
    char            name[NAME_LEN];
    bool            desktop_mode;
    bool            restore_playback;   // Resume players that were playing when saved
    int             loop_cache_gb;      // Loop cache limit for all players: WS_LOOP_CACHE_AUTO, 0 = off, or GB
    bool            minimal;            // Minimal audio player instead of the editor windows
    bool            import_copy;        // Imports from the editor copy files into the project's media/
    bool            snap;               // Compositor: mouse edits snap to edges, marks and the grid
    EWs_Grid        grid;
    bool            ruler_frames;       // Compositor ruler in frames of the export fps (else time)
    View_Rect       normal_window;      // Desktop geometry of the normal window (0 size: default)
    char            preset[ID_LEN];     // Preset last loaded or saved ("" = none): Save overwrites it

    Layout_Monitor  monitors[LAYOUT_MAX_MONITORS];
    int             monitor_count;

    Ws_Window       *windows;
    int             window_count;
    int             window_cap;

    Layout          *layouts;           // Built-in layouts followed by workspace/layouts/*.ini
    int             layout_count;
    int             layout_cap;

    Project_Issues  issues;             // Problems found while loading (files are left untouched)
} Workspace;

const char *Ws_TypeName(EWs_Type type);
bool        Ws_ParseType(const char *text, EWs_Type *out);
Ws_Window   Ws_DefaultWindow(EWs_Type type);

void        Workspace_Init(Workspace *ws);
void        Workspace_Free(Workspace *ws);
// Reads `dir` (missing files give an empty workspace) and the layouts in `layouts_dir`.
bool        Workspace_Load(Workspace *ws, const char *dir, const char *layouts_dir);
// Writes active.ini and one file per window (atomic replacement, unknown keys kept). Files of
// windows that no longer exist are removed from windows/; players found in the legacy players/
// folder are moved to windows/.
bool        Workspace_Save(const Workspace *ws, const char *dir);
int64_t     Workspace_Signature(const char *dir);

void        Workspace_Dir(const Project *project, char *out, size_t size);
void        Workspace_LayoutsDir(const Project *project, char *out, size_t size);
bool        Workspace_PresetDir(const Project *project, const char *name, char *out, size_t size);
int         Workspace_ListPresets(const Project *project, char ***out_names);
// First free default preset name: preset01, preset02, ...
void        Workspace_NextPresetName(const Project *project, char *out, size_t size);
// Preset name from free text: kept when it is already a valid id, otherwise made into one
// ("My edit" -> "my_edit"); empty text gives the next default name.
void        Workspace_PresetNameFrom(const Project *project, const char *text, char *out, size_t size);
bool        Workspace_PresetExists(const Project *project, const char *name);
bool        Workspace_SavePreset(const Project *project, const Workspace *ws, const char *name);
bool        Workspace_LoadPreset(const Project *project, const char *name, Workspace *out);
// Removes the preset's workspace files (active.ini, windows/, legacy players/) and its folders
// when they are left empty; other files in the folder are not touched.
bool        Workspace_DeletePreset(const Project *project, const char *name);
// Renames the preset folder; the new name must be a valid id not used by another preset.
bool        Workspace_RenamePreset(const Project *project, const char *name, const char *new_name);

Ws_Window  *Workspace_Find(Workspace *ws, const char *id);
Ws_Window  *Workspace_Add(Workspace *ws, EWs_Type type, const char *wanted_id);
bool        Workspace_Remove(Workspace *ws, const char *id);
const Layout *Workspace_FindLayout(const Workspace *ws, const char *id);
Layout_Monitor *Workspace_FindMonitor(Workspace *ws, const char *id);

// Points players showing `type` `id` at `new_id`, in the active workspace and every preset
// (file edits keep comments and unknown keys). Returns the number of player files changed.
int         Workspace_RenameSource(const Project *project, ESource type, const char *id, const char *new_id);

// Reports missing sources and media, invalid A/B ranges, unknown monitors, layouts and slots.
int         Workspace_Validate(Project *project, Workspace *ws, Project_Issues *issues);
