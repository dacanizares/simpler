#pragma once
// Player viewport: how a decoded frame is placed inside a player's video area.
// Pure math (no raylib): fit mode, zoom, pan and a crop rectangle normalized to the source
// image. The GUI turns the result into one DrawTexturePro call (source and destination
// rectangles, already clipped to the viewport). Nothing here changes media, blocks or exports.

#include <stdbool.h>

typedef struct {
    float x;
    float y;
    float width;
    float height;
} View_Rect;

typedef enum {
    EView_Fit_Contain,      // Whole image visible (letterbox)
    EView_Fit_Cover,        // Viewport filled (edges cut)
    EView_Fit_Original      // 1 image pixel = 1 screen pixel
} EView_Fit;

#define VIEW_MIN_ZOOM   0.1f
#define VIEW_MAX_ZOOM   32.0f
#define VIEW_MIN_CROP   0.01f

typedef struct {
    EView_Fit   fit;
    float       zoom;           // Multiplies the fit scale
    float       pan_x;          // Image point shown at the viewport centre, relative to the
    float       pan_y;          // image centre, in image widths/heights (-0.5..0.5)
    bool        crop_enabled;
    View_Rect   crop;           // Normalized to the source image (0..1)
} View_State;

View_State  View_Default(void);
View_Rect   View_FullRect(void);
const char *View_FitName(EView_Fit fit);
bool        View_ParseFit(const char *text, EView_Fit *out);
View_Rect   View_NormalizeCrop(View_Rect crop);
void        View_Clamp(View_State *state);

// Destination of the whole (cropped) image, unclipped. `image_w/h` is the size of the source
// image in pixels (for 1:1), not the size of the decoded texture.
View_Rect   View_ImageRect(const View_State *state, View_Rect viewport, float image_w, float image_h);
// Clipped source rectangle (in texture pixels) and destination rectangle (in screen pixels).
// Returns false when nothing is visible.
bool        View_Compute(const View_State *state, View_Rect viewport, float texture_w, float texture_h,
                         float image_w, float image_h, View_Rect *out_src, View_Rect *out_dst);
// Zoom by `factor` keeping the image point under (x, y) fixed.
void        View_ZoomAt(View_State *state, View_Rect viewport, float image_w, float image_h, float factor, float x, float y);
// Pan by a screen displacement in pixels.
void        View_PanBy(View_State *state, View_Rect viewport, float image_w, float image_h, float dx, float dy);
void        View_Reset(View_State *state);

bool        View_RectContains(View_Rect rect, float x, float y);
View_Rect   View_Intersect(View_Rect a, View_Rect b);
