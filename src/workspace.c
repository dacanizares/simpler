#include "workspace.h"
#include "ini.h"

#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// > TYPES
static const char *TYPE_NAMES[EWs_Count] = { "player", "library", "inspector", "timeline", "panel", "manager" };

const char *Ws_TypeName(EWs_Type type)
{
    return type >= 0 && type < EWs_Count ? TYPE_NAMES[type] : "unknown";
}

bool Ws_ParseType(const char *text, EWs_Type *out)
{
    for (int i = 0; text != NULL && i < EWs_Count; i++) {
        if (strcmp(text, TYPE_NAMES[i]) == 0) {
            *out = (EWs_Type)i;
            return true;
        }
    }
    return false;
}

Ws_Window Ws_DefaultWindow(EWs_Type type)
{
    Ws_Window window = { .type = type, .rect = { 0.25f, 0.2f, 0.5f, 0.5f } };
    // New players start muted, repeating their whole source (no A/B marks yet).
    window.player = (Ws_Player){ .speed = 1.0, .volume = 1.0f, .muted = true, .repeat = true, .a_ms = -1, .b_ms = -1,
                                 .view = View_Default() };
    return window;
}
// < TYPES

// > ISSUES
static void AddIssue(Project_Issues *issues, const char *fmt, ...)
{
    char text[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    ARRAY_RESERVE_ONE(issues->items, issues->count, issues->cap);
    issues->items[issues->count++] = Util_StringDup(text);
}
// < ISSUES

// > VALUES
static bool ParseBool(const char *text, bool fallback)
{
    if (text == NULL) return fallback;
    if (strcmp(text, "true") == 0 || strcmp(text, "1") == 0 || strcmp(text, "yes") == 0)  return true;
    if (strcmp(text, "false") == 0 || strcmp(text, "0") == 0 || strcmp(text, "no") == 0)  return false;
    return fallback;
}

static double ParseDouble(const char *text, double fallback)
{
    if (text == NULL || text[0] == '\0') return fallback;
    char *end = NULL;
    double value = strtod(text, &end);
    return end != text && *end == '\0' && isfinite(value) ? value : fallback;
}

static int64_t GetInt64Or(const Ini *ini, const char *section, const char *key, int64_t fallback)
{
    int64_t value = 0;
    return Ini_GetInt64(ini, section, key, &value) ? value : fallback;
}

static float GetFloatOr(const Ini *ini, const char *section, const char *key, float fallback)
{
    return (float)ParseDouble(Ini_Get(ini, section, key), fallback);
}

static void SetBool(Ini *ini, const char *section, const char *key, bool value)
{
    Ini_Set(ini, section, key, value ? "true" : "false");
}

static void SetFloat(Ini *ini, const char *section, const char *key, double value)
{
    char text[48];
    snprintf(text, sizeof(text), "%.4f", value);
    Ini_Set(ini, section, key, text);
}

static void CopyId(char *out, const char *value)
{
    Util_CopyString(out, ID_LEN, value != NULL ? value : "");
}
// < VALUES

const char *Ws_GridName(EWs_Grid grid)
{
    switch (grid) {
    case EWs_Grid_Second:       return "1s";
    case EWs_Grid_HalfSecond:   return "0.5s";
    case EWs_Grid_Frame:        return "frame";
    default:                    return "off";
    }
}

// > LIFETIME
void Workspace_Init(Workspace *ws)
{
    *ws = (Workspace){ 0 };
    Util_CopyString(ws->name, sizeof(ws->name), "Workspace");
    ws->restore_playback = false;
    ws->loop_cache_gb    = WS_LOOP_CACHE_AUTO;
    ws->snap             = true;
    for (int i = 0; i < Layout_BuiltinCount(); i++) {
        ARRAY_RESERVE_ONE(ws->layouts, ws->layout_count, ws->layout_cap);
        ws->layouts[ws->layout_count++] = *Layout_Builtin(i);
    }
}

void Workspace_Free(Workspace *ws)
{
    free(ws->windows);
    free(ws->layouts);
    Project_FreeIssues(&ws->issues);
    *ws = (Workspace){ 0 };
}
// < LIFETIME

// > LOAD
static void LoadWindowSection(const Ini *ini, Ws_Window *window)
{
    CopyId(window->monitor, Ini_Get(ini, "window", "monitor"));
    window->docked    = ParseBool(Ini_Get(ini, "window", "docked"), false);
    CopyId(window->slot, Ini_Get(ini, "window", "slot"));
    window->maximized = ParseBool(Ini_Get(ini, "window", "maximized"), false);
    window->order     = (int)GetInt64Or(ini, "window", "order", 100);
    window->rect.x      = GetFloatOr(ini, "window", "x", window->rect.x);
    window->rect.y      = GetFloatOr(ini, "window", "y", window->rect.y);
    window->rect.width  = GetFloatOr(ini, "window", "width", window->rect.width);
    window->rect.height = GetFloatOr(ini, "window", "height", window->rect.height);
    if (!(window->rect.width > 0.02f))  window->rect.width = 0.5f;
    if (!(window->rect.height > 0.02f)) window->rect.height = 0.5f;
}

static bool LoadPlayer(const Ini *ini, Ws_Window *window, Project_Issues *issues, const char *path)
{
    Ws_Player *player = &window->player;
    const char *type = Ini_GetOr(ini, "player", "source_type", "none");
    if (!Source_Parse(type, &player->source_type)) {
        AddIssue(issues, "%s: %s", path, Error_Get());
        player->source_type = ESource_None;
    }
    CopyId(player->source, Ini_Get(ini, "player", "source"));
    player->edit_mode   = strcmp(Ini_GetOr(ini, "player", "mode", "compact"), "edit") == 0;
    player->position_ms = GetInt64Or(ini, "playback", "position_ms", 0);
    player->playing     = ParseBool(Ini_Get(ini, "playback", "playing"), false);
    player->speed       = ParseDouble(Ini_Get(ini, "playback", "speed"), 1.0);
    player->volume      = (float)ParseDouble(Ini_Get(ini, "playback", "volume"), 1.0);
    player->muted       = ParseBool(Ini_Get(ini, "playback", "muted"), true);
    player->repeat      = ParseBool(Ini_Get(ini, "repeat", "enabled"), true);
    player->a_ms        = GetInt64Or(ini, "repeat", "a_ms", -1);
    player->b_ms        = GetInt64Or(ini, "repeat", "b_ms", -1);
    player->low_quality = strcmp(Ini_GetOr(ini, "video", "quality", "hq"), "lq") == 0;
    player->fsr         = ParseBool(Ini_Get(ini, "video", "fsr"), false);
    if (player->speed < 0.25 || player->speed > 4)   player->speed = 1.0;
    if (player->volume < 0 || player->volume > 2)    player->volume = 1.0f;
    if (player->position_ms < 0) player->position_ms = 0;

    View_State *view = &player->view;
    if (!View_ParseFit(Ini_Get(ini, "viewport", "fit"), &view->fit)) view->fit = EView_Fit_Contain;
    view->zoom          = GetFloatOr(ini, "viewport", "zoom", 1.0f);
    view->pan_x         = GetFloatOr(ini, "viewport", "pan_x", 0);
    view->pan_y         = GetFloatOr(ini, "viewport", "pan_y", 0);
    view->crop_enabled  = ParseBool(Ini_Get(ini, "crop", "enabled"), false);
    view->crop.x        = GetFloatOr(ini, "crop", "x", 0);
    view->crop.y        = GetFloatOr(ini, "crop", "y", 0);
    view->crop.width    = GetFloatOr(ini, "crop", "width", 1);
    view->crop.height   = GetFloatOr(ini, "crop", "height", 1);
    View_Clamp(view);
    return true;
}

static void LoadTimeline(const Ini *ini, Ws_Window *window)
{
    Ws_Timeline *timeline = &window->timeline;
    CopyId(timeline->timeline, Ini_Get(ini, "timeline", "source"));
    timeline->px_per_second = GetFloatOr(ini, "timeline", "zoom_pixels_per_second", 0);
    timeline->scroll_ms     = GetInt64Or(ini, "timeline", "scroll_ms", 0);
    timeline->playhead_ms   = GetInt64Or(ini, "timeline", "playhead_ms", 0);
    CopyId(timeline->player, Ini_Get(ini, "timeline", "player"));
    if (timeline->px_per_second < 0 || timeline->px_per_second > 20000) timeline->px_per_second = 0;
    if (timeline->scroll_ms < 0)   timeline->scroll_ms = 0;
    if (timeline->playhead_ms < 0) timeline->playhead_ms = 0;
}

// Reads the type and id of a window file. A file without [window] type is a player when it has
// a [player] section, and always in the legacy players/ folder. Returns false (with Error_Set)
// for an unknown type or an invalid id.
static bool ReadWindowIdentity(const Ini *ini, const char *stem, bool legacy_players, EWs_Type *out_type, const char **out_id)
{
    EWs_Type type = EWs_Player;
    const char *type_name = Ini_Get(ini, "window", "type");
    bool implicit_player = type_name == NULL && (legacy_players || Ini_HasSection(ini, "player"));
    if (!implicit_player && !Ws_ParseType(type_name, &type)) {
        Error_Set("unknown window type '%s'", type_name != NULL ? type_name : "");
        return false;
    }
    const char *id = Ini_Get(ini, "window", "id");
    if (id == NULL && type == EWs_Player) id = Ini_Get(ini, "player", "id");
    if (id == NULL) id = stem;
    if (!Util_IsValidId(id)) {
        Error_Set("invalid window id '%s'", id);
        return false;
    }
    *out_type = type;
    *out_id = id;
    return true;
}

static void LoadWindowFiles(Workspace *ws, const char *dir, const char *sub)
{
    bool legacy_players = strcmp(sub, LEGACY_PLAYERS_DIR) == 0;
    char folder[PATH_LEN];
    Util_JoinPath(folder, sizeof(folder), dir, sub);
    char **names = NULL;
    int count = Util_ListFiles(folder, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN], stem[ID_LEN];
        Util_JoinPath(path, sizeof(path), folder, names[i]);
        Util_StemName(stem, sizeof(stem), names[i]);
        Ini ini;
        if (!Ini_Load(&ini, path)) {
            AddIssue(&ws->issues, "unreadable workspace file %s: %s", path, Error_Get());
            continue;
        }
        EWs_Type type;
        const char *id;
        if (!ReadWindowIdentity(&ini, stem, legacy_players, &type, &id)) {
            AddIssue(&ws->issues, "%s: %s", path, Error_Get());
            Ini_Free(&ini);
            continue;
        }
        if (Workspace_Find(ws, id) != NULL) {
            AddIssue(&ws->issues, "%s: duplicate window id '%s'", path, id);
            Ini_Free(&ini);
            continue;
        }
        Ws_Window *window = Workspace_Add(ws, type, id);
        LoadWindowSection(&ini, window);
        if (type == EWs_Player)   LoadPlayer(&ini, window, &ws->issues, path);
        if (type == EWs_Timeline) LoadTimeline(&ini, window);
        Ini_Free(&ini);
    }
    Util_FreeList(names, count);
}

static void LoadLayouts(Workspace *ws, const char *layouts_dir)
{
    char **names = NULL;
    int count = Util_ListFiles(layouts_dir, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), layouts_dir, names[i]);
        Layout layout;
        if (!Layout_LoadFile(path, &layout)) {
            AddIssue(&ws->issues, "layout %s: %s", path, Error_Get());
            continue;
        }
        // A file with a built-in id replaces the built-in layout.
        Layout *existing = NULL;
        for (int j = 0; j < ws->layout_count && existing == NULL; j++) {
            if (strcmp(ws->layouts[j].id, layout.id) == 0) existing = &ws->layouts[j];
        }
        if (existing != NULL) *existing = layout;
        else {
            ARRAY_RESERVE_ONE(ws->layouts, ws->layout_count, ws->layout_cap);
            ws->layouts[ws->layout_count++] = layout;
        }
    }
    Util_FreeList(names, count);
}

static int CompareOrder(const void *a, const void *b)
{
    const Ws_Window *x = a, *y = b;
    if (x->order != y->order) return x->order - y->order;
    return strcmp(x->id, y->id);
}

bool Workspace_Load(Workspace *ws, const char *dir, const char *layouts_dir)
{
    Workspace_Init(ws);
    if (layouts_dir != NULL) LoadLayouts(ws, layouts_dir);

    char path[PATH_LEN];
    Util_JoinPath(path, sizeof(path), dir, WORKSPACE_FILE);
    Ini ini;
    if (Util_FileExists(path) && !Ini_Load(&ini, path)) {
        AddIssue(&ws->issues, "unreadable workspace file %s: %s", path, Error_Get());
        return true;
    }
    if (!Util_FileExists(path)) Ini_Init(&ini);
    Util_CopyString(ws->name, sizeof(ws->name), Ini_GetOr(&ini, "workspace", "name", "Workspace"));
    ws->desktop_mode         = ParseBool(Ini_Get(&ini, "workspace", "desktop_mode"), false);
    ws->restore_playback     = ParseBool(Ini_Get(&ini, "workspace", "restore_playback"), false);
    // loop_cache=auto|off|<GB>; anything else is auto.
    const char *loop_cache   = Ini_GetOr(&ini, "workspace", "loop_cache", "auto");
    int loop_cache_gb        = 0;
    if (strcmp(loop_cache, "off") == 0)                                     ws->loop_cache_gb = 0;
    else if (Util_ParseInt(loop_cache, &loop_cache_gb) && loop_cache_gb > 0) ws->loop_cache_gb = loop_cache_gb;
    else                                                                    ws->loop_cache_gb = WS_LOOP_CACHE_AUTO;
    ws->minimal              = ParseBool(Ini_Get(&ini, "workspace", "minimal"), false);
    ws->import_copy          = ParseBool(Ini_Get(&ini, "workspace", "import_copy"), false);
    ws->snap                 = ParseBool(Ini_Get(&ini, "workspace", "snap"), true);
    const char *ruler        = Ini_GetOr(&ini, "workspace", "ruler", "time");
    ws->ruler_frames         = strcmp(ruler, "frames") == 0;
    if (!ws->ruler_frames && strcmp(ruler, "time") != 0) AddIssue(&ws->issues, "workspace: invalid ruler '%s' (time or frames)", ruler);
    const char *grid         = Ini_GetOr(&ini, "workspace", "grid", "off");
    int grid_index           = -1;
    for (int g = 0; g < EWs_Grid_Count; g++) {
        if (strcmp(grid, Ws_GridName((EWs_Grid)g)) == 0) grid_index = g;
    }
    if (grid_index < 0) AddIssue(&ws->issues, "workspace: invalid grid '%s' (off, 1s, 0.5s or frame)", grid);
    ws->grid                 = grid_index >= 0 ? (EWs_Grid)grid_index : EWs_Grid_Off;
    ws->normal_window.x      = GetFloatOr(&ini, "workspace", "normal_x", 0);
    ws->normal_window.y      = GetFloatOr(&ini, "workspace", "normal_y", 0);
    ws->normal_window.width  = GetFloatOr(&ini, "workspace", "normal_width", 0);
    ws->normal_window.height = GetFloatOr(&ini, "workspace", "normal_height", 0);
    const char *preset       = Ini_GetOr(&ini, "workspace", "preset", "");
    if (preset[0] != '\0' && !Util_IsValidId(preset)) AddIssue(&ws->issues, "%s: invalid preset name '%s'", path, preset);
    else Util_CopyString(ws->preset, sizeof(ws->preset), preset);

    for (int i = 0; i < ini.count && ws->monitor_count < LAYOUT_MAX_MONITORS; i++) {
        const Ini_Line *line = &ini.lines[i];
        if (line->type != EIni_Line_Section || strncmp(line->text, "monitor.", 8) != 0) continue;
        const char *section = line->text;
        Layout_Monitor *monitor = &ws->monitors[ws->monitor_count];
        *monitor = (Layout_Monitor){ .index = -1 };
        Util_CopyString(monitor->id, sizeof(monitor->id), section + 8);
        if (!Util_IsValidId(monitor->id)) {
            AddIssue(&ws->issues, "%s: invalid monitor id '%s'", path, monitor->id);
            continue;
        }
        Util_CopyString(monitor->name, sizeof(monitor->name), Ini_GetOr(&ini, section, "name", ""));
        Util_CopyString(monitor->layout, sizeof(monitor->layout), Ini_GetOr(&ini, section, "layout", "free"));
        monitor->enabled        = ParseBool(Ini_Get(&ini, section, "enabled"), true);
        monitor->desktop.x      = GetFloatOr(&ini, section, "x", 0);
        monitor->desktop.y      = GetFloatOr(&ini, section, "y", 0);
        monitor->desktop.width  = GetFloatOr(&ini, section, "width", 0);
        monitor->desktop.height = GetFloatOr(&ini, section, "height", 0);
        ws->monitor_count++;
    }
    Ini_Free(&ini);

    LoadWindowFiles(ws, dir, WINDOWS_DIR);
    LoadWindowFiles(ws, dir, LEGACY_PLAYERS_DIR);
    if (ws->window_count > 1) qsort(ws->windows, (size_t)ws->window_count, sizeof(Ws_Window), CompareOrder);
    return true;
}
// < LOAD

// > SAVE
static void SaveWindowSection(Ini *ini, const Ws_Window *window)
{
    Ini_Set(ini, "window", "id", window->id);
    Ini_Set(ini, "window", "type", Ws_TypeName(window->type));
    Ini_Set(ini, "window", "monitor", window->monitor);
    SetBool(ini, "window", "docked", window->docked);
    Ini_Set(ini, "window", "slot", window->slot);
    SetFloat(ini, "window", "x", window->rect.x);
    SetFloat(ini, "window", "y", window->rect.y);
    SetFloat(ini, "window", "width", window->rect.width);
    SetFloat(ini, "window", "height", window->rect.height);
    SetBool(ini, "window", "maximized", window->maximized);
    Ini_SetInt64(ini, "window", "order", window->order);
}

static void SavePlayer(Ini *ini, const Ws_Window *window)
{
    const Ws_Player *player = &window->player;
    Ini_Remove(ini, "player", "id");      // [window] id names every window
    Ini_Set(ini, "player", "source_type", Source_Name(player->source_type));
    Ini_Set(ini, "player", "source", player->source);
    Ini_Set(ini, "player", "mode", player->edit_mode ? "edit" : "compact");
    Ini_SetInt64(ini, "playback", "position_ms", player->position_ms);
    SetBool(ini, "playback", "playing", player->playing);
    SetFloat(ini, "playback", "speed", player->speed);
    SetFloat(ini, "playback", "volume", player->volume);
    SetBool(ini, "playback", "muted", player->muted);
    SetBool(ini, "repeat", "enabled", player->repeat);
    Ini_SetInt64(ini, "repeat", "a_ms", player->a_ms);
    Ini_SetInt64(ini, "repeat", "b_ms", player->b_ms);
    Ini_Set(ini, "video", "quality", player->low_quality ? "lq" : "hq");
    SetBool(ini, "video", "fsr", player->fsr);
    Ini_Set(ini, "viewport", "fit", View_FitName(player->view.fit));
    SetFloat(ini, "viewport", "zoom", player->view.zoom);
    SetFloat(ini, "viewport", "pan_x", player->view.pan_x);
    SetFloat(ini, "viewport", "pan_y", player->view.pan_y);
    SetBool(ini, "crop", "enabled", player->view.crop_enabled);
    SetFloat(ini, "crop", "x", player->view.crop.x);
    SetFloat(ini, "crop", "y", player->view.crop.y);
    SetFloat(ini, "crop", "width", player->view.crop.width);
    SetFloat(ini, "crop", "height", player->view.crop.height);
}

static void SaveTimeline(Ini *ini, const Ws_Window *window)
{
    const Ws_Timeline *timeline = &window->timeline;
    Ini_Set(ini, "timeline", "source", timeline->timeline);
    SetFloat(ini, "timeline", "zoom_pixels_per_second", timeline->px_per_second);
    Ini_SetInt64(ini, "timeline", "scroll_ms", timeline->scroll_ms);
    Ini_SetInt64(ini, "timeline", "playhead_ms", timeline->playhead_ms);
    Ini_Set(ini, "timeline", "player", timeline->player);
}

static bool SaveWindow(const Ws_Window *window, const char *dir)
{
    char folder[PATH_LEN], name[ID_LEN + 8], path[PATH_LEN];
    Util_JoinPath(folder, sizeof(folder), dir, WINDOWS_DIR);
    if (!Util_MakeDirs(folder)) return false;
    snprintf(name, sizeof(name), "%s.ini", window->id);
    Util_JoinPath(path, sizeof(path), folder, name);

    // A player still in the legacy players/ folder moves here with its comments and unknown keys.
    char base[PATH_LEN];
    Util_CopyString(base, sizeof(base), path);
    if (window->type == EWs_Player && !Util_FileExists(path)) {
        char legacy[PATH_LEN];
        Util_JoinPath(legacy, sizeof(legacy), dir, LEGACY_PLAYERS_DIR);
        Util_JoinPath(legacy, sizeof(legacy), legacy, name);
        if (Util_FileExists(legacy)) Util_CopyString(base, sizeof(base), legacy);
    }

    Ini ini;
    Ini_LoadOrEmpty(&ini, base);
    SaveWindowSection(&ini, window);
    if (window->type == EWs_Player)   SavePlayer(&ini, window);
    if (window->type == EWs_Timeline) SaveTimeline(&ini, window);
    bool ok = Ini_Save(&ini, path);
    Ini_Free(&ini);
    return ok;
}

// Removes window files whose window is gone (closed in the GUI or removed by a command). Every
// window is saved in windows/<id>.ini, so the legacy players/ folder keeps none. Files that do
// not read as a window are never removed: they stay on disk and are reported on load.
static void RemoveStaleFiles(const Workspace *ws, const char *dir, const char *sub)
{
    bool legacy_players = strcmp(sub, LEGACY_PLAYERS_DIR) == 0;
    char folder[PATH_LEN];
    Util_JoinPath(folder, sizeof(folder), dir, sub);
    char **names = NULL;
    int count = Util_ListFiles(folder, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char stem[ID_LEN], path[PATH_LEN];
        Util_StemName(stem, sizeof(stem), names[i]);
        Util_JoinPath(path, sizeof(path), folder, names[i]);
        bool keep = false;
        for (int w = 0; w < ws->window_count && !keep && !legacy_players; w++) {
            keep = strcmp(ws->windows[w].id, stem) == 0;
        }
        if (keep) continue;

        Ini ini;
        if (!Ini_Load(&ini, path)) continue;
        EWs_Type type;
        const char *id;
        bool is_window = ReadWindowIdentity(&ini, stem, legacy_players, &type, &id);
        Ini_Free(&ini);
        if (is_window) Util_RemoveFile(path);
    }
    Util_FreeList(names, count);
    if (legacy_players) rmdir(folder);      // Only succeeds when the folder is empty
}

bool Workspace_Save(const Workspace *ws, const char *dir)
{
    if (!Util_MakeDirs(dir)) return false;
    char path[PATH_LEN];
    Util_JoinPath(path, sizeof(path), dir, WORKSPACE_FILE);
    Ini ini;
    Ini_LoadOrEmpty(&ini, path);
    Ini_Set(&ini, "workspace", "name", ws->name);
    SetBool(&ini, "workspace", "desktop_mode", ws->desktop_mode);
    SetBool(&ini, "workspace", "restore_playback", ws->restore_playback);
    char loop_cache[16];
    if (ws->loop_cache_gb == WS_LOOP_CACHE_AUTO) Util_CopyString(loop_cache, sizeof(loop_cache), "auto");
    else if (ws->loop_cache_gb <= 0)             Util_CopyString(loop_cache, sizeof(loop_cache), "off");
    else                                         snprintf(loop_cache, sizeof(loop_cache), "%d", ws->loop_cache_gb);
    Ini_Set(&ini, "workspace", "loop_cache", loop_cache);
    SetBool(&ini, "workspace", "minimal", ws->minimal);
    SetBool(&ini, "workspace", "import_copy", ws->import_copy);
    SetBool(&ini, "workspace", "snap", ws->snap);
    Ini_Set(&ini, "workspace", "grid", Ws_GridName(ws->grid));
    Ini_Set(&ini, "workspace", "ruler", ws->ruler_frames ? "frames" : "time");
    SetFloat(&ini, "workspace", "normal_x", ws->normal_window.x);
    SetFloat(&ini, "workspace", "normal_y", ws->normal_window.y);
    SetFloat(&ini, "workspace", "normal_width", ws->normal_window.width);
    SetFloat(&ini, "workspace", "normal_height", ws->normal_window.height);
    Ini_Set(&ini, "workspace", "preset", ws->preset);
    for (int i = 0; i < ws->monitor_count; i++) {
        const Layout_Monitor *monitor = &ws->monitors[i];
        char section[ID_LEN + 16];
        snprintf(section, sizeof(section), "monitor.%s", monitor->id);
        Ini_Set(&ini, section, "name", monitor->name);
        SetBool(&ini, section, "enabled", monitor->enabled);
        Ini_Set(&ini, section, "layout", monitor->layout[0] ? monitor->layout : "free");
        SetFloat(&ini, section, "x", monitor->desktop.x);
        SetFloat(&ini, section, "y", monitor->desktop.y);
        SetFloat(&ini, section, "width", monitor->desktop.width);
        SetFloat(&ini, section, "height", monitor->desktop.height);
    }
    bool ok = Ini_Save(&ini, path);
    Ini_Free(&ini);

    for (int i = 0; i < ws->window_count && ok; i++) ok = SaveWindow(&ws->windows[i], dir);
    if (ok) {
        RemoveStaleFiles(ws, dir, WINDOWS_DIR);
        RemoveStaleFiles(ws, dir, LEGACY_PLAYERS_DIR);
    }
    return ok;
}

int64_t Workspace_Signature(const char *dir)
{
    static const char *subs[] = { "", WINDOWS_DIR, LEGACY_PLAYERS_DIR, "layouts" };
    int64_t signature = 1469598103934665603LL;
    for (size_t s = 0; s < sizeof(subs) / sizeof(subs[0]); s++) {
        char folder[PATH_LEN];
        Util_JoinPath(folder, sizeof(folder), dir, subs[s]);
        char **names = NULL;
        int count = Util_ListFiles(folder, ".ini", &names);
        for (int i = 0; i < count; i++) {
            char path[PATH_LEN];
            Util_JoinPath(path, sizeof(path), folder, names[i]);
            for (const char *c = names[i]; *c; c++) signature = (signature ^ *c) * 1099511628211LL;
            signature = (signature ^ Util_FileMtime(path)) * 1099511628211LL;
        }
        Util_FreeList(names, count);
    }
    return signature;
}
// < SAVE

// > PRESETS
void Workspace_Dir(const Project *project, char *out, size_t size)
{
    Project_Path(project, WORKSPACE_DIR, out, size);
}

void Workspace_LayoutsDir(const Project *project, char *out, size_t size)
{
    Project_Path(project, WORKSPACE_DIR "/layouts", out, size);
}

bool Workspace_PresetDir(const Project *project, const char *name, char *out, size_t size)
{
    if (!Util_IsValidId(name)) {
        Error_Set("preset name '%s' must be a valid id (letters, digits, '_', '-', '.')", name);
        return false;
    }
    char relative[PATH_LEN];
    snprintf(relative, sizeof(relative), WORKSPACE_DIR "/presets/%s", name);
    Project_Path(project, relative, out, size);
    return true;
}

static int CompareNames(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

// Presets are directories holding an active.ini.
int Workspace_ListPresets(const Project *project, char ***out_names)
{
    char folder[PATH_LEN];
    Project_Path(project, WORKSPACE_DIR "/presets", folder, sizeof(folder));
    *out_names = NULL;
    DIR *handle = opendir(folder);
    if (handle == NULL) return 0;
    char **names = NULL;
    int count = 0, cap = 0;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        char path[PATH_LEN], file[PATH_LEN];
        Util_JoinPath(path, sizeof(path), folder, entry->d_name);
        Util_JoinPath(file, sizeof(file), path, WORKSPACE_FILE);
        if (!Util_FileExists(file)) continue;
        ARRAY_RESERVE_ONE(names, count, cap);
        names[count++] = Util_StringDup(entry->d_name);
    }
    closedir(handle);
    if (count > 1) qsort(names, (size_t)count, sizeof(char *), CompareNames);
    *out_names = names;
    return count;
}

bool Workspace_PresetExists(const Project *project, const char *name)
{
    char dir[PATH_LEN], file[PATH_LEN];
    if (!Util_IsValidId(name) || !Workspace_PresetDir(project, name, dir, sizeof(dir))) return false;
    Util_JoinPath(file, sizeof(file), dir, WORKSPACE_FILE);
    return Util_FileExists(file);
}

void Workspace_NextPresetName(const Project *project, char *out, size_t size)
{
    for (int n = 1; ; n++) {
        snprintf(out, size, "preset%02d", n);
        if (!Workspace_PresetExists(project, out)) return;
    }
}

void Workspace_PresetNameFrom(const Project *project, const char *text, char *out, size_t size)
{
    while (*text == ' ' || *text == '\t') text++;
    if (text[0] == '\0') Workspace_NextPresetName(project, out, size);
    else if (Util_IsValidId(text)) Util_CopyString(out, size, text);
    else Util_MakeIdFrom(out, size, text);
}

bool Workspace_SavePreset(const Project *project, const Workspace *ws, const char *name)
{
    char dir[PATH_LEN];
    if (!Workspace_PresetDir(project, name, dir, sizeof(dir))) return false;
    return Workspace_Save(ws, dir);
}

bool Workspace_LoadPreset(const Project *project, const char *name, Workspace *out)
{
    char dir[PATH_LEN], file[PATH_LEN], layouts[PATH_LEN];
    if (!Workspace_PresetDir(project, name, dir, sizeof(dir))) return false;
    Util_JoinPath(file, sizeof(file), dir, WORKSPACE_FILE);
    if (!Util_FileExists(file)) {
        Error_Set("no preset '%s'", name);
        return false;
    }
    Workspace_LayoutsDir(project, layouts, sizeof(layouts));
    return Workspace_Load(out, dir, layouts);
}

// Keeps [workspace] preset of the active workspace pointing at a renamed or deleted preset.
static void UpdateActivePreset(const Project *project, const char *name, const char *new_name)
{
    char dir[PATH_LEN], path[PATH_LEN];
    Workspace_Dir(project, dir, sizeof(dir));
    Util_JoinPath(path, sizeof(path), dir, WORKSPACE_FILE);
    if (!Util_FileExists(path)) return;
    Ini ini;
    if (!Ini_Load(&ini, path)) return;
    if (strcmp(Ini_GetOr(&ini, "workspace", "preset", ""), name) == 0) {
        Ini_Set(&ini, "workspace", "preset", new_name);
        Ini_Save(&ini, path);
    }
    Ini_Free(&ini);
}

static void RemoveIniFiles(const char *folder)
{
    char **names = NULL;
    int count = Util_ListFiles(folder, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), folder, names[i]);
        Util_RemoveFile(path);
    }
    Util_FreeList(names, count);
    rmdir(folder);                          // Only succeeds when the folder is empty
}

bool Workspace_DeletePreset(const Project *project, const char *name)
{
    char dir[PATH_LEN], path[PATH_LEN];
    if (!Workspace_PresetDir(project, name, dir, sizeof(dir))) return false;
    if (!Workspace_PresetExists(project, name)) {
        Error_Set("no preset '%s'", name);
        return false;
    }
    Util_JoinPath(path, sizeof(path), dir, WINDOWS_DIR);
    RemoveIniFiles(path);
    Util_JoinPath(path, sizeof(path), dir, LEGACY_PLAYERS_DIR);
    RemoveIniFiles(path);
    Util_JoinPath(path, sizeof(path), dir, WORKSPACE_FILE);
    if (!Util_RemoveFile(path)) return false;
    rmdir(dir);
    UpdateActivePreset(project, name, "");
    return true;
}

bool Workspace_RenamePreset(const Project *project, const char *name, const char *new_name)
{
    char dir[PATH_LEN], new_dir[PATH_LEN];
    if (!Workspace_PresetDir(project, name, dir, sizeof(dir))) return false;
    if (!Workspace_PresetDir(project, new_name, new_dir, sizeof(new_dir))) return false;
    if (!Workspace_PresetExists(project, name)) {
        Error_Set("no preset '%s'", name);
        return false;
    }
    if (strcmp(name, new_name) == 0) return true;
    if (Util_DirExists(new_dir) || Util_FileExists(new_dir)) {
        Error_Set("a preset named '%s' already exists", new_name);
        return false;
    }
    if (rename(dir, new_dir) != 0) {
        Error_Set("cannot rename preset '%s': %s", name, strerror(errno));
        return false;
    }
    UpdateActivePreset(project, name, new_name);
    return true;
}
// < PRESETS

// > WINDOWS
Ws_Window *Workspace_Find(Workspace *ws, const char *id)
{
    for (int i = 0; i < ws->window_count; i++) {
        if (strcmp(ws->windows[i].id, id) == 0) return &ws->windows[i];
    }
    return NULL;
}

Ws_Window *Workspace_Add(Workspace *ws, EWs_Type type, const char *wanted_id)
{
    char id[ID_LEN];
    if (wanted_id != NULL && wanted_id[0] != '\0') {
        Util_CopyString(id, sizeof(id), wanted_id);
        if (Workspace_Find(ws, id) != NULL) {
            Error_Set("window '%s' already exists", id);
            return NULL;
        }
    } else {
        for (int n = 1; ; n++) {
            snprintf(id, sizeof(id), "%s%03d", Ws_TypeName(type), n);
            if (Workspace_Find(ws, id) == NULL) break;
        }
    }
    ARRAY_RESERVE_ONE(ws->windows, ws->window_count, ws->window_cap);
    Ws_Window *window = &ws->windows[ws->window_count++];
    *window = Ws_DefaultWindow(type);
    Util_CopyString(window->id, sizeof(window->id), id);
    return window;
}

bool Workspace_Remove(Workspace *ws, const char *id)
{
    for (int i = 0; i < ws->window_count; i++) {
        if (strcmp(ws->windows[i].id, id) != 0) continue;
        memmove(&ws->windows[i], &ws->windows[i + 1], (size_t)(ws->window_count - i - 1) * sizeof(Ws_Window));
        ws->window_count--;
        return true;
    }
    Error_Set("no window '%s'", id);
    return false;
}

const Layout *Workspace_FindLayout(const Workspace *ws, const char *id)
{
    for (int i = 0; i < ws->layout_count; i++) {
        if (strcmp(ws->layouts[i].id, id) == 0) return &ws->layouts[i];
    }
    return NULL;
}

Layout_Monitor *Workspace_FindMonitor(Workspace *ws, const char *id)
{
    int index = Layout_FindMonitor(ws->monitors, ws->monitor_count, id);
    return index >= 0 ? &ws->monitors[index] : NULL;
}
// < WINDOWS

// > SOURCES
static int RenameSourceIn(const char *folder, ESource type, const char *id, const char *new_id)
{
    int changed = 0;
    char **names = NULL;
    int count = Util_ListFiles(folder, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), folder, names[i]);
        Ini ini;
        if (!Ini_Load(&ini, path)) continue;
        bool match = strcmp(Ini_GetOr(&ini, "player", "source_type", ""), Source_Name(type)) == 0 &&
                     strcmp(Ini_GetOr(&ini, "player", "source", ""), id) == 0;
        if (match) {
            Ini_Set(&ini, "player", "source", new_id);
            if (Ini_Save(&ini, path)) changed++;
        }
        Ini_Free(&ini);
    }
    Util_FreeList(names, count);
    return changed;
}

static int RenameSourceInWorkspace(const char *dir, ESource type, const char *id, const char *new_id)
{
    char folder[PATH_LEN];
    Util_JoinPath(folder, sizeof(folder), dir, WINDOWS_DIR);
    int changed = RenameSourceIn(folder, type, id, new_id);
    Util_JoinPath(folder, sizeof(folder), dir, LEGACY_PLAYERS_DIR);
    return changed + RenameSourceIn(folder, type, id, new_id);
}

int Workspace_RenameSource(const Project *project, ESource type, const char *id, const char *new_id)
{
    char dir[PATH_LEN];
    Workspace_Dir(project, dir, sizeof(dir));
    int changed = RenameSourceInWorkspace(dir, type, id, new_id);
    char **names = NULL;
    int count = Workspace_ListPresets(project, &names);
    for (int i = 0; i < count; i++) {
        char preset[PATH_LEN];
        if (Workspace_PresetDir(project, names[i], preset, sizeof(preset))) changed += RenameSourceInWorkspace(preset, type, id, new_id);
    }
    Util_FreeList(names, count);
    return changed;
}
// < SOURCES

// > VALIDATION
int Workspace_Validate(Project *project, Workspace *ws, Project_Issues *issues)
{
    *issues = (Project_Issues){ 0 };
    for (int i = 0; i < ws->issues.count; i++) AddIssue(issues, "%s", ws->issues.items[i]);
    for (int i = 0; i < ws->monitor_count; i++) {
        if (Workspace_FindLayout(ws, ws->monitors[i].layout) == NULL) {
            AddIssue(issues, "monitor '%s': unknown layout '%s'", ws->monitors[i].id, ws->monitors[i].layout);
        }
    }
    for (int i = 0; i < ws->window_count; i++) {
        Ws_Window *window = &ws->windows[i];
        Layout_Monitor *monitor = window->monitor[0] ? Workspace_FindMonitor(ws, window->monitor) : NULL;
        if (window->monitor[0] && monitor == NULL) AddIssue(issues, "window '%s': unknown monitor '%s'", window->id, window->monitor);
        if (window->docked && monitor != NULL && Layout_FindSlot(Workspace_FindLayout(ws, monitor->layout), window->slot) < 0) {
            AddIssue(issues, "window '%s': slot '%s' is not in layout '%s' of %s", window->id, window->slot, monitor->layout, monitor->id);
        }
        if (window->type == EWs_Player) {
            Ws_Player *player = &window->player;
            if (player->source_type == ESource_None) continue;
            if (!Source_Exists(project, player->source_type, player->source)) {
                AddIssue(issues, "player '%s': unknown %s '%s'", window->id, Source_Name(player->source_type), player->source);
                continue;
            }
            Source_Info info;
            if (Source_Build(project, player->source_type, player->source, &info)) {
                for (int s = 0; s < info.count; s++) {
                    bool missing = info.segments[s].path[0] == '\0' || !Util_FileExists(info.segments[s].path);
                    if (missing) { AddIssue(issues, "player '%s': source media missing", window->id); break; }
                }
                bool has_range = player->a_ms >= 0 || player->b_ms >= 0;
                bool bad_range = has_range && (player->a_ms < 0 || player->b_ms <= player->a_ms || player->b_ms > info.duration_ms);
                if (bad_range) AddIssue(issues, "player '%s': invalid A/B range %lld..%lld ms", window->id, (long long)player->a_ms, (long long)player->b_ms);
                Source_Free(&info);
            }
        }
        if (window->type == EWs_Timeline && window->timeline.timeline[0] && Timeline_Find(project, window->timeline.timeline) == NULL) {
            AddIssue(issues, "timeline window '%s': unknown timeline '%s'", window->id, window->timeline.timeline);
        }
    }
    return issues->count;
}
// < VALIDATION
