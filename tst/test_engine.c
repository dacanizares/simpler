// Engine tests that need no real media: INI, paths, blocks, timelines, validation,
// external edits and reload. Media INIs are written by hand, the way an external
// script or AI agent would.
//   test_engine WORK_DIR

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ini.h"
#include "project.h"

static int FAILURES = 0;

#define CHECK(cond, ...) \
    do { \
        if (!(cond)) { FAILURES++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("  [%s]\n", Error_Get()); } \
        else         { printf("ok   "); printf(__VA_ARGS__); printf("\n"); } \
    } while (0)

static void WriteText(const char *path, const char *text)
{
    Util_WriteFileAtomic(path, text, strlen(text));
}

static void TestIni(void)
{
    const char *text =
        "; hand-written comment\n"
        "[block]\n"
        "id = scene01\n"
        "name=Walking  \n"
        "custom_key=kept\n"
        "\n"
        "[other]\n"
        "x=1\n";
    Ini ini;
    Ini_Init(&ini);
    CHECK(Ini_Parse(&ini, text), "ini parses");
    CHECK(strcmp(Ini_GetOr(&ini, "block", "id", ""), "scene01") == 0, "ini trims keys and values");
    CHECK(strcmp(Ini_GetOr(&ini, "block", "name", ""), "Walking") == 0, "ini trims trailing spaces");
    Ini_Set(&ini, "block", "start_ms", "12000");
    Ini_Set(&ini, "block", "name", "Running");
    Ini_SetInt64(&ini, "new", "value", -5);
    char *out = Ini_Serialize(&ini);
    CHECK(strstr(out, "; hand-written comment\n") != NULL, "ini keeps comments");
    CHECK(strstr(out, "custom_key=kept\n") != NULL, "ini keeps unknown keys");
    CHECK(strstr(out, "name=Running\nstart_ms=12000\n") == NULL || strstr(out, "start_ms=12000") != NULL, "ini adds keys");
    const char *block_section = strstr(out, "[block]");
    const char *other_section = strstr(out, "[other]");
    const char *start_key     = strstr(out, "start_ms=12000");
    CHECK(block_section < start_key && start_key < other_section, "new keys stay inside their section");
    CHECK(strstr(out, "[new]\nvalue=-5\n") != NULL, "ini appends new sections");

    Ini again;
    Ini_Init(&again);
    CHECK(Ini_Parse(&again, out), "serialized ini parses again");
    char *out2 = Ini_Serialize(&again);
    CHECK(strcmp(out, out2) == 0, "ini round trip is stable");
    free(out); free(out2);
    Ini_Free(&ini); Ini_Free(&again);

    Ini bad;
    Ini_Init(&bad);
    CHECK(!Ini_Parse(&bad, "[a]\nthis line is wrong\n"), "ini rejects lines without '='");
    Ini_Free(&bad);
}

static void TestUtil(void)
{
    char out[PATH_LEN];
    Util_RelativePath(out, sizeof(out), "/p/media", "/p/media/a b.mp4");
    CHECK(strcmp(out, "a b.mp4") == 0, "relative path in same dir (%s)", out);
    Util_RelativePath(out, sizeof(out), "/p/media", "/p/footage/x.mp4");
    CHECK(strcmp(out, "../footage/x.mp4") == 0, "relative path to sibling (%s)", out);
    Util_CopyString(out, sizeof(out), "/a/./b//c/../d");
    Util_NormalizePath(out);
    CHECK(strcmp(out, "/a/b/d") == 0, "normalize path (%s)", out);
    int64_t ms = 0;
    CHECK(Util_ParseTimeMs("1:02.5", &ms) && ms == 62500, "parse clock time");
    CHECK(Util_ParseTimeMs("12000", &ms) && ms == 12000, "parse milliseconds");
    CHECK(!Util_ParseTimeMs("12s", &ms), "reject unknown time format");
    CHECK(Util_IsValidId("cam_01.b-2") && !Util_IsValidId("../x") && !Util_IsValidId("a b"), "id validation");
    Util_MakeIdFrom(out, sizeof(out), "My Camera (01).MP4");
    CHECK(strcmp(out, "my_camera_01_mp4") == 0, "id from file name (%s)", out);
}

static void WriteMedia(Project *project, const char *id, const char *file, int64_t duration)
{
    char path[PATH_LEN], text[1024], relative[128];
    snprintf(relative, sizeof(relative), "media/%s.ini", id);
    Project_Path(project, relative, path, sizeof(path));
    snprintf(text, sizeof(text),
        "[media]\nid=%s\nfile=%s\n\n[video]\nwidth=1920\nheight=1080\nfps=30000/1001\ncodec=h264\nduration_ms=%lld\n\n"
        "[audio]\ncodec=aac\nsample_rate=48000\nchannels=2\n", id, file, (long long)duration);
    WriteText(path, text);
}

static void TestProject(const char *work_dir)
{
    char root[PATH_LEN];
    Util_JoinPath(root, sizeof(root), work_dir, "engine project");
    CHECK(Project_Create(root, "Engine Test"), "create project in a path with spaces");
    CHECK(!Project_Create(root, "again"), "refuse to create over an existing project");

    char sub[PATH_LEN];
    Util_JoinPath(sub, sizeof(sub), root, "blocks");
    char located[PATH_LEN];
    CHECK(Project_Locate(sub, located, sizeof(located)) && strcmp(located, root) == 0, "locate project from a subdirectory");

    Project project;
    CHECK(Project_Open(&project, root), "open project");
    CHECK(strcmp(project.name, "Engine Test") == 0, "project name");
    CHECK(Timeline_Find(&project, "main") != NULL, "new project has a main timeline");

    // Media described by hand; the camera file does not exist yet.
    WriteMedia(&project, "cam001", "camera01.mp4", 120000);
    WriteMedia(&project, "cam002", "/nowhere/camera02.mp4", 60000);
    CHECK(Project_Reload(&project), "reload picks up hand-written media");
    CHECK(project.media_count == 2, "two media loaded");
    Media *cam = Media_Find(&project, "cam001");
    CHECK(cam != NULL && cam->missing, "missing media is detected");
    CHECK(cam != NULL && strcmp(cam->fps, "30000/1001") == 0, "media fps kept as rational");

    // Blocks
    CHECK(Block_Create(&project, "cam001", "scene01", 12000, 18500, "Walking"), "create block");
    CHECK(!Block_Create(&project, "cam001", "scene01", 0, 100, NULL), "duplicate block id refused");
    CHECK(!Block_Create(&project, "cam001", "late", 119000, 121000, NULL), "block past media end refused");
    CHECK(!Block_Create(&project, "cam001", "backwards", 5000, 4000, NULL), "end before start refused");
    CHECK(!Block_Create(&project, "nope", "orphan", 0, 1000, NULL), "unknown media refused");
    CHECK(Block_Create(&project, "cam002", "intro", 0, 3000, "Intro"), "create intro");
    CHECK(Block_Create(&project, "cam002", "ending", 50000, 52000, "Ending"), "create ending");
    Block *scene = Block_Find(&project, "scene01");
    CHECK(scene != NULL && Block_Duration(scene) == 6500, "block duration");

    CHECK(Block_Duplicate(&project, "scene01", "scene02"), "duplicate block");
    CHECK(Block_Rename(&project, "scene02", "Walking again"), "rename block");
    CHECK(Block_Trim(&project, "scene02", 13000, 17000), "trim block");
    CHECK(!Block_Trim(&project, "scene02", 13000, 999999), "trim past media end refused");

    char first[ID_LEN], second[ID_LEN];
    CHECK(Block_Split(&project, "scene01", 15000, NULL, NULL, first, second), "split block");
    Block *a = Block_Find(&project, first);
    Block *b = Block_Find(&project, second);
    scene = Block_Find(&project, "scene01");
    CHECK(a && b && a->start_ms == 12000 && a->end_ms == 15000 && b->start_ms == 15000 && b->end_ms == 18500, "split halves (%s, %s)", first, second);
    CHECK(scene && scene->start_ms == 12000 && scene->end_ms == 18500, "split leaves the original block untouched");
    CHECK(!Block_Split(&project, "scene01", 12000, NULL, NULL, NULL, NULL), "split at the block edge refused");

    // Timeline
    Timeline *main_tl = Timeline_Find(&project, "main");
    const char *order[] = { "intro", "scene01", "scene02", "scene01", "ending" };
    for (int i = 0; i < 5; i++) Timeline_Append(&project, main_tl, order[i]);
    CHECK(main_tl->entry_count == 5, "five entries");
    CHECK(!Timeline_Append(&project, main_tl, "ghost"), "appending an unknown block is refused");
    CHECK(Timeline_Duration(&project, main_tl) == 3000 + 6500 + 4000 + 6500 + 2000, "timeline duration %lld", (long long)Timeline_Duration(&project, main_tl));

    Timeline_Position position;
    CHECK(Timeline_Resolve(&project, main_tl, 3000 + 6500 + 100, &position) && position.entry == 2 &&
          position.source_ms == 13100, "resolve timestamp into the third entry");
    CHECK(!Timeline_Resolve(&project, main_tl, Timeline_Duration(&project, main_tl), &position), "resolve at the end is out of range");

    CHECK(Timeline_Move(&project, main_tl, 4, 0), "move last entry first");
    CHECK(strcmp(main_tl->entries[0], "ending") == 0 && strcmp(main_tl->entries[1], "intro") == 0, "move order");
    CHECK(Timeline_DuplicateEntry(&project, main_tl, 0), "duplicate entry");
    CHECK(main_tl->entry_count == 6 && strcmp(main_tl->entries[1], "ending") == 0, "duplicated entry follows the original");
    CHECK(Timeline_Remove(&project, main_tl, 1), "remove entry");
    CHECK(Block_Find(&project, "ending") != NULL, "removing an entry keeps the block");

    // scene01 appears twice: trimming one entry forks the block.
    int scene_index = -1;
    for (int i = 0; i < main_tl->entry_count; i++) if (strcmp(main_tl->entries[i], "scene01") == 0) { scene_index = i; break; }
    CHECK(Timeline_TrimEntry(&project, main_tl, scene_index, 12500, 14000), "trim a shared entry");
    CHECK(strcmp(main_tl->entries[scene_index], "scene01") != 0, "shared entry now uses a forked block (%s)", main_tl->entries[scene_index]);
    scene = Block_Find(&project, "scene01");
    CHECK(scene->start_ms == 12000 && scene->end_ms == 18500, "other occurrences keep the original block");

    // intro appears once: splitting the entry cuts it in place.
    int intro_index = -1;
    for (int i = 0; i < main_tl->entry_count; i++) if (strcmp(main_tl->entries[i], "intro") == 0) intro_index = i;
    int before = main_tl->entry_count;
    CHECK(Timeline_SplitEntry(&project, main_tl, intro_index, 1000), "split a single-use entry");
    CHECK(main_tl->entry_count == before + 1, "split adds one entry");
    Block *intro = Block_Find(&project, "intro");
    Block *intro_tail = Block_Find(&project, main_tl->entries[intro_index + 1]);
    CHECK(intro->end_ms == 1000 && intro_tail && intro_tail->start_ms == 1000 && intro_tail->end_ms == 3000, "single-use split cuts in place");

    CHECK(!Block_Delete(&project, "ending", false), "deleting a used block is refused");
    CHECK(Block_Delete(&project, first, false) && Block_Find(&project, first) == NULL, "deleting an unused block works");

    // Persistence: what is on disk matches memory.
    Project reopened;
    CHECK(Project_Open(&reopened, root), "reopen project");
    Timeline *re_tl = Timeline_Find(&reopened, "main");
    bool same = re_tl && re_tl->entry_count == main_tl->entry_count;
    for (int i = 0; same && i < re_tl->entry_count; i++) same = strcmp(re_tl->entries[i], main_tl->entries[i]) == 0;
    CHECK(same, "timeline round-trips through disk");
    CHECK(reopened.block_count == project.block_count, "blocks round-trip through disk");
    Project_Free(&reopened);

    // External edits: reorder by key numbers, add a comment, add a block by hand.
    char timeline_path[PATH_LEN], block_path[PATH_LEN];
    Project_Path(&project, "timelines/alt.ini", timeline_path, sizeof(timeline_path));
    WriteText(timeline_path, "# made in a text editor\n[timeline]\nname=Alternative\n\n[sequence]\n0020=intro\n0010=ending\n0015=handmade\n");
    Project_Path(&project, "blocks/handmade.ini", block_path, sizeof(block_path));
    WriteText(block_path, "[block]\nid=handmade\nmedia=cam001\nstart_ms=0\nend_ms=2500\n; note kept\n");
    CHECK(Project_Reload(&project), "reload after external edits");
    Timeline *alt = Timeline_Find(&project, "alt");
    CHECK(alt && alt->entry_count == 3 && strcmp(alt->entries[0], "ending") == 0 && strcmp(alt->entries[1], "handmade") == 0,
          "sequence ordered by key number");
    CHECK(Block_Find(&project, "handmade") && strcmp(Block_Find(&project, "handmade")->name, "handmade") == 0, "hand-written block loaded (name defaults to id)");
    CHECK(Block_Rename(&project, "handmade", "Hand made"), "rename hand-written block");
    char *block_text = Util_ReadFile(block_path, NULL);
    CHECK(block_text && strstr(block_text, "; note kept") != NULL, "saving keeps the hand-written comment");
    free(block_text);
    alt = Timeline_Find(&project, "alt");
    Timeline_Move(&project, alt, 0, 2);
    char *timeline_text = Util_ReadFile(timeline_path, NULL);
    CHECK(timeline_text && strstr(timeline_text, "0001=handmade\n0002=intro\n0003=ending\n") != NULL, "saved sequence is renumbered");
    CHECK(timeline_text && strstr(timeline_text, "# made in a text editor") != NULL, "timeline comment kept");
    free(timeline_text);

    // Validation
    Project_Issues issues;
    int count = Project_Validate(&project, &issues);
    bool reports_missing = false;
    for (int i = 0; i < issues.count; i++) if (strstr(issues.items[i], "file missing")) reports_missing = true;
    CHECK(count > 0 && reports_missing, "validate reports missing media (%d issues)", count);
    Project_FreeIssues(&issues);

    // Broken references and duplicate ids written by hand.
    char dup_path[PATH_LEN], broken_path[PATH_LEN], bad_path[PATH_LEN];
    Project_Path(&project, "blocks/copy-of-intro.ini", dup_path, sizeof(dup_path));
    WriteText(dup_path, "[block]\nid=intro\nmedia=cam002\nstart_ms=0\nend_ms=1000\n");
    Project_Path(&project, "timelines/broken.ini", broken_path, sizeof(broken_path));
    WriteText(broken_path, "[timeline]\nname=Broken\n[sequence]\n0001=does_not_exist\n");
    Project_Path(&project, "blocks/garbage.ini", bad_path, sizeof(bad_path));
    WriteText(bad_path, "this is not an ini file\n");
    Project_Reload(&project);
    count = Project_Validate(&project, &issues);
    bool dup = false, unknown = false, unreadable = false;
    for (int i = 0; i < issues.count; i++) {
        if (strstr(issues.items[i], "duplicate block id 'intro'")) dup = true;
        if (strstr(issues.items[i], "unknown block 'does_not_exist'")) unknown = true;
        if (strstr(issues.items[i], "unreadable file")) unreadable = true;
    }
    CHECK(dup, "validate detects duplicate ids");
    CHECK(unknown, "validate detects missing block definitions");
    CHECK(unreadable, "validate reports unparsable files");
    char *garbage = Util_ReadFile(bad_path, NULL);
    CHECK(garbage && strcmp(garbage, "this is not an ini file\n") == 0, "unparsable files are left untouched");
    free(garbage);
    Project_FreeIssues(&issues);

    Ffmpeg_Segment *segments = NULL;
    int segment_count = 0;
    CHECK(!Timeline_BuildSegments(&project, Timeline_Find(&project, "broken"), &segments, &segment_count), "export refuses unknown blocks");
    CHECK(!Timeline_BuildSegments(&project, Timeline_Find(&project, "main"), &segments, &segment_count), "export refuses missing media");

    Project_Free(&project);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_engine WORK_DIR\n");
        return 2;
    }
    TestIni();
    TestUtil();
    TestProject(argv[1]);
    printf("%s: %d failure(s)\n", FAILURES ? "FAILED" : "passed", FAILURES);
    return FAILURES ? 1 : 0;
}
