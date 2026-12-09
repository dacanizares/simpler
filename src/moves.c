#include "moves.h"
#include "ini.h"
#include "media.h"
#include "project.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// > HELPERS
static void NowText(char *out, size_t size)
{
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    strftime(out, size, "%Y-%m-%dT%H:%M:%S", &local);
}

// This computer: /etc/machine-id, or the host name when there is none.
static void MachineId(char *out, size_t size)
{
    char *data = Util_ReadFile("/etc/machine-id", NULL);
    if (data != NULL) {
        Util_CopyString(out, size, Util_Trim(data));
        free(data);
        if (out[0] != '\0') return;
    }
    char host[128] = "";
    gethostname(host, sizeof(host) - 1);
    snprintf(out, size, "host-%s", host[0] ? host : "unknown");
}

// Logged paths are relative to the project root when inside it, so they work wherever the
// project is on another computer; paths outside the project are kept absolute.
static void StoredPath(const Project *project, const char *absolute, char *out, size_t size)
{
    size_t root_length = strlen(project->root);
    bool inside = strncmp(absolute, project->root, root_length) == 0 && absolute[root_length] == '/';
    Util_CopyString(out, size, inside ? absolute + root_length + 1 : absolute);
}

static void ResolvedPath(const Project *project, const char *stored, char *out, size_t size)
{
    if (Util_IsAbsolutePath(stored)) Util_CopyString(out, size, stored);
    else                             Util_JoinPath(out, size, project->root, stored);
    Util_NormalizePath(out);
}

// Any entry at the path: a file, a folder or a link (rename(2) would never overwrite it).
static bool PathTaken(const char *path)
{
    struct stat info;
    return lstat(path, &info) == 0;
}

static bool SameFile(const char *a, const char *b)
{
    struct stat info_a, info_b;
    return stat(a, &info_a) == 0 && stat(b, &info_b) == 0 && info_a.st_dev == info_b.st_dev && info_a.st_ino == info_b.st_ino;
}

// `done=3,7,9`: entries done out of order on this computer.
static bool InList(const char *list, int number)
{
    if (list == NULL) return false;
    const char *cursor = list;
    while (*cursor) {
        char *end = NULL;
        long value = strtol(cursor, &end, 10);
        if (end == cursor) { cursor++; continue; }
        if (value == number) return true;
        cursor = end;
    }
    return false;
}
// < HELPERS

// > LOCAL STATE
static void LocalPath(const Project *project, char *out, size_t size)
{
    Project_Path(project, MOVES_LOCAL, out, size);
}

static bool LoadLocal(const Project *project, Ini *ini, char *machine, size_t size)
{
    char path[PATH_LEN];
    LocalPath(project, path, sizeof(path));
    MachineId(machine, size);
    return Ini_LoadOrEmpty(ini, path);
}

static bool SaveLocal(const Project *project, const Ini *ini)
{
    char path[PATH_LEN], dir[PATH_LEN];
    LocalPath(project, path, sizeof(path));
    Util_DirName(dir, sizeof(dir), path);
    if (!Util_MakeDirs(dir)) return false;
    return Ini_Save(ini, path);
}

// Marks `number` done in the loaded state: it extends `applied` when it is the next one,
// otherwise it joins `done`; then `applied` takes in the listed ones that now follow it.
static void LocalMarkDone(Ini *ini, const char *machine, int number, const char *what)
{
    char host[128] = "", key[32], value[PATH_LEN], now[32];
    gethostname(host, sizeof(host) - 1);
    if (host[0]) Ini_Set(ini, machine, "host", host);

    int64_t applied = 0;
    Ini_GetInt64(ini, machine, "applied", &applied);
    char list[1024];
    Util_CopyString(list, sizeof(list), Ini_GetOr(ini, machine, "done", ""));
    if (number == applied + 1) applied = number;
    else if (number > applied && !InList(list, number)) {
        size_t length = strlen(list);
        snprintf(list + length, sizeof(list) - length, "%s%d", length > 0 ? "," : "", number);
    }
    while (InList(list, (int)applied + 1)) applied++;

    // Keep only what is still past `applied`.
    char kept[1024] = "";
    const char *cursor = list;
    while (*cursor) {
        char *end = NULL;
        long item = strtol(cursor, &end, 10);
        if (end == cursor) { cursor++; continue; }
        if (item > applied) {
            size_t length = strlen(kept);
            snprintf(kept + length, sizeof(kept) - length, "%s%ld", length > 0 ? "," : "", item);
        }
        cursor = end;
    }
    Ini_SetInt64(ini, machine, "applied", applied);
    if (kept[0]) Ini_Set(ini, machine, "done", kept);
    else         Ini_Remove(ini, machine, "done");

    NowText(now, sizeof(now));
    snprintf(key, sizeof(key), "entry.%d", number);
    snprintf(value, sizeof(value), "%s %s", what, now);
    Ini_Set(ini, machine, key, value);
}
// < LOCAL STATE

// > LOG
static void LogPath(const Project *project, char *out, size_t size)
{
    Project_Path(project, MOVES_FILE, out, size);
}

static bool EntryNumber(const char *section, int *out)
{
    if (strncmp(section, "move.", 5) != 0) return false;
    return Util_ParseInt(section + 5, out) && *out > 0;
}

static int CompareEntries(const void *a, const void *b)
{
    return ((const Move_Entry *)a)->number - ((const Move_Entry *)b)->number;
}

static bool ReadLog(const Project *project, Moves *moves)
{
    memset(moves, 0, sizeof(*moves));
    char path[PATH_LEN];
    LogPath(project, path, sizeof(path));
    if (!Util_FileExists(path)) return true;
    Ini ini;
    if (!Ini_Load(&ini, path)) return false;
    int cap = 0;
    for (int i = 0; i < ini.count; i++) {
        const Ini_Line *line = &ini.lines[i];
        int number = 0;
        if (line->type != EIni_Line_Section || !EntryNumber(line->text, &number)) continue;
        const char *from = Ini_Get(&ini, line->text, "from");
        const char *to   = Ini_Get(&ini, line->text, "to");
        if (from == NULL || to == NULL || from[0] == '\0' || to[0] == '\0') continue;
        ARRAY_RESERVE_ONE(moves->entries, moves->count, cap);
        Move_Entry *entry = &moves->entries[moves->count++];
        memset(entry, 0, sizeof(*entry));
        entry->number = number;
        Util_CopyString(entry->time, sizeof(entry->time), Ini_GetOr(&ini, line->text, "time", ""));
        Util_CopyString(entry->media_id, sizeof(entry->media_id), Ini_GetOr(&ini, line->text, "media", ""));
        Util_CopyString(entry->from, sizeof(entry->from), from);
        Util_CopyString(entry->to, sizeof(entry->to), to);
        ResolvedPath(project, from, entry->from_path, sizeof(entry->from_path));
        ResolvedPath(project, to, entry->to_path, sizeof(entry->to_path));
    }
    Ini_Free(&ini);
    if (moves->count > 1) qsort(moves->entries, (size_t)moves->count, sizeof(Move_Entry), CompareEntries);
    return true;
}

bool Moves_Record(Project *project, const char *media_id, const char *from_path, const char *to_path)
{
    char path[PATH_LEN];
    LogPath(project, path, sizeof(path));
    Ini ini;
    if (!Ini_LoadOrEmpty(&ini, path)) return false;
    if (ini.count == 0) {
        Ini_Parse(&ini,
            "; Media file moves, in order (video media move, or Move / rename file in the editor).\n"
            "; Another computer with the same library replays the ones it has not run yet.\n"
            "; Paths are relative to the project folder unless absolute. Do not renumber.\n");
    }
    int last = 0;
    for (int i = 0; i < ini.count; i++) {
        int number = 0;
        if (ini.lines[i].type == EIni_Line_Section && EntryNumber(ini.lines[i].text, &number) && number > last) last = number;
    }
    int number = last + 1;
    char section[32], now[32], from[PATH_LEN], to[PATH_LEN];
    snprintf(section, sizeof(section), "move.%d", number);
    NowText(now, sizeof(now));
    StoredPath(project, from_path, from, sizeof(from));
    StoredPath(project, to_path, to, sizeof(to));
    Ini_Set(&ini, section, "time", now);
    Ini_Set(&ini, section, "media", media_id);
    Ini_Set(&ini, section, "from", from);
    Ini_Set(&ini, section, "to", to);
    bool ok = Ini_Save(&ini, path);
    Ini_Free(&ini);
    if (!ok) return false;

    // Done here. A failure to note it is harmless: the file is already at `to`.
    Ini local;
    char machine[128];
    if (LoadLocal(project, &local, machine, sizeof(machine))) {
        LocalMarkDone(&local, machine, number, "recorded here");
        SaveLocal(project, &local);
        Ini_Free(&local);
    }
    return true;
}
// < LOG

// > STATE
// Moves_Load predicts the replay: paths that earlier pending entries would free or fill.
typedef struct {
    const char  *path;
    bool        taken;
} Overlay;

static bool Taken(const Overlay *overlay, int count, const char *path)
{
    for (int i = count - 1; i >= 0; i--) {
        if (strcmp(overlay[i].path, path) == 0) return overlay[i].taken;
    }
    return PathTaken(path);
}

static void Classify(Moves *moves, int index, const Overlay *overlay, int overlay_count)
{
    Move_Entry *entry = &moves->entries[index];
    bool at_from = Taken(overlay, overlay_count, entry->from_path);
    bool at_to   = Taken(overlay, overlay_count, entry->to_path);
    entry->detail[0] = '\0';
    if (at_from && !at_to) { entry->state = EMove_Pending; return; }
    if (!at_from && at_to) { entry->state = EMove_Done; Util_CopyString(entry->detail, sizeof(entry->detail), "already in place"); return; }
    if (at_from && at_to) {
        bool same = overlay_count == 0 && SameFile(entry->from_path, entry->to_path);
        entry->state = same ? EMove_Done : EMove_Conflict;
        Util_CopyString(entry->detail, sizeof(entry->detail), same ? "already in place (same file)" : "there is a file at both places: keep one, then mark it done");
        return;
    }
    // At neither: fine when a later entry moved it on and it is there.
    char last[PATH_LEN];
    Util_CopyString(last, sizeof(last), entry->to_path);
    for (int j = index + 1; j < moves->count; j++) {
        if (strcmp(moves->entries[j].from_path, last) == 0) Util_CopyString(last, sizeof(last), moves->entries[j].to_path);
    }
    if (strcmp(last, entry->to_path) != 0 && Taken(overlay, overlay_count, last)) {
        entry->state = EMove_Done;
        Util_CopyString(entry->detail, sizeof(entry->detail), "moved on by a later entry");
        return;
    }
    entry->state = EMove_Missing;
    Util_CopyString(entry->detail, sizeof(entry->detail), "the file is at neither place on this computer");
}

static void Count(Moves *moves)
{
    moves->pending = moves->conflicts = moves->missing = moves->failed = 0;
    for (int i = 0; i < moves->count; i++) {
        switch (moves->entries[i].state) {
        case EMove_Pending:  moves->pending++; break;
        case EMove_Conflict: moves->conflicts++; break;
        case EMove_Missing:  moves->missing++; break;
        case EMove_Failed:   moves->failed++; break;
        default: break;
        }
    }
}

// Entries this computer already ran (by the state file) are done without looking at the disk.
static bool LocallyDone(const Ini *local, const char *machine, int number, int64_t applied)
{
    return number <= applied || InList(Ini_Get(local, machine, "done"), number);
}

bool Moves_Load(Project *project, Moves *moves)
{
    if (!ReadLog(project, moves)) return false;
    Ini local;
    char machine[128];
    if (!LoadLocal(project, &local, machine, sizeof(machine))) { Moves_Free(moves); return false; }
    int64_t applied = 0;
    Ini_GetInt64(&local, machine, "applied", &applied);
    moves->applied = (int)applied;

    Overlay *overlay = calloc((size_t)moves->count * 2 + 1, sizeof(Overlay));
    int overlay_count = 0;
    for (int i = 0; i < moves->count; i++) {
        Move_Entry *entry = &moves->entries[i];
        if (LocallyDone(&local, machine, entry->number, applied)) { entry->state = EMove_Done; continue; }
        Classify(moves, i, overlay, overlay_count);
        if (entry->state == EMove_Pending) {
            overlay[overlay_count++] = (Overlay){ entry->from_path, false };
            overlay[overlay_count++] = (Overlay){ entry->to_path, true };
        }
    }
    free(overlay);
    Ini_Free(&local);
    Count(moves);
    return true;
}

static bool MakeParent(const char *path)
{
    char dir[PATH_LEN];
    Util_DirName(dir, sizeof(dir), path);
    return Util_DirExists(dir) || Util_MakeDirs(dir);
}

bool Moves_Apply(Project *project, Moves *moves)
{
    if (!ReadLog(project, moves)) return false;
    Ini local;
    char machine[128];
    if (!LoadLocal(project, &local, machine, sizeof(machine))) { Moves_Free(moves); return false; }
    int64_t applied = 0;
    Ini_GetInt64(&local, machine, "applied", &applied);

    // In log order, on the real disk: each move sees the ones before it.
    for (int i = 0; i < moves->count; i++) {
        Move_Entry *entry = &moves->entries[i];
        if (LocallyDone(&local, machine, entry->number, applied)) { entry->state = EMove_Done; continue; }
        Classify(moves, i, NULL, 0);
        if (entry->state == EMove_Done) { LocalMarkDone(&local, machine, entry->number, entry->detail); continue; }
        if (entry->state != EMove_Pending) continue;
        if (!MakeParent(entry->to_path)) {
            entry->state = EMove_Failed;
            snprintf(entry->detail, sizeof(entry->detail), "cannot create the folder: %s", Error_Get());
            continue;
        }
        if (PathTaken(entry->to_path)) { entry->state = EMove_Conflict; continue; }
        if (rename(entry->from_path, entry->to_path) != 0) {
            entry->state = EMove_Failed;
            if (errno == EXDEV) Util_CopyString(entry->detail, sizeof(entry->detail), "the new place is on another disk: copy it yourself (never copied automatically), then mark it done");
            else                snprintf(entry->detail, sizeof(entry->detail), "rename failed: %s", strerror(errno));
            continue;
        }
        entry->state     = EMove_Done;
        entry->moved_now = true;
        Util_CopyString(entry->detail, sizeof(entry->detail), "moved now");
        LocalMarkDone(&local, machine, entry->number, "moved here");
    }
    bool saved = moves->count == 0 || SaveLocal(project, &local);
    Ini_GetInt64(&local, machine, "applied", &applied);
    moves->applied = (int)applied;
    Ini_Free(&local);
    Count(moves);
    moves->moved_now = 0;
    for (int i = 0; i < moves->count; i++) moves->moved_now += moves->entries[i].moved_now ? 1 : 0;

    for (int i = 0; i < project->media_count; i++) Media_ResolvePath(&project->media[i]);
    Moves_WriteReport(project, moves, NULL, 0);
    return saved;
}

bool Moves_MarkDone(Project *project, int number)
{
    Ini local;
    char machine[128];
    if (!LoadLocal(project, &local, machine, sizeof(machine))) return false;
    LocalMarkDone(&local, machine, number, "marked done by hand");
    bool ok = SaveLocal(project, &local);
    Ini_Free(&local);
    return ok;
}
// < STATE

// > REPORT
const char *Moves_StateName(EMove_State state)
{
    switch (state) {
    case EMove_Done:     return "done";
    case EMove_Pending:  return "pending";
    case EMove_Conflict: return "CONFLICT";
    case EMove_Missing:  return "MISSING";
    case EMove_Failed:   return "FAILED";
    }
    return "?";
}

bool Moves_WriteReport(Project *project, const Moves *moves, char *out_path, size_t size)
{
    char path[PATH_LEN], dir[PATH_LEN], now[32];
    Project_Path(project, MOVES_REPORT, path, sizeof(path));
    if (out_path != NULL) Util_CopyString(out_path, size, path);
    Util_DirName(dir, sizeof(dir), path);
    if (!Util_MakeDirs(dir)) return false;

    size_t cap = 4096, length = 0;
    char *text = malloc(cap);
    if (text == NULL) return false;
    text[0] = '\0';
#define REPORT(...) do { \
        int need_ = snprintf(NULL, 0, __VA_ARGS__); \
        while (length + (size_t)need_ + 1 > cap) { cap *= 2; text = realloc(text, cap); if (text == NULL) return false; } \
        snprintf(text + length, cap - length, __VA_ARGS__); \
        length += (size_t)need_; \
    } while (0)

    NowText(now, sizeof(now));
    REPORT("Moves report, %s\n", now);
    REPORT("Moves log: %d entries; this computer is at move.%d; %d moved now, %d pending, %d conflicts, %d missing, %d failed\n",
           moves->count, moves->applied, moves->moved_now, moves->pending, moves->conflicts, moves->missing, moves->failed);
    for (int i = 0; i < moves->count; i++) {
        const Move_Entry *entry = &moves->entries[i];
        if (entry->state == EMove_Done) continue;
        REPORT("\n%s move.%d (%s, media %s): %s\n  from %s\n  to   %s\n", Moves_StateName(entry->state), entry->number,
               entry->time, entry->media_id[0] ? entry->media_id : "?", entry->detail, entry->from_path, entry->to_path);
    }
    int missing_media = 0;
    for (int i = 0; i < project->media_count; i++) missing_media += project->media[i].missing ? 1 : 0;
    REPORT("\nMissing media: %d\n", missing_media);
    for (int i = 0; i < project->media_count; i++) {
        if (project->media[i].missing) REPORT("  %s  %s\n", project->media[i].id, project->media[i].path);
    }
#undef REPORT
    bool ok = Util_WriteFileAtomic(path, text, length);
    free(text);
    return ok;
}

void Moves_Free(Moves *moves)
{
    free(moves->entries);
    memset(moves, 0, sizeof(*moves));
}
// < REPORT
