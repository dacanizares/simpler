#include "layout.h"
#include "ini.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// > MONITORS
bool Layout_RegionUsable(const Layout_Monitor *monitor)
{
    return monitor->connected && monitor->enabled && monitor->canvas.width > 0 && monitor->canvas.height > 0;
}

View_Rect Layout_DesktopBounds(const Layout_Monitor *monitors, int count)
{
    bool any = false;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (int i = 0; i < count; i++) {
        const Layout_Monitor *m = &monitors[i];
        if (!m->connected || !m->enabled) continue;
        if (!any || m->desktop.x < x0) x0 = m->desktop.x;
        if (!any || m->desktop.y < y0) y0 = m->desktop.y;
        if (!any || m->desktop.x + m->desktop.width > x1)  x1 = m->desktop.x + m->desktop.width;
        if (!any || m->desktop.y + m->desktop.height > y1) y1 = m->desktop.y + m->desktop.height;
        any = true;
    }
    return (View_Rect){ x0, y0, x1 - x0, y1 - y0 };
}

void Layout_ToCanvas(Layout_Monitor *monitors, int count, View_Rect window_desktop)
{
    for (int i = 0; i < count; i++) {
        Layout_Monitor *m = &monitors[i];
        View_Rect visible = View_Intersect(m->desktop, window_desktop);
        bool usable = m->connected && m->enabled && visible.width > 0 && visible.height > 0;
        m->canvas = usable ? (View_Rect){ visible.x - window_desktop.x, visible.y - window_desktop.y, visible.width, visible.height }
                           : (View_Rect){ 0, 0, 0, 0 };
    }
}

static bool SameGeometry(View_Rect a, View_Rect b)
{
    return fabsf(a.x - b.x) < 0.5f && fabsf(a.y - b.y) < 0.5f && fabsf(a.width - b.width) < 0.5f && fabsf(a.height - b.height) < 0.5f;
}

static int MatchScore(const Layout_Monitor *saved, const Layout_Monitor *detected)
{
    bool same_name = strcmp(saved->name, detected->name) == 0;
    bool same_rect = SameGeometry(saved->desktop, detected->desktop);
    if (same_name && same_rect) return 3;
    if (same_name) return 2;
    if (same_rect) return 1;
    return 0;
}

static void NewMonitorId(const Layout_Monitor *monitors, int count, char *out, size_t size)
{
    for (int n = 1; ; n++) {
        snprintf(out, size, "monitor%02d", n);
        if (Layout_FindMonitor(monitors, count, out) < 0) return;
    }
}

int Layout_MatchMonitors(Layout_Monitor *saved, int saved_count, const Layout_Monitor *detected, int detected_count)
{
    int matched_saved[LAYOUT_MAX_MONITORS];
    int matched_detected[LAYOUT_MAX_MONITORS];
    for (int i = 0; i < LAYOUT_MAX_MONITORS; i++) matched_saved[i] = matched_detected[i] = -1;
    for (int i = 0; i < saved_count; i++) {
        saved[i].connected = false;
        saved[i].index     = -1;
    }

    // Best matches first, so a name match never steals a monitor that matches name and geometry.
    for (int score = 3; score >= 1; score--) {
        for (int d = 0; d < detected_count; d++) {
            if (matched_detected[d] >= 0) continue;
            for (int s = 0; s < saved_count; s++) {
                if (matched_saved[s] >= 0 || MatchScore(&saved[s], &detected[d]) != score) continue;
                matched_saved[s]    = d;
                matched_detected[d] = s;
                break;
            }
        }
    }

    int count = saved_count;
    for (int d = 0; d < detected_count; d++) {
        int s = matched_detected[d];
        if (s < 0) {
            if (count >= LAYOUT_MAX_MONITORS) continue;
            s = count++;
            saved[s] = (Layout_Monitor){ .enabled = true };
            NewMonitorId(saved, s, saved[s].id, sizeof(saved[s].id));
            Util_CopyString(saved[s].layout, sizeof(saved[s].layout), "free");
        }
        Util_CopyString(saved[s].name, sizeof(saved[s].name), detected[d].name);
        saved[s].desktop   = detected[d].desktop;
        saved[s].index     = detected[d].index;
        saved[s].connected = true;
    }
    return count;
}

int Layout_FindMonitor(const Layout_Monitor *monitors, int count, const char *id)
{
    for (int i = 0; i < count; i++) {
        if (strcmp(monitors[i].id, id) == 0) return i;
    }
    return -1;
}

int Layout_RegionAt(const Layout_Monitor *monitors, int count, float x, float y)
{
    for (int i = 0; i < count; i++) {
        if (Layout_RegionUsable(&monitors[i]) && View_RectContains(monitors[i].canvas, x, y)) return i;
    }
    return -1;
}

int Layout_BestRegion(const Layout_Monitor *monitors, int count, View_Rect rect)
{
    int best = -1;
    float best_area = 0, best_distance = 0;
    float cx = rect.x + rect.width / 2, cy = rect.y + rect.height / 2;
    for (int i = 0; i < count; i++) {
        if (!Layout_RegionUsable(&monitors[i])) continue;
        View_Rect overlap = View_Intersect(rect, monitors[i].canvas);
        float area = overlap.width * overlap.height;
        View_Rect r = monitors[i].canvas;
        float dx = fmaxf(fmaxf(r.x - cx, 0), cx - (r.x + r.width));
        float dy = fmaxf(fmaxf(r.y - cy, 0), cy - (r.y + r.height));
        float distance = dx * dx + dy * dy;
        bool better = best < 0 || area > best_area || (area == best_area && distance < best_distance);
        if (better) {
            best          = i;
            best_area     = area;
            best_distance = distance;
        }
    }
    return best;
}
// < MONITORS

// > RECTANGLES
View_Rect Layout_FromNormalized(View_Rect normalized, View_Rect region)
{
    return (View_Rect){
        region.x + normalized.x * region.width,
        region.y + normalized.y * region.height,
        normalized.width * region.width,
        normalized.height * region.height
    };
}

View_Rect Layout_ToNormalized(View_Rect rect, View_Rect region)
{
    if (region.width <= 0 || region.height <= 0) return (View_Rect){ 0, 0, 1, 1 };
    return (View_Rect){
        (rect.x - region.x) / region.width,
        (rect.y - region.y) / region.height,
        rect.width / region.width,
        rect.height / region.height
    };
}

View_Rect Layout_KeepInside(View_Rect rect, View_Rect region)
{
    if (rect.width > region.width)   rect.width = region.width;
    if (rect.height > region.height) rect.height = region.height;
    if (rect.x < region.x) rect.x = region.x;
    if (rect.y < region.y) rect.y = region.y;
    if (rect.x + rect.width > region.x + region.width)   rect.x = region.x + region.width - rect.width;
    if (rect.y + rect.height > region.y + region.height) rect.y = region.y + region.height - rect.height;
    return rect;
}
// < RECTANGLES

// > LAYOUTS
#define SLOT(name, x, y, w, h) { name, { x, y, w, h } }

static const Layout BUILTIN_LAYOUTS[] = {
    { "free", "Free positioning", { { "", { 0, 0, 0, 0 } } }, 0, true },
    { "single", "Single panel", { SLOT("main", 0, 0, 1, 1) }, 1, true },
    { "two_columns", "Two columns", { SLOT("left", 0, 0, 0.5f, 1), SLOT("right", 0.5f, 0, 0.5f, 1) }, 2, true },
    { "two_rows", "Two rows", { SLOT("top", 0, 0, 1, 0.5f), SLOT("bottom", 0, 0.5f, 1, 0.5f) }, 2, true },
    { "grid_2x2", "Grid 2x2", {
        SLOT("top_left", 0, 0, 0.5f, 0.5f), SLOT("top_right", 0.5f, 0, 0.5f, 0.5f),
        SLOT("bottom_left", 0, 0.5f, 0.5f, 0.5f), SLOT("bottom_right", 0.5f, 0.5f, 0.5f, 0.5f) }, 4, true },
    { "three_columns", "Three columns", {
        SLOT("left", 0, 0, 1.0f / 3, 1), SLOT("center", 1.0f / 3, 0, 1.0f / 3, 1), SLOT("right", 2.0f / 3, 0, 1.0f / 3, 1) }, 3, true },
    { "left_main", "Large left, two right", {
        SLOT("main", 0, 0, 2.0f / 3, 1), SLOT("top_right", 2.0f / 3, 0, 1.0f / 3, 0.5f), SLOT("bottom_right", 2.0f / 3, 0.5f, 1.0f / 3, 0.5f) }, 3, true },
    { "top_main", "Large top, two bottom", {
        SLOT("main", 0, 0, 1, 2.0f / 3), SLOT("bottom_left", 0, 2.0f / 3, 0.5f, 1.0f / 3), SLOT("bottom_right", 0.5f, 2.0f / 3, 0.5f, 1.0f / 3) }, 3, true },
};

int Layout_BuiltinCount(void)
{
    return (int)(sizeof(BUILTIN_LAYOUTS) / sizeof(BUILTIN_LAYOUTS[0]));
}

const Layout *Layout_Builtin(int index)
{
    return index >= 0 && index < Layout_BuiltinCount() ? &BUILTIN_LAYOUTS[index] : NULL;
}

static bool ParseFloat(const char *text, float *out)
{
    if (text == NULL || text[0] == '\0') return false;
    char *end = NULL;
    double value = strtod(text, &end);
    if (end == text || *end != '\0' || !isfinite(value)) return false;
    *out = (float)value;
    return true;
}

bool Layout_Check(const Layout *layout)
{
    if (!Util_IsValidId(layout->id)) {
        Error_Set("layout id '%s' is not valid", layout->id);
        return false;
    }
    for (int i = 0; i < layout->slot_count; i++) {
        const Layout_Slot *slot = &layout->slots[i];
        View_Rect r = slot->rect;
        bool inside = r.x >= 0 && r.y >= 0 && r.width > 0 && r.height > 0 && r.x + r.width <= 1.0001f && r.y + r.height <= 1.0001f;
        if (!Util_IsValidId(slot->id) || !inside) {
            Error_Set("layout '%s': slot '%s' must have a valid id and lie inside 0..1", layout->id, slot->id);
            return false;
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(layout->slots[j].id, slot->id) == 0) {
                Error_Set("layout '%s': duplicate slot '%s'", layout->id, slot->id);
                return false;
            }
        }
    }
    return true;
}

bool Layout_LoadFile(const char *path, Layout *layout)
{
    Ini ini;
    if (!Ini_Load(&ini, path)) return false;
    *layout = (Layout){ 0 };
    char stem[ID_LEN];
    Util_StemName(stem, sizeof(stem), path);
    Util_CopyString(layout->id, sizeof(layout->id), Ini_GetOr(&ini, "layout", "id", stem));
    Util_CopyString(layout->name, sizeof(layout->name), Ini_GetOr(&ini, "layout", "name", layout->id));

    bool ok = true;
    for (int i = 0; i < ini.count && ok; i++) {
        const Ini_Line *line = &ini.lines[i];
        if (line->type != EIni_Line_Section || strncmp(line->text, "slot.", 5) != 0) continue;
        if (layout->slot_count >= LAYOUT_MAX_SLOTS) {
            Error_Set("%s: more than %d slots", path, LAYOUT_MAX_SLOTS);
            ok = false;
            break;
        }
        Layout_Slot *slot = &layout->slots[layout->slot_count++];
        Util_CopyString(slot->id, sizeof(slot->id), line->text + 5);
        ok = ParseFloat(Ini_Get(&ini, line->text, "x"), &slot->rect.x) && ParseFloat(Ini_Get(&ini, line->text, "y"), &slot->rect.y) &&
             ParseFloat(Ini_Get(&ini, line->text, "width"), &slot->rect.width) && ParseFloat(Ini_Get(&ini, line->text, "height"), &slot->rect.height);
        if (!ok) Error_Set("%s: [%s] needs numeric x, y, width and height", path, line->text);
    }
    Ini_Free(&ini);
    return ok && Layout_Check(layout);
}

bool Layout_SaveFile(const char *path, const Layout *layout)
{
    if (!Layout_Check(layout)) return false;
    Ini ini;
    Ini_LoadOrEmpty(&ini, path);
    Ini_Set(&ini, "layout", "id", layout->id);
    Ini_Set(&ini, "layout", "name", layout->name);
    for (int i = 0; i < layout->slot_count; i++) {
        char section[ID_LEN + 8], value[32];
        snprintf(section, sizeof(section), "slot.%s", layout->slots[i].id);
        snprintf(value, sizeof(value), "%.4f", layout->slots[i].rect.x);      Ini_Set(&ini, section, "x", value);
        snprintf(value, sizeof(value), "%.4f", layout->slots[i].rect.y);      Ini_Set(&ini, section, "y", value);
        snprintf(value, sizeof(value), "%.4f", layout->slots[i].rect.width);  Ini_Set(&ini, section, "width", value);
        snprintf(value, sizeof(value), "%.4f", layout->slots[i].rect.height); Ini_Set(&ini, section, "height", value);
    }
    bool ok = Ini_Save(&ini, path);
    Ini_Free(&ini);
    return ok;
}

int Layout_FindSlot(const Layout *layout, const char *slot_id)
{
    for (int i = 0; layout != NULL && i < layout->slot_count; i++) {
        if (strcmp(layout->slots[i].id, slot_id) == 0) return i;
    }
    return -1;
}

int Layout_SlotAt(const Layout *layout, View_Rect region, float x, float y)
{
    for (int i = 0; layout != NULL && i < layout->slot_count; i++) {
        if (View_RectContains(Layout_FromNormalized(layout->slots[i].rect, region), x, y)) return i;
    }
    return -1;
}

View_Rect Layout_SlotTarget(View_Rect slot)
{
    float width  = fminf(slot.width * 0.4f, 260);
    float height = fminf(slot.height * 0.4f, 160);
    return (View_Rect){ slot.x + (slot.width - width) / 2, slot.y + (slot.height - height) / 2, width, height };
}
// < LAYOUTS
