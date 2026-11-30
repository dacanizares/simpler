// Graphical editor: raylib window + Broky immediate-mode controls.
// Standard controls (buttons, inputs, menus) come from Broky; the preview image,
// scrub bar and timeline are drawn directly with raylib.
//
// This file is the only translation unit that includes Broky (a header-only,
// unity-build library), following Broky's own main.c.

#define IDE_SYNTAX_HL 0
#define IMPLEMENT_ALL 1
#define STB_TRUETYPE_IMPLEMENTATION
#include "3rd/stb_truetype.h"
#include "global.h"
#include "gui/gui.h"

#include <pthread.h>
#include <stdarg.h>
#include <unistd.h>
#include "gui.h"
#include "player.h"
#include "project.h"

#define EDITOR_THUMB_WIDTH      160
#define EDITOR_THUMB_MAX        512
#define EDITOR_PREVIEW_MAX_W    960
#define EDITOR_PREVIEW_MAX_H    540
#define EDITOR_DRAG_THRESHOLD   6.0f
#define EDITOR_TRIM_HANDLE      6.0f
#define EDITOR_MIN_BLOCK_MS     40
#define EDITOR_FONT             EGUI_Font_ShareTech     // Smooth TTF atlas shipped with Broky

// > TYPES
typedef enum {
    EPreview_None,
    EPreview_Media,         // Player time == media time
    EPreview_Block,         // Player time == offset inside the block
    EPreview_Timeline       // Player time == timeline time
} EPreview;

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
    EPrompt_Export
} EPrompt;

typedef enum {
    EDrag_None,
    EDrag_EntryPending,     // Pressed on an entry, not moved enough yet
    EDrag_Entry,            // Reordering an entry
    EDrag_TrimStart,
    EDrag_TrimEnd,
    EDrag_LibraryPending,
    EDrag_LibraryBlock,     // Dragging a block from the library into the timeline
    EDrag_Playhead,
    EDrag_Scrub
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
    EAction_NewTimeline,
    EAction_SwitchTimeline,
    EAction_Export,
    EAction_CancelExport,
    EAction_ZoomIn,
    EAction_ZoomOut,
    EAction_ZoomFit,
    EAction_TogglePreview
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

    // Preview
    Player      *player;
    EPreview    preview;
    char        preview_target[ID_LEN];
    bool        preview_dirty;
    Texture2D   frame_texture;
    int64_t     mark_in_ms;             // Source-media times, -1 when unset
    int64_t     mark_out_ms;
    int64_t     tl_mark_in_ms;          // Timeline times, -1 when unset
    int64_t     tl_mark_out_ms;
    double      last_scrub_seek;

    // Timeline view
    int64_t     playhead_ms;
    float       px_per_ms;
    float       scroll_ms;
    bool        fit_pending;

    // Mouse drags
    EDrag       drag;
    int         drag_entry;
    Vector2     drag_start;
    char        drag_block[ID_LEN];
    int64_t     drag_delta_ms;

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

    // Prompt dialog
    EPrompt     prompt;
    char        prompt_title[160];
    char        prompt_text[PATH_LEN];
    char        prompt_target[ID_LEN];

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
    bool        modal;
} Editor;

static Editor ED;
// < TYPES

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

static void Label(const char *text, Vector2 position, Color tint, float size)
{
    GUI_DrawAdjustedTextEx(text, position, tint, Scale() * size, EDITOR_FONT);
}

static float LabelWidth(const char *text, float size)
{
    return GUI_MeasureText(text, EDITOR_FONT, Scale() * size).x;
}

static Rectangle TakeTop(Rectangle *area, float height)
{
    Rectangle top = { area->x, area->y, area->width, height };
    area->y      += height;
    area->height -= height;
    return top;
}

static Rectangle TakeBottom(Rectangle *area, float height)
{
    Rectangle bottom = { area->x, area->y + area->height - height, area->width, height };
    area->height    -= height;
    return bottom;
}

static Rectangle TakeLeft(Rectangle *area, float width)
{
    Rectangle left = { area->x, area->y, width, area->height };
    area->x       += width;
    area->width   -= width;
    return left;
}

static Rectangle TakeRight(Rectangle *area, float width)
{
    Rectangle right = { area->x + area->width - width, area->y, width, area->height };
    area->width    -= width;
    return right;
}

static Rectangle Inset(Rectangle shape, float amount)
{
    return (Rectangle){ shape.x + amount, shape.y + amount, shape.width - amount * 2, shape.height - amount * 2 };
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

// > PREVIEW
static void FitPreviewSize(int source_w, int source_h, int *out_w, int *out_h)
{
    if (source_w <= 0 || source_h <= 0) { source_w = 16; source_h = 9; }
    double ratio = (double)source_w / (double)source_h;
    int w = EDITOR_PREVIEW_MAX_W, h = (int)(EDITOR_PREVIEW_MAX_W / ratio);
    if (h > EDITOR_PREVIEW_MAX_H) { h = EDITOR_PREVIEW_MAX_H; w = (int)(EDITOR_PREVIEW_MAX_H * ratio); }
    if (source_w < w && source_h < h) { w = source_w; h = source_h; }
    *out_w = w & ~1;
    *out_h = h & ~1;
}

static Ffmpeg_Segment SegmentFor(const Media *media, int64_t start_ms, int64_t end_ms)
{
    Ffmpeg_Segment segment = { 0 };
    Util_CopyString(segment.path, sizeof(segment.path), media->path);
    segment.start_ms  = start_ms;
    segment.end_ms    = end_ms;
    segment.has_video = media->has_video && !media->missing;
    segment.has_audio = media->has_audio && !media->missing;
    return segment;
}

// Missing media plays as black + silence so the rest of the timeline can still be previewed.
static int BuildTimelineSegments(Timeline *timeline, Ffmpeg_Segment **out)
{
    *out = calloc((size_t)(timeline->entry_count > 0 ? timeline->entry_count : 1), sizeof(Ffmpeg_Segment));
    int count = 0;
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(&ED.project, timeline->entries[i]);
        if (block == NULL || Block_Duration(block) <= 0) continue;
        Media *media = Media_Find(&ED.project, block->media_id);
        if (media == NULL) {
            (*out)[count++] = (Ffmpeg_Segment){ .start_ms = block->start_ms, .end_ms = block->end_ms };
            continue;
        }
        (*out)[count++] = SegmentFor(media, block->start_ms, block->end_ms);
    }
    return count;
}

static void SetPlayerSource(Ffmpeg_Segment *segments, int count, int source_w, int source_h, double fps, int64_t seek_ms)
{
    Player_Config config = { .fps = fps, .audio_output = true };
    FitPreviewSize(source_w, source_h, &config.width, &config.height);
    if (config.fps <= 0 || config.fps > 60) config.fps = 30;
    Player_SetSource(ED.player, segments, count, config);
    if (seek_ms > 0) Player_Seek(ED.player, seek_ms);
}

static void PreviewMedia(const char *media_id, int64_t seek_ms)
{
    Media *media = Media_Find(&ED.project, media_id);
    if (media == NULL) return;
    Ffmpeg_Segment segment = SegmentFor(media, 0, media->duration_ms > 0 ? media->duration_ms : 1000);
    SetPlayerSource(&segment, 1, media->width, media->height, Ffmpeg_ParseRational(media->fps), seek_ms);
    ED.preview = EPreview_Media;
    Util_CopyString(ED.preview_target, sizeof(ED.preview_target), media_id);
    ED.mark_in_ms = ED.mark_out_ms = -1;
}

static void PreviewBlock(const char *block_id, int64_t seek_ms)
{
    Block *block = Block_Find(&ED.project, block_id);
    Media *media = block != NULL ? Media_Find(&ED.project, block->media_id) : NULL;
    if (block == NULL || media == NULL || Block_Duration(block) <= 0) return;
    Ffmpeg_Segment segment = SegmentFor(media, block->start_ms, block->end_ms);
    SetPlayerSource(&segment, 1, media->width, media->height, Ffmpeg_ParseRational(media->fps), seek_ms);
    ED.preview = EPreview_Block;
    Util_CopyString(ED.preview_target, sizeof(ED.preview_target), block_id);
    ED.mark_in_ms  = block->start_ms;
    ED.mark_out_ms = block->end_ms;
}

static void PreviewTimeline(int64_t seek_ms)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) return;
    Ffmpeg_Segment *segments = NULL;
    int count = BuildTimelineSegments(timeline, &segments);
    SetPlayerSource(segments, count, timeline->export.width, timeline->export.height,
        Ffmpeg_ParseRational(timeline->export.fps), seek_ms);
    free(segments);
    ED.preview = EPreview_Timeline;
    Util_CopyString(ED.preview_target, sizeof(ED.preview_target), timeline->id);
}

// After edits the player source may be stale: rebuild it at the same position.
static void RefreshPreview(void)
{
    if (!ED.preview_dirty) return;
    ED.preview_dirty = false;
    int64_t position = Player_Position(ED.player);
    bool playing     = Player_IsPlaying(ED.player);
    switch (ED.preview) {
    case EPreview_Timeline: PreviewTimeline(position); break;
    case EPreview_Block:
        if (Block_Find(&ED.project, ED.preview_target)) PreviewBlock(ED.preview_target, position);
        else { Player_Clear(ED.player); ED.preview = EPreview_None; }
        break;
    case EPreview_Media:
        if (Media_Find(&ED.project, ED.preview_target)) PreviewMedia(ED.preview_target, position);
        else { Player_Clear(ED.player); ED.preview = EPreview_None; }
        break;
    case EPreview_None: break;
    }
    if (playing) Player_Play(ED.player);
}

static void UploadFrame(void)
{
    int width = 0, height = 0;
    const unsigned char *pixels = Player_Frame(ED.player, &width, &height, NULL);
    if (pixels == NULL) return;
    bool size_changed = ED.frame_texture.id == 0 || ED.frame_texture.width != width || ED.frame_texture.height != height;
    if (size_changed) {
        if (ED.frame_texture.id != 0) UnloadTexture(ED.frame_texture);
        Image image = { .data = (void *)pixels, .width = width, .height = height, .mipmaps = 1, .format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
        ED.frame_texture = LoadTextureFromImage(image);
        SetTextureFilter(ED.frame_texture, TEXTURE_FILTER_BILINEAR);
    } else {
        UpdateTexture(ED.frame_texture, pixels);
    }
}

// Source media time for the current preview position (for IN/OUT marks).
static int64_t PreviewSourceTime(void)
{
    int64_t position = Player_Position(ED.player);
    if (ED.preview == EPreview_Block) {
        Block *block = Block_Find(&ED.project, ED.preview_target);
        return block != NULL ? block->start_ms + position : position;
    }
    return position;
}

static const char *PreviewMediaId(void)
{
    if (ED.preview == EPreview_Media) return ED.preview_target;
    if (ED.preview == EPreview_Block) {
        Block *block = Block_Find(&ED.project, ED.preview_target);
        return block != NULL ? block->media_id : NULL;
    }
    return NULL;
}

// IN/OUT apply to what the preview shows: source media time in Source view, timeline time in
// Timeline view. The two pairs of marks are kept apart, so switching views loses neither.
static void SetMark(bool is_in)
{
    bool timeline_view = ED.preview == EPreview_Timeline;
    int64_t time_ms = timeline_view ? Player_Position(ED.player) : PreviewSourceTime();
    if (timeline_view && is_in)  ED.tl_mark_in_ms  = time_ms;
    if (timeline_view && !is_in) ED.tl_mark_out_ms = time_ms;
    if (!timeline_view && is_in)  ED.mark_in_ms  = time_ms;
    if (!timeline_view && !is_in) ED.mark_out_ms = time_ms;
    char text[32];
    FormatShort(text, sizeof(text), time_ms);
    SetStatus(false, "%s %s (%s view). Press Add Block (B) to make a block from IN..OUT.",
        is_in ? "IN" : "OUT", text, timeline_view ? "timeline" : "source");
}

static void ClearTimelineMarks(void)
{
    ED.tl_mark_in_ms = ED.tl_mark_out_ms = -1;
}
// < PREVIEW

// > PROJECT STATE
static void AfterEdit(void)
{
    ED.signature     = Project_Signature(&ED.project);
    ED.preview_dirty = true;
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
    const char *autotest = getenv("VIDEO_GUI_AUTOTEST");
    if (autotest != NULL && autotest[0] != '\0') return;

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

static bool OpenProject(const char *dir)
{
    char root[PATH_LEN];
    if (!Project_Locate(dir, root, sizeof(root))) {
        if (!Project_Create(dir, NULL)) {
            SetStatus(true, "%s", Error_Get());
            return false;
        }
        Util_AbsolutePath(root, sizeof(root), dir);
        SetStatus(false, "Created new project in %s", root);
    }
    Project project;
    if (!Project_Open(&project, root)) {
        SetStatus(true, "%s", Error_Get());
        return false;
    }
    if (ED.has_project) Project_Free(&ED.project);
    Player_Clear(ED.player);
    ED.project          = project;
    ED.has_project      = true;
    ED.timeline_id[0]   = '\0';
    ClearTimelineMarks();
    ED.selected_entry   = -1;
    ED.selected_block[0] = ED.selected_media[0] = '\0';
    ED.preview          = EPreview_None;
    ED.fit_pending      = true;
    ED.playhead_ms      = 0;
    AfterEdit();
    PreviewTimeline(0);
    SetWindowTitle(TextFormat("%s - Flat Video Editor", ED.project.name));
    RememberProject(ED.project.root);
    if (ED.project.load_issue_count > 0) SetStatus(true, "Opened %s with %d unreadable file(s): run Validate", ED.project.name, ED.project.load_issue_count);
    else if (!ED.status[0]) SetStatus(false, "Opened %s", ED.project.root);
    return true;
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
    if (timeline != NULL && index >= 0 && index < timeline->entry_count) {
        Util_CopyString(ED.selected_block, sizeof(ED.selected_block), timeline->entries[index]);
        Block *block = SelectedBlock();
        if (block != NULL) Util_CopyString(ED.selected_media, sizeof(ED.selected_media), block->media_id);
        ED.inspector = EInspector_Block;
    }
}

static void ActionSplit(void)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) return;
    int index = EntryUnderPlayhead(timeline);
    if (index < 0) { SetStatus(true, "Split: put the playhead inside a timeline entry"); return; }
    int64_t offset = ED.playhead_ms - Timeline_EntryStart(&ED.project, timeline, index);
    if (!Timeline_SplitEntry(&ED.project, timeline, index, offset)) { SetStatus(true, "Split: %s", Error_Get()); return; }
    AfterEdit();
    SelectEntry(index + 1);
    SetStatus(false, "Split entry %d at %lld ms", index + 1, (long long)offset);
}

static void ActionRemoveEntry(void)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL || ED.selected_entry < 0) { SetStatus(true, "Select a timeline entry first"); return; }
    char removed[ID_LEN];
    Util_CopyString(removed, sizeof(removed), timeline->entries[ED.selected_entry]);
    if (!Timeline_Remove(&ED.project, timeline, ED.selected_entry)) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    SetStatus(false, "Removed '%s' from the timeline (the block is kept)", removed);
}

static void ActionDuplicateEntry(void)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL || ED.selected_entry < 0) { SetStatus(true, "Select a timeline entry first"); return; }
    if (!Timeline_DuplicateEntry(&ED.project, timeline, ED.selected_entry)) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    SelectEntry(ED.selected_entry + 1);
    SetStatus(false, "Duplicated entry");
}

typedef struct {
    char    media_id[ID_LEN];
    char    block_id[ID_LEN];
    int64_t start_ms;
    int64_t end_ms;
} Editor_Piece;

// Creates blocks from the timeline IN/OUT marks: one block per entry the range crosses, each a
// new range of that entry's media. The timeline itself does not change.
static void ActionAddBlockFromTimeline(void)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) { SetStatus(true, "Add Block: no timeline"); return; }
    if (ED.tl_mark_in_ms < 0 && ED.tl_mark_out_ms < 0) {
        SetStatus(true, "Add Block: mark IN (I) and OUT (O) on the timeline first");
        return;
    }
    int64_t total = Timeline_Duration(&ED.project, timeline);
    int64_t in    = ED.tl_mark_in_ms  >= 0 ? ED.tl_mark_in_ms  : 0;
    int64_t out   = ED.tl_mark_out_ms >= 0 ? ED.tl_mark_out_ms : total;
    if (out > total) out = total;
    if (out <= in) { SetStatus(true, "Add Block: OUT must be after IN"); return; }

    // Collect the pieces first: creating blocks reallocates the project's block array.
    Editor_Piece *pieces = calloc((size_t)(timeline->entry_count > 0 ? timeline->entry_count : 1), sizeof(Editor_Piece));
    if (pieces == NULL) { SetStatus(true, "Out of memory"); return; }
    int piece_count = 0;
    int64_t entry_start = 0;
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(&ED.project, timeline->entries[i]);
        if (block == NULL) continue;
        int64_t entry_end = entry_start + Block_Duration(block);
        int64_t from = in  > entry_start ? in  : entry_start;
        int64_t to   = out < entry_end   ? out : entry_end;
        if (to - from >= EDITOR_MIN_BLOCK_MS) {
            Editor_Piece *piece = &pieces[piece_count++];
            Util_CopyString(piece->media_id, sizeof(piece->media_id), block->media_id);
            Util_CopyString(piece->block_id, sizeof(piece->block_id), block->id);
            piece->start_ms = block->start_ms + (from - entry_start);
            piece->end_ms   = block->start_ms + (to - entry_start);
        }
        entry_start = entry_end;
    }

    char last_id[ID_LEN] = "";
    int created = 0;
    for (int i = 0; i < piece_count; i++) {
        char base[ID_LEN], id[ID_LEN];
        snprintf(base, sizeof(base), "%.50s_mark", pieces[i].block_id);
        bool ok = Block_UniqueId(&ED.project, base, id, sizeof(id)) &&
                  Block_Create(&ED.project, pieces[i].media_id, id, pieces[i].start_ms, pieces[i].end_ms, id);
        if (!ok) { SetStatus(true, "%s", Error_Get()); break; }
        Util_CopyString(last_id, sizeof(last_id), id);
        created++;
    }
    free(pieces);
    if (created == 0) {
        if (piece_count == 0) SetStatus(true, "Add Block: the marked range is empty");
        return;
    }
    AfterEdit();
    Util_CopyString(ED.selected_block, sizeof(ED.selected_block), last_id);
    ED.inspector = EInspector_Block;
    if (created == 1) SetStatus(false, "Created block '%s' from the timeline marks. Drag it into the timeline or press Append.", last_id);
    else              SetStatus(false, "Created %d blocks from the timeline marks (one per entry crossed)", created);
}

// Creates a block from the IN/OUT marks: of the source preview, or of the timeline.
static void ActionAddBlock(void)
{
    if (ED.preview == EPreview_Timeline) { ActionAddBlockFromTimeline(); return; }
    const char *media_id = PreviewMediaId();
    Media *media = media_id != NULL ? Media_Find(&ED.project, media_id) : NULL;
    if (media == NULL) { SetStatus(true, "Add Block: preview a media or block first, then mark IN (I) and OUT (O)"); return; }
    int64_t start = ED.mark_in_ms >= 0 ? ED.mark_in_ms : 0;
    int64_t end   = ED.mark_out_ms >= 0 ? ED.mark_out_ms : media->duration_ms;
    if (end <= start) { SetStatus(true, "Add Block: OUT must be after IN"); return; }
    char base[ID_LEN], id[ID_LEN];
    snprintf(base, sizeof(base), "%.50s_clip", media->id);
    if (!Block_UniqueId(&ED.project, base, id, sizeof(id))) { SetStatus(true, "%s", Error_Get()); return; }
    if (!Block_Create(&ED.project, media->id, id, start, end, id)) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    Util_CopyString(ED.selected_block, sizeof(ED.selected_block), id);
    ED.inspector = EInspector_Block;
    SetStatus(false, "Created block '%s' (%lld..%lld ms). Drag it into the timeline or press Append.", id, (long long)start, (long long)end);
}

static void ActionAppendBlock(void)
{
    Timeline *timeline = CurrentTimeline();
    Block *block = SelectedBlock();
    if (timeline == NULL || block == NULL) { SetStatus(true, "Select a block in the library first"); return; }
    if (!Timeline_Append(&ED.project, timeline, block->id)) { SetStatus(true, "%s", Error_Get()); return; }
    AfterEdit();
    SetStatus(false, "Appended '%s' to %s", block->id, timeline->id);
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

static void ImportPath(const char *path)
{
    Media *media = NULL;
    if (!Media_Import(&ED.project, path, NULL, false, &media)) { SetStatus(true, "Import: %s", Error_Get()); return; }
    char id[ID_LEN];
    Util_CopyString(id, sizeof(id), media->id);
    AfterEdit();
    Util_CopyString(ED.selected_media, sizeof(ED.selected_media), id);
    ED.inspector = EInspector_Media;
    PreviewMedia(id, 0);
    SetStatus(false, "Imported '%s'", id);
}

static void StartExport(const char *output)
{
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL || ED.exporting) return;
    Ffmpeg_FreeExport(&ED.export_job);
    ED.export_job = (Ffmpeg_Export){ 0 };
    ED.export_job.settings = timeline->export;
    if (!Timeline_BuildSegments(&ED.project, timeline, &ED.export_job.segments, &ED.export_job.segment_count)) {
        SetStatus(true, "Export: %s", Error_Get());
        return;
    }
    if (!Util_AbsolutePath(ED.export_job.output_path, sizeof(ED.export_job.output_path), output)) return;
    char dir[PATH_LEN], cache[PATH_LEN];
    Util_DirName(dir, sizeof(dir), ED.export_job.output_path);
    Project_Path(&ED.project, "cache", cache, sizeof(cache));
    Util_MakeDirs(dir);
    Util_MakeDirs(cache);
    Project_Path(&ED.project, "cache/export.log", ED.export_job.log_path, sizeof(ED.export_job.log_path));
    for (int i = 0; i < ED.export_job.segment_count; i++) {
        ED.export_job.total_ms += ED.export_job.segments[i].end_ms - ED.export_job.segments[i].start_ms;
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
    if (count == 0) SetStatus(false, "Validate: no problems (%d media, %d blocks, %d timelines)", ED.project.media_count, ED.project.block_count, ED.project.timeline_count);
    else            SetStatus(true, "Validate: %d problem(s). First: %s", count, issues.items[0]);
    for (int i = 0; i < issues.count; i++) fprintf(stderr, "validate: %s\n", issues.items[i]);
    Project_FreeIssues(&issues);
}

static void ZoomAround(float factor, float anchor_x, Rectangle area)
{
    float anchor_ms = ED.scroll_ms + (anchor_x - area.x) / ED.px_per_ms;
    ED.px_per_ms    = ClampFloat(ED.px_per_ms * factor, 0.0005f, 2.0f);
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
    case EAction_Quit:              ED.quit = true; break;
    case EAction_Split:             ActionSplit(); break;
    case EAction_RemoveEntry:       ActionRemoveEntry(); break;
    case EAction_DuplicateEntry:    ActionDuplicateEntry(); break;
    case EAction_AddBlock:          ActionAddBlock(); break;
    case EAction_AppendBlock:       ActionAppendBlock(); break;
    case EAction_DeleteBlock:       ActionDeleteBlock(); break;
    case EAction_DuplicateBlock:    ActionDuplicateBlock(); break;
    case EAction_Import:            OpenPrompt(EPrompt_Import, "Import media file (path, or drop files on the window):", ""); break;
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
    case EAction_NewTimeline:       OpenPrompt(EPrompt_NewTimeline, "New timeline id:", ""); break;
    case EAction_SwitchTimeline:
        Util_CopyString(ED.timeline_id, sizeof(ED.timeline_id), ED.action_arg);
        ED.selected_entry = -1;
        ED.fit_pending    = true;
        ED.playhead_ms    = 0;
        ClearTimelineMarks();
        ED.loaded_timeline[0] = '\0';
        PreviewTimeline(0);
        break;
    case EAction_Export:
        if (timeline == NULL) break;
        if (ED.exporting) { SetStatus(true, "An export is already running"); break; }
        {
            char output[PATH_LEN], relative[PATH_LEN];
            snprintf(relative, sizeof(relative), "export/%s.mp4", timeline->id);
            Project_Path(&ED.project, relative, output, sizeof(output));
            OpenPrompt(EPrompt_Export, TextFormat("Export '%s' to:", timeline->id), output);
        }
        break;
    case EAction_CancelExport:      if (ED.exporting) ED.export_job.cancel = true; break;
    case EAction_ZoomIn:            ZoomAround(1.5f, timeline_area.x + timeline_area.width / 2, timeline_area); break;
    case EAction_ZoomOut:           ZoomAround(1.0f / 1.5f, timeline_area.x + timeline_area.width / 2, timeline_area); break;
    case EAction_ZoomFit:           ED.fit_pending = true; break;
    case EAction_TogglePreview:
        if (ED.preview == EPreview_Timeline) {
            if (ED.selected_block[0])      PreviewBlock(ED.selected_block, 0);
            else if (ED.selected_media[0]) PreviewMedia(ED.selected_media, 0);
            else SetStatus(true, "Source view: select a media or a block in the library first");
        } else {
            PreviewTimeline(ED.playhead_ms);
        }
        break;
    }
}

static void SubmitPrompt(void)
{
    EPrompt prompt = ED.prompt;
    ED.prompt = EPrompt_None;
    GUI_CTX.temp->control_focus_ptr = NULL;
    char text[PATH_LEN];
    Util_CopyString(text, sizeof(text), ED.prompt_text);
    char *value = Util_Trim(text);
    if (value[0] == '\0') return;

    switch (prompt) {
    case EPrompt_OpenProject: OpenProject(value); break;
    case EPrompt_Import:      ImportPath(value); break;
    case EPrompt_Relink:
        if (Media_Relink(&ED.project, ED.prompt_target, value)) { AfterEdit(); SetStatus(false, "Relinked '%s'", ED.prompt_target); }
        else SetStatus(true, "Relink: %s", Error_Get());
        break;
    case EPrompt_NewTimeline:
        if (Timeline_Create(&ED.project, value, value)) {
            AfterEdit();
            Util_CopyString(ED.action_arg, sizeof(ED.action_arg), value);
            RunAction(EAction_SwitchTimeline, (Rectangle){ 0 });
            SetStatus(false, "Created timeline '%s'", value);
        } else {
            SetStatus(true, "%s", Error_Get());
        }
        break;
    case EPrompt_Export: StartExport(value); break;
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
        MenuItem(4, "Quit", EAction_Quit);
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, 4));
}

static void Menu_Edit(void)
{
    GUI_BeginOverlay(true, true);
        MenuItem(1, "Split  S", EAction_Split);
        MenuItem(2, "Duplicate entry", EAction_DuplicateEntry);
        MenuItem(3, "Remove entry  Del", EAction_RemoveEntry);
        MenuItem(4, "Duplicate block", EAction_DuplicateBlock);
        MenuItem(5, "Delete block", EAction_DeleteBlock);
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, 5));
}

static void Menu_Media(void)
{
    GUI_BeginOverlay(true, true);
        MenuItem(1, "Import...", EAction_Import);
        MenuItem(2, "Relink...", EAction_Relink);
        MenuItem(3, "Refresh info", EAction_RefreshMedia);
        MenuItem(4, "Add block  B", EAction_AddBlock);
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, 4));
}

static void Menu_Timeline(void)
{
    GUI_Opt opt = (GUI_Opt){ .colors = GUI_OverlayColors(), .font = EDITOR_FONT };
    GUI_BeginOverlay(true, true);
        MenuItem(1, "New...", EAction_NewTimeline);
        MenuItem(2, "Zoom to fit", EAction_ZoomFit);
        int row = 3;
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

static void Menu_Export(void)
{
    GUI_BeginOverlay(true, true);
        MenuItem(1, "Export...  Ctrl+E", EAction_Export);
        MenuItem(2, "Cancel export", EAction_CancelExport);
    GUI_EndOverlay(GUI_GridBetween(-1, 1, -1, 2));
}

static void DrawMenuBar(Rectangle bar)
{
    static const int file_owner = 0, edit_owner = 0, media_owner = 0, timeline_owner = 0, export_owner = 0;
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(bar, colors.bg_color_2);
    GUI_GridReset(bar);
    GUI_GridForXY(190 * Scale(), bar.height, 0);
    GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &file_owner, "File", NULL, Menu_File);
    if (ED.has_project) {
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &edit_owner, "Edit", NULL, Menu_Edit);
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &media_owner, "Media", NULL, Menu_Media);
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &timeline_owner, "Timeline", NULL, Menu_Timeline);
        GUI_ButtonMenu(GUI_MakeBox(GUI_GridNextX()), &export_owner, "Export", NULL, Menu_Export);
    }
    if (ED.has_project) {
        float menus_end = bar.x + 5 * 190 * Scale() + 16;
        const char *title = TextFormat("%s  [%s]", ED.project.name, ED.project.root);
        float x = FloatMax(menus_end, bar.x + bar.width - LabelWidth(title, 0.85f) - 16 * Scale());
        BeginScissorModeRect((Rectangle){ menus_end, bar.y, bar.width - menus_end, bar.height });
        Label(title, (Vector2){ x, bar.y + 2 * Scale() }, colors.tx_color_0, 0.85f);
        EndScissorMode();
    }
}
// < MENUS

// > LIBRARY PANEL
static void DrawListHeader(Rectangle *area, const char *title)
{
    GUI_ThemeColors colors = Colors();
    Rectangle header = TakeTop(area, RowHeight() * 0.8f);
    DrawRectangleRec(header, colors.bg_color_3);
    Label(title, (Vector2){ header.x + 4 * Scale(), header.y }, colors.tx_color_0, 0.8f);
}

static bool ListScroll(Rectangle area, float *scroll, float content_height)
{
    bool hovered = CheckCollisionPointRec(GetMousePosition(), area) && MouseFree();
    if (hovered) *scroll -= GetMouseWheelMove() * RowHeight();
    float max_scroll = content_height - area.height;
    if (*scroll > max_scroll) *scroll = max_scroll;
    if (*scroll < 0) *scroll = 0;
    return hovered;
}

// Broky controls end the scissor mode themselves, so list items re-apply the clip after each
// control, and the header and buttons are drawn last, on top of any overflow.
static void DrawMediaList(Rectangle area)
{
    Rectangle full    = area;
    TakeTop(&area, RowHeight() * 0.8f);
    Rectangle buttons = TakeBottom(&area, RowHeight());

    float item_h = RowHeight() * 1.6f;
    ListScroll(area, &ED.media_scroll, item_h * (float)ED.project.media_count);
    GUI_ThemeColors colors = Colors();
    BeginScissorModeRect(area);
    for (int i = 0; i < ED.project.media_count; i++) {
        Media *media = &ED.project.media[i];
        Rectangle item = { area.x, area.y + item_h * (float)i - ED.media_scroll, area.width, item_h - 2 };
        if (item.y + item.height < area.y || item.y > area.y + area.height) continue;
        bool selected = strcmp(media->id, ED.selected_media) == 0;
        GUI_Box box = GUI_MakeBoxColor(item, selected ? EGUI_ThemeColor_Green : (media->missing ? EGUI_ThemeColor_Red : EGUI_ThemeColor_Gray));
        float thumb_w = item_h * 16.0f / 9.0f;
        bool clicked_area = CheckCollisionPointRec(GetMousePosition(), area);
        if (GUI_Button(box, "", NULL) && clicked_area) {
            Util_CopyString(ED.selected_media, sizeof(ED.selected_media), media->id);
            ED.inspector = EInspector_Media;
            PreviewMedia(media->id, 0);
        }
        BeginScissorModeRect(area);
        Rectangle thumb = { item.x + 3, item.y + 3, thumb_w - 6, item.height - 6 };
        DrawRectangleRec(thumb, BLACK);
        Texture2D *texture = Thumbs_Get(media, media->duration_ms > 2000 ? 1000 : 0);
        if (texture != NULL) GUI_Image(*texture, thumb);
        BeginScissorModeRect(area);
        char duration[32];
        FormatShort(duration, sizeof(duration), media->duration_ms);
        float text_x = item.x + thumb_w + 2;
        Label(media->id, (Vector2){ text_x, item.y }, colors.tx_color_0, 0.85f);
        const char *details = media->missing ? "MISSING - relink" :
            TextFormat("%s  %dx%d%s", duration, media->width, media->height, media->has_audio ? "" : "  no audio");
        Label(details, (Vector2){ text_x, item.y + item_h * 0.45f }, media->missing ? RED : colors.tx_color_1, 0.7f);
    }
    EndScissorMode();

    DrawListHeader(&full, TextFormat("MEDIA (%d)", ED.project.media_count));
    GUI_GridReset(buttons);
    GUI_GridForXY(buttons.width / 2, buttons.height, 0);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Import", NULL)) ED.action = EAction_Import;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Relink", NULL)) ED.action = EAction_Relink;
}

static void DrawBlockList(Rectangle area)
{
    Rectangle full    = area;
    TakeTop(&area, RowHeight() * 0.8f);
    Rectangle buttons = TakeBottom(&area, RowHeight());

    float item_h = RowHeight() * 0.9f;
    ListScroll(area, &ED.block_scroll, item_h * (float)ED.project.block_count);
    GUI_ThemeColors colors = Colors();
    BeginScissorModeRect(area);
    for (int i = 0; i < ED.project.block_count; i++) {
        Block *block = &ED.project.blocks[i];
        Rectangle item = { area.x, area.y + item_h * (float)i - ED.block_scroll, area.width, item_h - 1 };
        if (item.y + item.height < area.y || item.y > area.y + area.height) continue;
        bool selected = strcmp(block->id, ED.selected_block) == 0;
        GUI_Box box = GUI_MakeBoxColor(item, selected ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray);
        bool inside = CheckCollisionPointRec(GetMousePosition(), area);
        if (GUI_Button(box, "", NULL) && inside) {
            Util_CopyString(ED.selected_block, sizeof(ED.selected_block), block->id);
            Util_CopyString(ED.selected_media, sizeof(ED.selected_media), block->media_id);
            ED.selected_entry = -1;
            ED.inspector = EInspector_Block;
            PreviewBlock(block->id, 0);
            ED.drag = EDrag_LibraryPending;
            ED.drag_start = GetMousePosition();
            Util_CopyString(ED.drag_block, sizeof(ED.drag_block), block->id);
        }
        BeginScissorModeRect(area);
        DrawRectangle((int)item.x + 2, (int)item.y + 3, (int)(5 * Scale()), (int)item.height - 6, MediaColor(block->media_id));
        char duration[32];
        FormatShort(duration, sizeof(duration), Block_Duration(block));
        Label(block->name, (Vector2){ item.x + 8 * Scale(), item.y - 2 * Scale() }, colors.tx_color_0, 0.8f);
        const char *right = TextFormat("%s", duration);
        Label(right, (Vector2){ item.x + item.width - LabelWidth(right, 0.7f) - 10 * Scale(), item.y }, colors.tx_color_1, 0.7f);
    }
    EndScissorMode();

    DrawListHeader(&full, TextFormat("BLOCKS (%d)", ED.project.block_count));
    GUI_GridReset(buttons);
    GUI_GridForXY(buttons.width / 2, buttons.height, 0);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Add Block", NULL)) ED.action = EAction_AddBlock;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Append", NULL))    ED.action = EAction_AppendBlock;
}

static void DrawLibrary(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(area, colors.bg_color_1);
    Rectangle media_area = TakeTop(&area, area.height * 0.5f);
    DrawMediaList(Inset(media_area, 2));
    DrawBlockList(Inset(area, 2));
}
// < LIBRARY PANEL

// > PREVIEW PANEL
static void DrawScrubBar(Rectangle bar)
{
    GUI_ThemeColors colors = Colors();
    int64_t duration = Player_Duration(ED.player);
    DrawRectangleRec(bar, colors.bg_color_3);
    if (duration <= 0) return;

    // Marks are stored in source time; show them relative to the preview.
    int64_t base = 0;
    if (ED.preview == EPreview_Block) {
        Block *block = Block_Find(&ED.project, ED.preview_target);
        if (block != NULL) base = block->start_ms;
    }
    bool timeline_view = ED.preview == EPreview_Timeline;
    int64_t mark_in  = timeline_view ? ED.tl_mark_in_ms  : ED.mark_in_ms;
    int64_t mark_out = timeline_view ? ED.tl_mark_out_ms : ED.mark_out_ms;
    bool show_marks = ED.preview != EPreview_None;
    if (show_marks && (mark_in >= 0 || mark_out >= 0)) {
        int64_t in  = mark_in  >= 0 ? mark_in - base : 0;
        int64_t out = mark_out >= 0 ? mark_out - base : duration;
        float x0 = bar.x + bar.width * (float)in / (float)duration;
        float x1 = bar.x + bar.width * (float)out / (float)duration;
        DrawRectangleRec((Rectangle){ x0, bar.y, x1 - x0, bar.height }, ColorAlpha(GOLD, 0.35f));
    }
    float x = bar.x + bar.width * (float)Player_Position(ED.player) / (float)duration;
    DrawRectangleRec((Rectangle){ bar.x, bar.y + bar.height - 3, x - bar.x, 3 }, SKYBLUE);
    DrawRectangleRec((Rectangle){ x - 1, bar.y, 3, bar.height }, WHITE);

    bool hovered = CheckCollisionPointRec(GetMousePosition(), bar) && MouseFree();
    if (hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) ED.drag = EDrag_Scrub;
    if (ED.drag == EDrag_Scrub) {
        float ratio = ClampFloat((GetMousePosition().x - bar.x) / bar.width, 0, 1);
        int64_t target = (int64_t)(ratio * (float)duration);
        bool released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
        // Throttle seeks while dragging: each one restarts the decoders.
        if (released || GetTime() - ED.last_scrub_seek > 0.08) {
            Player_Seek(ED.player, target);
            ED.last_scrub_seek = GetTime();
        }
        if (released) ED.drag = EDrag_None;
    }
}

static void DrawPreview(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(area, colors.bg_color_3);
    Rectangle controls = TakeBottom(&area, RowHeight());
    Rectangle scrub    = TakeBottom(&area, 14 * Scale());
    Rectangle info     = TakeTop(&area, RowHeight() * 0.8f);
    Rectangle screen   = Inset(area, 4);

    const char *mode =
        ED.preview == EPreview_Timeline ? TextFormat("TIMELINE  %s", ED.preview_target) :
        ED.preview == EPreview_Block    ? TextFormat("BLOCK  %s", ED.preview_target) :
        ED.preview == EPreview_Media    ? TextFormat("SOURCE  %s", ED.preview_target) : "NO PREVIEW";
    // Red badge: the active view decides what IN/OUT, Add Block and the transport act on.
    float badge_w = LabelWidth(mode, 0.8f) + 16 * Scale();
    DrawRectangleRec((Rectangle){ info.x + 2, info.y + 1, badge_w, info.height - 2 }, ED.preview == EPreview_None ? colors.bg_color_2 : RED);
    Label(mode, (Vector2){ info.x + 2 + 8 * Scale(), info.y }, WHITE, 0.8f);
    char position[32], duration[32];
    FormatShort(position, sizeof(position), Player_Position(ED.player));
    FormatShort(duration, sizeof(duration), Player_Duration(ED.player));
    const char *clock = TextFormat("%s / %s", position, duration);
    Label(clock, (Vector2){ info.x + info.width - LabelWidth(clock, 0.8f) - 10, info.y }, colors.tx_color_0, 0.8f);

    DrawRectangleRec(screen, BLACK);
    if (ED.frame_texture.id != 0 && Player_HasSource(ED.player)) GUI_Image(ED.frame_texture, screen);

    DrawScrubBar(Inset(scrub, 1));

    GUI_GridReset(controls);
    float column_w = controls.width / 10.0f;
    GUI_GridForXY(column_w, controls.height, 0);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "|<", NULL)) Player_Seek(ED.player, 0);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "<", NULL))  Player_StepFrame(ED.player, -1);
    if (GUI_Button(GUI_MakeBoxColor(GUI_GridNextX(), EGUI_ThemeColor_Green), Player_IsPlaying(ED.player) ? "Pause" : "Play", NULL)) Player_Toggle(ED.player);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), ">", NULL))  Player_StepFrame(ED.player, +1);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), ">|", NULL)) Player_Seek(ED.player, Player_Duration(ED.player));
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Stop", NULL)) Player_Stop(ED.player);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "In", NULL))   SetMark(true);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Out", NULL))  SetMark(false);
    // The view switch is red: it changes what IN/OUT, Add Block and the transport act on.
    bool timeline_mode = ED.preview == EPreview_Timeline;
    Rectangle view_button = { controls.x + 8 * column_w, controls.y, 2 * column_w, controls.height };
    if (GUI_Button(GUI_MakeBoxColor(view_button, EGUI_ThemeColor_Red),
                   timeline_mode ? "View: Source (Tab)" : "View: Timeline (Tab)", NULL)) ED.action = EAction_TogglePreview;
    DrawRectangleLinesEx(Inset(view_button, 1), 3, RED);
}
// < PREVIEW PANEL

// > INSPECTOR PANEL
static void InspectorLine(Rectangle *area, const char *label, const char *value, Color tint)
{
    GUI_ThemeColors colors = Colors();
    Rectangle row = TakeTop(area, RowHeight() * 0.75f);
    Label(label, (Vector2){ row.x + 4, row.y }, colors.tx_color_1, 0.75f);
    Label(value, (Vector2){ row.x + row.width * 0.32f, row.y }, tint, 0.75f);
}

static Rectangle InspectorField(Rectangle *area, const char *label)
{
    GUI_ThemeColors colors = Colors();
    Rectangle row = TakeTop(area, RowHeight());
    Label(label, (Vector2){ row.x + 4, row.y + 2 * Scale() }, colors.tx_color_1, 0.75f);
    return (Rectangle){ row.x + row.width * 0.32f, row.y + 1, row.width * 0.68f - 4, row.height - 2 };
}

static bool InspectorButton(Rectangle *area, const char *text, EGUI_ThemeColor color)
{
    Rectangle row = TakeTop(area, RowHeight());
    return GUI_Button(GUI_MakeBoxColor(Inset(row, 1), color), text, NULL);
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

static void DrawBlockInspector(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    Block *block = SelectedBlock();
    if (block == NULL) {
        InspectorLine(&area, "", "Select a block or entry", colors.tx_color_1);
        return;
    }
    LoadBlockFields(block);
    Media *media = Media_Find(&ED.project, block->media_id);
    int uses = Block_ReferenceCount(&ED.project, block->id);

    InspectorLine(&area, "Block", block->id, colors.tx_color_0);
    GUI_Input(GUI_MakeBox(InspectorField(&area, "Name")), ED.field_name, ED.field_name, sizeof(ED.field_name), EGUI_Input_Text);
    InspectorLine(&area, "Source", media == NULL ? TextFormat("%s (unknown)", block->media_id) :
                  media->missing ? TextFormat("%s (MISSING)", media->id) : media->id,
                  media == NULL || media->missing ? RED : colors.tx_color_0);
    GUI_Input(GUI_MakeBox(InspectorField(&area, "In ms")), ED.field_start, ED.field_start, sizeof(ED.field_start), EGUI_Input_Int);
    GUI_Input(GUI_MakeBox(InspectorField(&area, "Out ms")), ED.field_end, ED.field_end, sizeof(ED.field_end), EGUI_Input_Int);
    char duration[32], media_duration[32];
    FormatShort(duration, sizeof(duration), Block_Duration(block));
    FormatShort(media_duration, sizeof(media_duration), media != NULL ? media->duration_ms : 0);
    InspectorLine(&area, "Duration", duration, colors.tx_color_0);
    InspectorLine(&area, "Media len", media_duration, colors.tx_color_1);
    InspectorLine(&area, "Used", TextFormat("%d time(s) in timelines", uses), colors.tx_color_0);
    if (ED.selected_entry >= 0) InspectorLine(&area, "Entry", TextFormat("#%d in %s", ED.selected_entry + 1, ED.timeline_id), SKYBLUE);
    TakeTop(&area, 6);

    bool enter = IsKeyPressed(KEY_ENTER) && (GUI_CTX.temp->control_focus_ptr == ED.field_name ||
                 GUI_CTX.temp->control_focus_ptr == ED.field_start || GUI_CTX.temp->control_focus_ptr == ED.field_end);
    if (InspectorButton(&area, uses > 1 ? "Apply (all uses)" : "Apply", EGUI_ThemeColor_Green) || enter) ApplyBlockFields(block, false);
    if (ED.selected_entry >= 0 && uses > 1 && InspectorButton(&area, "Apply to this entry only", EGUI_ThemeColor_Abstractica)) ApplyBlockFields(block, true);
    if (InspectorButton(&area, "Preview block", EGUI_ThemeColor_Gray)) PreviewBlock(block->id, 0);
    if (InspectorButton(&area, "Append to timeline", EGUI_ThemeColor_Gray)) ED.action = EAction_AppendBlock;
    if (InspectorButton(&area, "Duplicate block", EGUI_ThemeColor_Gray)) ED.action = EAction_DuplicateBlock;
    if (InspectorButton(&area, "Delete block", EGUI_ThemeColor_Red)) ED.action = EAction_DeleteBlock;
}

static void DrawMediaInspector(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    Media *media = SelectedMedia();
    if (media == NULL) {
        InspectorLine(&area, "", "Select a media", colors.tx_color_1);
        return;
    }
    char duration[32];
    FormatShort(duration, sizeof(duration), media->duration_ms);
    InspectorLine(&area, "Media", media->id, colors.tx_color_0);
    InspectorLine(&area, "File", Util_BaseName(media->path), colors.tx_color_0);
    InspectorLine(&area, "Status", media->missing ? "MISSING" : "ok", media->missing ? RED : GREEN);
    InspectorLine(&area, "Duration", duration, colors.tx_color_0);
    if (media->has_video) {
        InspectorLine(&area, "Video", TextFormat("%dx%d %s", media->width, media->height, media->video_codec), colors.tx_color_0);
        InspectorLine(&area, "FPS", media->fps, colors.tx_color_0);
    }
    InspectorLine(&area, "Audio", media->has_audio ? TextFormat("%s %d Hz %dch", media->audio_codec, media->sample_rate, media->channels) : "none", colors.tx_color_0);
    TakeTop(&area, 6);
    if (InspectorButton(&area, "Preview source", EGUI_ThemeColor_Gray)) PreviewMedia(media->id, 0);
    if (InspectorButton(&area, "Relink...", EGUI_ThemeColor_Abstractica)) ED.action = EAction_Relink;
    if (InspectorButton(&area, "Refresh info", EGUI_ThemeColor_Gray)) ED.action = EAction_RefreshMedia;
    if (InspectorButton(&area, "Remove from library", EGUI_ThemeColor_Red)) {
        char id[ID_LEN];
        Util_CopyString(id, sizeof(id), media->id);
        if (Media_Remove(&ED.project, id)) { AfterEdit(); SetStatus(false, "Removed media '%s' (file untouched)", id); }
        else SetStatus(true, "%s", Error_Get());
    }
}

static void DrawTimelineInspector(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) return;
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
    InspectorLine(&area, "Timeline", timeline->id, colors.tx_color_0);
    InspectorLine(&area, "Entries", TextFormat("%d", timeline->entry_count), colors.tx_color_0);
    InspectorLine(&area, "Duration", duration, colors.tx_color_0);
    GUI_Input(GUI_MakeBox(InspectorField(&area, "Name")), ED.field_tl_name, ED.field_tl_name, sizeof(ED.field_tl_name), EGUI_Input_Text);
    GUI_Input(GUI_MakeBox(InspectorField(&area, "Width")), ED.field_width, ED.field_width, sizeof(ED.field_width), EGUI_Input_Int);
    GUI_Input(GUI_MakeBox(InspectorField(&area, "Height")), ED.field_height, ED.field_height, sizeof(ED.field_height), EGUI_Input_Int);
    GUI_Input(GUI_MakeBox(InspectorField(&area, "FPS")), ED.field_fps, ED.field_fps, sizeof(ED.field_fps), EGUI_Input_Text);
    GUI_Input(GUI_MakeBox(InspectorField(&area, "CRF")), ED.field_crf, ED.field_crf, sizeof(ED.field_crf), EGUI_Input_Int);
    TakeTop(&area, 6);
    if (InspectorButton(&area, "Apply", EGUI_ThemeColor_Green)) {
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
            if (Timeline_Save(&ED.project, timeline)) { AfterEdit(); SetStatus(false, "Saved timeline settings"); }
            else SetStatus(true, "%s", Error_Get());
        }
    }
    if (InspectorButton(&area, "Export...", EGUI_ThemeColor_Abstractica)) ED.action = EAction_Export;
    if (InspectorButton(&area, "New timeline...", EGUI_ThemeColor_Gray)) ED.action = EAction_NewTimeline;
}

static void DrawInspector(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(area, colors.bg_color_1);
    area = Inset(area, 2);
    Rectangle tabs = TakeTop(&area, RowHeight());
    GUI_GridReset(tabs);
    GUI_GridForXY(tabs.width / 3, tabs.height, 0);
    const char *names[] = { "Block", "Media", "Timeline" };
    for (int i = 0; i < 3; i++) {
        bool active = (int)ED.inspector == i;
        if (GUI_Button(GUI_MakeBoxColor(GUI_GridNextX(), active ? EGUI_ThemeColor_Green : EGUI_ThemeColor_Gray), names[i], NULL)) ED.inspector = (EInspector)i;
    }
    TakeTop(&area, 4);
    BeginScissorModeRect(area);
    switch (ED.inspector) {
    case EInspector_Block:    DrawBlockInspector(area); break;
    case EInspector_Media:    DrawMediaInspector(area); break;
    case EInspector_Timeline: DrawTimelineInspector(area); break;
    }
    EndScissorMode();
}
// < INSPECTOR PANEL

// > TOOLBAR
static void DrawToolbar(Rectangle bar)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(bar, colors.bg_color_2);
    GUI_GridReset(bar);
    GUI_GridForXY(170 * Scale(), bar.height, 0);
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Split", NULL))     ED.action = EAction_Split;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Remove", NULL))    ED.action = EAction_RemoveEntry;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Duplicate", NULL)) ED.action = EAction_DuplicateEntry;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Add Block", NULL)) ED.action = EAction_AddBlock;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Zoom -", NULL))    ED.action = EAction_ZoomOut;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Zoom +", NULL))    ED.action = EAction_ZoomIn;
    if (GUI_Button(GUI_MakeBox(GUI_GridNextX()), "Fit", NULL))       ED.action = EAction_ZoomFit;
    Timeline *timeline = CurrentTimeline();
    if (timeline != NULL) {
        const char *text = TextFormat("Timeline: %s  \"%s\"", timeline->id, timeline->name);
        Label(text, (Vector2){ bar.x + bar.width - LabelWidth(text, 0.8f) - 12, bar.y + 2 }, SKYBLUE, 0.8f);
    }
}
// < TOOLBAR

// > TIMELINE PANEL
static float TimeToX(Rectangle area, int64_t ms)
{
    return area.x + ((float)ms - ED.scroll_ms) * ED.px_per_ms;
}

static int64_t XToTime(Rectangle area, float x)
{
    float ms = ED.scroll_ms + (x - area.x) / ED.px_per_ms;
    return ms < 0 ? 0 : (int64_t)ms;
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

static void DrawRuler(Rectangle ruler)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(ruler, colors.bg_color_2);
    static const int64_t steps[] = { 100, 250, 500, 1000, 2000, 5000, 10000, 15000, 30000, 60000, 120000, 300000, 600000, 1800000 };
    int64_t step = steps[0];
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        step = steps[i];
        if ((float)step * ED.px_per_ms >= 90 * Scale()) break;
    }
    int64_t first = ((int64_t)ED.scroll_ms / step) * step;
    int64_t last  = (int64_t)(ED.scroll_ms + ruler.width / ED.px_per_ms);
    for (int64_t t = first; t <= last; t += step) {
        float x = TimeToX(ruler, t);
        if (x < ruler.x) continue;
        DrawLine((int)x, (int)(ruler.y + ruler.height * 0.5f), (int)x, (int)(ruler.y + ruler.height), colors.tx_color_1);
        const char *text = step < 1000 ? TextFormat("%.2fs", (double)t / 1000.0) :
                           t >= 60000 ? TextFormat("%lld:%02lld", (long long)(t / 60000), (long long)((t / 1000) % 60)) :
                                        TextFormat("%llds", (long long)(t / 1000));
        Label(text, (Vector2){ x + 2, ruler.y - 5 * Scale() }, colors.tx_color_1, 0.6f);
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

static void SeekTimeline(int64_t ms)
{
    ED.playhead_ms = ms;
    if (ED.preview != EPreview_Timeline) PreviewTimeline(ms);
    else Player_Seek(ED.player, ms);
}

static void DrawTimeline(Rectangle area)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(area, colors.bg_color_3);
    Timeline *timeline = CurrentTimeline();
    if (timeline == NULL) return;
    int64_t total = Timeline_Duration(&ED.project, timeline);

    Rectangle ruler = TakeTop(&area, 18 * Scale());
    Rectangle scrollbar = TakeBottom(&area, 10 * Scale());
    Rectangle track = Inset(area, 4);

    if (ED.fit_pending && track.width > 0) {
        ED.px_per_ms   = (track.width - 20) / (float)(total > 1000 ? total : 1000);
        ED.scroll_ms   = 0;
        ED.fit_pending = false;
    }
    if (ED.px_per_ms <= 0) ED.px_per_ms = 0.05f;

    Vector2 mouse = GetMousePosition();
    bool over_ruler = CheckCollisionPointRec(mouse, ruler) && MouseFree();
    bool over_track = CheckCollisionPointRec(mouse, (Rectangle){ track.x, ruler.y, track.width, track.y + track.height - ruler.y }) && MouseFree();

    // Wheel: scroll; Ctrl+wheel: zoom around the mouse.
    float wheel = GetMouseWheelMove();
    if (over_track && wheel != 0) {
        bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
        if (ctrl) ZoomAround(wheel > 0 ? 1.25f : 0.8f, mouse.x, track);
        else      ED.scroll_ms -= wheel * 80.0f / ED.px_per_ms;
    }
    float view_ms = track.width / ED.px_per_ms;
    float max_scroll = (float)total - view_ms * 0.5f;
    if (ED.scroll_ms > max_scroll) ED.scroll_ms = max_scroll;
    if (ED.scroll_ms < 0) ED.scroll_ms = 0;

    DrawRuler((Rectangle){ track.x, ruler.y, track.width, ruler.height });
    if (over_ruler && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) ED.drag = EDrag_Playhead;

    // Entries
    BeginScissorModeRect((Rectangle){ track.x, ruler.y, track.width, track.height + ruler.height });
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
            if (ED.drag == EDrag_TrimStart) x0 -= (float)ED.drag_delta_ms * ED.px_per_ms * -1.0f;
            else                            x1 += (float)ED.drag_delta_ms * ED.px_per_ms;
        }
        if (block == NULL) {
            Rectangle missing = { x0, track.y, 10 * Scale(), track.height };
            DrawRectangleRec(missing, RED);
            Label(TextFormat("missing: %s", timeline->entries[i]), (Vector2){ x0 + 12 * Scale(), track.y }, RED, 0.6f);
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
                    BeginScissorModeRect((Rectangle){ track.x, ruler.y, track.width, track.height + ruler.height });
                }
            }
            float text_x = shape.x + 3;
            BeginScissorModeRect(RectIntersection(shape, track));
            Label(block->name, (Vector2){ text_x, shape.y }, WHITE, 0.75f);
            char length[32];
            FormatShort(length, sizeof(length), duration);
            Label(TextFormat("%s  %s", block->id, length), (Vector2){ text_x, shape.y + 18 * Scale() }, ColorAlpha(WHITE, 0.75f), 0.6f);
            EndScissorMode();
            BeginScissorModeRect((Rectangle){ track.x, ruler.y, track.width, track.height + ruler.height });
            DrawRectangleLinesEx(shape, selected ? 3 : 1, selected ? GOLD : ColorAlpha(BLACK, 0.6f));
        }
        if (over_track && CheckCollisionPointRec(mouse, shape)) {
            hovered_entry    = i;
            hover_start_edge = mouse.x - shape.x <= EDITOR_TRIM_HANDLE;
            hover_end_edge   = shape.x + shape.width - mouse.x <= EDITOR_TRIM_HANDLE;
        }
        start += duration;
    }

    // Drop marker for reorder / library drops
    bool dropping = ED.drag == EDrag_Entry || ED.drag == EDrag_LibraryBlock;
    if (dropping && over_track) {
        int index = DropIndex(timeline, XToTime(track, mouse.x));
        float x = TimeToX(track, Timeline_EntryStart(&ED.project, timeline, index));
        DrawRectangleRec((Rectangle){ x - 2, track.y - 4, 4, track.height + 8 }, GOLD);
    }

    // Timeline IN/OUT marks
    if (ED.tl_mark_in_ms >= 0 || ED.tl_mark_out_ms >= 0) {
        int64_t in  = ED.tl_mark_in_ms  >= 0 ? ED.tl_mark_in_ms  : 0;
        int64_t out = ED.tl_mark_out_ms >= 0 ? ED.tl_mark_out_ms : total;
        float x0 = TimeToX(track, in), x1 = TimeToX(track, out);
        if (x1 > x0) {
            DrawRectangleRec((Rectangle){ x0, ruler.y, x1 - x0, ruler.height }, ColorAlpha(GOLD, 0.45f));
            DrawRectangleRec((Rectangle){ x0, track.y, x1 - x0, track.height }, ColorAlpha(GOLD, 0.18f));
        }
        if (ED.tl_mark_in_ms >= 0)  DrawRectangleRec((Rectangle){ x0 - 1, ruler.y, 2, track.y + track.height - ruler.y }, GOLD);
        if (ED.tl_mark_out_ms >= 0) DrawRectangleRec((Rectangle){ x1 - 1, ruler.y, 2, track.y + track.height - ruler.y }, GOLD);
    }

    // Playhead
    float playhead_x = TimeToX(track, ED.playhead_ms);
    DrawRectangleRec((Rectangle){ playhead_x - 1, ruler.y, 2, track.y + track.height - ruler.y }, ED.preview == EPreview_Timeline ? RED : ColorAlpha(RED, 0.4f));
    DrawTriangle((Vector2){ playhead_x - 6, ruler.y }, (Vector2){ playhead_x, ruler.y + 8 }, (Vector2){ playhead_x + 6, ruler.y }, RED);
    EndScissorMode();

    // Scrollbar
    DrawRectangleRec(scrollbar, colors.bg_color_2);
    if (total > 0) {
        float content = (float)total * ED.px_per_ms + track.width * 0.5f;
        float thumb_w = FloatMax(20, scrollbar.width * FloatMin(1.0f, track.width / content));
        float thumb_x = scrollbar.x + (scrollbar.width - thumb_w) * (max_scroll > 0 ? ED.scroll_ms / max_scroll : 0);
        DrawRectangleRec((Rectangle){ thumb_x, scrollbar.y + 2, thumb_w, scrollbar.height - 4 }, colors.tx_color_1);
        if (CheckCollisionPointRec(mouse, scrollbar) && MouseFree() && IsMouseButtonDown(MOUSE_BUTTON_LEFT) && max_scroll > 0) {
            ED.scroll_ms = ClampFloat((mouse.x - scrollbar.x - thumb_w / 2) / (scrollbar.width - thumb_w), 0, 1) * max_scroll;
        }
    }

    // Mouse presses inside the track
    if (over_track && !over_ruler && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && ED.drag == EDrag_None) {
        if (hovered_entry >= 0) {
            SelectEntry(hovered_entry);
            ED.drag_entry = hovered_entry;
            ED.drag_start = mouse;
            ED.drag_delta_ms = 0;
            if (hover_start_edge)    ED.drag = EDrag_TrimStart;
            else if (hover_end_edge) ED.drag = EDrag_TrimEnd;
            else {
                ED.drag = EDrag_EntryPending;
                SeekTimeline(XToTime(track, mouse.x));
            }
        } else {
            ED.selected_entry = -1;
            SeekTimeline(XToTime(track, mouse.x) < total ? XToTime(track, mouse.x) : total);
        }
    }
    if ((hover_start_edge || hover_end_edge) && ED.drag == EDrag_None) SetMouseCursor(MOUSE_CURSOR_RESIZE_EW);
    else if (ED.drag != EDrag_TrimStart && ED.drag != EDrag_TrimEnd) SetMouseCursor(MOUSE_CURSOR_DEFAULT);

    // Drag updates
    bool released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    switch (ED.drag) {
    case EDrag_Playhead: {
        int64_t target = XToTime(track, mouse.x);
        if (target > total) target = total;
        ED.playhead_ms = target;
        if (released || GetTime() - ED.last_scrub_seek > 0.08) { SeekTimeline(target); ED.last_scrub_seek = GetTime(); }
        if (released) ED.drag = EDrag_None;
        break;
    }
    case EDrag_EntryPending:
        if (Vector2Distance(mouse, ED.drag_start) > EDITOR_DRAG_THRESHOLD) ED.drag = EDrag_Entry;
        if (released) ED.drag = EDrag_None;
        break;
    case EDrag_Entry:
        if (released) {
            ED.drag = EDrag_None;
            if (!over_track) break;
            int index = DropIndex(timeline, XToTime(track, mouse.x));
            int target = index > ED.drag_entry ? index - 1 : index;
            if (target != ED.drag_entry) {
                if (Timeline_Move(&ED.project, timeline, ED.drag_entry, target)) { AfterEdit(); SelectEntry(target); SetStatus(false, "Moved entry %d to %d", ED.drag_entry + 1, target + 1); }
                else SetStatus(true, "%s", Error_Get());
            }
        }
        break;
    case EDrag_TrimStart:
    case EDrag_TrimEnd: {
        Block *block = ED.drag_entry < timeline->entry_count ? Block_Find(&ED.project, timeline->entries[ED.drag_entry]) : NULL;
        if (block != NULL) ED.drag_delta_ms = ClampTrimDelta(block, (int64_t)((mouse.x - ED.drag_start.x) / ED.px_per_ms));
        if (released) {
            ApplyTrimDrag(timeline);
            ED.drag = EDrag_None;
        }
        break;
    }
    case EDrag_LibraryPending:
        if (Vector2Distance(mouse, ED.drag_start) > EDITOR_DRAG_THRESHOLD) ED.drag = EDrag_LibraryBlock;
        if (released) ED.drag = EDrag_None;
        break;
    case EDrag_LibraryBlock:
        if (released) {
            ED.drag = EDrag_None;
            if (!over_track) break;
            int index = DropIndex(timeline, XToTime(track, mouse.x));
            if (Timeline_Insert(&ED.project, timeline, index, ED.drag_block)) { AfterEdit(); SelectEntry(index); SetStatus(false, "Inserted '%s' at position %d", ED.drag_block, index + 1); }
            else SetStatus(true, "%s", Error_Get());
        }
        break;
    case EDrag_None:
    case EDrag_Scrub:
        break;
    }
}
// < TIMELINE PANEL

// > STATUS BAR
static void DrawStatusBar(Rectangle bar)
{
    GUI_ThemeColors colors = Colors();
    DrawRectangleRec(bar, colors.bg_color_2);
    Timeline *timeline = CurrentTimeline();
    char right[128] = "";
    if (timeline != NULL) {
        char position[32], duration[32];
        FormatShort(position, sizeof(position), ED.playhead_ms);
        FormatShort(duration, sizeof(duration), Timeline_Duration(&ED.project, timeline));
        snprintf(right, sizeof(right), "%s / %s", position, duration);
    }
    float right_w = LabelWidth(right, 0.8f);
    Label(right, (Vector2){ bar.x + bar.width - right_w - 10, bar.y }, colors.tx_color_0, 0.8f);

    float status_end = bar.x + bar.width - right_w - 20;
    if (ED.exporting) {
        float ratio = ED.export_job.total_ms > 0 ? ClampFloat((float)ED.export_job.done_ms / (float)ED.export_job.total_ms, 0, 1) : 0;
        Rectangle cancel   = { status_end - 150 * Scale(), bar.y + 1, 150 * Scale(), bar.height - 2 };
        Rectangle progress = { cancel.x - 260 * Scale(), bar.y + 5 * Scale(), 250 * Scale(), bar.height - 10 * Scale() };
        DrawRectangleRec(progress, colors.bg_color_3);
        DrawRectangleRec((Rectangle){ progress.x, progress.y, progress.width * ratio, progress.height }, SKYBLUE);
        Label(TextFormat("export %d%%", (int)(ratio * 100)), (Vector2){ progress.x + 4, progress.y - 6 * Scale() }, BLACK, 0.6f);
        if (GUI_Button(GUI_MakeBoxColor(cancel, EGUI_ThemeColor_Red), "Cancel", NULL)) ED.export_job.cancel = true;
        status_end = progress.x - 10;
    }
    BeginScissorModeRect((Rectangle){ bar.x, bar.y, status_end - bar.x, bar.height });
    Label(ED.status, (Vector2){ bar.x + 6, bar.y }, ED.status_error ? (Color){ 255, 120, 110, 255 } : colors.tx_color_0, 0.8f);
    EndScissorMode();
}
// < STATUS BAR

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
    Label(ED.prompt_title, (Vector2){ area.x, area.y - 4 * Scale() }, colors.tx_color_0, 0.85f);
    TakeTop(&area, RowHeight() * 0.9f);
    Rectangle input = TakeTop(&area, RowHeight());
    GUI_Input(GUI_MakeBox(input), ED.prompt_text, ED.prompt_text, sizeof(ED.prompt_text), EGUI_Input_Text);
    TakeTop(&area, 4);
    Rectangle buttons = TakeTop(&area, RowHeight());
    Rectangle cancel  = TakeRight(&buttons, 180 * Scale());
    Rectangle ok      = TakeRight(&buttons, 180 * Scale());
    bool submit = GUI_Button(GUI_MakeBoxColor(ok, EGUI_ThemeColor_Green), "OK", NULL) || IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER);
    bool close  = GUI_Button(GUI_MakeBoxColor(cancel, EGUI_ThemeColor_Red), "Cancel", NULL) || IsKeyPressed(KEY_ESCAPE);
    // Keep the input focused so typing always goes to the dialog.
    if (GUI_CTX.temp->control_focus_ptr == NULL) GUI_CTX.temp->control_focus_ptr = ED.prompt_text;
    if (submit)      SubmitPrompt();
    else if (close) { ED.prompt = EPrompt_None; GUI_CTX.temp->control_focus_ptr = NULL; }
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
    if (ED.prompt != EPrompt_None || InputFocused() || !ED.has_project) return;
    bool ctrl  = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    if (IsKeyPressed(KEY_SPACE))  Player_Toggle(ED.player);
    if (IsKeyPressed(KEY_RIGHT) || IsKeyPressedRepeat(KEY_RIGHT)) {
        if (shift) Player_Seek(ED.player, Player_Position(ED.player) + 1000); else Player_StepFrame(ED.player, +1);
    }
    if (IsKeyPressed(KEY_LEFT) || IsKeyPressedRepeat(KEY_LEFT)) {
        if (shift) Player_Seek(ED.player, Player_Position(ED.player) - 1000); else Player_StepFrame(ED.player, -1);
    }
    if (IsKeyPressed(KEY_HOME))   Player_Seek(ED.player, 0);
    if (IsKeyPressed(KEY_END))    Player_Seek(ED.player, Player_Duration(ED.player));
    if (!ctrl && IsKeyPressed(KEY_I)) SetMark(true);
    if (!ctrl && IsKeyPressed(KEY_O)) SetMark(false);
    if (IsKeyPressed(KEY_B))      ED.action = EAction_AddBlock;
    if (IsKeyPressed(KEY_S))      ED.action = EAction_Split;
    if (IsKeyPressed(KEY_DELETE) || IsKeyPressed(KEY_BACKSPACE)) ED.action = EAction_RemoveEntry;
    if (ctrl && IsKeyPressed(KEY_D)) ED.action = EAction_DuplicateEntry;
    if (ctrl && IsKeyPressed(KEY_E)) ED.action = EAction_Export;
    if (ctrl && IsKeyPressed(KEY_I)) ED.action = EAction_Import;
    if (IsKeyPressed(KEY_F5))     ED.action = EAction_Reload;
    if (IsKeyPressed(KEY_TAB))    ED.action = EAction_TogglePreview;
    if (IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_KP_ADD))      ED.action = EAction_ZoomIn;
    if (IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_KP_SUBTRACT)) ED.action = EAction_ZoomOut;
    if (IsKeyPressed(KEY_F8)) GUI_GetState()->scale = FloatMin(2.0f, GUI_GetState()->scale + 0.1f);
    if (IsKeyPressed(KEY_F7)) GUI_GetState()->scale = FloatMax(0.5f, GUI_GetState()->scale - 0.1f);
}
// < INPUT

// > SETUP
// Broky loads its icons/fonts from "art/broky/..." relative to the working directory.
// Load them from lib/broky, then return to the user's directory (project paths stay valid).
static GUI_Setup LoadBrokySetup(void)
{
    char original[PATH_LEN];
    if (getcwd(original, sizeof(original)) == NULL) original[0] = '\0';
    const char *app_dir = GetApplicationDirectory();
    const char *candidates[] = {
        TextFormat("%s../lib/broky", app_dir),
        TextFormat("%slib/broky", app_dir),
        "lib/broky",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (DirectoryExists(TextFormat("%s/art", candidates[i]))) {
            ChangeDirectory(candidates[i]);
            break;
        }
    }
    // Broky's optional "Default" font (unifont, 5 MB) is not vendored; silence its load warning.
    SetTraceLogLevel(LOG_ERROR);
    GUI_Setup setup = GUI_LoadSetupDefault();
    SetTraceLogLevel(LOG_WARNING);
    if (original[0] != '\0') ChangeDirectory(original);
    return setup;
}

int Editor_Run(const char *project_dir)
{
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(1600, 900, "Flat Video Editor");
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    InitAudioDevice();

    int monitor = GetCurrentMonitor();
    Vector2 screen_max = { (float)GetMonitorWidth(monitor), (float)GetMonitorHeight(monitor) };
    if (screen_max.x < 1600) screen_max.x = 1600;
    if (screen_max.y < 900)  screen_max.y = 900;

    static GUI_State gui_state;
    static GUI_Setup gui_setup;
    static GUI_Temp  gui_temp;
    gui_state = GUI_MakeStateDefault(screen_max);
    gui_setup = LoadBrokySetup();
    gui_temp  = GUI_MakeTempDefault();
    gui_state.scale = 0.75f;
    // ShareTech is taller than Broky's default GUI font: shrink it to fit Broky's row height.
    gui_setup.fonts[EDITOR_FONT].scale = 0.78f;
    gui_setup.fonts[EDITOR_FONT].delta = (Vector2){ 6.0f, 2.0f };
    GUI_SetContext(&gui_state, &gui_setup, &gui_temp);

    ED = (Editor){ 0 };
    ED.player         = Player_Create();
    ED.selected_entry = -1;
    ED.mark_in_ms     = ED.mark_out_ms = -1;
    ED.tl_mark_in_ms  = ED.tl_mark_out_ms = -1;
    ED.px_per_ms      = 0.05f;
    Thumbs_Start();

    char found[PATH_LEN];
    if (project_dir != NULL)                       OpenProject(project_dir);
    else if (Project_Locate(".", found, sizeof(found))) OpenProject(found);
    else if (RecallProject(found, sizeof(found)))       OpenProject(found);
    if (!ED.has_project) {
        RunAction(EAction_OpenProject, (Rectangle){ 0 });
        if (!ED.status[0]) SetStatus(false, "Type a project directory (it is created if needed), or drop a folder on the window");
    }

    // VIDEO_GUI_AUTOTEST=shot.png: play the timeline, take a screenshot, quit (smoke test).
    const char *autotest = getenv("VIDEO_GUI_AUTOTEST");
    int frame_number = 0;

    while (!ED.quit && !WindowShouldClose()) {
        frame_number++;
        if (autotest != NULL && autotest[0] != '\0') {
            if (frame_number == 20 && ED.has_project) { ED.selected_entry = -1; SelectEntry(1); Player_Play(ED.player); }
            if (frame_number == 140) {
                Image shot = LoadImageFromScreen();    // TakeScreenshot() ignores directories
                ExportImage(shot, autotest);
                UnloadImage(shot);
                ED.quit = true;
            }
        }
        HandleDroppedFiles();
        CheckExternalChanges();
        PollExport();
        RefreshPreview();
        if (Player_Update(ED.player)) UploadFrame();
        if (ED.preview == EPreview_Timeline) ED.playhead_ms = Player_Position(ED.player);

        float row = RowHeight();
        Rectangle screen   = { 0, 0, (float)GetScreenWidth(), (float)GetScreenHeight() };
        Rectangle menu     = TakeTop(&screen, row);
        Rectangle status   = TakeBottom(&screen, row * 0.9f);
        Rectangle timeline = TakeBottom(&screen, FloatMax(150, screen.height * 0.27f));
        Rectangle toolbar  = TakeBottom(&screen, row);
        Rectangle library  = TakeLeft(&screen, FloatMax(260, screen.width * 0.2f));
        Rectangle inspect  = TakeRight(&screen, FloatMax(280, screen.width * 0.22f));
        Rectangle preview  = screen;

        BeginDrawing();
        ClearBackground(Colors().bg_color_3);
        GUI_BeginDraw(EGUI_Cursor_Default);
            GUI_SetFont(EDITOR_FONT);
            GUI_SetThemeColors(EGUI_ThemeColor_Gray);
            // While a dialog is open, pretend a window action is running: Broky controls then ignore input.
            ED.modal = ED.prompt != EPrompt_None;
            GUI_CTX.temp->window_current_action = ED.modal ? EGUI_WindowAction_Moving : EGUI_WindowAction_None;
            if (ED.has_project) {
                DrawLibrary(library);
                DrawPreview(preview);
                DrawInspector(inspect);
                DrawToolbar(toolbar);
                DrawTimeline(timeline);
            }
            DrawStatusBar(status);
            GUI_GridReset(menu);
            DrawMenuBar(menu);
            GUI_CTX.temp->window_current_action = EGUI_WindowAction_None;
            DrawPrompt();
        GUI_EndDraw();

        // Ghost of a block being dragged from the library
        if (ED.drag == EDrag_LibraryBlock || ED.drag == EDrag_Entry) {
            Vector2 mouse = GetMousePosition();
            const char *text = ED.drag == EDrag_LibraryBlock ? ED.drag_block : "move";
            DrawRectangle((int)mouse.x + 10, (int)mouse.y + 10, (int)(LabelWidth(text, 0.75f) + 16), (int)(row * 0.8f), ColorAlpha(GOLD, 0.8f));
            Label(text, (Vector2){ mouse.x + 14, mouse.y + 8 }, BLACK, 0.75f);
        }
        // Release anywhere ends drags that did not land on the timeline. This must run before
        // EndDrawing(): it polls the next frame's input, so a release seen after it would cancel
        // the drag before the timeline handles the drop.
        if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && ED.drag != EDrag_None) ED.drag = EDrag_None;
        EndDrawing();

        EAction action = ED.action;
        ED.action = EAction_None;
        if (ED.has_project || action == EAction_OpenProject || action == EAction_Quit) RunAction(action, timeline);
        HandleShortcuts();
    }

    if (ED.exporting) {
        ED.export_job.cancel = true;
        Ffmpeg_JoinExportThread(&ED.export_job);
    }
    Ffmpeg_FreeExport(&ED.export_job);
    Player_Destroy(ED.player);
    Thumbs_Stop();
    if (ED.frame_texture.id != 0) UnloadTexture(ED.frame_texture);
    if (ED.has_project) Project_Free(&ED.project);
    CloseAudioDevice();
    CloseWindow();
    return 0;
}
// < SETUP
