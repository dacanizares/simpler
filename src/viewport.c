#include "viewport.h"

#include <math.h>
#include <string.h>

// > HELPERS
static float ClampF(float value, float low, float high)
{
    if (value < low)  return low;
    if (value > high) return high;
    return value;
}

bool View_RectContains(View_Rect rect, float x, float y)
{
    return x >= rect.x && y >= rect.y && x < rect.x + rect.width && y < rect.y + rect.height;
}

View_Rect View_Intersect(View_Rect a, View_Rect b)
{
    float x0 = fmaxf(a.x, b.x);
    float y0 = fmaxf(a.y, b.y);
    float x1 = fminf(a.x + a.width, b.x + b.width);
    float y1 = fminf(a.y + a.height, b.y + b.height);
    if (x1 <= x0 || y1 <= y0) return (View_Rect){ x0, y0, 0, 0 };
    return (View_Rect){ x0, y0, x1 - x0, y1 - y0 };
}
// < HELPERS

// > STATE
View_Rect View_FullRect(void)
{
    return (View_Rect){ 0, 0, 1, 1 };
}

View_State View_Default(void)
{
    return (View_State){ .fit = EView_Fit_Contain, .zoom = 1.0f, .crop = View_FullRect() };
}

const char *View_FitName(EView_Fit fit)
{
    switch (fit) {
    case EView_Fit_Contain:  return "contain";
    case EView_Fit_Cover:    return "cover";
    case EView_Fit_Original: return "original";
    }
    return "contain";
}

bool View_ParseFit(const char *text, EView_Fit *out)
{
    if (text == NULL) return false;
    if (strcmp(text, "contain") == 0 || strcmp(text, "fit") == 0)  { *out = EView_Fit_Contain;  return true; }
    if (strcmp(text, "cover") == 0 || strcmp(text, "fill") == 0)   { *out = EView_Fit_Cover;    return true; }
    if (strcmp(text, "original") == 0 || strcmp(text, "1:1") == 0) { *out = EView_Fit_Original; return true; }
    return false;
}

// Keeps the crop inside the image and at least VIEW_MIN_CROP wide and high.
View_Rect View_NormalizeCrop(View_Rect crop)
{
    if (crop.width < 0)  { crop.x += crop.width;  crop.width  = -crop.width; }
    if (crop.height < 0) { crop.y += crop.height; crop.height = -crop.height; }
    crop.x      = ClampF(crop.x, 0, 1 - VIEW_MIN_CROP);
    crop.y      = ClampF(crop.y, 0, 1 - VIEW_MIN_CROP);
    crop.width  = ClampF(crop.width, VIEW_MIN_CROP, 1 - crop.x);
    crop.height = ClampF(crop.height, VIEW_MIN_CROP, 1 - crop.y);
    return crop;
}

void View_Clamp(View_State *state)
{
    if (!(state->zoom > 0)) state->zoom = 1.0f;
    state->zoom  = ClampF(state->zoom, VIEW_MIN_ZOOM, VIEW_MAX_ZOOM);
    state->pan_x = ClampF(isfinite(state->pan_x) ? state->pan_x : 0, -0.5f, 0.5f);
    state->pan_y = ClampF(isfinite(state->pan_y) ? state->pan_y : 0, -0.5f, 0.5f);
    state->crop  = View_NormalizeCrop(state->crop);
}

void View_Reset(View_State *state)
{
    state->zoom  = 1.0f;
    state->pan_x = 0;
    state->pan_y = 0;
}
// < STATE

// > GEOMETRY
View_Rect View_ImageRect(const View_State *state, View_Rect viewport, float image_w, float image_h)
{
    View_Rect crop = state->crop_enabled ? state->crop : View_FullRect();
    float content_w = fmaxf(1, crop.width * image_w);
    float content_h = fmaxf(1, crop.height * image_h);
    float fit_x = viewport.width / content_w;
    float fit_y = viewport.height / content_h;
    float base  = state->fit == EView_Fit_Contain ? fminf(fit_x, fit_y) :
                  state->fit == EView_Fit_Cover   ? fmaxf(fit_x, fit_y) : 1.0f;
    float scale = base * state->zoom;
    float width  = content_w * scale;
    float height = content_h * scale;
    float center_x = viewport.x + viewport.width / 2;
    float center_y = viewport.y + viewport.height / 2;
    return (View_Rect){
        center_x - (0.5f + state->pan_x) * width,
        center_y - (0.5f + state->pan_y) * height,
        width,
        height
    };
}

bool View_Compute(const View_State *state, View_Rect viewport, float texture_w, float texture_h,
                  float image_w, float image_h, View_Rect *out_src, View_Rect *out_dst)
{
    View_Rect crop  = state->crop_enabled ? state->crop : View_FullRect();
    View_Rect image = View_ImageRect(state, viewport, image_w, image_h);
    View_Rect dst   = View_Intersect(image, viewport);
    if (dst.width <= 0 || dst.height <= 0 || image.width <= 0 || image.height <= 0) return false;

    // Visible part of the image as fractions of the (cropped) image.
    float u0 = (dst.x - image.x) / image.width;
    float v0 = (dst.y - image.y) / image.height;
    float u1 = (dst.x + dst.width - image.x) / image.width;
    float v1 = (dst.y + dst.height - image.y) / image.height;
    *out_src = (View_Rect){
        (crop.x + u0 * crop.width) * texture_w,
        (crop.y + v0 * crop.height) * texture_h,
        (u1 - u0) * crop.width * texture_w,
        (v1 - v0) * crop.height * texture_h
    };
    *out_dst = dst;
    return true;
}

void View_ZoomAt(View_State *state, View_Rect viewport, float image_w, float image_h, float factor, float x, float y)
{
    View_Rect before = View_ImageRect(state, viewport, image_w, image_h);
    float u = (x - before.x) / before.width;
    float v = (y - before.y) / before.height;
    state->zoom = ClampF(state->zoom * factor, VIEW_MIN_ZOOM, VIEW_MAX_ZOOM);
    View_Rect after = View_ImageRect(state, viewport, image_w, image_h);
    // Choose the pan that puts image point (u, v) back under (x, y).
    float new_x = x - u * after.width;
    float new_y = y - v * after.height;
    state->pan_x = (viewport.x + viewport.width / 2 - new_x) / after.width - 0.5f;
    state->pan_y = (viewport.y + viewport.height / 2 - new_y) / after.height - 0.5f;
    View_Clamp(state);
}

void View_PanBy(View_State *state, View_Rect viewport, float image_w, float image_h, float dx, float dy)
{
    View_Rect image = View_ImageRect(state, viewport, image_w, image_h);
    if (image.width <= 0 || image.height <= 0) return;
    state->pan_x -= dx / image.width;
    state->pan_y -= dy / image.height;
    View_Clamp(state);
}
// < GEOMETRY
