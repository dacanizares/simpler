#include "cli.h"
#include "frames.h"
#include "moves.h"
#include "project.h"
#include "workspace.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > HELP
static const char *USAGE =
    "usage: video [-C PROJECT_DIR] COMMAND [ARGS]\n"
    "\n"
    "Times are milliseconds (12500) or clock time (0:12.5). Positions are 1-based.\n"
    "The project is found by searching upward from the current directory,\n"
    "or given with -C DIR or the VIDEO_PROJECT environment variable.\n"
    "\n"
    "project create DIR [--name NAME]     create a project directory\n"
    "project info                         summary of the project\n"
    "project validate                     check every reference (exit 3 on problems)\n"
    "project passkey OLD NEW              change the passkey the GUI asks for (default 123)\n"
    "\n"
    "import FILE... [--copy] [--id ID]    add media (referenced in place unless --copy)\n"
    "media list [--tag TAG] | info ID\n"
    "media tag ID TAG...                  apply tags to a media (the tags must exist)\n"
    "media untag ID TAG...                take tags off a media\n"
    "media relink ID PATH                 point a media ID at a new/moved file\n"
    "media replace ID PATH [--force]      use another file (e.g. better quality); blocks must still fit\n"
    "media rename ID NEW_ID               change the ID; blocks and players follow\n"
    "media move ID PATH                   move/rename the file on disk (same disk, never overwrites)\n"
    "media scan [DIR]                     import every media file under DIR (default: the project)\n"
    "media find-missing                   relink missing files found by name inside the project\n"
    "media moves [list|apply|done N]      the file moves log: state here, replay it, mark one done\n"
    "media refresh ID                     re-read technical metadata with ffprobe\n"
    "media remove ID                      forget a media (the file is never deleted)\n"
    "media thumb ID [TIME] [OUT.png]      extract a thumbnail (cached in cache/)\n"
    "\n"
    "tag list                             project tags and how many media use each\n"
    "album create ID [--name NAME]        an ordered collection of media (album, folder)\n"
    "album list | show ID | delete ID     delete keeps the media\n"
    "album add ID ITEM...                 append media IDs or block:ID items to the album\n"
    "album remove ID POS | move ID FROM TO\n"
    "album rename ID NAME | position ID POS   POS among the albums (1 = first)\n"
    "\n"
    "tag create ID [--name NAME]\n"
    "tag rename ID NAME\n"
    "tag delete ID [--force]              --force also takes it off every media\n"
    "\n"
    "block create MEDIA ID START END [--name NAME]\n"
    "block replace ID NEW_ID              use NEW_ID instead of ID in every compositor\n"
    "block list [--tag TAG] | info ID\n"
    "block tag ID TAG... | untag ID TAG...   tags work on blocks like on media\n"
    "block rename ID NAME\n"
    "block duplicate ID NEW_ID\n"
    "block trim ID START END              change the block (affects all its uses)\n"
    "block split ID AT [FIRST SECOND]     make two new blocks; AT is source time\n"
    "block delete ID [--force]            --force also removes its timeline entries\n"
    "block from-range TYPE ID A B [--name NAME]\n"
    "                                     blocks for [A, B) of a media, block or timeline\n"
    "                                     (one per source fragment)\n"
    "\n"
    "timeline create ID [--name NAME]\n"
    "timeline list | inspect ID | delete ID\n"
    "timeline append ID BLOCK...\n"
    "timeline insert ID POS BLOCK\n"
    "timeline remove ID POS               remove the entry (the block stays)\n"
    "timeline move ID FROM TO\n"
    "timeline duplicate ID POS\n"
    "timeline split ID POS OFFSET         OFFSET is relative to the entry start\n"
    "timeline trim ID POS START END       START/END are source times\n"
    "timeline resolve ID TIME             which media/time plays at TIME\n"
    "timeline set ID KEY VALUE            name, width, height, fps, codec, crf, preset,\n"
    "                                     audio_codec, audio_bitrate, sample_rate,\n"
    "                                     max_inputs, memory_limit_mb\n"
    "timeline track ID add [TRACK] [--name NAME]   new track on top (highest priority)\n"
    "timeline track ID remove TRACK [--force]\n"
    "timeline track ID move TRACK POS     priority: 1 = top (covers the tracks below)\n"
    "timeline track ID set TRACK name|volume|muted VALUE\n"
    "timeline clip ID add TRACK BLOCK START   place a block on a track at START\n"
    "timeline clip ID move TRACK N START\n"
    "timeline clip ID remove TRACK N\n"
    "timeline clip ID set TRACK N fade_in|fade_out|gain VALUE   sound envelope of a clip\n"
    "timeline clip ID trim TRACK N SRC_START SRC_END   new source range (sound stays in place)\n"
    "timeline clip ID split TRACK N OFFSET   cut a clip in two\n"
    "\n"
    "export TIMELINE [OUTPUT] [--width W] [--height H] [--fps F] [--crf N]\n"
    "       [--preset P] [--max-inputs N] [--memory-limit MB] [--dry-run]\n"
    "                                     default OUTPUT: export/TIMELINE.mp4 (.mp3 without pictures)\n"
    "                                     .mp3 .m4a .opus .ogg .flac .wav: sound only\n"
    "\n"
    "frame TYPE ID TIME                   exact frame info at TIME of a media, block or timeline\n"
    "\n"
    "workspace show | validate | layouts  the GUI workspace (workspace/active.ini ...)\n"
    "workspace add-player TYPE ID [--id ID] [--at TIME] [--mode compact|edit]\n"
    "          [--monitor ID] [--slot SLOT] [--volume V] [--sound] [--a TIME --b TIME] [--no-repeat]\n"
    "workspace remove WINDOW_ID\n"
    "workspace set KEY VALUE              name, desktop_mode, restore_playback\n"
    "workspace monitor ID KEY VALUE       name, layout, enabled, x, y, width, height\n"
    "workspace preset list | save [NAME] | load NAME | rename NAME NEW | delete NAME\n"
    "    (--preset NAME on show/validate/add-player/remove/set/monitor edits that preset)\n"
    "\n"
    "gui [PROJECT_DIR]                    open the graphical editor\n"
    "help                                 this text\n";

void Cli_PrintUsage(void)
{
    fputs(USAGE, stdout);
}
// < HELP

// > ARGUMENTS
typedef struct {
    int     count;
    char    **items;
} Args;

static int Fail(int code, const char *message)
{
    fprintf(stderr, "video: %s\n", message);
    return code;
}

static int FailEngine(void)
{
    return Fail(CLI_FAILED, Error_Get());
}

#define PRESET_USAGE "workspace preset list | save [NAME] | load NAME | rename NAME NEW | delete NAME"

static int Usage(const char *what)
{
    fprintf(stderr, "video: usage: video %s\n", what);
    return CLI_USAGE;
}

// Removes "--name VALUE" (or a flag without value) from args. Returns the value, "" for flags, NULL if absent.
static const char *TakeOption(Args *args, const char *name, bool has_value)
{
    for (int i = 0; i < args->count; i++) {
        if (strcmp(args->items[i], name) != 0) continue;
        if (has_value && i + 1 >= args->count) return NULL;
        const char *value = has_value ? args->items[i + 1] : "";
        int removed = has_value ? 2 : 1;
        memmove(&args->items[i], &args->items[i + removed], (size_t)(args->count - i - removed) * sizeof(char *));
        args->count -= removed;
        return value;
    }
    return NULL;
}

static bool HasUnknownOption(const Args *args)
{
    for (int i = 0; i < args->count; i++) {
        if (strncmp(args->items[i], "--", 2) == 0) {
            fprintf(stderr, "video: unknown option '%s'\n", args->items[i]);
            return true;
        }
    }
    return false;
}

static bool ParseTime(const char *text, int64_t *out)
{
    if (Util_ParseTimeMs(text, out)) return true;
    fprintf(stderr, "video: invalid time '%s' (use milliseconds or H:MM:SS.mmm)\n", text);
    return false;
}

static bool ParsePosition(const char *text, int *out_index)
{
    int position = 0;
    if (!Util_ParseInt(text, &position) || position < 1) {
        fprintf(stderr, "video: invalid position '%s' (positions start at 1)\n", text);
        return false;
    }
    *out_index = position - 1;
    return true;
}

static void FormatTime(char *out, size_t size, int64_t ms)
{
    Util_FormatMs(out, size, ms);
}
// < ARGUMENTS

// > PROJECT
static int OpenProject(Project *project, const char *project_dir)
{
    char root[PATH_LEN];
    const char *start = project_dir != NULL ? project_dir : ".";
    if (project_dir != NULL) {
        if (!Project_Open(project, project_dir)) return FailEngine();
        return CLI_OK;
    }
    if (!Project_Locate(start, root, sizeof(root))) return FailEngine();
    if (!Project_Open(project, root)) return FailEngine();
    return CLI_OK;
}

static int ProjectInfo(Project *project)
{
    printf("project:   %s\n", project->name);
    printf("root:      %s\n", project->root);
    printf("media:     %d\n", project->media_count);
    printf("blocks:    %d\n", project->block_count);
    printf("timelines: %d (default: %s)\n", project->timeline_count, project->default_timeline);
    for (int i = 0; i < project->load_issue_count; i++) printf("warning:   %s\n", project->load_issues[i]);
    return CLI_OK;
}

static int ProjectValidate(Project *project)
{
    Project_Issues issues;
    int count = Project_Validate(project, &issues);
    for (int i = 0; i < issues.count; i++) printf("error: %s\n", issues.items[i]);
    Project_FreeIssues(&issues);
    if (count > 0) {
        printf("%d problem(s) found\n", count);
        return CLI_INVALID;
    }
    printf("ok: %d media, %d blocks, %d timelines\n", project->media_count, project->block_count, project->timeline_count);
    return CLI_OK;
}
// < PROJECT

// > MEDIA
static void PrintMedia(const Media *media)
{
    char duration[32];
    FormatTime(duration, sizeof(duration), media->duration_ms);
    printf("%-16s %-12s %s", media->id, duration, media->missing ? "MISSING " : "");
    if (media->has_video) printf("%dx%d@%s %s ", media->width, media->height, media->fps, media->video_codec);
    if (media->has_audio) printf("audio %s %dHz %dch ", media->audio_codec, media->sample_rate, media->channels);
    else                  printf("no-audio ");
    printf("%s", media->file);
    for (int i = 0; i < media->tag_count; i++) printf("%s%s", i == 0 ? "  tags=" : ",", media->tags[i]);
    printf("\n");
}

static int CmdImport(Project *project, Args *args)
{
    bool copy           = TakeOption(args, "--copy", false) != NULL;
    const char *id      = TakeOption(args, "--id", true);
    if (HasUnknownOption(args)) return CLI_USAGE;
    if (args->count < 1) return Usage("import FILE... [--copy] [--id ID]");
    if (id != NULL && args->count > 1) return Fail(CLI_USAGE, "--id can only be used with a single file");

    int failures = 0;
    for (int i = 0; i < args->count; i++) {
        Media *media = NULL;
        if (!Media_Import(project, args->items[i], id, copy, &media)) {
            fprintf(stderr, "video: %s\n", Error_Get());
            failures++;
            continue;
        }
        printf("imported ");
        PrintMedia(media);
    }
    return failures > 0 ? CLI_FAILED : CLI_OK;
}

static int CmdMedia(Project *project, Args *args)
{
    if (args->count < 1) return Usage("media list|info|tag|untag|relink|replace|rename|move|moves|scan|find-missing|refresh|remove|thumb ...");
    const char *sub = args->items[0];
    char **rest = args->items + 1;
    int rest_count = args->count - 1;

    if (strcmp(sub, "list") == 0) {
        Args list = { rest_count, rest };
        const char *tag = TakeOption(&list, "--tag", true);
        if (HasUnknownOption(&list) || list.count != 0) return Usage("media list [--tag TAG]");
        for (int i = 0; i < project->media_count; i++) {
            if (tag == NULL || Media_HasTag(&project->media[i], tag)) PrintMedia(&project->media[i]);
        }
        return CLI_OK;
    }
    if (strcmp(sub, "tag") == 0 || strcmp(sub, "untag") == 0) {
        bool applied = strcmp(sub, "tag") == 0;
        if (rest_count < 2) return Usage(applied ? "media tag ID TAG..." : "media untag ID TAG...");
        for (int i = 1; i < rest_count; i++) {
            if (!Media_SetTag(project, rest[0], rest[i], applied)) return FailEngine();
        }
        PrintMedia(Media_Find(project, rest[0]));
        return CLI_OK;
    }
    if (strcmp(sub, "info") == 0) {
        if (rest_count != 1) return Usage("media info ID");
        Media *media = Media_Find(project, rest[0]);
        if (media == NULL) { Error_Set("media '%s' not found", rest[0]); return FailEngine(); }
        printf("id=%s\nfile=%s\npath=%s\nmissing=%s\n", media->id, media->file, media->path, media->missing ? "yes" : "no");
        printf("video=%s\n", media->has_video ? "yes" : "no");
        if (media->has_video) printf("width=%d\nheight=%d\nfps=%s\nvideo_codec=%s\n", media->width, media->height, media->fps, media->video_codec);
        printf("duration_ms=%lld\naudio=%s\n", (long long)media->duration_ms, media->has_audio ? "yes" : "no");
        if (media->has_audio) printf("audio_codec=%s\nsample_rate=%d\nchannels=%d\n", media->audio_codec, media->sample_rate, media->channels);
        printf("tags=");
        for (int i = 0; i < media->tag_count; i++) printf("%s%s", i == 0 ? "" : ",", media->tags[i]);
        printf("\n");
        return CLI_OK;
    }
    if (strcmp(sub, "relink") == 0) {
        if (rest_count != 2) return Usage("media relink ID PATH");
        if (!Media_Relink(project, rest[0], rest[1])) return FailEngine();
        printf("relinked ");
        PrintMedia(Media_Find(project, rest[0]));
        return CLI_OK;
    }
    if (strcmp(sub, "replace") == 0) {
        Args replace = { rest_count, rest };
        bool force = TakeOption(&replace, "--force", false) != NULL;
        if (HasUnknownOption(&replace) || replace.count != 2) return Usage("media replace ID PATH [--force]");
        if (!Media_Replace(project, replace.items[0], replace.items[1], force)) return FailEngine();
        printf("replaced ");
        PrintMedia(Media_Find(project, replace.items[0]));
        return CLI_OK;
    }
    if (strcmp(sub, "rename") == 0) {
        if (rest_count != 2) return Usage("media rename ID NEW_ID");
        if (!Media_Rename(project, rest[0], rest[1])) return FailEngine();
        int players = Workspace_RenameSource(project, ESource_Media, rest[0], rest[1]);
        printf("renamed media %s to %s (%d player file(s) updated)\n", rest[0], rest[1], players);
        return CLI_OK;
    }
    if (strcmp(sub, "move") == 0) {
        if (rest_count != 2) return Usage("media move ID PATH");
        if (!Media_Move(project, rest[0], rest[1])) return FailEngine();
        printf("moved ");
        PrintMedia(Media_Find(project, rest[0]));
        return CLI_OK;
    }
    if (strcmp(sub, "moves") == 0) {
        // The moves log (moves.ini) and its state on this computer; see docs/project-format.md.
        const char *action = rest_count > 0 ? rest[0] : "list";
        Moves moves;
        if (strcmp(action, "done") == 0) {
            int number = 0;
            if (rest_count != 2 || !Util_ParseInt(rest[1], &number) || number <= 0) return Usage("media moves done N");
            if (!Moves_MarkDone(project, number)) return FailEngine();
            printf("move.%d marked done on this computer\n", number);
            return CLI_OK;
        }
        bool apply = strcmp(action, "apply") == 0;
        if ((!apply && strcmp(action, "list") != 0) || rest_count > 1) return Usage("media moves [list|apply|done N]");
        if (!(apply ? Moves_Apply(project, &moves) : Moves_Load(project, &moves))) return FailEngine();
        for (int i = 0; i < moves.count; i++) {
            const Move_Entry *entry = &moves.entries[i];
            printf("move.%-4d %-8s %-20s %s -> %s%s%s\n", entry->number, Moves_StateName(entry->state), entry->media_id,
                   entry->from, entry->to, entry->detail[0] ? "  # " : "", entry->detail);
        }
        printf("moves: %d entries, this computer is at move.%d; %d moved now, %d pending, %d conflicts, %d missing, %d failed\n",
               moves.count, moves.applied, moves.moved_now, moves.pending, moves.conflicts, moves.missing, moves.failed);
        if (apply) {
            char report[PATH_LEN];
            Moves_WriteReport(project, &moves, report, sizeof(report));
            printf("report: %s\n", report);
        }
        bool problems = moves.conflicts + moves.missing + moves.failed > 0 || (!apply && moves.pending > 0);
        Moves_Free(&moves);
        return problems ? CLI_INVALID : CLI_OK;
    }
    if (strcmp(sub, "scan") == 0) {
        if (rest_count > 1) return Usage("media scan [DIR]");
        Media_ScanResult result;
        if (!Media_Scan(project, rest_count == 1 ? rest[0] : NULL, &result)) return FailEngine();
        printf("scan: %d imported, %d already in the library, %d unreadable\n", result.imported, result.known, result.failed);
        return CLI_OK;
    }
    if (strcmp(sub, "find-missing") == 0) {
        if (rest_count != 0) return Usage("media find-missing");
        int still = 0;
        int found = Media_FindMissing(project, &still);
        printf("find-missing: %d relinked, %d still missing\n", found, still);
        return still > 0 ? CLI_INVALID : CLI_OK;
    }
    if (strcmp(sub, "refresh") == 0) {
        if (rest_count != 1) return Usage("media refresh ID");
        if (!Media_Refresh(project, rest[0])) return FailEngine();
        PrintMedia(Media_Find(project, rest[0]));
        return CLI_OK;
    }
    if (strcmp(sub, "remove") == 0) {
        if (rest_count != 1) return Usage("media remove ID");
        if (!Media_Remove(project, rest[0])) return FailEngine();
        printf("removed media '%s' (the media file was not touched)\n", rest[0]);
        return CLI_OK;
    }
    if (strcmp(sub, "thumb") == 0) {
        if (rest_count < 1 || rest_count > 3) return Usage("media thumb ID [TIME] [OUT.png]");
        Media *media = Media_Find(project, rest[0]);
        if (media == NULL) { Error_Set("media '%s' not found", rest[0]); return FailEngine(); }
        int64_t time_ms = 0;
        if (rest_count >= 2 && !ParseTime(rest[1], &time_ms)) return CLI_USAGE;
        char path[PATH_LEN];
        if (!Media_Thumbnail(project, media, time_ms, 320, path, sizeof(path))) return FailEngine();
        if (rest_count == 3) {
            if (!Util_CopyFile(path, rest[2])) return FailEngine();
            Util_CopyString(path, sizeof(path), rest[2]);
        }
        printf("%s\n", path);
        return CLI_OK;
    }
    fprintf(stderr, "video: unknown media command '%s'\n", sub);
    return CLI_USAGE;
}
// < MEDIA

// > TAGS
#define ALBUM_USAGE "album create ID [--name NAME] | list | show ID | add ID MEDIA... | remove ID POS | move ID FROM TO | rename ID NAME | position ID POS | delete ID"

static void PrintAlbum(Project *project, const Album *album)
{
    printf("album %s \"%s\": %d item(s)\n", album->id, album->name, album->item_count);
    for (int i = 0; i < album->item_count; i++) {
        const char *block_id = Album_ItemBlock(album->items[i]);
        Block *block = block_id != NULL ? Block_Find(project, block_id) : NULL;
        Media *media = Media_Find(project, block != NULL ? block->media_id : album->items[i]);
        char duration[32];
        FormatTime(duration, sizeof(duration), block != NULL ? Block_Duration(block) : media != NULL ? media->duration_ms : 0);
        const char *note = block_id != NULL && block == NULL ? "  UNKNOWN BLOCK" : media == NULL ? "  UNKNOWN MEDIA" : media->has_video ? "" : "  audio";
        printf("%4d  %-26s %s%s\n", i + 1, album->items[i], duration, note);
    }
}

static int CmdAlbum(Project *project, Args *args)
{
    if (args->count < 1) return Usage(ALBUM_USAGE);
    const char *sub = args->items[0];
    Args rest = { args->count - 1, args->items + 1 };
    if (strcmp(sub, "list") == 0) {
        for (int i = 0; i < project->album_count; i++) {
            printf("%-16s %3d item(s)  %s\n", project->albums[i].id, project->albums[i].item_count, project->albums[i].name);
        }
        return CLI_OK;
    }
    if (strcmp(sub, "create") == 0) {
        const char *name = TakeOption(&rest, "--name", true);
        if (HasUnknownOption(&rest) || rest.count != 1) return Usage(ALBUM_USAGE);
        if (!Album_Create(project, rest.items[0], name)) return FailEngine();
        printf("created album '%s'\n", rest.items[0]);
        return CLI_OK;
    }
    if (rest.count < 1) return Usage(ALBUM_USAGE);
    const char *id = rest.items[0];
    int a = 0, b = 0;
    bool ok = true;
    if (strcmp(sub, "show") == 0 && rest.count == 1) {
        ok = Album_Find(project, id) != NULL;
        if (!ok) Error_Set("album '%s' not found", id);
    } else if (strcmp(sub, "delete") == 0 && rest.count == 1) {
        if (!Album_Delete(project, id)) return FailEngine();
        printf("deleted album '%s' (its media stay in the library)\n", id);
        return CLI_OK;
    } else if (strcmp(sub, "add") == 0 && rest.count >= 2) {
        for (int i = 1; i < rest.count && ok; i++) ok = Album_Add(project, id, rest.items[i]);
    } else if (strcmp(sub, "remove") == 0 && rest.count == 2) {
        if (!ParsePosition(rest.items[1], &a)) return CLI_USAGE;
        ok = Album_RemoveItem(project, id, a);
    } else if (strcmp(sub, "move") == 0 && rest.count == 3) {
        if (!ParsePosition(rest.items[1], &a) || !ParsePosition(rest.items[2], &b)) return CLI_USAGE;
        ok = Album_MoveItem(project, id, a, b);
    } else if (strcmp(sub, "rename") == 0 && rest.count == 2) {
        ok = Album_Rename(project, id, rest.items[1]);
    } else if (strcmp(sub, "position") == 0 && rest.count == 2) {
        if (!ParsePosition(rest.items[1], &a)) return CLI_USAGE;
        ok = Album_MoveAlbum(project, id, a);
    } else {
        return Usage(ALBUM_USAGE);
    }
    if (!ok) return FailEngine();
    PrintAlbum(project, Album_Find(project, id));
    return CLI_OK;
}

static int CmdTag(Project *project, Args *args)
{
    if (args->count < 1) return Usage("tag list|create|rename|delete ...");
    const char *sub = args->items[0];
    Args rest = { args->count - 1, args->items + 1 };

    if (strcmp(sub, "list") == 0) {
        if (rest.count != 0) return Usage("tag list");
        for (int i = 0; i < project->tag_count; i++) {
            const Tag *tag = &project->tags[i];
            printf("%-16s uses=%-4d %s\n", tag->id, Tag_UseCount(project, tag->id), tag->name);
        }
        return CLI_OK;
    }
    if (strcmp(sub, "create") == 0) {
        const char *name = TakeOption(&rest, "--name", true);
        if (HasUnknownOption(&rest) || rest.count != 1) return Usage("tag create ID [--name NAME]");
        if (!Tag_Create(project, rest.items[0], name)) return FailEngine();
        printf("created tag '%s'\n", rest.items[0]);
        return CLI_OK;
    }
    if (strcmp(sub, "rename") == 0) {
        if (rest.count != 2) return Usage("tag rename ID NAME");
        if (!Tag_Rename(project, rest.items[0], rest.items[1])) return FailEngine();
        printf("renamed tag '%s'\n", rest.items[0]);
        return CLI_OK;
    }
    if (strcmp(sub, "delete") == 0) {
        bool force = TakeOption(&rest, "--force", false) != NULL;
        if (HasUnknownOption(&rest) || rest.count != 1) return Usage("tag delete ID [--force]");
        if (!Tag_Delete(project, rest.items[0], force)) return FailEngine();
        printf("deleted tag '%s'\n", rest.items[0]);
        return CLI_OK;
    }
    fprintf(stderr, "video: unknown tag command '%s'\n", sub);
    return CLI_USAGE;
}
// < TAGS

// > BLOCKS
static void PrintBlock(Project *project, const Block *block)
{
    char start[32], end[32], duration[32];
    FormatTime(start, sizeof(start), block->start_ms);
    FormatTime(end, sizeof(end), block->end_ms);
    FormatTime(duration, sizeof(duration), Block_Duration(block));
    int uses = Block_ReferenceCount(project, block->id);
    char tags[ID_LEN * BLOCK_MAX_TAGS] = "";
    Tag_JoinList((char (*)[ID_LEN])block->tags, block->tag_count, tags, sizeof(tags));
    printf("%-16s %-10s %s - %s (%s) uses=%d  %s%s%s\n", block->id, block->media_id, start, end, duration, uses, block->name,
           tags[0] ? "  #" : "", tags);
}

static int CmdBlock(Project *project, Args *args)
{
    if (args->count < 1) return Usage("block create|list|info|tag|untag|rename|duplicate|trim|split|delete ...");
    const char *sub = args->items[0];
    Args rest = { args->count - 1, args->items + 1 };

    if (strcmp(sub, "list") == 0) {
        const char *tag = TakeOption(&rest, "--tag", true);
        if (HasUnknownOption(&rest) || rest.count != 0) return Usage("block list [--tag TAG]");
        for (int i = 0; i < project->block_count; i++) {
            if (tag == NULL || Block_HasTag(&project->blocks[i], tag)) PrintBlock(project, &project->blocks[i]);
        }
        return CLI_OK;
    }
    if (strcmp(sub, "tag") == 0 || strcmp(sub, "untag") == 0) {
        bool applied = strcmp(sub, "tag") == 0;
        if (rest.count < 2) return Usage(applied ? "block tag ID TAG..." : "block untag ID TAG...");
        for (int i = 1; i < rest.count; i++) {
            if (!Block_SetTag(project, rest.items[0], rest.items[i], applied)) return FailEngine();
        }
        PrintBlock(project, Block_Find(project, rest.items[0]));
        return CLI_OK;
    }
    if (strcmp(sub, "info") == 0) {
        if (rest.count != 1) return Usage("block info ID");
        Block *block = Block_Find(project, rest.items[0]);
        if (block == NULL) { Error_Set("block '%s' not found", rest.items[0]); return FailEngine(); }
        char tags[ID_LEN * BLOCK_MAX_TAGS] = "";
        Tag_JoinList(block->tags, block->tag_count, tags, sizeof(tags));
        printf("id=%s\nname=%s\nmedia=%s\nstart_ms=%lld\nend_ms=%lld\nduration_ms=%lld\nuses=%d\ntags=%s\nfile=%s\n",
            block->id, block->name, block->media_id, (long long)block->start_ms, (long long)block->end_ms,
            (long long)Block_Duration(block), Block_ReferenceCount(project, block->id), tags, block->ini_path);
        return CLI_OK;
    }
    if (strcmp(sub, "from-range") == 0) {
        const char *name = TakeOption(&rest, "--name", true);
        if (HasUnknownOption(&rest)) return CLI_USAGE;
        if (rest.count != 4) return Usage("block from-range media|block|timeline ID A B [--name NAME]");
        ESource type;
        int64_t a = 0, b = 0;
        if (!Source_Parse(rest.items[0], &type)) return FailEngine();
        if (!ParseTime(rest.items[2], &a) || !ParseTime(rest.items[3], &b)) return CLI_USAGE;
        char ids[64][ID_LEN];
        int created = Source_CreateBlocks(project, type, rest.items[1], a, b, name, 1, ids, 64);
        if (created == 0) return FailEngine();
        for (int i = 0; i < created && i < 64; i++) {
            Block *block = Block_Find(project, ids[i]);
            if (block != NULL) PrintBlock(project, block);
        }
        return CLI_OK;
    }
    if (strcmp(sub, "create") == 0) {
        const char *name = TakeOption(&rest, "--name", true);
        if (HasUnknownOption(&rest)) return CLI_USAGE;
        if (rest.count != 4) return Usage("block create MEDIA ID START END [--name NAME]");
        int64_t start = 0, end = 0;
        if (!ParseTime(rest.items[2], &start) || !ParseTime(rest.items[3], &end)) return CLI_USAGE;
        if (!Block_Create(project, rest.items[0], rest.items[1], start, end, name)) return FailEngine();
        printf("created ");
        PrintBlock(project, Block_Find(project, rest.items[1]));
        return CLI_OK;
    }
    if (strcmp(sub, "replace") == 0) {
        if (rest.count != 2) return Usage("block replace ID NEW_ID");
        int changed = Timeline_ReplaceBlock(project, rest.items[0], rest.items[1]);
        if (changed < 0) return FailEngine();
        printf("replaced %s by %s in %d compositor entr%s\n", rest.items[0], rest.items[1], changed, changed == 1 ? "y" : "ies");
        return CLI_OK;
    }
    if (strcmp(sub, "rename") == 0) {
        if (rest.count != 2) return Usage("block rename ID NAME");
        if (!Block_Rename(project, rest.items[0], rest.items[1])) return FailEngine();
        PrintBlock(project, Block_Find(project, rest.items[0]));
        return CLI_OK;
    }
    if (strcmp(sub, "duplicate") == 0) {
        if (rest.count != 2) return Usage("block duplicate ID NEW_ID");
        if (!Block_Duplicate(project, rest.items[0], rest.items[1])) return FailEngine();
        printf("created ");
        PrintBlock(project, Block_Find(project, rest.items[1]));
        return CLI_OK;
    }
    if (strcmp(sub, "trim") == 0) {
        if (rest.count != 3) return Usage("block trim ID START END");
        int64_t start = 0, end = 0;
        if (!ParseTime(rest.items[1], &start) || !ParseTime(rest.items[2], &end)) return CLI_USAGE;
        if (!Block_Trim(project, rest.items[0], start, end)) return FailEngine();
        PrintBlock(project, Block_Find(project, rest.items[0]));
        return CLI_OK;
    }
    if (strcmp(sub, "split") == 0) {
        if (rest.count != 2 && rest.count != 4) return Usage("block split ID AT [FIRST_ID SECOND_ID]");
        int64_t at = 0;
        if (!ParseTime(rest.items[1], &at)) return CLI_USAGE;
        char first[ID_LEN], second[ID_LEN];
        const char *want_first  = rest.count == 4 ? rest.items[2] : NULL;
        const char *want_second = rest.count == 4 ? rest.items[3] : NULL;
        if (!Block_Split(project, rest.items[0], at, want_first, want_second, first, second)) return FailEngine();
        printf("created ");
        PrintBlock(project, Block_Find(project, first));
        printf("created ");
        PrintBlock(project, Block_Find(project, second));
        return CLI_OK;
    }
    if (strcmp(sub, "delete") == 0) {
        bool force = TakeOption(&rest, "--force", false) != NULL;
        if (HasUnknownOption(&rest)) return CLI_USAGE;
        if (rest.count != 1) return Usage("block delete ID [--force]");
        int uses = Block_ReferenceCount(project, rest.items[0]);
        if (!Block_Delete(project, rest.items[0], force)) return FailEngine();
        printf("deleted block '%s'", rest.items[0]);
        if (uses > 0) printf(" and %d timeline entr%s", uses, uses == 1 ? "y" : "ies");
        printf("\n");
        return CLI_OK;
    }
    fprintf(stderr, "video: unknown block command '%s'\n", sub);
    return CLI_USAGE;
}
// < BLOCKS

// > TIMELINES
static Timeline *FindTimelineOrFail(Project *project, const char *id)
{
    Timeline *timeline = Timeline_Find(project, id);
    if (timeline == NULL) fprintf(stderr, "video: timeline '%s' not found\n", id);
    return timeline;
}

static void InspectTimeline(Project *project, const Timeline *timeline)
{
    char total[32];
    FormatTime(total, sizeof(total), Timeline_Duration(project, timeline));
    printf("timeline %s \"%s\": %d entries, %s\n", timeline->id, timeline->name, timeline->entry_count, total);
    const Ffmpeg_ExportSettings *s = &timeline->export;
    printf("export   %dx%d @ %s fps, %s crf=%d preset=%s, %s %dk %dHz, max_inputs=%d memory_limit=%lld MB\n",
        s->width, s->height, s->fps, s->video_codec, s->crf, s->preset, s->audio_codec, s->audio_bitrate_k, s->sample_rate,
        s->max_inputs, (long long)Ffmpeg_MemoryLimitMb(s));
    int64_t at = 0;
    for (int i = 0; i < timeline->entry_count; i++) {
        Block *block = Block_Find(project, timeline->entries[i]);
        char start[32];
        FormatTime(start, sizeof(start), at);
        if (block == NULL) {
            printf("%4d  %s  %-16s MISSING BLOCK\n", i + 1, start, timeline->entries[i]);
            continue;
        }
        char duration[32], source[32];
        FormatTime(duration, sizeof(duration), Block_Duration(block));
        FormatTime(source, sizeof(source), block->start_ms);
        printf("%4d  %s  %-16s %-10s from %s  len %s  %s\n", i + 1, start, block->id, block->media_id, source, duration, block->name);
        at += Block_Duration(block);
    }
    if (timeline->track_count <= 1) return;
    printf("tracks (1 = top):\n");
    for (int t = 0; t < timeline->track_count; t++) {
        const Timeline_Track *track = &timeline->tracks[t];
        bool main = strcmp(track->id, TIMELINE_MAIN_TRACK) == 0;
        printf("track %d %-12s volume=%.2f%s  %s  %s\n", t + 1, track->id, (double)track->volume, track->muted ? " muted" : "",
               main ? "(sequence above)" : "", track->name);
        for (int c = 0; c < track->clip_count; c++) {
            const Timeline_Clip *clip = &track->clips[c];
            char start[32], end[32];
            FormatTime(start, sizeof(start), clip->start_ms);
            FormatTime(end, sizeof(end), Timeline_ClipEnd(project, clip));
            char envelope[96] = "";
            size_t used = 0;
            if (clip->fade_in_ms > 0)  used += (size_t)snprintf(envelope + used, sizeof(envelope) - used, "  fade in %lld ms", (long long)clip->fade_in_ms);
            if (clip->fade_out_ms > 0) used += (size_t)snprintf(envelope + used, sizeof(envelope) - used, "  fade out %lld ms", (long long)clip->fade_out_ms);
            if (clip->gain != 1.0f)    snprintf(envelope + used, sizeof(envelope) - used, "  gain %.2f", (double)clip->gain);
            printf("  clip %d  %s - %s  %s%s%s\n", c + 1, start, end, clip->block, Block_Find(project, clip->block) ? "" : "  MISSING BLOCK", envelope);
        }
    }
}

static bool SetTimelineValue(Timeline *timeline, const char *key, const char *value)
{
    Ffmpeg_ExportSettings *s = &timeline->export;
    int number = 0;
    bool is_number = Util_ParseInt(value, &number);
    if (strcmp(key, "name") == 0)          { Util_CopyString(timeline->name, sizeof(timeline->name), value); return true; }
    if (strcmp(key, "fps") == 0)           { Util_CopyString(s->fps, sizeof(s->fps), value); return true; }
    if (strcmp(key, "codec") == 0)         { Util_CopyString(s->video_codec, sizeof(s->video_codec), value); return true; }
    if (strcmp(key, "preset") == 0)        { Util_CopyString(s->preset, sizeof(s->preset), value); return true; }
    if (strcmp(key, "audio_codec") == 0)   { Util_CopyString(s->audio_codec, sizeof(s->audio_codec), value); return true; }
    if (!is_number) {
        Error_Set("unknown key '%s' or value '%s' is not a number", key, value);
        return false;
    }
    if (strcmp(key, "width") == 0)         { s->width = number; return true; }
    if (strcmp(key, "height") == 0)        { s->height = number; return true; }
    if (strcmp(key, "crf") == 0)           { s->crf = number; return true; }
    if (strcmp(key, "audio_bitrate") == 0) { s->audio_bitrate_k = number; return true; }
    if (strcmp(key, "sample_rate") == 0)   { s->sample_rate = number; return true; }
    if (strcmp(key, "max_inputs") == 0)    { s->max_inputs = number; return true; }
    if (strcmp(key, "memory_limit_mb") == 0) { s->memory_limit_mb = number; return true; }
    Error_Set("unknown timeline key '%s'", key);
    return false;
}

#define TRACK_USAGE "timeline track ID add [TRACK] [--name NAME] | remove TRACK [--force] | move TRACK POS | set TRACK name|volume|muted VALUE"
#define CLIP_USAGE  "timeline clip ID add TRACK BLOCK START | move TRACK N START [TO_TRACK] | remove TRACK N |\n" \
                    "       set TRACK N fade_in|fade_out|gain VALUE | trim TRACK N SRC_START SRC_END | split TRACK N OFFSET"

static int CmdTrack(Project *project, Timeline *timeline, char **params, int count)
{
    if (count < 1) return Usage(TRACK_USAGE);
    Args rest = { count - 1, params + 1 };
    const char *action = params[0];
    bool ok = false;
    if (strcmp(action, "add") == 0) {
        const char *name = TakeOption(&rest, "--name", true);
        if (HasUnknownOption(&rest) || rest.count > 1) return Usage(TRACK_USAGE);
        ok = Timeline_AddTrack(project, timeline, rest.count == 1 ? rest.items[0] : NULL, name);
    } else if (strcmp(action, "remove") == 0) {
        bool force = TakeOption(&rest, "--force", false) != NULL;
        if (HasUnknownOption(&rest) || rest.count != 1) return Usage(TRACK_USAGE);
        ok = Timeline_RemoveTrack(project, timeline, rest.items[0], force);
    } else if (strcmp(action, "move") == 0) {
        int position = 0;
        if (rest.count != 2) return Usage(TRACK_USAGE);
        if (!ParsePosition(rest.items[1], &position)) return CLI_USAGE;
        ok = Timeline_MoveTrack(project, timeline, rest.items[0], position);
    } else if (strcmp(action, "set") == 0) {
        if (rest.count != 3) return Usage(TRACK_USAGE);
        int index = Timeline_FindTrack(timeline, rest.items[0]);
        if (index < 0) { Error_Set("timeline '%s' has no track '%s'", timeline->id, rest.items[0]); return FailEngine(); }
        Timeline_Track track = timeline->tracks[index];
        const char *key = rest.items[1], *value = rest.items[2];
        if (strcmp(key, "name") == 0)         Util_CopyString(track.name, sizeof(track.name), value);
        else if (strcmp(key, "volume") == 0)  track.volume = (float)atof(value);
        else if (strcmp(key, "muted") == 0)   track.muted = strcmp(value, "true") == 0 || strcmp(value, "1") == 0 || strcmp(value, "yes") == 0;
        else return Usage(TRACK_USAGE);
        ok = Timeline_SetTrack(project, timeline, track.id, track.name, track.volume, track.muted);
    } else {
        return Usage(TRACK_USAGE);
    }
    if (!ok) return FailEngine();
    InspectTimeline(project, timeline);
    return CLI_OK;
}

static int CmdClip(Project *project, Timeline *timeline, char **params, int count)
{
    if (count < 1) return Usage(CLIP_USAGE);
    const char *action = params[0];
    int64_t start = 0;
    int index = 0;
    bool ok = false;
    if (strcmp(action, "add") == 0) {
        if (count != 4) return Usage(CLIP_USAGE);
        if (!ParseTime(params[3], &start)) return CLI_USAGE;
        ok = Timeline_AddClip(project, timeline, params[1], params[2], start) >= 0;
    } else if (strcmp(action, "move") == 0) {
        if (count != 4 && count != 5) return Usage(CLIP_USAGE);
        if (!ParsePosition(params[2], &index) || !ParseTime(params[3], &start)) return CLI_USAGE;
        if (count == 5) ok = Timeline_MoveClipToTrack(project, timeline, params[1], index, params[4], start) >= 0;
        else            ok = Timeline_MoveClip(project, timeline, params[1], index, start);
    } else if (strcmp(action, "remove") == 0) {
        if (count != 3) return Usage(CLIP_USAGE);
        if (!ParsePosition(params[2], &index)) return CLI_USAGE;
        ok = Timeline_RemoveClip(project, timeline, params[1], index);
    } else if (strcmp(action, "set") == 0) {
        if (count != 5) return Usage(CLIP_USAGE);
        if (!ParsePosition(params[2], &index)) return CLI_USAGE;
        int track = Timeline_FindTrack(timeline, params[1]);
        if (track < 0) { Error_Set("timeline '%s' has no track '%s'", timeline->id, params[1]); return FailEngine(); }
        if (index >= timeline->tracks[track].clip_count) return Usage(CLIP_USAGE);
        Timeline_Clip clip = timeline->tracks[track].clips[index];
        const char *key = params[3], *value = params[4];
        if (strcmp(key, "gain") == 0) {
            char *end = NULL;
            double gain = strtod(value, &end);
            if (end == value || *end != '\0') { fprintf(stderr, "video: invalid gain '%s'\n", value); return CLI_USAGE; }
            clip.gain = (float)gain;
        } else if (strcmp(key, "fade_in") == 0) {
            if (!ParseTime(value, &clip.fade_in_ms)) return CLI_USAGE;
        } else if (strcmp(key, "fade_out") == 0) {
            if (!ParseTime(value, &clip.fade_out_ms)) return CLI_USAGE;
        } else {
            return Usage(CLIP_USAGE);
        }
        ok = Timeline_SetClipEnvelope(project, timeline, params[1], index, clip.fade_in_ms, clip.fade_out_ms, clip.gain);
    } else if (strcmp(action, "trim") == 0) {
        int64_t end = 0;
        if (count != 5) return Usage(CLIP_USAGE);
        if (!ParsePosition(params[2], &index) || !ParseTime(params[3], &start) || !ParseTime(params[4], &end)) return CLI_USAGE;
        ok = Timeline_TrimClip(project, timeline, params[1], index, start, end);
    } else if (strcmp(action, "split") == 0) {
        if (count != 4) return Usage(CLIP_USAGE);
        if (!ParsePosition(params[2], &index) || !ParseTime(params[3], &start)) return CLI_USAGE;
        ok = Timeline_SplitClip(project, timeline, params[1], index, start);
    } else {
        return Usage(CLIP_USAGE);
    }
    if (!ok) return FailEngine();
    InspectTimeline(project, timeline);
    return CLI_OK;
}

static int CmdTimeline(Project *project, Args *args)
{
    if (args->count < 1) return Usage("timeline create|list|inspect|append|insert|remove|move|duplicate|split|trim|resolve|set|delete ...");
    const char *sub = args->items[0];
    Args rest = { args->count - 1, args->items + 1 };

    if (strcmp(sub, "list") == 0) {
        for (int i = 0; i < project->timeline_count; i++) {
            Timeline *timeline = &project->timelines[i];
            char total[32];
            FormatTime(total, sizeof(total), Timeline_Duration(project, timeline));
            printf("%-16s %3d entries  %s  %s\n", timeline->id, timeline->entry_count, total, timeline->name);
        }
        return CLI_OK;
    }
    if (strcmp(sub, "create") == 0) {
        const char *name = TakeOption(&rest, "--name", true);
        if (HasUnknownOption(&rest)) return CLI_USAGE;
        if (rest.count != 1) return Usage("timeline create ID [--name NAME]");
        if (!Timeline_Create(project, rest.items[0], name)) return FailEngine();
        printf("created timeline '%s'\n", rest.items[0]);
        return CLI_OK;
    }
    if (rest.count < 1) return Usage("timeline COMMAND ID ...");
    Timeline *timeline = FindTimelineOrFail(project, rest.items[0]);
    if (timeline == NULL) return CLI_FAILED;
    char **params = rest.items + 1;
    int param_count = rest.count - 1;

    if (strcmp(sub, "inspect") == 0) {
        InspectTimeline(project, timeline);
        return CLI_OK;
    }
    if (strcmp(sub, "track") == 0) return CmdTrack(project, timeline, params, param_count);
    if (strcmp(sub, "clip") == 0)  return CmdClip(project, timeline, params, param_count);
    if (strcmp(sub, "delete") == 0) {
        if (!Timeline_Delete(project, rest.items[0])) return FailEngine();
        printf("deleted timeline '%s' (its blocks remain)\n", rest.items[0]);
        return CLI_OK;
    }
    if (strcmp(sub, "append") == 0) {
        if (param_count < 1) return Usage("timeline append ID BLOCK...");
        for (int i = 0; i < param_count; i++) {
            if (!Timeline_Append(project, timeline, params[i])) return FailEngine();
        }
        InspectTimeline(project, timeline);
        return CLI_OK;
    }
    if (strcmp(sub, "insert") == 0) {
        int index = 0;
        if (param_count != 2) return Usage("timeline insert ID POS BLOCK");
        if (!ParsePosition(params[0], &index)) return CLI_USAGE;
        if (!Timeline_Insert(project, timeline, index, params[1])) return FailEngine();
        InspectTimeline(project, timeline);
        return CLI_OK;
    }
    if (strcmp(sub, "remove") == 0 || strcmp(sub, "duplicate") == 0) {
        int index = 0;
        if (param_count != 1) return Usage("timeline remove|duplicate ID POS");
        if (!ParsePosition(params[0], &index)) return CLI_USAGE;
        bool ok = strcmp(sub, "remove") == 0 ? Timeline_Remove(project, timeline, index)
                                             : Timeline_DuplicateEntry(project, timeline, index);
        if (!ok) return FailEngine();
        InspectTimeline(project, timeline);
        return CLI_OK;
    }
    if (strcmp(sub, "move") == 0) {
        int from = 0, to = 0;
        if (param_count != 2) return Usage("timeline move ID FROM TO");
        if (!ParsePosition(params[0], &from) || !ParsePosition(params[1], &to)) return CLI_USAGE;
        if (!Timeline_Move(project, timeline, from, to)) return FailEngine();
        InspectTimeline(project, timeline);
        return CLI_OK;
    }
    if (strcmp(sub, "split") == 0) {
        int index = 0;
        int64_t offset = 0;
        if (param_count != 2) return Usage("timeline split ID POS OFFSET");
        if (!ParsePosition(params[0], &index) || !ParseTime(params[1], &offset)) return CLI_USAGE;
        if (!Timeline_SplitEntry(project, timeline, index, offset)) return FailEngine();
        InspectTimeline(project, timeline);
        return CLI_OK;
    }
    if (strcmp(sub, "trim") == 0) {
        int index = 0;
        int64_t start = 0, end = 0;
        if (param_count != 3) return Usage("timeline trim ID POS START END");
        if (!ParsePosition(params[0], &index) || !ParseTime(params[1], &start) || !ParseTime(params[2], &end)) return CLI_USAGE;
        if (!Timeline_TrimEntry(project, timeline, index, start, end)) return FailEngine();
        InspectTimeline(project, timeline);
        return CLI_OK;
    }
    if (strcmp(sub, "resolve") == 0) {
        int64_t time_ms = 0;
        if (param_count != 1) return Usage("timeline resolve ID TIME");
        if (!ParseTime(params[0], &time_ms)) return CLI_USAGE;
        Timeline_Position position;
        if (!Timeline_Resolve(project, timeline, time_ms, &position)) {
            Error_Set("time %lld ms is outside timeline '%s' (0..%lld ms)", (long long)time_ms, timeline->id,
                (long long)Timeline_Duration(project, timeline));
            return FailEngine();
        }
        Block *block = position.block;
        Media *media = position.media;
        printf("position=%d\nblock=%s\nmedia=%s\nfile=%s\nsource_ms=%lld\noffset_ms=%lld\nentry_start_ms=%lld\n",
            position.entry + 1, block->id, block->media_id, media != NULL ? media->path : "(unknown media)",
            (long long)position.source_ms, (long long)position.offset_ms, (long long)position.entry_start_ms);
        return CLI_OK;
    }
    if (strcmp(sub, "set") == 0) {
        if (param_count != 2) return Usage("timeline set ID KEY VALUE");
        Timeline updated = *timeline;
        if (!SetTimelineValue(&updated, params[0], params[1])) return FailEngine();
        if (strcmp(params[0], "name") != 0 && !Ffmpeg_ValidateExportSettings(&updated.export)) return FailEngine();
        *timeline = updated;
        if (!Timeline_Save(project, timeline)) return FailEngine();
        InspectTimeline(project, timeline);
        return CLI_OK;
    }
    fprintf(stderr, "video: unknown timeline command '%s'\n", sub);
    return CLI_USAGE;
}
// < TIMELINES

// > EXPORT
static Ffmpeg_Export *ACTIVE_EXPORT = NULL;

static void OnInterrupt(int signal_number)
{
    (void)signal_number;
    if (ACTIVE_EXPORT != NULL) ACTIVE_EXPORT->cancel = true;
}

static void PrintProgress(const Ffmpeg_Export *job, void *user)
{
    (void)user;
    double ratio = job->total_ms > 0 ? (double)job->done_ms / (double)job->total_ms : 0.0;
    if (ratio > 1.0) ratio = 1.0;
    char done[32], total[32];
    FormatTime(done, sizeof(done), job->done_ms);
    FormatTime(total, sizeof(total), job->total_ms);
    char step[32] = "";
    if (job->step_count > 1) snprintf(step, sizeof(step), "  part %d/%d", job->step, job->step_count);
    fprintf(stderr, "\rexporting %3d%%  %s / %s%s  ", (int)(ratio * 100.0), done, total, step);
    fflush(stderr);
}

static int CmdExport(Project *project, Args *args)
{
    const char *width   = TakeOption(args, "--width", true);
    const char *height  = TakeOption(args, "--height", true);
    const char *fps     = TakeOption(args, "--fps", true);
    const char *crf     = TakeOption(args, "--crf", true);
    const char *preset  = TakeOption(args, "--preset", true);
    const char *inputs  = TakeOption(args, "--max-inputs", true);
    const char *memory  = TakeOption(args, "--memory-limit", true);
    bool dry_run        = TakeOption(args, "--dry-run", false) != NULL;
    if (HasUnknownOption(args)) return CLI_USAGE;
    if (args->count < 1 || args->count > 2) return Usage("export TIMELINE [OUTPUT] [--width W] [--height H] [--fps F] [--crf N] [--preset P] [--max-inputs N] [--memory-limit MB] [--dry-run]");

    Timeline *timeline = FindTimelineOrFail(project, args->items[0]);
    if (timeline == NULL) return CLI_FAILED;

    Ffmpeg_Export job = { 0 };
    job.settings = timeline->export;
    if (width  != NULL && !Util_ParseInt(width,  &job.settings.width))  return Fail(CLI_USAGE, "invalid --width");
    if (height != NULL && !Util_ParseInt(height, &job.settings.height)) return Fail(CLI_USAGE, "invalid --height");
    if (crf    != NULL && !Util_ParseInt(crf,    &job.settings.crf))    return Fail(CLI_USAGE, "invalid --crf");
    if (inputs != NULL && !Util_ParseInt(inputs, &job.settings.max_inputs)) return Fail(CLI_USAGE, "invalid --max-inputs");
    if (memory != NULL && !Util_ParseInt(memory, &job.settings.memory_limit_mb)) return Fail(CLI_USAGE, "invalid --memory-limit");
    if (fps    != NULL) Util_CopyString(job.settings.fps, sizeof(job.settings.fps), fps);
    if (preset != NULL) Util_CopyString(job.settings.preset, sizeof(job.settings.preset), preset);
    if (!Ffmpeg_ValidateExportSettings(&job.settings)) return FailEngine();

    if (!Timeline_PrepareExport(project, timeline, &job)) { Ffmpeg_FreeExport(&job); return FailEngine(); }
    if (job.segment_count == 0 && job.layer_count == 0) {
        Ffmpeg_FreeExport(&job);
        return Fail(CLI_FAILED, "timeline is empty");
    }

    if (args->count == 2) {
        if (!Util_AbsolutePath(job.output_path, sizeof(job.output_path), args->items[1])) return FailEngine();
    } else {
        Timeline_DefaultExportPath(project, timeline, job.output_path, sizeof(job.output_path));
    }
    char output_dir[PATH_LEN], cache_dir[PATH_LEN];
    Util_DirName(output_dir, sizeof(output_dir), job.output_path);
    Project_Path(project, "cache", cache_dir, sizeof(cache_dir));
    if (!Util_MakeDirs(output_dir) || !Util_MakeDirs(cache_dir)) return FailEngine();
    Project_Path(project, "cache/export.log", job.log_path, sizeof(job.log_path));

    if (dry_run) {
        int steps = Ffmpeg_ExportStepCount(&job);
        for (int step = 0; step < steps; step++) {
            char **argv = NULL;
            int argc = Ffmpeg_BuildExportStepArgs(&job, step, &argv);
            if (steps > 1) printf("%s# step %d of %d\n", step > 0 ? "\n" : "", step + 1, steps);
            for (int i = 0; i < argc; i++) printf("%s\n", argv[i]);
            Ffmpeg_FreeArgs(argv, argc);
        }
        Ffmpeg_FreeExport(&job);
        return CLI_OK;
    }

    ACTIVE_EXPORT = &job;
    signal(SIGINT, OnInterrupt);
    signal(SIGTERM, OnInterrupt);
    bool ok = Ffmpeg_RunExport(&job, PrintProgress, NULL);
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    ACTIVE_EXPORT = NULL;
    fprintf(stderr, "\n");

    if (!ok) {
        fprintf(stderr, "video: %s\n", job.error);
        Ffmpeg_FreeExport(&job);
        return CLI_EXPORT_FAILED;
    }

    // Verify the result with ffprobe before claiming success.
    Ffmpeg_ProbeInfo info;
    bool sound_only = Ffmpeg_IsAudioOutput(job.output_path);
    if (!Ffmpeg_Probe(job.output_path, &info) || (sound_only ? !info.has_audio : !info.has_video)) {
        fprintf(stderr, "video: export produced an unreadable file: %s\n", job.output_path);
        Ffmpeg_FreeExport(&job);
        return CLI_EXPORT_FAILED;
    }
    char duration[32];
    FormatTime(duration, sizeof(duration), info.duration_ms);
    if (sound_only) {
        printf("exported %s (sound only, %s, %s %d Hz; %d ffmpeg run(s), peak %lld MB)\n", job.output_path, duration,
            info.audio_codec, info.sample_rate, job.step_count, (long long)job.peak_memory_mb);
    } else {
        printf("exported %s (%dx%d, %s, %s; %d ffmpeg run(s), peak %lld MB)\n", job.output_path, info.width, info.height, duration,
            info.has_audio ? "with audio" : "no audio", job.step_count, (long long)job.peak_memory_mb);
    }
    Ffmpeg_FreeExport(&job);
    return CLI_OK;
}
// < EXPORT

// > FRAME
static int CmdFrame(Project *project, Args *args)
{
    if (args->count != 3) return Usage("frame media|block|timeline ID TIME");
    ESource type;
    int64_t time_ms = 0;
    if (!Source_Parse(args->items[0], &type)) return FailEngine();
    if (!ParseTime(args->items[2], &time_ms)) return CLI_USAGE;
    Frame_Info info;
    if (!Frame_Describe(project, type, args->items[1], time_ms, NULL, &info)) return FailEngine();
    // Build the exact index for the media under that time, then describe again with it.
    Media *media = Media_Find(project, info.media_id);
    Frame_Index index = { 0 };
    bool indexed = media != NULL && !media->missing && Frame_BuildIndex(media->path, &index);
    Frame_Describe(project, type, args->items[1], time_ms, indexed ? &index : NULL, &info);
    char *text = Frame_FormatInfo(&info);
    fputs(text, stdout);
    free(text);
    Frame_FreeIndex(&index);
    return CLI_OK;
}
// < FRAME

// > WORKSPACE
static void PrintIssues(const Project_Issues *issues)
{
    for (int i = 0; i < issues->count; i++) printf("error: %s\n", issues->items[i]);
}

static void PrintWorkspace(const Workspace *ws)
{
    printf("name=%s\ndesktop_mode=%s\nrestore_playback=%s\npreset=%s\n", ws->name, ws->desktop_mode ? "true" : "false",
        ws->restore_playback ? "true" : "false", ws->preset);
    for (int i = 0; i < ws->monitor_count; i++) {
        const Layout_Monitor *m = &ws->monitors[i];
        printf("monitor %-10s %-12s %s layout=%s at %.0f,%.0f %.0fx%.0f\n", m->id, m->name, m->enabled ? "enabled " : "disabled",
            m->layout, m->desktop.x, m->desktop.y, m->desktop.width, m->desktop.height);
    }
    for (int i = 0; i < ws->window_count; i++) {
        const Ws_Window *w = &ws->windows[i];
        printf("window  %-12s %-9s monitor=%s %s%s", w->id, Ws_TypeName(w->type), w->monitor[0] ? w->monitor : "-",
            w->docked ? "slot=" : "floating", w->docked ? w->slot : "");
        if (w->type == EWs_Player) {
            const Ws_Player *p = &w->player;
            printf(" source=%s:%s at=%lld %s speed=%.2f volume=%.2f%s", Source_Name(p->source_type), p->source,
                (long long)p->position_ms, p->edit_mode ? "edit" : "compact", p->speed, p->volume, p->muted ? " muted" : "");
            if (p->a_ms >= 0 || p->b_ms >= 0) printf(" ab=%lld..%lld", (long long)p->a_ms, (long long)p->b_ms);
            if (p->repeat) printf(" repeat");
            if (p->view.crop_enabled) printf(" crop=%.2f,%.2f,%.2f,%.2f", p->view.crop.x, p->view.crop.y, p->view.crop.width, p->view.crop.height);
            if (p->view.zoom != 1.0f) printf(" zoom=%.2f", p->view.zoom);
        }
        if (w->type == EWs_Timeline) {
            printf(" timeline=%s zoom=%.1fpx/s scroll=%lld playhead=%lld", w->timeline.timeline[0] ? w->timeline.timeline : "(default)",
                w->timeline.px_per_second, (long long)w->timeline.scroll_ms, (long long)w->timeline.playhead_ms);
        }
        printf("\n");
    }
}

static bool ParseBoolArg(const char *text, bool *out)
{
    if (strcmp(text, "true") == 0 || strcmp(text, "1") == 0)  { *out = true;  return true; }
    if (strcmp(text, "false") == 0 || strcmp(text, "0") == 0) { *out = false; return true; }
    Error_Set("expected true or false, got '%s'", text);
    return false;
}

static int CmdWorkspaceAddPlayer(Project *project, Workspace *ws, Args *rest)
{
    const char *id      = TakeOption(rest, "--id", true);
    const char *at      = TakeOption(rest, "--at", true);
    const char *mode    = TakeOption(rest, "--mode", true);
    const char *monitor = TakeOption(rest, "--monitor", true);
    const char *slot    = TakeOption(rest, "--slot", true);
    const char *volume  = TakeOption(rest, "--volume", true);
    const char *mark_a  = TakeOption(rest, "--a", true);
    const char *mark_b  = TakeOption(rest, "--b", true);
    bool repeat_on      = TakeOption(rest, "--repeat", false) != NULL;     // The default; still accepted
    bool repeat_off     = TakeOption(rest, "--no-repeat", false) != NULL;
    bool sound          = TakeOption(rest, "--sound", false) != NULL;
    if (HasUnknownOption(rest)) return CLI_USAGE;
    if (rest->count != 2 || (mark_a == NULL) != (mark_b == NULL) || (repeat_on && repeat_off)) {
        return Usage("workspace add-player media|block|timeline ID [--id ID] [--at TIME] [--mode compact|edit] [--monitor ID] [--slot SLOT] [--volume V] [--sound] [--a TIME --b TIME] [--no-repeat]");
    }
    ESource type;
    if (!Source_Parse(rest->items[0], &type)) return FailEngine();
    Source_Info info;
    if (!Source_Build(project, type, rest->items[1], &info)) return FailEngine();
    int64_t duration = info.duration_ms;
    Source_Free(&info);

    if (id != NULL && !Util_IsValidId(id)) { Error_Set("invalid window id '%s'", id); return FailEngine(); }
    Ws_Window *window = Workspace_Add(ws, EWs_Player, id);
    if (window == NULL) return FailEngine();
    window->player.source_type = type;
    Util_CopyString(window->player.source, sizeof(window->player.source), rest->items[1]);
    if (at != NULL && !ParseTime(at, &window->player.position_ms)) return CLI_USAGE;
    if (mode != NULL) window->player.edit_mode = strcmp(mode, "edit") == 0;
    if (volume != NULL) window->player.volume = (float)atof(volume);
    if (mark_a != NULL) {
        if (!ParseTime(mark_a, &window->player.a_ms) || !ParseTime(mark_b, &window->player.b_ms)) return CLI_USAGE;
        if (window->player.a_ms < 0 || window->player.b_ms <= window->player.a_ms || window->player.b_ms > duration) {
            Error_Set("invalid A/B range: A must be before B, inside 0..%lld ms", (long long)duration);
            return FailEngine();
        }
    }
    // New players start muted and repeating (Ws_DefaultWindow).
    if (repeat_off) window->player.repeat = false;
    if (sound)      window->player.muted  = false;
    if (monitor != NULL) Util_CopyString(window->monitor, sizeof(window->monitor), monitor);
    if (slot != NULL) {
        Util_CopyString(window->slot, sizeof(window->slot), slot);
        window->docked = true;
    }
    window->order = -1;     // In front of the existing windows
    printf("added %s\n", window->id);
    return CLI_OK;
}

static int CmdWorkspaceMonitor(Workspace *ws, Args *rest)
{
    if (rest->count != 3) return Usage("workspace monitor ID KEY VALUE");
    Layout_Monitor *monitor = Workspace_FindMonitor(ws, rest->items[0]);
    if (monitor == NULL) {
        if (!Util_IsValidId(rest->items[0]) || ws->monitor_count >= LAYOUT_MAX_MONITORS) { Error_Set("invalid monitor id '%s'", rest->items[0]); return FailEngine(); }
        monitor = &ws->monitors[ws->monitor_count++];
        *monitor = (Layout_Monitor){ .enabled = true, .index = -1 };
        Util_CopyString(monitor->id, sizeof(monitor->id), rest->items[0]);
        Util_CopyString(monitor->layout, sizeof(monitor->layout), "free");
    }
    const char *key = rest->items[1], *value = rest->items[2];
    if (strcmp(key, "layout") == 0) {
        if (Workspace_FindLayout(ws, value) == NULL) { Error_Set("unknown layout '%s' (see 'workspace layouts')", value); return FailEngine(); }
        Util_CopyString(monitor->layout, sizeof(monitor->layout), value);
    }
    else if (strcmp(key, "name") == 0)    Util_CopyString(monitor->name, sizeof(monitor->name), value);
    else if (strcmp(key, "enabled") == 0) { if (!ParseBoolArg(value, &monitor->enabled)) return FailEngine(); }
    else if (strcmp(key, "x") == 0)       monitor->desktop.x = (float)atof(value);
    else if (strcmp(key, "y") == 0)       monitor->desktop.y = (float)atof(value);
    else if (strcmp(key, "width") == 0)   monitor->desktop.width = (float)atof(value);
    else if (strcmp(key, "height") == 0)  monitor->desktop.height = (float)atof(value);
    else return Usage("workspace monitor ID name|layout|enabled|x|y|width|height VALUE");
    return CLI_OK;
}

static int CmdWorkspace(Project *project, Args *args)
{
    if (args->count < 1) return Usage("workspace show|validate|layouts|add-player|remove|set|monitor|preset ...");
    const char *sub = args->items[0];
    Args rest = { args->count - 1, args->items + 1 };
    const char *preset = TakeOption(&rest, "--preset", true);

    if (strcmp(sub, "preset") == 0) {
        if (rest.count < 1) return Usage(PRESET_USAGE);
        if (strcmp(rest.items[0], "list") == 0) {
            char **names = NULL;
            int count = Workspace_ListPresets(project, &names);
            for (int i = 0; i < count; i++) printf("%s\n", names[i]);
            Util_FreeList(names, count);
            return CLI_OK;
        }
        if (strcmp(rest.items[0], "delete") == 0 && rest.count == 2) {
            if (!Workspace_DeletePreset(project, rest.items[1])) return FailEngine();
            printf("deleted preset %s\n", rest.items[1]);
            return CLI_OK;
        }
        if (strcmp(rest.items[0], "rename") == 0 && rest.count == 3) {
            if (!Workspace_RenamePreset(project, rest.items[1], rest.items[2])) return FailEngine();
            printf("renamed preset %s to %s\n", rest.items[1], rest.items[2]);
            return CLI_OK;
        }
        // save without a name takes the next free default name (preset01, preset02, ...)
        char name[ID_LEN];
        if (rest.count == 1 && strcmp(rest.items[0], "save") == 0) Workspace_NextPresetName(project, name, sizeof(name));
        else if (rest.count == 2) Util_CopyString(name, sizeof(name), rest.items[1]);
        else return Usage(PRESET_USAGE);
        char dir[PATH_LEN], layouts[PATH_LEN];
        Workspace_Dir(project, dir, sizeof(dir));
        Workspace_LayoutsDir(project, layouts, sizeof(layouts));
        Workspace ws;
        bool ok = false;
        if (strcmp(rest.items[0], "save") == 0) {
            // The saved preset becomes the active workspace's current preset.
            ok = Workspace_Load(&ws, dir, layouts);
            if (ok) Util_CopyString(ws.preset, sizeof(ws.preset), name);
            ok = ok && Workspace_SavePreset(project, &ws, name) && Workspace_Save(&ws, dir);
            if (ok) printf("saved preset %s\n", name);
        } else if (strcmp(rest.items[0], "load") == 0) {
            ok = Workspace_LoadPreset(project, name, &ws);
            if (ok) Util_CopyString(ws.preset, sizeof(ws.preset), name);
            ok = ok && Workspace_Save(&ws, dir);
            if (ok) printf("loaded preset %s into the active workspace\n", name);
        } else {
            return Usage(PRESET_USAGE);
        }
        Workspace_Free(&ws);
        return ok ? CLI_OK : FailEngine();
    }

    char dir[PATH_LEN], layouts[PATH_LEN];
    Workspace_LayoutsDir(project, layouts, sizeof(layouts));
    if (preset != NULL) { if (!Workspace_PresetDir(project, preset, dir, sizeof(dir))) return FailEngine(); }
    else Workspace_Dir(project, dir, sizeof(dir));
    Workspace ws;
    Workspace_Load(&ws, dir, layouts);

    int code = CLI_OK;
    bool save = false;
    if (strcmp(sub, "show") == 0) {
        PrintWorkspace(&ws);
    } else if (strcmp(sub, "validate") == 0) {
        Project_Issues issues;
        int count = Workspace_Validate(project, &ws, &issues);
        PrintIssues(&issues);
        Project_FreeIssues(&issues);
        if (count > 0) { printf("%d problem(s) found\n", count); code = CLI_INVALID; }
        else printf("ok: %d window(s), %d monitor(s)\n", ws.window_count, ws.monitor_count);
    } else if (strcmp(sub, "layouts") == 0) {
        for (int i = 0; i < ws.layout_count; i++) {
            const Layout *layout = &ws.layouts[i];
            printf("%-14s %-24s %d slot(s)%s:", layout->id, layout->name, layout->slot_count, layout->builtin ? "" : " (custom)");
            for (int j = 0; j < layout->slot_count; j++) printf(" %s", layout->slots[j].id);
            printf("\n");
        }
    } else if (strcmp(sub, "add-player") == 0) {
        code = CmdWorkspaceAddPlayer(project, &ws, &rest);
        save = code == CLI_OK;
    } else if (strcmp(sub, "remove") == 0) {
        if (rest.count != 1) code = Usage("workspace remove WINDOW_ID");
        else if (!Workspace_Remove(&ws, rest.items[0])) code = FailEngine();
        else save = true;
    } else if (strcmp(sub, "set") == 0) {
        if (rest.count != 2) code = Usage("workspace set name|desktop_mode|restore_playback VALUE");
        else if (strcmp(rest.items[0], "name") == 0) { Util_CopyString(ws.name, sizeof(ws.name), rest.items[1]); save = true; }
        else if (strcmp(rest.items[0], "desktop_mode") == 0)     { save = ParseBoolArg(rest.items[1], &ws.desktop_mode); if (!save) code = FailEngine(); }
        else if (strcmp(rest.items[0], "restore_playback") == 0) { save = ParseBoolArg(rest.items[1], &ws.restore_playback); if (!save) code = FailEngine(); }
        else code = Usage("workspace set name|desktop_mode|restore_playback VALUE");
    } else if (strcmp(sub, "monitor") == 0) {
        code = CmdWorkspaceMonitor(&ws, &rest);
        save = code == CLI_OK;
    } else {
        code = Usage("workspace show|validate|layouts|add-player|remove|set|monitor|preset ...");
    }
    if (save && !Workspace_Save(&ws, dir)) code = FailEngine();
    Workspace_Free(&ws);
    return code;
}
// < WORKSPACE

// > ENTRY
int Cli_Run(int argc, char **argv)
{
    Args args = { argc - 1, argv + 1 };
    const char *project_dir = getenv("VIDEO_PROJECT");
    if (project_dir != NULL && project_dir[0] == '\0') project_dir = NULL;

    while (args.count > 0 && (strcmp(args.items[0], "-C") == 0 || strcmp(args.items[0], "--project") == 0)) {
        if (args.count < 2) return Usage("-C PROJECT_DIR COMMAND ...");
        project_dir = args.items[1];
        args.count -= 2;
        args.items += 2;
    }
    if (args.count == 0) {
        Cli_PrintUsage();
        return CLI_USAGE;
    }

    const char *command = args.items[0];
    Args rest = { args.count - 1, args.items + 1 };
    if (strcmp(command, "help") == 0 || strcmp(command, "--help") == 0 || strcmp(command, "-h") == 0) {
        Cli_PrintUsage();
        return CLI_OK;
    }

    // project create does not need an existing project
    bool is_project = strcmp(command, "project") == 0;
    if (is_project && rest.count >= 1 && strcmp(rest.items[0], "create") == 0) {
        Args create = { rest.count - 1, rest.items + 1 };
        const char *name = TakeOption(&create, "--name", true);
        if (HasUnknownOption(&create)) return CLI_USAGE;
        if (create.count != 1) return Usage("project create DIR [--name NAME]");
        if (!Project_Create(create.items[0], name)) return FailEngine();
        printf("created project %s\n", create.items[0]);
        return CLI_OK;
    }

    bool known = is_project || strcmp(command, "import") == 0 || strcmp(command, "media") == 0 ||
                 strcmp(command, "tag") == 0 || strcmp(command, "block") == 0 || strcmp(command, "timeline") == 0 || strcmp(command, "export") == 0 ||
                 strcmp(command, "album") == 0 ||
                 strcmp(command, "frame") == 0 || strcmp(command, "workspace") == 0;
    if (!known) {
        fprintf(stderr, "video: unknown command '%s' (try 'video help')\n", command);
        return CLI_USAGE;
    }

    Project project;
    int code = OpenProject(&project, project_dir);
    if (code != CLI_OK) return code;

    if (is_project && rest.count == 3 && strcmp(rest.items[0], "passkey") == 0) {
        if (!Project_SetPasskey(project.root, rest.items[1], rest.items[2])) code = FailEngine();
        else printf("passkey changed\n");
    }
    else if (is_project) {
        if (rest.count != 1) code = Usage("project create|info|validate|passkey");
        else if (strcmp(rest.items[0], "info") == 0)     code = ProjectInfo(&project);
        else if (strcmp(rest.items[0], "validate") == 0) code = ProjectValidate(&project);
        else code = Usage("project create|info|validate|passkey");
    }
    else if (strcmp(command, "import") == 0)    code = CmdImport(&project, &rest);
    else if (strcmp(command, "media") == 0)     code = CmdMedia(&project, &rest);
    else if (strcmp(command, "tag") == 0)       code = CmdTag(&project, &rest);
    else if (strcmp(command, "album") == 0)     code = CmdAlbum(&project, &rest);
    else if (strcmp(command, "block") == 0)     code = CmdBlock(&project, &rest);
    else if (strcmp(command, "timeline") == 0)  code = CmdTimeline(&project, &rest);
    else if (strcmp(command, "export") == 0)    code = CmdExport(&project, &rest);
    else if (strcmp(command, "frame") == 0)     code = CmdFrame(&project, &rest);
    else if (strcmp(command, "workspace") == 0) code = CmdWorkspace(&project, &rest);

    Project_Free(&project);
    return code;
}
// < ENTRY
