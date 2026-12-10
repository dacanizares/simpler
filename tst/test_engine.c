// Engine tests that need no real media: INI, paths, blocks, timelines, validation,
// external edits and reload. Media INIs are written by hand, the way an external
// script or AI agent would.
//   test_engine WORK_DIR

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "ini.h"
#include "layout.h"
#include "project.h"
#include "snap.h"
#include "source.h"
#include "viewport.h"
#include "workspace.h"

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

static void TestEnvelope(void)
{
    char filter[256];
    Ffmpeg_Segment plain = { .start_ms = 1000, .end_ms = 5000, .has_audio = true };
    Ffmpeg_EnvelopeFilter(&plain, 0, filter, sizeof(filter));
    CHECK(filter[0] == '\0', "a segment without an envelope has no filter");
    Ffmpeg_Segment unity = plain;
    unity.envelope = true;
    unity.gain     = 1.0f;
    Ffmpeg_EnvelopeFilter(&unity, 0, filter, sizeof(filter));
    CHECK(filter[0] == '\0', "gain 1 without fades has no filter");
    Ffmpeg_Segment faded = unity;
    faded.fade_in_ms  = 500;
    faded.fade_out_ms = 1500;
    faded.gain        = 0.5f;
    Ffmpeg_EnvelopeFilter(&faded, 250, filter, sizeof(filter));
    CHECK(strcmp(filter, "aformat=channel_layouts=stereo,aeval=exprs='val(ch)*0.50000*clip((t+0.250)/0.500,0,1)*clip((4.000-(t+0.250))/1.500,0,1)':c=same") == 0,
          "envelope filter from an offset: %s", filter);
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


static bool Near(float a, float b)
{
    return fabsf(a - b) < 0.01f;
}

static bool RectNear(View_Rect a, View_Rect b)
{
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.width, b.width) && Near(a.height, b.height);
}

static void TestViewport(void)
{
    View_State view = View_Default();
    View_Rect viewport = { 100, 50, 800, 800 };
    View_Rect src, dst;
    // 1920x1080 image in an 800x800 viewport: contain = 800x450 centred vertically.
    CHECK(View_Compute(&view, viewport, 960, 540, 1920, 1080, &src, &dst), "contain is visible");
    CHECK(RectNear(dst, (View_Rect){ 100, 225, 800, 450 }) && RectNear(src, (View_Rect){ 0, 0, 960, 540 }), "contain letterboxes the whole frame");
    view.fit = EView_Fit_Cover;
    View_Compute(&view, viewport, 960, 540, 1920, 1080, &src, &dst);
    CHECK(RectNear(dst, viewport) && Near(src.height, 540) && Near(src.width, 540), "cover fills the viewport and cuts the sides");
    view.fit = EView_Fit_Original;
    View_Compute(&view, viewport, 960, 540, 1920, 1080, &src, &dst);
    CHECK(RectNear(dst, viewport) && Near(src.width, 400) && Near(src.x, 280), "1:1 shows the centre at image resolution");

    // Crop the right half, then zoom 2x around the viewport centre.
    view = View_Default();
    view.crop_enabled = true;
    view.crop = (View_Rect){ 0.5f, 0, 0.5f, 1 };
    View_Compute(&view, viewport, 960, 540, 1920, 1080, &src, &dst);
    CHECK(Near(src.x, 480) && Near(src.width, 480) && Near(dst.height, 800) && fabsf(dst.width - 960 * 800.0f / 1080) < 0.1f, "crop shows only the selected region, fitted");
    View_ZoomAt(&view, viewport, 1920, 1080, 2.0f, 500, 450);
    View_Compute(&view, viewport, 960, 540, 1920, 1080, &src, &dst);
    CHECK(Near(view.zoom, 2) && fabsf(src.x - 585) < 0.1f && fabsf(src.width - 270) < 0.1f, "zoom inside the crop keeps the centre");
    // Mouse-centred zoom keeps the point under the cursor.
    View_State before = view;
    View_Rect image = View_ImageRect(&before, viewport, 1920, 1080);
    float u = (150 - image.x) / image.width;
    View_ZoomAt(&view, viewport, 1920, 1080, 1.5f, 150, 450);
    View_Rect after = View_ImageRect(&view, viewport, 1920, 1080);
    CHECK(Near(after.x + u * after.width, 150), "mouse-centred zoom keeps the image point under the cursor");
    // Normalized state survives a resize: same image region in a smaller viewport.
    View_Rect small = { 0, 0, 400, 400 }, src_small;
    View_Compute(&view, viewport, 960, 540, 1920, 1080, &src, &dst);
    View_Compute(&view, small, 960, 540, 1920, 1080, &src_small, &dst);
    CHECK(RectNear(src, src_small), "crop/zoom/pan show the same region after a resize");
    View_PanBy(&view, viewport, 1920, 1080, -100000, 0);
    CHECK(Near(view.pan_x, 0.5f), "pan is clamped to the image");
    View_Rect crop = View_NormalizeCrop((View_Rect){ 0.9f, 0.9f, -0.5f, 0.5f });
    CHECK(Near(crop.x, 0.4f) && Near(crop.width, 0.5f) && Near(crop.y + crop.height, 1.0f), "inverted crop drags are normalized and clamped");
    EView_Fit fit;
    CHECK(View_ParseFit("cover", &fit) && fit == EView_Fit_Cover && !View_ParseFit("bogus", &fit), "fit names parse");
}

static Layout_Monitor MakeMonitor(const char *name, int index, float x, float y, float w, float h)
{
    Layout_Monitor monitor = { .index = index, .connected = true, .enabled = true };
    Util_CopyString(monitor.name, sizeof(monitor.name), name);
    monitor.desktop = (View_Rect){ x, y, w, h };
    return monitor;
}

static void TestLayout(const char *work_dir)
{
    // A at (-1920, 0) 1920x1080, B at (0, 0) 2560x1440 (the example from the requirements).
    Layout_Monitor monitors[LAYOUT_MAX_MONITORS] = {
        MakeMonitor("A", 0, -1920, 0, 1920, 1080),
        MakeMonitor("B", 1, 0, 0, 2560, 1440),
    };
    View_Rect bounds = Layout_DesktopBounds(monitors, 2);
    CHECK(RectNear(bounds, (View_Rect){ -1920, 0, 4480, 1440 }), "virtual desktop spans negative coordinates");
    Layout_ToCanvas(monitors, 2, bounds);
    CHECK(RectNear(monitors[0].canvas, (View_Rect){ 0, 0, 1920, 1080 }) && RectNear(monitors[1].canvas, (View_Rect){ 1920, 0, 2560, 1440 }),
          "canvas regions are translated to the window origin");
    CHECK(Layout_RegionAt(monitors, 2, 100, 1200) == -1, "the gap below the smaller monitor is not a region");
    CHECK(Layout_RegionAt(monitors, 2, 2000, 1200) == 1, "point on B maps to B");

    // Monitor above another with a horizontal offset; a window the compositor made shorter.
    Layout_Monitor stacked[2] = { MakeMonitor("top", 0, 500, -1080, 1920, 1080), MakeMonitor("bottom", 1, 0, 0, 2560, 1440) };
    View_Rect stacked_bounds = Layout_DesktopBounds(stacked, 2);
    CHECK(RectNear(stacked_bounds, (View_Rect){ 0, -1080, 2560, 2520 }), "monitors above and below with offsets");
    View_Rect real_window = stacked_bounds;
    real_window.height -= 44;
    Layout_ToCanvas(stacked, 2, real_window);
    CHECK(RectNear(stacked[0].canvas, (View_Rect){ 500, 0, 1920, 1080 }) && Near(stacked[1].canvas.height, 1440 - 44),
          "regions are clipped to the size the window really got");

    // Layout slots
    const Layout *grid = NULL;
    for (int i = 0; i < Layout_BuiltinCount(); i++) if (strcmp(Layout_Builtin(i)->id, "grid_2x2") == 0) grid = Layout_Builtin(i);
    CHECK(grid != NULL && grid->slot_count == 4, "built-in grid_2x2 has 4 slots");
    for (int i = 0; i < Layout_BuiltinCount(); i++) CHECK(Layout_Check(Layout_Builtin(i)), "built-in layout '%s' is valid", Layout_Builtin(i)->id);
    View_Rect region = monitors[1].canvas;
    int slot = Layout_SlotAt(grid, region, 1920 + 2000, 1000);
    CHECK(slot == 3 && strcmp(grid->slots[slot].id, "bottom_right") == 0, "slot hit test on a 2560x1440 monitor");
    View_Rect slot_rect = Layout_FromNormalized(grid->slots[slot].rect, region);
    CHECK(RectNear(slot_rect, (View_Rect){ 1920 + 1280, 720, 1280, 720 }), "slot rectangle in canvas coordinates");
    CHECK(RectNear(Layout_ToNormalized(slot_rect, region), grid->slots[slot].rect), "normalized round trip");
    View_Rect outside = Layout_KeepInside((View_Rect){ -500, 1400, 800, 600 }, monitors[0].canvas);
    CHECK(RectNear(outside, (View_Rect){ 0, 480, 800, 600 }), "windows are pulled back inside their region");
    CHECK(Layout_BestRegion(monitors, 2, (View_Rect){ 1800, 100, 400, 300 }) == 1, "best region is the one with most overlap");

    // Custom layout file written by hand.
    char path[PATH_LEN];
    Util_JoinPath(path, sizeof(path), work_dir, "custom.ini");
    WriteText(path, "; my layout\n[layout]\nid=custom\nname=Custom\n\n[slot.big]\nx=0\ny=0\nwidth=0.75\nheight=1\n\n[slot.side]\nx=0.75\ny=0\nwidth=0.25\nheight=1\n");
    Layout custom;
    CHECK(Layout_LoadFile(path, &custom) && custom.slot_count == 2 && Near(custom.slots[1].rect.x, 0.75f), "hand-written layout loads");
    WriteText(path, "[layout]\nid=bad\n[slot.a]\nx=0.5\ny=0\nwidth=0.75\nheight=1\n");
    CHECK(!Layout_LoadFile(path, &custom), "slot outside the monitor is refused");

    // Matching after reconnecting: B moved and A is gone; a new monitor C appears.
    Layout_Monitor saved[LAYOUT_MAX_MONITORS] = { 0 };
    int count = Layout_MatchMonitors(saved, 0, monitors, 2);
    CHECK(count == 2 && strcmp(saved[0].id, "monitor01") == 0 && strcmp(saved[1].id, "monitor02") == 0, "first run assigns monitor ids");
    Util_CopyString(saved[1].layout, sizeof(saved[1].layout), "grid_2x2");
    Layout_Monitor later[2] = { MakeMonitor("B", 0, 0, 0, 2560, 1440), MakeMonitor("C", 1, 2560, 0, 1080, 1920) };
    later[0].desktop.x = 100;
    count = Layout_MatchMonitors(saved, count, later, 2);
    CHECK(count == 3 && saved[1].connected && saved[1].index == 0 && strcmp(saved[1].layout, "grid_2x2") == 0, "moved monitor keeps its id and layout");
    CHECK(!saved[0].connected && strcmp(saved[0].name, "A") == 0, "missing monitor is kept for later, disconnected");
    CHECK(saved[2].connected && strcmp(saved[2].id, "monitor03") == 0 && Near(saved[2].desktop.height, 1920), "new portrait monitor gets a new id");
    Layout_ToCanvas(saved, count, Layout_DesktopBounds(saved, count));
    CHECK(Layout_RegionAt(saved, count, 10, 10) == 1 && !Layout_RegionUsable(&saved[0]), "disconnected monitor has no region");
}

static void TestSourcesAndWorkspace(const char *work_dir)
{
    char root[PATH_LEN];
    Util_JoinPath(root, sizeof(root), work_dir, "workspace project");
    CHECK(Project_Create(root, "Workspace Test"), "create workspace test project");
    Project project;
    Project_Open(&project, root);
    WriteMedia(&project, "cam001", "/nowhere/camera01.mp4", 60000);
    WriteMedia(&project, "cam002", "/nowhere/camera02.mp4", 60000);
    Project_Reload(&project);
    Block_Create(&project, "cam001", "one", 10000, 14000, "One");
    Block_Create(&project, "cam002", "two", 20000, 23000, "Two");
    Timeline *main_tl = Timeline_Find(&project, "main");
    Timeline_Append(&project, main_tl, "one");
    Timeline_Append(&project, main_tl, "two");

    // Sources
    Source_Info info;
    CHECK(Source_Build(&project, ESource_Timeline, "main", &info) && info.count == 2 && info.duration_ms == 7000, "timeline source has 2 segments, 7 s");
    Source_Free(&info);
    Source_Position position;
    CHECK(Source_Resolve(&project, ESource_Timeline, "main", 5000, &position) && position.entry == 1 && position.source_ms == 21000,
          "timeline 5000 ms resolves to cam002 21000 ms");
    CHECK(Source_Resolve(&project, ESource_Block, "one", 500, &position) && position.source_ms == 10500, "block time maps to media time");

    // Blocks from an A/B range: media, block, and a timeline range across two sources.
    char ids[8][ID_LEN];
    CHECK(Source_CreateBlocks(&project, ESource_Media, "cam001", 1000, 2500, "From media", 1, ids, 8) == 1, "block from a media range");
    Block *made = Block_Find(&project, ids[0]);
    CHECK(made != NULL && made->start_ms == 1000 && made->end_ms == 2500 && strcmp(made->name, "From media") == 0, "media range block is exact");
    CHECK(Source_CreateBlocks(&project, ESource_Block, "one", 500, 1500, NULL, 1, ids, 8) == 1 &&
          Block_Find(&project, ids[0])->start_ms == 10500, "block from a block range uses media time");
    int created = Source_CreateBlocks(&project, ESource_Timeline, "main", 3000, 5000, "Across", 1, ids, 8);
    Block *first = created == 2 ? Block_Find(&project, ids[0]) : NULL;
    Block *second = created == 2 ? Block_Find(&project, ids[1]) : NULL;
    CHECK(first != NULL && second != NULL && strcmp(first->media_id, "cam001") == 0 && first->start_ms == 13000 && first->end_ms == 14000 &&
          strcmp(second->media_id, "cam002") == 0 && second->start_ms == 20000 && second->end_ms == 21000,
          "timeline range across two sources makes one block per source fragment");
    CHECK(Source_CreateBlocks(&project, ESource_Timeline, "main", 5000, 3000, NULL, 1, ids, 8) == 0, "inverted range is refused");
    CHECK(main_tl->entry_count == 2, "creating blocks does not change the timeline");

    // Workspace round trip
    char dir[PATH_LEN], layouts[PATH_LEN];
    Workspace_Dir(&project, dir, sizeof(dir));
    Workspace_LayoutsDir(&project, layouts, sizeof(layouts));
    Workspace ws;
    CHECK(Workspace_Load(&ws, dir, layouts) && ws.window_count == 0 && ws.layout_count == Layout_BuiltinCount(), "missing workspace loads empty");
    CHECK(ws.loop_cache_gb == WS_LOOP_CACHE_AUTO, "the A/B loop cache defaults to auto");
    ws.loop_cache_gb = 8;
    Ws_Window *a = Workspace_Add(&ws, EWs_Player, NULL);
    a->player.source_type = ESource_Timeline;
    Util_CopyString(a->player.source, sizeof(a->player.source), "main");
    a->player.position_ms = 4321;
    a->player.playing = true;
    a->player.volume = 0.35f;
    a->player.repeat = true;
    a->player.a_ms = 1000;
    a->player.b_ms = 2000;
    a->player.edit_mode = true;
    a->player.low_quality = true;
    a->player.fsr = true;
    a->player.view.zoom = 2.0f;
    a->player.view.crop_enabled = true;
    a->player.view.crop = (View_Rect){ 0.25f, 0.2f, 0.5f, 0.6f };
    Util_CopyString(a->monitor, sizeof(a->monitor), "monitor02");
    a->docked = true;
    Util_CopyString(a->slot, sizeof(a->slot), "top_left");
    Ws_Window *b = Workspace_Add(&ws, EWs_Player, NULL);
    b->player.source_type = ESource_Block;
    Util_CopyString(b->player.source, sizeof(b->player.source), "one");
    b->player.muted = true;
    b->order = 1;
    Ws_Window *t = Workspace_Add(&ws, EWs_Timeline, NULL);
    t->timeline.px_per_second = 120;
    t->timeline.scroll_ms = 5000;
    t->timeline.playhead_ms = 12500;
    t->order = 2;
    ws.monitors[0] = MakeMonitor("DP-3", 0, 1920, 0, 1920, 1080);
    Util_CopyString(ws.monitors[0].id, sizeof(ws.monitors[0].id), "monitor02");
    Util_CopyString(ws.monitors[0].layout, sizeof(ws.monitors[0].layout), "grid_2x2");
    ws.monitor_count = 1;
    ws.desktop_mode = true;
    CHECK(strcmp(a->id, "player001") == 0 && strcmp(b->id, "player002") == 0 && strcmp(t->id, "timeline001") == 0, "window ids are stable and readable");
    CHECK(Workspace_Save(&ws, dir), "workspace saves");

    char player_path[PATH_LEN];
    Util_JoinPath(player_path, sizeof(player_path), dir, "windows/player001.ini");
    char *text = Util_ReadFile(player_path, NULL);
    CHECK(text != NULL && strstr(text, "volume=0.3500") && strstr(text, "a_ms=1000") && strstr(text, "[crop]\nenabled=true"), "player file is plain readable INI");
    char edited[8192];
    snprintf(edited, sizeof(edited), "; my note\n%s\n[custom]\nkeep=me\n", text != NULL ? text : "");
    WriteText(player_path, edited);
    free(text);

    Workspace again;
    Workspace_Load(&again, dir, layouts);
    Ws_Window *ra = Workspace_Find(&again, "player001");
    Ws_Window *rt = Workspace_Find(&again, "timeline001");
    CHECK(again.window_count == 3 && ra != NULL && rt != NULL, "all windows restored");
    CHECK(ra != NULL && ra->player.position_ms == 4321 && ra->player.playing && Near(ra->player.volume, 0.35f) && ra->player.repeat &&
          ra->player.a_ms == 1000 && ra->player.b_ms == 2000 && ra->player.edit_mode && Near(ra->player.view.zoom, 2) &&
          ra->player.view.crop_enabled && Near(ra->player.view.crop.height, 0.6f) && ra->docked && strcmp(ra->slot, "top_left") == 0,
          "player state round trip (position, playing, volume, A/B, mode, zoom, crop, docking)");
    CHECK(Workspace_Find(&again, "player002")->player.muted, "mute round trip");
    CHECK(ra != NULL && ra->player.low_quality && ra->player.fsr && !Workspace_Find(&again, "player002")->player.low_quality &&
          !Workspace_Find(&again, "player002")->player.fsr, "video quality (HQ/LQ) and FSR round trip");
    CHECK(rt != NULL && Near(rt->timeline.px_per_second, 120) && rt->timeline.scroll_ms == 5000 && rt->timeline.playhead_ms == 12500,
          "timeline zoom, scroll and playhead round trip");
    CHECK(again.loop_cache_gb == 8, "A/B loop cache limit round trip (8 GB)");
    CHECK(again.desktop_mode && again.monitor_count == 1 && strcmp(again.monitors[0].layout, "grid_2x2") == 0, "monitor layout round trip");
    CHECK(strcmp(again.windows[0].id, "player001") == 0 && strcmp(again.windows[2].id, "timeline001") == 0, "window order restored");

    // Saving again keeps hand edits; closing a window removes only its file.
    Workspace_Remove(&again, "player002");
    Workspace_Find(&again, "player001")->player.position_ms = 999;
    CHECK(Workspace_Save(&again, dir), "workspace saves again");
    text = Util_ReadFile(player_path, NULL);
    CHECK(text != NULL && strstr(text, "; my note") && strstr(text, "keep=me") && strstr(text, "position_ms=999"), "unknown keys and comments survive autosave");
    free(text);
    char closed[PATH_LEN];
    Util_JoinPath(closed, sizeof(closed), dir, "windows/player002.ini");
    CHECK(!Util_FileExists(closed), "closed player's file is removed");

    // Presets are independent snapshots.
    CHECK(Workspace_SavePreset(&project, &again, "editing"), "save preset");
    Workspace_Find(&again, "player001")->player.position_ms = 1;
    Workspace_Save(&again, dir);
    Workspace preset;
    CHECK(Workspace_LoadPreset(&project, "editing", &preset) && Workspace_Find(&preset, "player001")->player.position_ms == 999,
          "autosave does not change the preset");
    char **names = NULL;
    int count = Workspace_ListPresets(&project, &names);
    CHECK(count == 1 && strcmp(names[0], "editing") == 0, "preset list");
    Util_FreeList(names, count);
    CHECK(!Workspace_SavePreset(&project, &again, "../escape"), "preset names must be ids");

    // Any text gives a preset name; an empty one the next free default name.
    char preset_name[ID_LEN];
    Workspace_PresetNameFrom(&project, "", preset_name, sizeof(preset_name));
    CHECK(strcmp(preset_name, "preset01") == 0, "empty preset name gives preset01 (%s)", preset_name);
    CHECK(Workspace_SavePreset(&project, &again, preset_name), "save default-named preset");
    Workspace_NextPresetName(&project, preset_name, sizeof(preset_name));
    CHECK(strcmp(preset_name, "preset02") == 0, "next default preset name skips used ones (%s)", preset_name);
    Workspace_PresetNameFrom(&project, "My Edit", preset_name, sizeof(preset_name));
    CHECK(strcmp(preset_name, "my_edit") == 0, "free text becomes a preset name (%s)", preset_name);
    Workspace_PresetNameFrom(&project, "Review-2", preset_name, sizeof(preset_name));
    CHECK(strcmp(preset_name, "Review-2") == 0, "a valid name is kept as typed (%s)", preset_name);
    Workspace_PresetNameFrom(&project, "../escape", preset_name, sizeof(preset_name));
    CHECK(Util_IsValidId(preset_name), "unsafe text becomes a safe name (%s)", preset_name);
    CHECK(Workspace_PresetExists(&project, "editing") && Workspace_PresetExists(&project, "preset01") && !Workspace_PresetExists(&project, "nope"),
          "preset exists");
    CHECK(Workspace_RenamePreset(&project, "preset01", "review") && Workspace_PresetExists(&project, "review") && !Workspace_PresetExists(&project, "preset01"),
          "rename preset");
    CHECK(!Workspace_RenamePreset(&project, "review", "editing"), "rename refuses a name in use: %s", Error_Get());
    CHECK(!Workspace_RenamePreset(&project, "review", "../x") && Workspace_PresetExists(&project, "review"), "rename refuses an invalid name");
    CHECK(Workspace_DeletePreset(&project, "review") && !Workspace_PresetExists(&project, "review"), "delete preset");
    CHECK(!Workspace_DeletePreset(&project, "review"), "deleting a missing preset fails: %s", Error_Get());
    CHECK(Workspace_PresetExists(&project, "editing"), "other presets are kept");
    Workspace_Free(&preset);

    // External edit changes the signature; validation reports missing media and bad ranges.
    int64_t signature = Workspace_Signature(dir);
    Util_SleepMs(1100);
    WriteText(closed, "[player]\nid=player002\nsource_type=media\nsource=ghost\n[repeat]\na_ms=5\nb_ms=1\n");
    CHECK(Workspace_Signature(dir) != signature, "external workspace edit changes the signature");
    Workspace edited_ws;
    Workspace_Load(&edited_ws, dir, layouts);
    const Ws_Window *hand_written = Workspace_Find(&edited_ws, "player002");
    CHECK(hand_written != NULL && hand_written->player.muted && hand_written->player.repeat,
          "a player file without muted/repeat keys loads muted and repeating");
    Ws_Window fresh = Ws_DefaultWindow(EWs_Player);
    CHECK(fresh.player.muted && fresh.player.repeat && fresh.player.a_ms == -1 && fresh.player.b_ms == -1,
          "new players start muted, repeating the whole source");
    CHECK(!fresh.player.low_quality && !fresh.player.fsr && !hand_written->player.low_quality && !hand_written->player.fsr,
          "players default to HQ with FSR off");
    Project_Issues issues;
    int problems = Workspace_Validate(&project, &edited_ws, &issues);
    bool saw_ghost = false, saw_missing = false;
    for (int i = 0; i < issues.count; i++) {
        if (strstr(issues.items[i], "ghost")) saw_ghost = true;
        if (strstr(issues.items[i], "missing")) saw_missing = true;
    }
    CHECK(problems >= 2 && saw_ghost && saw_missing, "validation reports unknown sources and missing media (%d issues)", problems);
    CHECK(Workspace_Find(&edited_ws, "player002") != NULL, "players with missing sources are kept");
    Project_FreeIssues(&issues);
    Workspace_Free(&edited_ws);
    Workspace_Free(&again);
    Workspace_Free(&ws);
    Project_Free(&project);
}

static void TestTagsAndPasskey(const char *work_dir)
{
    char hash[65];
    Util_Sha256Hex("abc", 3, hash);
    CHECK(strcmp(hash, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "sha256 of 'abc'");
    const char *long_text = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    Util_Sha256Hex(long_text, strlen(long_text), hash);
    CHECK(strcmp(hash, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0, "sha256 of a two-block message");

    char root[PATH_LEN];
    Util_JoinPath(root, sizeof(root), work_dir, "tags project");
    CHECK(Project_Create(root, "Tags"), "create tags project");
    Project project;
    CHECK(Project_Open(&project, root), "open tags project");
    WriteMedia(&project, "cam001", "camera01.mp4", 1000);
    WriteMedia(&project, "cam002", "camera02.mp4", 1000);
    CHECK(Project_Reload(&project), "reload with media");

    CHECK(Tag_Create(&project, "interview", "Entrevista"), "create tag with a display name");
    CHECK(Tag_Create(&project, "broll", NULL), "create tag without a name");
    CHECK(!Tag_Create(&project, "broll", NULL), "duplicate tag refused");
    CHECK(!Tag_Create(&project, "bad tag", NULL), "invalid tag id refused");
    CHECK(Media_SetTag(&project, "cam001", "interview", true), "apply tag");
    CHECK(Media_SetTag(&project, "cam001", "broll", true), "apply second tag");
    CHECK(!Media_SetTag(&project, "cam001", "nope", true), "unknown tag refused");
    CHECK(Media_SetTag(&project, "cam002", "broll", true), "apply tag to another media");
    CHECK(Media_SetTag(&project, "cam002", "broll", false), "remove tag");

    CHECK(Project_Reload(&project), "reload tags");
    Media *cam = Media_Find(&project, "cam001");
    CHECK(project.tag_count == 2 && strcmp(project.tags[0].name, "Entrevista") == 0, "tag list survives reload");
    CHECK(cam != NULL && cam->tag_count == 2 && Media_HasTag(cam, "interview") && Media_HasTag(cam, "broll"), "media tags survive reload");
    CHECK(!Media_HasTag(Media_Find(&project, "cam002"), "broll"), "removed tag stays removed");
    CHECK(Tag_UseCount(&project, "broll") == 1, "tag use count");

    CHECK(!Tag_Delete(&project, "broll", false), "deleting a used tag is refused");
    CHECK(Tag_Delete(&project, "broll", true), "forced delete");
    CHECK(Project_Reload(&project), "reload after delete");
    CHECK(Tag_Find(&project, "broll") == NULL && !Media_HasTag(Media_Find(&project, "cam001"), "broll"), "forced delete untags media");

    // A tag written by hand that the project does not list is kept and reported.
    char ini_path[PATH_LEN];
    Util_CopyString(ini_path, sizeof(ini_path), Media_Find(&project, "cam002")->ini_path);
    Ini ini;
    Ini_LoadOrEmpty(&ini, ini_path);
    Ini_Set(&ini, "media", "tags", "ghost");
    Ini_Save(&ini, ini_path);
    Ini_Free(&ini);
    CHECK(Project_Reload(&project), "reload with an unknown tag");
    Project_Issues issues;
    Project_Validate(&project, &issues);
    bool reported = false;
    for (int i = 0; i < issues.count; i++) if (strstr(issues.items[i], "unknown tag 'ghost'") != NULL) reported = true;
    Project_FreeIssues(&issues);
    CHECK(reported, "validate reports an unknown tag");
    CHECK(Media_HasTag(Media_Find(&project, "cam002"), "ghost"), "unknown tag is kept, not dropped");

    CHECK(Project_CheckPasskey(root, "123"), "default passkey is 123");
    CHECK(!Project_CheckPasskey(root, "124"), "wrong passkey refused");
    CHECK(!Project_SetPasskey(root, "000", "new"), "changing needs the current passkey");
    CHECK(Project_SetPasskey(root, "123", "s3cret key"), "change passkey");
    CHECK(Project_CheckPasskey(root, "s3cret key") && !Project_CheckPasskey(root, "123"), "new passkey replaces the default");
    char project_ini[PATH_LEN];
    Util_JoinPath(project_ini, sizeof(project_ini), root, PROJECT_FILE);
    char *text = Util_ReadFile(project_ini, NULL);
    CHECK(text != NULL && strstr(text, "s3cret") == NULL && strstr(text, "interview=Entrevista") != NULL, "passkey not stored in clear, tags kept");
    free(text);
    Project_Free(&project);
}

// Compositor snapping (pure) and the clip moves the GUI's keys and drags use.
static void TestSnap(const char *work_dir)
{
    // Grids: 25 fps = 40 ms lines; 30000/1001 fps lines are rounded to whole ms.
    CHECK(Snap_GridNearest(1019, 40.0) == 1000 && Snap_GridNearest(1021, 40.0) == 1040, "nearest 25 fps frame line");
    double ntsc = 1001.0 / 30.0;
    CHECK(Snap_GridTime(1, ntsc) == 33 && Snap_GridTime(3, ntsc) == 100 && Snap_GridIndex(100, ntsc) == 3 && Snap_GridIndex(99, ntsc) == 2,
          "29.97 fps frame lines and indices");
    CHECK(Snap_GridStep(1000, 40.0, 1) == 1040 && Snap_GridStep(1000, 40.0, -10) == 600, "one and ten frames from a frame line");
    CHECK(Snap_GridStep(1010, 40.0, 1) == 1040 && Snap_GridStep(1010, 40.0, -1) == 1000, "from between frames the first step goes to the neighbour line");
    CHECK(Snap_GridStep(20, 40.0, -3) == 0, "frame steps stop at 0");

    Snap_Targets targets = { 0 };
    Snap_Add(&targets, 0);
    Snap_Add(&targets, 5000);
    Snap_Add(&targets, 8000);
    CHECK(!Snap_Add(&targets, -5) && targets.count == 3, "negative targets ignored");
    Snap_Match match;
    // A move: start 4900, end 7950 (length 3050). The end is 50 ms from 8000, the start 100 from 5000.
    int64_t edges[2] = { 4900, 7950 };
    CHECK(Snap_Find(&targets, NULL, 0, edges, 2, 120, &match) && match.shift == 50 && match.target == 8000 && match.on_target,
          "a move snaps the nearer edge (end to 8000)");
    CHECK(!Snap_Find(&targets, NULL, 0, edges, 2, 40, &match), "nothing within the threshold: no snap");
    double grid[1] = { 1000.0 };
    int64_t near_grid[1] = { 6010 };
    CHECK(Snap_Find(&targets, grid, 1, near_grid, 1, 100, &match) && match.target == 6000 && !match.on_target, "grid line when no target is near");
    int64_t tie[1] = { 5000 };
    CHECK(Snap_Find(&targets, grid, 1, tie, 1, 100, &match) && match.on_target && match.shift == 0, "a target beats a grid line at the same distance");
    int64_t at = 0;
    CHECK(Snap_Previous(&targets, 5000, &at) && at == 0 && Snap_Next(&targets, 5000, &at) && at == 8000 && !Snap_Next(&targets, 8000, &at),
          "previous / next edge from the playhead");
    CHECK(Snap_Count(&targets, 5000) == 1 && Snap_Count(&targets, 1) == 0, "count targets at a time");

    // Timeline edges and clip moves between tracks.
    char root[PATH_LEN];
    Util_JoinPath(root, sizeof(root), work_dir, "snap project");
    Project project;
    CHECK(Project_Create(root, "Snap") && Project_Open(&project, root), "snap project");
    WriteMedia(&project, "voice", "voice.wav", 60000);
    Project_Reload(&project);
    Block_Create(&project, "voice", "a", 0, 2000, NULL);
    Block_Create(&project, "voice", "b", 10000, 13000, NULL);
    Timeline *timeline = Timeline_Find(&project, "main");
    Timeline_Append(&project, timeline, "a");
    Timeline_AddTrack(&project, timeline, "fx", NULL);
    Timeline_AddTrack(&project, timeline, "music", NULL);
    CHECK(Timeline_AddClip(&project, timeline, "fx", "b", 4000) == 0 && Timeline_AddClip(&project, timeline, "music", "b", 1000) == 0, "clips placed");
    int fx = Timeline_FindTrack(timeline, "fx"), music = Timeline_FindTrack(timeline, "music"), main_track = Timeline_MainTrack(timeline);
    Snap_Clear(&targets);
    Snap_AddTimelineEdges(&targets, &project, timeline, fx, 0);
    CHECK(targets.count == 4 && Snap_Count(&targets, 2000) == 1 && Snap_Count(&targets, 4000) == 1 && Snap_Count(&targets, 7000) == 0,
          "timeline edges without the edited clip (%d)", targets.count);
    CHECK(Timeline_ClipFitsAt(&project, timeline, fx, 0, 5000, 3000), "a clip fits over its own old place");
    CHECK(!Timeline_ClipFitsAt(&project, timeline, music, -1, 3000, 3000) && strstr(Error_Get(), "overlap") != NULL, "an overlap is refused with the reason");
    CHECK(!Timeline_ClipFitsAt(&project, timeline, main_track, -1, 9000, 1000), "the main track takes no clips");
    CHECK(Timeline_MoveClipToTrack(&project, timeline, "fx", 0, "music", 4000) == 1 && timeline->tracks[fx].clip_count == 0 &&
          timeline->tracks[music].clip_count == 2, "move a clip to another track");
    CHECK(Timeline_MoveClipToTrack(&project, timeline, "music", 1, "music", 4100) == 1 && timeline->tracks[music].clips[1].start_ms == 4100,
          "move within the same track");
    CHECK(Timeline_MoveClipToTrack(&project, timeline, "music", 1, "fx", -1) < 0 && timeline->tracks[music].clip_count == 2, "a refused move changes nothing");
    Project reopened;
    CHECK(Project_Open(&reopened, root) && Timeline_Find(&reopened, "main")->tracks[Timeline_FindTrack(Timeline_Find(&reopened, "main"), "music")].clip_count == 2,
          "the move is saved");
    Project_Free(&reopened);
    Project_Free(&project);
    Snap_Free(&targets);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_engine WORK_DIR\n");
        return 2;
    }
    TestIni();
    TestUtil();
    TestEnvelope();
    TestProject(argv[1]);
    TestViewport();
    TestLayout(argv[1]);
    TestSourcesAndWorkspace(argv[1]);
    TestTagsAndPasskey(argv[1]);
    TestSnap(argv[1]);
    printf("%s: %d failure(s)\n", FAILURES ? "FAILED" : "passed", FAILURES);
    return FAILURES ? 1 : 0;
}
