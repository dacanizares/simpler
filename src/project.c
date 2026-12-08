#include "project.h"
#include "ini.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// > PATHS
void Project_Path(const Project *project, const char *relative, char *out, size_t size)
{
    Util_JoinPath(out, size, project->root, relative);
}

// Walks up from start_dir until a directory containing project.ini is found.
bool Project_Locate(const char *start_dir, char *out_root, size_t size)
{
    char current[PATH_LEN];
    if (!Util_AbsolutePath(current, sizeof(current), start_dir)) return false;
    for (;;) {
        char candidate[PATH_LEN];
        Util_JoinPath(candidate, sizeof(candidate), current, PROJECT_FILE);
        if (Util_FileExists(candidate)) {
            Util_CopyString(out_root, size, current);
            return true;
        }
        if (strcmp(current, "/") == 0) break;
        char parent[PATH_LEN];
        Util_DirName(parent, sizeof(parent), current);
        Util_CopyString(current, sizeof(current), parent);
    }
    Error_Set("no %s found in '%s' or its parents (use -C <project> or 'project create')", PROJECT_FILE, start_dir);
    return false;
}
// < PATHS

// > CREATE
static const char *PROJECT_DIRS[] = { "media", "blocks", "timelines", "cache", "export" };

bool Project_Create(const char *dir, const char *name)
{
    char root[PATH_LEN];
    if (!Util_AbsolutePath(root, sizeof(root), dir)) return false;
    char ini_path[PATH_LEN];
    Util_JoinPath(ini_path, sizeof(ini_path), root, PROJECT_FILE);
    if (Util_FileExists(ini_path)) {
        Error_Set("'%s' already contains a project", dir);
        return false;
    }
    if (!Util_MakeDirs(root)) return false;
    for (size_t i = 0; i < sizeof(PROJECT_DIRS) / sizeof(PROJECT_DIRS[0]); i++) {
        char sub[PATH_LEN];
        Util_JoinPath(sub, sizeof(sub), root, PROJECT_DIRS[i]);
        if (!Util_MakeDirs(sub)) return false;
    }

    // cache/ and export/ hold generated files: keep them out of version control.
    char gitignore[PATH_LEN];
    Util_JoinPath(gitignore, sizeof(gitignore), root, ".gitignore");
    if (!Util_FileExists(gitignore)) {
        const char *ignore = "cache/\nexport/\n";
        if (!Util_WriteFileAtomic(gitignore, ignore, strlen(ignore))) return false;
    }

    char base_name[NAME_LEN];
    Util_CopyString(base_name, sizeof(base_name), Util_BaseName(root));
    Ini ini;
    Ini_Init(&ini);
    Ini_Set(&ini, "project", "name", name != NULL && name[0] != '\0' ? name : base_name);
    Ini_Set(&ini, "project", "version", "1");
    Ini_Set(&ini, "project", "default_timeline", "main");
    bool ok = Ini_Save(&ini, ini_path);
    Ini_Free(&ini);
    if (!ok) return false;

    // Every new project starts with an empty "main" timeline.
    Project project;
    if (!Project_Open(&project, root)) return false;
    ok = Timeline_Find(&project, "main") != NULL || Timeline_Create(&project, "main", "Main");
    Project_Free(&project);
    return ok;
}
// < CREATE

// > LOAD
static void AddLoadIssue(Project *project, const char *text)
{
    ARRAY_RESERVE_ONE(project->load_issues, project->load_issue_count, project->load_issue_cap);
    project->load_issues[project->load_issue_count++] = Util_StringDup(text);
}

static void LoadMedia(Project *project)
{
    char dir[PATH_LEN];
    Project_Path(project, "media", dir, sizeof(dir));
    char **names = NULL;
    int count = Util_ListFiles(dir, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), dir, names[i]);
        Media media;
        if (!Media_LoadFile(path, &media)) { AddLoadIssue(project, Error_Get()); continue; }
        // A hand-written INI may contain only [media]: fill in the technical sections once.
        bool never_probed = !media.has_video && !media.has_audio && !media.missing;
        if (never_probed) {
            Ffmpeg_ProbeInfo info;
            if (Ffmpeg_Probe(media.path, &info)) {
                Media_ApplyProbe(&media, &info);
                if (!Media_Save(&media)) AddLoadIssue(project, Error_Get());
            } else {
                AddLoadIssue(project, Error_Get());
            }
        }
        ARRAY_RESERVE_ONE(project->media, project->media_count, project->media_cap);
        project->media[project->media_count++] = media;
    }
    Util_FreeList(names, count);
}

static void LoadBlocks(Project *project)
{
    char dir[PATH_LEN];
    Project_Path(project, "blocks", dir, sizeof(dir));
    char **names = NULL;
    int count = Util_ListFiles(dir, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), dir, names[i]);
        Block block;
        if (!Block_LoadFile(path, &block)) { AddLoadIssue(project, Error_Get()); continue; }
        ARRAY_RESERVE_ONE(project->blocks, project->block_count, project->block_cap);
        project->blocks[project->block_count++] = block;
    }
    Util_FreeList(names, count);
}

static void LoadTimelines(Project *project)
{
    char dir[PATH_LEN];
    Project_Path(project, "timelines", dir, sizeof(dir));
    char **names = NULL;
    int count = Util_ListFiles(dir, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), dir, names[i]);
        Timeline timeline;
        if (!Timeline_LoadFile(path, &timeline)) { AddLoadIssue(project, Error_Get()); continue; }
        ARRAY_RESERVE_ONE(project->timelines, project->timeline_count, project->timeline_cap);
        project->timelines[project->timeline_count++] = timeline;
    }
    Util_FreeList(names, count);
}

static void LoadAlbums(Project *project)
{
    char dir[PATH_LEN];
    Project_Path(project, "albums", dir, sizeof(dir));
    char **names = NULL;
    int count = Util_ListFiles(dir, ".ini", &names);
    for (int i = 0; i < count; i++) {
        char path[PATH_LEN];
        Util_JoinPath(path, sizeof(path), dir, names[i]);
        Album album;
        if (!Album_LoadFile(path, &album)) { AddLoadIssue(project, Error_Get()); continue; }
        ARRAY_RESERVE_ONE(project->albums, project->album_count, project->album_cap);
        project->albums[project->album_count++] = album;
    }
    Util_FreeList(names, count);
    Album_Sort(project);
}

// project.ini [tags]: one `id=name` per tag. Bad ids are reported and left in the file.
static void LoadTags(Project *project, const Ini *ini)
{
    for (int i = 0; i < ini->count; i++) {
        const Ini_Line *line = &ini->lines[i];
        if (line->type != EIni_Line_Pair || strcmp(line->section, "tags") != 0) continue;
        if (!Util_IsValidId(line->key)) {
            char text[PATH_LEN];
            snprintf(text, sizeof(text), "%s [tags]: invalid tag id '%s'", PROJECT_FILE, line->key);
            AddLoadIssue(project, text);
            continue;
        }
        if (Tag_Find(project, line->key) != NULL) continue;
        Tag tag = { 0 };
        Util_CopyString(tag.id, sizeof(tag.id), line->key);
        Util_CopyString(tag.name, sizeof(tag.name), line->value[0] != '\0' ? line->value : line->key);
        ARRAY_RESERVE_ONE(project->tags, project->tag_count, project->tag_cap);
        project->tags[project->tag_count++] = tag;
    }
}

bool Project_Open(Project *project, const char *dir)
{
    *project = (Project){ 0 };
    if (!Util_AbsolutePath(project->root, sizeof(project->root), dir)) return false;

    char ini_path[PATH_LEN];
    Project_Path(project, PROJECT_FILE, ini_path, sizeof(ini_path));
    Ini ini;
    if (!Util_FileExists(ini_path)) {
        Error_Set("'%s' is not a project (no %s)", dir, PROJECT_FILE);
        return false;
    }
    if (!Ini_Load(&ini, ini_path)) return false;
    Util_CopyString(project->name, sizeof(project->name), Ini_GetOr(&ini, "project", "name", Util_BaseName(project->root)));
    Util_CopyString(project->default_timeline, sizeof(project->default_timeline), Ini_GetOr(&ini, "project", "default_timeline", "main"));
    LoadTags(project, &ini);
    Ini_Free(&ini);

    LoadMedia(project);
    LoadBlocks(project);
    LoadTimelines(project);
    LoadAlbums(project);
    return true;
}

void Project_Free(Project *project)
{
    for (int i = 0; i < project->timeline_count; i++) Timeline_FreeEntries(&project->timelines[i]);
    free(project->timelines);
    for (int i = 0; i < project->album_count; i++) Album_Free(&project->albums[i]);
    free(project->albums);
    free(project->blocks);
    free(project->media);
    free(project->tags);
    Util_FreeList(project->load_issues, project->load_issue_count);
    *project = (Project){ 0 };
}

// Throws away the in-memory copy and reads the directory again.
bool Project_Reload(Project *project)
{
    char root[PATH_LEN];
    Util_CopyString(root, sizeof(root), project->root);
    Project fresh;
    if (!Project_Open(&fresh, root)) return false;
    Project_Free(project);
    *project = fresh;
    return true;
}

// Cheap fingerprint of the project files (names + mtimes) used to notice external edits.
int64_t Project_Signature(const Project *project)
{
    static const char *dirs[] = { "", "media", "blocks", "timelines", "albums" };
    int64_t signature = 1469598103934665603LL;
    for (size_t d = 0; d < sizeof(dirs) / sizeof(dirs[0]); d++) {
        char dir[PATH_LEN];
        Project_Path(project, dirs[d], dir, sizeof(dir));
        char **names = NULL;
        int count = Util_ListFiles(dir, ".ini", &names);
        for (int i = 0; i < count; i++) {
            char path[PATH_LEN];
            Util_JoinPath(path, sizeof(path), dir, names[i]);
            for (const char *c = names[i]; *c; c++) signature = (signature ^ *c) * 1099511628211LL;
            signature = (signature ^ Util_FileMtime(path)) * 1099511628211LL;
        }
        Util_FreeList(names, count);
    }
    return signature;
}
// < LOAD

// > VALIDATION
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

int Project_Validate(Project *project, Project_Issues *issues)
{
    *issues = (Project_Issues){ 0 };
    for (int i = 0; i < project->load_issue_count; i++) AddIssue(issues, "unreadable file: %s", project->load_issues[i]);

    for (int i = 0; i < project->media_count; i++) {
        Media *media = &project->media[i];
        Media_ResolvePath(media);
        if (media->missing) AddIssue(issues, "media '%s': file missing: %s", media->id, media->path);
        for (int t = 0; t < media->tag_count; t++) {
            if (Tag_Find(project, media->tags[t]) == NULL) AddIssue(issues, "media '%s': unknown tag '%s' (create it with 'tag create')", media->id, media->tags[t]);
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(project->media[j].id, media->id) == 0) AddIssue(issues, "duplicate media id '%s' (%s and %s)", media->id, project->media[j].ini_path, media->ini_path);
        }
    }

    for (int i = 0; i < project->block_count; i++) {
        Block *block = &project->blocks[i];
        if (!Block_Check(project, block)) AddIssue(issues, "%s", Error_Get());
        for (int t = 0; t < block->tag_count; t++) {
            if (Tag_Find(project, block->tags[t]) == NULL) AddIssue(issues, "block '%s': tag '%s' is not in project.ini [tags]", block->id, block->tags[t]);
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(project->blocks[j].id, block->id) == 0) AddIssue(issues, "duplicate block id '%s' (%s and %s)", block->id, project->blocks[j].ini_path, block->ini_path);
        }
    }

    for (int t = 0; t < project->timeline_count; t++) {
        Timeline *timeline = &project->timelines[t];
        for (int e = 0; e < timeline->entry_count; e++) {
            if (Block_Find(project, timeline->entries[e]) == NULL) {
                AddIssue(issues, "timeline '%s' position %d: unknown block '%s'", timeline->id, e + 1, timeline->entries[e]);
            }
        }
        for (int tr = 0; tr < timeline->track_count; tr++) {
            const Timeline_Track *track = &timeline->tracks[tr];
            for (int c = 0; c < track->clip_count; c++) {
                if (Block_Find(project, track->clips[c].block) == NULL) {
                    AddIssue(issues, "timeline '%s' track '%s' clip %d: unknown block '%s'", timeline->id, track->id, c + 1, track->clips[c].block);
                } else if (c > 0 && track->clips[c].start_ms < Timeline_ClipEnd(project, &track->clips[c - 1])) {
                    AddIssue(issues, "timeline '%s' track '%s' clip %d overlaps the previous clip (it is skipped)", timeline->id, track->id, c + 1);
                }
            }
        }
        if (!Ffmpeg_ValidateExportSettings(&timeline->export)) AddIssue(issues, "timeline '%s': %s", timeline->id, Error_Get());
    }
    for (int a = 0; a < project->album_count; a++) {
        const Album *album = &project->albums[a];
        for (int i = 0; i < album->item_count; i++) {
            const char *block_id = Album_ItemBlock(album->items[i]);
            if (block_id != NULL && Block_Find(project, block_id) == NULL) AddIssue(issues, "album '%s' position %d: unknown block '%s'", album->id, i + 1, block_id);
            if (block_id == NULL && Media_Find(project, album->items[i]) == NULL) AddIssue(issues, "album '%s' position %d: unknown media '%s'", album->id, i + 1, album->items[i]);
        }
    }
    if (project->timeline_count > 0 && Timeline_Find(project, project->default_timeline) == NULL) {
        AddIssue(issues, "project.ini: default_timeline '%s' does not exist", project->default_timeline);
    }
    return issues->count;
}

void Project_FreeIssues(Project_Issues *issues)
{
    Util_FreeList(issues->items, issues->count);
    *issues = (Project_Issues){ 0 };
}
// < VALIDATION

// > PASSKEY
static void PasskeyHash(const char *salt, const char *passkey, char out[65])
{
    char text[512];
    snprintf(text, sizeof(text), "%s:%s", salt, passkey);
    Util_Sha256Hex(text, strlen(text), out);
}

bool Project_CheckPasskey(const char *root, const char *passkey)
{
    char ini_path[PATH_LEN];
    Util_JoinPath(ini_path, sizeof(ini_path), root, PROJECT_FILE);
    Ini ini;
    if (!Ini_Load(&ini, ini_path)) return false;
    const char *salt   = Ini_GetOr(&ini, "project", "passkey_salt", "");
    const char *stored = Ini_GetOr(&ini, "project", "passkey_sha256", "");
    bool ok;
    if (stored[0] == '\0') {
        ok = strcmp(passkey, PROJECT_DEFAULT_PASSKEY) == 0;
    } else {
        char hash[65];
        PasskeyHash(salt, passkey, hash);
        ok = strcmp(hash, stored) == 0;
    }
    Ini_Free(&ini);
    if (!ok) Error_Set("wrong passkey");
    return ok;
}

bool Project_SetPasskey(const char *root, const char *old_passkey, const char *new_passkey)
{
    if (!Project_CheckPasskey(root, old_passkey)) {
        Error_Set("the current passkey is wrong");
        return false;
    }
    size_t length = strlen(new_passkey);
    if (length == 0 || length > 200) {
        Error_Set("the new passkey must have 1 to 200 characters");
        return false;
    }
    // Printable ASCII only, so it can always be typed in the GUI.
    for (size_t i = 0; i < length; i++) {
        if (new_passkey[i] < 32 || new_passkey[i] > 126) {
            Error_Set("the passkey may only use printable ASCII characters");
            return false;
        }
    }
    char salt[33], hash[65];
    if (!Util_RandomHex(salt, 16)) return false;
    PasskeyHash(salt, new_passkey, hash);

    char ini_path[PATH_LEN];
    Util_JoinPath(ini_path, sizeof(ini_path), root, PROJECT_FILE);
    Ini ini;
    if (!Ini_Load(&ini, ini_path)) return false;
    Ini_Set(&ini, "project", "passkey_salt", salt);
    Ini_Set(&ini, "project", "passkey_sha256", hash);
    bool ok = Ini_Save(&ini, ini_path);
    Ini_Free(&ini);
    return ok;
}
// < PASSKEY
