// Graphical editor: raylib window + imKairos immediate-mode controls.
// Standard controls (buttons, inputs, menus) come from imKairos; the preview image,
// scrub bar and timeline are drawn directly with raylib.
//
// This file is the only translation unit that includes imKairos (a header-only,
// unity-build library), as in imKairos' docs/integration.md. Built with -I3rd/imKairos:
// "src/gui.h" there is imKairos', the plain "gui.h" below is the editor's.

#define IDE_SYNTAX_HL 0
#define IMPLEMENT_ALL 1
#define STB_TRUETYPE_IMPLEMENTATION
#include "3rd/stb_truetype.h"
#include "src/global.h"
#include "src/gui.h"

#include <pthread.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/wait.h>
#include "frames.h"
#include "fsr.h"
#include "ini.h"
#include "moves.h"
#include "peaks.h"
#include "gui.h"
#include "player.h"
#include "project.h"
#include "snap.h"
#include "source.h"
#include "workspace.h"
#include "x11win.h"

#define EDITOR_THUMB_WIDTH      160
#define EDITOR_THUMB_MAX        512
#define EDITOR_PREVIEW_MAX_W    960
#define EDITOR_PREVIEW_MAX_H    540
#define EDITOR_HQ_MAX_W         2560                    // HQ: each player decodes at most 1440p
#define EDITOR_HQ_MAX_H         1440
#define EDITOR_HQ_CHANGE        0.15                    // HQ re-decodes when the size on screen changes this much
#define EDITOR_HQ_WAIT          0.5                     // seconds after the last change (a resize drag)
#define EDITOR_FSR_STOPS        0.2f                    // RCAS sharpness: 0 is the strongest (AMD's default 0.2)
#define EDITOR_DRAG_THRESHOLD   6.0f
#define EDITOR_TRIM_HANDLE      6.0f
#define EDITOR_MIN_BLOCK_MS     40
#define EDITOR_SNAP_PX          8.0f                    // Snap distance on screen (scaled)
#define EDITOR_FRAME_SNAP_PX    8.0f                    // Frame lines are snap targets from this many px per frame
#define EDITOR_MIN_PX_PER_MS    0.00002f                // Zoom limits: 1 px = 50 s ...
#define EDITOR_MAX_PX_PER_MS    10.0f                   // ... 10 px per ms (333 px per frame at 30 fps)
#define EDITOR_FONT             EGUI_Font_ShareTech     // Smooth TTF atlas: the editor and imKairos' windows
#define TEXT_NORMAL             0.8f                    // The two text sizes of Label (imKairos' controls: 1.0)
#define TEXT_SMALL              0.65f
#define PLAYER_THEME            EGUI_ThemeColor_Abstractica  // imKairos' dark theme: players are dark
#define EDITOR_MAX_PLAYERS      PLAYER_MAX_AUDIO        // One audio slot each (imKairos allows 256 windows)
#define WINDOW_MENU_PRESETS     8                       // Presets listed in the Window menu
#define MEDIA_MENU_ITEMS        20                      // Media listed in the 1 Media menu
#define EDITOR_SAVE_DELAY       0.8                     // Seconds of quiet before the workspace autosave
#define EDITOR_MAX_NEW_BLOCKS   64

// > TYPES
typedef enum {
    EInspector_Block,
    EInspector_Media,
    EInspector_Timeline
} EInspector;

typedef enum {
    EPrompt_None,
    EPrompt_OpenProject,
    EPrompt_Import,
    EPrompt_Relink,
    EPrompt_NewTimeline,
    EPrompt_Export,
    EPrompt_SavePreset,
    EPrompt_RenamePreset,       // ED.prompt_target: the preset's current name
    EPrompt_ReplaceMedia,       // ED.prompt_target: media id
    EPrompt_RenameMedia,        // ED.prompt_target: media id
    EPrompt_MoveMedia,          // ED.prompt_target: media id
    EPrompt_ReplaceBlock,       // ED.prompt_target: block id
    EPrompt_Passkey,            // Before opening ED.pending_root
    EPrompt_PasskeyOld,         // Change passkey: current one...
    EPrompt_PasskeyNew,         // ...then the new one
    EPrompt_DeleteTag
} EPrompt;

typedef enum {
    EDrag_None,
    EDrag_EntryPending,     // Pressed on an entry, not moved enough yet
    EDrag_Entry,            // Reordering an entry
    EDrag_TrimStart,
    EDrag_TrimEnd,
    EDrag_LibraryPending,
    EDrag_LibraryBlock,     // Dragging a block from the library into the timeline
    EDrag_ClipPending,      // Pressed on a clip of a layered track
    EDrag_Clip,             // Moving that clip (in time, or to another track)
    EDrag_ClipFadeIn,       // Dragging the fade in handle of the selected track clip
    EDrag_ClipFadeOut,
    EDrag_ClipTrimStart,    // Dragging an edge of a track clip (its sound stays in place)
    EDrag_ClipTrimEnd,
    EDrag_Playhead
} EDrag;

typedef enum {
    EAction_None,
    EAction_Reload,
    EAction_Validate,
    EAction_OpenProject,
    EAction_Quit,
    EAction_Split,
    EAction_RemoveEntry,
    EAction_DuplicateEntry,
    EAction_AddBlock,
    EAction_AppendBlock,
    EAction_DeleteBlock,
    EAction_DuplicateBlock,
    EAction_Import,
    EAction_Relink,
    EAction_RefreshMedia,
    EAction_ReplaceMedia,
    EAction_RenameMedia,
    EAction_MoveMedia,
    EAction_ScanProject,        // Import every media file under the project folder
    EAction_FindMissing,
    EAction_LibraryMoves,       // Replays the moves log (moves.ini) and opens its dialog
    EAction_RefreshAllMedia,
    EAction_SelectMedia,        // action_arg: media id
    EAction_ReplaceBlock,
    EAction_NewTimeline,
    EAction_SwitchTimeline,
    EAction_Export,
    EAction_CancelExport,
    EAction_ZoomIn,
    EAction_ZoomOut,
    EAction_ZoomFit,
    EAction_ZoomClip,           // The selected clip fills the compositor
    EAction_ToggleSnap,
    EAction_CycleGrid,
    EAction_ToggleRuler,        // Ruler in time or frames
    EAction_AddTrack,
    EAction_PlaceOnTrack,       // action_arg: track id; the selected block goes there at the playhead
    EAction_NewPlayer,
    EAction_DuplicatePlayer,
    EAction_ToggleWindow,       // action_arg: library, inspector, timeline, panel, manager
    EAction_RaiseWindow,        // action_arg: window id
    EAction_SavePreset,         // Overwrites ED.ws.preset (asks for a name when there is none)
    EAction_SavePresetAs,
    EAction_LoadPreset,         // action_arg: preset name
    EAction_RenamePreset,       // action_arg: preset name
    EAction_DeletePreset,       // action_arg: preset name (after its Delete was confirmed)
    EAction_ReloadWorkspace,
    EAction_ToggleDesktop,
    EAction_ToggleMonitor,      // action_arg: monitor id
    EAction_CycleLayout,        // action_arg: monitor id
    EAction_FillSlots,          // action_arg: monitor id
    EAction_ChangePasskey,
    EAction_CreateTag,          // name in field_tag
    EAction_ToggleTag,
    EAction_CreateAlbum,        // Name in ED.field_album; the selected media goes in (editor)
    EAction_ToggleAlbum,        // action_arg: album id; adds / removes the selected media
    EAction_ToggleMinimal,          // action_arg: tag id, on the selected media
    EAction_DeleteTag
} EAction;

typedef enum {
    EThumb_Pending,
    EThumb_Working,
    EThumb_OnDisk,
    EThumb_Ready,
    EThumb_Failed
} EThumb;

typedef struct {
    char        media_path[PATH_LEN];
    char        png_path[PATH_LEN];
    int64_t     time_ms;
    int         state;          // EThumb
    Texture2D   texture;
} Editor_Thumb;

// Runtime side of a workspace window. Everything that is saved lives in the Ws_Window of
// ED.ws (found by id every time, since the workspace array can move); this holds what
// cannot be saved: the imKairos window, the player, its texture and mouse interactions.
typedef struct {
    bool        used;
    char        id[ID_LEN];
    EWs_Type    type;
    int         win_id;             // imKairos window id (slot + 1)
    char        title[128];         // imKairos keeps the pointer
    Rectangle   last_shape;         // Detects moves and resizes
    // Player windows
    Player      *player;
    Texture2D   texture;
    // Layered compositor: one player per track other than main (NULL at main's index), kept in
    // sync with `player`, which plays the main track.
    Player      *layers[TIMELINE_MAX_TRACKS];
    Texture2D   layer_textures[TIMELINE_MAX_TRACKS];
    int         layer_count;        // Tracks of the timeline when the layers were built (0 = none)
    int         image_w;            // Source picture size (1:1 zoom, crop)
    int         image_h;
    int         want_w;             // HQ: decode size for one decoded pixel per screen pixel (PlayerWin_Screen)
    int         want_h;
    int         decode_w;           // Size the player decodes at now
    int         decode_h;
    double      resize_since;       // When the HQ size started to differ from decode_w (0 = same)
    int         tab;                // Edit mode: Play or Block tab
    // FSR: where the picture was drawn last frame, and EASU's upscaled picture for this frame
    bool        fsr_drawn;          // Last frame drew with FSR: fsr_src and fsr_dst are valid
    Rectangle   fsr_src;            // Texture texels shown
    Rectangle   fsr_dst;            // Screen rectangle
    RenderTexture2D fsr_target;     // EASU output at fsr_dst's size in render pixels
    bool        fsr_upscaled;       // fsr_target holds this frame's picture
    GUI_Tabs    tabs;
    bool        source_dirty;       // Rebuild the segments after project edits
    bool        scrubbing;
    double      last_seek;
    bool        panning;
    bool        crop_mode;          // A left drag on the picture draws the crop
    bool        crop_dragging;
    Vector2     drag_from;
    double      last_click;
    // Window drag (docking)
    bool        moving;
    bool        drag_was_docked;
    char        drag_slot[ID_LEN];
    char        drag_monitor[ID_LEN];
    View_Rect   drag_rect;
} Editor_Win;

typedef struct {
    // Project
    Project     project;
    bool        has_project;
    int64_t     signature;
    double      last_signature_check;
    char        timeline_id[ID_LEN];

    // Selection
    char        selected_media[ID_LEN];
    char        selected_block[ID_LEN];
    int         selected_entry;         // Index in the current timeline, -1 for none

    // Workspace: windows, players, layouts (saved in <project>/workspace)
    Workspace   ws;
    bool        has_ws;
    char        ws_dir[PATH_LEN];
    char        ws_layouts[PATH_LEN];
    int64_t     ws_signature;
    bool        ws_dirty;
    double      ws_dirty_at;
    double      ws_last_check;
    Editor_Win  wins[GUI_MAX_OPEN_WINS];
    char        active_player[ID_LEN];  // Keyboard, library clicks and Add Block act on it
    Rectangle   region;                 // Canvas area for windows (between the bars)
    char        monitor_id[ID_LEN];     // Monitor with the control bar (the editor's monitor)
    bool        desktop_applied;        // Desktop mode as applied to the raylib window
    double      last_monitor_poll;
    uint64_t    monitor_hash;           // Detected monitors, to notice changes
    uint64_t    geometry_hash;          // Regions and layouts, to re-place windows
    float       mix_gain;

    // Timeline view
    Rectangle   timeline_area;
    float       saved_px_per_ms;        // Timeline view as last marked for saving
    double      saved_scroll_ms;
    double      last_scrub_seek;
    int64_t     playhead_ms;
    float       px_per_ms;
    double      scroll_ms;              // Double: hours of timeline stay exact to the pixel at frame zoom
    bool        fit_pending;
    Rectangle   lanes_area;             // Lanes of a layered compositor (last frame)
    int64_t     mark_a;                 // Compositor A/B marks (-1 = none), for snapping
    int64_t     mark_b;

    // Snapping and guides (rebuilt every frame: O(clips))
    Snap_Targets snap;
    int64_t     guide_ms;               // Dragged edge aligned with a target this frame (-1 = none)
    int64_t     hover_edge_ms;          // Clip edge under the mouse (-1 = none): faint guides
    char        drag_label[320];        // Position label next to the cursor while dragging
    bool        drag_refused;           // The drag would be refused there: label and ghost in red

    // Mouse drags
    EDrag       drag;
    int         drag_entry;
    Vector2     drag_start;
    char        drag_block[ID_LEN];
    char        clip_track[ID_LEN];         // Selected clip of a layered track ("" = none)...
    int         clip_index;                 // ...and its index in that track
    int64_t     clip_grab_ms;               // Where the clip was grabbed, from its start
    float       clip_fade_in_s;             // Inspector fields of the selected track clip
    float       clip_fade_out_s;
    float       clip_gain_db;
    float       track_volume_db[TIMELINE_MAX_TRACKS];   // Inspector: typed volume of each track, in dB
    int         track_volume_editing;       // Track index + 1 whose volume field has the focus (0: none)
    char        track_volume_timeline[ID_LEN];  // ... in this compositor
    Rectangle   panel_clip;                 // Workspace of the window being drawn: scrolled contents stay inside
    int64_t     drag_delta_ms;
    bool        drag_moved;                 // Past EDITOR_DRAG_THRESHOLD: a press that shakes is no edit
    int64_t     drag_origin_ms;             // Playhead drag: where it was (Esc puts it back)

    // Inspector fields
    EInspector  inspector;
    char        loaded_block[ID_LEN];
    char        field_name[NAME_LEN];
    char        field_start[32];
    char        field_end[32];
    char        loaded_timeline[ID_LEN];
    char        field_tl_name[NAME_LEN];
    char        field_width[16];
    char        field_height[16];
    char        field_fps[32];
    char        field_crf[8];
    char        field_tag[NAME_LEN];
    char        field_album[NAME_LEN];
    char        library_album[ID_LEN];      // Album shown in the media list ("" = all media)

    // Minimal audio player (ED.ws.minimal)
    Player      *music;
    char        music_album[ID_LEN];        // List shown: an album, or "" = every audio-only media
    char        music_target[ID_LEN];       // Last album chosen: "+ album" in the All list adds there
    char        music_media[ALBUM_ITEM_LEN];    // What plays: a media id or "block:<id>"
    int         music_index;                // Its position in the list
    bool        music_repeat;
    float       music_volume;
    float       music_scroll;

    // Prompt dialog
    EPrompt     prompt;
    char        prompt_title[160];
    char        prompt_text[PATH_LEN];
    char        prompt_target[ID_LEN];
    char        pending_root[PATH_LEN];     // Project waiting for its passkey
    char        old_passkey[256];           // Between the two change-passkey prompts
    char        confirm_preset[ID_LEN];     // Preset whose Delete was clicked once (asks again)
    char        manager_selected[ID_LEN];   // Window shown in the Windows manager's properties

    // Export
    Ffmpeg_Export   export_job;
    bool            exporting;

    // Status
    char        status[1024];
    bool        status_error;

    // Lists
    float       media_scroll;
    float       block_scroll;

    // Deferred actions (menus run inside the overlay draw call)
    EAction     action;
    char        action_arg[ID_LEN];
    bool        quit;
    bool        quit_confirm;               // "Close the editor?" dialog open
    Rectangle   quit_close_rect;            // Its Close button (autotest: the mouse goes there)
    bool        quit_close_hover;           // imKairos takes the cursor over Close as over the button
    int64_t     open_signature;             // Project files when it was opened: changed = edits this session
    bool        modal;

    // Library moves dialog (moves.ini replayed on this computer)
    bool        moves_open;
    Moves       moves;
    float       moves_scroll;
} Editor;

static Editor ED;
// < TYPES

// > WAVEFORMS
// Peaks of each media's sound for the compositor's clips (engine: peaks.c). A background worker
// builds missing cache files; the main thread loads them once and keeps them per media file.
#define EDITOR_WAVE_MAX 256

typedef enum { EWave_Pending, EWave_Working, EWave_OnDisk, EWave_Ready, EWave_Failed } EWave;

typedef struct {
    char    media_path[PATH_LEN];
    char    peaks_path[PATH_LEN];
    EWave   state;
    bool    built;      // Made by the worker in this session (a failed load then is final)
    Peaks   peaks;
} Editor_Wave;

static struct {
    Editor_Wave     items[EDITOR_WAVE_MAX];
    int             count;
    pthread_mutex_t lock;
    pthread_cond_t  wake;
    pthread_t       thread;
    bool            quit;
    bool            started;
} WAVES;

static void *WaveWorkerMain(void *data)
{
    (void)data;
    pthread_mutex_lock(&WAVES.lock);
    while (!WAVES.quit) {
        Editor_Wave *job = NULL;
        for (int i = 0; i < WAVES.count && job == NULL; i++) {
            if (WAVES.items[i].state == EWave_Pending) job = &WAVES.items[i];
        }
        if (job == NULL) {
            pthread_cond_wait(&WAVES.wake, &WAVES.lock);
            continue;
        }
        job->state = EWave_Working;
        char media_path[PATH_LEN], peaks_path[PATH_LEN];
        Util_CopyString(media_path, sizeof(media_path), job->media_path);
        Util_CopyString(peaks_path, sizeof(peaks_path), job->peaks_path);
        pthread_mutex_unlock(&WAVES.lock);

        bool ok = Peaks_Build(media_path, peaks_path);

        pthread_mutex_lock(&WAVES.lock);
        job->state = ok ? EWave_OnDisk : EWave_Failed;
        job->built = true;
    }
    pthread_mutex_unlock(&WAVES.lock);
    return NULL;
}

static void Waves_Start(void)
{
    pthread_mutex_init(&WAVES.lock, NULL);
    pthread_cond_init(&WAVES.wake, NULL);
    WAVES.started = pthread_create(&WAVES.thread, NULL, WaveWorkerMain, NULL) == 0;
}

static void Waves_Stop(void)
{
    if (!WAVES.started) return;
    pthread_mutex_lock(&WAVES.lock);
    WAVES.quit = true;
    pthread_cond_broadcast(&WAVES.wake);
    pthread_mutex_unlock(&WAVES.lock);
    pthread_join(WAVES.thread, NULL);
    for (int i = 0; i < WAVES.count; i++) Peaks_Free(&WAVES.items[i].peaks);
    WAVES.count = 0;
}

// The media's peaks when ready; otherwise they are loaded or queued, and NULL is returned.
static const Peaks *Waves_Get(Project *project, const Media *media)
{
    if (media == NULL || media->missing || !media->has_audio || !WAVES.started) return NULL;
    pthread_mutex_lock(&WAVES.lock);
    Editor_Wave *found = NULL;
    for (int i = 0; i < WAVES.count && found == NULL; i++) {
        if (strcmp(WAVES.items[i].media_path, media->path) == 0) found = &WAVES.items[i];
    }
    if (found == NULL && WAVES.count < EDITOR_WAVE_MAX) {
        found = &WAVES.items[WAVES.count++];
        *found = (Editor_Wave){ .state = EWave_OnDisk };       // Try the cache file first
        Util_CopyString(found->media_path, sizeof(found->media_path), media->path);
        Peaks_Path(project, media, found->peaks_path, sizeof(found->peaks_path));
    }
    const Peaks *result = NULL;
    if (found != NULL && found->state == EWave_OnDisk) {
        if (Peaks_Load(found->peaks_path, found->media_path, &found->peaks)) found->state = EWave_Ready;
        else if (found->built) found->state = EWave_Failed;
        else {
            found->state = EWave_Pending;       // Missing or made from another file: build it
            pthread_cond_broadcast(&WAVES.wake);
        }
    }
    if (found != NULL && found->state == EWave_Ready) result = &found->peaks;
    pthread_mutex_unlock(&WAVES.lock);
    return result;
}
// < WAVEFORMS

// > THUMBNAILS
// A tiny background worker turns thumbnail requests into PNG files in cache/thumbs/.
// The main thread loads finished PNGs into textures. No project data is shared.
static struct {
    Editor_Thumb    items[EDITOR_THUMB_MAX];
    int             count;
    pthread_mutex_t lock;
    pthread_cond_t  wake;
    pthread_t       thread;
    bool            quit;
    bool            started;
} THUMBS;

static void *ThumbWorkerMain(void *data)
{
    (void)data;
    pthread_mutex_lock(&THUMBS.lock);
    while (!THUMBS.quit) {
        Editor_Thumb *job = NULL;
        for (int i = 0; i < THUMBS.count && job == NULL; i++) {
            if (THUMBS.items[i].state == EThumb_Pending) job = &THUMBS.items[i];
        }
        if (job == NULL) {
            pthread_cond_wait(&THUMBS.wake, &THUMBS.lock);
            continue;
        }
        job->state = EThumb_Working;
        char media_path[PATH_LEN], png_path[PATH_LEN];
        Util_CopyString(media_path, sizeof(media_path), job->media_path);
        Util_CopyString(png_path, sizeof(png_path), job->png_path);
        int64_t time_ms = job->time_ms;
        pthread_mutex_unlock(&THUMBS.lock);

        bool ok = Util_FileExists(png_path);
        if (!ok) {
            char dir[PATH_LEN], temp[PATH_LEN + 16];
            Util_DirName(dir, sizeof(dir), png_path);
            snprintf(temp, sizeof(temp), "%s.tmp.png", png_path);
            ok = Util_MakeDirs(dir) && Ffmpeg_ExtractFrame(media_path, time_ms, EDITOR_THUMB_WIDTH, temp) && rename(temp, png_path) == 0;
        }

        pthread_mutex_lock(&THUMBS.lock);
        job->state = ok ? EThumb_OnDisk : EThumb_Failed;
    }
    pthread_mutex_unlock(&THUMBS.lock);
    return NULL;
}

static void Thumbs_Start(void)
{
    pthread_mutex_init(&THUMBS.lock, NULL);
    pthread_cond_init(&THUMBS.wake, NULL);
    THUMBS.started = pthread_create(&THUMBS.thread, NULL, ThumbWorkerMain, NULL) == 0;
}

static void Thumbs_Stop(void)
{
    if (!THUMBS.started) return;
    pthread_mutex_lock(&THUMBS.lock);
    THUMBS.quit = true;
    pthread_cond_broadcast(&THUMBS.wake);
    pthread_mutex_unlock(&THUMBS.lock);
    pthread_join(THUMBS.thread, NULL);
    for (int i = 0; i < THUMBS.count; i++) {
        if (THUMBS.items[i].state == EThumb_Ready) UnloadTexture(THUMBS.items[i].texture);
    }
    THUMBS.count = 0;
}

// Returns the thumbnail texture if ready; otherwise queues it and returns NULL.
static Texture2D *Thumbs_Get(const Media *media, int64_t time_ms)
{
    if (media == NULL || media->missing || !media->has_video || !THUMBS.started) return NULL;
    char png_path[PATH_LEN];
    Media_ThumbnailPath(&ED.project, media, time_ms, EDITOR_THUMB_WIDTH, png_path, sizeof(png_path));

    pthread_mutex_lock(&THUMBS.lock);
    Editor_Thumb *found = NULL;
    for (int i = 0; i < THUMBS.count && found == NULL; i++) {
        if (strcmp(THUMBS.items[i].png_path, png_path) == 0) found = &THUMBS.items[i];
    }
    if (found == NULL && THUMBS.count < EDITOR_THUMB_MAX) {
        found = &THUMBS.items[THUMBS.count++];
        *found = (Editor_Thumb){ .time_ms = time_ms, .state = EThumb_Pending };
        Util_CopyString(found->media_path, sizeof(found->media_path), media->path);
        Util_CopyString(found->png_path, sizeof(found->png_path), png_path);
        pthread_cond_broadcast(&THUMBS.wake);
    }
    if (found != NULL && found->state == EThumb_OnDisk) {
        found->texture = LoadTexture(found->png_path);
        found->state   = found->texture.id != 0 ? EThumb_Ready : EThumb_Failed;
        if (found->state == EThumb_Ready) SetTextureFilter(found->texture, TEXTURE_FILTER_BILINEAR);
    }
    Texture2D *result = found != NULL && found->state == EThumb_Ready ? &found->texture : NULL;
    pthread_mutex_unlock(&THUMBS.lock);
    return result;
}
// < THUMBNAILS

// > HELPERS
static void SetStatus(bool is_error, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(ED.status, sizeof(ED.status), fmt, args);
    va_end(args);
    ED.status_error = is_error;
}

static float Scale(void)
{
    return GUI_GetState()->scale;
}

static float RowHeight(void)
{
    return GUI_CalcDefaultHeightScaled(EDITOR_FONT);
}

static GUI_ThemeColors Colors(void)
{
    return GUI_GetThemeColors(EGUI_ThemeColor_Gray);
}

static GUI_ThemeColors PlayerColors(void)
{
    return GUI_GetThemeColors(PLAYER_THEME);
}

static void Label(const char *text, Vector2 position, Color tint, float size)
{
    GUI_DrawAdjustedTextEx(text, position, tint, Scale() * size, EDITOR_FONT);
}

static float LabelWidth(const char *text, float size)
{
    return GUI_MeasureText(text, EDITOR_FONT, Scale() * size).x;
}

static int64_t Int64Max(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

static int64_t Int64Clamp(int64_t value, int64_t low, int64_t high)
{
    return value < low ? low : value > high ? high : value;
}

static Rectangle Inset(Rectangle shape, float amount)
{
    return (Rectangle){ shape.x + amount, shape.y + amount, shape.width - amount * 2, shape.height - amount * 2 };
}

// > LAYOUT
// Panels lay out on imKairos' grid (3rd/imKairos/src/_grid.h), top to bottom. GridRow: the next row,
// as wide as the grid. GridCols: the next row split in `columns` equal cells, taken with
// GUI_GridNextX() (one) or GUI_GridNextXn(k) (k together: unequal parts are whole cells).
// GridRest: the room left, keeping `keep` at the bottom. A height of 0 is the whole room left
// (imKairos' rule): never pass a computed height that can be 0. There is one grid: GridBegin lays out a
// part (a list item) on its own grid and GridEnd gives the caller's grid back.
static Rectangle GridRow(float height)
{
    GUI_GridForXY(0, height, 0);
    return GUI_GridNextY();
}

static void GridCols(int columns, float height)
{
    GUI_GridForCols(columns, height);
}

static Rectangle GridRest(float keep)
{
    GUI_GridForXY(0, -1, keep);
    return GUI_GridNextY();
}

// The next `n` cells of a row together (GUI_GridNextXn takes two or more).
static Rectangle GridNextCells(int n)
{
    return n > 1 ? GUI_GridNextXn(n) : GUI_GridNextX();
}

// Height laid out on the grid since its GUI_GridReset (a row of cells counts once taken).
static float GridUsed(void)
{
    GUI_GridAutoJump();
    return GUI_CTX.temp->grid.used_height;
}

static GUI_DrawState GridBegin(Rectangle part)
{
    GUI_DrawState saved = GUI_GetDrawState();
    GUI_GridReset(part);
    return saved;
}

static void GridEnd(GUI_DrawState saved)
{
    GUI_SetDrawState(saved);
}
// < LAYOUT

// Clipping to the window being drawn (ED.panel_clip): a scrolled panel never draws over the
// title bar. imKairos controls end the scissor mode, so drawing after one clips again.
static void ClipPanel(Rectangle area)
{
    BeginScissorModeRect(GetCollisionRec(area, ED.panel_clip));
}

// The panel of a tab view, clipped: GUI_TabView resets the grid to it before a tab's contents run.
static Rectangle TabArea(void)
{
    Rectangle area = GUI_CTX.temp->grid.current_workspace;
    ClipPanel(area);
    return area;
}

// imKairos tabs in the editor's font over `area`; the selected tab draws in TabArea(), clipped to it.
static void DrawTabView(Rectangle area, GUI_Tabs *tabs)
{
    GUI_Opt opt = (GUI_Opt){ .colors = EGUI_ThemeColor_Gray, .font = EDITOR_FONT };
    ClipPanel(area);
    GUI_TabView(GUI_MakeBoxEx(area, opt), tabs);
    ClipPanel(area);
}

static void FormatShort(char *out, size_t size, int64_t ms)
{
    if (ms < 0) ms = 0;
    snprintf(out, size, "%lld:%02lld.%03lld", (long long)(ms / 60000), (long long)((ms / 1000) % 60), (long long)(ms % 1000));
}

static bool InputFocused(void)
{
    return GUI_CTX.temp->control_focus_ptr != NULL;
}

// Mouse is free for custom widgets: no dialog, no open menu over it.
static bool MouseFree(void)
{
    return !ED.modal && !GUI_IsCursorOverOverlay() && GUI_CTX.temp->overlay.id_ptr == NULL;
}

static Timeline *CurrentTimeline(void)
{
    if (!ED.has_project) return NULL;
    Timeline *timeline = Timeline_Find(&ED.project, ED.timeline_id);
    if (timeline == NULL && ED.project.timeline_count > 0) {
        timeline = Timeline_Find(&ED.project, ED.project.default_timeline);
        if (timeline == NULL) timeline = &ED.project.timelines[0];
        Util_CopyString(ED.timeline_id, sizeof(ED.timeline_id), timeline->id);
    }
    return timeline;
}

static Block *SelectedBlock(void)
{
    return ED.has_project && ED.selected_block[0] ? Block_Find(&ED.project, ED.selected_block) : NULL;
}

static Media *SelectedMedia(void)
{
    return ED.has_project && ED.selected_media[0] ? Media_Find(&ED.project, ED.selected_media) : NULL;
}

static Color MediaColor(const char *media_id)
{
    unsigned hash = 2166136261u;
    for (const char *c = media_id; *c; c++) hash = (hash ^ (unsigned char)*c) * 16777619u;
    return ColorFromHSV((float)(hash % 360), 0.35f, 0.55f);
}
// < HELPERS

// > WINDOWS
static View_Rect ToView(Rectangle r)   { return (View_Rect){ r.x, r.y, r.width, r.height }; }
static Rectangle FromView(View_Rect r) { return (Rectangle){ r.x, r.y, r.width, r.height }; }

static void MarkWorkspaceDirty(void)
{
    ED.ws_dirty    = true;
    ED.ws_dirty_at = GetTime();
}

static Editor_Win *Win_Find(const char *id)
{
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        if (ED.wins[i].used && strcmp(ED.wins[i].id, id) == 0) return &ED.wins[i];
    }
    return NULL;
}

static Editor_Win *Win_ByImKairos(int win_id)
{
    int slot = win_id - 1;
    if (slot < 0 || slot >= GUI_MAX_OPEN_WINS || !ED.wins[slot].used) return NULL;
    return &ED.wins[slot];
}

static Editor_Win *Win_OfType(EWs_Type type)
{
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        if (ED.wins[i].used && ED.wins[i].type == type) return &ED.wins[i];
    }
    return NULL;
}

static Ws_Window *Win_State(const Editor_Win *win)
{
    return win != NULL ? Workspace_Find(&ED.ws, win->id) : NULL;
}

static int PlayerCount(void)
{
    int count = 0;
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) count += ED.wins[i].used && ED.wins[i].type == EWs_Player;
    return count;
}

// The current window is the one under the mouse and no window is being moved or resized.
static bool WindowPointer(Rectangle shape)
{
    int current = GUI_CTX.temp->window_current_id;
    bool in_window_order = current == GUI_NO_WIN || GUI_IsCurrentWindowTarget(current);
    return CheckCollisionPointRec(GetMousePosition(), shape) && MouseFree() && in_window_order &&
           GUI_CTX.temp->window_current_action == EGUI_WindowAction_None;
}

static Editor_Win *ActivePlayer(void)
{
    Editor_Win *win = Win_Find(ED.active_player);
    if (win != NULL && win->type == EWs_Player) return win;
    return Win_OfType(EWs_Player);
}

static void UpdateTitle(Editor_Win *win);

// The active player is marked "*" in its title.
static void SetActivePlayer(const char *id)
{
    char previous[ID_LEN];
    Util_CopyString(previous, sizeof(previous), ED.active_player);
    Util_CopyString(ED.active_player, sizeof(ED.active_player), id);
    Editor_Win *old_win = Win_Find(previous);
    Editor_Win *new_win = Win_Find(id);
    if (old_win != NULL) UpdateTitle(old_win);
    if (new_win != NULL) UpdateTitle(new_win);
}

// GUI names follow the workflow: media (videos) -> blocks -> compositor (a timeline on disk).
static const char *SourceLabel(ESource type)
{
    return type == ESource_Timeline ? "compositor" : Source_Name(type);
}

static void UpdateTitle(Editor_Win *win)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    if (win->type != EWs_Player) {
        const char *names[] = { "Player", "1 Media + 2 Blocks", "Inspector", "3 Compositor", "Workspace", "Windows" };
        Util_CopyString(win->title, sizeof(win->title), names[win->type]);
        if (win->type == EWs_Timeline && ED.timeline_id[0]) snprintf(win->title, sizeof(win->title), "3 Compositor - %s", ED.timeline_id);
        return;
    }
    const Ws_Player *p = &state->player;
    bool active = strcmp(ED.active_player, win->id) == 0;
    if (p->source_type == ESource_None) snprintf(win->title, sizeof(win->title), "%s%s - empty", active ? "* " : "", win->id);
    else snprintf(win->title, sizeof(win->title), "%s%s - %s %s", active ? "* " : "", win->id, SourceLabel(p->source_type), p->source);
}

// Stacking order: imKairos' z_index holds window ids front (0) to back (GUI_GetWindowZ).
static int Win_ZCount(void)
{
    return GUI_CountWindows();
}

// Moves a window to position `pos` of the stacking order (0 = front). A window moved to the
// front is shown again if it was minimized (imKairos' window menu), and a player there becomes
// the active player, as when it is clicked.
static void Win_SetZ(Editor_Win *win, int pos)
{
    int from = GUI_GetWindowZ(win->win_id);
    if (from < 0) return;
    if (pos <= 0) {
        GUI_RestoreWindow(win->win_id);
        if (win->type == EWs_Player) SetActivePlayer(win->id);
    } else {
        GUI_SetWindowZ(win->win_id, pos);
    }
    MarkWorkspaceDirty();
}
// < WINDOWS

static void UploadPlayerFrame(Player *player, Texture2D *texture)
{
    int width = 0, height = 0;
    const unsigned char *pixels = Player_Frame(player, &width, &height, NULL);
    if (pixels == NULL) return;
    bool size_changed = texture->id == 0 || texture->width != width || texture->height != height;
    if (size_changed) {
        if (texture->id != 0) UnloadTexture(*texture);
        Image image = { .data = (void *)pixels, .width = width, .height = height, .mipmaps = 1, .format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
        *texture = LoadTextureFromImage(image);
        SetTextureFilter(*texture, TEXTURE_FILTER_BILINEAR);
    } else {
        UpdateTexture(*texture, pixels);
    }
}

static void UploadFrame(Editor_Win *win)
{
    UploadPlayerFrame(win->player, &win->texture);
}

// > FSR
// AMD FidelityFX FSR 1 for player pictures (fsr.h): EASU upscales into a render texture before
// the frame is drawn, RCAS sharpens while drawing it. Without the shaders, pictures draw as before.
static struct {
    bool    ready;              // Both shaders compiled
    Shader  easu;
    Shader  rcas;
    int     easu_in_size;
    int     rcas_texel;
    int     rcas_sharpness;
} FSR;

static void Fsr_Load(void)
{
    FSR.easu = LoadShaderFromMemory(NULL, FSR_EASU_FS);
    FSR.rcas = LoadShaderFromMemory(NULL, FSR_RCAS_FS);
    unsigned int fallback = rlGetShaderIdDefault();     // What raylib returns when a shader fails
    FSR.ready = FSR.easu.id != 0 && FSR.easu.id != fallback && FSR.rcas.id != 0 && FSR.rcas.id != fallback;
    FSR.easu_in_size   = GetShaderLocation(FSR.easu, "in_size");
    FSR.rcas_texel     = GetShaderLocation(FSR.rcas, "texel");
    FSR.rcas_sharpness = GetShaderLocation(FSR.rcas, "sharpness");
    if (!FSR.ready) TraceLog(LOG_WARNING, "FSR shaders did not compile: players draw without FSR");
}

static void Fsr_Unload(void)
{
    unsigned int fallback = rlGetShaderIdDefault();
    if (FSR.easu.id != 0 && FSR.easu.id != fallback) UnloadShader(FSR.easu);
    if (FSR.rcas.id != 0 && FSR.rcas.id != fallback) UnloadShader(FSR.rcas);
    FSR.ready = false;
}

static bool SameRect(Rectangle a, Rectangle b)
{
    return fabsf(a.x - b.x) < 0.5f && fabsf(a.y - b.y) < 0.5f && fabsf(a.width - b.width) < 0.5f && fabsf(a.height - b.height) < 0.5f;
}

// EASU, before BeginDrawing: last frame's source texels into fsr_target at the screen size of
// last frame's picture. Only when that upscales; at about 1:1 (HQ) RCAS alone sharpens.
static void PlayerWin_FsrUpscale(Editor_Win *win)
{
    win->fsr_upscaled = false;
    if (!FSR.ready || !win->fsr_drawn || win->texture.id == 0) return;
    float dpi = GetScreenWidth() > 0 ? (float)GetRenderWidth() / (float)GetScreenWidth() : 1.0f;
    int out_w = (int)(win->fsr_dst.width * dpi + 0.5f);
    int out_h = (int)(win->fsr_dst.height * dpi + 0.5f);
    if (out_w <= win->fsr_src.width * 1.05f && out_h <= win->fsr_src.height * 1.05f) return;
    if (out_w < 2 || out_h < 2 || out_w > 8192 || out_h > 8192) return;
    if (win->fsr_target.id == 0 || win->fsr_target.texture.width != out_w || win->fsr_target.texture.height != out_h) {
        if (win->fsr_target.id != 0) UnloadRenderTexture(win->fsr_target);
        win->fsr_target = LoadRenderTexture(out_w, out_h);
        SetTextureFilter(win->fsr_target.texture, TEXTURE_FILTER_BILINEAR);
    }
    Vector2 in_size = { (float)win->texture.width, (float)win->texture.height };
    BeginTextureMode(win->fsr_target);
        ClearBackground(BLACK);
        BeginShaderMode(FSR.easu);
            SetShaderValue(FSR.easu, FSR.easu_in_size, &in_size, SHADER_UNIFORM_VEC2);
            DrawTexturePro(win->texture, win->fsr_src, (Rectangle){ 0, 0, (float)out_w, (float)out_h }, (Vector2){ 0, 0 }, 0, WHITE);
        EndShaderMode();
    EndTextureMode();
    win->fsr_upscaled = true;
}

static void UpscalePlayers(void)
{
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        if (ED.wins[i].used && ED.wins[i].type == EWs_Player) PlayerWin_FsrUpscale(&ED.wins[i]);
    }
}

// RCAS while drawing: the EASU picture when it matches this frame's rectangles, else the
// decoded texture (1:1 in HQ, or the first frame after a resize).
static void PlayerWin_DrawFsr(Editor_Win *win, Rectangle src, Rectangle dst)
{
    bool upscaled = win->fsr_upscaled && win->fsr_drawn && SameRect(src, win->fsr_src) && SameRect(dst, win->fsr_dst);
    Texture2D texture = upscaled ? win->fsr_target.texture : win->texture;
    // Render textures are stored upside down: a negative height flips them back.
    Rectangle from = upscaled ? (Rectangle){ 0, 0, (float)texture.width, -(float)texture.height } : src;
    Vector2 texel = { 1.0f / (float)texture.width, 1.0f / (float)texture.height };
    float sharpness = exp2f(-EDITOR_FSR_STOPS);
    BeginShaderMode(FSR.rcas);
        SetShaderValue(FSR.rcas, FSR.rcas_texel, &texel, SHADER_UNIFORM_VEC2);
        SetShaderValue(FSR.rcas, FSR.rcas_sharpness, &sharpness, SHADER_UNIFORM_FLOAT);
        DrawTexturePro(texture, from, dst, (Vector2){ 0, 0 }, 0, WHITE);
    EndShaderMode();
}
// < FSR

// > TRACK LAYERS
static void PlayerWin_ClearLayers(Editor_Win *win)
{
    for (int t = 0; t < TIMELINE_MAX_TRACKS; t++) {
        if (win->layers[t] != NULL) Player_Destroy(win->layers[t]);
        if (win->layer_textures[t].id != 0) UnloadTexture(win->layer_textures[t]);
        win->layers[t] = NULL;
        win->layer_textures[t] = (Texture2D){ 0 };
    }
    win->layer_count = 0;
}

// The timeline a player shows, when it has tracks besides main.
static Timeline *LayeredTimeline(const Ws_Player *p)
{
    if (p->source_type != ESource_Timeline) return NULL;
    Timeline *timeline = Timeline_Find(&ED.project, p->source);
    return timeline != NULL && timeline->track_count > 1 ? timeline : NULL;
}

static void PlayerWin_BuildLayers(Editor_Win *win, const Ws_Player *p, Player_Config config)
{
    PlayerWin_ClearLayers(win);
    Timeline *timeline = LayeredTimeline(p);
    if (timeline == NULL) return;
    int64_t total = Timeline_Duration(&ED.project, timeline);
    for (int t = 0; t < timeline->track_count; t++) {
        if (strcmp(timeline->tracks[t].id, TIMELINE_MAIN_TRACK) == 0) continue;
        Ffmpeg_Segment *segments = NULL;
        int count = 0;
        if (!Timeline_TrackSegments(&ED.project, timeline, t, total, false, &segments, &count) || count == 0) { free(segments); continue; }
        win->layers[t] = Player_Create();
        Player_SetSource(win->layers[t], segments, count, config);
        free(segments);
    }
    win->layer_count = timeline->track_count;
}

// Keeps every track player on the main player's clock: play/pause, speed, volume (track x
// player), and a seek when one drifts more than 150 ms (or shows another frame while paused).
static void PlayerWin_SyncLayers(Editor_Win *win)
{
    Ws_Window *state = Win_State(win);
    Timeline *timeline = state != NULL ? LayeredTimeline(&state->player) : NULL;
    if (win->layer_count == 0 || timeline == NULL || timeline->track_count != win->layer_count) return;
    const Ws_Player *p = &state->player;
    bool playing = Player_IsPlaying(win->player);
    int64_t position = Player_Position(win->player);
    for (int t = 0; t < win->layer_count; t++) {
        Player *layer = win->layers[t];
        if (layer == NULL) continue;
        const Timeline_Track *track = &timeline->tracks[t];
        Player_SetSpeed(layer, p->speed > 0 ? p->speed : 1.0);
        Player_SetVolume(layer, ClampFloat(track->volume * p->volume, 0, 2));
        Player_SetMuted(layer, p->muted || track->muted);
        int64_t drift = Player_Position(layer) - position;
        if (drift < 0) drift = -drift;
        if (playing) {
            if (drift > 150) Player_Seek(layer, position);
            if (!Player_IsPlaying(layer) && position < Player_Duration(layer)) Player_Play(layer);
        } else {
            if (Player_IsPlaying(layer)) Player_Pause(layer);
            if (drift > (int64_t)Player_FrameMs(win->player)) Player_Seek(layer, position);
        }
        if (Player_Update(layer)) UploadPlayerFrame(layer, &win->layer_textures[t]);
    }
}

// Whether track `t` shows a picture at `time_ms` (a clip of a media with video).
static bool TrackShowsPicture(const Timeline *timeline, int t, int64_t time_ms)
{
    int clip = Timeline_TrackClipAt(&ED.project, timeline, t, time_ms);
    if (clip < 0) return false;
    const char *block_id = strcmp(timeline->tracks[t].id, TIMELINE_MAIN_TRACK) == 0 ? timeline->entries[clip] : timeline->tracks[t].clips[clip].block;
    Block *block = Block_Find(&ED.project, block_id);
    Media *media = block != NULL ? Media_Find(&ED.project, block->media_id) : NULL;
    return media != NULL && media->has_video && !media->missing;
}
// < TRACK LAYERS

// > PLAYERS
// The size a player decodes at, with the source's aspect ratio and never above the source.
// LQ: at most 960x540 (640x360 with more than 4 players). HQ: the size the picture takes on
// screen (zoom and crop included), each player on its own, at most EDITOR_HQ_MAX_W x _H.
static void FitPreviewSize(const Editor_Win *win, int source_w, int source_h, int *out_w, int *out_h)
{
    const Ws_Window *state = Win_State(win);
    bool hq = state != NULL && !state->player.low_quality && win->want_w > 0 && win->want_h > 0;
    int max_w = PlayerCount() > 4 ? EDITOR_PREVIEW_MAX_W * 2 / 3 : EDITOR_PREVIEW_MAX_W;
    int max_h = PlayerCount() > 4 ? EDITOR_PREVIEW_MAX_H * 2 / 3 : EDITOR_PREVIEW_MAX_H;
    if (hq) {
        max_w = (int)FloatMin((float)win->want_w, EDITOR_HQ_MAX_W);
        max_h = (int)FloatMin((float)win->want_h, EDITOR_HQ_MAX_H);
        if (max_w < 64) max_w = 64;
        if (max_h < 36) max_h = 36;
    }
    if (source_w <= 0 || source_h <= 0) { source_w = 16; source_h = 9; }
    double ratio = (double)source_w / (double)source_h;
    int w = max_w, h = (int)(max_w / ratio);
    if (h > max_h) { h = max_h; w = (int)(max_h * ratio); }
    if (source_w < w && source_h < h) { w = source_w; h = source_h; }
    *out_w = w & ~1;
    *out_h = h & ~1;
}

// Repeat loops A..B; an unset mark is the start or the end of the source, so with no marks the
// whole source repeats. Returns false (repeat left as is) when the range is invalid.
static bool PlayerWin_ApplyLoop(Editor_Win *win, const Ws_Player *p)
{
    int64_t duration = Player_Duration(win->player);
    int64_t a = p->a_ms >= 0 ? p->a_ms : 0;
    int64_t b = p->b_ms >= 0 ? p->b_ms : duration;
    if (!p->repeat) return Player_SetLoop(win->player, 0, 1, false);
    return Player_SetLoop(win->player, a, b, true);
}

// Rebuilds the player from its saved source: segments, speed, volume, A/B repeat, position.
static void PlayerWin_Apply(Editor_Win *win, int64_t seek_ms, bool play)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL || win->player == NULL) return;
    Ws_Player *p = &state->player;
    win->source_dirty = false;
    Source_Info info;
    if (p->source_type == ESource_None || !Source_Build(&ED.project, p->source_type, p->source, &info)) {
        PlayerWin_ClearLayers(win);
        Player_Clear(win->player);
        UpdateTitle(win);
        return;
    }
    Player_Config config = { .fps = Ffmpeg_ParseRational(info.fps), .audio_output = true };
    FitPreviewSize(win, info.width, info.height, &config.width, &config.height);
    if (config.fps <= 0 || config.fps > 60) config.fps = 30;
    win->decode_w = config.width;
    win->decode_h = config.height;
    win->resize_since = 0;
    Player_SetSource(win->player, info.segments, info.count, config);
    PlayerWin_BuildLayers(win, p, config);
    win->image_w = info.width > 0 ? info.width : config.width;
    win->image_h = info.height > 0 ? info.height : config.height;
    Source_Free(&info);

    Player_SetSpeed(win->player, p->speed > 0 ? p->speed : 1.0);
    Player_SetVolume(win->player, p->volume);
    Player_SetMuted(win->player, p->muted);
    if (!PlayerWin_ApplyLoop(win, p)) p->repeat = false;
    if (seek_ms > 0) Player_Seek(win->player, seek_ms);
    if (play) Player_Play(win->player);
    UpdateTitle(win);
}

static void PlayerWin_SetSource(Editor_Win *win, ESource type, const char *id, int64_t seek_ms)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    Ws_Player *p = &state->player;
    bool same = p->source_type == type && strcmp(p->source, id) == 0;
    if (!same) {
        // A/B are times of the old source: they mean nothing for the new one. Repeat stays.
        p->a_ms = p->b_ms = -1;
    }
    p->source_type = type;
    Util_CopyString(p->source, sizeof(p->source), id);
    PlayerWin_Apply(win, seek_ms, false);
    MarkWorkspaceDirty();
}


// A/B: A is the shown frame's start, B the end of the shown frame (B is exclusive), so marking
// the same frame twice selects exactly that frame.
static void PlayerWin_Mark(Editor_Win *win, bool is_a)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL || !Player_HasSource(win->player)) return;
    Ws_Player *p = &state->player;
    int64_t position = Player_Position(win->player);
    int64_t frame    = (int64_t)llround(Player_FrameMs(win->player));
    int64_t duration = Player_Duration(win->player);
    if (is_a) p->a_ms = position;
    else      p->b_ms = position + frame < duration ? position + frame : duration;
    if (p->a_ms >= 0 && p->b_ms >= 0 && p->b_ms <= p->a_ms) {
        // Marking B before A (or A after B) starts a new range at this point.
        if (is_a) p->b_ms = -1; else p->a_ms = -1;
    }
    if (p->repeat && !PlayerWin_ApplyLoop(win, p)) {
        p->repeat = false;
        PlayerWin_ApplyLoop(win, p);
    }
    char text[32];
    FormatShort(text, sizeof(text), is_a ? p->a_ms : p->b_ms);
    SetStatus(false, "%s: %s = %s. Press New block (B) to create blocks from A..B.", win->id, is_a ? "A" : "B", text);
    MarkWorkspaceDirty();
}

static void AfterEdit(void);

// A--/A++ and B--/B++ move an edge by one frame of the source. With repeat on they move the
// marks, except on a block without marks: there (and with repeat off) they trim the block itself
// (every use of it changes).
static bool PlayerWin_CanNudge(const Ws_Player *p)
{
    return p->repeat || p->source_type == ESource_Block;
}

static bool PlayerWin_NudgesMarks(const Ws_Player *p)
{
    bool has_marks = p->a_ms >= 0 || p->b_ms >= 0;
    return p->repeat && (has_marks || p->source_type != ESource_Block);
}

static void PlayerWin_Nudge(Editor_Win *win, bool is_a, int direction)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL || !Player_HasSource(win->player)) return;
    Ws_Player *p = &state->player;
    int64_t frame = (int64_t)llround(Player_FrameMs(win->player));
    if (frame <= 0) frame = 1;
    int64_t step = frame * direction;
    char text[32];

    if (PlayerWin_NudgesMarks(p)) {
        int64_t duration = Player_Duration(win->player);
        int64_t a = p->a_ms >= 0 ? p->a_ms : 0;
        int64_t b = p->b_ms >= 0 ? p->b_ms : duration;
        if (is_a) a = Int64Clamp(a + step, 0, b - frame);
        else      b = Int64Clamp(b + step, a + frame, duration);
        if (!Player_SetLoop(win->player, a, b, true)) { SetStatus(true, "Repeat: %s", Error_Get()); return; }
        p->a_ms = a;
        p->b_ms = b;
        Player_Seek(win->player, is_a ? a : b - frame);     // Show the edge frame
        FormatShort(text, sizeof(text), is_a ? a : b);
        SetStatus(false, "%s: %s = %s (one frame %s)", win->id, is_a ? "A" : "B", text, direction < 0 ? "earlier" : "later");
        MarkWorkspaceDirty();
        return;
    }

    Block *block = Block_Find(&ED.project, p->source);
    if (p->source_type != ESource_Block || block == NULL) return;
    char id[ID_LEN];
    Util_CopyString(id, sizeof(id), block->id);
    int64_t start = block->start_ms, end = block->end_ms;
    if (is_a) start += step; else end += step;
    if (!Block_Trim(&ED.project, id, start, end)) { SetStatus(true, "%s %s: %s", id, is_a ? "start" : "end", Error_Get()); return; }
    AfterEdit();
    block = Block_Find(&ED.project, id);
    int uses = block != NULL ? Block_ReferenceCount(&ED.project, id) : 0;
    PlayerWin_Apply(win, is_a ? 0 : Int64Max(0, end - start - frame), false);
    FormatShort(text, sizeof(text), is_a ? start : end);
    SetStatus(false, "Block %s: %s = %s%s", id, is_a ? "start" : "end", text, uses > 1 ? TextFormat(" (changes its %d uses)", uses) : "");
}

static void PlayerWin_ToggleRepeat(Editor_Win *win)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    Ws_Player *p = &state->player;
    p->repeat = !p->repeat;
    if (!PlayerWin_ApplyLoop(win, p)) {
        SetStatus(true, "Repeat: %s", Error_Get());
        p->repeat = false;
        PlayerWin_ApplyLoop(win, p);
        return;
    }
    MarkWorkspaceDirty();
}

static void PlayerWin_SetRepeat(Editor_Win *win, bool on)
{
    Ws_Window *state = Win_State(win);
    if (state != NULL && state->player.repeat != on) PlayerWin_ToggleRepeat(win);
}

// Minimal (one row of controls) or Advanced (info line, two rows); the title-bar button and Tab.
// Saved as `mode=compact|edit` in the workspace.
static void PlayerWin_ToggleMode(Editor_Win *win)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    state->player.edit_mode = !state->player.edit_mode;
    MarkWorkspaceDirty();
    SetStatus(false, "%s: %s controls (Tab switches)", win->id, state->player.edit_mode ? "advanced" : "minimal");
}

// Forgets A and B; repeat, if on, covers the whole source again.
static void PlayerWin_ClearMarks(Editor_Win *win)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    // Repeat stays on or off; without marks it covers the whole source.
    state->player.a_ms = state->player.b_ms = -1;
    if (!PlayerWin_ApplyLoop(win, &state->player)) state->player.repeat = false;
    MarkWorkspaceDirty();
}

// Copies the exact frame description (INI text, see docs/player.md) to the clipboard.
static void PlayerWin_CopyFrameInfo(Editor_Win *win)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL || !Player_HasSource(win->player)) { SetStatus(true, "Copy frame: the player is empty"); return; }
    const Ws_Player *p = &state->player;
    int64_t position = Player_Position(win->player);
    Source_Position where;
    if (!Source_Resolve(&ED.project, p->source_type, p->source, position, &where) || where.media == NULL) {
        SetStatus(true, "Copy frame: %s", Error_Get());
        return;
    }
    bool failed = false;
    const Frame_Index *index = Frame_CacheGet(where.media->path, &failed);
    Frame_Info info;
    if (!Frame_Describe(&ED.project, p->source_type, p->source, position, index, &info)) { SetStatus(true, "Copy frame: %s", Error_Get()); return; }
    char *text = Frame_FormatInfo(&info);
    SetClipboardText(text);
    free(text);
    if (info.exact) SetStatus(false, "Copied frame %d of %s (%lld ms) to the clipboard", info.frame_index, info.media_id, (long long)llround(info.pts_ms));
    else SetStatus(false, "Copied frame info of %s at %lld ms (frame index %s: not exact)", info.media_id, (long long)info.source_ms,
                   failed ? "unavailable" : "still being built");
}

static void SyncPlayerState(Editor_Win *win)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL || win->player == NULL) return;
    state->player.position_ms = Player_Position(win->player);
    state->player.playing     = Player_IsPlaying(win->player);
}
// < PLAYERS

// > WORKSPACE RUNTIME
static void DrawWindowContents(GUI_Window *window);
static Ws_Window *DockedAt(const char *monitor_id, const char *slot_id, const char *except_id);

// > REGIONS
// Normal mode: one region, the area between the bars. Desktop mode: one region per enabled
// monitor (the control bar's monitor minus the bars). Windows of a monitor that is away are
// shown in the main region but keep their monitor, so they return when it comes back.
static int MonitorRegion(const char *monitor_id, Rectangle *out)
{
    *out = ED.region;
    if (!ED.ws.desktop_mode) return -1;
    int index = Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, monitor_id);
    if (index < 0 || !Layout_RegionUsable(&ED.ws.monitors[index])) return -1;
    if (strcmp(monitor_id, ED.monitor_id) != 0) *out = FromView(ED.ws.monitors[index].canvas);
    return index;
}

static Rectangle WinRegion(const Ws_Window *state)
{
    Rectangle region;
    MonitorRegion(state->monitor, &region);
    return region;
}

static const Layout *MonitorLayout(const char *monitor_id)
{
    if (!ED.ws.desktop_mode) monitor_id = ED.monitor_id;
    int index = Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, monitor_id);
    return index >= 0 ? Workspace_FindLayout(&ED.ws, ED.ws.monitors[index].layout) : NULL;
}

// Canvas rectangle of a docked window's slot, if its monitor's layout still has that slot.
static bool SlotCanvas(const Ws_Window *state, Rectangle *out)
{
    const Layout *layout = MonitorLayout(state->monitor);
    int slot = layout != NULL && state->docked ? Layout_FindSlot(layout, state->slot) : -1;
    if (slot < 0) return false;
    *out = FromView(Layout_FromNormalized(layout->slots[slot].rect, ToView(WinRegion(state))));
    return true;
}

static void ApplyWindowShape(Editor_Win *win)
{
    Ws_Window *state   = Win_State(win);
    GUI_Window *window = GUI_GetWindow(win->win_id);
    if (state == NULL || window == NULL) return;
    Rectangle slot;
    if (state->maximized)                window->shape = WinRegion(state);
    else if (SlotCanvas(state, &slot))   window->shape = slot;
    else                                 window->shape = FromView(Layout_FromNormalized(state->rect, ToView(WinRegion(state))));
    win->last_shape = window->shape;
}

static void ApplyAllShapes(void)
{
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        if (ED.wins[i].used) ApplyWindowShape(&ED.wins[i]);
    }
}
// < REGIONS

// Opens the runtime side (imKairos window, player) of an existing workspace window.
static Editor_Win *OpenEditorWin(const char *id)
{
    Ws_Window *state = Workspace_Find(&ED.ws, id);
    if (state == NULL) return NULL;
    if (state->type == EWs_Player && PlayerCount() >= EDITOR_MAX_PLAYERS) {
        SetStatus(true, "At most %d players can be open; '%s' stays in the workspace files", EDITOR_MAX_PLAYERS, id);
        return NULL;
    }
    if (state->type != EWs_Player && Win_OfType(state->type) != NULL) return NULL;   // One of each panel
    int slot = -1;
    for (int i = 0; i < GUI_MAX_OPEN_WINS && slot < 0; i++) {
        if (!ED.wins[i].used && GUI_GetWindow(i + 1) == NULL) slot = i;
    }
    if (slot < 0) { SetStatus(true, "No room for another window"); return NULL; }

    Editor_Win *win = &ED.wins[slot];
    *win = (Editor_Win){ .used = true, .type = state->type, .win_id = slot + 1 };
    Util_CopyString(win->id, sizeof(win->id), id);
    if (win->type == EWs_Player) win->player = Player_Create();
    UpdateTitle(win);
    GUI_OpenWindow(win->win_id, win->title, win->type == EWs_Player ? PLAYER_THEME : EGUI_ThemeColor_Gray, NULL, false, DrawWindowContents);
    ApplyWindowShape(win);
    if (win->type == EWs_Player) {
        const Ws_Player *p = &state->player;
        PlayerWin_Apply(win, p->position_ms, ED.ws.restore_playback && p->playing);
    }
    return win;
}

static void ReleaseEditorWin(Editor_Win *win)
{
    PlayerWin_ClearLayers(win);
    if (win->player != NULL) Player_Destroy(win->player);
    if (win->texture.id != 0) UnloadTexture(win->texture);
    if (win->fsr_target.id != 0) UnloadRenderTexture(win->fsr_target);
    if (GUI_GetWindow(win->win_id) != NULL) GUI_RemoveWindow(win->win_id);
    *win = (Editor_Win){ 0 };
}

static void CloseAllWindows(void)
{
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        if (ED.wins[i].used) ReleaseEditorWin(&ED.wins[i]);
    }
}

static Editor_Win *AddWindow(EWs_Type type, View_Rect rect)
{
    Ws_Window *state = Workspace_Add(&ED.ws, type, NULL);
    if (state == NULL) { SetStatus(true, "%s", Error_Get()); return NULL; }
    state->rect = rect;
    Util_CopyString(state->monitor, sizeof(state->monitor), ED.monitor_id);
    char id[ID_LEN];
    Util_CopyString(id, sizeof(id), state->id);
    Editor_Win *win = OpenEditorWin(id);
    if (win == NULL) { Workspace_Remove(&ED.ws, id); return NULL; }
    GUI_ForceZindex(win->win_id);
    MarkWorkspaceDirty();
    return win;
}

// Next free spot for a new player: cascade from the centre of the region.
static View_Rect NewPlayerRect(void)
{
    int n = PlayerCount();
    float offset = 0.03f * (float)(n % 8);
    return (View_Rect){ 0.25f + offset, 0.08f + offset, 0.45f, 0.5f };
}

static Editor_Win *TimelineWindowPlayer(bool create);

static void CreateDefaultWindows(void)
{
    AddWindow(EWs_Library,   (View_Rect){ 0.0f,  0.0f,  0.2f,  0.62f });
    Editor_Win *player = AddWindow(EWs_Player, (View_Rect){ 0.2f, 0.0f, 0.55f, 0.62f });
    AddWindow(EWs_Inspector, (View_Rect){ 0.75f, 0.0f,  0.25f, 0.62f });
    AddWindow(EWs_Timeline,  (View_Rect){ 0.0f,  0.62f, 1.0f,  0.38f });
    Timeline *timeline = CurrentTimeline();
    if (player != NULL && timeline != NULL) {
        Win_State(player)->player.edit_mode = true;
        SetActivePlayer(player->id);
        TimelineWindowPlayer(false);
        PlayerWin_SetSource(player, ESource_Timeline, timeline->id, 0);
    }
}

// Monitors as raylib reports them (desktop coordinates).
static int DetectMonitors(Layout_Monitor *out)
{
    int count = GetMonitorCount();
    if (count > LAYOUT_MAX_MONITORS) count = LAYOUT_MAX_MONITORS;
    for (int i = 0; i < count; i++) {
        Vector2 position = GetMonitorPosition(i);
        out[i] = (Layout_Monitor){ .index = i, .connected = true, .enabled = true };
        Util_CopyString(out[i].name, sizeof(out[i].name), GetMonitorName(i));
        out[i].desktop = (View_Rect){ position.x, position.y, (float)GetMonitorWidth(i), (float)GetMonitorHeight(i) };
    }
    return count;
}

static void RefreshMonitors(void)
{
    Layout_Monitor detected[LAYOUT_MAX_MONITORS];
    int count = DetectMonitors(detected);
    ED.ws.monitor_count = Layout_MatchMonitors(ED.ws.monitors, ED.ws.monitor_count, detected, count);
    // The control bar stays on its monitor while that monitor is connected.
    int kept = Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, ED.monitor_id);
    if (kept >= 0 && ED.ws.monitors[kept].connected) return;
    int current = GetCurrentMonitor();
    ED.monitor_id[0] = '\0';
    for (int i = 0; i < ED.ws.monitor_count; i++) {
        if (ED.ws.monitors[i].index == current) Util_CopyString(ED.monitor_id, sizeof(ED.monitor_id), ED.ws.monitors[i].id);
    }
}

static uint64_t HashBytes(uint64_t hash, const void *data, size_t size)
{
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; i++) hash = (hash ^ bytes[i]) * 1099511628211ULL;
    return hash;
}

// > DESKTOP MODE
// A normal window rectangle (desktop coordinates) moved and shrunk onto the monitor it overlaps
// most, or onto the editor's current monitor when it is on none (monitors differ in size, and a
// saved rectangle can belong to a monitor that is gone). Returns false when it already fits.
static bool FitOnMonitors(View_Rect rect, View_Rect *out)
{
    Layout_Monitor detected[LAYOUT_MAX_MONITORS];
    int count = DetectMonitors(detected);
    int best = -1;
    float best_area = 0;
    for (int i = 0; i < count; i++) {
        View_Rect overlap = View_Intersect(rect, detected[i].desktop);
        float area = overlap.width * overlap.height;
        if (area > best_area) { best = i; best_area = area; }
    }
    if (best < 0) {
        int current = GetCurrentMonitor();
        best = current >= 0 && current < count ? current : 0;
    }
    if (count == 0) { *out = rect; return false; }
    *out = Layout_KeepInside(rect, detected[best].desktop);
    return memcmp(out, &rect, sizeof(View_Rect)) != 0;
}

// The editor's monitor follows the window: the monitor it is on when desktop mode starts gets
// the bars, and the windows that lived in the editor window go there with them.
static void FollowEditorMonitor(void)
{
    int current = GetCurrentMonitor();
    for (int i = 0; i < ED.ws.monitor_count; i++) {
        Layout_Monitor *m = &ED.ws.monitors[i];
        if (!m->connected || m->index != current || strcmp(m->id, ED.monitor_id) == 0) continue;
        for (int w = 0; w < ED.ws.window_count; w++) {
            Ws_Window *state = &ED.ws.windows[w];
            if (!state->monitor[0] || strcmp(state->monitor, ED.monitor_id) == 0) Util_CopyString(state->monitor, sizeof(state->monitor), m->id);
        }
        Util_CopyString(ED.monitor_id, sizeof(ED.monitor_id), m->id);
        return;
    }
}

// The window manager fits a window to the monitor it is on when resized: move it to its
// monitor first, then resize, then move again (the resize may have pushed it).
static void PlaceWindow(View_Rect rect)
{
    SetWindowPosition((int)rect.x, (int)rect.y);
    SetWindowSize((int)rect.width, (int)rect.height);
    SetWindowPosition((int)rect.x, (int)rect.y);
}

// One borderless raylib window covering the enabled monitors. On X11 it is fullscreen over them:
// it covers the panels and stays above them while it is the active window (the launcher still
// opens on top). Otherwise the window manager may grant less (KDE keeps normal windows inside
// the work area); regions are always computed from the size really granted.
static void SpanDesktop(void)
{
    View_Rect bounds = Layout_DesktopBounds(ED.ws.monitors, ED.ws.monitor_count);
    if (bounds.width <= 0 || bounds.height <= 0) return;
    SetWindowState(FLAG_WINDOW_UNDECORATED);
    SetWindowPosition((int)bounds.x, (int)bounds.y);
    SetWindowSize((int)bounds.width, (int)bounds.height);
    View_Rect used[LAYOUT_MAX_MONITORS];
    int used_count = 0;
    for (int i = 0; i < ED.ws.monitor_count; i++) {
        if (ED.ws.monitors[i].connected && ED.ws.monitors[i].enabled) used[used_count++] = ED.ws.monitors[i].desktop;
    }
    X11Win_SpanFullscreen(used, used_count);
}

static void RestoreNormalWindow(void)
{
    X11Win_LeaveFullscreen();
    ClearWindowState(FLAG_WINDOW_UNDECORATED);
    View_Rect normal = ED.ws.normal_window;
    if (normal.width >= 320 && normal.height >= 240) {
        FitOnMonitors(normal, &normal);
        PlaceWindow(normal);
    }
}

// After a monitor change: a normal window left off screen, or larger than the monitor it is now
// on, is moved onto a connected monitor.
static void KeepNormalWindowVisible(void)
{
    Vector2 position = GetWindowPosition();
    View_Rect window = { position.x, position.y, (float)GetScreenWidth(), (float)GetScreenHeight() }, fitted;
    if (IsWindowMinimized() || !FitOnMonitors(window, &fitted)) return;
    PlaceWindow(fitted);
}

// Per frame: applies desktop mode changes, notices monitor changes (every 2 s) and keeps the
// monitor canvases in sync with the real window.
static void UpdateDesktop(void)
{
    if (!ED.has_ws) return;
    double now = GetTime();
    if (now - ED.last_monitor_poll >= 2.0) {
        ED.last_monitor_poll = now;
        Layout_Monitor detected[LAYOUT_MAX_MONITORS];
        int count = DetectMonitors(detected);
        uint64_t hash = HashBytes(14695981039346656037ULL, &count, sizeof(count));
        for (int i = 0; i < count; i++) {
            hash = HashBytes(hash, detected[i].name, strlen(detected[i].name));
            hash = HashBytes(hash, &detected[i].desktop, sizeof(View_Rect));
        }
        if (ED.monitor_hash != 0 && hash != ED.monitor_hash) {
            RefreshMonitors();
            if (ED.ws.desktop_mode) SpanDesktop();
            else                    KeepNormalWindowVisible();
            SetStatus(false, "Monitors changed: %d connected. Windows of missing monitors are shown here until they return.", count);
            MarkWorkspaceDirty();
        }
        ED.monitor_hash = hash;
    }
    if (ED.ws.desktop_mode != ED.desktop_applied) {
        if (ED.ws.desktop_mode) SpanDesktop();
        else                    RestoreNormalWindow();
        ED.desktop_applied = ED.ws.desktop_mode;
    }
    Vector2 position = GetWindowPosition();
    View_Rect window = { position.x, position.y, (float)GetScreenWidth(), (float)GetScreenHeight() };
    if (ED.ws.desktop_mode) {
        Layout_ToCanvas(ED.ws.monitors, ED.ws.monitor_count, window);
    } else if (memcmp(&window, &ED.ws.normal_window, sizeof(View_Rect)) != 0 && !IsWindowMinimized()) {
        ED.ws.normal_window = window;
        MarkWorkspaceDirty();
    }
}

static void ToggleDesktopMode(void)
{
    if (!ED.ws.desktop_mode) {
        Vector2 position = GetWindowPosition();
        ED.ws.normal_window = (View_Rect){ position.x, position.y, (float)GetScreenWidth(), (float)GetScreenHeight() };
        FollowEditorMonitor();
        // Windows keep their place on the editor's monitor.
        for (int i = 0; i < ED.ws.window_count; i++) {
            if (!ED.ws.windows[i].monitor[0]) Util_CopyString(ED.ws.windows[i].monitor, sizeof(ED.ws.windows[i].monitor), ED.monitor_id);
        }
    }
    ED.ws.desktop_mode = !ED.ws.desktop_mode;
    SetStatus(false, ED.ws.desktop_mode ? "Desktop mode: the editor covers the enabled monitors" : "Normal window mode");
    MarkWorkspaceDirty();
}

// Docks the floating windows of a monitor into its free slots, front window first.
static void FillSlots(const char *monitor_id)
{
    const Layout *layout = MonitorLayout(monitor_id);
    if (layout == NULL || layout->slot_count == 0) { SetStatus(true, "The layout of %s has no slots (choose one in the Workspace panel)", monitor_id); return; }
    int docked = 0;
    for (int z = 0; z < GUI_MAX_OPEN_WINS; z++) {
        Editor_Win *win = Win_ByImKairos(GUI_CTX.state->z_index[z]);
        Ws_Window *state = Win_State(win);
        bool on_monitor = state != NULL && (!ED.ws.desktop_mode || strcmp(state->monitor, monitor_id) == 0);
        if (!on_monitor || (state->docked && Layout_FindSlot(layout, state->slot) >= 0)) continue;
        for (int s = 0; s < layout->slot_count; s++) {
            if (DockedAt(monitor_id, layout->slots[s].id, state->id) != NULL) continue;
            state->docked    = true;
            state->maximized = false;
            Util_CopyString(state->slot, sizeof(state->slot), layout->slots[s].id);
            Util_CopyString(state->monitor, sizeof(state->monitor), monitor_id);
            ApplyWindowShape(win);
            docked++;
            break;
        }
    }
    SetStatus(false, "Docked %d window(s) into %s (%s)", docked, layout->name, monitor_id);
    MarkWorkspaceDirty();
}
// < DESKTOP MODE

static int CompareWindowOrder(const void *a, const void *b)
{
    const Ws_Window *left = a, *right = b;
    return left->order - right->order;
}

static void LoadWorkspace(void)
{
    CloseAllWindows();
    if (ED.has_ws) Workspace_Free(&ED.ws);
    Workspace_Dir(&ED.project, ED.ws_dir, sizeof(ED.ws_dir));
    Workspace_LayoutsDir(&ED.project, ED.ws_layouts, sizeof(ED.ws_layouts));
    Workspace_Load(&ED.ws, ED.ws_dir, ED.ws_layouts);
    ED.has_ws = true;
    ED.active_player[0] = '\0';
    RefreshMonitors();

    // Front to back; imKairos' z order is then set explicitly.
    qsort(ED.ws.windows, (size_t)ED.ws.window_count, sizeof(Ws_Window), CompareWindowOrder);
    int z = 0;
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) GUI_CTX.state->z_index[i] = 0;
    for (int i = 0; i < ED.ws.window_count; i++) {
        char id[ID_LEN];
        Util_CopyString(id, sizeof(id), ED.ws.windows[i].id);
        Editor_Win *win = OpenEditorWin(id);
        if (win != NULL) GUI_CTX.state->z_index[z++] = win->win_id;
    }
    Editor_Win *timeline_win = Win_OfType(EWs_Timeline);
    Ws_Window *timeline_state = Win_State(timeline_win);
    if (timeline_state != NULL) {
        if (timeline_state->timeline.timeline[0]) Util_CopyString(ED.timeline_id, sizeof(ED.timeline_id), timeline_state->timeline.timeline);
        ED.px_per_ms   = timeline_state->timeline.px_per_second / 1000.0f;
        ED.scroll_ms   = (float)timeline_state->timeline.scroll_ms;
        ED.fit_pending = ED.px_per_ms <= 0;
        ED.playhead_ms = timeline_state->timeline.playhead_ms;
        ED.saved_px_per_ms = ED.px_per_ms;
        ED.saved_scroll_ms = ED.scroll_ms;
        UpdateTitle(timeline_win);
    }
    if (ED.ws.window_count == 0) CreateDefaultWindows();
    Editor_Win *front = Win_ByImKairos(GUI_CTX.state->z_index[0]);
    if (front != NULL && front->type == EWs_Player) Util_CopyString(ED.active_player, sizeof(ED.active_player), front->id);
    ED.ws_signature    = Workspace_Signature(ED.ws_dir);
    ED.ws_dirty        = false;
    ED.desktop_applied = !ED.ws.desktop_mode;      // Apply the saved window mode next frame

    if (ED.ws.issues.count > 0) SetStatus(true, "Workspace: %d problem(s) (files left untouched). First: %s", ED.ws.issues.count, ED.ws.issues.items[0]);
}

// Runtime state -> workspace (positions, view of the timeline, stacking order).
static void SyncWorkspace(void)
{
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        Editor_Win *win = &ED.wins[i];
        Ws_Window *state = win->used ? Win_State(win) : NULL;
        if (state == NULL) continue;
        if (win->type == EWs_Player) SyncPlayerState(win);
        if (win->type == EWs_Timeline) {
            Util_CopyString(state->timeline.timeline, sizeof(state->timeline.timeline), ED.timeline_id);
            state->timeline.px_per_second = ED.px_per_ms * 1000.0f;
            state->timeline.scroll_ms     = (int64_t)ED.scroll_ms;
            state->timeline.playhead_ms   = ED.playhead_ms;
        }
    }
    int order = 0;
    for (int z = 0; z < GUI_MAX_OPEN_WINS; z++) {
        Ws_Window *state = Win_State(Win_ByImKairos(GUI_CTX.state->z_index[z]));
        if (state != NULL) state->order = order++;
    }
}

static void SaveWorkspace(void)
{
    if (!ED.has_ws || !ED.has_project) return;
    SyncWorkspace();
    if (!Workspace_Save(&ED.ws, ED.ws_dir)) SetStatus(true, "Workspace not saved: %s", Error_Get());
    ED.ws_signature = Workspace_Signature(ED.ws_dir);
    ED.ws_dirty     = false;
}

// Snapshots the workspace into the preset `name`, which becomes the current preset.
static void SavePresetNamed(const char *wanted)
{
    char name[ID_LEN];
    Util_CopyString(name, sizeof(name), wanted);         // `wanted` may be ED.ws.preset itself
    bool replaced = Workspace_PresetExists(&ED.project, name);
    Util_CopyString(ED.ws.preset, sizeof(ED.ws.preset), name);
    SaveWorkspace();
    if (Workspace_SavePreset(&ED.project, &ED.ws, name)) SetStatus(false, "%s preset '%s'", replaced ? "Updated" : "Saved", name);
    else SetStatus(true, "Preset: %s", Error_Get());
}

// > DOCKING
// Slot under the mouse while a window is dragged: only the small target in the middle of a slot
// docks, so ordinary moves never snap by accident. Shift disables docking.
static int DockTarget(const char *monitor_id, Rectangle *out_slot)
{
    if (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) return -1;
    Vector2 mouse = GetMousePosition();
    char under[ID_LEN];
    Util_CopyString(under, sizeof(under), monitor_id);
    if (ED.ws.desktop_mode) {
        int index = Layout_RegionAt(ED.ws.monitors, ED.ws.monitor_count, mouse.x, mouse.y);
        if (index >= 0) Util_CopyString(under, sizeof(under), ED.ws.monitors[index].id);
    }
    const Layout *layout = MonitorLayout(under);
    Rectangle region;
    MonitorRegion(under, &region);
    int slot = layout != NULL ? Layout_SlotAt(layout, ToView(region), mouse.x, mouse.y) : -1;
    if (slot < 0) return -1;
    View_Rect canvas = Layout_FromNormalized(layout->slots[slot].rect, ToView(region));
    if (!View_RectContains(Layout_SlotTarget(canvas), mouse.x, mouse.y)) return -1;
    if (out_slot != NULL) *out_slot = FromView(canvas);
    return slot;
}

static Ws_Window *DockedAt(const char *monitor_id, const char *slot_id, const char *except_id)
{
    for (int i = 0; i < ED.ws.window_count; i++) {
        Ws_Window *other = &ED.ws.windows[i];
        if (other->docked && strcmp(other->monitor, monitor_id) == 0 && strcmp(other->slot, slot_id) == 0 &&
            strcmp(other->id, except_id) != 0) return other;
    }
    return NULL;
}

static void DropWindow(Editor_Win *win, Ws_Window *state, GUI_Window *window)
{
    Rectangle slot_canvas;
    int slot = DockTarget(state->monitor, &slot_canvas);
    if (slot < 0) {
        // Floating: keep it inside its monitor.
        window->shape = FromView(Layout_KeepInside(ToView(window->shape), ToView(WinRegion(state))));
        return;
    }
    const Layout *layout = MonitorLayout(state->monitor);
    const char *slot_id = layout->slots[slot].id;
    Ws_Window *other = DockedAt(state->monitor, slot_id, state->id);
    if (other != NULL) {
        // Swap: the window in the slot takes the dragged window's previous place.
        char other_id[ID_LEN];
        Util_CopyString(other_id, sizeof(other_id), other->id);
        other->docked = win->drag_was_docked;
        Util_CopyString(other->slot, sizeof(other->slot), win->drag_slot);
        Util_CopyString(other->monitor, sizeof(other->monitor), win->drag_monitor);
        if (!win->drag_was_docked) other->rect = win->drag_rect;
        Editor_Win *other_win = Win_Find(other_id);
        if (other_win != NULL) ApplyWindowShape(other_win);
        SetStatus(false, "Swapped %s and %s", state->id, other_id);
    }
    state->docked = true;
    Util_CopyString(state->slot, sizeof(state->slot), slot_id);
    window->shape = slot_canvas;
}

// Slot outlines and the drop target while a window is dragged.
static void DrawDockPreview(void)
{
    Editor_Win *dragged = NULL;
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        if (ED.wins[i].used && ED.wins[i].moving) dragged = &ED.wins[i];
    }
    if (dragged == NULL) return;
    for (int m = -1; m < (ED.ws.desktop_mode ? ED.ws.monitor_count : 0); m++) {
        const char *monitor_id = m < 0 ? ED.monitor_id : ED.ws.monitors[m].id;
        if (m >= 0 && (strcmp(monitor_id, ED.monitor_id) == 0 || !Layout_RegionUsable(&ED.ws.monitors[m]))) continue;
        const Layout *layout = MonitorLayout(monitor_id);
        Rectangle region;
        MonitorRegion(monitor_id, &region);
        for (int s = 0; layout != NULL && s < layout->slot_count; s++) {
            View_Rect canvas = Layout_FromNormalized(layout->slots[s].rect, ToView(region));
            DrawRectangleLinesEx(Inset(FromView(canvas), 2), 1, ColorAlpha(SKYBLUE, 0.5f));
            DrawRectangleRec(FromView(Layout_SlotTarget(canvas)), ColorAlpha(SKYBLUE, 0.18f));
        }
    }
    Rectangle target;
    if (DockTarget(Win_State(dragged)->monitor, &target) >= 0) {
        DrawRectangleRec(target, ColorAlpha(SKYBLUE, 0.25f));
        DrawRectangleLinesEx(target, 3, SKYBLUE);
    }
}
// < DOCKING

// Per frame: window moves and closes, the active player, autosave and external changes.
static void UpdateWorkspace(void)
{
    if (!ED.has_ws) return;
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        Editor_Win *win = &ED.wins[i];
        if (!win->used) continue;
        GUI_Window *window = GUI_GetWindow(win->win_id);
        Ws_Window *state = Win_State(win);
        if (window == NULL || state == NULL) {
            // Closed with its title-bar button: the window leaves the workspace.
            if (state != NULL) Workspace_Remove(&ED.ws, win->id);
            if (strcmp(ED.active_player, win->id) == 0) ED.active_player[0] = '\0';
            SetStatus(false, "Closed %s", win->id);
            ReleaseEditorWin(win);
            MarkWorkspaceDirty();
            continue;
        }
        // imKairos' window menu and a double click on the title maximize a window over all the
        // window limits. The editor maximizes over the window's monitor and saves it in the
        // workspace: take imKairos' maximize as the title bar's Max button.
        if (window->maximized) {
            window->maximized = false;
            state->maximized  = !state->maximized;
            ApplyWindowShape(win);
            MarkWorkspaceDirty();
        }
        bool moving = GUI_CTX.temp->window_current_action == EGUI_WindowAction_Moving && GUI_CTX.state->z_index[0] == win->win_id;
        if (moving && !win->moving) {
            // Remember where it came from: dropping on an occupied slot swaps the two windows.
            win->drag_was_docked = state->docked && !state->maximized;
            Util_CopyString(win->drag_slot, sizeof(win->drag_slot), state->slot);
            Util_CopyString(win->drag_monitor, sizeof(win->drag_monitor), state->monitor);
            win->drag_rect = state->rect;
        }
        bool dropped = win->moving && !moving;
        win->moving = moving;
        bool moved = memcmp(&window->shape, &win->last_shape, sizeof(Rectangle)) != 0;
        if (moved || dropped) {
            // The monitor is the one the window overlaps most (desktop mode).
            if (ED.ws.desktop_mode) {
                int best = Layout_BestRegion(ED.ws.monitors, ED.ws.monitor_count, ToView(window->shape));
                if (best >= 0) Util_CopyString(state->monitor, sizeof(state->monitor), ED.ws.monitors[best].id);
            } else {
                Util_CopyString(state->monitor, sizeof(state->monitor), ED.monitor_id);
            }
            if (moved) { state->maximized = false; state->docked = false; }
            if (dropped) DropWindow(win, state, window);
            win->last_shape = window->shape;
            state->rect     = Layout_ToNormalized(ToView(window->shape), ToView(WinRegion(state)));
            MarkWorkspaceDirty();
        }
    }

    Editor_Win *front = Win_ByImKairos(GUI_CTX.state->z_index[0]);
    if (front != NULL && front->type == EWs_Player && strcmp(front->id, ED.active_player) != 0) SetActivePlayer(front->id);

    // Timeline zoom and scroll are part of the workspace.
    if (ED.px_per_ms != ED.saved_px_per_ms || ED.scroll_ms != ED.saved_scroll_ms) {
        ED.saved_px_per_ms = ED.px_per_ms;
        ED.saved_scroll_ms = ED.scroll_ms;
        if (Win_OfType(EWs_Timeline) != NULL) MarkWorkspaceDirty();
    }

    double now = GetTime();
    bool mouse_busy = IsMouseButtonDown(MOUSE_BUTTON_LEFT) || IsMouseButtonDown(MOUSE_BUTTON_RIGHT);
    if (ED.ws_dirty && !mouse_busy && now - ED.ws_dirty_at > EDITOR_SAVE_DELAY) SaveWorkspace();

    if (now - ED.ws_last_check >= 1.0) {
        ED.ws_last_check = now;
        if (Workspace_Signature(ED.ws_dir) != ED.ws_signature) {
            bool had_changes = ED.ws_dirty;
            LoadWorkspace();
            if (had_changes) SetStatus(true, "Workspace files changed on disk: reloaded them (your change of the last second was not saved)");
            else             SetStatus(false, "Workspace files changed on disk: reloaded");
        }
    }
}

// Audible players share the output: 1/sqrt(n) headroom keeps the mix from clipping.
// HQ follows the size on screen: once it has differed by EDITOR_HQ_CHANGE for EDITOR_HQ_WAIT
// seconds (not while scrubbing), the player decodes again at the new size, where it was.
static void PlayerWin_FollowSize(Editor_Win *win)
{
    const Ws_Window *state = Win_State(win);
    if (state == NULL || !Player_HasSource(win->player) || win->decode_w <= 0) return;
    int w = 0, h = 0;
    FitPreviewSize(win, win->image_w, win->image_h, &w, &h);
    bool differs = fabs((double)(w - win->decode_w)) > win->decode_w * EDITOR_HQ_CHANGE;
    if (!differs || win->scrubbing) { win->resize_since = 0; return; }
    if (win->resize_since == 0) { win->resize_since = GetTime(); return; }
    if (GetTime() - win->resize_since < EDITOR_HQ_WAIT) return;
    PlayerWin_Apply(win, Player_Position(win->player), Player_IsPlaying(win->player));
}

// > LOOP CACHE
// The A/B loop cache of every player shares one limit (workspace `loop_cache`). Auto: a quarter
// of the RAM, and at most a third of what is available now (counting what the cache already holds,
// since it is part of what is in use).
static size_t MeminfoBytes(const char *text, const char *key)
{
    const char *at = strstr(text, key);
    if (at == NULL) return 0;
    unsigned long long kb = 0;
    if (sscanf(at + strlen(key), " %llu", &kb) != 1) return 0;
    return (size_t)kb * 1024;
}

static size_t LoopCacheAuto(void)
{
    char *text = Util_ReadFile("/proc/meminfo", NULL);
    if (text == NULL) return (size_t)2 << 30;
    size_t total     = MeminfoBytes(text, "MemTotal:");
    size_t available = MeminfoBytes(text, "MemAvailable:");
    free(text);
    size_t quarter = total / 4;
    size_t third   = (available + Player_CacheUsed()) / 3;
    return quarter < third ? quarter : third;
}

static size_t LoopCacheLimit(void)
{
    if (ED.ws.loop_cache_gb == WS_LOOP_CACHE_AUTO) return LoopCacheAuto();
    return ED.ws.loop_cache_gb > 0 ? (size_t)ED.ws.loop_cache_gb << 30 : 0;
}

static double LOOP_CACHE_CHECKED = -100;

// Every 2 s (Auto follows the free memory), or right away after the setting changed: then the
// players whose loop did not fit, or that hold a cache, start their range again with the new limit.
static void UpdateLoopCache(bool changed)
{
    double now = GetTime();
    if (!changed && now - LOOP_CACHE_CHECKED < 2.0) return;
    LOOP_CACHE_CHECKED = now;
    Player_SetCacheLimit(LoopCacheLimit());
    if (!changed) return;
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        Editor_Win *win = &ED.wins[i];
        if (!win->used || win->player == NULL || !Player_HasSource(win->player)) continue;
        EPlayer_Cache state = Player_CacheState(win->player);
        if (state != EPlayer_Cache_None) Player_Seek(win->player, Player_Position(win->player));
    }
}

static const char *GigabytesText(size_t bytes)
{
    return TextFormat("%.1f GB", (double)bytes / (double)(1u << 30));
}

// Auto -> Off -> 1 -> 2 -> 4 -> 8 -> 16 -> 32 GB -> Auto
static void CycleLoopCache(void)
{
    int gb = ED.ws.loop_cache_gb;
    if (gb == WS_LOOP_CACHE_AUTO) gb = 0;
    else if (gb == 0)             gb = 1;
    else if (gb >= 32)            gb = WS_LOOP_CACHE_AUTO;
    else                          gb *= 2;
    ED.ws.loop_cache_gb = gb;
    MarkWorkspaceDirty();
    UpdateLoopCache(true);
}
// < LOOP CACHE

static void UpdatePlayers(void)
{
    UpdateLoopCache(false);
    int audible = 0;
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        Editor_Win *win = &ED.wins[i];
        if (!win->used || win->player == NULL) continue;
        audible += Player_IsPlaying(win->player) && !Player_IsMuted(win->player) && Player_Volume(win->player) > 0.0f;
    }
    float gain = audible > 1 ? 1.0f / sqrtf((float)audible) : 1.0f;
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        Editor_Win *win = &ED.wins[i];
        if (!win->used || win->player == NULL) continue;
        if (win->source_dirty) {
            bool playing = Player_IsPlaying(win->player);
            PlayerWin_Apply(win, Player_Position(win->player), playing);
        }
        PlayerWin_FollowSize(win);
        Player_SetMixGain(win->player, gain);
        if (Player_Update(win->player)) UploadFrame(win);
        PlayerWin_SyncLayers(win);
    }
    ED.mix_gain = gain;
}

// The player driven by the timeline window (its playhead and A/B marks).
static Editor_Win *TimelineWindowPlayer(bool create)
{
    Ws_Window *timeline_state = Win_State(Win_OfType(EWs_Timeline));
    Editor_Win *player = timeline_state != NULL ? Win_Find(timeline_state->timeline.player) : NULL;
    if (player != NULL && player->type == EWs_Player) return player;
    player = ActivePlayer();
    if (player == NULL && create) player = AddWindow(EWs_Player, NewPlayerRect());
    timeline_state = Win_State(Win_OfType(EWs_Timeline));
    if (player != NULL && timeline_state != NULL) {
        Util_CopyString(timeline_state->timeline.player, sizeof(timeline_state->timeline.player), player->id);
        MarkWorkspaceDirty();
    }
    return player;
}

static bool PlayerShowsTimeline(Editor_Win *win)
{
    Ws_Window *state = Win_State(win);
    return state != NULL && state->player.source_type == ESource_Timeline && strcmp(state->player.source, ED.timeline_id) == 0;
}

static void LoadIntoActivePlayer(ESource type, const char *id)
{
    Editor_Win *win = ActivePlayer();
    if (win == NULL) win = AddWindow(EWs_Player, NewPlayerRect());
    if (win == NULL) return;
    PlayerWin_SetSource(win, type, id, 0);
}

// Play Active / Play New: load a media or block into the active player (or a new one) and play.
static void PlaySource(ESource type, const char *id, bool new_player)
{
    Editor_Win *win = new_player ? NULL : ActivePlayer();
    if (win == NULL) win = AddWindow(EWs_Player, NewPlayerRect());
    if (win == NULL) return;
    SetActivePlayer(win->id);
    PlayerWin_SetSource(win, type, id, 0);
    if (!Player_HasSource(win->player)) { SetStatus(true, "%s: cannot play %s '%s'", win->id, Source_Name(type), id); return; }
    Player_Play(win->player);
    SetStatus(false, "%s: playing %s '%s'", win->id, Source_Name(type), id);
}

// The two play buttons of a list row or the inspector. Labels shrink when there is little room.
// `enabled` is false when the click is outside the visible part of a scrolled list.
static void PlayButtons(Rectangle shape, ESource type, const char *id, bool vertical, bool enabled)
{
    GUI_DrawState saved = GridBegin(shape);
        if (vertical) GUI_GridForXY(0, shape.height / 2, 0);
        else          GridCols(2, shape.height);
        Rectangle first  = vertical ? GUI_GridNextY() : GUI_GridNextX();
        Rectangle second = vertical ? GUI_GridNextY() : GUI_GridNextX();
    GridEnd(saved);
    bool roomy = first.width >= LabelWidth("Play Active", TEXT_NORMAL) + 16 * Scale();
    if (GUI_Button(GUI_MakeBoxColor(Inset(first, 1), EGUI_ThemeColor_Green), roomy ? "Play Active" : "Active", NULL) && enabled) PlaySource(type, id, false);
    if (GUI_Button(GUI_MakeBoxColor(Inset(second, 1), EGUI_ThemeColor_Abstractica), roomy ? "Play New" : "New", NULL) && enabled) PlaySource(type, id, true);
}

static void DuplicatePlayer(Editor_Win *source)
{
    Ws_Window *from = Win_State(source);
    if (from == NULL) return;
    SyncPlayerState(source);
    Ws_Window copy = *from;
    Editor_Win *win = AddWindow(EWs_Player, (View_Rect){ copy.rect.x + 0.03f, copy.rect.y + 0.03f, copy.rect.width, copy.rect.height });
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    state->player = copy.player;
    state->player.playing = false;
    PlayerWin_Apply(win, copy.player.position_ms, false);
    SetStatus(false, "Duplicated %s as %s", source->id, win->id);
}
// < WORKSPACE RUNTIME

// > PROJECT STATE
static void AfterEdit(void)
{
    ED.signature = Project_Signature(&ED.project);
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        if (ED.wins[i].used && ED.wins[i].type == EWs_Player) ED.wins[i].source_dirty = true;
    }
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL || ED.selected_entry >= timeline->entry_count) ED.selected_entry = -1;
    if (ED.selected_block[0] && Block_Find(&ED.project, ED.selected_block) == NULL) ED.selected_block[0] = '\0';
    if (ED.selected_media[0] && Media_Find(&ED.project, ED.selected_media) == NULL) ED.selected_media[0] = '\0';
    ED.loaded_block[0]    = '\0';
    ED.loaded_timeline[0] = '\0';
}

// > RECENT PROJECT
// The last opened project is kept in $XDG_CONFIG_HOME/flat-video-editor/last_project
// (default ~/.config/...), so the editor reopens it when started without a directory.

static bool LastProjectFile(char *out, size_t size)
{
    const char *config_home = getenv("XDG_CONFIG_HOME");
    const char *home        = getenv("HOME");
    char config_dir[PATH_LEN];
    if (config_home != NULL && config_home[0] != '\0') Util_CopyString(config_dir, sizeof(config_dir), config_home);
    else if (home != NULL && home[0] != '\0')          Util_JoinPath(config_dir, sizeof(config_dir), home, ".config");
    else return false;
    Util_JoinPath(out, size, config_dir, "flat-video-editor/last_project");
    return true;
}

static void RememberProject(const char *root)
{
    // The GUI smoke test must not replace the user's last project.
    const char *autotest   = getenv("VIDEO_GUI_AUTOTEST");
    const char *acceptance = getenv("VIDEO_GUI_ACCEPTANCE");
    if ((autotest != NULL && autotest[0] != '\0') || (acceptance != NULL && acceptance[0] != '\0')) return;

    char path[PATH_LEN], dir[PATH_LEN];
    if (!LastProjectFile(path, sizeof(path))) return;
    Util_DirName(dir, sizeof(dir), path);
    if (!Util_MakeDirs(dir)) return;
    Util_WriteFileAtomic(path, root, strlen(root));
}

static bool RecallProject(char *out, size_t size)
{
    char path[PATH_LEN];
    if (!LastProjectFile(path, sizeof(path))) return false;
    char *data = Util_ReadFile(path, NULL);
    if (data == NULL) return false;
    char *root = Util_Trim(data);
    bool found = root[0] != '\0' && Project_Locate(root, out, size);
    free(data);
    return found;
}

// < RECENT PROJECT

static void OpenPrompt(EPrompt prompt, const char *title, const char *initial);
static void CheckMoves(bool always_show);

// Loads a project whose passkey was already checked.
static bool OpenUnlockedProject(const char *root)
{
    Project project;
    if (!Project_Open(&project, root)) {
        SetStatus(true, "%s", Error_Get());
        return false;
    }
    if (ED.has_project) {
        SaveWorkspace();
        CloseAllWindows();
        if (ED.music != NULL) Player_Destroy(ED.music);
        ED.music = NULL;
        ED.music_album[0] = ED.music_target[0] = ED.music_media[0] = ED.library_album[0] = '\0';
        Project_Free(&ED.project);
    }
    ED.project          = project;
    ED.has_project      = true;
    ED.timeline_id[0]   = '\0';
    ED.selected_entry   = -1;
    ED.selected_block[0] = ED.selected_media[0] = '\0';
    ED.fit_pending      = true;
    ED.playhead_ms      = 0;
    AfterEdit();
    ED.open_signature = ED.signature;
    LoadWorkspace();
    ED.moves_open = false;
    CheckMoves(false);
    SetWindowTitle(TextFormat("%s - Flat Video Editor", ED.project.name));
    RememberProject(ED.project.root);
    if (ED.project.load_issue_count > 0) SetStatus(true, "Opened %s with %d unreadable file(s): run Validate", ED.project.name, ED.project.load_issue_count);
    else if (!ED.status[0]) SetStatus(false, "Opened %s", ED.project.root);
    return true;
}

// Nothing of the project is loaded until its passkey is given. A new project starts with the
// default passkey and opens directly. VIDEO_PASSKEY (tests, scripts) is checked like typed text.
static bool OpenProject(const char *dir)
{
    char root[PATH_LEN];
    if (!Project_Locate(dir, root, sizeof(root))) {
        if (!Project_Create(dir, NULL)) {
            SetStatus(true, "%s", Error_Get());
            return false;
        }
        Util_AbsolutePath(root, sizeof(root), dir);
        SetStatus(false, "Created new project in %s (passkey %s: File > Change passkey)", root, PROJECT_DEFAULT_PASSKEY);
        return OpenUnlockedProject(root);
    }
    const char *from_env = getenv("VIDEO_PASSKEY");
    if (from_env != NULL) {
        if (!Project_CheckPasskey(root, from_env)) { SetStatus(true, "Wrong passkey (VIDEO_PASSKEY): %s not opened", root); return false; }
        return OpenUnlockedProject(root);
    }
    Util_CopyString(ED.pending_root, sizeof(ED.pending_root), root);
    OpenPrompt(EPrompt_Passkey, TextFormat("Passkey for %s:", Util_BaseName(root)), "");
    return false;
}

static void ReloadProject(bool external)
{
    if (!ED.has_project) return;
    if (!Project_Reload(&ED.project)) {
        SetStatus(true, "Reload failed: %s", Error_Get());
        return;
    }
    AfterEdit();
    SetStatus(false, external ? "Reloaded external changes from disk" : "Reloaded project from disk");
    CheckMoves(false);      // moves.ini may have come from another computer
}

// Poll project files once a second so external edits (text editor, CLI, agents) show up.
static void CheckExternalChanges(void)
{
    if (!ED.has_project) return;
    double now = GetTime();
    if (now - ED.last_signature_check < 1.0) return;
    ED.last_signature_check = now;
    if (Project_Signature(&ED.project) != ED.signature) ReloadProject(true);
}
// < PROJECT STATE

// > ACTIONS
static void OpenPrompt(EPrompt prompt, const char *title, const char *initial)
{
    ED.prompt = prompt;
    Util_CopyString(ED.prompt_title, sizeof(ED.prompt_title), title);
    Util_CopyString(ED.prompt_text, sizeof(ED.prompt_text), initial != NULL ? initial : "");
    GUI_CTX.temp->control_focus_ptr = ED.prompt_text;
}

static int EntryUnderPlayhead(Timeline *timeline)
{
    Timeline_Position position;
    if (Timeline_Resolve(&ED.project, timeline, ED.playhead_ms, &position)) return position.entry;
    return -1;
}

static void SelectEntry(int index)
{
    Timeline *timeline = CurrentTimeline();
    ED.selected_entry = index;
    ED.clip_track[0]  = '\0';
    if (timeline != NULL && index >= 0 && index < timeline->entry_count) {
        Util_CopyString(ED.selected_block, sizeof(ED.selected_block), timeline->entries[index]);
        Block *block = SelectedBlock();
        if (block != NULL) Util_CopyString(ED.selected_media, sizeof(ED.selected_media), block->media_id);
        ED.inspector = EInspector_Block;
    }
}

// The selected clip of a layered track, or NULL.
static Timeline_Clip *SelectedTrackClip(Timeline *timeline, int *out_track)
{
    if (timeline == NULL || ED.clip_track[0] == '\0') return NULL;
    int track = Timeline_FindTrack(timeline, ED.clip_track);
    if (track < 0 || ED.clip_index < 0 || ED.clip_index >= timeline->tracks[track].clip_count) return NULL;
    if (out_track != NULL) *out_track = track;
    return &timeline->tracks[track].clips[ED.clip_index];
}

static void ActionSplit(void)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) return;
    // A selected track clip is cut at the playhead (its fades go to the outer parts).
    Timeline_Clip *clip = SelectedTrackClip(timeline, NULL);
    if (clip != NULL) {
        int64_t offset = ED.playhead_ms - clip->start_ms;
        char track[ID_LEN];
        Util_CopyString(track, sizeof(track), ED.clip_track);
        if (!Timeline_SplitClip(&ED.project, timeline, track, ED.clip_index, offset)) {
            SetStatus(true, "Split: put the playhead inside the selected clip (%s)", Error_Get());
            return;
        }
        AfterEdit();
        ED.clip_index++;
        SetStatus(false, "Split the clip at %.2f s (track '%s')", (double)ED.playhead_ms / 1000.0, track);
        return;
    }
    int index = EntryUnderPlayhead(timeline);
    if (index < 0) { SetStatus(true, "Split: put the compositor playhead inside a clip"); return; }
    int64_t offset = ED.playhead_ms - Timeline_EntryStart(&ED.project, timeline, index);
    if (!Timeline_SplitEntry(&ED.project, timeline, index, offset)) { SetStatus(true, "Split: %s", Error_Get()); return; }
    AfterEdit();
    SelectEntry(index + 1);
    SetStatus(false, "Split clip %d at %lld ms", index + 1, (long long)offset);
}

static void ActionRemoveEntry(void)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline != NULL && ED.clip_track[0]) {
        char track[ID_LEN];
        Util_CopyString(track, sizeof(track), ED.clip_track);
        ED.clip_track[0] = '\0';
        if (Timeline_RemoveClip(&ED.project, timeline, track, ED.clip_index)) { AfterEdit(); SetStatus(false, "Removed the clip from track '%s' (the block is kept)", track); }
        else SetStatus(true, "%s", Error_Get());
        return;
    }
    if (timeline == NULL || ED.selected_entry < 0) { SetStatus(true, "Select a clip in the compositor first"); return; }
    char removed[ID_LEN];
    Util_CopyString(removed, sizeof(removed), timeline->entries[ED.selected_entry]);
    if (!Timeline_Remove(&ED.project, timeline, ED.selected_entry)) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    SetStatus(false, "Removed the clip '%s' from the compositor (the block is kept)", removed);
}

static void ActionDuplicateEntry(void)
{
    Timeline *timeline = CurrentTimeline();
    // A selected track clip is repeated right after itself, with its fades and gain.
    Timeline_Clip *clip = SelectedTrackClip(timeline, NULL);
    if (clip != NULL) {
        Timeline_Clip copy = *clip;
        char track[ID_LEN];
        Util_CopyString(track, sizeof(track), ED.clip_track);
        int64_t end = Timeline_ClipEnd(&ED.project, clip);
        int index = Timeline_AddClip(&ED.project, timeline, track, copy.block, end);
        if (index < 0 || !Timeline_SetClipEnvelope(&ED.project, timeline, track, index, copy.fade_in_ms, copy.fade_out_ms, copy.gain)) {
            SetStatus(true, "Duplicate: %s", Error_Get());
            return;
        }
        AfterEdit();
        ED.clip_index = index;
        SetStatus(false, "Repeated '%s' at %.2f s", copy.block, (double)end / 1000.0);
        return;
    }
    if (timeline == NULL || ED.selected_entry < 0) { SetStatus(true, "Select a clip in the compositor first"); return; }
    if (!Timeline_DuplicateEntry(&ED.project, timeline, ED.selected_entry)) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    SelectEntry(ED.selected_entry + 1);
    SetStatus(false, "Duplicated entry");
}

// Creates blocks from the active player's A/B range: one block for a media or block source,
// one per entry crossed for a timeline. The source itself does not change.
static void ActionAddBlock(void)
{
    Editor_Win *win  = ActivePlayer();
    Ws_Window *state = Win_State(win);
    if (state == NULL || state->player.source_type == ESource_None) {
        SetStatus(true, "New block: open a video in a player, then mark A (I) and B (O)");
        return;
    }
    Ws_Player *p = &state->player;
    if (p->a_ms < 0 && p->b_ms < 0) { SetStatus(true, "New block: mark A (I) and B (O) in %s first", win->id); return; }
    int64_t a = p->a_ms >= 0 ? p->a_ms : 0;
    int64_t b = p->b_ms >= 0 ? p->b_ms : Player_Duration(win->player);
    char ids[EDITOR_MAX_NEW_BLOCKS][ID_LEN];
    int created = Source_CreateBlocks(&ED.project, p->source_type, p->source, a, b, NULL, EDITOR_MIN_BLOCK_MS, ids, EDITOR_MAX_NEW_BLOCKS);
    if (created == 0) { SetStatus(true, "New block: %s", Error_Get()); return; }
    AfterEdit();
    int last = created < EDITOR_MAX_NEW_BLOCKS ? created - 1 : EDITOR_MAX_NEW_BLOCKS - 1;
    Util_CopyString(ED.selected_block, sizeof(ED.selected_block), ids[last]);
    ED.inspector = EInspector_Block;
    if (created == 1) SetStatus(false, "Created block '%s' from %s A..B. Next: drag it to the compositor or press Add to compositor.", ids[0], win->id);
    else              SetStatus(false, "Created %d blocks from %s A..B (one per source fragment)", created, win->id);
}

// The tag id comes from the typed name ("B roll" -> B_roll); the name is kept for display.
static void ActionCreateTag(void)
{
    char name[NAME_LEN], id[ID_LEN];
    Util_CopyString(name, sizeof(name), ED.field_tag);
    char *trimmed = Util_Trim(name);
    if (trimmed[0] == '\0') { SetStatus(true, "Type a tag name first"); return; }
    Util_MakeIdFrom(id, sizeof(id), trimmed);
    if (!Tag_Create(&ED.project, id, trimmed)) { SetStatus(true, "New tag: %s", Error_Get()); return; }
    ED.field_tag[0] = '\0';
    GUI_CTX.temp->control_focus_ptr = NULL;
    AfterEdit();
    Block *block = ED.inspector == EInspector_Block ? SelectedBlock() : NULL;
    Media *media = block == NULL ? SelectedMedia() : NULL;
    bool applied = block != NULL ? Block_SetTag(&ED.project, block->id, id, true) : media != NULL && Media_SetTag(&ED.project, media->id, id, true);
    if (applied) SetStatus(false, "Created tag '%s' and applied it to %s", trimmed, block != NULL ? block->id : media->id);
    else SetStatus(false, "Created tag '%s'", trimmed);
}

// A new album; in the editor the selected media goes in, in the minimal player it opens.
static void ActionCreateAlbum(void)
{
    char name[NAME_LEN], id[ID_LEN];
    Util_CopyString(name, sizeof(name), ED.field_album);
    char *trimmed = Util_Trim(name);
    if (trimmed[0] == '\0') { SetStatus(true, "Type an album name first"); return; }
    Util_MakeIdFrom(id, sizeof(id), trimmed);
    if (!Album_Create(&ED.project, id, trimmed)) { SetStatus(true, "New album: %s", Error_Get()); return; }
    ED.field_album[0] = '\0';
    GUI_CTX.temp->control_focus_ptr = NULL;
    AfterEdit();
    char item[ALBUM_ITEM_LEN];
    Block *block = ED.inspector == EInspector_Block ? SelectedBlock() : NULL;
    Media *media = block == NULL ? SelectedMedia() : NULL;
    if (block != NULL) snprintf(item, sizeof(item), "%s%s", ALBUM_BLOCK_PREFIX, block->id);
    else Util_CopyString(item, sizeof(item), media != NULL ? media->id : "");
    if (!ED.ws.minimal && item[0] && Album_Add(&ED.project, id, item)) SetStatus(false, "Created album '%s' with %s", trimmed, item);
    else SetStatus(false, "Created album '%s'", trimmed);
    if (ED.ws.minimal) {
        Util_CopyString(ED.music_album, sizeof(ED.music_album), id);
        Util_CopyString(ED.music_target, sizeof(ED.music_target), id);
    }
}

static bool InspectedItem(char *out_item, size_t size, Block **out_block, Media **out_media);

static void ActionToggleAlbum(void)
{
    char item[ALBUM_ITEM_LEN];
    Block *block;
    Media *media;
    Album *album = Album_Find(&ED.project, ED.action_arg);
    if (album == NULL || !InspectedItem(item, sizeof(item), &block, &media)) return;
    int at = -1;
    for (int i = 0; i < album->item_count && at < 0; i++) if (strcmp(album->items[i], item) == 0) at = i;
    bool ok = at >= 0 ? Album_RemoveItem(&ED.project, album->id, at) : Album_Add(&ED.project, album->id, item);
    if (!ok) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    SetStatus(false, at >= 0 ? "Took %s out of album '%s'" : "Added %s to album '%s'", item, album->name);
}

// Tags and albums act on what the inspector shows: the selected block on the Block tab,
// otherwise the selected media. `out_item` is the album item ("block:<id>" or the media id).
static bool InspectedItem(char *out_item, size_t size, Block **out_block, Media **out_media)
{
    *out_block = ED.inspector == EInspector_Block ? SelectedBlock() : NULL;
    *out_media = *out_block == NULL ? SelectedMedia() : NULL;
    if (*out_block != NULL) snprintf(out_item, size, "%s%s", ALBUM_BLOCK_PREFIX, (*out_block)->id);
    else if (*out_media != NULL) Util_CopyString(out_item, size, (*out_media)->id);
    else { SetStatus(true, "Select a media or a block first"); return false; }
    return true;
}

static void ActionToggleTag(void)
{
    char item[ALBUM_ITEM_LEN];
    Block *block;
    Media *media;
    if (!InspectedItem(item, sizeof(item), &block, &media)) return;
    bool applied = block != NULL ? !Block_HasTag(block, ED.action_arg) : !Media_HasTag(media, ED.action_arg);
    bool ok = block != NULL ? Block_SetTag(&ED.project, block->id, ED.action_arg, applied) : Media_SetTag(&ED.project, media->id, ED.action_arg, applied);
    if (!ok) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    SetStatus(false, applied ? "Tagged %s with '%s'" : "Removed tag '%s' from %s", applied ? item : ED.action_arg, applied ? ED.action_arg : item);
}

static void ActionAppendBlock(void)
{
    Timeline *timeline = CurrentTimeline();
    Block *block = SelectedBlock();
    if (timeline == NULL || block == NULL) { SetStatus(true, "Select a block in the Blocks list first"); return; }
    if (!Timeline_Append(&ED.project, timeline, block->id)) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    SetStatus(false, "Added '%s' to the compositor %s", block->id, timeline->id);
}

static void ActionDeleteBlock(void)
{
    Block *block = SelectedBlock();
    if (block == NULL) { SetStatus(true, "Select a block first"); return; }
    char id[ID_LEN];
    Util_CopyString(id, sizeof(id), block->id);
    if (!Block_Delete(&ED.project, id, false)) { SetStatus(true, "%s", Error_Get()); return; }
    ED.selected_block[0] = '\0';
    AfterEdit();
    SetStatus(false, "Deleted block '%s'", id);
}

static void ActionDuplicateBlock(void)
{
    Block *block = SelectedBlock();
    if (block == NULL) { SetStatus(true, "Select a block first"); return; }
    char base[ID_LEN], id[ID_LEN];
    snprintf(base, sizeof(base), "%.54s_copy", block->id);
    if (!Block_UniqueId(&ED.project, base, id, sizeof(id)) || !Block_Duplicate(&ED.project, block->id, id)) {
        SetStatus(true, "%s", Error_Get());
        return;
    }
    AfterEdit();
    Util_CopyString(ED.selected_block, sizeof(ED.selected_block), id);
    SetStatus(false, "Duplicated block as '%s'", id);
}

// > AUDACITY IMPORT
// An .aup3 dropped or typed in Import media runs tools/import_aup3.py (beside bin/) in the
// background; it writes the project through this same program's CLI, and the editor picks the
// changes up when it is done.
static struct {
    bool            running;
    pthread_t       thread;
    char            session[PATH_LEN];
    char            project[PATH_LEN];      // Copied at the start: the thread never reads ED
    bool            copy;
    char            timeline[ID_LEN];
    char            log_path[PATH_LEN];
    volatile bool   finished;
    volatile int    status;
} AUP3;

static void *Aup3ThreadMain(void *data)
{
    (void)data;
    char exe[PATH_LEN] = "", bin_dir[PATH_LEN], script[PATH_LEN + 32];
    ssize_t length = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (length > 0) exe[length] = '\0';
    Util_DirName(bin_dir, sizeof(bin_dir), exe);
    snprintf(script, sizeof(script), "%s/../tools/import_aup3.py", bin_dir);
    int status = 127;
    if (length > 0 && Util_FileExists(script)) {
        const char *argv[] = { "python3", "-I", script, AUP3.session, AUP3.project, "--timeline", AUP3.timeline,
                               "--video", exe, AUP3.copy ? "--copy" : NULL, NULL };
        Ffmpeg_Process process;
        if (Ffmpeg_Spawn(&process, argv, false, AUP3.log_path)) status = Ffmpeg_Wait(&process);
    }
    AUP3.status   = status;
    AUP3.finished = true;
    return NULL;
}

static void StartAudacityImport(const char *path)
{
    if (AUP3.running) { SetStatus(true, "An Audacity import is already running"); return; }
    if (!Util_AbsolutePath(AUP3.session, sizeof(AUP3.session), path)) { SetStatus(true, "Import: %s", Error_Get()); return; }
    // Timeline id from the session's name, made valid and new (name, name_2, ...).
    char stem[ID_LEN];
    Util_StemName(stem, sizeof(stem), AUP3.session);
    for (char *c = stem; *c; c++) {
        bool ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-' || *c == '.';
        if (!ok) *c = '_';
    }
    if (!Util_IsValidId(stem)) Util_CopyString(stem, sizeof(stem), "session");
    Util_CopyString(AUP3.timeline, sizeof(AUP3.timeline), stem);
    for (int n = 2; Timeline_Find(&ED.project, AUP3.timeline) != NULL; n++) snprintf(AUP3.timeline, sizeof(AUP3.timeline), "%.50s_%d", stem, n);
    char cache[PATH_LEN];
    Project_Path(&ED.project, "cache", cache, sizeof(cache));
    Util_MakeDirs(cache);
    Project_Path(&ED.project, "cache/import-aup3.log", AUP3.log_path, sizeof(AUP3.log_path));
    Util_CopyString(AUP3.project, sizeof(AUP3.project), ED.project.root);
    AUP3.copy     = ED.ws.import_copy;
    AUP3.finished = false;
    AUP3.running  = pthread_create(&AUP3.thread, NULL, Aup3ThreadMain, NULL) == 0;
    if (AUP3.running) SetStatus(false, "Importing Audacity session %s (%s) ... this can take a minute or two",
                                Util_BaseName(AUP3.session), ED.ws.import_copy ? "copying its audio files into media/" : "referencing its audio files in place");
    else SetStatus(true, "Could not start the Audacity import");
}

static void PollAudacityImport(void)
{
    if (!AUP3.running || !AUP3.finished) return;
    pthread_join(AUP3.thread, NULL);
    AUP3.running = false;
    // The importer wrote the files: read them all (a reload during the import saw only a part).
    if (!Project_Reload(&ED.project)) SetStatus(true, "Reload failed: %s", Error_Get());
    AfterEdit();
    if (AUP3.status == 0 && Timeline_Find(&ED.project, AUP3.timeline) != NULL) {
        Util_CopyString(ED.action_arg, sizeof(ED.action_arg), AUP3.timeline);
        ED.action = EAction_SwitchTimeline;
        SetStatus(false, "Imported %s as compositor '%s' (report: imported/.../import-report.txt)", Util_BaseName(AUP3.session), AUP3.timeline);
    } else if (AUP3.status == 127) {
        SetStatus(true, "Audacity import needs python3 and tools/import_aup3.py beside the program (see %s)", AUP3.log_path);
    } else {
        SetStatus(true, "Audacity import failed (see %s)", AUP3.log_path);
    }
}
// < AUDACITY IMPORT

static void ImportPath(const char *path)
{
    size_t length = strlen(path);
    if (length > 5 && strcasecmp(path + length - 5, ".aup3") == 0) { StartAudacityImport(path); return; }
    Media *media = NULL;
    if (!Media_Import(&ED.project, path, NULL, ED.ws.import_copy, &media)) { SetStatus(true, "Import: %s", Error_Get()); return; }
    char id[ID_LEN];
    Util_CopyString(id, sizeof(id), media->id);
    AfterEdit();
    Util_CopyString(ED.selected_media, sizeof(ED.selected_media), id);
    ED.inspector = EInspector_Media;
    LoadIntoActivePlayer(ESource_Media, id);
    SetStatus(false, ED.ws.import_copy ? "Imported '%s' (copied into media/)" : "Imported '%s' (referenced in place)", id);
}

static void StartExport(const char *output)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL || ED.exporting) return;
    Ffmpeg_FreeExport(&ED.export_job);
    ED.export_job = (Ffmpeg_Export){ 0 };
    ED.export_job.settings = timeline->export;
    if (!Timeline_PrepareExport(&ED.project, timeline, &ED.export_job)) {
        SetStatus(true, "Export: %s", Error_Get());
        Ffmpeg_FreeExport(&ED.export_job);
        return;
    }
    if (!Util_AbsolutePath(ED.export_job.output_path, sizeof(ED.export_job.output_path), output)) return;
    char dir[PATH_LEN], cache[PATH_LEN];
    Util_DirName(dir, sizeof(dir), ED.export_job.output_path);
    Project_Path(&ED.project, "cache", cache, sizeof(cache));
    Util_MakeDirs(dir);
    Util_MakeDirs(cache);
    Project_Path(&ED.project, "cache/export.log", ED.export_job.log_path, sizeof(ED.export_job.log_path));
    if (ED.export_job.layer_count == 0) {
        for (int i = 0; i < ED.export_job.segment_count; i++) {
            ED.export_job.total_ms += ED.export_job.segments[i].end_ms - ED.export_job.segments[i].start_ms;
        }
    }
    if (!Ffmpeg_StartExportThread(&ED.export_job)) { SetStatus(true, "Export: %s", Error_Get()); return; }
    ED.exporting = true;
    SetStatus(false, "Exporting %s ...", ED.export_job.output_path);
}

static void PollExport(void)
{
    if (!ED.exporting) return;
    int state = ED.export_job.state;
    if (state == EFfmpeg_Export_Running) return;
    Ffmpeg_JoinExportThread(&ED.export_job);
    ED.exporting = false;
    if (state == EFfmpeg_Export_Done) SetStatus(false, "Exported %s", ED.export_job.output_path);
    else                              SetStatus(true, "Export: %s", ED.export_job.error);
}

static void ValidateProject(void)
{
    Project_Issues issues;
    int count = Project_Validate(&ED.project, &issues);
    if (count == 0) SetStatus(false, "Validate: no problems (%d media, %d blocks, %d compositors)", ED.project.media_count, ED.project.block_count, ED.project.timeline_count);
    else            SetStatus(true, "Validate: %d problem(s). First: %s", count, issues.items[0]);
    for (int i = 0; i < issues.count; i++) fprintf(stderr, "validate: %s\n", issues.items[i]);
    Project_FreeIssues(&issues);
}

static float TimeToX(Rectangle area, int64_t ms);
static void ZoomToClip(void);
static void RequestQuit(void);

static void ZoomAround(float factor, float anchor_x, Rectangle area)
{
    double anchor_ms = ED.scroll_ms + (anchor_x - area.x) / ED.px_per_ms;
    ED.px_per_ms    = ClampFloat(ED.px_per_ms * factor, EDITOR_MIN_PX_PER_MS, EDITOR_MAX_PX_PER_MS);
    ED.scroll_ms    = anchor_ms - (anchor_x - area.x) / ED.px_per_ms;
    if (ED.scroll_ms < 0) ED.scroll_ms = 0;
}

static void RunAction(EAction action, Rectangle timeline_area)
{
    Timeline *timeline = CurrentTimeline();
    switch (action) {
    case EAction_None:              break;
    case EAction_Reload:            ReloadProject(false); break;
    case EAction_Validate:          if (ED.has_project) ValidateProject(); break;
    case EAction_OpenProject:       OpenPrompt(EPrompt_OpenProject, "Open or create project directory:", ED.has_project ? ED.project.root : GetWorkingDirectory()); break;
    case EAction_Quit:              RequestQuit(); break;
    case EAction_Split:             ActionSplit(); break;
    case EAction_RemoveEntry:       ActionRemoveEntry(); break;
    case EAction_AddTrack:
        if (timeline == NULL) break;
        if (Timeline_AddTrack(&ED.project, timeline, NULL, NULL)) { AfterEdit(); SetStatus(false, "Added track '%s' on top of '%s'", timeline->tracks[0].id, timeline->id); }
        else SetStatus(true, "%s", Error_Get());
        break;
    case EAction_PlaceOnTrack: {
        Block *block = SelectedBlock();
        if (timeline == NULL || block == NULL) { SetStatus(true, "Select a block first (library or compositor)"); break; }
        char block_id[ID_LEN];
        Util_CopyString(block_id, sizeof(block_id), block->id);
        int index = Timeline_AddClip(&ED.project, timeline, ED.action_arg, block_id, ED.playhead_ms);
        if (index < 0) { SetStatus(true, "%s", Error_Get()); break; }
        AfterEdit();
        Util_CopyString(ED.clip_track, sizeof(ED.clip_track), ED.action_arg);
        ED.clip_index = index;
        SetStatus(false, "Placed '%s' on track '%s' at the playhead", block_id, ED.action_arg);
        break;
    }
    case EAction_DuplicateEntry:    ActionDuplicateEntry(); break;
    case EAction_AddBlock:          ActionAddBlock(); break;
    case EAction_ChangePasskey:     OpenPrompt(EPrompt_PasskeyOld, "Current passkey:", ""); break;
    case EAction_CreateTag:         ActionCreateTag(); break;
    case EAction_ToggleTag:         ActionToggleTag(); break;
    case EAction_CreateAlbum:       ActionCreateAlbum(); break;
    case EAction_ToggleAlbum:       ActionToggleAlbum(); break;
    case EAction_ToggleMinimal:
        ED.ws.minimal = !ED.ws.minimal;
        // The editor's players stop while the music player is in front, and the reverse.
        for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
            if (ED.wins[i].used && ED.wins[i].player != NULL) Player_Pause(ED.wins[i].player);
        }
        if (!ED.ws.minimal && ED.music != NULL) Player_Pause(ED.music);
        MarkWorkspaceDirty();
        SetStatus(false, ED.ws.minimal ? "Minimal audio player (the Editor tab goes back)" : "Editor windows");
        break;
    case EAction_DeleteTag:         OpenPrompt(EPrompt_DeleteTag, "Delete tag (id; it must not be applied to any video):", ""); break;
    case EAction_AppendBlock:       ActionAppendBlock(); break;
    case EAction_DeleteBlock:       ActionDeleteBlock(); break;
    case EAction_DuplicateBlock:    ActionDuplicateBlock(); break;
    case EAction_Import:
        OpenPrompt(EPrompt_Import, ED.ws.import_copy ? "Import media file or Audacity .aup3 (COPIED into media/; or drop files on the window):"
                                                     : "Import media file or Audacity .aup3 (referenced in place; or drop files on the window):", "");
        break;
    case EAction_Relink: {
        Media *media = SelectedMedia();
        if (media == NULL) { SetStatus(true, "Select a media first"); break; }
        Util_CopyString(ED.prompt_target, sizeof(ED.prompt_target), media->id);
        OpenPrompt(EPrompt_Relink, TextFormat("Relink '%s' to file:", media->id), media->path);
        break;
    }
    case EAction_RefreshMedia: {
        Media *media = SelectedMedia();
        if (media == NULL) { SetStatus(true, "Select a media first"); break; }
        if (Media_Refresh(&ED.project, media->id)) { AfterEdit(); SetStatus(false, "Refreshed metadata"); }
        else SetStatus(true, "%s", Error_Get());
        break;
    }
    case EAction_ReplaceMedia:
    case EAction_RenameMedia:
    case EAction_MoveMedia: {
        Media *media = SelectedMedia();
        if (media == NULL) { SetStatus(true, "Select a media first"); break; }
        Util_CopyString(ED.prompt_target, sizeof(ED.prompt_target), media->id);
        if (action == EAction_ReplaceMedia) OpenPrompt(EPrompt_ReplaceMedia, TextFormat("Replace the file of '%s' (blocks keep their times) with:", media->id), media->path);
        if (action == EAction_RenameMedia)  OpenPrompt(EPrompt_RenameMedia, TextFormat("New id for '%s' (blocks and players follow):", media->id), media->id);
        if (action == EAction_MoveMedia)    OpenPrompt(EPrompt_MoveMedia, TextFormat("Move/rename the file of '%s' to (path or folder):", media->id), media->path);
        break;
    }
    case EAction_ScanProject: {
        Media_ScanResult result;
        if (!Media_Scan(&ED.project, NULL, &result)) { SetStatus(true, "Import folder: %s", Error_Get()); break; }
        AfterEdit();
        SetStatus(result.failed > 0, "Project folder: %d imported, %d already in the library, %d unreadable", result.imported, result.known, result.failed);
        break;
    }
    case EAction_LibraryMoves: CheckMoves(true); break;
    case EAction_FindMissing: {
        int still = 0;
        int found = Media_FindMissing(&ED.project, &still);
        AfterEdit();
        SetStatus(still > 0, "Find missing: %d relinked, %d still missing", found, still);
        break;
    }
    case EAction_RefreshAllMedia: {
        int refreshed = 0, failed = 0;
        for (int i = 0; i < ED.project.media_count; i++) {
            char id[ID_LEN];
            Util_CopyString(id, sizeof(id), ED.project.media[i].id);
            if (Media_Refresh(&ED.project, id)) refreshed++; else failed++;
        }
        AfterEdit();
        SetStatus(failed > 0, "Reimported %d media (%d failed: missing or unreadable)", refreshed, failed);
        break;
    }
    case EAction_SelectMedia:
        Util_CopyString(ED.selected_media, sizeof(ED.selected_media), ED.action_arg);
        ED.inspector = EInspector_Media;
        break;
    case EAction_ReplaceBlock: {
        Block *block = SelectedBlock();
        if (block == NULL) { SetStatus(true, "Select a block first"); break; }
        Util_CopyString(ED.prompt_target, sizeof(ED.prompt_target), block->id);
        OpenPrompt(EPrompt_ReplaceBlock, TextFormat("Use which block instead of '%s' in every compositor (block id):", block->id), "");
        break;
    }
    case EAction_NewTimeline:       OpenPrompt(EPrompt_NewTimeline, "New compositor id:", ""); break;
    case EAction_SwitchTimeline: {
        Util_CopyString(ED.timeline_id, sizeof(ED.timeline_id), ED.action_arg);
        ED.selected_entry = -1;
        ED.fit_pending    = true;
        ED.playhead_ms    = 0;
        ED.loaded_timeline[0] = '\0';
        Editor_Win *player = TimelineWindowPlayer(true);
        if (player != NULL) PlayerWin_SetSource(player, ESource_Timeline, ED.timeline_id, 0);
        Editor_Win *timeline_win = Win_OfType(EWs_Timeline);
        if (timeline_win != NULL) UpdateTitle(timeline_win);
        MarkWorkspaceDirty();
        break;
    }
    case EAction_Export:
        if (timeline == NULL) break;
        if (ED.exporting) { SetStatus(true, "An export is already running"); break; }
        {
            char output[PATH_LEN];
            Timeline_DefaultExportPath(&ED.project, timeline, output, sizeof(output));
            OpenPrompt(EPrompt_Export, TextFormat("Export '%s' to:", timeline->id), output);
        }
        break;
    case EAction_CancelExport:      if (ED.exporting) ED.export_job.cancel = true; break;
    case EAction_ZoomIn:
    case EAction_ZoomOut: {
        // Around the playhead when it is in view, else around the centre.
        float anchor = TimeToX(timeline_area, ED.playhead_ms);
        if (anchor < timeline_area.x || anchor > timeline_area.x + timeline_area.width) anchor = timeline_area.x + timeline_area.width / 2;
        ZoomAround(action == EAction_ZoomIn ? 1.5f : 1.0f / 1.5f, anchor, timeline_area);
        break;
    }
    case EAction_ZoomFit:           ED.fit_pending = true; break;
    case EAction_ZoomClip:          ZoomToClip(); break;
    case EAction_ToggleSnap:
        ED.ws.snap = !ED.ws.snap;
        MarkWorkspaceDirty();
        SetStatus(false, ED.ws.snap ? "Snap on: edges, playhead, A/B and the grid attract (hold Alt to drag freely)" : "Snap off: positions are exact to the mouse");
        break;
    case EAction_CycleGrid:
        ED.ws.grid = (EWs_Grid)((ED.ws.grid + 1) % EWs_Grid_Count);
        MarkWorkspaceDirty();
        SetStatus(false, "Grid: %s", Ws_GridName(ED.ws.grid));
        break;
    case EAction_ToggleRuler:
        ED.ws.ruler_frames = !ED.ws.ruler_frames;
        MarkWorkspaceDirty();
        SetStatus(false, ED.ws.ruler_frames ? "Ruler in frames of the export fps (positions round to whole frames)" : "Ruler in time");
        break;
    case EAction_NewPlayer: {
        Editor_Win *win = AddWindow(EWs_Player, NewPlayerRect());
        if (win == NULL) break;
        SetActivePlayer(win->id);
        if (ED.selected_block[0])      PlayerWin_SetSource(win, ESource_Block, ED.selected_block, 0);
        else if (ED.selected_media[0]) PlayerWin_SetSource(win, ESource_Media, ED.selected_media, 0);
        else if (timeline != NULL)     PlayerWin_SetSource(win, ESource_Timeline, timeline->id, 0);
        SetStatus(false, "Opened %s", win->id);
        break;
    }
    case EAction_DuplicatePlayer: {
        Editor_Win *win = Win_Find(ED.action_arg);
        if (win == NULL) win = ActivePlayer();
        if (win == NULL) { SetStatus(true, "No player to duplicate"); break; }
        DuplicatePlayer(win);
        break;
    }
    case EAction_ToggleWindow: {
        EWs_Type type;
        if (!Ws_ParseType(ED.action_arg, &type)) break;
        Editor_Win *win = Win_OfType(type);
        if (win != NULL) {
            Workspace_Remove(&ED.ws, win->id);
            ReleaseEditorWin(win);
            MarkWorkspaceDirty();
            break;
        }
        View_Rect rect = type == EWs_Timeline ? (View_Rect){ 0, 0.62f, 1, 0.38f } :
                         type == EWs_Library  ? (View_Rect){ 0, 0, 0.2f, 0.62f } :
                         type == EWs_Panel    ? (View_Rect){ 0.6f, 0.05f, 0.35f, 0.6f } :
                         type == EWs_Manager  ? (View_Rect){ 0.55f, 0.05f, 0.4f, 0.75f } : (View_Rect){ 0.75f, 0, 0.25f, 0.62f };
        AddWindow(type, rect);
        break;
    }
    case EAction_RaiseWindow: {
        Editor_Win *win = Win_Find(ED.action_arg);
        if (win != NULL) Win_SetZ(win, 0);
        break;
    }
    case EAction_SavePreset:
        // Overwrites the current preset; with none yet it asks for a name like Save as.
        if (ED.ws.preset[0] != '\0' && Workspace_PresetExists(&ED.project, ED.ws.preset)) {
            SavePresetNamed(ED.ws.preset);
            break;
        }
        // fallthrough
    case EAction_SavePresetAs: {
        char suggested[ID_LEN];
        Workspace_NextPresetName(&ED.project, suggested, sizeof(suggested));
        OpenPrompt(EPrompt_SavePreset, "Save the workspace as preset (any name; empty = default):", suggested);
        break;
    }
    case EAction_RenamePreset:
        Util_CopyString(ED.prompt_target, sizeof(ED.prompt_target), ED.action_arg);
        OpenPrompt(EPrompt_RenamePreset, TextFormat("Rename preset '%s' to (any name):", ED.action_arg), ED.action_arg);
        break;
    case EAction_DeletePreset:
        ED.confirm_preset[0] = '\0';
        if (Workspace_DeletePreset(&ED.project, ED.action_arg)) {
            if (strcmp(ED.ws.preset, ED.action_arg) == 0) ED.ws.preset[0] = '\0';
            SaveWorkspace();
            SetStatus(false, "Deleted preset '%s'", ED.action_arg);
        } else {
            SetStatus(true, "Preset: %s", Error_Get());
        }
        break;
    case EAction_LoadPreset:
        SaveWorkspace();
        {
            Workspace preset;
            if (!Workspace_LoadPreset(&ED.project, ED.action_arg, &preset)) { SetStatus(true, "Preset: %s", Error_Get()); break; }
            Util_CopyString(preset.preset, sizeof(preset.preset), ED.action_arg);
            bool saved = Workspace_Save(&preset, ED.ws_dir);
            Workspace_Free(&preset);
            if (!saved) { SetStatus(true, "Preset: %s", Error_Get()); break; }
            LoadWorkspace();
            SetStatus(false, "Loaded preset '%s'", ED.action_arg);
        }
        break;
    case EAction_ReloadWorkspace:   LoadWorkspace(); SetStatus(false, "Reloaded the workspace from disk"); break;
    case EAction_ToggleDesktop:     ToggleDesktopMode(); break;
    case EAction_FillSlots:         FillSlots(ED.action_arg); break;
    case EAction_ToggleMonitor: {
        int index = Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, ED.action_arg);
        if (index < 0) break;
        if (strcmp(ED.action_arg, ED.monitor_id) == 0) { SetStatus(true, "The monitor with the control bar stays enabled"); break; }
        ED.ws.monitors[index].enabled = !ED.ws.monitors[index].enabled;
        if (ED.ws.desktop_mode) SpanDesktop();
        MarkWorkspaceDirty();
        break;
    }
    case EAction_CycleLayout: {
        int index = Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, ED.action_arg);
        if (index < 0 || ED.ws.layout_count == 0) break;
        Layout_Monitor *monitor = &ED.ws.monitors[index];
        int current = 0;
        for (int i = 0; i < ED.ws.layout_count; i++) {
            if (strcmp(ED.ws.layouts[i].id, monitor->layout) == 0) current = i;
        }
        const Layout *next = &ED.ws.layouts[(current + 1) % ED.ws.layout_count];
        Util_CopyString(monitor->layout, sizeof(monitor->layout), next->id);
        ApplyAllShapes();       // Windows docked in slots the new layout lacks float at their place
        SetStatus(false, "%s layout: %s (%d slots). Drag a window onto a slot centre to dock it.", monitor->id, next->name, next->slot_count);
        MarkWorkspaceDirty();
        break;
    }
    }
}

// A media ID change: blocks (engine), open players and every workspace/preset file follow.
static void RenameMedia(const char *id, const char *new_id)
{
    char old_id[ID_LEN];
    Util_CopyString(old_id, sizeof(old_id), id);
    if (!Media_Rename(&ED.project, old_id, new_id)) { SetStatus(true, "Rename: %s", Error_Get()); return; }
    for (int i = 0; i < ED.ws.window_count; i++) {
        Ws_Player *p = &ED.ws.windows[i].player;
        if (ED.ws.windows[i].type == EWs_Player && p->source_type == ESource_Media && strcmp(p->source, old_id) == 0) {
            Util_CopyString(p->source, sizeof(p->source), new_id);
            Editor_Win *win = Win_Find(ED.ws.windows[i].id);
            if (win != NULL) UpdateTitle(win);
        }
    }
    if (strcmp(ED.selected_media, old_id) == 0) Util_CopyString(ED.selected_media, sizeof(ED.selected_media), new_id);
    SaveWorkspace();
    Workspace_RenameSource(&ED.project, ESource_Media, old_id, new_id);     // Presets
    ED.ws_signature = Workspace_Signature(ED.ws_dir);
    AfterEdit();
    SetStatus(false, "Renamed media '%s' to '%s'", old_id, new_id);
}

static void SubmitPrompt(void)
{
    EPrompt prompt = ED.prompt;
    ED.prompt = EPrompt_None;
    GUI_CTX.temp->control_focus_ptr = NULL;
    char text[PATH_LEN];
    Util_CopyString(text, sizeof(text), ED.prompt_text);
    memset(ED.prompt_text, 0, sizeof(ED.prompt_text));

    // Passkeys are taken as typed (not trimmed) and never kept in the prompt buffer.
    if (prompt == EPrompt_Passkey) {
        if (Project_CheckPasskey(ED.pending_root, text)) OpenUnlockedProject(ED.pending_root);
        else {
            SetStatus(true, "Wrong passkey: the project was not opened");
            OpenPrompt(EPrompt_Passkey, TextFormat("Wrong passkey. Passkey for %s:", Util_BaseName(ED.pending_root)), "");
        }
        memset(text, 0, sizeof(text));
        return;
    }
    if (prompt == EPrompt_PasskeyOld) {
        if (Project_CheckPasskey(ED.project.root, text)) {
            Util_CopyString(ED.old_passkey, sizeof(ED.old_passkey), text);
            OpenPrompt(EPrompt_PasskeyNew, "New passkey:", "");
        } else {
            SetStatus(true, "Change passkey: the current passkey is wrong");
        }
        memset(text, 0, sizeof(text));
        return;
    }
    if (prompt == EPrompt_PasskeyNew) {
        if (Project_SetPasskey(ED.project.root, ED.old_passkey, text)) SetStatus(false, "Passkey changed");
        else SetStatus(true, "Change passkey: %s", Error_Get());
        memset(ED.old_passkey, 0, sizeof(ED.old_passkey));
        memset(text, 0, sizeof(text));
        return;
    }

    char *value = Util_Trim(text);
    if (value[0] == '\0' && prompt != EPrompt_SavePreset) return;

    switch (prompt) {
    case EPrompt_OpenProject: OpenProject(value); break;
    case EPrompt_Import:      ImportPath(value); break;
    case EPrompt_Relink:
        if (Media_Relink(&ED.project, ED.prompt_target, value)) { AfterEdit(); SetStatus(false, "Relinked '%s'", ED.prompt_target); }
        else SetStatus(true, "Relink: %s", Error_Get());
        break;
    case EPrompt_ReplaceMedia:
        if (Media_Replace(&ED.project, ED.prompt_target, value, false)) { AfterEdit(); SetStatus(false, "'%s' now uses %s", ED.prompt_target, Util_BaseName(value)); }
        else SetStatus(true, "Replace: %s", Error_Get());
        break;
    case EPrompt_RenameMedia: RenameMedia(ED.prompt_target, value); break;
    case EPrompt_MoveMedia:
        if (Media_Move(&ED.project, ED.prompt_target, value)) { AfterEdit(); SetStatus(false, "Moved the file of '%s'", ED.prompt_target); }
        else SetStatus(true, "Move: %s", Error_Get());
        break;
    case EPrompt_ReplaceBlock: {
        int changed = Timeline_ReplaceBlock(&ED.project, ED.prompt_target, value);
        if (changed < 0) SetStatus(true, "Replace block: %s", Error_Get());
        else { AfterEdit(); SetStatus(false, "Replaced '%s' by '%s' in %d clip(s)", ED.prompt_target, value, changed); }
        break;
    }
    case EPrompt_NewTimeline:
        if (Timeline_Create(&ED.project, value, value)) {
            AfterEdit();
            Util_CopyString(ED.action_arg, sizeof(ED.action_arg), value);
            RunAction(EAction_SwitchTimeline, (Rectangle){ 0 });
            SetStatus(false, "Created compositor '%s'", value);
        } else {
            SetStatus(true, "%s", Error_Get());
        }
        break;
    case EPrompt_Export: StartExport(value); break;
    case EPrompt_RenamePreset: {
        char name[ID_LEN];
        Workspace_PresetNameFrom(&ED.project, value, name, sizeof(name));
        if (Workspace_RenamePreset(&ED.project, ED.prompt_target, name)) {
            if (strcmp(ED.ws.preset, ED.prompt_target) == 0) Util_CopyString(ED.ws.preset, sizeof(ED.ws.preset), name);
            SaveWorkspace();
            SetStatus(false, "Renamed preset '%s' to '%s'", ED.prompt_target, name);
        } else {
            SetStatus(true, "Preset: %s", Error_Get());
        }
        break;
    }
    case EPrompt_SavePreset: {
        // Any text is accepted: it becomes a valid preset name, and an empty one a default name.
        char name[ID_LEN];
        Workspace_PresetNameFrom(&ED.project, value, name, sizeof(name));
        SavePresetNamed(name);
        break;
    }
    case EPrompt_DeleteTag:
        if (Tag_Delete(&ED.project, value, false)) { AfterEdit(); SetStatus(false, "Deleted tag '%s'", value); }
        else SetStatus(true, "Delete tag: %s", Error_Get());
        break;
    case EPrompt_Passkey:
    case EPrompt_PasskeyOld:
    case EPrompt_PasskeyNew:
    case EPrompt_None:   break;
    }
}
// < ACTIONS

// > MENUS
static void MenuItem(int row, const char *label, EAction action)
{
    GUI_Opt opt = (GUI_Opt){ .colors = GUI_OverlayColors(), .font = EDITOR_FONT };
    if (GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row), opt), label, NULL)) ED.action = action;
}

static void Menu_File(void)
{
    GUI_BeginOverlay(true, true);
        MenuItem(1, "Open...", EAction_OpenProject);
        MenuItem(2, "Reload  F5", EAction_Reload);
        MenuItem(3, "Validate", EAction_Validate);
        MenuItem(4, "Change passkey...", EAction_ChangePasskey);
        MenuItem(5, "Quit", EAction_Quit);
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, 5));
}

// Menus follow the workflow: 1 Media (import videos), 2 Blocks (cut A..B from a video in a
// player), 3 Compositor (arrange blocks as clips, then export).
static void Menu_Media(void)
{
    GUI_BeginOverlay(true, true);
        MenuItem(1, "Import media...  Ctrl+I", EAction_Import);
        MenuItem(2, "Import all in the project folder", EAction_ScanProject);
        MenuItem(3, "Find missing files", EAction_FindMissing);
        MenuItem(6, "Library moves (other computers)...", EAction_LibraryMoves);
        MenuItem(4, "Reimport all (refresh info)", EAction_RefreshAllMedia);
        MenuItem(5, "Delete tag...", EAction_DeleteTag);
        // Every media: a click selects it in the inspector (Replace, Rename, Move, Reimport there).
        GUI_Opt opt = (GUI_Opt){ .colors = GUI_OverlayColors(), .font = EDITOR_FONT };
        int row = 6;
        for (int i = 0; i < ED.project.media_count && i < MEDIA_MENU_ITEMS; i++, row++) {
            const Media *media = &ED.project.media[i];
            GUI_Opt item_opt = opt;
            if (media->missing) item_opt.colors = EGUI_ThemeColor_Red;
            else if (strcmp(media->id, ED.selected_media) == 0) item_opt.colors = EGUI_ThemeColor_Green;
            if (GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row), item_opt), TextFormat("%s%s", media->id, media->has_video ? "" : "  (audio)"), NULL)) {
                ED.action = EAction_SelectMedia;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), media->id);
            }
        }
        if (ED.project.media_count > MEDIA_MENU_ITEMS) {
            GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row++), opt), TextFormat("%d more in the library", ED.project.media_count - MEDIA_MENU_ITEMS), NULL);
        }
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, row - 1));
}

static void Menu_Blocks(void)
{
    GUI_BeginOverlay(true, true);
        MenuItem(1, "New block from A..B  B", EAction_AddBlock);
        MenuItem(2, "Add to compositor", EAction_AppendBlock);
        MenuItem(3, "Duplicate block", EAction_DuplicateBlock);
        MenuItem(4, "Delete block", EAction_DeleteBlock);
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, 4));
}

static void Menu_Compositor(void)
{
    GUI_Opt opt = (GUI_Opt){ .colors = GUI_OverlayColors(), .font = EDITOR_FONT };
    GUI_BeginOverlay(true, true);
        MenuItem(1, "Split clip at playhead  S", EAction_Split);
        MenuItem(2, "Duplicate clip  Ctrl+D", EAction_DuplicateEntry);
        MenuItem(3, "Remove clip  Del", EAction_RemoveEntry);
        MenuItem(4, "Zoom to fit", EAction_ZoomFit);
        MenuItem(5, "New compositor...", EAction_NewTimeline);
        int row = 6;
        for (int i = 0; ED.has_project && i < ED.project.timeline_count; i++, row++) {
            Timeline *timeline = &ED.project.timelines[i];
            bool current = strcmp(timeline->id, ED.timeline_id) == 0;
            GUI_Opt item_opt = opt;
            if (current) item_opt.colors = EGUI_ThemeColor_Green;
            if (GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row), item_opt), TextFormat("%s %s", current ? ">" : " ", timeline->id), NULL)) {
                ED.action = EAction_SwitchTimeline;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), timeline->id);
            }
        }
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, row - 1));
}

static void WindowItem(int row, const char *label, EWs_Type type)
{
    GUI_Opt opt = (GUI_Opt){ .colors = GUI_OverlayColors(), .font = EDITOR_FONT };
    if (Win_OfType(type) != NULL) opt.colors = EGUI_ThemeColor_Green;
    if (GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row), opt), label, NULL)) {
        ED.action = EAction_ToggleWindow;
        Util_CopyString(ED.action_arg, sizeof(ED.action_arg), Ws_TypeName(type));
    }
}

static void Menu_Window(void)
{
    GUI_BeginOverlay(true, true);
        MenuItem(1, "New player  Ctrl+N", EAction_NewPlayer);
        MenuItem(2, "Duplicate player", EAction_DuplicatePlayer);
        WindowItem(3, "1 Media + 2 Blocks", EWs_Library);
        WindowItem(4, "Inspector", EWs_Inspector);
        WindowItem(5, "3 Compositor", EWs_Timeline);
        WindowItem(6, "Workspace panel", EWs_Panel);
        MenuItem(7, ED.ws.preset[0] ? TextFormat("Save preset: %s", ED.ws.preset) : "Save preset...", EAction_SavePreset);
        MenuItem(8, "Save preset as...", EAction_SavePresetAs);
        MenuItem(9, "Reload workspace", EAction_ReloadWorkspace);
        MenuItem(10, ED.ws.desktop_mode ? "Leave desktop mode" : "Desktop mode (all monitors)", EAction_ToggleDesktop);
        MenuItem(11, ED.ws.minimal ? "Editor windows" : "Minimal audio player", EAction_ToggleMinimal);
        // Saved presets in name order, to load one; the current one is green.
        int row = 12;
        char **names = NULL;
        int count = Workspace_ListPresets(&ED.project, &names);
        GUI_Opt opt = (GUI_Opt){ .colors = GUI_OverlayColors(), .font = EDITOR_FONT };
        for (int i = 0; i < count && i < WINDOW_MENU_PRESETS; i++, row++) {
            GUI_Opt item_opt = opt;
            if (strcmp(names[i], ED.ws.preset) == 0) item_opt.colors = EGUI_ThemeColor_Green;
            if (GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row), item_opt), TextFormat("Load preset: %s", names[i]), NULL)) {
                ED.action = EAction_LoadPreset;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), names[i]);
            }
        }
        // More presets than fit: the item opens the Workspace panel, which lists them all.
        if (count > WINDOW_MENU_PRESETS) {
            const char *label = TextFormat("%d more in the Workspace panel", count - WINDOW_MENU_PRESETS);
            bool clicked = GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row++), opt), label, NULL);
            if (clicked && Win_OfType(EWs_Panel) == NULL) {
                ED.action = EAction_ToggleWindow;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), Ws_TypeName(EWs_Panel));
            }
        }
        Util_FreeList(names, count);
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, row - 1));
}

// Every open window, front to back: a click brings it to the front.
static void Menu_Windows(void)
{
    GUI_BeginOverlay(true, true);
        GUI_Opt opt = (GUI_Opt){ .colors = GUI_OverlayColors(), .font = EDITOR_FONT };
        int row = 1;
        for (int z = 0; z < GUI_MAX_OPEN_WINS; z++) {
            Editor_Win *win = Win_ByImKairos(GUI_CTX.state->z_index[z]);
            if (win == NULL) continue;
            GUI_Opt item_opt = opt;
            if (z == 0) item_opt.colors = EGUI_ThemeColor_Green;
            GUI_Window *window = GUI_GetWindow(win->win_id);
            const char *minimized = window != NULL && window->minimized ? "  (minimized)" : "";
            if (GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row++), item_opt), TextFormat("%d  %s%s", z + 1, win->title, minimized), NULL)) {
                ED.action = EAction_RaiseWindow;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), win->id);
            }
        }
        GUI_Opt manager_opt = opt;
        if (Win_OfType(EWs_Manager) != NULL) manager_opt.colors = EGUI_ThemeColor_Green;
        if (GUI_Button(GUI_MakeBoxEx(GUI_GridAt(-1, row++), manager_opt), "Reorder and edit windows...", NULL)) {
            Editor_Win *manager = Win_OfType(EWs_Manager);
            if (manager != NULL) {
                ED.action = EAction_RaiseWindow;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), manager->id);
            } else {
                ED.action = EAction_ToggleWindow;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), Ws_TypeName(EWs_Manager));
            }
        }
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, row - 1));
}

static void Menu_Export(void)
{
    GUI_BeginOverlay(true, true);
        MenuItem(1, "Export...  Ctrl+E", EAction_Export);
        MenuItem(2, "Cancel export", EAction_CancelExport);
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, 2));
}

static void DrawMenuBar(Rectangle bar)
{
    static const int file_owner = 0, media_owner = 0, blocks_owner = 0, compositor_owner = 0, export_owner = 0, window_owner = 0, windows_owner = 0;
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(bar, colors.bg_color_2);
    // Seven menus: narrower than 190 px when the bar is small (Steam Deck), leaving room for the tabs and title.
    float strip_width = 2 * 110 * Scale();     // The Editor and Music tabs
    float menu_width = FloatMin(190 * Scale(), (bar.width - strip_width) / 7.6f);
    GUI_GridReset(bar);
    GUI_GridForXY(menu_width, bar.height, 0);
    GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &file_owner, "File", NULL, Menu_File);
    if (ED.has_project) {
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &media_owner, "1 Media", NULL, Menu_Media);
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &blocks_owner, "2 Blocks", NULL, Menu_Blocks);
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &compositor_owner, "3 Compositor", NULL, Menu_Compositor);
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &export_owner, "Export", NULL, Menu_Export);
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &window_owner, "Window", NULL, Menu_Window);
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &windows_owner, "Windows", NULL, Menu_Windows);
    }
    if (ED.has_project) {
        // Two views of the project, as tabs: the editor windows, or the minimal audio player.
        static const GUI_Tab view_list[] = { { "Editor", NULL, NULL }, { "Music", NULL, NULL } };
        static int view = 0;
        static GUI_Tabs view_tabs = { &view, 2, view_list, 0, 0 };
        view = ED.ws.minimal ? 1 : 0;
        Rectangle strip = { bar.x + 7 * menu_width + 8 * Scale(), bar.y, strip_width, bar.height };
        GUI_Opt opt = (GUI_Opt){ .colors = EGUI_ThemeColor_Gray, .font = EDITOR_FONT };
        if (GUI_TabStrip(GUI_MakeBoxEx(strip, opt), &view_tabs)) ED.action = EAction_ToggleMinimal;
        view_tabs.shown = view;

        float menus_end = strip.x + strip.width + 16;
        const char *title = TextFormat("%s  [%s]", ED.project.name, ED.project.root);
        float x = FloatMax(menus_end, bar.x + bar.width - LabelWidth(title, TEXT_NORMAL) - 16 * Scale());
        BeginScissorModeRect((Rectangle){ menus_end, bar.y, bar.width - menus_end, bar.height });
        Label(title, (Vector2){ x, bar.y + 2 * Scale() }, colors.tx_color_0, TEXT_NORMAL);
        EndScissorMode();
    }
}
// < MENUS

// > LIBRARY PANEL
// Two lines telling what to do next, shown while a list or the compositor is empty.
static void ListHint(Rectangle area, const char *first, const char *second)
{
    GUI_ThemeColors colors = Colors();
    Label(first,  (Vector2){ area.x + 8 * Scale(), area.y + 6 * Scale() }, colors.tx_color_1, TEXT_NORMAL);
    Label(second, (Vector2){ area.x + 8 * Scale(), area.y + 6 * Scale() + RowHeight() * 0.7f }, colors.tx_color_1, TEXT_NORMAL);
}

static void DrawListHeader(Rectangle header, const char *title)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(header, colors.bg_color_3);
    Label(title, (Vector2){ header.x + 4 * Scale(), header.y }, colors.tx_color_0, TEXT_NORMAL);
}

static bool ListScroll(Rectangle area, float *scroll, float content_height)
{
    bool hovered = WindowPointer(area);
    if (hovered) *scroll -= GetMouseWheelMove() * RowHeight();
    float max_scroll = content_height - area.height;
    if (*scroll > max_scroll) *scroll = max_scroll;
    if (*scroll < 0) *scroll = 0;
    return hovered;
}

// imKairos controls end the scissor mode themselves, so list items re-apply the clip after each
// control, and the header and buttons are drawn last, on top of any overflow.
// "All" and one button per album: an album shows its media in album order.
static void DrawAlbumFilter(Rectangle row)
{
    if (ED.library_album[0] && Album_Find(&ED.project, ED.library_album) == NULL) ED.library_album[0] = '\0';
    int buttons = ED.project.album_count + 1;
    BeginScissorModeRect(row);
    GUI_DrawState saved = GridBegin(row);
    GUI_GridForXY(FloatMax(row.width / (float)buttons, 110 * Scale()), row.height, 0);
    for (int i = 0; i < buttons; i++) {
        Rectangle cell = GUI_GridNextX();
        const char *id = i == 0 ? "" : ED.project.albums[i - 1].id;
        const char *label = i == 0 ? "All media" : ED.project.albums[i - 1].name;
        bool current = strcmp(ED.library_album, id) == 0;
        if (GUI_Button(GUI_MakeBoxColor(Inset(cell, 1), current ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray), label, NULL)) {
            Util_CopyString(ED.library_album, sizeof(ED.library_album), id);
            ED.media_scroll = 0;
        }
    }
    GridEnd(saved);
    EndScissorMode();
}

// Import / Import folder / Find missing, side by side in their own row; each button keeps a
// one-pixel margin inside its cell so neighbours never touch.
static void DrawMediaButtons(Rectangle row)
{
    GUI_DrawState saved = GridBegin(row);
        GridCols(3, row.height);
        if (GUI_Button(GUI_MakeBox(Inset(GUI_GridNextX(), 1)), "Import media",  NULL)) ED.action = EAction_Import;
        if (GUI_Button(GUI_MakeBox(Inset(GUI_GridNextX(), 1)), "Import folder", NULL)) ED.action = EAction_ScanProject;
        if (GUI_Button(GUI_MakeBox(Inset(GUI_GridNextX(), 1)), "Find missing",  NULL)) ED.action = EAction_FindMissing;
    GridEnd(saved);
}

// A list scrolls on its own grid: GUI_GridNextY() gives the next item, moved by `scroll`.
static GUI_DrawState ListBegin(Rectangle list, float scroll, float item_h)
{
    GUI_DrawState saved = GridBegin(list);
    GUI_CTX.temp->grid.current_scroll = -scroll;
    GUI_GridForXY(0, item_h, 0);
    return saved;
}

// The Play buttons of a list item, at its right, `height` tall and centred: two cells of about
// 150 px (half the item when it is narrow). A click elsewhere on the item only selects it.
static Rectangle ItemPlayCell(Rectangle item, float height)
{
    int columns = (int)FloatMax(4, item.width / (150 * Scale()));
    GUI_DrawState saved = GridBegin(item);
        GridCols(columns, item.height);
        GUI_GridNextXn(columns - 2);
        Rectangle play = GUI_GridNextXn(2);
        GUI_GridReset(play);
        if (play.height > height) GridRow((play.height - height) / 2);    // GridRow(0) takes it all
        play = GridRow(height);
    GridEnd(saved);
    return play;
}

// Header, then the buttons, then the album filter, then the scrolling list.
static void DrawMediaList(Rectangle area)
{
    GUI_GridReset(area);
    Rectangle header  = GridRow(RowHeight() * 0.8f);
    Rectangle buttons = GridRow(RowHeight());
    // Imports from the editor (Import media, dropped files, Audacity sessions) copy or reference.
    bool copy = ED.ws.import_copy;
    GUI_Check(GUI_MakeBox(Inset(GridRow(RowHeight()), 1)), &ED.ws.import_copy,
              "Copy into project: ON (files go to media/)", "Copy into project: OFF (referenced in place)");
    if (copy != ED.ws.import_copy) MarkWorkspaceDirty();
    if (ED.project.album_count > 0) DrawAlbumFilter(GridRow(RowHeight()));
    Rectangle list = GridRest(0);
    Album *album = ED.library_album[0] ? Album_Find(&ED.project, ED.library_album) : NULL;
    int shown = album != NULL ? album->item_count : ED.project.media_count;

    float item_h = RowHeight() * 1.6f;
    ListScroll(list, &ED.media_scroll, item_h * (float)shown);
    GUI_ThemeColors colors = Colors();
    area = list;
    BeginScissorModeRect(area);
    GUI_DrawState saved = ListBegin(list, ED.media_scroll, item_h);
    for (int i = 0; i < shown; i++) {
        Rectangle item = GUI_GridNextY();
        item.height -= 2;
        // An album can hold blocks too: they show as a piece of their media.
        const char *block_id = album != NULL ? Album_ItemBlock(album->items[i]) : NULL;
        Block *block = block_id != NULL ? Block_Find(&ED.project, block_id) : NULL;
        if (block_id != NULL && block == NULL) continue;
        Media *media = block != NULL ? Media_Find(&ED.project, block->media_id) : album != NULL ? Media_Find(&ED.project, album->items[i]) : &ED.project.media[i];
        if (media == NULL) continue;
        if (item.y + item.height < area.y || item.y > area.y + area.height) continue;
        bool selected = block != NULL ? ED.inspector == EInspector_Block && strcmp(block->id, ED.selected_block) == 0
                                      : strcmp(media->id, ED.selected_media) == 0;
        GUI_Box box = GUI_MakeBoxColor(item, selected ? EGUI_ThemeColor_Green : (media->missing ? EGUI_ThemeColor_Red : EGUI_ThemeColor_Gray));
        float thumb_w = item_h * 16.0f / 9.0f;
        Rectangle play = ItemPlayCell(item, RowHeight() * 0.9f);
        bool inside = CheckCollisionPointRec(GetMousePosition(), area);
        bool on_play = CheckCollisionPointRec(GetMousePosition(), play);
        if (GUI_Button(box, "", NULL) && inside && !on_play) {
            Util_CopyString(ED.selected_media, sizeof(ED.selected_media), media->id);
            if (block != NULL) Util_CopyString(ED.selected_block, sizeof(ED.selected_block), block->id);
            ED.inspector = block != NULL ? EInspector_Block : EInspector_Media;
        }
        BeginScissorModeRect(area);
        PlayButtons(Inset(play, 1), block != NULL ? ESource_Block : ESource_Media, block != NULL ? block->id : media->id, false, inside);
        BeginScissorModeRect(area);
        Rectangle thumb = { item.x + 3, item.y + 3, thumb_w - 6, item.height - 6 };
        DrawRectangleRec(thumb, BLACK);
        Texture2D *texture = Thumbs_Get(media, block != NULL ? block->start_ms : media->duration_ms > 2000 ? 1000 : 0);
        if (texture != NULL) GUI_Image(*texture, thumb);
        BeginScissorModeRect(area);
        char duration[32];
        FormatShort(duration, sizeof(duration), media->duration_ms);
        float text_x = item.x + thumb_w + 2;
        // Text stops before the play buttons.
        BeginScissorModeRect(GetCollisionRec(area, (Rectangle){ item.x, item.y, play.x - item.x - 4 * Scale(), item.height }));
        Label(block != NULL ? block->name : media->id, (Vector2){ text_x, item.y }, colors.tx_color_0, TEXT_NORMAL);
        char tags[256] = "";
        char (*item_tags)[ID_LEN] = block != NULL ? block->tags : media->tags;
        int item_tag_count = block != NULL ? block->tag_count : media->tag_count;
        for (int t = 0; t < item_tag_count; t++) {
            const Tag *tag = Tag_Find(&ED.project, item_tags[t]);
            strncat(tags, t == 0 ? "  # " : ", ", sizeof(tags) - strlen(tags) - 1);
            strncat(tags, tag != NULL ? tag->name : item_tags[t], sizeof(tags) - strlen(tags) - 1);
        }
        if (block != NULL) FormatShort(duration, sizeof(duration), Block_Duration(block));
        const char *details = block != NULL ? TextFormat("block of %s  %s%s", media->id, duration, tags) :
            media->missing ? "MISSING - relink" :
            !media->has_video ? TextFormat("%s  audio only (%s)%s", duration, media->audio_codec, tags) :
            TextFormat("%s  %dx%d%s%s", duration, media->width, media->height, media->has_audio ? "" : "  no audio", tags);
        Label(details, (Vector2){ text_x, item.y + item_h * 0.45f }, media->missing ? RED : colors.tx_color_1, TEXT_NORMAL);
        BeginScissorModeRect(area);
    }
    if (ED.project.media_count == 0) {
        ListHint(area, "Start here: import a video.", "Then Play Active / Play New opens it in a player.");
    }
    GridEnd(saved);
    EndScissorMode();

    // Drawn after the list, on top of any overflow from a scrolled item.
    DrawListHeader(header, TextFormat("1 MEDIA - videos and audio (%d)", ED.project.media_count));
    DrawMediaButtons(buttons);
}

static void DrawBlockList(Rectangle area)
{
    GUI_GridReset(area);
    Rectangle header  = GridRow(RowHeight() * 0.8f);
    area              = GridRest(RowHeight());
    Rectangle buttons = GridRow(RowHeight());

    float item_h = RowHeight() * 0.9f;
    ListScroll(area, &ED.block_scroll, item_h * (float)ED.project.block_count);
    GUI_ThemeColors colors = Colors();
    BeginScissorModeRect(area);
    GUI_DrawState saved = ListBegin(area, ED.block_scroll, item_h);
    for (int i = 0; i < ED.project.block_count; i++) {
        Block *block = &ED.project.blocks[i];
        Rectangle item = GUI_GridNextY();
        item.height -= 1;
        if (item.y + item.height < area.y || item.y > area.y + area.height) continue;
        bool selected = strcmp(block->id, ED.selected_block) == 0;
        GUI_Box box = GUI_MakeBoxColor(item, selected ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray);
        // A click outside the Play buttons selects the row and can start a drag.
        Rectangle play = ItemPlayCell(item, item.height);
        bool inside = CheckCollisionPointRec(GetMousePosition(), area);
        bool on_play = CheckCollisionPointRec(GetMousePosition(), play);
        if (GUI_Button(box, "", NULL) && inside && !on_play) {
            Util_CopyString(ED.selected_block, sizeof(ED.selected_block), block->id);
            Util_CopyString(ED.selected_media, sizeof(ED.selected_media), block->media_id);
            ED.selected_entry = -1;
            ED.inspector = EInspector_Block;
            ED.drag = EDrag_LibraryPending;
            ED.drag_start = GetMousePosition();
            Util_CopyString(ED.drag_block, sizeof(ED.drag_block), block->id);
        }
        BeginScissorModeRect(area);
        DrawRectangle((int)item.x + 2, (int)item.y + 3, (int)(5 * Scale()), (int)item.height - 6, MediaColor(block->media_id));
        char duration[32];
        FormatShort(duration, sizeof(duration), Block_Duration(block));
        // Name, then duration, both before the play buttons; the name gives way to the duration.
        const char *right = TextFormat("%s", duration);
        float right_x = play.x - LabelWidth(right, TEXT_NORMAL) - 8 * Scale();
        BeginScissorModeRect(GetCollisionRec(area, (Rectangle){ item.x, item.y, right_x - item.x - 6 * Scale(), item.height }));
        char tags[256] = "";
        for (int t = 0; t < block->tag_count; t++) {
            const Tag *tag = Tag_Find(&ED.project, block->tags[t]);
            strncat(tags, t == 0 ? "  # " : ", ", sizeof(tags) - strlen(tags) - 1);
            strncat(tags, tag != NULL ? tag->name : block->tags[t], sizeof(tags) - strlen(tags) - 1);
        }
        Label(TextFormat("%s%s", block->name, tags), (Vector2){ item.x + 8 * Scale(), item.y - 2 * Scale() }, colors.tx_color_0, TEXT_NORMAL);
        BeginScissorModeRect(GetCollisionRec(area, (Rectangle){ item.x, item.y, play.x - item.x, item.height }));
        Label(right, (Vector2){ right_x, item.y }, colors.tx_color_1, TEXT_NORMAL);
        BeginScissorModeRect(area);
        PlayButtons(Inset(play, 1), ESource_Block, block->id, false, inside);
        BeginScissorModeRect(area);
    }
    if (ED.project.block_count == 0) {
        ListHint(area, "Open a video, mark A and B in the player,", "then press New block.");
    }
    GridEnd(saved);
    EndScissorMode();

    DrawListHeader(header, TextFormat("2 BLOCKS - pieces A..B (%d)", ED.project.block_count));
    GUI_GridReset(buttons);
    GridCols(2, buttons.height);
    if (GUI_Button(GUI_MakeBoxColor(GUI_GridNextX(), EGUI_ThemeColor_Red), "New block A..B", NULL)) ED.action = EAction_AddBlock;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Add to compositor", NULL)) ED.action = EAction_AppendBlock;
}

static void DrawLibrary(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(area, colors.bg_color_1);
    GUI_GridReset(area);
    Rectangle media_area = GridRow(area.height * 0.5f);
    Rectangle block_area = GridRest(0);
    DrawMediaList(Inset(media_area, 2));
    DrawBlockList(Inset(block_area, 2));
}
// < LIBRARY PANEL

// > PLAYER WINDOW
// Small buttons drawn on a window's title bar. A press there must not start imKairos' window move.
static bool TitleButton(GUI_Window *window, int index_from_right, const char *text, bool active)
{
    Rectangle title = GUI_GetWindowTitle(window->shape);
    Rectangle panel = GUI_GetWindowPanel(window->shape);
    float width = 64 * Scale();
    Rectangle button = { panel.x - (float)(index_from_right + 1) * (width + 2), title.y + 2, width, title.height - 4 };
    if (button.x < title.x + title.width * 0.45f) return false;    // Keep room for the title
    bool hovered = CheckCollisionPointRec(GetMousePosition(), button) && MouseFree() && GUI_IsCurrentWindowTarget(window->id);
    DrawRectangleRec(button, active ? ColorAlpha(GOLD, 0.85f) : hovered ? ColorAlpha(WHITE, 0.35f) : ColorAlpha(BLACK, 0.35f));
    Label(text, (Vector2){ button.x + 4 * Scale(), button.y - 4 * Scale() }, active ? BLACK : WHITE, TEXT_SMALL);
    bool pressed = hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    if (pressed) GUI_CTX.temp->window_current_action = EGUI_WindowAction_None;
    return pressed;
}

static void PlayerWin_Scrub(Editor_Win *win, Ws_Player *p, Rectangle bar)
{
    GUI_ThemeColors colors = PlayerColors();
    DrawRectangleRec(bar, colors.bg_color_3);
    int64_t duration = Player_Duration(win->player);
    if (duration <= 0) return;
    if (p->a_ms >= 0 || p->b_ms >= 0) {
        int64_t a = p->a_ms >= 0 ? p->a_ms : 0;
        int64_t b = p->b_ms >= 0 ? p->b_ms : duration;
        float x0 = bar.x + bar.width * (float)a / (float)duration;
        float x1 = bar.x + bar.width * (float)b / (float)duration;
        DrawRectangleRec((Rectangle){ x0, bar.y, x1 - x0, bar.height }, ColorAlpha(GOLD, p->repeat ? 0.6f : 0.3f));
        if (p->a_ms >= 0) DrawRectangleRec((Rectangle){ x0 - 1, bar.y, 2, bar.height }, GOLD);
        if (p->b_ms >= 0) DrawRectangleRec((Rectangle){ x1 - 1, bar.y, 2, bar.height }, GOLD);
    }
    float x = bar.x + bar.width * (float)Player_Position(win->player) / (float)duration;
    DrawRectangleRec((Rectangle){ bar.x, bar.y + bar.height - 3, x - bar.x, 3 }, SKYBLUE);
    DrawRectangleRec((Rectangle){ x - 1, bar.y, 3, bar.height }, WHITE);

    if (WindowPointer(bar) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) win->scrubbing = true;
    if (!win->scrubbing) return;
    float ratio = ClampFloat((GetMousePosition().x - bar.x) / bar.width, 0, 1);
    bool released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT) || !IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    // Throttle seeks while dragging: each one restarts the decoders.
    if (released || GetTime() - win->last_seek > 0.08) {
        Player_Seek(win->player, (int64_t)(ratio * (float)duration));
        win->last_seek = GetTime();
    }
    if (released) { win->scrubbing = false; MarkWorkspaceDirty(); }
}

// Picture with zoom (wheel at the cursor), pan (right or middle drag), double-click reset, and
// crop editing (left drag while Crop is armed). Only the view changes, never the media.
static bool SourceHasVideo(Player *player)
{
    int count = 0;
    const Ffmpeg_Segment *segments = Player_Segments(player, &count);
    for (int i = 0; i < count; i++) {
        if (segments[i].has_video) return true;
    }
    return false;
}

static void PlayerWin_Screen(Editor_Win *win, Ws_Player *p, Rectangle screen)
{
    DrawRectangleRec(screen, BLACK);
    View_State view = p->view;
    if (win->crop_mode) view.crop_enabled = false;     // Show the whole picture while cropping
    float image_w = (float)(win->image_w > 0 ? win->image_w : 16);
    float image_h = (float)(win->image_h > 0 ? win->image_h : 9);
    // HQ: one decoded pixel per screen pixel (render pixels, for HiDPI) for the visible part.
    View_Rect image_src, image_dst;
    if (View_Compute(&view, ToView(screen), image_w, image_h, image_w, image_h, &image_src, &image_dst) && image_src.width > 0 && image_src.height > 0) {
        float dpi = GetScreenWidth() > 0 ? (float)GetRenderWidth() / (float)GetScreenWidth() : 1.0f;
        win->want_w = (int)(image_w * image_dst.width / image_src.width * dpi);
        win->want_h = (int)(image_h * image_dst.height / image_src.height * dpi);
    }
    bool fsr = false;
    Timeline *layered = win->layer_count > 0 ? LayeredTimeline(p) : NULL;
    if (layered != NULL && layered->track_count == win->layer_count) {
        // Bottom track first; each track draws only where it has a clip with a picture.
        int64_t at = Player_Position(win->player);
        for (int t = win->layer_count - 1; t >= 0; t--) {
            Texture2D texture = win->layers[t] != NULL ? win->layer_textures[t] : win->texture;
            View_Rect src, dst;
            if (texture.id == 0 || !TrackShowsPicture(layered, t, at)) continue;
            if (View_Compute(&view, ToView(screen), (float)texture.width, (float)texture.height, image_w, image_h, &src, &dst)) {
                DrawTexturePro(texture, FromView(src), FromView(dst), (Vector2){ 0, 0 }, 0, WHITE);
            }
        }
    } else if (win->texture.id != 0 && Player_HasSource(win->player)) {
        View_Rect src, dst;
        if (View_Compute(&view, ToView(screen), (float)win->texture.width, (float)win->texture.height, image_w, image_h, &src, &dst)) {
            fsr = p->fsr && FSR.ready;
            if (fsr) PlayerWin_DrawFsr(win, FromView(src), FromView(dst));
            else     DrawTexturePro(win->texture, FromView(src), FromView(dst), (Vector2){ 0, 0 }, 0, WHITE);
            win->fsr_src = FromView(src);
            win->fsr_dst = FromView(dst);
        }
    }
    win->fsr_drawn = fsr;       // Layered compositors draw without FSR
    // A source without any picture (MP3, WAV...) shows what plays instead of a black screen.
    if (Player_HasSource(win->player) && !SourceHasVideo(win->player)) {
        float size = FloatMin(1.4f, screen.height / (120 * Scale()));
        const char *text = TextFormat("AUDIO ONLY  %s %s", SourceLabel(p->source_type), p->source);
        Label(text, (Vector2){ screen.x + (screen.width - LabelWidth(text, size)) / 2, screen.y + screen.height * 0.4f }, GOLD, size);
        float progress = Player_Duration(win->player) > 0 ? (float)Player_Position(win->player) / (float)Player_Duration(win->player) : 0;
        Rectangle bar = { screen.x + screen.width * 0.1f, screen.y + screen.height * 0.6f, screen.width * 0.8f, 6 * Scale() };
        DrawRectangleRec(bar, DARKGRAY);
        DrawRectangleRec((Rectangle){ bar.x, bar.y, bar.width * progress, bar.height }, GOLD);
    }

    Vector2 mouse = GetMousePosition();
    bool over = WindowPointer(screen);
    float wheel = over ? GetMouseWheelMove() : 0;
    if (wheel != 0) {
        View_ZoomAt(&p->view, ToView(screen), image_w, image_h, powf(1.15f, wheel), mouse.x, mouse.y);
        MarkWorkspaceDirty();
    }
    if (over && (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) || IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE))) {
        win->panning   = true;
        win->drag_from = mouse;
    }
    if (win->panning) {
        View_PanBy(&p->view, ToView(screen), image_w, image_h, mouse.x - win->drag_from.x, mouse.y - win->drag_from.y);
        win->drag_from = mouse;
        if (!IsMouseButtonDown(MOUSE_BUTTON_RIGHT) && !IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) { win->panning = false; MarkWorkspaceDirty(); }
    }

    if (win->crop_mode) {
        View_Rect image = View_ImageRect(&view, ToView(screen), image_w, image_h);
        if (p->view.crop_enabled) {
            View_Rect c = p->view.crop;
            DrawRectangleLinesEx((Rectangle){ image.x + c.x * image.width, image.y + c.y * image.height, c.width * image.width, c.height * image.height }, 1, ColorAlpha(GOLD, 0.6f));
        }
        if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { win->crop_dragging = true; win->drag_from = mouse; }
        if (win->crop_dragging) {
            Rectangle drawn = { fminf(win->drag_from.x, mouse.x), fminf(win->drag_from.y, mouse.y),
                                fabsf(mouse.x - win->drag_from.x), fabsf(mouse.y - win->drag_from.y) };
            DrawRectangleLinesEx(drawn, 2, GOLD);
            if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                win->crop_dragging = false;
                View_Rect crop = { (drawn.x - image.x) / image.width, (drawn.y - image.y) / image.height,
                                   drawn.width / image.width, drawn.height / image.height };
                crop = View_Intersect(crop, View_FullRect());
                if (crop.width > VIEW_MIN_CROP && crop.height > VIEW_MIN_CROP) {
                    p->view.crop         = View_NormalizeCrop(crop);
                    p->view.crop_enabled = true;
                    View_Reset(&p->view);
                    win->crop_mode = false;
                    SetStatus(false, "%s: crop %.2f,%.2f %.2fx%.2f (view only; media and exports are unchanged)",
                        win->id, p->view.crop.x, p->view.crop.y, p->view.crop.width, p->view.crop.height);
                    MarkWorkspaceDirty();
                }
            }
        }
        Label("CROP: drag a rectangle", (Vector2){ screen.x + 6, screen.y + 2 }, GOLD, TEXT_NORMAL);
    } else if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        double now = GetTime();
        if (now - win->last_click < 0.3) { View_Reset(&p->view); MarkWorkspaceDirty(); }
        win->last_click = now;
    }

    const char *badges = TextFormat("%s%s%s", p->view.zoom != 1.0f ? TextFormat("%.0f%%  ", p->view.zoom * 100) : "",
                                    p->view.crop_enabled ? "CROP  " : "", p->view.fit != EView_Fit_Contain ? View_FitName(p->view.fit) : "");
    if (badges[0] && !win->crop_mode) Label(badges, (Vector2){ screen.x + 6, screen.y + 2 }, ColorAlpha(GOLD, 0.9f), TEXT_SMALL);
}

static void PlayerWin_Info(Editor_Win *win, Ws_Player *p, Rectangle info)
{
    GUI_ThemeColors colors = PlayerColors();
    int64_t position = Player_Position(win->player);
    char now[32], total[32], a[32] = "-", b[32] = "-";
    FormatShort(now, sizeof(now), position);
    FormatShort(total, sizeof(total), Player_Duration(win->player));
    if (p->a_ms >= 0) FormatShort(a, sizeof(a), p->a_ms);
    if (p->b_ms >= 0) FormatShort(b, sizeof(b), p->b_ms);

    // Exact frame number from the shared frame index (built in the background).
    char frame[48] = "frame ?";
    Source_Position where;
    if (Player_HasSource(win->player) && Source_Resolve(&ED.project, p->source_type, p->source, position, &where) && where.media != NULL) {
        bool failed = false;
        const Frame_Index *index = Frame_CacheGet(where.media->path, &failed);
        int number = index != NULL ? Frame_IndexAt(index, (double)where.source_ms) : -1;
        if (number >= 0)  snprintf(frame, sizeof(frame), "frame %d", number);
        else if (failed)  snprintf(frame, sizeof(frame), "frame n/a");
    }
    const char *left = TextFormat("A %s  B %s%s", a, b, p->repeat ? "  REPEAT" : "");
    // Beside the volume: how the picture is decoded (HI-Q / LOW-Q) and drawn (FSR when on).
    // ...and whether the A/B loop plays from memory (see LOOP CACHE).
    EPlayer_Cache cache = Player_CacheState(win->player);
    const char *cached  = cache == EPlayer_Cache_Ready ? "  CACHED" : cache == EPlayer_Cache_Filling ? "  CACHING" :
                          cache == EPlayer_Cache_TooBig ? "  NOT CACHED" : "";
    const char *right = TextFormat("%s  %s / %s  %.2gx  vol %d%%%s  %s%s%s", frame, now, total, Player_Speed(win->player),
                                   (int)lroundf(p->volume * 100), p->muted ? " MUTED" : "",
                                   p->low_quality ? "LOW-Q" : "HI-Q", p->fsr ? "  FSR ON" : "", cached);
    Label(left, (Vector2){ info.x + 4, info.y }, p->repeat ? GOLD : colors.tx_color_1, TEXT_NORMAL);
    Label(right, (Vector2){ info.x + info.width - LabelWidth(right, TEXT_NORMAL) - 6, info.y }, colors.tx_color_0, TEXT_NORMAL);
}

static bool RowButton(const char *text, EGUI_ThemeColor color)
{
    return GUI_Button(GUI_MakeBoxColor(GUI_GridNextX(), color), text, NULL);
}

static bool AtButton(Rectangle shape, const char *text, EGUI_ThemeColor color)
{
    return GUI_Button(GUI_MakeBoxColor(shape, color), text, NULL);
}

// The two small one-frame buttons of one edge (A or B), taken from the left of `line`.
// A--/A++ (or B--/B++) in the next two cells of the grid.
static void NudgeButtons(Editor_Win *win, bool is_a)
{
    if (AtButton(GUI_GridNextX(), is_a ? "A--" : "B--", EGUI_ThemeColor_Abstractica)) PlayerWin_Nudge(win, is_a, -1);
    if (AtButton(GUI_GridNextX(), is_a ? "A++" : "B++", EGUI_ThemeColor_Abstractica)) PlayerWin_Nudge(win, is_a, +1);
}

static void PlayerWin_SetSpeed(Editor_Win *win, Ws_Player *p, double factor)
{
    p->speed = ClampFloat((float)(p->speed * factor), (float)PLAYER_MIN_SPEED, (float)PLAYER_MAX_SPEED);
    Player_SetSpeed(win->player, p->speed);
    MarkWorkspaceDirty();
}

static void PlayerWin_SetVolume(Editor_Win *win, Ws_Player *p, float delta)
{
    p->volume = ClampFloat(p->volume + delta, 0.0f, 2.0f);
    Player_SetVolume(win->player, p->volume);
    MarkWorkspaceDirty();
}

// The player whose tabs run now: GUI_TabView calls the contents without arguments.
static Editor_Win *PLAYER_TAB_WIN = NULL;

static void PlayerWin_ToggleMute(Editor_Win *win, Ws_Player *p)
{
    p->muted = !p->muted;
    Player_SetMuted(win->player, p->muted);
    MarkWorkspaceDirty();
}

// HQ decodes at the size on screen, LQ at most at 960x540; both only change the preview.
static void PlayerWin_ToggleQuality(Editor_Win *win, Ws_Player *p)
{
    p->low_quality = !p->low_quality;
    PlayerWin_Apply(win, Player_Position(win->player), Player_IsPlaying(win->player));
    MarkWorkspaceDirty();
    SetStatus(false, "%s: %s", win->id, p->low_quality ? "LQ (decodes at most at 960x540)" : "HQ (decodes at the size on screen)");
}

static void PlayerWin_ToggleFsr(Editor_Win *win, Ws_Player *p)
{
    p->fsr = !p->fsr;
    MarkWorkspaceDirty();
    SetStatus(false, "%s: FSR %s%s", win->id, p->fsr ? "on" : "off", p->fsr && !FSR.ready ? " (the shaders did not compile: no effect)" : "");
}

static bool QualityButton(Rectangle shape, Ws_Player *p)
{
    return AtButton(shape, p->low_quality ? "LQ" : "HQ", p->low_quality ? PLAYER_THEME : EGUI_ThemeColor_Green);
}

static bool FsrButton(Rectangle shape, Ws_Player *p)
{
    return AtButton(shape, p->fsr ? "FSR On" : "FSR Off", p->fsr ? EGUI_ThemeColor_Green : PLAYER_THEME);
}

// Playback tab: sound, speed, the view, and how the picture is decoded and drawn.
static void PlayerTab_Playback(void)
{
    Rectangle area = TabArea();
    Editor_Win *win = PLAYER_TAB_WIN;
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    Ws_Player *p = &state->player;
    float row = area.height / 2;
    GUI_GridReset(area);
    GridCols(6, row);
    if (RowButton("Vol -", PLAYER_THEME)) PlayerWin_SetVolume(win, p, -0.1f);
    if (RowButton("Vol +", PLAYER_THEME)) PlayerWin_SetVolume(win, p, +0.1f);
    if (RowButton(p->muted ? "Unmute" : "Mute", p->muted ? EGUI_ThemeColor_Red : PLAYER_THEME)) PlayerWin_ToggleMute(win, p);
    if (RowButton("Slower", PLAYER_THEME)) PlayerWin_SetSpeed(win, p, 0.5);
    if (RowButton("Faster", PLAYER_THEME)) PlayerWin_SetSpeed(win, p, 2.0);
    if (RowButton("Copy info", PLAYER_THEME)) PlayerWin_CopyFrameInfo(win);

    GridCols(6, row);
    if (RowButton(TextFormat("Fit: %s", View_FitName(p->view.fit)), PLAYER_THEME)) {
        p->view.fit = (EView_Fit)((p->view.fit + 1) % 3);
        MarkWorkspaceDirty();
    }
    if (RowButton(win->crop_mode ? "Cancel crop" : p->view.crop_enabled ? "Uncrop" : "Crop", win->crop_mode ? EGUI_ThemeColor_Red : PLAYER_THEME)) {
        if (win->crop_mode)               win->crop_mode = false;
        else if (p->view.crop_enabled)  { p->view.crop_enabled = false; MarkWorkspaceDirty(); }
        else                            { win->crop_mode = true; SetStatus(false, "%s: drag a rectangle on the picture to crop the view", win->id); }
    }
    if (RowButton("Reset view", PLAYER_THEME)) { View_Reset(&p->view); p->view.fit = EView_Fit_Contain; MarkWorkspaceDirty(); }
    if (RowButton("Show comp", PLAYER_THEME)) {
        Timeline *timeline = CurrentTimeline();
        if (timeline != NULL) PlayerWin_SetSource(win, ESource_Timeline, timeline->id, 0);
    }
    if (QualityButton(GUI_GridNextX(), p)) PlayerWin_ToggleQuality(win, p);
    if (FsrButton(GUI_GridNextX(), p)) PlayerWin_ToggleFsr(win, p);
}

// Block tab: A and B (with one-frame nudges), A/B repeat, and saving A..B as a new block.
static void PlayerTab_Block(void)
{
    Rectangle area = TabArea();
    Editor_Win *win = PLAYER_TAB_WIN;
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    Ws_Player *p = &state->player;
    float row = area.height / 2;
    GUI_GridReset(area);

    // A and B share the line; with A/B repeat or a block, A--/A++ and B--/B++ beside them.
    bool nudge = PlayerWin_CanNudge(p);
    GridCols(nudge ? 8 : 2, row);
    if (AtButton(GridNextCells(nudge ? 2 : 1), "A", PLAYER_THEME)) PlayerWin_Mark(win, true);
    if (nudge) NudgeButtons(win, true);
    if (AtButton(GridNextCells(nudge ? 2 : 1), "B", PLAYER_THEME)) PlayerWin_Mark(win, false);
    if (nudge) NudgeButtons(win, false);

    GridCols(4, row);
    if (AtButton(GUI_GridNextX(), "Repeat", p->repeat ? EGUI_ThemeColor_Green : PLAYER_THEME)) PlayerWin_ToggleRepeat(win);
    if (AtButton(GUI_GridNextX(), "Clear", PLAYER_THEME)) PlayerWin_ClearMarks(win);
    if (AtButton(GUI_GridNextXn(2), "Save A..B as new block", EGUI_ThemeColor_Red)) {
        SetActivePlayer(win->id);
        ED.action = EAction_AddBlock;
    }
}

static void DrawPlayerWindow(Editor_Win *win, GUI_Window *window)
{
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    Ws_Player *p = &state->player;
    Rectangle area = window->workspace;

    // Title bar: mode, duplicate.
    if (TitleButton(window, 0, p->edit_mode ? "Minimal" : "Advanced", false)) PlayerWin_ToggleMode(win);
    if (TitleButton(window, 1, "Dup", false)) {
        ED.action = EAction_DuplicatePlayer;
        Util_CopyString(ED.action_arg, sizeof(ED.action_arg), win->id);
    }
    BeginScissorModeRect(area);

    float row = RowHeight();
    if (!p->edit_mode) {
        // Minimal: picture, then one row with play, scrub and time, A, B and New block (no tabs).
        // The row is cells of about 46 px (narrower when the window is): Play 2, the scrub what
        // is left, the time as many as its text needs, A 1, A--/A++ 2, B 1, B--/B++ 2, New block 3.
        GUI_GridReset(area);
        area = GridRest(row * 0.9f);
        Rectangle bar = GridRow(row * 0.9f);
        bool nudge = PlayerWin_CanNudge(p);
        char now[32];
        FormatShort(now, sizeof(now), Player_Position(win->player));
        int clock_cells = (int)FloatMax(2, ceilf((LabelWidth(now, TEXT_NORMAL) + 12) / (46 * Scale())));
        int fixed       = 2 + clock_cells + 1 + 1 + 3 + (nudge ? 4 : 0);
        int columns     = (int)FloatMax((float)(fixed + 2), bar.width / (46 * Scale()));     // The scrub: 2 or more
        GUI_GridReset(bar);
        GridCols(columns, bar.height);
        Rectangle play    = GUI_GridNextXn(2);
        bar               = GUI_GridNextXn(columns - fixed);
        Rectangle clock   = GridNextCells(clock_cells);
        Rectangle mark_a  = GUI_GridNextX();
        Rectangle nudge_a = nudge ? GUI_GridNextXn(2) : (Rectangle){ 0 };
        Rectangle mark_b  = GUI_GridNextX();
        Rectangle nudge_b = nudge ? GUI_GridNextXn(2) : (Rectangle){ 0 };
        Rectangle make    = GUI_GridNextXn(3);
        PlayerWin_Screen(win, p, area);
        if (GUI_Button(GUI_MakeBoxColor(play, EGUI_ThemeColor_Green), Player_IsPlaying(win->player) ? "Pause" : "Play", NULL)) Player_Toggle(win->player);
        // Making blocks is step 2 of the workflow, so A, B and New block stay visible here too.
        if (GUI_Button(GUI_MakeBoxColor(mark_a, PLAYER_THEME), "A", NULL)) PlayerWin_Mark(win, true);
        if (GUI_Button(GUI_MakeBoxColor(mark_b, PLAYER_THEME), "B", NULL)) PlayerWin_Mark(win, false);
        if (nudge) {
            GUI_DrawState saved = GridBegin(nudge_a);
                GridCols(2, nudge_a.height);
                NudgeButtons(win, true);
                GUI_GridReset(nudge_b);
                GridCols(2, nudge_b.height);
                NudgeButtons(win, false);
            GridEnd(saved);
        }
        if (GUI_Button(GUI_MakeBoxColor(make, EGUI_ThemeColor_Red), "New block", NULL)) {
            SetActivePlayer(win->id);
            ED.action = EAction_AddBlock;
        }
        BeginScissorModeRect(window->workspace);
        PlayerWin_Scrub(win, p, Inset(bar, 3));
        Label(now, (Vector2){ clock.x + 4, clock.y }, PlayerColors().tx_color_0, TEXT_NORMAL);
        return;
    }

    // Advanced: info line, picture, scrub, then the Playback and Block tabs with the transport
    // beside them.
    float strip_h   = GUI_TabStripHeight(EDITOR_FONT);
    float border    = GUI_GetFontSetup(EDITOR_FONT)->border * Scale();
    float tabs_h    = strip_h + 2 * row + 2 * border;
    GUI_GridReset(area);
    Rectangle info  = GridRow(row * 0.75f);
    area            = GridRest(14 * Scale() + tabs_h);
    Rectangle scrub = GridRow(14 * Scale());
    Rectangle tabs  = GridRow(tabs_h);
    PlayerWin_Info(win, p, info);
    PlayerWin_Screen(win, p, Inset(area, 2));
    PlayerWin_Scrub(win, p, Inset(scrub, 1));

    static const GUI_Tab tab_list[] = { { "Playback", NULL, PlayerTab_Playback }, { "Block", NULL, PlayerTab_Block } };
    if (win->tabs.tabs == NULL) win->tabs = (GUI_Tabs){ &win->tab, 2, tab_list, 0, 0 };
    PLAYER_TAB_WIN = win;
    BeginScissorModeRect(window->workspace);
    GUI_TabView(GUI_MakeBoxEx(tabs, (GUI_Opt){ .colors = PLAYER_THEME, .font = EDITOR_FONT }), &win->tabs);
    PLAYER_TAB_WIN = NULL;

    // Transport on the strip, right of the tabs: always at hand while marking A and B.
    BeginScissorModeRect(window->workspace);
    // The strip is cells of at most 110 px; the last five hold the transport, and the ones before
    // them leave room for the tabs (Playback, Block: 210 px).
    Rectangle strip = { tabs.x, tabs.y, tabs.width, strip_h - border };
    int columns = (int)FloatMax(5 + 2, ceilf(strip.width / (110 * Scale())));
    while (columns < 64 && strip.width * (float)(columns - 5) / (float)columns < (90 + 120) * Scale()) columns++;
    GUI_DrawState saved = GridBegin(strip);
        GridCols(columns, strip.height);
        GUI_GridNextXn(columns - 5);
        if (AtButton(GUI_GridNextX(), "|<", PLAYER_THEME)) Player_Seek(win->player, p->a_ms >= 0 && p->repeat ? p->a_ms : 0);
        if (AtButton(GUI_GridNextX(), "<", PLAYER_THEME))  Player_StepFrame(win->player, -1);
        if (AtButton(GUI_GridNextX(), Player_IsPlaying(win->player) ? "Pause" : "Play", EGUI_ThemeColor_Green)) Player_Toggle(win->player);
        if (AtButton(GUI_GridNextX(), ">", PLAYER_THEME))  Player_StepFrame(win->player, +1);
        if (AtButton(GUI_GridNextX(), ">|", PLAYER_THEME)) Player_Seek(win->player, Player_Duration(win->player));
    GridEnd(saved);
}

// < PLAYER WINDOW

// > INSPECTOR PANEL
// Volumes and gains are typed and shown in dB, as Audacity does; DB_SILENT and below is silence.
#define DB_SILENT -60.0f

static float ToDb(float gain)
{
    return gain > 0.001f ? 20.0f * log10f(gain) : DB_SILENT;
}

static float FromDb(float db)
{
    return db <= DB_SILENT ? 0.0f : powf(10.0f, db / 20.0f);
}

// `gain` `db` dB louder (or quieter), within 0..max; from silence a step up starts at DB_SILENT.
static float StepDb(float gain, float db, float max)
{
    float result = FromDb(ToDb(gain) + db);
    if (result > max) result = max;
    return result;
}

static const char *VolumeDb(float gain)
{
    return gain > 0.001f ? TextFormat("%+.1f dB", (double)ToDb(gain)) : "-inf dB";
}

// Inspector rows on the grid: a label in the first of three columns, its value in the other two.
static void InspectorLine(const char *label, const char *value, Color tint)
{
    GUI_ThemeColors colors = Colors();
    GridCols(3, RowHeight() * 0.75f);
    Rectangle name = GUI_GridNextX();
    Rectangle text = GUI_GridNextXn(2);
    ClipPanel((Rectangle){ name.x, name.y, name.width + text.width, name.height });
    Label(label, (Vector2){ name.x + 4, name.y }, colors.tx_color_1, TEXT_NORMAL);
    Label(value, (Vector2){ text.x, text.y }, tint, TEXT_NORMAL);
}

static Rectangle InspectorField(const char *label)
{
    GUI_ThemeColors colors = Colors();
    GridCols(3, RowHeight());
    Rectangle name  = GUI_GridNextX();
    Rectangle field = GUI_GridNextXn(2);
    ClipPanel((Rectangle){ name.x, name.y, name.width + field.width, name.height });
    Label(label, (Vector2){ name.x + 4, name.y + 2 * Scale() }, colors.tx_color_1, TEXT_NORMAL);
    return Inset(field, 1);
}

// The two halves of a field, on their own grid.
static void FieldHalves(Rectangle field, Rectangle *left, Rectangle *right)
{
    GUI_DrawState saved = GridBegin(field);
        GridCols(2, field.height);
        *left  = Inset(GUI_GridNextX(), 1);
        *right = Inset(GUI_GridNextX(), 1);
    GridEnd(saved);
}

static bool InspectorButton(const char *text, EGUI_ThemeColor color)
{
    return GUI_Button(GUI_MakeBoxColor(Inset(GridRow(RowHeight()), 1), color), text, NULL);
}

static void LoadBlockFields(Block *block)
{
    bool editing = GUI_CTX.temp->control_focus_ptr == ED.field_name ||
                   GUI_CTX.temp->control_focus_ptr == ED.field_start ||
                   GUI_CTX.temp->control_focus_ptr == ED.field_end;
    if (editing || strcmp(ED.loaded_block, block->id) == 0) return;
    Util_CopyString(ED.loaded_block, sizeof(ED.loaded_block), block->id);
    Util_CopyString(ED.field_name, sizeof(ED.field_name), block->name);
    snprintf(ED.field_start, sizeof(ED.field_start), "%lld", (long long)block->start_ms);
    snprintf(ED.field_end, sizeof(ED.field_end), "%lld", (long long)block->end_ms);
}

static void ApplyBlockFields(Block *block, bool only_this_entry)
{
    int64_t start = 0, end = 0;
    if (!Util_ParseInt64(ED.field_start, &start) || !Util_ParseInt64(ED.field_end, &end)) {
        SetStatus(true, "In/Out must be whole milliseconds");
        return;
    }
    char id[ID_LEN];
    Util_CopyString(id, sizeof(id), block->id);
    GUI_CTX.temp->control_focus_ptr = NULL;
    bool ok = true;
    if (strcmp(block->name, ED.field_name) != 0) ok = Block_Rename(&ED.project, id, ED.field_name);
    block = Block_Find(&ED.project, id);
    bool range_changed = block != NULL && (block->start_ms != start || block->end_ms != end);
    if (ok && range_changed) {
        Timeline *timeline = CurrentTimeline();
        if (only_this_entry && timeline != NULL && ED.selected_entry >= 0) ok = Timeline_TrimEntry(&ED.project, timeline, ED.selected_entry, start, end);
        else ok = Block_Trim(&ED.project, id, start, end);
    }
    if (!ok) { SetStatus(true, "%s", Error_Get()); ED.loaded_block[0] = '\0'; return; }
    AfterEdit();
    if (only_this_entry) SelectEntry(ED.selected_entry);
    SetStatus(false, "Saved block changes");
}

static void DrawItemTags(char (*tags)[ID_LEN], int tag_count);
static void DrawItemAlbums(const char *item);

static void DrawBlockInspector(void)
{
    GUI_ThemeColors colors = Colors();
    Block *block = SelectedBlock();
    if (block == NULL) {
        InspectorLine("", "Select a block or a clip", colors.tx_color_1);
        return;
    }
    LoadBlockFields(block);
    Media *media = Media_Find(&ED.project, block->media_id);
    int uses = Block_ReferenceCount(&ED.project, block->id);

    InspectorLine("Block", block->id, colors.tx_color_0);
    GUI_Input(GUI_MakeBox(InspectorField("Name")), ED.field_name, ED.field_name, sizeof(ED.field_name), EGUI_Input_Text);
    InspectorLine("Source", media == NULL ? TextFormat("%s (unknown)", block->media_id) :
                  media->missing ? TextFormat("%s (MISSING)", media->id) : media->id,
                  media == NULL || media->missing ? RED : colors.tx_color_0);
    GUI_Input(GUI_MakeBox(InspectorField("In ms")), ED.field_start, ED.field_start, sizeof(ED.field_start), EGUI_Input_Int);
    GUI_Input(GUI_MakeBox(InspectorField("Out ms")), ED.field_end, ED.field_end, sizeof(ED.field_end), EGUI_Input_Int);
    char duration[32], media_duration[32];
    FormatShort(duration, sizeof(duration), Block_Duration(block));
    FormatShort(media_duration, sizeof(media_duration), media != NULL ? media->duration_ms : 0);
    InspectorLine("Duration", duration, colors.tx_color_0);
    InspectorLine("Media len", media_duration, colors.tx_color_1);
    InspectorLine("Used", TextFormat("%d time(s) in compositors", uses), colors.tx_color_0);
    if (ED.selected_entry >= 0) InspectorLine("Clip", TextFormat("#%d in %s", ED.selected_entry + 1, ED.timeline_id), SKYBLUE);
    GridRow(6);

    bool enter = IsKeyPressed(KEY_ENTER) && (GUI_CTX.temp->control_focus_ptr == ED.field_name ||
                 GUI_CTX.temp->control_focus_ptr == ED.field_start || GUI_CTX.temp->control_focus_ptr == ED.field_end);
    if (InspectorButton(uses > 1 ? "Apply (all uses)" : "Apply", EGUI_ThemeColor_Green) || enter) ApplyBlockFields(block, false);
    if (ED.selected_entry >= 0 && uses > 1 && InspectorButton("Apply to this clip only", EGUI_ThemeColor_Abstractica)) ApplyBlockFields(block, true);
    PlayButtons(GridRow(RowHeight()), ESource_Block, block->id, false, true);
    if (InspectorButton("Add to compositor", EGUI_ThemeColor_Gray)) ED.action = EAction_AppendBlock;
    if (InspectorButton("Duplicate block", EGUI_ThemeColor_Gray)) ED.action = EAction_DuplicateBlock;
    if (uses > 0 && InspectorButton("Replace in compositors with...", EGUI_ThemeColor_Gray)) ED.action = EAction_ReplaceBlock;
    if (InspectorButton("Delete block", EGUI_ThemeColor_Red)) ED.action = EAction_DeleteBlock;
    GridRow(6);
    char item[ALBUM_ITEM_LEN];
    snprintf(item, sizeof(item), "%s%s", ALBUM_BLOCK_PREFIX, block->id);
    DrawItemTags(block->tags, block->tag_count);
    DrawItemAlbums(item);
}

// Tags: every project tag is a toggle (green = applied to this video), three per row; below,
// a field to create a new tag (it is applied to this video right away).
// Albums: every album is a toggle (green = this media is in it, appended at the end).
static void DrawItemAlbums(const char *item)
{
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    GridRow(4);
    InspectorLine("Albums", ED.project.album_count == 0 ? "none yet: create one below" : "click to add / take out", colors.tx_color_1);
    for (int i = 0; i < ED.project.album_count; i += 3) {
        GridCols(3, row);
        for (int j = i; j < i + 3 && j < ED.project.album_count; j++) {
            const Album *album = &ED.project.albums[j];
            bool in = false;
            for (int k = 0; k < album->item_count && !in; k++) in = strcmp(album->items[k], item) == 0;
            if (GUI_Button(GUI_MakeBoxColor(Inset(GUI_GridNextX(), 1), in ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray), album->name, NULL)) {
                ED.action = EAction_ToggleAlbum;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), album->id);
            }
        }
    }
    GridCols(3, row);
    Rectangle input = Inset(GUI_GridNextXn(2), 1);
    Rectangle add   = Inset(GUI_GridNextX(), 1);
    GUI_Input(GUI_MakeBox(input), ED.field_album, ED.field_album, sizeof(ED.field_album) - 1, EGUI_Input_Text);
    bool enter = IsKeyPressed(KEY_ENTER) && GUI_CTX.temp->control_focus_ptr == ED.field_album;
    if (GUI_Button(GUI_MakeBoxColor(add, EGUI_ThemeColor_Abstractica), "New album", NULL) || enter) ED.action = EAction_CreateAlbum;
}

// Every project tag is a toggle for the inspected media or block (green = applied).
static void DrawItemTags(char (*tags)[ID_LEN], int tag_count)
{
    GUI_ThemeColors colors = Colors();
    InspectorLine("Tags", ED.project.tag_count == 0 ? "none yet: create one below" : "click to apply / remove", colors.tx_color_1);
    float row = RowHeight();
    for (int i = 0; i < ED.project.tag_count; i += 3) {
        GridCols(3, row);
        for (int j = i; j < i + 3 && j < ED.project.tag_count; j++) {
            const Tag *tag = &ED.project.tags[j];
            bool applied = false;
            for (int k = 0; k < tag_count && !applied; k++) applied = strcmp(tags[k], tag->id) == 0;
            if (GUI_Button(GUI_MakeBoxColor(Inset(GUI_GridNextX(), 1), applied ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray), tag->name, NULL)) {
                ED.action = EAction_ToggleTag;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), tag->id);
            }
        }
    }
    // Tags written in the INI that the project list does not know (validate reports them).
    for (int t = 0; t < tag_count; t++) {
        if (Tag_Find(&ED.project, tags[t]) == NULL) InspectorLine("", TextFormat("unknown tag '%s'", tags[t]), RED);
    }
    GridCols(3, row);
    Rectangle input = Inset(GUI_GridNextXn(2), 1);
    Rectangle add   = Inset(GUI_GridNextX(), 1);
    GUI_Input(GUI_MakeBox(input), ED.field_tag, ED.field_tag, sizeof(ED.field_tag) - 1, EGUI_Input_Text);
    bool enter = IsKeyPressed(KEY_ENTER) && GUI_CTX.temp->control_focus_ptr == ED.field_tag;
    if (GUI_Button(GUI_MakeBoxColor(add, EGUI_ThemeColor_Abstractica), "New tag", NULL) || enter) ED.action = EAction_CreateTag;
}

static void DrawMediaInspector(void)
{
    GUI_ThemeColors colors = Colors();
    Media *media = SelectedMedia();
    if (media == NULL) {
        InspectorLine("", "Select a media", colors.tx_color_1);
        return;
    }
    char duration[32];
    FormatShort(duration, sizeof(duration), media->duration_ms);
    InspectorLine("Media", media->id, colors.tx_color_0);
    InspectorLine("File", Util_BaseName(media->path), colors.tx_color_0);
    InspectorLine("Status", media->missing ? "MISSING" : "ok", media->missing ? RED : GREEN);
    InspectorLine("Duration", duration, colors.tx_color_0);
    if (media->has_video) {
        InspectorLine("Video", TextFormat("%dx%d %s", media->width, media->height, media->video_codec), colors.tx_color_0);
        InspectorLine("FPS", media->fps, colors.tx_color_0);
    }
    InspectorLine("Audio", media->has_audio ? TextFormat("%s %d Hz %dch", media->audio_codec, media->sample_rate, media->channels) : "none", colors.tx_color_0);
    GridRow(6);
    DrawItemTags(media->tags, media->tag_count);
    DrawItemAlbums(media->id);
    GridRow(6);
    PlayButtons(GridRow(RowHeight()), ESource_Media, media->id, false, true);
    if (media->missing && InspectorButton("Relink...", EGUI_ThemeColor_Abstractica)) ED.action = EAction_Relink;
    if (InspectorButton("Replace file (better quality)...", EGUI_ThemeColor_Abstractica)) ED.action = EAction_ReplaceMedia;
    if (InspectorButton("Rename id...", EGUI_ThemeColor_Gray)) ED.action = EAction_RenameMedia;
    if (!media->missing && InspectorButton("Move / rename file...", EGUI_ThemeColor_Gray)) ED.action = EAction_MoveMedia;
    if (InspectorButton("Reimport (refresh info)", EGUI_ThemeColor_Gray)) ED.action = EAction_RefreshMedia;
    if (InspectorButton("Remove from library", EGUI_ThemeColor_Red)) {
        char id[ID_LEN];
        Util_CopyString(id, sizeof(id), media->id);
        if (Media_Remove(&ED.project, id)) { AfterEdit(); SetStatus(false, "Removed media '%s' (file untouched)", id); }
        else SetStatus(true, "%s", Error_Get());
    }
}

// A cell of the track row; when not `shown`, only its room (rows line up).
static bool TrackButton(const char *text, EGUI_ThemeColor color, bool shown)
{
    Rectangle shape = GUI_GridNextX();
    return shown && AtButton(Inset(shape, 1), text, color);
}

// Saves the volume of track `t`; the caller runs AfterEdit (or reports the error) when *ok.
static bool SetTrackVolume(Timeline *timeline, int t, float volume, bool *ok)
{
    const Timeline_Track *track = &timeline->tracks[t];
    char id[ID_LEN], name[NAME_LEN];
    Util_CopyString(id, sizeof(id), track->id);
    Util_CopyString(name, sizeof(name), track->name);
    *ok = Timeline_SetTrack(&ED.project, timeline, id, name, volume, track->muted);
    if (*ok) SetStatus(false, "Track '%s': volume %s (%.0f%%)", name, VolumeDb(volume), (double)volume * 100);
    return true;
}

// The typed volume of track `t` (in dB), saved on Enter or when the field loses the focus.
static bool TrackVolumeField(Rectangle shape, Timeline *timeline, int t, bool *ok)
{
    const Timeline_Track *track = &timeline->tracks[t];
    float *field = &ED.track_volume_db[t];
    // Typed in another compositor (the inspector switched): dropped, never saved to this one.
    if (ED.track_volume_editing != 0 && strcmp(ED.track_volume_timeline, timeline->id) != 0) ED.track_volume_editing = 0;
    float shown = roundf(ToDb(track->volume) * 10.0f) / 10.0f;
    if (ED.track_volume_editing != t + 1) *field = shown;
    GUI_Float(GUI_MakeBox(shape), field, DB_SILENT, ToDb(TIMELINE_MAX_VOLUME));
    bool focused = GUI_CTX.temp->control_focus_ptr == field;
    bool commit = false;
    if (focused) {
        ED.track_volume_editing = t + 1;
        Util_CopyString(ED.track_volume_timeline, sizeof(ED.track_volume_timeline), timeline->id);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) {
            GUI_CTX.temp->control_focus_ptr = NULL;
            commit = true;
        }
    } else if (ED.track_volume_editing == t + 1) {
        commit = true;      // Clicked elsewhere: what was typed is kept
    }
    if (!commit) return false;
    ED.track_volume_editing = 0;
    if (fabsf(*field - shown) < 0.05f) return false;    // Unchanged as shown: the exact value stays
    return SetTrackVolume(timeline, t, FloatMin(FromDb(*field), TIMELINE_MAX_VOLUME), ok);
}

// Tracks of the compositor in priority order (1 = top). Each one: its name and volume (dB and %)
// on a line, then the volume typed in dB (Enter or a click elsewhere saves it), -1 / +1 dB, Mute,
// Up / Down (priority), Place (the selected block at the playhead), Del (an empty track).
static void DrawTrackList(Timeline *timeline)
{
    GUI_ThemeColors colors = Colors();
    GridRow(6);
    GridCols(4, RowHeight());
    Rectangle header = GUI_GridNextXn(3);
    ClipPanel(header);
    Label("TRACKS (1 = on top)   volume in dB", (Vector2){ header.x + 4, header.y + 2 * Scale() }, colors.tx_color_1, TEXT_NORMAL);
    if (AtButton(GUI_GridNextX(), "+ Track", EGUI_ThemeColor_Green)) ED.action = EAction_AddTrack;
    int count = timeline->track_count;
    for (int t = 0; t < count; t++) {
        Timeline_Track track = timeline->tracks[t];
        bool main = strcmp(track.id, TIMELINE_MAIN_TRACK) == 0;
        GridRow(4 * Scale());
        Rectangle line = GridRow(RowHeight() * 0.7f);
        ClipPanel(line);
        const char *volume = track.muted ? "muted" : TextFormat("%s  (%.0f%%)", VolumeDb(track.volume), (double)track.volume * 100);
        const char *name = TextFormat("%d %s", t + 1, track.name);
        float name_w = LabelWidth(name, TEXT_NORMAL);
        Label(name, (Vector2){ line.x + 4, line.y }, main ? SKYBLUE : track.muted ? GRAY : colors.tx_color_0, TEXT_NORMAL);
        Label(volume, (Vector2){ line.x + 4 + name_w + 12 * Scale(), line.y }, track.muted ? RED : colors.tx_color_1, TEXT_NORMAL);

        // The volume field, -1 / +1 dB, Mute, then Up / Down (priority), Place, Del: one cell each.
        bool ok = true, changed = false;
        GridCols(8, RowHeight());
        Rectangle field = GUI_GridNextX();
        if (TrackButton("-1", EGUI_ThemeColor_Gray, true)) changed = SetTrackVolume(timeline, t, StepDb(track.volume, -1, TIMELINE_MAX_VOLUME), &ok);
        if (TrackButton("+1", EGUI_ThemeColor_Gray, true)) changed = SetTrackVolume(timeline, t, StepDb(track.volume, +1, TIMELINE_MAX_VOLUME), &ok);
        if (TrackButton("Mute", track.muted ? EGUI_ThemeColor_Red : EGUI_ThemeColor_Gray, true)) {
            ok = Timeline_SetTrack(&ED.project, timeline, track.id, track.name, track.volume, !track.muted); changed = true;
        }
        if (TrackButton("Up", EGUI_ThemeColor_Gray, true) && t > 0) { ok = Timeline_MoveTrack(&ED.project, timeline, track.id, t - 1); changed = true; }
        if (TrackButton("Down", EGUI_ThemeColor_Gray, true) && t < timeline->track_count - 1) { ok = Timeline_MoveTrack(&ED.project, timeline, track.id, t + 1); changed = true; }
        if (TrackButton("Place", EGUI_ThemeColor_Abstractica, !main)) {
            ED.action = EAction_PlaceOnTrack;
            Util_CopyString(ED.action_arg, sizeof(ED.action_arg), track.id);
        }
        if (TrackButton("Del", EGUI_ThemeColor_Red, !main)) {
            ok = Timeline_RemoveTrack(&ED.project, timeline, track.id, false); changed = true;
        }
        if (!changed) changed = TrackVolumeField(Inset(field, 1), timeline, t, &ok);
        if (changed) {
            if (ok) AfterEdit(); else SetStatus(true, "%s", Error_Get());
            ED.track_volume_editing = 0;    // Tracks may have moved: fields reload from them
            // The track array changed: the rest is drawn next frame, its room kept (no scroll jump).
            GridRow((RowHeight() * 1.7f + 4 * Scale()) * (float)(count - t - 1));
            break;
        }
    }
}

// The selected track clip: fades in seconds and gain (applied with Apply), then clip tools.
static void DrawClipInspector(Timeline *timeline)
{
    GUI_ThemeColors colors = Colors();
    int track = -1;
    Timeline_Clip *clip = SelectedTrackClip(timeline, &track);
    if (clip == NULL) return;
    void *focus = GUI_CTX.temp->control_focus_ptr;
    bool editing = focus == &ED.clip_fade_in_s || focus == &ED.clip_fade_out_s || focus == &ED.clip_gain_db;
    if (!editing) {
        ED.clip_fade_in_s  = (float)clip->fade_in_ms / 1000.0f;
        ED.clip_fade_out_s = (float)clip->fade_out_ms / 1000.0f;
        ED.clip_gain_db    = ToDb(clip->gain);
    }
    float length_s = (float)(Timeline_ClipEnd(&ED.project, clip) - clip->start_ms) / 1000.0f;
    InspectorLine("Clip", TextFormat("%d on %s", ED.clip_index + 1, timeline->tracks[track].name), GOLD);
    InspectorLine("Block", clip->block, colors.tx_color_0);
    InspectorLine("Starts", TextFormat("%.3f s  (%.3f s long)", (double)clip->start_ms / 1000.0, (double)length_s), colors.tx_color_0);
    GUI_Float(GUI_MakeBox(InspectorField("Fade in (s)")), &ED.clip_fade_in_s, 0, length_s);
    GUI_Float(GUI_MakeBox(InspectorField("Fade out (s)")), &ED.clip_fade_out_s, 0, length_s);
    GUI_Float(GUI_MakeBox(InspectorField("Gain (dB)")), &ED.clip_gain_db, DB_SILENT, ToDb(TIMELINE_MAX_CLIP_GAIN));
    GridCols(4, RowHeight());
    bool apply = AtButton(Inset(GUI_GridNextX(), 1), "Apply", EGUI_ThemeColor_Green);
    float gain = FloatMin(FromDb(ED.clip_gain_db), TIMELINE_MAX_CLIP_GAIN);
    if (AtButton(Inset(GUI_GridNextX(), 1), "-1 dB", EGUI_ThemeColor_Gray)) { gain = StepDb(gain, -1, TIMELINE_MAX_CLIP_GAIN); apply = true; }
    if (AtButton(Inset(GUI_GridNextX(), 1), "+1 dB", EGUI_ThemeColor_Gray)) { gain = StepDb(gain, +1, TIMELINE_MAX_CLIP_GAIN); apply = true; }
    if (AtButton(Inset(GUI_GridNextX(), 1), "No fades", EGUI_ThemeColor_Gray)) { ED.clip_fade_in_s = ED.clip_fade_out_s = 0; apply = true; }
    if (apply) {
        char track_id[ID_LEN];
        Util_CopyString(track_id, sizeof(track_id), timeline->tracks[track].id);
        GUI_CTX.temp->control_focus_ptr = NULL;
        int64_t fade_in = llroundf(ED.clip_fade_in_s * 1000.0f), fade_out = llroundf(ED.clip_fade_out_s * 1000.0f);
        if (Timeline_SetClipEnvelope(&ED.project, timeline, track_id, ED.clip_index, fade_in, fade_out, gain)) {
            AfterEdit();
            SetStatus(false, "Clip: fade in %.2f s, fade out %.2f s, gain %s (x%.3f)", (double)fade_in / 1000.0, (double)fade_out / 1000.0,
                      VolumeDb(gain), (double)gain);
        } else {
            SetStatus(true, "%s", Error_Get());
        }
        return;
    }
    GridCols(3, RowHeight());
    if (AtButton(Inset(GUI_GridNextX(), 1), "Split at playhead", EGUI_ThemeColor_Abstractica)) ED.action = EAction_Split;
    if (AtButton(Inset(GUI_GridNextX(), 1), "Repeat after", EGUI_ThemeColor_Gray)) ED.action = EAction_DuplicateEntry;
    if (AtButton(Inset(GUI_GridNextX(), 1), "Remove", EGUI_ThemeColor_Red)) ED.action = EAction_RemoveEntry;
    GridRow(8);
}

static void DrawTimelineInspector(void)
{
    GUI_ThemeColors colors = Colors();
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) return;
    DrawClipInspector(timeline);
    bool editing = GUI_CTX.temp->control_focus_ptr == ED.field_tl_name || GUI_CTX.temp->control_focus_ptr == ED.field_width ||
                   GUI_CTX.temp->control_focus_ptr == ED.field_height || GUI_CTX.temp->control_focus_ptr == ED.field_fps ||
                   GUI_CTX.temp->control_focus_ptr == ED.field_crf;
    if (!editing && strcmp(ED.loaded_timeline, timeline->id) != 0) {
        Util_CopyString(ED.loaded_timeline, sizeof(ED.loaded_timeline), timeline->id);
        Util_CopyString(ED.field_tl_name, sizeof(ED.field_tl_name), timeline->name);
        snprintf(ED.field_width, sizeof(ED.field_width), "%d", timeline->export.width);
        snprintf(ED.field_height, sizeof(ED.field_height), "%d", timeline->export.height);
        Util_CopyString(ED.field_fps, sizeof(ED.field_fps), timeline->export.fps);
        snprintf(ED.field_crf, sizeof(ED.field_crf), "%d", timeline->export.crf);
    }
    char duration[32];
    FormatShort(duration, sizeof(duration), Timeline_Duration(&ED.project, timeline));
    InspectorLine("Compositor", timeline->id, colors.tx_color_0);
    InspectorLine("Clips", TextFormat("%d", timeline->entry_count), colors.tx_color_0);
    InspectorLine("Duration", duration, colors.tx_color_0);
    GUI_Input(GUI_MakeBox(InspectorField("Name")), ED.field_tl_name, ED.field_tl_name, sizeof(ED.field_tl_name), EGUI_Input_Text);
    GUI_Input(GUI_MakeBox(InspectorField("Width")), ED.field_width, ED.field_width, sizeof(ED.field_width), EGUI_Input_Int);
    GUI_Input(GUI_MakeBox(InspectorField("Height")), ED.field_height, ED.field_height, sizeof(ED.field_height), EGUI_Input_Int);
    GUI_Input(GUI_MakeBox(InspectorField("FPS")), ED.field_fps, ED.field_fps, sizeof(ED.field_fps), EGUI_Input_Text);
    GUI_Input(GUI_MakeBox(InspectorField("CRF")), ED.field_crf, ED.field_crf, sizeof(ED.field_crf), EGUI_Input_Int);
    GridRow(6);
    if (InspectorButton("Apply", EGUI_ThemeColor_Green)) {
        Timeline updated = *timeline;
        Util_CopyString(updated.name, sizeof(updated.name), ED.field_tl_name);
        Util_CopyString(updated.export.fps, sizeof(updated.export.fps), ED.field_fps);
        bool parsed = Util_ParseInt(ED.field_width, &updated.export.width) && Util_ParseInt(ED.field_height, &updated.export.height) &&
                      Util_ParseInt(ED.field_crf, &updated.export.crf);
        GUI_CTX.temp->control_focus_ptr = NULL;
        if (!parsed) SetStatus(true, "Width, height and CRF must be numbers");
        else if (!Ffmpeg_ValidateExportSettings(&updated.export)) SetStatus(true, "%s", Error_Get());
        else {
            *timeline = updated;
            if (Timeline_Save(&ED.project, timeline)) { AfterEdit(); SetStatus(false, "Saved compositor settings"); }
            else SetStatus(true, "%s", Error_Get());
        }
    }
    if (InspectorButton("Export...", EGUI_ThemeColor_Abstractica)) ED.action = EAction_Export;
    DrawTrackList(timeline);
    GridRow(6);
    if (InspectorButton("New compositor...", EGUI_ThemeColor_Gray)) ED.action = EAction_NewTimeline;
}

// Tabs in workflow order; ED.inspector picks the tab, so a selection elsewhere switches it.
// The inspector scrolls as a imKairos window: a tab lays out on an area as tall as it needs and
// tells the tab view (through the grid) how tall it was; the window shows the scrollbar.
static Rectangle InspectorArea(void)
{
    Rectangle area = TabArea();
    area.height = 100000;   // Nothing is taken from the bottom: contents end where they end
    return area;
}

// A tab lays out on the grid from the top of its area; the tab view reads the height it used.
static void InspectorBegin(void)
{
    GUI_GridReset(InspectorArea());
}

static void InspectorEnd(void)
{
    GUI_CTX.temp->grid.used_height = GridUsed() + 8 * Scale();
}

static void InspectorTab_Media(void)    { InspectorBegin(); DrawMediaInspector();    InspectorEnd(); }
static void InspectorTab_Block(void)    { InspectorBegin(); DrawBlockInspector();    InspectorEnd(); }
static void InspectorTab_Timeline(void) { InspectorBegin(); DrawTimelineInspector(); InspectorEnd(); }

// Returns the height of the contents (the window scrolls when they are taller than it).
static float DrawInspector(Rectangle area, GUI_Window *window)
{
    static const GUI_Tab tab_list[] = {
        { "1 Media", NULL, InspectorTab_Media },
        { "2 Block", NULL, InspectorTab_Block },
        { "3 Compositor", NULL, InspectorTab_Timeline },
    };
    static const EInspector tabs_order[] = { EInspector_Media, EInspector_Block, EInspector_Timeline };
    static int selected = 0;
    static GUI_Tabs tabs = { &selected, 3, tab_list, 0, 0 };
    for (int i = 0; i < 3; i++) {
        if (ED.inspector == tabs_order[i]) selected = i;
    }
    area.y -= window->scroll_offset;
    DrawTabView(area, &tabs);
    ED.inspector = tabs_order[selected];
    return FloatMax(area.height, tabs.height);
}
// < INSPECTOR PANEL

// > TOOLBAR
// Zoom level as an editor reads it: pixels per frame when frames can be aimed at, else ms per pixel.
static const char *ZoomText(void)
{
    double px_per_frame = Snap_FrameMs(CurrentTimeline()) * ED.px_per_ms;
    double ms_per_px = 1.0 / ED.px_per_ms;
    if (px_per_frame >= 2.0) return TextFormat("%.0f px/frame", px_per_frame);
    if (ms_per_px < 1000.0)  return TextFormat("1 px = %.0f ms", ms_per_px);
    return TextFormat("1 px = %.1f s", ms_per_px / 1000.0);
}

// The toolbar is a row of fine cells (TOOL_CELL px): a button takes the cells its text needs, as
// imKairos' controls draw it (scale 1).
#define TOOL_CELL 20.0f

static int ToolCells(const char *text)
{
    return (int)ceilf((GUI_MeasureText(text, EDITOR_FONT, Scale()).x + 24 * Scale()) / (TOOL_CELL * Scale()));
}

static bool ToolButton(const char *text, EGUI_ThemeColor color)
{
    return GUI_Button(GUI_MakeBoxColor(GridNextCells(ToolCells(text)), color), text, NULL);
}

static void DrawToolbar(Rectangle bar)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(bar, colors.bg_color_2);
    GUI_DrawState saved = GridBegin(bar);
    GUI_GridForXY(TOOL_CELL * Scale(), bar.height, 0);
    // Clip tools only: blocks are made in a player (step 2), not here. Keys in the labels.
    if (ToolButton("Split clip (X)", EGUI_ThemeColor_Gray))       ED.action = EAction_Split;
    if (ToolButton("Remove clip (Del)", EGUI_ThemeColor_Gray))    ED.action = EAction_RemoveEntry;
    if (ToolButton("Dup. clip (Ctrl+J)", EGUI_ThemeColor_Gray))   ED.action = EAction_DuplicateEntry;
    if (ToolButton("Zoom -", EGUI_ThemeColor_Gray))               ED.action = EAction_ZoomOut;
    if (ToolButton("Zoom +", EGUI_ThemeColor_Gray))               ED.action = EAction_ZoomIn;
    if (ToolButton("Fit (F)", EGUI_ThemeColor_Gray))              ED.action = EAction_ZoomFit;
    if (ToolButton("+ Track", EGUI_ThemeColor_Gray))              ED.action = EAction_AddTrack;
    GUI_GridNextX();      // A gap before the view settings
    if (ToolButton(ED.ws.snap ? "Snap: on (N)" : "Snap: off (N)", ED.ws.snap ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray)) ED.action = EAction_ToggleSnap;
    if (ToolButton(TextFormat("Grid: %s (G)", Ws_GridName(ED.ws.grid)), ED.ws.grid != EWs_Grid_Off ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray)) ED.action = EAction_CycleGrid;
    if (ToolButton(ED.ws.ruler_frames ? "Ruler: frames (T)" : "Ruler: time (T)", EGUI_ThemeColor_Gray)) ED.action = EAction_ToggleRuler;
    const char *zoom = ZoomText();
    Rectangle rest = GUI_GridAt(0, 0);
    GridEnd(saved);
    Label(zoom, (Vector2){ rest.x + 10 * Scale(), bar.y + 2 }, colors.tx_color_1, TEXT_NORMAL);
    float used_end = rest.x + LabelWidth(zoom, TEXT_NORMAL) + 20 * Scale();
    Timeline *timeline = CurrentTimeline();
    if (timeline != NULL) {
        const char *text = TextFormat("Compositor: %s  \"%s\"", timeline->id, timeline->name);
        float x = bar.x + bar.width - LabelWidth(text, TEXT_NORMAL) - 12;
        if (x > used_end) Label(text, (Vector2){ x, bar.y + 2 }, SKYBLUE, TEXT_NORMAL);
    }
}
// < TOOLBAR

// > TIMELINE PANEL
static float TimeToX(Rectangle area, int64_t ms)
{
    return (float)((double)area.x + ((double)ms - ED.scroll_ms) * ED.px_per_ms);
}

// Timeline time under `x` in whole ms; negative left of the start (XToTime clamps it).
static int64_t XToTimeRaw(Rectangle area, float x)
{
    return (int64_t)llround(ED.scroll_ms + (double)(x - area.x) / ED.px_per_ms);
}

static int64_t XToTime(Rectangle area, float x)
{
    int64_t ms = XToTimeRaw(area, x);
    return ms < 0 ? 0 : ms;
}

// Track lanes of a layered compositor: one per track, in priority order.
static Rectangle LaneRect(Rectangle lanes, int count, int index)
{
    float height = lanes.height / (float)(count > 0 ? count : 1);
    return (Rectangle){ lanes.x, lanes.y + height * (float)index, lanes.width, height - 2 };
}

static int LaneAt(Rectangle lanes, int count, float y)
{
    if (y < lanes.y || y >= lanes.y + lanes.height || count <= 0) return -1;
    int index = (int)((y - lanes.y) / (lanes.height / (float)count));
    return index < count ? index : count - 1;
}

// "01:23.480 f 2504": a time and the frame shown then at the export fps.
static void FormatPosition(char *out, size_t size, int64_t ms)
{
    if (ms < 0) ms = 0;
    long long frame = (long long)Snap_GridIndex(ms, Snap_FrameMs(CurrentTimeline()));
    snprintf(out, size, "%02lld:%02lld.%03lld f %lld", (long long)(ms / 60000), (long long)((ms / 1000) % 60), (long long)(ms % 1000), frame);
}

// Insertion index for a drop at time `ms` (before the entry whose middle is after it).
static int DropIndex(Timeline *timeline, int64_t ms)
{
    int64_t start = 0;
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(&ED.project, timeline->entries[i]);
        int64_t duration = block != NULL ? Block_Duration(block) : 0;
        if (ms < start + duration / 2) return i;
        start += duration;
    }
    return timeline->entry_count;
}

// Seeks the timeline's player, switching it to the timeline first when it shows something else.
static void SeekTimeline(int64_t ms)
{
    ED.playhead_ms = ms;
    Editor_Win *player = TimelineWindowPlayer(true);
    if (player == NULL) return;
    Timeline *timeline = CurrentTimeline();
    if (!PlayerShowsTimeline(player) && timeline != NULL) PlayerWin_SetSource(player, ESource_Timeline, timeline->id, ms);
    else Player_Seek(player->player, ms);
}

// Scrolls the compositor so `ms` is in view (a quarter from the left when it was not).
static void RevealTime(int64_t ms)
{
    Rectangle area = ED.timeline_area;
    float x = TimeToX(area, ms);
    if (area.width <= 0 || (x >= area.x && x <= area.x + area.width)) return;
    ED.scroll_ms = (double)ms - area.width * 0.25 / ED.px_per_ms;
    if (ED.scroll_ms < 0) ED.scroll_ms = 0;
}

// > SNAP
// Grids in use: the chosen grid, and the frame lines once a frame is wide enough to aim at.
static int SnapGrids(double *out)
{
    double frame_ms = Snap_FrameMs(CurrentTimeline());
    int count = 0;
    if (ED.ws.grid == EWs_Grid_Second)     out[count++] = 1000.0;
    if (ED.ws.grid == EWs_Grid_HalfSecond) out[count++] = 500.0;
    if (ED.ws.grid == EWs_Grid_Frame || frame_ms * ED.px_per_ms >= EDITOR_FRAME_SNAP_PX * Scale()) out[count++] = frame_ms;
    return count;
}

// Alt held while dragging: no snap for this drag (Shift too, for desktops that take Alt+drag).
static bool NoSnapHeld(void)
{
    return IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT) || IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
}

static bool IsEditDrag(EDrag drag)
{
    return drag == EDrag_Clip || drag == EDrag_ClipFadeIn || drag == EDrag_ClipFadeOut || drag == EDrag_ClipTrimStart ||
           drag == EDrag_ClipTrimEnd || drag == EDrag_TrimStart || drag == EDrag_TrimEnd || drag == EDrag_Entry ||
           drag == EDrag_LibraryBlock || drag == EDrag_Playhead;
}

// Targets for this frame: every clip edge but the edited clip's, the playhead (unless it is what
// is dragged), the A/B marks and the timeline start. O(clips), so rebuilt every frame.
static void BuildSnapTargets(Timeline *timeline)
{
    Snap_Clear(&ED.snap);
    int skip_track = -1, skip_index = -1;
    bool clip_drag = ED.drag == EDrag_Clip || ED.drag == EDrag_ClipPending || ED.drag == EDrag_ClipFadeIn || ED.drag == EDrag_ClipFadeOut ||
                     ED.drag == EDrag_ClipTrimStart || ED.drag == EDrag_ClipTrimEnd;
    if (clip_drag) {
        skip_track = Timeline_FindTrack(timeline, ED.clip_track);
        skip_index = ED.clip_index;
    }
    if (ED.drag == EDrag_TrimStart || ED.drag == EDrag_TrimEnd) {
        skip_track = Timeline_MainTrack(timeline);
        skip_index = ED.drag_entry;
    }
    Snap_AddTimelineEdges(&ED.snap, &ED.project, timeline, skip_track, skip_index);
    if (ED.drag != EDrag_Playhead) Snap_Add(&ED.snap, ED.playhead_ms);
    Snap_Add(&ED.snap, ED.mark_a);      // -1 (unset) is ignored
    Snap_Add(&ED.snap, ED.mark_b);
    Snap_Add(&ED.snap, 0);
}

// The shift that puts the dragged edges where they go: with snap on, on the nearest target or
// grid line within EDITOR_SNAP_PX; otherwise exact to the mouse (whole ms, or whole frames with
// the ruler in frames). An edge that ends exactly on a target sets this frame's guide.
static int64_t SnapEdges(const int64_t *edges, int count)
{
    int64_t shift = 0;
    double grids[3];
    int grid_count = SnapGrids(grids);
    int64_t threshold = (int64_t)(EDITOR_SNAP_PX * Scale() / ED.px_per_ms);
    Snap_Match match;
    if (ED.ws.snap && !NoSnapHeld() && Snap_Find(&ED.snap, grids, grid_count, edges, count, threshold, &match)) {
        shift = match.shift;
    } else if (ED.ws.ruler_frames) {
        shift = Snap_GridNearest(edges[0], Snap_FrameMs(CurrentTimeline())) - edges[0];
    }
    for (int i = 0; i < count; i++) {
        if (Snap_Count(&ED.snap, edges[i] + shift) > 0) ED.guide_ms = edges[i] + shift;
    }
    return shift;
}

// The position label next to the cursor (drawn at the end of DrawTimeline, on top).
static void SetDragLabel(bool refused, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(ED.drag_label, sizeof(ED.drag_label), fmt, args);
    va_end(args);
    ED.drag_refused = refused;
}

// "01:23.480 f 2504 .. 01:27.680 f 2630  len 4.200 s  (+0.320 s)" and a note (a refusal, a limit).
static void SetRangeLabel(int64_t start, int64_t end, int64_t delta, bool refused, const char *note)
{
    char from[48], to[48];
    FormatPosition(from, sizeof(from), start);
    FormatPosition(to, sizeof(to), end);
    SetDragLabel(refused, "%s .. %s  len %.3f s  (%+.3f s)%s%s", from, to, (double)(end - start) / 1000.0, (double)delta / 1000.0,
                 note != NULL && note[0] ? "  " : "", note != NULL ? note : "");
}

static void DrawDragLabel(void)
{
    if (ED.drag_label[0] == '\0') return;
    Vector2 mouse = GetMousePosition();
    float width = LabelWidth(ED.drag_label, TEXT_NORMAL) + 14 * Scale(), height = 20 * Scale();
    Rectangle box = { mouse.x + 24 * Scale(), mouse.y + 22 * Scale(), width, height };
    if (box.x + width > (float)GetScreenWidth()) box.x = mouse.x - width - 8 * Scale();
    if (box.x < 0) box.x = 0;
    Color edge = ED.drag_refused ? RED : GOLD;
    DrawRectangleRec(box, ColorAlpha(ED.drag_refused ? MAROON : BLACK, 0.88f));
    DrawRectangleLinesEx(box, 1, edge);
    Label(ED.drag_label, (Vector2){ box.x + 7 * Scale(), box.y }, ED.drag_refused ? (Color){ 255, 190, 180, 255 } : GOLD, TEXT_NORMAL);
}

// Grid lines over the lanes (faint), when a grid is chosen and its lines are a few pixels apart.
static void DrawGridLines(Rectangle area)
{
    double step = ED.ws.grid == EWs_Grid_Second ? 1000.0 : ED.ws.grid == EWs_Grid_HalfSecond ? 500.0 :
                  ED.ws.grid == EWs_Grid_Frame ? Snap_FrameMs(CurrentTimeline()) : 0.0;
    if (step <= 0 || step * ED.px_per_ms < 4 * Scale()) return;
    Color line = ColorAlpha(Colors().tx_color_1, ED.ws.snap ? 0.22f : 0.1f);
    int64_t last = Snap_GridIndex(XToTime(area, area.x + area.width), step) + 1;
    for (int64_t k = Snap_GridIndex(XToTime(area, area.x), step); k <= last; k++) {
        float x = TimeToX(area, Snap_GridTime(k, step));
        if (x >= area.x) DrawRectangleRec((Rectangle){ x, area.y, 1, area.height }, line);
    }
}

// Alignment guide: a vertical line at `ms` through the ruler and every lane, and a mark on each
// clip edge that is on it. Strong while dragging, faint for hover.
static void DrawGuide(Timeline *timeline, Rectangle ruler, Rectangle main_lane, Rectangle lanes, bool layered, int64_t ms, float alpha)
{
    float x = TimeToX(lanes, ms);
    Color color = ColorAlpha((Color){ 80, 220, 255, 255 }, alpha);
    DrawRectangleRec((Rectangle){ x - 0.5f, ruler.y, 1.5f, lanes.y + lanes.height - ruler.y }, color);
    float mark = 4 * Scale();
    int64_t start = 0;
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(&ED.project, timeline->entries[i]);
        int64_t end = start + (block != NULL ? Block_Duration(block) : 0);
        if (start == ms || end == ms) DrawRectangleRec((Rectangle){ x - mark / 2, main_lane.y, mark, main_lane.height }, color);
        start = end;
    }
    for (int t = 0; layered && t < timeline->track_count; t++) {
        const Timeline_Track *track = &timeline->tracks[t];
        Rectangle lane = LaneRect(lanes, timeline->track_count, t);
        for (int c = 0; c < track->clip_count; c++) {
            if (track->clips[c].start_ms != ms && Timeline_ClipEnd(&ED.project, &track->clips[c]) != ms) continue;
            DrawRectangleRec((Rectangle){ x - mark / 2, lane.y, mark, lane.height }, color);
        }
    }
}
// < SNAP

// The strip with the times: the only place where the mouse moves the playhead. Labels in time
// or in frames of the export fps (ruler toggle), about 90 px apart.
static void DrawRuler(Rectangle ruler, bool hot)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(ruler, hot ? ColorBrightness(colors.bg_color_1, 0.12f) : colors.bg_color_1);
    DrawRectangleRec((Rectangle){ ruler.x, ruler.y + ruler.height - 1, ruler.width, 1 }, colors.tx_color_1);
    Color tick = colors.tx_color_1, minor_tick = ColorAlpha(colors.tx_color_1, 0.5f);
    float label_y = ruler.y - 1 * Scale(), major_y = ruler.y + ruler.height * 0.55f, minor_y = ruler.y + ruler.height * 0.78f;
    int64_t first_ms = XToTime(ruler, ruler.x), last_ms = XToTime(ruler, ruler.x + ruler.width) + 1;
    if (ED.ws.ruler_frames) {
        double frame_ms = Snap_FrameMs(CurrentTimeline());
        float frame_px = (float)(frame_ms * ED.px_per_ms);
        static const int64_t steps[] = { 1, 2, 5, 10, 25, 50, 100, 250, 500, 1000, 2500, 5000, 10000, 25000, 50000, 100000, 250000, 500000 };
        int64_t step = steps[0];
        for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            step = steps[i];
            if ((float)step * frame_px >= 90 * Scale()) break;
        }
        int64_t first = Snap_GridIndex(first_ms, frame_ms), last = Snap_GridIndex(last_ms, frame_ms) + 1;
        // Every frame gets a tick once frames are 6 px apart; otherwise a fifth of the label step.
        int64_t minor = frame_px >= 6 ? 1 : (step / 5 > 0 ? step / 5 : step);
        if ((float)minor * frame_px >= 6) {
            for (int64_t k = (first / minor) * minor; k <= last; k += minor) {
                float x = TimeToX(ruler, Snap_GridTime(k, frame_ms));
                if (x >= ruler.x) DrawLine((int)x, (int)minor_y, (int)x, (int)(ruler.y + ruler.height), minor_tick);
            }
        }
        for (int64_t k = (first / step) * step; k <= last; k += step) {
            float x = TimeToX(ruler, Snap_GridTime(k, frame_ms));
            if (x < ruler.x) continue;
            DrawLine((int)x, (int)major_y, (int)x, (int)(ruler.y + ruler.height), tick);
            Label(TextFormat("f %lld", (long long)k), (Vector2){ x + 3, label_y }, colors.tx_color_0, TEXT_SMALL);
        }
        return;
    }
    static const int64_t steps[] = { 1, 2, 5, 10, 20, 50, 100, 250, 500, 1000, 2000, 5000, 10000, 15000, 30000,
                                     60000, 120000, 300000, 600000, 1800000, 3600000 };
    int64_t step = steps[0];
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        step = steps[i];
        if ((float)step * ED.px_per_ms >= 90 * Scale()) break;
    }
    // Minor ticks between labels
    int64_t minor = step / 5 > 0 ? step / 5 : 1;
    if ((float)minor * ED.px_per_ms >= 6) {
        for (int64_t t = (first_ms / minor) * minor; t <= last_ms; t += minor) {
            float x = TimeToX(ruler, t);
            if (x >= ruler.x) DrawLine((int)x, (int)minor_y, (int)x, (int)(ruler.y + ruler.height), minor_tick);
        }
    }
    for (int64_t t = (first_ms / step) * step; t <= last_ms; t += step) {
        float x = TimeToX(ruler, t);
        if (x < ruler.x) continue;
        DrawLine((int)x, (int)major_y, (int)x, (int)(ruler.y + ruler.height), tick);
        const char *text = step < 100  ? TextFormat("%.3fs", (double)t / 1000.0) :
                           step < 1000 ? TextFormat("%.2fs", (double)t / 1000.0) :
                           t >= 3600000 ? TextFormat("%lld:%02lld:%02lld", (long long)(t / 3600000), (long long)((t / 60000) % 60), (long long)((t / 1000) % 60)) :
                           t >= 60000 ? TextFormat("%lld:%02lld", (long long)(t / 60000), (long long)((t / 1000) % 60)) :
                                        TextFormat("%llds", (long long)(t / 1000));
        Label(text, (Vector2){ x + 3, label_y }, colors.tx_color_0, TEXT_SMALL);
    }
}

static void ApplyTrimDrag(Timeline *timeline)
{
    if (ED.drag_entry < 0 || ED.drag_entry >= timeline->entry_count || ED.drag_delta_ms == 0) return;
    Block *block = Block_Find(&ED.project, timeline->entries[ED.drag_entry]);
    if (block == NULL) return;
    int64_t start = block->start_ms, end = block->end_ms;
    if (ED.drag == EDrag_TrimStart) start += ED.drag_delta_ms;
    else                            end   += ED.drag_delta_ms;
    if (!Timeline_TrimEntry(&ED.project, timeline, ED.drag_entry, start, end)) { SetStatus(true, "Trim: %s", Error_Get()); return; }
    AfterEdit();
    SelectEntry(ED.drag_entry);
    SetStatus(false, "Trimmed entry %d to %lld..%lld ms", ED.drag_entry + 1, (long long)start, (long long)end);
}

// Clamps a trim delta so the block stays inside its media and keeps a minimum length.
static int64_t ClampTrimDelta(Block *block, int64_t delta)
{
    Media *media = Media_Find(&ED.project, block->media_id);
    int64_t media_end = media != NULL && media->duration_ms > 0 ? media->duration_ms : block->end_ms;
    if (ED.drag == EDrag_TrimStart) {
        int64_t start = block->start_ms + delta;
        if (start < 0) start = 0;
        if (start > block->end_ms - EDITOR_MIN_BLOCK_MS) start = block->end_ms - EDITOR_MIN_BLOCK_MS;
        return start - block->start_ms;
    }
    int64_t end = block->end_ms + delta;
    if (end > media_end) end = media_end;
    if (end < block->start_ms + EDITOR_MIN_BLOCK_MS) end = block->start_ms + EDITOR_MIN_BLOCK_MS;
    return end - block->end_ms;
}

// Trim of a main track entry in progress: the dragged edge snapped, the delta clamped to the media.
static void UpdateTrimDrag(Timeline *timeline, Rectangle track)
{
    Block *block = ED.drag_entry < timeline->entry_count ? Block_Find(&ED.project, timeline->entries[ED.drag_entry]) : NULL;
    if (block == NULL) return;
    if (!ED.drag_moved) { ED.drag_delta_ms = 0; return; }
    int64_t entry_start = Timeline_EntryStart(&ED.project, timeline, ED.drag_entry);
    int64_t edge = ED.drag == EDrag_TrimStart ? entry_start : entry_start + Block_Duration(block);
    int64_t moved = edge + XToTimeRaw(track, GetMousePosition().x) - XToTimeRaw(track, ED.drag_start.x);
    moved += SnapEdges(&moved, 1);
    ED.drag_delta_ms = ClampTrimDelta(block, moved - edge);
    bool limited = ED.drag_delta_ms != moved - edge;
    int64_t start = block->start_ms, end = block->end_ms;
    if (ED.drag == EDrag_TrimStart) start += ED.drag_delta_ms;
    else                            end   += ED.drag_delta_ms;
    char from[48], to[48];
    FormatPosition(from, sizeof(from), start);
    FormatPosition(to, sizeof(to), end);
    SetDragLabel(false, "'%s' source %s .. %s  len %.3f s  (%+.3f s)%s", block->id, from, to, (double)(end - start) / 1000.0,
                 (double)ED.drag_delta_ms / 1000.0, limited ? "  limit: media / minimum length" : "");
}

// > TRACK LANES
// Where a clip dragged over the lanes lands: snapped start, the lane under the mouse, and
// whether the engine would take it there (so the ghost turns red before the release).
typedef struct {
    int     lane;           // Track index (-1: not over a track lane)
    int64_t start_ms;
    int64_t length_ms;
    bool    fits;
    char    reason[256];    // Why it does not fit
} Placement;

// `grab_ms`: where the clip is held, from its start. `source`/`skip`: the track and index of the
// clip being moved (-1 for a block from the library). Above or below the lanes it keeps its track.
static Placement PlaceOnLane(Timeline *timeline, Rectangle lanes, Vector2 mouse, int64_t grab_ms, int64_t length_ms, int source, int skip)
{
    Placement place = { .lane = LaneAt(lanes, timeline->track_count, mouse.y), .length_ms = length_ms };
    if (place.lane < 0) place.lane = source;
    int64_t start = XToTimeRaw(lanes, mouse.x) - grab_ms;
    int64_t edges[2] = { start, start + length_ms };
    start += SnapEdges(edges, 2);
    place.start_ms = start > 0 ? start : 0;
    if (place.lane < 0) {
        Util_CopyString(place.reason, sizeof(place.reason), "drop it on a track lane");
        return place;
    }
    place.fits = Timeline_ClipFitsAt(&ED.project, timeline, place.lane, place.lane == source ? skip : -1, place.start_ms, length_ms);
    if (!place.fits) Util_CopyString(place.reason, sizeof(place.reason), Error_Get());
    return place;
}

static void DrawPlacement(Rectangle lanes, int lane_count, const Placement *place)
{
    if (place->lane < 0) return;
    Rectangle lane = LaneRect(lanes, lane_count, place->lane);
    Rectangle ghost = { TimeToX(lanes, place->start_ms), lane.y, FloatMax(4, (float)place->length_ms * ED.px_per_ms), lane.height };
    Color color = place->fits ? GOLD : RED;
    DrawRectangleRec(ghost, ColorAlpha(color, 0.22f));
    DrawRectangleLinesEx(ghost, 2, color);
}

// Releasing a clip move: one engine call (another track keeps its fades and gain).
static bool ApplyClipMove(Timeline *timeline, int source, const Placement *place)
{
    if (!place->fits) { SetStatus(true, "Not moved: %s", place->reason); return false; }
    const Timeline_Clip *clip = &timeline->tracks[source].clips[ED.clip_index];
    if (place->lane == source && place->start_ms == clip->start_ms) return false;
    char from[ID_LEN], to[ID_LEN], block[ID_LEN], at[48];
    Util_CopyString(from, sizeof(from), timeline->tracks[source].id);
    Util_CopyString(to, sizeof(to), timeline->tracks[place->lane].id);
    Util_CopyString(block, sizeof(block), clip->block);
    int index = Timeline_MoveClipToTrack(&ED.project, timeline, from, ED.clip_index, to, place->start_ms);
    if (index < 0) { SetStatus(true, "Not moved: %s", Error_Get()); return false; }
    AfterEdit();
    Util_CopyString(ED.clip_track, sizeof(ED.clip_track), to);
    ED.clip_index = index;
    FormatPosition(at, sizeof(at), place->start_ms);
    SetStatus(false, "Moved '%s' to track '%s' at %s", block, to, at);
    return true;
}

// > CLIP EDITING
// What a track clip looks like while it is edited: start, source range and envelope, with the
// drag in progress applied (the engine is only called when the mouse is released).
typedef struct {
    int64_t start_ms;
    int64_t src_start;
    int64_t src_end;
    int64_t fade_in_ms;
    int64_t fade_out_ms;
    float   gain;
    const char *limit;      // What stopped the drag (a neighbour, the media), NULL = nothing
} ClipView;

static ClipView ClipViewOf(const Timeline_Clip *clip, const Block *block)
{
    return (ClipView){ clip->start_ms, block->start_ms, block->end_ms, clip->fade_in_ms, clip->fade_out_ms, clip->gain, NULL };
}

static int64_t ClipViewLength(const ClipView *view) { return view->src_end - view->src_start; }

// The selected clip with the current fade or trim drag applied: the dragged edge snapped, then
// kept inside its media and its neighbours on the track. Unchanged until the mouse really moved.
static ClipView ClipDragView(const Timeline_Track *track, int index, const Block *block, Rectangle lanes)
{
    const Timeline_Clip *clip = &track->clips[index];
    ClipView view = ClipViewOf(clip, block);
    if (!ED.drag_moved) return view;
    Vector2 mouse = GetMousePosition();
    int64_t length = ClipViewLength(&view);
    if (ED.drag == EDrag_ClipFadeIn || ED.drag == EDrag_ClipFadeOut) {
        int64_t edge = XToTimeRaw(lanes, mouse.x);
        edge += SnapEdges(&edge, 1);
        int64_t at = edge - view.start_ms;
        int64_t no_fade = (int64_t)(4 * Scale() / ED.px_per_ms);       // Near the edge: no fade
        if (ED.drag == EDrag_ClipFadeIn) {
            int64_t fade = at < no_fade ? 0 : at;
            view.fade_in_ms = fade < length - view.fade_out_ms ? fade : length - view.fade_out_ms;
        } else {
            int64_t fade = length - at < no_fade ? 0 : length - at;
            if (fade < 0) fade = 0;
            view.fade_out_ms = fade < length - view.fade_in_ms ? fade : length - view.fade_in_ms;
        }
        return view;
    }
    int64_t delta = XToTimeRaw(lanes, mouse.x) - XToTimeRaw(lanes, ED.drag_start.x);
    int64_t previous_end = index > 0 ? Timeline_ClipEnd(&ED.project, &track->clips[index - 1]) : 0;
    int64_t next_start   = index + 1 < track->clip_count ? track->clips[index + 1].start_ms : INT64_MAX / 2;
    if (ED.drag == EDrag_ClipTrimStart) {
        int64_t edge = view.start_ms + delta;
        edge += SnapEdges(&edge, 1);
        int64_t src = view.src_start + (edge - view.start_ms);
        int64_t lowest = view.src_start - (view.start_ms - previous_end);
        if (src < lowest) { src = lowest; view.limit = index > 0 ? "limit: the clip before" : "limit: timeline start"; }
        if (src < 0) { src = 0; view.limit = "limit: media start"; }
        if (src > view.src_end - EDITOR_MIN_BLOCK_MS) { src = view.src_end - EDITOR_MIN_BLOCK_MS; view.limit = "limit: minimum length"; }
        view.start_ms += src - view.src_start;
        view.src_start = src;
    } else if (ED.drag == EDrag_ClipTrimEnd) {
        Media *media = Media_Find(&ED.project, block->media_id);
        int64_t edge = view.start_ms + length + delta;
        edge += SnapEdges(&edge, 1);
        int64_t src = view.src_end + (edge - (view.start_ms + length));
        int64_t highest = view.src_end + (next_start - (view.start_ms + length));
        if (src > highest) { src = highest; view.limit = "limit: the clip after"; }
        if (media != NULL && media->duration_ms > 0 && src > media->duration_ms) { src = media->duration_ms; view.limit = "limit: media end"; }
        if (src < view.src_start + EDITOR_MIN_BLOCK_MS) { src = view.src_start + EDITOR_MIN_BLOCK_MS; view.limit = "limit: minimum length"; }
        view.src_end = src;
    }
    length = ClipViewLength(&view);
    if (view.fade_in_ms > length) view.fade_in_ms = length;
    if (view.fade_in_ms + view.fade_out_ms > length) view.fade_out_ms = length - view.fade_in_ms;
    return view;
}

// The label of a fade or trim drag: where the dragged point is, in time and frames.
static void SetClipDragLabel(const ClipView *view, const Timeline_Clip *clip, int64_t clip_end)
{
    char at[48];
    int64_t end = view->start_ms + ClipViewLength(view);
    if (ED.drag == EDrag_ClipFadeIn || ED.drag == EDrag_ClipFadeOut) {
        bool in = ED.drag == EDrag_ClipFadeIn;
        int64_t fade = in ? view->fade_in_ms : view->fade_out_ms;
        FormatPosition(at, sizeof(at), in ? view->start_ms + fade : end - fade);
        SetDragLabel(false, "fade %s %.3f s  %s %s", in ? "in" : "out", (double)fade / 1000.0, in ? "full level at" : "from", at);
        return;
    }
    int64_t delta = ED.drag == EDrag_ClipTrimStart ? view->start_ms - clip->start_ms : end - clip_end;
    SetRangeLabel(view->start_ms, end, delta, false, view->limit);
}

// Gain of the clip's envelope at `offset_ms` from its start (fades and clip gain).
static float ClipEnvelopeAt(const ClipView *view, int64_t offset_ms)
{
    int64_t length = ClipViewLength(view);
    float gain = view->gain;
    if (view->fade_in_ms > 0 && offset_ms < view->fade_in_ms) gain *= (float)offset_ms / (float)view->fade_in_ms;
    if (view->fade_out_ms > 0 && length - offset_ms < view->fade_out_ms) gain *= (float)(length - offset_ms) / (float)view->fade_out_ms;
    return gain > 0 ? gain : 0;
}

// Bar height (0..1) for a linear amplitude, on a 48 dB scale so quiet voices stay visible.
static float WaveHeight(float amplitude)
{
    if (amplitude <= 0.0f) return 0;
    return ClampFloat(1.0f + 20.0f * log10f(amplitude) / 48.0f, 0, 1);
}

// raylib draws only counter-clockwise triangles: orders the vertices for it.
static void FillTriangle(Vector2 a, Vector2 b, Vector2 c, Color color)
{
    float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (cross < 0) DrawTriangle(a, b, c, color);
    else           DrawTriangle(a, c, b, color);
}

// Waveform of the sound as it will be heard (envelope applied), then the fades shaded.
static void DrawClipSound(Rectangle shape, Rectangle lane, Rectangle lanes, const ClipView *view, const Media *media, bool selected)
{
    const Peaks *peaks = Waves_Get(&ED.project, media);
    float x_from = FloatMax(shape.x, lanes.x), x_to = FloatMin(shape.x + shape.width, lanes.x + lanes.width);
    float middle = lane.y + lane.height * 0.5f, half = lane.height * 0.5f - 2;
    if (peaks != NULL) {
        double ms_per_px = 1.0 / ED.px_per_ms;
        for (float x = x_from; x < x_to; x += 1.0f) {
            int64_t offset = (int64_t)((double)(x - shape.x) * ms_per_px);
            int64_t src = view->src_start + offset;
            // At least one peak (10 ms) per pixel: zoomed in past it, neighbours repeat it.
            int peak = Peaks_Max(peaks, src, src + (int64_t)(ms_per_px > 10 ? ms_per_px : 10));
            float height = WaveHeight((float)peak / 255.0f * ClipEnvelopeAt(view, offset)) * half;
            if (height >= 0.5f) DrawRectangleRec((Rectangle){ x, middle - height, 1, height * 2 }, ColorAlpha(WHITE, 0.5f));
        }
    } else if (media != NULL && media->has_audio && !media->missing) {
        Label("waveform...", (Vector2){ x_from + 3, middle - 6 * Scale() }, ColorAlpha(WHITE, 0.5f), TEXT_SMALL);
    }
    float top = lane.y, bottom = lane.y + lane.height;
    float in_x  = shape.x + (float)view->fade_in_ms * ED.px_per_ms;
    float out_x = shape.x + shape.width - (float)view->fade_out_ms * ED.px_per_ms;
    Color shade = ColorAlpha(BLACK, 0.45f), line = selected ? GOLD : ColorAlpha(WHITE, 0.8f);
    if (view->fade_in_ms > 0) {
        FillTriangle((Vector2){ shape.x, top }, (Vector2){ in_x, top }, (Vector2){ shape.x, bottom }, shade);
        DrawLineEx((Vector2){ shape.x, bottom }, (Vector2){ in_x, top }, 2, line);
    }
    if (view->fade_out_ms > 0) {
        FillTriangle((Vector2){ out_x, top }, (Vector2){ shape.x + shape.width, top }, (Vector2){ shape.x + shape.width, bottom }, shade);
        DrawLineEx((Vector2){ out_x, top }, (Vector2){ shape.x + shape.width, bottom }, 2, line);
    }
}

// Fade handles: small squares on the top edge, where each fade reaches full level.
static Rectangle FadeHandle(Rectangle shape, Rectangle lane, int64_t fade_ms, bool fade_in)
{
    float size = 10 * Scale();
    float x = fade_in ? shape.x + (float)fade_ms * ED.px_per_ms : shape.x + shape.width - (float)fade_ms * ED.px_per_ms;
    return (Rectangle){ x - size / 2, lane.y, size, size };
}

// Releasing a fade or trim drag: the engine checks and saves it.
static void ApplyClipDrag(Timeline *timeline, const Timeline_Track *track, const ClipView *view, const Timeline_Clip *clip)
{
    char track_id[ID_LEN];
    Util_CopyString(track_id, sizeof(track_id), track->id);
    int index = ED.clip_index;
    bool ok, trim = ED.drag == EDrag_ClipTrimStart || ED.drag == EDrag_ClipTrimEnd;
    if (trim) {
        Block *block = Block_Find(&ED.project, clip->block);
        if (block != NULL && block->start_ms == view->src_start && block->end_ms == view->src_end) return;
        ok = Timeline_TrimClip(&ED.project, timeline, track_id, index, view->src_start, view->src_end);
    } else {
        if (clip->fade_in_ms == view->fade_in_ms && clip->fade_out_ms == view->fade_out_ms) return;
        ok = Timeline_SetClipEnvelope(&ED.project, timeline, track_id, index, view->fade_in_ms, view->fade_out_ms, view->gain);
    }
    if (!ok) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    if (trim) SetStatus(false, "Trimmed the clip to %.3f..%.3f s of its source", (double)view->src_start / 1000.0, (double)view->src_end / 1000.0);
    else      SetStatus(false, "Fade in %.3f s, fade out %.3f s", (double)view->fade_in_ms / 1000.0, (double)view->fade_out_ms / 1000.0);
}
// < CLIP EDITING

// A press on a track clip selects it and starts `drag` (pending move, fade or trim). It never
// moves the playhead; a double click on the selected clip puts the playhead at its start.
static void PressTrackClip(Timeline *timeline, int t, int c, Vector2 mouse, Rectangle lanes, EDrag drag)
{
    const Timeline_Clip *clip = &timeline->tracks[t].clips[c];
    Block *block = Block_Find(&ED.project, clip->block);
    bool again = strcmp(ED.clip_track, timeline->tracks[t].id) == 0 && ED.clip_index == c;
    ED.selected_entry = -1;
    Util_CopyString(ED.clip_track, sizeof(ED.clip_track), timeline->tracks[t].id);
    ED.clip_index    = c;
    ED.clip_grab_ms  = XToTime(lanes, mouse.x) - clip->start_ms;
    ED.drag_start    = mouse;
    ED.drag_moved    = false;
    ED.drag_delta_ms = 0;
    ED.drag          = drag;
    ED.inspector     = EInspector_Timeline;     // The clip's fades and gain are there
    if (block != NULL) {
        Util_CopyString(ED.selected_block, sizeof(ED.selected_block), block->id);
        Util_CopyString(ED.selected_media, sizeof(ED.selected_media), block->media_id);
    }
    if (again && GUI_IsDoubleClick()) {
        SeekTimeline(clip->start_ms);
        ED.drag = EDrag_None;
    }
}

// Clips of the layered tracks: click selects, drag moves in time or to another track (snapped,
// the ghost red where it cannot go), Delete removes (ActionRemoveEntry). The squares on a clip's
// top edge drag its fades; its left and right edges trim it (the sound stays in place). The
// main track's lane only gets its label here.
static void DrawTrackLanes(Rectangle lanes, Timeline *timeline, int main_track)
{
    GUI_ThemeColors colors = Colors();
    Vector2 mouse = GetMousePosition();
    bool over = WindowPointer(lanes);
    bool pressed = over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && ED.drag == EDrag_None;
    bool released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    int target_lane = LaneAt(lanes, timeline->track_count, mouse.y);
    bool hit_clip = false, resize_cursor = false;
    bool clip_drag = ED.drag == EDrag_ClipFadeIn || ED.drag == EDrag_ClipFadeOut || ED.drag == EDrag_ClipTrimStart || ED.drag == EDrag_ClipTrimEnd;

    for (int t = 0; t < timeline->track_count; t++) {
        Timeline_Track *track = &timeline->tracks[t];
        Rectangle lane = LaneRect(lanes, timeline->track_count, t);
        if (t != main_track) {
            DrawRectangleRec(lane, ColorAlpha(BLACK, track->muted ? 0.35f : 0.15f));
            for (int c = 0; c < track->clip_count; c++) {
                Timeline_Clip *clip = &track->clips[c];
                Block *block = Block_Find(&ED.project, clip->block);
                bool selected = strcmp(ED.clip_track, track->id) == 0 && ED.clip_index == c;
                ClipView view = block != NULL ? ClipViewOf(clip, block) : (ClipView){ clip->start_ms, 0, 0, 0, 0, 1, NULL };
                if (selected && clip_drag && block != NULL) view = ClipDragView(track, c, block, lanes);
                int64_t length = ClipViewLength(&view);
                Rectangle shape = { TimeToX(lanes, view.start_ms), lane.y, FloatMax(4, (float)length * ED.px_per_ms - 1), lane.height };
                if (shape.x > lanes.x + lanes.width || shape.x + shape.width < lanes.x) continue;
                Media *media = block != NULL ? Media_Find(&ED.project, block->media_id) : NULL;
                Color base = block == NULL ? MAROON : media != NULL && !media->has_video ? ColorBrightness(MediaColor(block->media_id), -0.4f) : MediaColor(block->media_id);
                DrawRectangleRec(shape, base);
                BeginScissorModeRect(RectIntersection(shape, lanes));
                if (block != NULL) DrawClipSound(shape, lane, lanes, &view, media, selected);
                const char *gain = view.gain != 1.0f ? TextFormat("  %s", VolumeDb(view.gain)) : "";
                Label(TextFormat("%s%s%s", clip->block, media != NULL && !media->has_video ? "  (audio)" : "", gain), (Vector2){ shape.x + 3, shape.y }, WHITE, TEXT_SMALL);
                EndScissorMode();
                BeginScissorModeRect((Rectangle){ lanes.x, lanes.y, lanes.width, lanes.height });
                DrawRectangleLinesEx(shape, selected ? 3 : 1, selected ? GOLD : ColorAlpha(BLACK, 0.6f));

                // Fade handles (selected or under the mouse) and trim edges.
                bool inside = over && CheckCollisionPointRec(mouse, shape);
                Rectangle in_handle = FadeHandle(shape, lane, view.fade_in_ms, true);
                Rectangle out_handle = FadeHandle(shape, lane, view.fade_out_ms, false);
                bool on_in = over && CheckCollisionPointRec(mouse, Inset(in_handle, -3));
                bool on_out = over && CheckCollisionPointRec(mouse, Inset(out_handle, -3)) && !on_in;
                bool below_handles = mouse.y > lane.y + in_handle.height + 3;
                bool wide = shape.width > 4 * EDITOR_TRIM_HANDLE;
                bool on_start = inside && wide && below_handles && mouse.x - shape.x <= EDITOR_TRIM_HANDLE;
                bool on_end = inside && wide && below_handles && shape.x + shape.width - mouse.x <= EDITOR_TRIM_HANDLE;
                if (block != NULL && (selected || inside || on_in || on_out)) {
                    DrawRectangleRec(in_handle, on_in ? GOLD : WHITE);
                    DrawRectangleRec(out_handle, on_out ? GOLD : WHITE);
                    DrawRectangleLinesEx(in_handle, 1, BLACK);
                    DrawRectangleLinesEx(out_handle, 1, BLACK);
                }
                if (ED.drag == EDrag_None && block != NULL && (on_in || on_out || on_start || on_end)) resize_cursor = true;
                if (ED.drag == EDrag_None && (on_start || on_end)) ED.hover_edge_ms = on_start ? view.start_ms : view.start_ms + length;
                if (pressed && block != NULL && (inside || on_in || on_out) && !hit_clip) {
                    hit_clip = true;
                    EDrag drag = on_in ? EDrag_ClipFadeIn : on_out ? EDrag_ClipFadeOut : on_start ? EDrag_ClipTrimStart :
                                 on_end ? EDrag_ClipTrimEnd : EDrag_ClipPending;
                    PressTrackClip(timeline, t, c, mouse, lanes, drag);
                }
                if (selected && clip_drag && block != NULL) {
                    resize_cursor = true;
                    SetClipDragLabel(&view, clip, Timeline_ClipEnd(&ED.project, clip));
                    if (released) {
                        ApplyClipDrag(timeline, track, &view, clip);
                        ED.drag = EDrag_None;
                        EndScissorMode();
                        return;         // The project changed: draw it next frame
                    }
                }
            }
        }
        // Label: priority number, name, mute.
        const char *label = TextFormat("%d %s%s", t + 1, track->name, track->muted ? " (muted)" : "");
        Rectangle tag = { lane.x + 2, lane.y + lane.height - 16 * Scale(), LabelWidth(label, TEXT_SMALL) + 8, 15 * Scale() };
        DrawRectangleRec(tag, ColorAlpha(colors.bg_color_2, 0.85f));
        Label(label, (Vector2){ tag.x + 4, tag.y }, t == main_track ? SKYBLUE : colors.tx_color_0, TEXT_SMALL);
    }
    if (resize_cursor) GUI_CTX.temp->cursor = EGUI_Cursor_Resize;
    if (clip_drag && released) ED.drag = EDrag_None;        // The clip went away meanwhile

    // Pressing an empty part of a track lane only clears the selection (the ruler moves the playhead).
    if (pressed && !hit_clip && target_lane >= 0 && target_lane != main_track) {
        ED.clip_track[0]  = '\0';
        ED.selected_entry = -1;
    }

    int source = Timeline_FindTrack(timeline, ED.clip_track);
    if (ED.drag == EDrag_ClipPending) {
        if (ED.drag_moved) ED.drag = EDrag_Clip;
        if (released) ED.drag = EDrag_None;
    } else if (ED.drag == EDrag_Clip && source >= 0 && ED.clip_index < timeline->tracks[source].clip_count) {
        const Timeline_Clip *clip = &timeline->tracks[source].clips[ED.clip_index];
        int64_t length = Timeline_ClipEnd(&ED.project, clip) - clip->start_ms;
        Placement place = PlaceOnLane(timeline, lanes, mouse, ED.clip_grab_ms, length, source, ED.clip_index);
        DrawPlacement(lanes, timeline->track_count, &place);
        const char *note = !place.fits ? place.reason : place.lane != source ? TextFormat("-> track '%s'", timeline->tracks[place.lane].name) : NULL;
        SetRangeLabel(place.start_ms, place.start_ms + length, place.start_ms - clip->start_ms, !place.fits, note);
        if (released) {
            ED.drag = EDrag_None;
            ApplyClipMove(timeline, source, &place);
        }
    } else if (ED.drag == EDrag_Clip) {
        ED.drag = EDrag_None;
    }
}
// < TRACK LANES

static void DrawTimeline(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(area, colors.bg_color_3);
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) return;
    int64_t total = Timeline_Duration(&ED.project, timeline);
    ED.guide_ms        = -1;
    ED.hover_edge_ms   = -1;
    ED.drag_label[0]   = '\0';
    ED.drag_refused    = false;

    GUI_GridReset(area);
    Rectangle ruler = GridRow(26 * Scale());
    area = GridRest(10 * Scale());
    Rectangle scrollbar = GridRow(10 * Scale());
    Rectangle track = Inset(area, 4);
    // Layered timelines: one lane per track in priority order (top covers the others). The main
    // sequence keeps the editing below in its own lane; DrawTrackLanes handles the other tracks.
    Rectangle lanes = track;
    int main_track = Timeline_MainTrack(timeline);
    bool layered = timeline->track_count > 1 && main_track >= 0;
    if (layered) track = LaneRect(lanes, timeline->track_count, main_track);
    ruler = (Rectangle){ track.x, ruler.y, track.width, ruler.height };
    Rectangle clip_area = { track.x, ruler.y, track.width, lanes.y + lanes.height - ruler.y };
    Rectangle lanes_area = { track.x, lanes.y, track.width, lanes.height };
    ED.lanes_area = lanes;
    if (timeline->entry_count == 0 && !layered) {
        ListHint(track, "Last step: drag blocks here (or select one and press Add to compositor).",
                 "Then Export > Export... to render the video.");
    }

    if (ED.fit_pending && track.width > 0) {
        ED.px_per_ms   = ClampFloat((track.width - 20) / (float)(total > 1000 ? total : 1000), EDITOR_MIN_PX_PER_MS, EDITOR_MAX_PX_PER_MS);
        ED.scroll_ms   = 0;
        ED.fit_pending = false;
    }
    if (ED.px_per_ms <= 0) ED.px_per_ms = 0.05f;

    ED.timeline_area = track;
    Vector2 mouse = GetMousePosition();
    bool over_ruler = WindowPointer(ruler);
    bool over_lanes = WindowPointer(clip_area);
    bool over_track = (layered ? WindowPointer(track) : over_lanes) && !over_ruler;
    bool pressed  = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    bool released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);

    // A/B of the timeline's player are the timeline marks.
    Editor_Win *player = TimelineWindowPlayer(false);
    Ws_Window *player_state = PlayerShowsTimeline(player) ? Win_State(player) : NULL;
    ED.mark_a = player_state != NULL ? player_state->player.a_ms : -1;
    ED.mark_b = player_state != NULL ? player_state->player.b_ms : -1;

    // Wheel: scroll in time (Shift: five times faster); Ctrl+wheel: zoom around the mouse.
    float wheel = GetMouseWheelMove();
    if (over_lanes && wheel != 0) {
        bool ctrl  = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
        bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
        if (ctrl) ZoomAround(wheel > 0 ? 1.25f : 0.8f, mouse.x, track);
        else      ED.scroll_ms -= wheel * (shift ? 400.0 : 80.0) / ED.px_per_ms;
    }
    double view_ms = track.width / ED.px_per_ms;
    double max_scroll = (double)total - view_ms * 0.5;
    if (ED.scroll_ms > max_scroll) ED.scroll_ms = max_scroll;
    if (ED.scroll_ms < 0) ED.scroll_ms = 0;

    // Drags of this frame, before drawing: where the playhead, a trimmed entry or a drop goes.
    if (ED.drag != EDrag_None && !ED.drag_moved && Vector2Distance(mouse, ED.drag_start) > EDITOR_DRAG_THRESHOLD) ED.drag_moved = true;
    if (over_ruler && pressed && ED.drag == EDrag_None) {
        ED.drag           = EDrag_Playhead;
        ED.drag_origin_ms = ED.playhead_ms;
        ED.drag_start     = mouse;
        ED.drag_moved     = false;
    }
    BuildSnapTargets(timeline);
    if (ED.drag == EDrag_Playhead) {
        int64_t target = XToTime(ruler, mouse.x);
        target += SnapEdges(&target, 1);
        target = Int64Clamp(target, 0, total);
        ED.playhead_ms = target;
        if (released || GetTime() - ED.last_scrub_seek > 0.08) { SeekTimeline(target); ED.last_scrub_seek = GetTime(); }
        char at[48];
        FormatPosition(at, sizeof(at), target);
        SetDragLabel(false, "%s", at);
        if (released) ED.drag = EDrag_None;
    }
    if (ED.drag == EDrag_TrimStart || ED.drag == EDrag_TrimEnd) UpdateTrimDrag(timeline, track);

    DrawRuler(ruler, over_ruler || ED.drag == EDrag_Playhead);

    // Entries
    BeginScissorModeRect(clip_area);
    DrawGridLines(lanes_area);
    int64_t start = 0;
    int hovered_entry = -1;
    bool hover_start_edge = false, hover_end_edge = false;
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(&ED.project, timeline->entries[i]);
        int64_t duration = block != NULL ? Block_Duration(block) : 0;
        float x0 = TimeToX(track, start);
        float x1 = TimeToX(track, start + duration);
        bool trimming_this = (ED.drag == EDrag_TrimStart || ED.drag == EDrag_TrimEnd) && ED.drag_entry == i;
        if (trimming_this && block != NULL) {
            if (ED.drag == EDrag_TrimStart) x0 += (float)ED.drag_delta_ms * ED.px_per_ms;
            else                            x1 += (float)ED.drag_delta_ms * ED.px_per_ms;
        }
        if (block == NULL) {
            Rectangle missing = { x0, track.y, 10 * Scale(), track.height };
            DrawRectangleRec(missing, RED);
            Label(TextFormat("missing: %s", timeline->entries[i]), (Vector2){ x0 + 12 * Scale(), track.y }, RED, TEXT_SMALL);
            start += duration;
            continue;
        }
        Rectangle shape = { x0, track.y, x1 - x0 - 1, track.height };
        bool visible = shape.x + shape.width >= track.x && shape.x <= track.x + track.width;
        bool selected = i == ED.selected_entry;
        if (visible) {
            Media *media = Media_Find(&ED.project, block->media_id);
            Color base = media != NULL && media->missing ? MAROON : MediaColor(block->media_id);
            DrawRectangleRec(shape, base);
            // Thumbnail of the first frame under the labels, as large as the entry allows.
            float label_h = 40 * Scale();
            float thumb_h = FloatMin(shape.height - label_h - 4, (shape.width - 6) * 9.0f / 16.0f);
            if (thumb_h > 16) {
                Texture2D *texture = Thumbs_Get(media, block->start_ms);
                if (texture != NULL) {
                    BeginScissorModeRect(RectIntersection(shape, track));
                    GUI_Image(*texture, (Rectangle){ shape.x + 3, shape.y + label_h, thumb_h * 16.0f / 9.0f, thumb_h });
                    EndScissorMode();
                    BeginScissorModeRect(clip_area);
                }
            }
            float text_x = shape.x + 3;
            BeginScissorModeRect(RectIntersection(shape, track));
            Label(block->name, (Vector2){ text_x, shape.y }, WHITE, TEXT_NORMAL);
            char length[32];
            FormatShort(length, sizeof(length), duration);
            Label(TextFormat("%s  %s", block->id, length), (Vector2){ text_x, shape.y + 18 * Scale() }, ColorAlpha(WHITE, 0.75f), TEXT_SMALL);
            EndScissorMode();
            BeginScissorModeRect(clip_area);
            DrawRectangleLinesEx(shape, selected ? 3 : 1, selected ? GOLD : ColorAlpha(BLACK, 0.6f));
        }
        if (over_track && CheckCollisionPointRec(mouse, shape)) {
            hovered_entry    = i;
            hover_start_edge = mouse.x - shape.x <= EDITOR_TRIM_HANDLE;
            hover_end_edge   = shape.x + shape.width - mouse.x <= EDITOR_TRIM_HANDLE;
            if (ED.drag == EDrag_None && (hover_start_edge || hover_end_edge)) ED.hover_edge_ms = hover_start_edge ? start : start + duration;
        }
        start += duration;
    }

    if (layered) {
        DrawTrackLanes(lanes, timeline, main_track);
        timeline = CurrentTimeline();       // A release there may have saved an edit
        if (timeline == NULL) { EndScissorMode(); return; }
        BeginScissorModeRect(clip_area);
    }

    // Drops: a reordered entry or a library block on the main track lands at an entry boundary
    // (ghost of its length there); a library block on another track lands where it is dropped.
    Placement drop = { .lane = -1 };
    int drop_lane = layered && WindowPointer(lanes) ? LaneAt(lanes, timeline->track_count, mouse.y) : -1;
    if (ED.drag == EDrag_LibraryBlock && drop_lane >= 0 && drop_lane != main_track) {
        Block *block = Block_Find(&ED.project, ED.drag_block);
        drop = PlaceOnLane(timeline, lanes, mouse, 0, block != NULL ? Block_Duration(block) : 0, -1, -1);
        DrawPlacement(lanes, timeline->track_count, &drop);
        SetRangeLabel(drop.start_ms, drop.start_ms + drop.length_ms, 0, !drop.fits, drop.fits ? TextFormat("-> track '%s'", timeline->tracks[drop.lane].name) : drop.reason);
    } else if ((ED.drag == EDrag_Entry || ED.drag == EDrag_LibraryBlock) && over_track) {
        int index = DropIndex(timeline, XToTime(track, mouse.x));
        const char *block_id = ED.drag == EDrag_Entry && ED.drag_entry < timeline->entry_count ? timeline->entries[ED.drag_entry] : ED.drag_block;
        Block *block = Block_Find(&ED.project, block_id);
        float x = TimeToX(track, Timeline_EntryStart(&ED.project, timeline, index));
        float width = FloatMax(4, (float)(block != NULL ? Block_Duration(block) : 0) * ED.px_per_ms);
        DrawRectangleRec((Rectangle){ x, track.y, width, track.height }, ColorAlpha(GOLD, 0.22f));
        DrawRectangleLinesEx((Rectangle){ x, track.y, width, track.height }, 2, GOLD);
        DrawRectangleRec((Rectangle){ x - 2, track.y - 4, 4, track.height + 8 }, GOLD);
        char at[48];
        FormatPosition(at, sizeof(at), Timeline_EntryStart(&ED.project, timeline, index));
        SetDragLabel(false, "main track position %d at %s", index + 1, at);
    }

    // Timeline IN/OUT marks
    if (ED.mark_a >= 0 || ED.mark_b >= 0) {
        int64_t in  = ED.mark_a >= 0 ? ED.mark_a : 0;
        int64_t out = ED.mark_b >= 0 ? ED.mark_b : total;
        float x0 = TimeToX(track, in), x1 = TimeToX(track, out);
        if (x1 > x0) {
            DrawRectangleRec((Rectangle){ x0, ruler.y, x1 - x0, ruler.height }, ColorAlpha(GOLD, 0.35f));
            DrawRectangleRec((Rectangle){ x0, track.y, x1 - x0, track.height }, ColorAlpha(GOLD, 0.18f));
        }
        if (ED.mark_a >= 0) DrawRectangleRec((Rectangle){ x0 - 1, ruler.y, 2, lanes.y + lanes.height - ruler.y }, GOLD);
        if (ED.mark_b >= 0) DrawRectangleRec((Rectangle){ x1 - 1, ruler.y, 2, lanes.y + lanes.height - ruler.y }, GOLD);
    }

    // Alignment guides: strong for the dragged edge, faint where a hovered edge lines up.
    if (ED.guide_ms >= 0 && ED.drag != EDrag_None) DrawGuide(timeline, ruler, track, lanes, layered, ED.guide_ms, 0.95f);
    else if (ED.hover_edge_ms >= 0 && Snap_Count(&ED.snap, ED.hover_edge_ms) >= 2) DrawGuide(timeline, ruler, track, lanes, layered, ED.hover_edge_ms, 0.35f);

    // Playhead: its line through the lanes, its handle in the ruler.
    float playhead_x = TimeToX(track, ED.playhead_ms);
    DrawRectangleRec((Rectangle){ playhead_x - 1, ruler.y, 2, lanes.y + lanes.height - ruler.y }, player_state != NULL ? RED : ColorAlpha(RED, 0.4f));
    float handle = 7 * Scale();
    DrawTriangle((Vector2){ playhead_x - handle, ruler.y }, (Vector2){ playhead_x, ruler.y + ruler.height * 0.6f }, (Vector2){ playhead_x + handle, ruler.y }, RED);
    EndScissorMode();

    // Scrollbar
    DrawRectangleRec(scrollbar, colors.bg_color_2);
    if (total > 0) {
        float content = (float)total * ED.px_per_ms + track.width * 0.5f;
        float thumb_w = FloatMax(20, scrollbar.width * FloatMin(1.0f, track.width / content));
        float thumb_x = scrollbar.x + (scrollbar.width - thumb_w) * (max_scroll > 0 ? (float)(ED.scroll_ms / max_scroll) : 0);
        DrawRectangleRec((Rectangle){ thumb_x, scrollbar.y + 2, thumb_w, scrollbar.height - 4 }, colors.tx_color_1);
        if (WindowPointer(scrollbar) && IsMouseButtonDown(MOUSE_BUTTON_LEFT) && max_scroll > 0) {
            ED.scroll_ms = ClampFloat((mouse.x - scrollbar.x - thumb_w / 2) / (scrollbar.width - thumb_w), 0, 1) * max_scroll;
        }
    }

    // Mouse presses inside the main track: select (and start a drag); an empty part clears the
    // selection. Neither moves the playhead; a double click on the selected entry goes to its start.
    if (over_track && pressed && ED.drag == EDrag_None) {
        if (hovered_entry >= 0) {
            bool again = hovered_entry == ED.selected_entry;
            SelectEntry(hovered_entry);
            ED.drag_entry    = hovered_entry;
            ED.drag_start    = mouse;
            ED.drag_moved    = false;
            ED.drag_delta_ms = 0;
            if (hover_start_edge)    ED.drag = EDrag_TrimStart;
            else if (hover_end_edge) ED.drag = EDrag_TrimEnd;
            else                     ED.drag = EDrag_EntryPending;
            if (again && GUI_IsDoubleClick()) {
                SeekTimeline(Timeline_EntryStart(&ED.project, timeline, hovered_entry));
                ED.drag = EDrag_None;
            }
        } else {
            ED.selected_entry = -1;
            ED.clip_track[0]  = '\0';
        }
    }
    bool trimming = ED.drag == EDrag_TrimStart || ED.drag == EDrag_TrimEnd;
    if (((hover_start_edge || hover_end_edge) && ED.drag == EDrag_None) || trimming) GUI_CTX.temp->cursor = EGUI_Cursor_Resize;

    // Releases
    switch (ED.drag) {
    case EDrag_EntryPending:
        if (ED.drag_moved) ED.drag = EDrag_Entry;
        if (released) ED.drag = EDrag_None;
        break;
    case EDrag_Entry:
        if (released) {
            ED.drag = EDrag_None;
            if (!over_track) break;
            int index = DropIndex(timeline, XToTime(track, mouse.x));
            int target = index > ED.drag_entry ? index - 1 : index;
            if (target != ED.drag_entry) {
                if (Timeline_Move(&ED.project, timeline, ED.drag_entry, target)) { AfterEdit(); SelectEntry(target); SetStatus(false, "Moved clip %d to %d", ED.drag_entry + 1, target + 1); }
                else SetStatus(true, "%s", Error_Get());
            }
        }
        break;
    case EDrag_TrimStart:
    case EDrag_TrimEnd:
        if (released) {
            ApplyTrimDrag(timeline);
            ED.drag = EDrag_None;
        }
        break;
    case EDrag_LibraryPending:
        if (Vector2Distance(mouse, ED.drag_start) > EDITOR_DRAG_THRESHOLD) ED.drag = EDrag_LibraryBlock;
        if (released) ED.drag = EDrag_None;
        break;
    case EDrag_LibraryBlock:
        if (released) {
            ED.drag = EDrag_None;
            // On another track's lane the block is placed where its ghost is (snapped).
            if (drop.lane >= 0) {
                if (!drop.fits) { SetStatus(true, "Not placed: %s", drop.reason); break; }
                char track_id[ID_LEN];
                Util_CopyString(track_id, sizeof(track_id), timeline->tracks[drop.lane].id);
                int index = Timeline_AddClip(&ED.project, timeline, track_id, ED.drag_block, drop.start_ms);
                if (index >= 0) { AfterEdit(); Util_CopyString(ED.clip_track, sizeof(ED.clip_track), track_id); ED.clip_index = index; SetStatus(false, "Placed '%s' on track '%s'", ED.drag_block, track_id); }
                else SetStatus(true, "%s", Error_Get());
                break;
            }
            if (!over_track) break;
            int index = DropIndex(timeline, XToTime(track, mouse.x));
            if (Timeline_Insert(&ED.project, timeline, index, ED.drag_block)) { AfterEdit(); SelectEntry(index); SetStatus(false, "Inserted '%s' at position %d", ED.drag_block, index + 1); }
            else SetStatus(true, "%s", Error_Get());
        }
        break;
    case EDrag_ClipPending:
    case EDrag_Clip:            // DrawTrackLanes; a timeline that lost its tracks ends the drag
        if (!layered) ED.drag = EDrag_None;
        break;
    case EDrag_Playhead:        // Handled above, before drawing
    case EDrag_ClipFadeIn:      // Track clips: handled by DrawTrackLanes
    case EDrag_ClipFadeOut:
    case EDrag_ClipTrimStart:
    case EDrag_ClipTrimEnd:
    case EDrag_None:
        break;
    }
    if (ED.drag != EDrag_None) DrawDragLabel();
}
// < TIMELINE PANEL

// > COMPOSITOR KEYS
// WASD edit the selected clip, Q/E/K move the playhead (README: compositor keys). Each edit is
// one engine call, saved at once; a refused one changes nothing and says why.

// Start and length of the selected clip (track clip or main entry). False: nothing selected
// (the editing keys then do nothing).
static bool SelectedClipRange(Timeline *timeline, int64_t *out_start, int64_t *out_length)
{
    Timeline_Clip *clip = SelectedTrackClip(timeline, NULL);
    if (clip != NULL) {
        *out_start  = clip->start_ms;
        *out_length = Timeline_ClipEnd(&ED.project, clip) - clip->start_ms;
        return true;
    }
    if (timeline == NULL || ED.selected_entry < 0 || ED.selected_entry >= timeline->entry_count) return false;
    Block *block = Block_Find(&ED.project, timeline->entries[ED.selected_entry]);
    *out_start  = Timeline_EntryStart(&ED.project, timeline, ED.selected_entry);
    *out_length = block != NULL ? Block_Duration(block) : 0;
    return true;
}

// The selected clip of a track other than main, or NULL with the reason in the status bar.
static Timeline_Clip *TrackClipToEdit(Timeline *timeline, int *out_track)
{
    Timeline_Clip *clip = SelectedTrackClip(timeline, out_track);
    if (clip != NULL) return clip;
    if (timeline != NULL && ED.selected_entry >= 0) SetStatus(true, "Main track clips follow each other: drag one to reorder it (A/D/W/S move clips of the other tracks)");
    return NULL;        // Nothing selected: the key does nothing
}

// A/D: one frame of the export fps earlier/later (from between frames: to the neighbour frame
// line), `ten` frames with Shift, one ms with Ctrl.
static void NudgeSelectedClip(int direction, bool one_ms, bool ten)
{
    Timeline *timeline = CurrentTimeline();
    int track = -1;
    Timeline_Clip *clip = TrackClipToEdit(timeline, &track);
    if (clip == NULL) return;
    int64_t from = clip->start_ms;
    int64_t to = one_ms ? from + direction : Snap_GridStep(from, Snap_FrameMs(timeline), direction * (ten ? 10 : 1));
    if (to == from || to < 0) { SetStatus(true, "Not moved: the clip is at the start of the timeline"); return; }
    char track_id[ID_LEN], at[48];
    Util_CopyString(track_id, sizeof(track_id), timeline->tracks[track].id);
    if (!Timeline_MoveClip(&ED.project, timeline, track_id, ED.clip_index, to)) { SetStatus(true, "Not moved: %s", Error_Get()); return; }
    AfterEdit();
    int index = Timeline_TrackClipAt(&ED.project, timeline, track, to);
    if (index >= 0) ED.clip_index = index;
    FormatPosition(at, sizeof(at), to);
    SetStatus(false, "Moved the clip to %s (%+lld ms)", at, (long long)(to - from));
}

// W/S: the selected clip to the track above/below at the same time. The main track is a
// sequence that takes no free clips: it is skipped.
static void MoveSelectedClipToTrack(int direction)
{
    Timeline *timeline = CurrentTimeline();
    int track = -1;
    Timeline_Clip *clip = TrackClipToEdit(timeline, &track);
    if (clip == NULL) return;
    int target = track + direction;
    if (target == Timeline_MainTrack(timeline)) target += direction;
    if (target < 0 || target >= timeline->track_count) { SetStatus(true, "Not moved: no track %s", direction < 0 ? "above" : "below"); return; }
    char from[ID_LEN], to[ID_LEN];
    Util_CopyString(from, sizeof(from), timeline->tracks[track].id);
    Util_CopyString(to, sizeof(to), timeline->tracks[target].id);
    int index = Timeline_MoveClipToTrack(&ED.project, timeline, from, ED.clip_index, to, clip->start_ms);
    if (index < 0) { SetStatus(true, "Not moved: %s", Error_Get()); return; }
    AfterEdit();
    Util_CopyString(ED.clip_track, sizeof(ED.clip_track), to);
    ED.clip_index = index;
    SetStatus(false, "Moved the clip to track '%s'", to);
}

// Q/E: the playhead to the previous/next clip edge of any track.
static void PlayheadToEdge(int direction)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) return;
    Snap_Targets edges = { 0 };
    Snap_AddTimelineEdges(&edges, &ED.project, timeline, -1, -1);
    Snap_Add(&edges, 0);
    int64_t at = 0;
    bool found = direction < 0 ? Snap_Previous(&edges, ED.playhead_ms, &at) : Snap_Next(&edges, ED.playhead_ms, &at);
    Snap_Free(&edges);
    if (!found) { SetStatus(false, "No clip edge %s the playhead", direction < 0 ? "before" : "after"); return; }
    SeekTimeline(at);
    RevealTime(at);
}

// K: the playhead to the selected clip's start.
static void PlayheadToClipStart(void)
{
    int64_t start = 0, length = 0;
    if (!SelectedClipRange(CurrentTimeline(), &start, &length)) return;
    SeekTimeline(start);
    RevealTime(start);
}

// Alt+[ / Alt+]: the selected clip's start/end to the playhead (its sound stays in place).
static void TrimSelectedToPlayhead(bool start_edge)
{
    Timeline *timeline = CurrentTimeline();
    int64_t start = 0, length = 0;
    if (!SelectedClipRange(timeline, &start, &length)) return;
    int64_t offset = ED.playhead_ms - start;
    if (offset <= 0 || offset >= length) { SetStatus(true, "Trim: put the playhead inside the selected clip"); return; }
    int track = -1;
    Timeline_Clip *clip = SelectedTrackClip(timeline, &track);
    Block *block = Block_Find(&ED.project, clip != NULL ? clip->block : timeline->entries[ED.selected_entry]);
    if (block == NULL) { SetStatus(true, "Trim: the clip's block is missing"); return; }
    int64_t src_start = start_edge ? block->start_ms + offset : block->start_ms;
    int64_t src_end   = start_edge ? block->end_ms : block->start_ms + offset;
    bool ok;
    if (clip != NULL) {
        char track_id[ID_LEN];
        Util_CopyString(track_id, sizeof(track_id), timeline->tracks[track].id);
        ok = Timeline_TrimClip(&ED.project, timeline, track_id, ED.clip_index, src_start, src_end);
    } else {
        ok = Timeline_TrimEntry(&ED.project, timeline, ED.selected_entry, src_start, src_end);
    }
    if (!ok) { SetStatus(true, "Trim: %s", Error_Get()); return; }
    AfterEdit();
    SetStatus(false, "Trimmed the clip's %s to the playhead (%.3f s of the source)", start_edge ? "start" : "end", (double)(src_end - src_start) / 1000.0);
}

// Z: the selected clip fills the compositor (5% margin each side).
static void ZoomToClip(void)
{
    int64_t start = 0, length = 0;
    Rectangle area = ED.timeline_area;
    if (!SelectedClipRange(CurrentTimeline(), &start, &length) || area.width <= 0) return;
    ED.px_per_ms = ClampFloat(area.width * 0.9f / (float)(length > 1 ? length : 1), EDITOR_MIN_PX_PER_MS, EDITOR_MAX_PX_PER_MS);
    ED.scroll_ms = (double)start - area.width * 0.05 / ED.px_per_ms;
    if (ED.scroll_ms < 0) ED.scroll_ms = 0;
}

// Esc: the drag in progress ends without changing anything (the playhead goes back).
static void CancelDrag(void)
{
    if (ED.drag == EDrag_None) return;
    if (ED.drag == EDrag_Playhead) SeekTimeline(ED.drag_origin_ms);
    ED.drag          = EDrag_None;
    ED.drag_delta_ms = 0;
    SetStatus(false, "Cancelled: nothing changed");
}
// < COMPOSITOR KEYS

// > WORKSPACE PANEL
static void WorkspaceTab_General(void)
{
    Rectangle area = TabArea();
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    GUI_GridReset(area);
    Rectangle line = GridRow(row * 0.8f);
    Label(TextFormat("%s: %d window(s), %d player(s)", ED.ws.name, ED.ws.window_count, PlayerCount()), (Vector2){ line.x + 4, line.y }, colors.tx_color_0, TEXT_NORMAL);
    line = GridRow(row * 0.8f);
    Label(TextFormat("Mix headroom %.2f  |  saved in %s", ED.mix_gain, "workspace/"), (Vector2){ line.x + 4, line.y }, colors.tx_color_1, TEXT_SMALL);

    GridCols(4, row);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "New player", NULL))   ED.action = EAction_NewPlayer;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Save preset", NULL))  ED.action = EAction_SavePreset;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Save as...", NULL))   ED.action = EAction_SavePresetAs;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Reload", NULL))       ED.action = EAction_ReloadWorkspace;
    Rectangle options = GridRow(row);
    const char *restore = ED.ws.restore_playback ? "Resume playing players on open: ON" : "Resume playing players on open: OFF";
    if (GUI_Button(GUI_MakeBoxColor(options, ED.ws.restore_playback ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray), restore, NULL)) {
        ED.ws.restore_playback = !ED.ws.restore_playback;
        MarkWorkspaceDirty();
    }
    BeginScissorModeRect(area);

    // A/B loops kept in memory: Auto, Off or a fixed limit for all players.
    Rectangle cache_line = GridRow(row);
    size_t limit = Player_CacheLimit(), used = Player_CacheUsed();
    const char *setting = ED.ws.loop_cache_gb == WS_LOOP_CACHE_AUTO ? TextFormat("Auto (%s)", GigabytesText(limit)) :
                          ED.ws.loop_cache_gb == 0 ? "Off" : TextFormat("%d GB", ED.ws.loop_cache_gb);
    char used_text[32];
    Util_CopyString(used_text, sizeof(used_text), GigabytesText(used));
    if (GUI_Button(GUI_MakeBoxColor(cache_line, ED.ws.loop_cache_gb == 0 ? EGUI_ThemeColor_Gray : EGUI_ThemeColor_Green),
                   TextFormat("A/B loop cache: %s, in use %s", setting, used_text), NULL)) CycleLoopCache();
    BeginScissorModeRect(area);

    Rectangle desktop = GridRow(row);
    if (GUI_Button(GUI_MakeBoxColor(desktop, ED.ws.desktop_mode ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray),
                   ED.ws.desktop_mode ? "Desktop mode: ON (all enabled monitors)" : "Desktop mode: OFF (normal window)", NULL)) ED.action = EAction_ToggleDesktop;
    BeginScissorModeRect(area);
}

static void WorkspaceTab_Monitors(void)
{
    Rectangle area = TabArea();
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    GUI_GridReset(area);
    for (int i = 0; i < ED.ws.monitor_count && GridUsed() + row * 1.75f <= area.height; i++) {
        Layout_Monitor *monitor = &ED.ws.monitors[i];
        const Layout *layout = Workspace_FindLayout(&ED.ws, monitor->layout);
        bool main = strcmp(monitor->id, ED.monitor_id) == 0;
        Rectangle title = GridRow(row * 0.75f);
        Label(TextFormat("%s  %s  %.0fx%.0f%s%s", monitor->id, monitor->name, monitor->desktop.width, monitor->desktop.height,
                         monitor->connected ? "" : "  (not connected)", main ? "  (control bar)" : ""),
              (Vector2){ title.x + 4, title.y }, monitor->connected ? colors.tx_color_0 : colors.tx_color_1, TEXT_SMALL);
        GridCols(3, row);
        if (GUI_Button(GUI_MakeBoxColor(GUI_GridNextX(), monitor->enabled ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray), monitor->enabled ? "Used" : "Not used", NULL)) {
            ED.action = EAction_ToggleMonitor;
            Util_CopyString(ED.action_arg, sizeof(ED.action_arg), monitor->id);
        }
        if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), TextFormat("Layout: %s", layout != NULL ? layout->id : monitor->layout), NULL)) {
            ED.action = EAction_CycleLayout;
            Util_CopyString(ED.action_arg, sizeof(ED.action_arg), monitor->id);
        }
        if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Dock windows", NULL)) {
            ED.action = EAction_FillSlots;
            Util_CopyString(ED.action_arg, sizeof(ED.action_arg), monitor->id);
        }
        BeginScissorModeRect(area);
    }
}

static void WorkspaceTab_Presets(void)
{
    Rectangle area = TabArea();
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    GUI_GridReset(area);
    Rectangle line = GridRow(row * 0.8f);
    Label(ED.ws.preset[0] ? TextFormat("Current: %s (Save preset overwrites it)", ED.ws.preset) : "None current: Save preset asks for a name",
          (Vector2){ line.x + 4, line.y }, colors.tx_color_1, TEXT_NORMAL);
    char **names = NULL;
    int count = Workspace_ListPresets(&ED.project, &names);
    // One row per preset: Load (five of nine cells), Rename, Delete (two each). Delete asks for a
    // second click.
    for (int i = 0; i < count && GridUsed() + row <= area.height; i++) {
        GridCols(9, row);
        Rectangle load   = GUI_GridNextXn(5);
        Rectangle rename = GUI_GridNextXn(2);
        Rectangle remove = GUI_GridNextXn(2);
        bool confirming = strcmp(ED.confirm_preset, names[i]) == 0;
        bool current = strcmp(names[i], ED.ws.preset) == 0;
        if (GUI_Button(GUI_MakeBoxColor(load, current ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray), TextFormat("Load: %s", names[i]), NULL)) {
            ED.action = EAction_LoadPreset;
            Util_CopyString(ED.action_arg, sizeof(ED.action_arg), names[i]);
            ED.confirm_preset[0] = '\0';
        }
        if (GUI_Button(GUI_MakeBox(rename), "Rename", NULL)) {
            ED.action = EAction_RenamePreset;
            Util_CopyString(ED.action_arg, sizeof(ED.action_arg), names[i]);
            ED.confirm_preset[0] = '\0';
        }
        if (GUI_Button(GUI_MakeBoxColor(remove, confirming ? EGUI_ThemeColor_Red : EGUI_ThemeColor_Gray), confirming ? "Sure?" : "Delete", NULL)) {
            if (confirming) {
                ED.action = EAction_DeletePreset;
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), names[i]);
            } else {
                Util_CopyString(ED.confirm_preset, sizeof(ED.confirm_preset), names[i]);
                SetStatus(false, "Click 'Sure?' to delete preset '%s'", names[i]);
            }
        }
        BeginScissorModeRect(area);
    }
    Util_FreeList(names, count);
    if (count == 0) {
        line = GridRow(row * 0.8f);
        Label("none yet: Save preset keeps a snapshot", (Vector2){ line.x + 4, line.y }, colors.tx_color_1, TEXT_SMALL);
    }
}

static void DrawWorkspacePanel(Rectangle area)
{
    static const GUI_Tab tab_list[] = {
        { "General", NULL, WorkspaceTab_General },
        { "Monitors", NULL, WorkspaceTab_Monitors },
        { "Presets", NULL, WorkspaceTab_Presets },
    };
    static int selected = 0;
    static GUI_Tabs tabs = { &selected, 3, tab_list, 0, 0 };
    DrawTabView(area, &tabs);
}
// < WORKSPACE PANEL

// > MINIMAL AUDIO PLAYER
// A music player over the library: albums on the left (and "All audio"), the chosen list on the
// right, transport at the bottom. It plays one item after the other; the editor windows stay
// closed until Window > Editor windows.
// The current list: an album's items in album order, or every audio-only media.
static int Music_Count(void)
{
    Album *album = ED.music_album[0] ? Album_Find(&ED.project, ED.music_album) : NULL;
    if (album != NULL) return album->item_count;
    int count = 0;
    for (int i = 0; i < ED.project.media_count; i++) count += !ED.project.media[i].has_video;
    return count;
}

static const char *Music_Item(int index)
{
    Album *album = ED.music_album[0] ? Album_Find(&ED.project, ED.music_album) : NULL;
    if (album != NULL) return index >= 0 && index < album->item_count ? album->items[index] : NULL;
    for (int i = 0, n = 0; i < ED.project.media_count; i++) {
        if (ED.project.media[i].has_video) continue;
        if (n++ == index) return ED.project.media[i].id;
    }
    return NULL;
}

static void Music_Play(int index)
{
    const char *item = Music_Item(index);
    if (item == NULL) return;
    const char *block_id = Album_ItemBlock(item);
    ESource type = block_id != NULL ? ESource_Block : ESource_Media;
    const char *id = block_id != NULL ? block_id : item;
    Source_Info info;
    if (!Source_Build(&ED.project, type, id, &info)) { SetStatus(true, "%s", Error_Get()); return; }
    if (ED.music == NULL) ED.music = Player_Create();
    Player_Config config = { .width = 64, .height = 36, .fps = 25, .audio_output = true };
    Player_SetSource(ED.music, info.segments, info.count, config);
    Source_Free(&info);
    Player_SetVolume(ED.music, ED.music_volume);
    Player_Play(ED.music);
    Util_CopyString(ED.music_media, sizeof(ED.music_media), item);
    ED.music_index = index;
    SetStatus(false, "Playing %s", item);
}

static void Music_Toggle(void)
{
    if (ED.music == NULL || !Player_HasSource(ED.music)) { Music_Play(0); return; }
    if (!Player_IsPlaying(ED.music) && Player_Position(ED.music) >= Player_Duration(ED.music)) Player_Seek(ED.music, 0);
    Player_Toggle(ED.music);
}

static void Music_Step(int direction)
{
    int count = Music_Count();
    if (count == 0) return;
    int next = ED.music_index + direction;
    if (next >= count) next = ED.music_repeat ? 0 : -1;
    if (next < 0 && direction < 0) next = 0;
    if (next >= 0) Music_Play(next);
}

// Next item when one ends (the whole list repeats with Repeat on).
static void Music_Update(void)
{
    if (ED.music == NULL) return;
    bool was_playing = Player_IsPlaying(ED.music);
    Player_Update(ED.music);
    bool ended = was_playing && !Player_IsPlaying(ED.music) && Player_Position(ED.music) >= Player_Duration(ED.music);
    if (ended && ED.ws.minimal) {
        int count = Music_Count();
        if (ED.music_index + 1 < count) Music_Play(ED.music_index + 1);
        else if (ED.music_repeat && count > 0) Music_Play(0);
    }
}

static void DrawMusicAlbums(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    GUI_GridReset(area);
    Rectangle title = GridRow(row);
    Label("ALBUMS", (Vector2){ title.x + 6, title.y + 2 }, colors.tx_color_0, TEXT_NORMAL);
    area = GridRest(row);
    // A new album: the name in two of three cells, the button in the last.
    GridCols(3, row);
    GUI_Input(GUI_MakeBox(Inset(GUI_GridNextXn(2), 1)), ED.field_album, ED.field_album, sizeof(ED.field_album) - 1, EGUI_Input_Text);
    bool enter = IsKeyPressed(KEY_ENTER) && GUI_CTX.temp->control_focus_ptr == ED.field_album;
    if (AtButton(Inset(GUI_GridNextX(), 1), "New album", EGUI_ThemeColor_Abstractica) || enter) ED.action = EAction_CreateAlbum;

    // "All audio", then each album: its name in five of seven cells, Up, Down.
    BeginScissorModeRect(area);
    GUI_GridReset(area);
    if (AtButton(Inset(GridRow(row), 1), "All audio", ED.music_album[0] ? EGUI_ThemeColor_Gray : EGUI_ThemeColor_Green)) { ED.music_album[0] = '\0'; ED.music_scroll = 0; }
    for (int i = 0; i < ED.project.album_count && GridUsed() + row <= area.height; i++) {
        Album *album = &ED.project.albums[i];
        GridCols(7, row);
        Rectangle line = GUI_GridNextXn(5);
        Rectangle up   = GUI_GridNextX();
        Rectangle down = GUI_GridNextX();
        bool current = strcmp(ED.music_album, album->id) == 0;
        if (AtButton(Inset(line, 1), TextFormat("%s  (%d)", album->name, album->item_count), current ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray)) {
            Util_CopyString(ED.music_album, sizeof(ED.music_album), album->id);
            Util_CopyString(ED.music_target, sizeof(ED.music_target), album->id);
            ED.music_scroll = 0;
        }
        char id[ID_LEN];
        Util_CopyString(id, sizeof(id), album->id);
        bool moved = false, ok = true;
        if (AtButton(Inset(up, 1), "Up", EGUI_ThemeColor_Gray) && i > 0)                              { ok = Album_MoveAlbum(&ED.project, id, i - 1); moved = true; }
        if (AtButton(Inset(down, 1), "Down", EGUI_ThemeColor_Gray) && i < ED.project.album_count - 1) { ok = Album_MoveAlbum(&ED.project, id, i + 1); moved = true; }
        if (moved) { if (ok) AfterEdit(); else SetStatus(true, "%s", Error_Get()); break; }
    }
    EndScissorMode();
}

static void DrawMusicList(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    Album *album = ED.music_album[0] ? Album_Find(&ED.project, ED.music_album) : NULL;
    Album *target = ED.music_target[0] ? Album_Find(&ED.project, ED.music_target) : NULL;
    int count = Music_Count();
    GUI_GridReset(area);
    Rectangle title = GridRow(row);
    Label(album != NULL ? TextFormat("%s - %d item(s); Up/Down reorder, Out takes one out", album->name, count)
                        : TextFormat("All audio - %d file(s)%s", count, target != NULL ? TextFormat("; + adds to '%s'", target->name) : ""),
          (Vector2){ title.x + 6, title.y + 2 }, colors.tx_color_0, TEXT_NORMAL);
    area = GridRest(0);
    ListScroll(area, &ED.music_scroll, row * (float)count);
    BeginScissorModeRect(area);
    GUI_DrawState saved = ListBegin(area, ED.music_scroll, row);
    for (int i = 0; i < count; i++) {
        Rectangle line = GUI_GridNextY();
        if (line.y + line.height < area.y || line.y > area.y + area.height) continue;
        const char *id = Music_Item(i);
        const char *block_id = id != NULL ? Album_ItemBlock(id) : NULL;
        Block *block = block_id != NULL ? Block_Find(&ED.project, block_id) : NULL;
        Media *media = block != NULL ? Media_Find(&ED.project, block->media_id) : block_id == NULL && id != NULL ? Media_Find(&ED.project, id) : NULL;
        char duration[32];
        FormatShort(duration, sizeof(duration), block != NULL ? Block_Duration(block) : media != NULL ? media->duration_ms : 0);
        bool playing = strcmp(ED.music_media, id != NULL ? id : "") == 0 && ED.music_index == i;
        char item[ALBUM_ITEM_LEN];
        Util_CopyString(item, sizeof(item), id != NULL ? id : "");
        bool changed = false, ok = true;
        // In an album: the item in seven of ten cells, then Up, Down, Out; with a target album:
        // the item in six of seven, then "+ album".
        GUI_DrawState in_list = GridBegin(line);
        if (album != NULL) {
            GridCols(10, line.height);
            line = GUI_GridNextXn(7);
            if (AtButton(Inset(GUI_GridNextX(), 1), "Up", EGUI_ThemeColor_Gray) && i > 0)            { ok = Album_MoveItem(&ED.project, album->id, i, i - 1); changed = true; }
            if (AtButton(Inset(GUI_GridNextX(), 1), "Down", EGUI_ThemeColor_Gray) && i < count - 1) { ok = Album_MoveItem(&ED.project, album->id, i, i + 1); changed = true; }
            if (AtButton(Inset(GUI_GridNextX(), 1), "Out", EGUI_ThemeColor_Red))                     { ok = Album_RemoveItem(&ED.project, album->id, i); changed = true; }
        } else if (target != NULL) {
            GridCols(7, line.height);
            line = GUI_GridNextXn(6);
            if (AtButton(Inset(GUI_GridNextX(), 1), "+ album", EGUI_ThemeColor_Abstractica)) { ok = Album_Add(&ED.project, target->id, item); changed = true; }
        }
        GridEnd(in_list);
        const char *text = TextFormat("%d  %s  %s%s", i + 1, block != NULL ? TextFormat("%s (block of %s)", block->name, block->media_id) : item, duration,
                                      media == NULL ? "  (unknown)" : media->missing ? "  (missing)" : "");
        if (AtButton(Inset(line, 1), text, playing ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray)) Music_Play(i);
        if (changed) {
            if (!ok) { SetStatus(true, "%s", Error_Get()); break; }
            AfterEdit();
            // Keep the playing item marked when the list moved under it.
            for (int k = 0; k < Music_Count(); k++) if (strcmp(Music_Item(k), ED.music_media) == 0) { ED.music_index = k; break; }
            break;
        }
    }
    GridEnd(saved);
    EndScissorMode();
}

static void DrawMusicTransport(Rectangle bar)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(bar, colors.bg_color_2);
    // Seven buttons in cells of at most about 91 px (at least 13 cells: a bit over half the bar),
    // then the time and the seek bar in the cells left.
    int columns = (int)FloatMax(13, ceilf(bar.width / (91 * Scale())));
    bool has = ED.music != NULL && Player_HasSource(ED.music);
    if (ED.music == NULL && ED.music_volume <= 0) ED.music_volume = 1.0f;     // First use
    GUI_DrawState saved = GridBegin(bar);
    GridCols(columns, bar.height);
    if (AtButton(Inset(GUI_GridNextX(), 1), "|<", EGUI_ThemeColor_Gray)) Music_Step(-1);
    if (AtButton(Inset(GUI_GridNextX(), 1), has && Player_IsPlaying(ED.music) ? "Pause" : "Play", EGUI_ThemeColor_Green)) Music_Toggle();
    if (AtButton(Inset(GUI_GridNextX(), 1), ">|", EGUI_ThemeColor_Gray)) Music_Step(+1);
    if (AtButton(Inset(GUI_GridNextX(), 1), ED.music_repeat ? "Repeat" : "Once", ED.music_repeat ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray)) ED.music_repeat = !ED.music_repeat;
    if (AtButton(Inset(GUI_GridNextX(), 1), "Vol -", EGUI_ThemeColor_Gray)) ED.music_volume = ClampFloat(ED.music_volume - 0.1f, 0, 2);
    if (AtButton(Inset(GUI_GridNextX(), 1), "Vol +", EGUI_ThemeColor_Gray)) ED.music_volume = ClampFloat(ED.music_volume + 0.1f, 0, 2);
    if (AtButton(Inset(GUI_GridNextX(), 1), "Editor", EGUI_ThemeColor_Abstractica)) ED.action = EAction_ToggleMinimal;
    bar = GUI_GridNextXn(columns - 7);
    GridEnd(saved);
    if (ED.music != NULL) Player_SetVolume(ED.music, ED.music_volume);

    // Seek bar and times.
    int64_t position = has ? Player_Position(ED.music) : 0, duration = has ? Player_Duration(ED.music) : 0;
    char now[32], total[32];
    FormatShort(now, sizeof(now), position);
    FormatShort(total, sizeof(total), duration);
    const char *text = TextFormat("%s  %s / %s  vol %.0f%%", ED.music_media[0] ? ED.music_media : "-", now, total, (double)ED.music_volume * 100);
    Label(text, (Vector2){ bar.x + 8, bar.y + 2 }, colors.tx_color_0, TEXT_NORMAL);
    Rectangle seek = { bar.x + 8, bar.y + bar.height * 0.65f, bar.width - 16, 6 * Scale() };
    DrawRectangleRec(seek, DARKGRAY);
    if (duration > 0) DrawRectangleRec((Rectangle){ seek.x, seek.y, seek.width * (float)position / (float)duration, seek.height }, GOLD);
    Rectangle hit = { seek.x, seek.y - 8 * Scale(), seek.width, seek.height + 16 * Scale() };
    if (has && WindowPointer(hit) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        Player_Seek(ED.music, (int64_t)((GetMousePosition().x - seek.x) / seek.width * (float)duration));
    }
}

static void DrawMinimalPlayer(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(area, colors.bg_color_3);
    // Albums in three of ten cells, the list in the other seven, the transport below.
    GUI_GridReset(area);
    GridCols(10, area.height - RowHeight() * 2.2f);
    Rectangle albums    = GUI_GridNextXn(3);
    Rectangle list      = GUI_GridNextXn(7);
    Rectangle transport = GridRow(RowHeight() * 2.2f);
    DrawMusicAlbums(Inset(albums, 4));
    DrawMusicList(Inset(list, 4));
    DrawMusicTransport(transport);
}
// < MINIMAL AUDIO PLAYER

// > WINDOW MANAGER
// Next monitor id after `current` (wraps), for the Monitor button.
static const char *NextMonitorId(const char *current)
{
    if (ED.ws.monitor_count == 0) return current;
    int index = Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, current);
    return ED.ws.monitors[(index + 1) % ED.ws.monitor_count].id;
}

// Next slot of `layout` after `current` (wraps); "" when the layout has none.
static const char *NextSlotId(const Layout *layout, const char *current)
{
    if (layout == NULL || layout->slot_count == 0) return "";
    int index = Layout_FindSlot(layout, current);
    return layout->slots[(index + 1) % layout->slot_count].id;
}

// The properties of one window: placement for all, playback for players. Changes apply at once.
static void DrawWindowProperties(Editor_Win *win)
{
    GUI_ThemeColors colors = Colors();
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    Ws_Window before = *state;

    InspectorLine("Window", win->title, colors.tx_color_0);
    InspectorLine("Id / type", TextFormat("%s  (%s)", state->id, Ws_TypeName(state->type)), colors.tx_color_1);

    Rectangle line = InspectorField("Monitor");
    if (AtButton(line, state->monitor[0] ? state->monitor : "(main)", EGUI_ThemeColor_Gray)) {
        Util_CopyString(state->monitor, sizeof(state->monitor), NextMonitorId(state->monitor));
    }
    const Layout *layout = MonitorLayout(state->monitor[0] ? state->monitor : ED.monitor_id);
    line = InspectorField("Docked / slot");
    Rectangle docked, slot;
    FieldHalves(line, &docked, &slot);
    GUI_Check(GUI_MakeBox(docked), &state->docked, "Docked", "Floating");
    if (AtButton(slot, state->slot[0] ? state->slot : "(no slot)", EGUI_ThemeColor_Gray)) {
        Util_CopyString(state->slot, sizeof(state->slot), NextSlotId(layout, state->slot));
        if (state->slot[0]) state->docked = true;
    }
    GUI_Check(GUI_MakeBox(InspectorField("Maximized")), &state->maximized, "Yes", "No");

    // Floating rectangle, normalized to the monitor (0..1).
    Rectangle first, second;
    FieldHalves(InspectorField("X / Y"), &first, &second);
    GUI_Float(GUI_MakeBox(first), &state->rect.x, 0, 0.95f);
    GUI_Float(GUI_MakeBox(second), &state->rect.y, 0, 0.95f);
    FieldHalves(InspectorField("Width / height"), &first, &second);
    GUI_Float(GUI_MakeBox(first), &state->rect.width, 0.05f, 1);
    GUI_Float(GUI_MakeBox(second), &state->rect.height, 0.05f, 1);

    bool placement_changed = strcmp(before.monitor, state->monitor) != 0 || before.docked != state->docked ||
                             strcmp(before.slot, state->slot) != 0 || before.maximized != state->maximized ||
                             memcmp(&before.rect, &state->rect, sizeof(state->rect)) != 0;
    if (placement_changed) {
        if (memcmp(&before.rect, &state->rect, sizeof(state->rect)) != 0) { state->docked = false; state->maximized = false; }
        ApplyWindowShape(win);
        MarkWorkspaceDirty();
    }

    if (win->type != EWs_Player || win->player == NULL) return;
    Ws_Player *p = &state->player;
    GridRow(4);
    InspectorLine("Source", p->source_type == ESource_None ? "empty" : TextFormat("%s %s", SourceLabel(p->source_type), p->source), colors.tx_color_0);
    GUI_Check(GUI_MakeBox(InspectorField("Mode")), &p->edit_mode, "Advanced", "Minimal");
    GUI_Float(GUI_MakeBox(InspectorField("Volume (0..2)")), &p->volume, 0, 2);
    float speed = (float)p->speed;
    GUI_Float(GUI_MakeBox(InspectorField("Speed")), &speed, (float)PLAYER_MIN_SPEED, (float)PLAYER_MAX_SPEED);
    p->speed = speed;
    GUI_Check(GUI_MakeBox(InspectorField("Muted")), &p->muted, "Muted", "Sound on");
    {
        bool repeat = p->repeat;
        GUI_Check(GUI_MakeBox(InspectorField("Repeat")), &repeat, "On", "Off");
        if (repeat != p->repeat) PlayerWin_ToggleRepeat(win);
    }
    if (before.player.volume != p->volume) Player_SetVolume(win->player, p->volume);
    if (before.player.speed != p->speed)   Player_SetSpeed(win->player, p->speed);
    if (before.player.muted != p->muted)   Player_SetMuted(win->player, p->muted);
    bool player_changed = before.player.volume != p->volume || before.player.speed != p->speed ||
                          before.player.muted != p->muted || before.player.edit_mode != p->edit_mode;
    if (player_changed) MarkWorkspaceDirty();
}

// Every window front to back with Front / Up / Down / Back, and the selected window's properties.
static void DrawWindowManager(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    GUI_GridReset(area);
    Rectangle note = GridRow(row * 0.8f);
    Label("Front to back. Click a name to edit it; the arrows change the order.", (Vector2){ note.x + 4, note.y }, colors.tx_color_1, TEXT_SMALL);

    if (Win_Find(ED.manager_selected) == NULL) {
        Editor_Win *front = Win_ByImKairos(GUI_CTX.state->z_index[0]);
        Util_CopyString(ED.manager_selected, sizeof(ED.manager_selected), front != NULL ? front->id : "");
    }
    // The list takes at most 45% of the window; each window: its name, then Front / Up / Down / Back.
    int count = Win_ZCount();
    Rectangle list = GridRow(FloatMin(area.height * 0.45f, row * (float)count));
    BeginScissorModeRect(list);
    GUI_DrawState saved = GridBegin(list);
        for (int z = 0; z < count && ((float)z + 0.5f) * row <= list.height; z++) {
            Editor_Win *win = Win_ByImKairos(GUI_CTX.state->z_index[z]);
            if (win == NULL) continue;
            GridCols(9, row);
            bool selected = strcmp(ED.manager_selected, win->id) == 0;
            if (AtButton(Inset(GUI_GridNextXn(5), 1), TextFormat("%d  %s", z + 1, win->title), selected ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray)) {
                Util_CopyString(ED.manager_selected, sizeof(ED.manager_selected), win->id);
            }
            // The order changes after this frame's list is drawn: Win_SetZ moves entries of z_index.
            if (AtButton(Inset(GUI_GridNextX(), 1), "Front", EGUI_ThemeColor_Gray)) { ED.action = EAction_RaiseWindow; Util_CopyString(ED.action_arg, sizeof(ED.action_arg), win->id); }
            if (AtButton(Inset(GUI_GridNextX(), 1), "Up", EGUI_ThemeColor_Gray))    { Win_SetZ(win, z - 1); break; }
            if (AtButton(Inset(GUI_GridNextX(), 1), "Down", EGUI_ThemeColor_Gray))  { Win_SetZ(win, z + 1); break; }
            if (AtButton(Inset(GUI_GridNextX(), 1), "Back", EGUI_ThemeColor_Gray))  { Win_SetZ(win, count - 1); break; }
        }
    GridEnd(saved);
    BeginScissorModeRect(area);
    GridRow(6);

    Editor_Win *selected = Win_Find(ED.manager_selected);
    if (selected != NULL) DrawWindowProperties(selected);
}
// < WINDOW MANAGER

// > WINDOW CONTENTS
// imKairos calls this for every open window, back to front. Each panel draws inside the window's
// workspace; custom mouse handling only reacts when this window is the one under the mouse.
static void DrawWindowContents(GUI_Window *window)
{
    Editor_Win *win = Win_ByImKairos(window->id);
    float content_height = 0;
    if (win != NULL && ED.has_project) {
        Rectangle area = window->workspace;
        Ws_Window *state = Win_State(win);
        if (state != NULL && TitleButton(window, win->type == EWs_Player ? 2 : 0, "Max", state->maximized)) {
            state->maximized = !state->maximized;
            ApplyWindowShape(win);
            MarkWorkspaceDirty();
        }
        // Players also draw buttons on the title bar, so they set their own clipping.
        ED.panel_clip = area;
        if (win->type != EWs_Player) BeginScissorModeRect(area);
        switch (win->type) {
        case EWs_Player:    DrawPlayerWindow(win, window); break;
        case EWs_Library:   DrawLibrary(area); break;
        case EWs_Inspector: content_height = DrawInspector(area, window); break;
        case EWs_Timeline: {
            GUI_GridReset(area);
            Rectangle toolbar = GridRow(RowHeight());
            area = GridRest(0);
            DrawToolbar(toolbar);
            BeginScissorModeRect(window->workspace);
            DrawTimeline(area);
            break;
        }
        case EWs_Panel:     DrawWorkspacePanel(area); break;
        case EWs_Manager:   DrawWindowManager(area); break;
        case EWs_Count:     break;
        }
        EndScissorMode();
        ED.panel_clip = GetScreenRect();
    }
    // Panels lay themselves out: no imKairos scrolling inside windows, but the inspector's.
    GUI_GridReset(window->workspace);
    GUI_CTX.temp->grid.used_height = content_height;
}
// < WINDOW CONTENTS

// > STATUS BAR
static void DrawStatusBar(Rectangle bar)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(bar, colors.bg_color_2);
    Timeline *timeline = CurrentTimeline();
    char right[128] = "";
    if (timeline != NULL) {
        char position[48], duration[32];
        FormatPosition(position, sizeof(position), ED.playhead_ms);
        FormatShort(duration, sizeof(duration), Timeline_Duration(&ED.project, timeline));
        snprintf(right, sizeof(right), "%s / %s", position, duration);
    }
    float right_w = LabelWidth(right, TEXT_NORMAL);
    Label(right, (Vector2){ bar.x + bar.width - right_w - 10, bar.y }, colors.tx_color_0, TEXT_NORMAL);

    float status_end = bar.x + bar.width - right_w - 20;
    if (ED.exporting) {
        float ratio = ED.export_job.total_ms > 0 ? ClampFloat((float)ED.export_job.done_ms / (float)ED.export_job.total_ms, 0, 1) : 0;
        Rectangle cancel   = { status_end - 150 * Scale(), bar.y + 1, 150 * Scale(), bar.height - 2 };
        Rectangle progress = { cancel.x - 260 * Scale(), bar.y + 5 * Scale(), 250 * Scale(), bar.height - 10 * Scale() };
        DrawRectangleRec(progress, colors.bg_color_3);
        DrawRectangleRec((Rectangle){ progress.x, progress.y, progress.width * ratio, progress.height }, SKYBLUE);
        Label(TextFormat("export %d%%", (int)(ratio * 100)), (Vector2){ progress.x + 4, progress.y - 6 * Scale() }, BLACK, TEXT_SMALL);
        if (GUI_Button(GUI_MakeBoxColor(cancel, EGUI_ThemeColor_Red), "Cancel", NULL)) ED.export_job.cancel = true;
        status_end = progress.x - 10;
    }
    BeginScissorModeRect((Rectangle){ bar.x, bar.y, status_end - bar.x, bar.height });
    if (IsEditDrag(ED.drag)) {
        const char *hint = !ED.ws.snap ? "Snap off (N)  |  Esc: cancel" : NoSnapHeld() ? "Alt held: no snap for this drag  |  Esc: cancel" :
                           "Snap on (N): hold Alt (or Shift) for no snap  |  Esc: cancel";
        Label(hint, (Vector2){ bar.x + 6, bar.y }, GOLD, TEXT_NORMAL);
    } else {
        Label(ED.status, (Vector2){ bar.x + 6, bar.y }, ED.status_error ? (Color){ 255, 120, 110, 255 } : colors.tx_color_0, TEXT_NORMAL);
    }
    EndScissorMode();
}
// < STATUS BAR

// > LIBRARY MOVES
// moves.ini records every file move; on another computer with the same library the moves it has
// not run yet are replayed when the project opens (rename only, never a copy or an overwrite).
// Conflicts and missing files open this dialog and the file manager, and are listed in
// cache/moves-report.txt.
static pid_t FILE_MANAGERS[8];

// The file manager at `path` (a folder, or the folder holding a file). Never in the smoke tests.
static void OpenInFileManager(const char *path)
{
    const char *autotest = getenv("VIDEO_GUI_AUTOTEST"), *acceptance = getenv("VIDEO_GUI_ACCEPTANCE");
    if ((autotest != NULL && autotest[0]) || (acceptance != NULL && acceptance[0])) return;
    char folder[PATH_LEN];
    if (Util_DirExists(path)) Util_CopyString(folder, sizeof(folder), path);
    else                      Util_DirName(folder, sizeof(folder), path);
    while (!Util_DirExists(folder) && strcmp(folder, "/") != 0) {      // The nearest existing parent
        char parent[PATH_LEN];
        Util_DirName(parent, sizeof(parent), folder);
        if (strcmp(parent, folder) == 0) break;
        Util_CopyString(folder, sizeof(folder), parent);
    }
    const char *argv[] = { "xdg-open", folder, NULL };
    Ffmpeg_Process process;
    if (!Ffmpeg_Spawn(&process, argv, false, NULL)) { SetStatus(true, "Cannot open the file manager: %s", Error_Get()); return; }
    for (int i = 0; i < 8; i++) if (FILE_MANAGERS[i] == 0) { FILE_MANAGERS[i] = process.pid; return; }
    waitpid(process.pid, NULL, 0);
}

// xdg-open returns once the file manager is up; collect it without blocking.
static void ReapFileManagers(void)
{
    for (int i = 0; i < 8; i++) {
        if (FILE_MANAGERS[i] != 0 && waitpid(FILE_MANAGERS[i], NULL, WNOHANG) != 0) FILE_MANAGERS[i] = 0;
    }
}

static int MissingMediaCount(void)
{
    int missing = 0;
    for (int i = 0; i < ED.project.media_count; i++) missing += ED.project.media[i].missing ? 1 : 0;
    return missing;
}

// Replays the pending moves of the log, then opens the dialog when something needs the user
// (or always, from the menu). The file manager opens on the first conflict.
static void CheckMoves(bool always_show)
{
    if (!ED.has_project) return;
    Moves_Free(&ED.moves);
    if (!Moves_Load(&ED.project, &ED.moves)) { SetStatus(true, "Moves log: %s", Error_Get()); return; }
    bool had_pending = ED.moves.pending > 0;
    if (had_pending || always_show) {
        Moves_Free(&ED.moves);
        if (!Moves_Apply(&ED.project, &ED.moves)) { SetStatus(true, "Moves log: %s", Error_Get()); return; }
        AfterEdit();
    } else {
        Moves_WriteReport(&ED.project, &ED.moves, NULL, 0);
    }
    int problems = ED.moves.conflicts + ED.moves.missing + ED.moves.failed;
    if (ED.moves.moved_now > 0 || problems > 0) {
        SetStatus(problems > 0, "Library moves: %d file(s) moved to match the log (this computer is at move.%d of %d)%s",
                  ED.moves.moved_now, ED.moves.applied, ED.moves.count, problems > 0 ? TextFormat("; %d need you", problems) : "");
    }
    bool show = always_show || problems > 0;
    if (show && !ED.moves_open) {
        ED.moves_scroll = 0;
        for (int i = 0; i < ED.moves.count && !always_show; i++) {
            const Move_Entry *entry = &ED.moves.entries[i];
            if (entry->state != EMove_Conflict) continue;
            // Both places: one window when they share a folder.
            char new_dir[PATH_LEN], old_dir[PATH_LEN];
            Util_DirName(new_dir, sizeof(new_dir), entry->to_path);
            Util_DirName(old_dir, sizeof(old_dir), entry->from_path);
            OpenInFileManager(entry->to_path);
            if (strcmp(new_dir, old_dir) != 0) OpenInFileManager(entry->from_path);
            break;
        }
    }
    ED.moves_open = ED.moves_open || show;
}

// A dialog's buttons sit at the right of a row of `columns` cells: DialogButtons skips the cells
// before the `count` buttons, then each DialogButton takes the next cell.
static void DialogButtons(int columns, int count, float height)
{
    GridCols(columns, height);
    GridNextCells(columns - count);
}

static bool DialogButton(const char *text, EGUI_ThemeColor color)
{
    return GUI_Button(GUI_MakeBoxColor(Inset(GUI_GridNextX(), 1), color), text, NULL);
}

static void DrawMovesDialog(void)
{
    if (!ED.moves_open || !ED.has_project) return;
    ReapFileManagers();
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), ColorAlpha(BLACK, 0.45f));
    float width  = FloatMin((float)GetScreenWidth() - 40, 1300 * Scale());
    float height = FloatMin((float)GetScreenHeight() - 80, row * 16);
    Rectangle box = { ((float)GetScreenWidth() - width) / 2, ((float)GetScreenHeight() - height) / 3, width, height };
    GUI_DrawShadow(box);
    DrawRectangleRec(box, colors.bg_color_1);
    DrawRectangleLinesEx(box, 2, colors.bg_color_0);
    Rectangle area = Inset(box, 8 * Scale());

    const Moves *moves = &ED.moves;
    int missing_media = MissingMediaCount();
    GUI_GridReset(area);
    Rectangle line = GridRow(row);
    Label("Library moves (moves.ini)", (Vector2){ line.x, line.y - 4 * Scale() }, colors.tx_color_0, TEXT_NORMAL);
    line = GridRow(row * 0.8f);
    Label(TextFormat("%d move(s) in the log; this computer is at move.%d. Moved now: %d. Conflicts: %d, missing: %d, failed: %d. Media without their file: %d.",
                     moves->count, moves->applied, moves->moved_now, moves->conflicts, moves->missing, moves->failed, missing_media),
          (Vector2){ line.x, line.y - 4 * Scale() }, colors.tx_color_1, TEXT_NORMAL);
    line = GridRow(row * 0.9f);
    Label("Files are only renamed, never copied, overwritten or deleted. Fix a problem in the file manager, then Retry; or Mark done.",
          (Vector2){ line.x, line.y - 4 * Scale() }, colors.tx_color_1, TEXT_NORMAL);
    area = GridRest(4 * Scale() + row);
    GridRow(4 * Scale());

    // Bottom buttons, right to left: Close, Open report, Find missing files, Retry.
    DialogButtons(8, 4, row);
    bool retry = DialogButton("Retry", EGUI_ThemeColor_Green);
    if (missing_media > 0 && DialogButton("Find missing files", EGUI_ThemeColor_Gray)) {
        int still = 0;
        int found = Media_FindMissing(&ED.project, &still);
        AfterEdit();
        SetStatus(still > 0, "Find missing: %d relinked, %d still missing", found, still);
        Moves_WriteReport(&ED.project, moves, NULL, 0);
    }
    if (missing_media == 0) GUI_GridNextX();
    if (DialogButton("Open report", EGUI_ThemeColor_Gray)) {
        char report[PATH_LEN];
        Moves_WriteReport(&ED.project, moves, report, sizeof(report));
        const char *argv[] = { "xdg-open", report, NULL };
        Ffmpeg_Process process;
        if (Ffmpeg_Spawn(&process, argv, false, NULL)) {
            for (int i = 0; i < 8; i++) if (FILE_MANAGERS[i] == 0) { FILE_MANAGERS[i] = process.pid; break; }
        }
    }
    if (DialogButton("Close", EGUI_ThemeColor_Red) || IsKeyPressed(KEY_ESCAPE)) { ED.moves_open = false; return; }
    if (retry) { ED.moves_open = false; CheckMoves(true); return; }

    // One block per entry that needs the user (its text, then Open old / Open new / Mark done in
    // the last three of eight cells), then the media without their file; scrolled on their grid.
    BeginScissorModeRect(area);
    int action_mark = 0;
    const Move_Entry *open_a = NULL, *open_b = NULL;
    GUI_DrawState saved = ListBegin(area, ED.moves_scroll, row * 2.2f);
    for (int i = 0; i < moves->count; i++) {
        const Move_Entry *entry = &moves->entries[i];
        if (entry->state == EMove_Done || entry->state == EMove_Pending) continue;
        Rectangle item = GridRow(row * 2.2f);
        bool visible = item.y >= area.y - 1 && item.y + item.height <= area.y + area.height + 1;
        if (!visible) continue;      // Only whole rows take clicks
        Color tint = entry->state == EMove_Conflict ? GOLD : (Color){ 255, 120, 110, 255 };
        GUI_DrawState in_list = GridBegin(item);
            GridCols(8, row);
            Rectangle text = GUI_GridNextXn(5);
            if (DialogButton("Open old", EGUI_ThemeColor_Gray)) open_a = entry;
            if (DialogButton("Open new", EGUI_ThemeColor_Gray)) open_b = entry;
            if (DialogButton("Mark done", EGUI_ThemeColor_Gray)) action_mark = entry->number;
        GridEnd(in_list);
        BeginScissorModeRect(GetCollisionRec(area, (Rectangle){ text.x, area.y, text.width - 6, area.height }));
        Label(TextFormat("%s move.%d  %s: %s", Moves_StateName(entry->state), entry->number, entry->media_id, entry->detail), (Vector2){ item.x + 4, item.y - 4 * Scale() }, tint, TEXT_NORMAL);
        Label(TextFormat("old: %s", entry->from), (Vector2){ item.x + 24, item.y + row * 0.75f - 4 * Scale() }, colors.tx_color_1, TEXT_SMALL);
        Label(TextFormat("new: %s", entry->to), (Vector2){ item.x + 24, item.y + row * 1.4f - 4 * Scale() }, colors.tx_color_1, TEXT_SMALL);
        BeginScissorModeRect(area);
    }
    if (missing_media > 0) {
        Rectangle title = GridRow(row * 0.8f);
        Label(TextFormat("Media without their file (%d), also in cache/moves-report.txt:", missing_media), (Vector2){ title.x + 4, title.y - 4 * Scale() }, colors.tx_color_0, TEXT_NORMAL);
        for (int i = 0; i < ED.project.media_count; i++) {
            const Media *media = &ED.project.media[i];
            if (!media->missing) continue;
            Rectangle item = GridRow(row * 0.65f);
            Label(TextFormat("%s  %s", media->id, media->path), (Vector2){ item.x + 24, item.y - 4 * Scale() }, colors.tx_color_1, TEXT_SMALL);
        }
    }
    if (moves->conflicts + moves->missing + moves->failed == 0 && missing_media == 0) {
        Rectangle note = GridRow(row);
        Label("Nothing to do: every move of the log is done on this computer.", (Vector2){ note.x + 4, note.y - 4 * Scale() }, colors.tx_color_0, TEXT_NORMAL);
    }
    float content = GridUsed();
    GridEnd(saved);
    EndScissorMode();
    if (CheckCollisionPointRec(GetMousePosition(), area)) ED.moves_scroll -= GetMouseWheelMove() * row * 2;
    ED.moves_scroll = ClampFloat(ED.moves_scroll, 0, FloatMax(0, content - area.height));

    if (open_a != NULL) OpenInFileManager(open_a->from_path);
    if (open_b != NULL) OpenInFileManager(open_b->to_path);
    if (action_mark > 0) {
        if (Moves_MarkDone(&ED.project, action_mark)) SetStatus(false, "move.%d marked done on this computer", action_mark);
        else                                          SetStatus(true, "Mark done: %s", Error_Get());
        Moves_Free(&ED.moves);
        Moves_Load(&ED.project, &ED.moves);
        Moves_WriteReport(&ED.project, &ED.moves, NULL, 0);
    }
}
// < LIBRARY MOVES

// > QUIT
// Closing the window or File > Quit: edits are already saved, so the editor closes at once,
// unless this session changed the project or an export or Audacity import is still running.
// Then it asks first.
static bool QuitNeedsConfirm(void)
{
    if (ED.exporting || AUP3.running) return true;
    return ED.has_project && Project_Signature(&ED.project) != ED.open_signature;
}

static void RequestQuit(void)
{
    if (QuitNeedsConfirm()) ED.quit_confirm = true;
    else                    ED.quit = true;
}

static void DrawQuitDialog(void)
{
    if (!ED.quit_confirm) return;
    GUI_ThemeColors colors = Colors();
    float row = RowHeight();
    DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), ColorAlpha(BLACK, 0.45f));
    float width  = FloatMin((float)GetScreenWidth() - 40, 900 * Scale());
    float height = row * 4.6f;
    Rectangle box = { ((float)GetScreenWidth() - width) / 2, ((float)GetScreenHeight() - height) / 3, width, height };
    GUI_DrawShadow(box);
    DrawRectangleRec(box, colors.bg_color_1);
    DrawRectangleLinesEx(box, 2, colors.bg_color_0);
    Rectangle area = Inset(box, 8 * Scale());
    GUI_GridReset(area);
    Rectangle line = GridRow(row);
    Label("Close the editor?", (Vector2){ line.x, line.y - 4 * Scale() }, colors.tx_color_0, TEXT_NORMAL);
    bool changed = ED.has_project && Project_Signature(&ED.project) != ED.open_signature;
    if (changed) {
        line = GridRow(row * 0.8f);
        Label("The project changed in this session. Every change is already saved on disk.", (Vector2){ line.x, line.y - 4 * Scale() }, colors.tx_color_1, TEXT_NORMAL);
    }
    line = GridRest(row);
    if (ED.exporting || AUP3.running) {
        Label(ED.exporting ? "An export is running: it will be cancelled (its output is not kept)." : "An Audacity import is running: it will be stopped (part of it may already be in the project).",
              (Vector2){ line.x, line.y - 4 * Scale() }, (Color){ 255, 170, 120, 255 }, TEXT_NORMAL);
    }
    // Keep editing, then Close: the last two of four cells.
    DialogButtons(4, 2, row);
    bool keep  = DialogButton("Keep editing", EGUI_ThemeColor_Green) || IsKeyPressed(KEY_ESCAPE);
    ED.quit_close_rect  = Inset(GUI_GridAt(0, 0), 1);
    ED.quit_close_hover = GUI_CheckCollisionCursorControl(ED.quit_close_rect, NULL);
    bool close = DialogButton("Close", EGUI_ThemeColor_Red) || IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER);
    if (close)     ED.quit = true;
    else if (keep) ED.quit_confirm = false;
}
// < QUIT

// > PROMPT
static void DrawPrompt(void)
{
    if (ED.prompt == EPrompt_None) return;
    GUI_ThemeColors colors = Colors();
    DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), ColorAlpha(BLACK, 0.45f));
    float width  = FloatMin((float)GetScreenWidth() - 40, 1100 * Scale());
    float height = RowHeight() * 3.6f;
    Rectangle box = { ((float)GetScreenWidth() - width) / 2, ((float)GetScreenHeight() - height) / 3, width, height };
    GUI_DrawShadow(box);
    DrawRectangleRec(box, colors.bg_color_1);
    DrawRectangleLinesEx(box, 2, colors.bg_color_0);
    Rectangle area = Inset(box, 8 * Scale());
    GUI_GridReset(area);
    Rectangle title = GridRow(RowHeight() * 0.9f);
    Label(ED.prompt_title, (Vector2){ title.x, title.y - 4 * Scale() }, colors.tx_color_0, TEXT_NORMAL);
    Rectangle input = GridRow(RowHeight());
    // Keep the input focused so typing always goes to the dialog. Before the input: imKairos drops
    // the focus of a control that a frame does not draw focused.
    if (GUI_CTX.temp->control_focus_ptr == NULL) GUI_CTX.temp->control_focus_ptr = ED.prompt_text;
    GUI_Input(GUI_MakeBox(input), ED.prompt_text, ED.prompt_text, sizeof(ED.prompt_text), EGUI_Input_Text);
    bool secret = ED.prompt == EPrompt_Passkey || ED.prompt == EPrompt_PasskeyOld || ED.prompt == EPrompt_PasskeyNew;
    if (secret) {
        // imKairos has no password input: draw the same input again, on top, with '*' only.
        char masked[sizeof(ED.prompt_text)];
        int length = (int)strlen(ED.prompt_text);
        memset(masked, '*', (size_t)length);
        masked[length] = '\0';
        GUI_DrawInput(GUI_MakeBox(input), masked, length, EGUI_ControlStatus_Focused, ((int)(GetTime() * 2.0)) % 2 == 0);
    }
    GridRow(4);
    // OK, then Cancel: the last two of six cells.
    DialogButtons(6, 2, RowHeight());
    bool submit = DialogButton("OK", EGUI_ThemeColor_Green) || IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER);
    bool close  = DialogButton("Cancel", EGUI_ThemeColor_Red) || IsKeyPressed(KEY_ESCAPE);
    if (submit)      SubmitPrompt();
    else if (close) {
        bool locked = ED.prompt == EPrompt_Passkey && !ED.has_project;
        ED.prompt = EPrompt_None;
        GUI_CTX.temp->control_focus_ptr = NULL;
        memset(ED.prompt_text, 0, sizeof(ED.prompt_text));
        memset(ED.old_passkey, 0, sizeof(ED.old_passkey));
        if (locked) RunAction(EAction_OpenProject, (Rectangle){ 0 });
    }
}
// < PROMPT

// > INPUT
static void HandleDroppedFiles(void)
{
    if (!IsFileDropped()) return;
    FilePathList files = LoadDroppedFiles();
    for (unsigned int i = 0; i < files.count; i++) {
        bool is_project_dir = DirectoryExists(files.paths[i]);
        if (is_project_dir) OpenProject(files.paths[i]);
        else if (ED.has_project) ImportPath(files.paths[i]);
    }
    UnloadDroppedFiles(files);
}

static void HandleShortcuts(void)
{
    if (ED.drag != EDrag_None && IsKeyPressed(KEY_ESCAPE)) { CancelDrag(); return; }
    if (ED.prompt != EPrompt_None || ED.moves_open || ED.quit_confirm || InputFocused() || !ED.has_project) return;
    bool ctrl  = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    bool alt   = IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT);
    // Transport keys act on the active player (the last focused player window, marked "*").
    if (ED.ws.minimal) {
        if (IsKeyPressed(KEY_SPACE)) Music_Toggle();
        if (IsKeyPressed(KEY_RIGHT) && ED.music != NULL) Player_Seek(ED.music, Player_Position(ED.music) + (shift ? 10000 : 1000));
        if (IsKeyPressed(KEY_LEFT) && ED.music != NULL) Player_Seek(ED.music, Player_Position(ED.music) - (shift ? 10000 : 1000) > 0 ? Player_Position(ED.music) - (shift ? 10000 : 1000) : 0);
        if (IsKeyPressed(KEY_DOWN)) Music_Step(+1);
        if (IsKeyPressed(KEY_UP))   Music_Step(-1);
        return;
    }
    Editor_Win *win = ActivePlayer();
    Ws_Window *state = Win_State(win);
    if (win != NULL && state != NULL) {
        Player *player = win->player;
        if (IsKeyPressed(KEY_SPACE)) Player_Toggle(player);
        if (IsKeyPressed(KEY_TAB))   PlayerWin_ToggleMode(win);
        // Left/right: one second (Shift: ten). Up: next frame, down: previous frame.
        int64_t jump_ms = shift ? 10000 : 1000;
        if (IsKeyPressed(KEY_RIGHT) || IsKeyPressedRepeat(KEY_RIGHT)) Player_Seek(player, Player_Position(player) + jump_ms);
        if (IsKeyPressed(KEY_LEFT) || IsKeyPressedRepeat(KEY_LEFT))   Player_Seek(player, Player_Position(player) - jump_ms);
        if (IsKeyPressed(KEY_UP) || IsKeyPressedRepeat(KEY_UP))       Player_StepFrame(player, +1);
        if (IsKeyPressed(KEY_DOWN) || IsKeyPressedRepeat(KEY_DOWN))   Player_StepFrame(player, -1);
        if (IsKeyPressed(KEY_HOME)) Player_Seek(player, 0);
        if (IsKeyPressed(KEY_END))  Player_Seek(player, Player_Duration(player));
        if (!ctrl && IsKeyPressed(KEY_I)) PlayerWin_Mark(win, true);
        if (!ctrl && IsKeyPressed(KEY_O)) PlayerWin_Mark(win, false);
        if (!ctrl && IsKeyPressed(KEY_R)) PlayerWin_ToggleRepeat(win);
        if (!ctrl && IsKeyPressed(KEY_M)) { state->player.muted = !state->player.muted; Player_SetMuted(player, state->player.muted); MarkWorkspaceDirty(); }
        if (ctrl && IsKeyPressed(KEY_C))  PlayerWin_CopyFrameInfo(win);
        if (!alt && IsKeyPressed(KEY_LEFT_BRACKET))  PlayerWin_SetSpeed(win, &state->player, 0.5);
        if (!alt && IsKeyPressed(KEY_RIGHT_BRACKET)) PlayerWin_SetSpeed(win, &state->player, 2.0);
        if (IsKeyPressed(KEY_ZERO)) { View_Reset(&state->player.view); MarkWorkspaceDirty(); }
    }
    if (ctrl && IsKeyPressed(KEY_N)) ED.action = EAction_NewPlayer;
    if (IsKeyPressed(KEY_B))      ED.action = EAction_AddBlock;
    if (IsKeyPressed(KEY_DELETE) || IsKeyPressed(KEY_BACKSPACE)) ED.action = EAction_RemoveEntry;
    if (ctrl && IsKeyPressed(KEY_E)) ED.action = EAction_Export;
    // Compositor (docs in the README): WASD edit the selected clip, Q/E/K move the playhead.
    if (!ctrl && IsKeyPressed(KEY_X))  ED.action = EAction_Split;
    if (ctrl && IsKeyPressed(KEY_J))   ED.action = EAction_DuplicateEntry;
    if (IsKeyPressed(KEY_A) || IsKeyPressedRepeat(KEY_A)) NudgeSelectedClip(-1, ctrl, shift);
    if (IsKeyPressed(KEY_D) || IsKeyPressedRepeat(KEY_D)) NudgeSelectedClip(+1, ctrl, shift);
    if (!ctrl && IsKeyPressed(KEY_W))  MoveSelectedClipToTrack(-1);
    if (!ctrl && IsKeyPressed(KEY_S))  MoveSelectedClipToTrack(+1);
    if (!ctrl && IsKeyPressed(KEY_Q))  PlayheadToEdge(-1);
    if (!ctrl && IsKeyPressed(KEY_E))  PlayheadToEdge(+1);
    if (!ctrl && IsKeyPressed(KEY_K))  PlayheadToClipStart();
    if (alt && IsKeyPressed(KEY_LEFT_BRACKET))  TrimSelectedToPlayhead(true);
    if (alt && IsKeyPressed(KEY_RIGHT_BRACKET)) TrimSelectedToPlayhead(false);
    if (!ctrl && IsKeyPressed(KEY_F))  ED.action = EAction_ZoomFit;
    if (!ctrl && IsKeyPressed(KEY_Z))  ED.action = EAction_ZoomClip;
    if (!ctrl && IsKeyPressed(KEY_N))  ED.action = EAction_ToggleSnap;
    if (!ctrl && IsKeyPressed(KEY_G))  ED.action = EAction_CycleGrid;
    if (!ctrl && IsKeyPressed(KEY_T))  ED.action = EAction_ToggleRuler;
    if (ctrl && IsKeyPressed(KEY_I)) ED.action = EAction_Import;
    if (IsKeyPressed(KEY_F5))     ED.action = EAction_Reload;
    if (IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_KP_ADD))      ED.action = EAction_ZoomIn;
    if (IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_KP_SUBTRACT)) ED.action = EAction_ZoomOut;
    if (IsKeyPressed(KEY_F8)) GUI_GetState()->scale = FloatMin(2.0f, GUI_GetState()->scale + 0.1f);
    if (IsKeyPressed(KEY_F7)) GUI_GetState()->scale = FloatMax(0.5f, GUI_GetState()->scale - 0.1f);
}
// < INPUT

// > ACCEPTANCE
// Scripted acceptance scenario (docs/testing.md), run by tst/run_acceptance.sh:
//   VIDEO_GUI_ACCEPTANCE=1 : steps 1-23, writes the expected state to REPORT.expect, quits
//   VIDEO_GUI_ACCEPTANCE=2 : steps 24-25, checks the restored state against it, quits
// Every check appends "ok   ..." or "FAIL ..." to VIDEO_GUI_REPORT.
static struct {
    int         phase;
    const char  *report;
    int         step;
    int         wait;
    int         tries;
    int         failures;
    char        other_monitor[ID_LEN];
    char        new_block[ID_LEN];
    int64_t     samples_min;
    int64_t     samples_max;
    int         wraps;
    int64_t     last_position;
} ACC;

static void Acc_Check(bool ok, const char *name, const char *fmt, ...)
{
    char detail[512] = "";
    va_list args;
    va_start(args, fmt);
    vsnprintf(detail, sizeof(detail), fmt, args);
    va_end(args);
    for (char *c = detail; *c != '\0'; c++) if (*c == '\n') *c = ' ';
    if (!ok) ACC.failures++;
    FILE *file = fopen(ACC.report, "a");
    if (file == NULL) return;
    if (detail[0]) fprintf(file, "%s %s [%s]\n", ok ? "ok  " : "FAIL", name, detail);
    else           fprintf(file, "%s %s\n", ok ? "ok  " : "FAIL", name);
    fclose(file);
}

static Ws_Player *Acc_Player(const char *id, Editor_Win **out_win)
{
    Editor_Win *win = Win_Find(id);
    Ws_Window *state = Win_State(win);
    if (out_win != NULL) *out_win = win;
    return state != NULL ? &state->player : NULL;
}

static void Acc_Dock(const char *id, const char *monitor, const char *slot)
{
    Editor_Win *win = Win_Find(id);
    Ws_Window *state = Win_State(win);
    if (state == NULL) return;
    state->docked    = true;
    state->maximized = false;
    Util_CopyString(state->monitor, sizeof(state->monitor), monitor);
    Util_CopyString(state->slot, sizeof(state->slot), slot);
    ApplyWindowShape(win);
    MarkWorkspaceDirty();
}

static void Acc_SetLayout(const char *monitor_id, const char *layout)
{
    int index = Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, monitor_id);
    if (index >= 0) Util_CopyString(ED.ws.monitors[index].layout, sizeof(ED.ws.monitors[index].layout), layout);
    ApplyAllShapes();
    MarkWorkspaceDirty();
}

static bool Acc_FrameIndexReady(const char *player_id)
{
    Ws_Player *p = Acc_Player(player_id, NULL);
    Source_Position where;
    if (p == NULL || !Source_Resolve(&ED.project, p->source_type, p->source, 0, &where) || where.media == NULL) return false;
    bool failed = false;
    return Frame_CacheGet(where.media->path, &failed) != NULL;
}

// Expected state, written by phase 1 from what the editor had when it saved.
static void Acc_WriteExpectations(void)
{
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s.expect", ACC.report);
    Ini ini;
    Ini_Init(&ini);
    int players = 0;
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        Editor_Win *win = &ED.wins[i];
        Ws_Window *state = win->used ? Win_State(win) : NULL;
        if (state == NULL) continue;
        char section[64];
        snprintf(section, sizeof(section), "window.%s", win->id);
        Ini_Set(&ini, section, "monitor", state->monitor);
        Ini_Set(&ini, section, "docked", state->docked ? "true" : "false");
        Ini_Set(&ini, section, "slot", state->slot);
        if (win->type != EWs_Player) continue;
        players++;
        const Ws_Player *p = &state->player;
        Ini_SetInt64(&ini, section, "position_ms", Player_Position(win->player));
        Ini_SetInt64(&ini, section, "volume_pct", lroundf(Player_Volume(win->player) * 100));
        Ini_Set(&ini, section, "muted", Player_IsMuted(win->player) ? "true" : "false");
        Ini_Set(&ini, section, "repeat", Player_LoopEnabled(win->player) ? "true" : "false");
        Ini_SetInt64(&ini, section, "a_ms", p->a_ms);
        Ini_SetInt64(&ini, section, "b_ms", p->b_ms);
        Ini_Set(&ini, section, "crop", p->view.crop_enabled ? TextFormat("%.3f,%.3f,%.3f,%.3f", p->view.crop.x, p->view.crop.y, p->view.crop.width, p->view.crop.height) : "none");
        Ini_SetInt64(&ini, section, "zoom_pct", lroundf(p->view.zoom * 100));
        Ini_Set(&ini, section, "mode", p->edit_mode ? "edit" : "compact");
        Ini_Set(&ini, section, "source", TextFormat("%s:%s", Source_Name(p->source_type), p->source));
    }
    for (int i = 0; i < ED.ws.monitor_count; i++) {
        Ini_Set(&ini, TextFormat("monitor.%s", ED.ws.monitors[i].id), "layout", ED.ws.monitors[i].layout);
    }
    Timeline *timeline = CurrentTimeline();
    Ini_SetInt64(&ini, "editor", "players", players);
    Ini_Set(&ini, "editor", "desktop_mode", ED.ws.desktop_mode ? "true" : "false");
    Ini_SetInt64(&ini, "editor", "timeline_px_per_s", lroundf(ED.px_per_ms * 1000));
    Ini_SetInt64(&ini, "editor", "timeline_entries", timeline != NULL ? timeline->entry_count : -1);
    Ini_Set(&ini, "editor", "new_block", ACC.new_block);
    Ini_Save(&ini, path);
    Ini_Free(&ini);
}

static void Acc_Phase1(void)
{
    Editor_Win *win = NULL;
    Ws_Player *p = NULL;
    switch (ACC.step) {
    case 0:     // 1. Start
        Acc_Check(ED.has_project && ED.has_ws, "1 application started with the project", "%s", ED.has_project ? ED.project.name : "no project");
        ACC.wait = 10;
        break;
    case 1:     // 2. Desktop mode
        if (!ED.ws.desktop_mode) ToggleDesktopMode();
        ACC.wait = 90;
        break;
    case 2: {   // 3. One window over two monitors
        int usable = 0;
        for (int i = 0; i < ED.ws.monitor_count; i++) {
            Layout_Monitor *m = &ED.ws.monitors[i];
            if (!Layout_RegionUsable(m)) continue;
            usable++;
            if (strcmp(m->id, ED.monitor_id) != 0 && !ACC.other_monitor[0]) Util_CopyString(ACC.other_monitor, sizeof(ACC.other_monitor), m->id);
        }
        Vector2 position = GetWindowPosition();
        Acc_Check(ED.ws.desktop_mode && usable >= 2, "2-3 desktop mode covers two monitors with one window",
            "window %.0f,%.0f %dx%d, %d usable monitor region(s)", position.x, position.y, GetScreenWidth(), GetScreenHeight(), usable);
        if (!ACC.other_monitor[0]) Util_CopyString(ACC.other_monitor, sizeof(ACC.other_monitor), ED.monitor_id);
        break;
    }
    case 3:     // 4. A layout per monitor
        Acc_SetLayout(ED.monitor_id, "two_columns");
        Acc_SetLayout(ACC.other_monitor, "two_rows");
        Acc_Check(strcmp(MonitorLayout(ED.monitor_id)->id, "two_columns") == 0 && strcmp(MonitorLayout(ACC.other_monitor)->id, "two_rows") == 0,
            "4 different layout per monitor", "%s=two_columns %s=two_rows", ED.monitor_id, ACC.other_monitor);
        break;
    case 4: {   // 5. Three players
        Editor_Win *second = AddWindow(EWs_Player, NewPlayerRect());
        if (second != NULL) PlayerWin_SetSource(second, ESource_Media, "cam_one", 0);
        Editor_Win *third = AddWindow(EWs_Player, NewPlayerRect());
        if (third != NULL) PlayerWin_SetSource(third, ESource_Block, "intro", 0);
        Acc_Check(PlayerCount() == 3, "5 three players open", "%d", PlayerCount());
        ACC.wait = 10;
        break;
    }
    case 5:     // 6. Docked in regions of both monitors
        Acc_Dock("timeline001", ED.monitor_id, "left");
        Acc_Dock("player001", ED.monitor_id, "right");
        Acc_Dock("player002", ACC.other_monitor, "top");
        Acc_Dock("player003", ACC.other_monitor, "bottom");
        {
            Rectangle slot;
            Ws_Window *state = Win_State(Win_Find("player003"));
            GUI_Window *window = GUI_GetWindow(Win_Find("player003")->win_id);
            bool placed = state != NULL && SlotCanvas(state, &slot) && memcmp(&slot, &window->shape, sizeof(Rectangle)) == 0;
            Acc_Check(placed, "6 players docked in slots of both monitors", "player003 at %.0f,%.0f %.0fx%.0f", window->shape.x, window->shape.y, window->shape.width, window->shape.height);
        }
        break;
    case 6:     // 7. Play several at once
        for (int i = 1; i <= 3; i++) {
            Acc_Player(TextFormat("player%03d", i), &win);
            if (win != NULL) { Player_Seek(win->player, 0); Player_Play(win->player); }
        }
        ACC.wait = 60;      // The shortest source (block intro) is 1.8 s long
        break;
    case 7: {
        int moving = 0;
        char positions[160] = "";
        for (int i = 1; i <= 3; i++) {
            Acc_Player(TextFormat("player%03d", i), &win);
            if (win == NULL) continue;
            if (Player_IsPlaying(win->player) && Player_Position(win->player) > 300) moving++;
            size_t used = strlen(positions);
            snprintf(positions + used, sizeof(positions) - used, "%s%s %lld ms%s", used ? ", " : "", win->id,
                     (long long)Player_Position(win->player), Player_IsPlaying(win->player) ? "" : " (stopped)");
        }
        Acc_Check(moving == 3, "7 three players play at the same time", "%s", positions);
        break;
    }
    case 8:     // 8. Edit mode
        p = Acc_Player("player003", &win);
        if (p != NULL) { p->edit_mode = true; SetActivePlayer("player003"); MarkWorkspaceDirty(); }
        Acc_Check(p != NULL && p->edit_mode, "8 player003 in Edit mode", "");
        if (win != NULL) { Player_Pause(win->player); Player_Seek(win->player, 500); }
        ACC.wait = 20;
        break;
    case 9:     // 9. Precise frame
        Acc_Player("player003", &win);
        for (int i = 0; i < 3; i++) Player_StepFrame(win->player, +1);
        ACC.wait = 30;
        break;
    case 10: {  // 10. Copy frame info (waits for the frame index)
        if (!Acc_FrameIndexReady("player003") && ACC.tries++ < 100) { ACC.step--; ACC.wait = 6; break; }
        Acc_Player("player003", &win);
        int64_t position = Player_Position(win->player);
        SetClipboardText("");
        PlayerWin_CopyFrameInfo(win);
        const char *clip = GetClipboardText();
        bool exact = clip != NULL && strstr(clip, "frame_index=18\n") != NULL && strstr(clip, "frame_index_exact=true") != NULL;
        Acc_Check(position == 600, "9 stepped to an exact frame", "position %lld ms (expected 600 = frame 18)", (long long)position);
        Acc_Check(exact, "10 frame info copied to the clipboard", "%.60s", clip != NULL ? clip + (strstr(clip, "frame_index") ? strstr(clip, "frame_index") - clip : 0) : "empty");
        break;
    }
    case 11:    // 11-12. A/B and repeat
        p = Acc_Player("player003", &win);
        PlayerWin_Mark(win, true);
        for (int i = 0; i < 15; i++) Player_StepFrame(win->player, +1);
        ACC.wait = 20;
        break;
    case 12:
        p = Acc_Player("player003", &win);
        PlayerWin_Mark(win, false);
        PlayerWin_SetRepeat(win, true);
        Acc_Check(p->a_ms == 600 && p->b_ms == 1133, "11 A and B marked", "A=%lld B=%lld (expected 600, 1133)", (long long)p->a_ms, (long long)p->b_ms);
        Acc_Check(Player_LoopEnabled(win->player) && p->repeat, "12 A/B repeat on", "");
        Player_Play(win->player);
        ACC.wait = 30;
        break;
    case 13:    // 13. Duplicate the looping player
        DuplicatePlayer(Win_Find("player003"));
        p = Acc_Player("player004", &win);
        Acc_Check(p != NULL && p->a_ms == 600 && p->b_ms == 1133 && strcmp(p->source, "intro") == 0, "13 looping player duplicated", "player004");
        if (win != NULL) SetActivePlayer(win->id);
        ACC.samples_min = INT64_MAX; ACC.samples_max = -1; ACC.wraps = 0; ACC.last_position = -1;
        ACC.tries = 0;
        break;
    case 14:    // 14-15. Edit the copy while the original keeps looping
        p = Acc_Player("player004", &win);
        if (ACC.tries == 0) {
            PlayerWin_ClearMarks(win);
            Player_Seek(win->player, 1500);
        }
        {
            Editor_Win *original = NULL;
            Acc_Player("player003", &original);
            int64_t position = Player_Position(original->player);
            if (position < ACC.samples_min) ACC.samples_min = position;
            if (position > ACC.samples_max) ACC.samples_max = position;
            if (ACC.last_position >= 0 && position + 200 < ACC.last_position) ACC.wraps++;
            ACC.last_position = position;
        }
        if (ACC.tries++ < 150) { ACC.step--; break; }
        {
            Editor_Win *original = NULL;
            Acc_Player("player003", &original);
            // Clear forgets A and B; repeat stays on, now over the whole source.
            Acc_Check(p->a_ms < 0 && p->b_ms < 0 && Player_Position(win->player) >= 1400, "14 duplicate edited on its own",
                "player004 at %lld ms, no A/B", (long long)Player_Position(win->player));
            Acc_Check(Player_LoopEnabled(original->player) && ACC.wraps >= 2 && ACC.samples_min >= 600 && ACC.samples_max < 1133,
                "15 original keeps looping A..B", "%d wrap(s), positions %lld..%lld", ACC.wraps, (long long)ACC.samples_min, (long long)ACC.samples_max);
        }
        break;
    case 15: {  // 16. Crop and zoom the duplicate
        p = Acc_Player("player004", &win);
        p->view.crop         = (View_Rect){ 0.25f, 0.25f, 0.5f, 0.5f };
        p->view.crop_enabled = true;
        GUI_Window *window = GUI_GetWindow(win->win_id);
        Rectangle area = window != NULL ? window->workspace : (Rectangle){ 0, 0, 640, 360 };
        View_ZoomAt(&p->view, ToView(area), (float)win->image_w, (float)win->image_h, 2.0f, area.x + area.width / 2, area.y + area.height / 2);
        MarkWorkspaceDirty();
        Acc_Check(p->view.crop_enabled && fabsf(p->view.zoom - 2.0f) < 0.01f, "16 duplicate cropped and zoomed", "zoom %.2f", p->view.zoom);
        break;
    }
    case 16: {  // 17. Volumes
        float volumes[] = { 1.0f, 0.5f, 0.8f, 1.2f };
        for (int i = 1; i <= 4; i++) {
            p = Acc_Player(TextFormat("player%03d", i), &win);
            if (p == NULL) continue;
            p->volume = volumes[i - 1];
            Player_SetVolume(win->player, p->volume);
        }
        p = Acc_Player("player001", &win);
        p->muted = true;
        Player_SetMuted(win->player, true);
        MarkWorkspaceDirty();
        Acc_Player("player002", &win);
        Acc_Check(fabsf(Player_Volume(win->player) - 0.5f) < 0.001f, "17 individual volumes set", "player002 %.2f, player001 muted", Player_Volume(win->player));
        break;
    }
    case 17: {  // 18. Block from A/B
        SetActivePlayer("player003");
        int before = ED.project.block_count;
        ActionAddBlock();
        bool created = ED.project.block_count == before + 1;
        if (created) Util_CopyString(ACC.new_block, sizeof(ACC.new_block), ED.selected_block);
        Block *block = Block_Find(&ED.project, ACC.new_block);
        Acc_Check(created && block != NULL && block->start_ms == 600 && block->end_ms == 1133, "18 block created from A/B",
            "%s %lld..%lld", ACC.new_block, block != NULL ? (long long)block->start_ms : -1LL, block != NULL ? (long long)block->end_ms : -1LL);
        break;
    }
    case 18: {  // 19. Into the timeline
        Timeline *timeline = CurrentTimeline();
        int before = timeline != NULL ? timeline->entry_count : 0;
        bool ok = timeline != NULL && Timeline_Append(&ED.project, timeline, ACC.new_block);
        if (ok) AfterEdit();
        timeline = CurrentTimeline();
        Acc_Check(ok && timeline->entry_count == before + 1 && strcmp(timeline->entries[before], ACC.new_block) == 0,
            "19 block appended to the timeline", "%s now has %d entries", timeline != NULL ? timeline->id : "?", timeline != NULL ? timeline->entry_count : 0);
        break;
    }
    case 19: {  // 20. Timeline zoom
        float before = ED.px_per_ms;
        ZoomAround(2.0f, ED.timeline_area.x, ED.timeline_area);
        ZoomAround(2.0f, ED.timeline_area.x, ED.timeline_area);
        Acc_Check(ED.px_per_ms > before * 3.9f, "20 timeline zoomed in", "%.1f -> %.1f px/s", before * 1000, ED.px_per_ms * 1000);
        ACC.wait = 5;
        break;
    }
    case 20: {  // 21. Move windows between monitors
        Ws_Window *library = Win_State(Win_OfType(EWs_Library));
        Ws_Window *inspector = Win_State(Win_OfType(EWs_Inspector));
        if (library != NULL)   { Util_CopyString(library->monitor, sizeof(library->monitor), ACC.other_monitor); library->rect = (View_Rect){ 0.05f, 0.1f, 0.3f, 0.6f }; }
        if (inspector != NULL) { Util_CopyString(inspector->monitor, sizeof(inspector->monitor), ACC.other_monitor); inspector->rect = (View_Rect){ 0.6f, 0.1f, 0.35f, 0.6f }; }
        Acc_Dock("player002", ED.monitor_id, "right");      // Swap monitors: 002 to the main one,
        Acc_Dock("player001", ACC.other_monitor, "top");    // 001 to the other
        ApplyAllShapes();
        Acc_Check(library != NULL && strcmp(Win_State(Win_OfType(EWs_Library))->monitor, ACC.other_monitor) == 0,
            "21 windows moved between monitors", "library, inspector and player001 -> %s, player002 -> %s", ACC.other_monitor, ED.monitor_id);
        ACC.wait = 10;
        break;
    }
    case 21:    // 22. Save (paused, so the save on exit keeps the same positions)
        for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
            if (ED.wins[i].used && ED.wins[i].player != NULL) Player_Pause(ED.wins[i].player);
        }
        SaveWorkspace();
        Acc_WriteExpectations();
        Acc_Check(!ED.ws_dirty && Util_FileExists(TextFormat("%s/windows/player004.ini", ED.ws_dir)), "22 workspace saved", "%s", ED.ws_dir);
        break;
    case 22:    // 23. Close
        Acc_Check(true, "23 application closes", "");
        ED.quit = true;
        break;
    }
}

static void Acc_Phase2(void)
{
    if (ACC.step == 0) { ACC.wait = 90; ACC.step++; return; }      // Let players decode and seek
    if (ACC.step > 1) return;
    ACC.step++;
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s.expect", ACC.report);
    Ini expect;
    if (!Ini_Load(&expect, path)) { Acc_Check(false, "25 expectations from phase 1", "%s", path); ED.quit = true; return; }
    Acc_Check(ED.has_project && ED.has_ws, "24 application reopened", "");

    int players = 0, mismatches = 0;
    char first_problem[256] = "";
    #define MISMATCH(...) do { mismatches++; if (!first_problem[0]) snprintf(first_problem, sizeof(first_problem), __VA_ARGS__); } while (0)
    for (int i = 0; i < GUI_MAX_OPEN_WINS; i++) {
        Editor_Win *win = &ED.wins[i];
        Ws_Window *state = win->used ? Win_State(win) : NULL;
        if (state == NULL) continue;
        char section[64];
        snprintf(section, sizeof(section), "window.%s", win->id);
        if (Ini_Get(&expect, section, "monitor") == NULL) { MISMATCH("%s not expected", win->id); continue; }
        if (strcmp(Ini_GetOr(&expect, section, "monitor", ""), state->monitor) != 0) MISMATCH("%s monitor %s", win->id, state->monitor);
        if (strcmp(Ini_GetOr(&expect, section, "slot", ""), state->slot) != 0)       MISMATCH("%s slot %s", win->id, state->slot);
        if (strcmp(Ini_GetOr(&expect, section, "docked", ""), state->docked ? "true" : "false") != 0) MISMATCH("%s docked", win->id);
        if (state->docked) {
            Rectangle slot;
            GUI_Window *window = GUI_GetWindow(win->win_id);
            if (!SlotCanvas(state, &slot) || window == NULL || memcmp(&slot, &window->shape, sizeof(Rectangle)) != 0) MISMATCH("%s not in its slot", win->id);
        }
        if (win->type != EWs_Player) continue;
        players++;
        const Ws_Player *p = &state->player;
        int64_t position = 0, volume = 0, a = 0, b = 0, zoom = 0;
        Ini_GetInt64(&expect, section, "position_ms", &position);
        Ini_GetInt64(&expect, section, "volume_pct", &volume);
        Ini_GetInt64(&expect, section, "a_ms", &a);
        Ini_GetInt64(&expect, section, "b_ms", &b);
        Ini_GetInt64(&expect, section, "zoom_pct", &zoom);
        bool looping = strcmp(Ini_GetOr(&expect, section, "repeat", ""), "true") == 0;
        int64_t now = Player_Position(win->player);
        // A looping player resumes inside its loop (an unset mark is the start/end of the source);
        // others exactly where they were.
        int64_t loop_a = a >= 0 ? a : 0;
        int64_t loop_b = b >= 0 ? b : Player_Duration(win->player);
        bool position_ok = looping ? now >= loop_a && now < loop_b : llabs(now - position) <= 40;
        if (!position_ok) MISMATCH("%s position %lld (saved %lld)", win->id, (long long)now, (long long)position);
        if (lroundf(Player_Volume(win->player) * 100) != volume) MISMATCH("%s volume", win->id);
        if (Player_IsMuted(win->player) != (strcmp(Ini_GetOr(&expect, section, "muted", ""), "true") == 0)) MISMATCH("%s mute", win->id);
        if (Player_LoopEnabled(win->player) != looping || p->a_ms != a || p->b_ms != b) MISMATCH("%s loop", win->id);
        const char *crop = p->view.crop_enabled ? TextFormat("%.3f,%.3f,%.3f,%.3f", p->view.crop.x, p->view.crop.y, p->view.crop.width, p->view.crop.height) : "none";
        if (strcmp(Ini_GetOr(&expect, section, "crop", ""), crop) != 0) MISMATCH("%s crop %s", win->id, crop);
        if (lroundf(p->view.zoom * 100) != zoom) MISMATCH("%s zoom", win->id);
        if (strcmp(Ini_GetOr(&expect, section, "mode", ""), p->edit_mode ? "edit" : "compact") != 0) MISMATCH("%s mode", win->id);
        if (strcmp(Ini_GetOr(&expect, section, "source", ""), TextFormat("%s:%s", Source_Name(p->source_type), p->source)) != 0) MISMATCH("%s source", win->id);
    }
    int64_t expected_players = 0, px = 0, entries = 0;
    Ini_GetInt64(&expect, "editor", "players", &expected_players);
    Ini_GetInt64(&expect, "editor", "timeline_px_per_s", &px);
    Ini_GetInt64(&expect, "editor", "timeline_entries", &entries);
    if (players != expected_players) MISMATCH("%d players, expected %lld", players, (long long)expected_players);
    for (int i = 0; i < ED.ws.monitor_count; i++) {
        const char *layout = Ini_Get(&expect, TextFormat("monitor.%s", ED.ws.monitors[i].id), "layout");
        if (layout != NULL && strcmp(layout, ED.ws.monitors[i].layout) != 0) MISMATCH("%s layout %s", ED.ws.monitors[i].id, ED.ws.monitors[i].layout);
    }
    Acc_Check(mismatches == 0, "25 players, positions, loops, crops, zooms, volumes, docking and layouts restored",
              "%d player(s)%s%s", players, mismatches ? "; first problem: " : "", first_problem);
    #undef MISMATCH
    Timeline *timeline = CurrentTimeline();
    const char *block = Ini_GetOr(&expect, "editor", "new_block", "");
    bool timeline_ok = timeline != NULL && timeline->entry_count == entries && Block_Find(&ED.project, block) != NULL &&
                       strcmp(timeline->entries[timeline->entry_count - 1], block) == 0;
    Acc_Check(timeline_ok, "25 block and timeline restored", "%s with %d entries ending in %s", timeline != NULL ? timeline->id : "?",
              timeline != NULL ? timeline->entry_count : 0, block);
    Acc_Check(lroundf(ED.px_per_ms * 1000) == px && ED.ws.desktop_mode == (strcmp(Ini_GetOr(&expect, "editor", "desktop_mode", ""), "true") == 0),
              "25 timeline zoom and desktop mode restored", "%.0f px/s (saved %lld)", ED.px_per_ms * 1000, (long long)px);
    Ini_Free(&expect);
    // Leave the test project in normal window mode for the next GUI run.
    ED.ws.desktop_mode = false;
    SaveWorkspace();
    ED.quit = true;
}

static void Acc_Update(void)
{
    if (ACC.phase == 0 || !ED.has_project) return;
    if (ACC.wait > 0) { ACC.wait--; return; }
    if (ACC.phase == 1) { Acc_Phase1(); ACC.step++; }
    else                Acc_Phase2();
}
// < ACCEPTANCE

// > COMPOSITOR AUTOTEST
// make test-gui, after the Audacity import: on its compositor (music, voice and bell tracks;
// bell clips 2..4 s and 4..6 s, voice 0..2 s and 9..11 s, music 1.5..6 s) the edits the mouse
// and keys make, through the same functions. Returns true when done.
static void Auto_Check(bool ok, const char *what)
{
    printf("%s gui %s (%s)\n", ok ? "ok  " : "FAIL", what, ED.status);
    fflush(stdout);
}

static int64_t Auto_ClipStart(const char *track_id, int index)
{
    Timeline *timeline = CurrentTimeline();
    int track = timeline != NULL ? Timeline_FindTrack(timeline, track_id) : -1;
    if (track < 0 || index < 0 || index >= timeline->tracks[track].clip_count) return -1;
    return timeline->tracks[track].clips[index].start_ms;
}

static bool Autotest_Compositor(int step)
{
    Timeline *timeline = CurrentTimeline();
    Rectangle lanes = ED.lanes_area;
    int bell  = timeline != NULL ? Timeline_FindTrack(timeline, "bell") : -1;
    int voice = timeline != NULL ? Timeline_FindTrack(timeline, "voice") : -1;
    if (bell < 0 || voice < 0 || lanes.width <= 0) {
        printf("FAIL gui compositor checks: no session compositor on screen (timeline '%s', tracks %d/%d, lanes %.0f px, window %s)\n",
               timeline != NULL ? timeline->id : "", bell, voice, (double)lanes.width, Win_OfType(EWs_Timeline) != NULL ? "open" : "closed");
        return true;
    }
    static int64_t playhead;
    if (step == 0) {
        Editor_Win *player = TimelineWindowPlayer(false);
        if (player != NULL) Player_Pause(player->player);
        ED.ws.snap = true;
        ED.ws.grid = EWs_Grid_Off;
        ED.ws.ruler_frames = false;
        SeekTimeline(1234);
    }
    if (step == 10) {
        // A press on a clip selects it; the playhead stays.
        playhead = ED.playhead_ms;
        Rectangle lane = LaneRect(lanes, timeline->track_count, bell);
        Vector2 at = { TimeToX(lanes, timeline->tracks[bell].clips[0].start_ms + 500), lane.y + lane.height * 0.6f };
        PressTrackClip(timeline, bell, 0, at, lanes, EDrag_ClipPending);
    }
    if (step == 12) {
        Auto_Check(ED.playhead_ms == playhead && playhead == 1234 && strcmp(ED.clip_track, "bell") == 0 && ED.clip_index == 0,
                   "selecting a clip does not move the playhead");
        // A playhead drag on the ruler follows the mouse; Esc puts it back.
        ED.drag           = EDrag_Playhead;
        ED.drag_origin_ms = ED.playhead_ms;
    }
    if (step == 14) CancelDrag();
    if (step == 20) {
        Auto_Check(ED.drag == EDrag_None && ED.playhead_ms == playhead, "Esc cancels a drag: the playhead goes back");
        // Bell's second clip (2 s) dragged onto the voice lane with its end 3 ms after voice's
        // clip at 9 s: it snaps there (start 7 s), with a guide at 9 s.
        Util_CopyString(ED.clip_track, sizeof(ED.clip_track), "bell");
        ED.clip_index   = 1;
        ED.clip_grab_ms = 0;
        ED.drag         = EDrag_Clip;
        BuildSnapTargets(timeline);
        Rectangle lane = LaneRect(lanes, timeline->track_count, voice);
        Vector2 at = { TimeToX(lanes, 7003), lane.y + lane.height * 0.5f };
        ED.ws.snap = false;
        Placement exact = PlaceOnLane(timeline, lanes, at, 0, 2000, bell, 1);
        ED.ws.snap = true;
        ED.guide_ms = -1;
        Placement place = PlaceOnLane(timeline, lanes, at, 0, 2000, bell, 1);
        ED.drag = EDrag_None;
        // Exact to the mouse: within the time one pixel stands for.
        Auto_Check(llabs(exact.start_ms - 7003) <= (int64_t)(1.0f / ED.px_per_ms) + 1, "without snap a move is exact to the mouse");
        bool snapped = place.start_ms == 7000 && place.lane == voice && place.fits && ED.guide_ms == 9000;
        bool moved = snapped && ApplyClipMove(timeline, bell, &place) && Auto_ClipStart("voice", 1) == 7000 && strcmp(ED.clip_track, "voice") == 0;
        Auto_Check(snapped && moved, "a snapped move lands exactly on another clip's edge (guide shown)");
    }
    if (step == 22) {
        // D is refused: the clip touches voice's clip at 9 s. A: one frame earlier (30 fps:
        // 7000 -> 6967); Ctrl+D: one ms later.
        NudgeSelectedClip(+1, false, false);
        bool refused = Auto_ClipStart("voice", ED.clip_index) == 7000 && ED.status_error;
        NudgeSelectedClip(-1, false, false);
        bool frame = Auto_ClipStart("voice", ED.clip_index) == 6967;
        NudgeSelectedClip(+1, true, false);
        Auto_Check(refused && frame && Auto_ClipStart("voice", ED.clip_index) == 6968, "A moves the clip one frame, Ctrl+D one ms, an overlap is refused");
        // W: to the track above (music), S: back.
        MoveSelectedClipToTrack(-1);
        bool up = strcmp(ED.clip_track, "music") == 0 && Auto_ClipStart("music", ED.clip_index) == 6968;
        MoveSelectedClipToTrack(+1);
        Auto_Check(up && strcmp(ED.clip_track, "voice") == 0 && Auto_ClipStart("voice", ED.clip_index) == 6968, "W/S move the clip to the track above / below");
        // Q/E: the playhead to the clip edges around it (from 1.234 s: next 1.5 s, previous 0).
        PlayheadToEdge(+1);
        bool next = ED.playhead_ms == 1500;
        PlayheadToEdge(-1);
        Auto_Check(next && ED.playhead_ms == 0, "E / Q move the playhead to the next / previous clip edge");
        // The project changed in this session: closing asks first instead of quitting.
        RequestQuit();
        Auto_Check(ED.quit_confirm && !ED.quit, "closing after changes asks for confirmation");
    }
    // The mouse over the dialog's Close button, with a window under it: the button takes it.
    if (step == 24) SetMousePosition((int)(ED.quit_close_rect.x + ED.quit_close_rect.width / 2), (int)(ED.quit_close_rect.y + ED.quit_close_rect.height / 2));
    if (step == 28) {
        Vector2 at = { ED.quit_close_rect.x + ED.quit_close_rect.width / 2, ED.quit_close_rect.y + ED.quit_close_rect.height / 2 };
        bool over_window = false;
        for (int z = 0; z < GUI_MAX_OPEN_WINS && GUI_CTX.state->z_index[z] != 0; z++) {
            GUI_Window *window = GUI_GetWindow(GUI_CTX.state->z_index[z]);
            over_window = over_window || (window != NULL && CheckCollisionPointRec(at, window->shape));
        }
        Auto_Check(over_window && ED.quit_close_hover, "the Close button of the dialog takes the mouse over a window");
        return true;
    }
    return false;
}
// < COMPOSITOR AUTOTEST

// > SETUP
// imKairos loads its icons/fonts from "art/broky/..." relative to the working directory.
// Load them from 3rd/imKairos, then return to the user's directory (project paths stay valid).
static GUI_Setup LoadImKairosSetup(void)
{
    char original[PATH_LEN];
    if (getcwd(original, sizeof(original)) == NULL) original[0] = '\0';
    const char *app_dir = GetApplicationDirectory();
    const char *candidates[] = {
        TextFormat("%s../3rd/imKairos", app_dir),
        TextFormat("%s3rd/imKairos", app_dir),
        "3rd/imKairos",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (DirectoryExists(TextFormat("%s/art", candidates[i]))) {
            ChangeDirectory(candidates[i]);
            break;
        }
    }
    GUI_Setup setup = GUI_LoadSetupDefault();
    setup.font = EDITOR_FONT;       // Window titles and imKairos' own menus in the editor's font

    if (original[0] != '\0') ChangeDirectory(original);
    return setup;
}

int Editor_Run(const char *project_dir)
{
    // GLFW prefers native Wayland when it can, but there a window cannot be positioned (no
    // desktop mode), monitor sizes are unrotated physical modes mixed with logical positions,
    // and fractional scaling draws offset. XWayland gives one consistent desktop: use it when
    // an X display exists (VIDEO_WAYLAND=1 keeps Wayland).
    if (getenv("DISPLAY") != NULL && getenv("VIDEO_WAYLAND") == NULL) setenv("XDG_SESSION_TYPE", "x11", 1);
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(1600, 900, "Flat Video Editor");
    HideCursor();  // imKairos draws its own cursor each frame (GUI_DrawCursor)
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    InitAudioDevice();

    int monitor = GetCurrentMonitor();
    Vector2 screen_max = { (float)GetMonitorWidth(monitor), (float)GetMonitorHeight(monitor) };
    // Small monitors (the Steam Deck's 1280x800): the first window takes 90% of the monitor,
    // centred, instead of 1600x900. A saved normal window replaces it once the workspace loads.
    if (screen_max.x > 0 && screen_max.y > 0 && (screen_max.x < 1600 || screen_max.y < 900)) {
        int width  = (int)FloatMin(1600, screen_max.x * 0.9f);
        int height = (int)FloatMin(900, screen_max.y * 0.9f);
        Vector2 origin = GetMonitorPosition(monitor);
        SetWindowSize(width, height);
        SetWindowPosition((int)origin.x + ((int)screen_max.x - width) / 2, (int)origin.y + ((int)screen_max.y - height) / 2);
    }
    if (screen_max.x < 1600) screen_max.x = 1600;
    if (screen_max.y < 900)  screen_max.y = 900;

    static GUI_State gui_state;
    static GUI_Setup gui_setup;
    static GUI_Temp  gui_temp;
    gui_state = GUI_MakeStateDefault(screen_max);
    gui_setup = LoadImKairosSetup();
    Fsr_Load();
    gui_temp  = GUI_MakeTempDefault();
    gui_state.scale = 0.75f;
    // ShareTech is taller than imKairos' default GUI font: shrink it to fit imKairos' row height.
    gui_setup.fonts[EDITOR_FONT].scale = 0.78f;
    gui_setup.fonts[EDITOR_FONT].delta = (Vector2){ 6.0f, 2.0f };
    GUI_SetContext(&gui_state, &gui_setup, &gui_temp);

    ED = (Editor){ 0 };
    ED.selected_entry = -1;
    ED.px_per_ms      = 0.05f;
    ED.mix_gain       = 1.0f;
    {
        float row = RowHeight();
        ED.region = (Rectangle){ 0, row, (float)GetScreenWidth(), (float)GetScreenHeight() - row - row * 0.9f };
    }
    Thumbs_Start();
    Waves_Start();

    char found[PATH_LEN];
    if (project_dir != NULL)                       OpenProject(project_dir);
    else if (Project_Locate(".", found, sizeof(found))) OpenProject(found);
    else if (RecallProject(found, sizeof(found)))       OpenProject(found);
    if (!ED.has_project && ED.prompt == EPrompt_None) {
        RunAction(EAction_OpenProject, (Rectangle){ 0 });
        if (!ED.status[0]) SetStatus(false, "Type a project directory (it is created if needed), or drop a folder on the window");
    }

    // VIDEO_GUI_AUTOTEST=shot.png (smoke test): play the timeline, open a second player on the
    // selected block, mark A/B with repeat in it, take a screenshot, quit.
    const char *autotest = getenv("VIDEO_GUI_AUTOTEST");
    int frame_number = 0;
    const char *acceptance = getenv("VIDEO_GUI_ACCEPTANCE");
    ACC.report = getenv("VIDEO_GUI_REPORT");
    ACC.phase  = acceptance != NULL && ACC.report != NULL ? atoi(acceptance) : 0;

    // VIDEO_GUI_SHOT=shot.png (developer aid): select the first clip of a layered track, take a
    // screenshot of the window after a few seconds (waveforms are built meanwhile), quit.
    const char *shot_path = getenv("VIDEO_GUI_SHOT");
    // VIDEO_GUI_SHOT_DRAG=TRACK,INDEX,TO_TRACK,MS (with VIDEO_GUI_SHOT): that clip is shot
    // mid-drag, held by its start at time MS over lane TO_TRACK (the pointer is warped there).
    const char *shot_drag = getenv("VIDEO_GUI_SHOT_DRAG");
    char drag_track[ID_LEN] = "", drag_to[ID_LEN] = "";
    int drag_index = 0;
    long long drag_ms = 0;
    bool shot_drags = shot_drag != NULL && sscanf(shot_drag, "%63[^,],%d,%63[^,],%lld", drag_track, &drag_index, drag_to, &drag_ms) == 4;
    int import_phase = 0, import_frame = 0;     // Autotest: imports with Copy into project
    int compositor_step = -1;                   // Autotest: compositor checks after the imports

    while (!ED.quit) {
        if (WindowShouldClose()) RequestQuit();     // The close button: asks when needed (raylib reports it for one frame)
        frame_number++;
        if (shot_path != NULL && shot_path[0] != '\0' && ED.has_project) {
            Timeline *timeline = CurrentTimeline();
            for (int t = 0; frame_number == 30 && timeline != NULL && t < timeline->track_count; t++) {
                if (timeline->tracks[t].clip_count == 0) continue;
                Util_CopyString(ED.clip_track, sizeof(ED.clip_track), timeline->tracks[t].id);
                ED.clip_index = 0;
                ED.inspector  = EInspector_Timeline;
                break;
            }
            int to_lane = shot_drags && timeline != NULL ? Timeline_FindTrack(timeline, drag_to) : -1;
            if (frame_number >= 200 && to_lane >= 0) {
                Rectangle lane = LaneRect(ED.lanes_area, timeline->track_count, to_lane);
                SetMousePosition((int)TimeToX(ED.lanes_area, drag_ms), (int)(lane.y + lane.height * 0.5f));
                if (frame_number == 200) {
                    Util_CopyString(ED.clip_track, sizeof(ED.clip_track), drag_track);
                    ED.clip_index   = drag_index;
                    ED.clip_grab_ms = 0;
                    ED.drag         = EDrag_Clip;
                    ED.drag_moved   = true;
                }
            }
            if (frame_number == 300) {
                Image shot = LoadImageFromScreen();
                int shot_w = GetRenderWidth(), shot_h = GetRenderHeight();
                if (shot.width > shot_w || shot.height > shot_h) ImageCrop(&shot, (Rectangle){ 0, (float)(shot.height - shot_h), (float)shot_w, (float)shot_h });
                ExportImage(shot, shot_path);
                UnloadImage(shot);
                ED.quit = true;
            }
        }
        if (autotest != NULL && autotest[0] != '\0') {
            if (frame_number == 20 && ED.has_project) {
                ED.selected_entry = -1;
                SelectEntry(1);
                Editor_Win *player = TimelineWindowPlayer(true);
                if (player != NULL) Player_Play(player->player);
            }
            if (frame_number == 40) ED.action = EAction_NewPlayer;
            Editor_Win *second = PlayerCount() > 1 ? ActivePlayer() : NULL;
            if (frame_number == 45 && second != NULL) { Win_State(second)->player.edit_mode = true; Player_Play(second->player); }
            if (frame_number == 90 && second != NULL)  PlayerWin_Mark(second, true);
            if (frame_number == 110 && second != NULL) { PlayerWin_Mark(second, false); PlayerWin_SetRepeat(second, true); }
            // A++ then B-- move the repeat marks by exactly one frame each.
            if (frame_number == 115 && second != NULL) {
                Ws_Player *sp = &Win_State(second)->player;
                int64_t a = sp->a_ms, b = sp->b_ms, frame = (int64_t)llround(Player_FrameMs(second->player));
                PlayerWin_Nudge(second, true, +1);
                PlayerWin_Nudge(second, false, -1);
                bool moved = sp->a_ms == a + frame && sp->b_ms == b - frame && sp->repeat;
                printf("%s gui A++/B-- move the marks one frame (%lld..%lld -> %lld..%lld)\n", moved ? "ok  " : "FAIL",
                       (long long)a, (long long)b, (long long)sp->a_ms, (long long)sp->b_ms);
                fflush(stdout);
            }
            // Without repeat, on a block, A++ trims the block start; A-- puts it back.
            if (frame_number == 117 && second != NULL && Win_State(second)->player.source_type == ESource_Block) {
                Ws_Player *sp = &Win_State(second)->player;
                PlayerWin_SetRepeat(second, false);
                char id[ID_LEN];
                Util_CopyString(id, sizeof(id), sp->source);
                Block *block = Block_Find(&ED.project, id);
                int64_t start = block != NULL ? block->start_ms : -1, frame = (int64_t)llround(Player_FrameMs(second->player));
                PlayerWin_Nudge(second, true, +1);
                block = Block_Find(&ED.project, id);
                bool trimmed = block != NULL && block->start_ms == start + frame;
                PlayerWin_Nudge(second, true, -1);
                block = Block_Find(&ED.project, id);
                bool restored = block != NULL && block->start_ms == start;
                PlayerWin_SetRepeat(second, true);
                printf("%s gui A++/A-- on a block trim its start and back (%lld)\n", trimmed && restored ? "ok  " : "FAIL", (long long)start);
                fflush(stdout);
            }
            if (frame_number == 120 && ED.has_ws) {
                int main_index = Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, ED.monitor_id);
                if (main_index >= 0) Util_CopyString(ED.ws.monitors[main_index].layout, sizeof(ED.ws.monitors[main_index].layout), "grid_2x2");
                FillSlots(ED.monitor_id);
            }
            // Windows manager: the back window goes to the front and back again; the manager ends in front.
            if (frame_number == 125 && ED.has_ws) {
                Util_CopyString(ED.action_arg, sizeof(ED.action_arg), Ws_TypeName(EWs_Manager));
                ED.action = EAction_ToggleWindow;
            }
            if (frame_number == 130 && ED.has_ws && !ED.ws.minimal && Win_ZCount() > 0) {
                int count = Win_ZCount();
                Editor_Win *last = Win_ByImKairos(GUI_CTX.state->z_index[count - 1]);
                Win_SetZ(last, 0);
                bool to_front = GUI_CTX.state->z_index[0] == last->win_id && Win_ZCount() == count;
                Win_SetZ(last, count - 1);
                bool to_back = GUI_CTX.state->z_index[count - 1] == last->win_id && Win_ZCount() == count;
                Editor_Win *manager = Win_OfType(EWs_Manager);
                if (manager != NULL) Win_SetZ(manager, 0);
                printf("%s gui Windows manager reorders windows (%d windows, manager %s)\n", to_front && to_back && manager != NULL ? "ok  " : "FAIL",
                       count, manager != NULL ? "open" : "missing");
                fflush(stdout);
            }
            // imKairos' window menu: its Maximize toggles the editor's Max (over the window's monitor),
            // and a minimized window comes back to the front from the Windows menu.
            Editor_Win *manager = Win_OfType(EWs_Manager);
            if (frame_number == 132 && manager != NULL) GUI_MaximizeWindow(manager->win_id);
            if (frame_number == 134 && manager != NULL) {
                GUI_Window *window = GUI_GetWindow(manager->win_id);
                Rectangle region   = WinRegion(Win_State(manager));
                bool maximized     = Win_State(manager)->maximized && !window->maximized &&
                                     window->shape.width == region.width && window->shape.height == region.height;
                GUI_MaximizeWindow(manager->win_id);
                printf("%s gui imKairos' Maximize maximizes over the window's monitor\n", maximized ? "ok  " : "FAIL");
                fflush(stdout);
            }
            if (frame_number == 136 && manager != NULL) {
                bool restored  = !Win_State(manager)->maximized;
                GUI_MinimizeWindow(manager->win_id);
                bool minimized = GUI_GetWindow(manager->win_id)->minimized && GUI_GetWindowZ(manager->win_id) == Win_ZCount() - 1;
                Win_SetZ(manager, 0);
                bool shown     = !GUI_GetWindow(manager->win_id)->minimized && GUI_GetWindowZ(manager->win_id) == 0;
                printf("%s gui Maximize again restores; a minimized window comes back to the front (%d %d %d)\n",
                       restored && minimized && shown ? "ok  " : "FAIL", restored, minimized, shown);
                fflush(stdout);
            }
            if (frame_number == 140) {
                Image shot = LoadImageFromScreen();    // TakeScreenshot() ignores directories
                // raylib 5.5 reads render size x DPI scale; keep the real framebuffer (bottom-left).
                int shot_w = GetRenderWidth(), shot_h = GetRenderHeight();
                if (shot.width > shot_w || shot.height > shot_h) ImageCrop(&shot, (Rectangle){ 0, (float)(shot.height - shot_h), (float)shot_w, (float)shot_h });
                ExportImage(shot, autotest);
                UnloadImage(shot);

                // Play New opens one more player on the media and plays it; Play Active reuses it.
                int players = PlayerCount();
                const char *media_id = ED.project.media_count > 0 ? ED.project.media[0].id : "";
                PlaySource(ESource_Media, media_id, true);
                Editor_Win *opened = ActivePlayer();
                Ws_Window *opened_state = Win_State(opened);
                bool new_ok = PlayerCount() == players + 1 && opened_state != NULL && opened_state->player.source_type == ESource_Media &&
                              strcmp(opened_state->player.source, media_id) == 0 && Player_IsPlaying(opened->player);
                const char *block_id = ED.project.block_count > 0 ? ED.project.blocks[0].id : "";
                PlaySource(ESource_Block, block_id, false);
                bool active_ok = PlayerCount() == players + 1 && ActivePlayer() == opened && opened_state->player.source_type == ESource_Block &&
                                 strcmp(opened_state->player.source, block_id) == 0 && Player_IsPlaying(opened->player);
                printf("%s gui Play New opens a player and plays\n", new_ok ? "ok  " : "FAIL");
                printf("%s gui Play Active plays in the active player\n", active_ok ? "ok  " : "FAIL");
                fflush(stdout);
                import_phase = 1;
            }
            // Copy into project ON: a dropped sound file and an Audacity session (from make test)
            // are copied into media/; the session becomes a compositor of its own.
            char work[PATH_LEN], sound[PATH_LEN + 64], session[PATH_LEN + 64];
            Util_DirName(work, sizeof(work), autotest);
            snprintf(sound, sizeof(sound), "%s/audacity session/bell.wav", work);
            snprintf(session, sizeof(session), "%s/audacity session/session.aup3", work);
            if (import_phase == 1) {
                ED.ws.import_copy = true;
                MarkWorkspaceDirty();
                ImportPath(sound);
                Media *media = Media_Find(&ED.project, ED.selected_media);
                char expected[PATH_LEN];
                Project_Path(&ED.project, "media/bell.wav", expected, sizeof(expected));
                bool copied = media != NULL && strcmp(media->path, expected) == 0 && Util_FileExists(expected) && Util_FileExists(sound);
                printf("%s gui Copy into project copies an imported file into media/ (%s)\n", copied ? "ok  " : "FAIL", media != NULL ? media->path : ED.status);
                fflush(stdout);
                ImportPath(session);
                import_phase = AUP3.running ? 2 : 3;
                import_frame = frame_number;
            }
            if (import_phase == 3) import_phase = 4;      // One frame for the deferred compositor switch
            if (import_phase == 2 && !AUP3.running) import_phase = 3;
            if (import_phase == 2 && frame_number - import_frame > 60 * 120) {
                printf("FAIL gui Audacity import did not finish in two minutes\n");
                ED.quit = true;
            }
            if (import_phase == 4) {
                Media *music = Media_Find(&ED.project, "music");
                char expected[PATH_LEN];
                Project_Path(&ED.project, "media/music.wav", expected, sizeof(expected));
                bool ok = Timeline_Find(&ED.project, "session") != NULL && strcmp(ED.timeline_id, "session") == 0 &&
                          music != NULL && strcmp(music->path, expected) == 0 && Util_FileExists(expected);
                printf("%s gui an Audacity session imports as a compositor, its files copied (%s)\n", ok ? "ok  " : "FAIL", ED.status);
                fflush(stdout);
                import_phase = 5;
                compositor_step = -10;                  // A few frames to draw the new compositor
            }
            if (import_phase == 5) {
                if (compositor_step >= 0 && Autotest_Compositor(compositor_step)) ED.quit = true;
                compositor_step++;
            }
        }
        HandleDroppedFiles();
        CheckExternalChanges();
        PollExport();
        PollAudacityImport();
        UpdatePlayers();
        if (ED.has_project) Music_Update();
        Editor_Win *timeline_player = TimelineWindowPlayer(false);
        if (PlayerShowsTimeline(timeline_player)) ED.playhead_ms = Player_Position(timeline_player->player);

        // Control bar on top, status bar at the bottom, windows in between. In desktop mode
        // the bars are on the control bar's monitor and every other monitor is a full region.
        UpdateDesktop();
        float row = RowHeight();
        Rectangle full   = { 0, 0, (float)GetScreenWidth(), (float)GetScreenHeight() };
        Rectangle screen = full;
        int main_monitor = ED.has_ws ? Layout_FindMonitor(ED.ws.monitors, ED.ws.monitor_count, ED.monitor_id) : -1;
        if (ED.has_ws && ED.ws.desktop_mode && main_monitor >= 0 && Layout_RegionUsable(&ED.ws.monitors[main_monitor])) {
            screen = FromView(ED.ws.monitors[main_monitor].canvas);
        }
        GUI_GridReset(screen);
        Rectangle menu   = GridRow(row);
        screen           = GridRest(row * 0.9f);
        Rectangle status = GridRow(row * 0.9f);
        ED.region = screen;
        uint64_t geometry = HashBytes(14695981039346656037ULL, &screen, sizeof(screen));
        for (int i = 0; ED.has_ws && i < ED.ws.monitor_count; i++) {
            geometry = HashBytes(geometry, &ED.ws.monitors[i].canvas, sizeof(View_Rect));
            geometry = HashBytes(geometry, ED.ws.monitors[i].layout, strlen(ED.ws.monitors[i].layout));
        }
        if (ED.has_ws) geometry = HashBytes(geometry, &ED.ws.desktop_mode, sizeof(bool));
        geometry = HashBytes(geometry, ED.monitor_id, strlen(ED.monitor_id));
        if (geometry != ED.geometry_hash) {
            ED.geometry_hash = geometry;
            ApplyAllShapes();
        }
        Rectangle window_limits = ED.has_ws && ED.ws.desktop_mode ? full : ED.region;

        UpscalePlayers();       // FSR's EASU renders into textures: before the frame starts
        BeginDrawing();
        ClearBackground(Colors().bg_color_3);
        GUI_BeginDraw(EGUI_Cursor_Default);
            GUI_SetFont(EDITOR_FONT);
            GUI_SetThemeColors(EGUI_ThemeColor_Gray);
            // While a dialog is open, hide the cursor from imKairos so nothing behind it reacts.
            ED.modal = ED.prompt != EPrompt_None || ED.moves_open || ED.quit_confirm;
            Vector2 cursor = GUI_CTX.temp->cursor_current;
            if (ED.modal) GUI_CTX.temp->cursor_current = (Vector2){ -10000, -10000 };
            if (ED.has_project && ED.ws.minimal) DrawMinimalPlayer(screen);
            if (ED.has_project && !ED.ws.minimal) GUI_UpdateAndDrawWindows(window_limits);
            if (ED.has_project && !ED.ws.minimal) DrawDockPreview();
            DrawStatusBar(status);
            GUI_GridReset(menu);
            DrawMenuBar(menu);
            GUI_CTX.temp->cursor_current = cursor;
            // imKairos refuses clicks on controls outside windows while the cursor is over a window
            // (windows cover them). Dialogs are drawn over the windows: hide the windows from
            // that check while they draw.
            int z_index[GUI_MAX_OPEN_WINS];
            memcpy(z_index, GUI_CTX.state->z_index, sizeof(z_index));
            if (ED.modal) memset(GUI_CTX.state->z_index, 0, sizeof(z_index));
            DrawMovesDialog();
            DrawPrompt();
            DrawQuitDialog();
            memcpy(GUI_CTX.state->z_index, z_index, sizeof(z_index));
        GUI_EndDraw();

        // Ghost of a block being dragged from the library
        if (ED.drag == EDrag_LibraryBlock || ED.drag == EDrag_Entry) {
            Vector2 mouse = GetMousePosition();
            const char *text = ED.drag == EDrag_LibraryBlock ? ED.drag_block : "move";
            DrawRectangle((int)mouse.x + 10, (int)mouse.y + 10, (int)(LabelWidth(text, TEXT_NORMAL) + 16), (int)(row * 0.8f), ColorAlpha(GOLD, 0.8f));
            Label(text, (Vector2){ mouse.x + 14, mouse.y + 8 }, BLACK, TEXT_NORMAL);
        }
        // Release anywhere ends drags that did not land on the timeline. This must run before
        // EndDrawing(): it polls the next frame's input, so a release seen after it would cancel
        // the drag before the timeline handles the drop.
        if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && ED.drag != EDrag_None) ED.drag = EDrag_None;
        GUI_DrawCursor();  // last, on top of everything (the system cursor is hidden)
        EndDrawing();

        EAction action = ED.action;
        ED.action = EAction_None;
        if (ED.has_project || action == EAction_OpenProject || action == EAction_Quit) RunAction(action, ED.timeline_area);
        HandleShortcuts();
        if (ED.has_project) UpdateWorkspace();
        Acc_Update();
    }

    if (ED.exporting) {
        ED.export_job.cancel = true;
        Ffmpeg_JoinExportThread(&ED.export_job);
    }
    Ffmpeg_FreeExport(&ED.export_job);
    if (ED.has_project) SaveWorkspace();
    CloseAllWindows();
    if (ED.has_ws) Workspace_Free(&ED.ws);
    Frame_CacheShutdown();
    Thumbs_Stop();
    Waves_Stop();
    if (ED.has_project) Project_Free(&ED.project);
    Fsr_Unload();
    GUI_UnloadSetup(&gui_setup);
    GUI_UnloadState(&gui_state);
    CloseAudioDevice();
    CloseWindow();
    return 0;
}
// < SETUP
