#pragma once
#ifndef IDE_SYNTAX_HL
 #include "__core.h"
 #include "_grid.h"
 #include "_setup.h"
 #include "_overlay.h"
 #include "_font.h"
 #include "_text.h"
#endif

// > SUBMODULE: CONTROLS
// > INDEX
// > BASE MACROS
//   - GUI_BASE_CONTROL_ACTIVATED
//   - GUI_BASE_CONTROL_FOCUSED

// > DRAW PRIMITIVES
void        GUI_DrawShadow(Rectangle shape);
void        GUI_DrawBorders(Rectangle shape, Color dark, Color light, float border, bool remove_corner);
Vector2     GUI_MeasureText(const char* text, EGUI_Font font, float scale);
void        GUI_DrawAdjustedTextEx(const char* text, Vector2 position, Color tint, float scale, EGUI_Font font);
Vector2     GUI_MeasureAdjustedText(const char* text, EGUI_Font font);
// > CURSOR
void        GUI_DrawCursorFor(EGUI_Cursor cursor);
void        GUI_DrawCursor(void);
void        GUI_DrawCursorTrail(void);
// > ICONS
float       GUI_DrawIcon(Rectangle shape, Texture2D* texture2d, Color tint);
float       GUI_Icon(Texture2D* texture2d, GUI_Pin pin, Color tint);
bool        GUI_IconButton(Texture2D* texture2d, GUI_Pin pin, Color tint);
// > IMAGES
void        GUI_Face(GUI_Pin pin);
void        GUI_Image(Texture2D texture, Rectangle shape);
// > BUTTON
void GUI_DrawButton(GUI_Box box, const char *text, Texture2D *icon, EGUI_ControlStatus status);
bool GUI_Button(GUI_Box box, const char* text, Texture2D* icon);
bool GUI_ButtonMenu(GUI_Box box, const void* owner_id, const char* text, Texture2D* icon, void (*draw_function)(void));
bool GUI_ButtonMenuContents(int x, int x_end, int start_row, EGUI_ThemeColor colors, GUI_MenuItems *items, Rectangle *final_shape);
// > TEXT
void GUI_DrawText(GUI_Box box, const char* text);
void GUI_Text(GUI_Box box, const char* text);
// > INPUTS
void GUI_DrawInput(GUI_Box box, char* buffer, int blink_cursor, EGUI_ControlStatus status, bool blink);
float GUI_InputCaretX(const char *buffer, int offset, EGUI_Font font);
float GUI_InputCaretY(const char *buffer, int offset, EGUI_Font font);
float GUI_InputScrollX(Rectangle shape, const char *buffer, int caret, float scroll_x, float margin, float target, EGUI_Font font);
float GUI_InputScrollY(Rectangle shape, const char *buffer, int caret, float scroll_y, bool show_caret, EGUI_Font font);
float GUI_InputScrollbarW(Rectangle shape, const char *buffer, EGUI_Font font);
int  GUI_InputHitTest(const char *buffer, float x, EGUI_Font font);
int  GUI_InputLineAt(const char *buffer, int line);
int  GUI_InputHitTestMouse(Rectangle shape, const char *buffer, float scroll_x, float scroll_y, EGUI_Font font);
bool GUI_InputAccepts(EGUI_InputType type, int codepoint, bool has_dot);
void GUI_Input(GUI_Box box, void *owner, char *buffer, int buffer_size, EGUI_InputType type);
void GUI_Float(GUI_Box box, float *value, float min, float max);
// > CHECK
void GUI_DrawCheck(GUI_Box box, bool value, const char *on_txt, const char *off_txt, EGUI_ControlStatus status);
void GUI_Check(GUI_Box box, bool *value, const char *on_txt, const char *off_txt);


// > IMPLEMENTATION
#ifdef IMPLEMENT_ALL

// > BASE MACROS
#define GUI_MACRO_IS_CURSOR_ACTIVE

#define GUI_BASE_CONTROL_ACTIVATED(shape) \
    /* > GUI_BASE_CONTROL_ACTIVATED                                         */\
    /*   is_activable       : if there is no resize or moving action        */\
    /*   is_cursor_over    : cursor currently within control bounds         */\
    /*   is_cursor_active  : user pressed mouse or enter key this frame     */\
    /*   is_active          : control activated                             */\
    /* Conditions */ \
    bool is_activable       = GUI_CTX.temp->window_current_action == EGUI_WindowAction_None;    \
    bool is_cursor_over     = is_activable && GUI_CheckCollisionCursorControlWin(shape);        \
    bool is_cursor_active   = is_activable && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);          \
    \
    /* Activation */                                            \
    bool is_active = is_cursor_over && is_cursor_active;        \
    /* Update cursor_over_gui */                                \
    if (is_cursor_over) GUI_CTX.temp->cursor_over_gui = true;   \

#define GUI_BASE_CONTROL_FOCUSED(value, shape) \
    /* > GUI_BASE_CONTROL_ACTIVATED                                         */\
    /*   is_activable       : if there is no resize or moving action        */\
    /*   is_cursor_over    : cursor currently within control bounds         */\
    /*   is_cursor_active  : user pressed mouse or enter key this frame     */\
    /*   just_focused       : control gained focus on this frame            */\
    /*   is_focused         : control retains focus state                   */\
    /* Conditions */ \
    bool is_activable       = GUI_CTX.temp->window_current_action == EGUI_WindowAction_None;    \
    bool is_cursor_over     = is_activable && GUI_CheckCollisionCursorControlWin(shape);        \
    bool is_cursor_active   = is_activable && (IsMouseButtonPressed(MOUSE_BUTTON_LEFT));        \
    \
    /* Gains focus */                                           \
    bool just_focused = is_cursor_over && is_cursor_active;     \
    if (just_focused) GUI_CTX.temp->control_focus_ptr = value;  \
    \
    /* Focused control */                                       \
    bool is_focused = GUI_CTX.temp->control_focus_ptr == value; \
    /* Update cursor_over_gui */                                \
    if (is_cursor_over) GUI_CTX.temp->cursor_over_gui = true;   \

// < END BASE MACROS


// > DRAW PRIMITIVES
void GUI_DrawShadow(Rectangle shape)
{
    Rectangle shadow = shape;
    // TODO@dc: improve
    shadow.x -= 2.0f;
    shadow.y += 2.0f;
    DrawRectangleRec(shadow, ColorAlpha(BLACK, 0.35f));
}

void GUI_DrawBorders(Rectangle shape, Color dark, Color light, float border, bool remove_corner)
{
    if (!remove_corner) {
        // Top
        DrawRectangleRec((Rectangle){ shape.x, shape.y, shape.width, border }, dark);
        // Left
        DrawRectangleRec((Rectangle){ shape.x, shape.y, border, shape.height }, dark);
        // Bottom
        DrawRectangleRec((Rectangle){ shape.x, shape.y + shape.height - border, shape.width, border }, light);
        // Right
        DrawRectangleRec((Rectangle){ shape.x + shape.width - border, shape.y, border, shape.height }, light);
    } else {
        // Top (with corner gaps)
        DrawRectangleRec((Rectangle){ shape.x + border, shape.y, shape.width - 2 * border, border }, dark);

        // Left (start after top gap)
        DrawRectangleRec((Rectangle){ shape.x, shape.y + border, border, shape.height - border }, dark);

        // Right (start after top gap)
        DrawRectangleRec((Rectangle){ shape.x + shape.width - border, shape.y + border, border, shape.height - border }, light);

        // Bottom (full width)
        DrawRectangleRec((Rectangle){ shape.x, shape.y + shape.height - border, shape.width, border }, light);
    }
}

void GUI_DrawAdjustedTextEx(const char* text, Vector2 position, Color tint, float scale, EGUI_Font font)
{
    GUI_State *state        = GUI_CTX.state;
    GUI_FontSetup *setup    = GUI_GetFontSetup(font);
    Font font_asset         = GUI_GetFontAsset(font);
    float font_scaled       = (float)font_asset.baseSize * setup->scale * scale;
    Vector2 delta_scaled    = Vector2Scale(setup->delta, state->scale);
    Vector2 position_final  = Vector2Add(position, delta_scaled);
    position_final.x        = SnapFloat(position_final.x);
    position_final.y        = SnapFloat(position_final.y);

    if (setup->atlas.ready) {
        GUI_DrawFontAtlasText(&setup->atlas, text, position_final, tint, setup->scale * scale, setup->spacing);
        return;
    }

    DrawTextEx(font_asset, text, position_final, font_scaled, setup->spacing, tint);
}

Vector2 GUI_MeasureText(const char* text, EGUI_Font font, float scale)
{
    GUI_FontSetup* setup    = GUI_GetFontSetup(font);

    if (setup->atlas.ready) {
        return GUI_MeasureFontAtlasText(&setup->atlas, text, setup->scale * scale, setup->spacing);
    }

    Font font_asset         = GUI_GetFontAsset(font);
    float font_scaled       = (float)font_asset.baseSize * setup->scale * scale;
    return MeasureTextEx(font_asset, text, font_scaled, setup->spacing);
}

Vector2 GUI_MeasureAdjustedText(const char* text, EGUI_Font font)
{
    // Extract data
    GUI_State *state        = GUI_CTX.state;
    GUI_FontSetup* setup    = &GUI_GetSetup()->fonts[font];
    Vector2 text_measure    = GUI_MeasureText(text, font, state->scale);

    // Results (or statements)
    Vector2 result = {
        text_measure.x + setup->blink_delta.x * state->scale * setup->scale,
        text_measure.y + setup->blink_delta.y * state->scale * setup->scale
    };

    // Adjust
    Vector2 delta_scaled = Vector2Scale(setup->delta, state->scale);
    return Vector2Add(result, delta_scaled);
}
// < END DRAW PRIMITIVES

// > CURSOR
void GUI_DrawCursorFor(EGUI_Cursor cursor)
{
    GUI_CursorSetup* setup      = &GUI_CTX.setup->cursors[cursor];
    Vector2 mouse_current       = GUI_CTX.temp->cursor_current;
    Texture texture             = setup->texture;
    Vector2 delta_normalized    = setup->delta_normalized;
    float scale                 = setup->scale * GUI_CTX.state->scale;
    if (scale == 0) {
        return;
    }

    Vector2 mouse_shape = (Vector2) {
        mouse_current.x - ((float)texture.width * delta_normalized.x * scale),
        mouse_current.y - ((float)texture.height * delta_normalized.y * scale)
    };
    DrawTextureEx(texture, mouse_shape, 0, scale, ColorAlpha(WHITE, setup->alpha));
}

void GUI_DrawCursor(void)
{
    EGUI_Cursor cursor              = GUI_CTX.temp->cursor;
    GUI_CursorSetup* cursor_setup   = &GUI_CTX.setup->cursors[cursor];
    if (cursor_setup->additional_cursor != EGUI_Cursor_None) {
        GUI_DrawCursorFor(cursor_setup->additional_cursor);
    }
    GUI_DrawCursorFor(cursor);
}

// raylib [shapes] example - Draw a mouse trail (position history)
void GUI_DrawCursorTrail(void)
{
    GUI_CursorSetup *setup          = GUI_GetCursorSetup();
    Vector2 mouse                   = GUI_CTX.temp->cursor_current;
    float scale                     = setup->scale * GUI_CTX.state->scale;
    Vector2 delta_normalized        = setup->trail_delta_normalized;
    Vector2 delta                   = (Vector2) {
        .x = delta_normalized.x * (float)setup->texture.width * scale,
        .y = delta_normalized.y * (float)setup->texture.height * scale
    };

    // Shift all existing positions backward by one slot in the array
    // The last element (the oldest position) is dropped
    Vector2 *trail = GUI_CTX.temp->cursor_trail;
    for (int i = GUI_MAX_TRAIL - 1; i > 0; i--) {
        trail[i] = trail[i - 1];
    }
    trail[0] = Vector2Add(mouse, delta);

    for (int i = 0; i < GUI_MAX_TRAIL; i++) {
        // Ensure we skip drawing if the array hasn't been fully filled on startup
        if ((trail[i].x != 0.0f) || (trail[i].y != 0.0f))
        {
            #define TRAIL_ALPHA_MIN 0.001f
            #define TRAIL_ALPHA_MAX 0.05f
            float current_ratio = (float)(GUI_MAX_TRAIL - i) / GUI_MAX_TRAIL;
            float trail_alpha   = current_ratio * (TRAIL_ALPHA_MAX - TRAIL_ALPHA_MIN) + TRAIL_ALPHA_MIN;
            Color trail_color   = Fade(BLACK, trail_alpha);
            float trail_radius  = current_ratio * scale;

            DrawCircleV(Vector2AddValue(trail[i], -trail_radius), trail_radius, trail_color);
        }
    }
}
// < END CURSOR

// > ICONS
// Returns used texture_scale to draw the texture in the available height
float GUI_DrawIcon(Rectangle shape, Texture2D* texture2d, Color tint)
{
    GUI_Setup *setup    = GUI_CTX.setup;
    float texture_scale = shape.height / (float)texture2d->height;
    Vector2 position    = Vector2Add((Vector2) { shape.x, shape.y }, setup->icons.icon_delta);

    GUI_BeginControlScissor();
        DrawTextureEx(*texture2d, position, 0, texture_scale, tint);
    EndScissorMode();
    return texture_scale;
}

float GUI_Icon(Texture2D* texture2d, GUI_Pin pin, Color tint)
{
    Assert(pin.height > 0);
    if (texture2d == NULL) return 0;
    Rectangle shape = RectFromVector2(pin.position, pin.height, pin.height);
    return GUI_DrawIcon(shape, texture2d, tint);
}

bool GUI_IconButton(Texture2D* texture2d, GUI_Pin pin, Color tint)
{
    Rectangle shape = RectFromVector2(pin.position, pin.height, pin.height);
    GUI_BASE_CONTROL_ACTIVATED(shape);

    GUI_Theme *theme    = &GUI_CTX.setup->theme;
    float color_change  = theme->color_change;

    if (is_cursor_over)
        GUI_Icon(texture2d, pin, WHITE);
    else
        GUI_Icon(texture2d, pin, ColorBrightness(tint, -color_change));
    return is_active;
}
// < END ICONS

// > IMAGES
void GUI_Face(GUI_Pin pin)
{
    Vector2 position = pin.position;
    float height = pin.height;
    Rectangle shape = { position.x, position.y, height, height };

    position.x = shape.x;
    position.y = shape.y;
    Assert(height > 0);

    GUI_Icons *icons = GUI_GetIcons();
    Vector2 mouse = GUI_CTX.temp->cursor_current;

    // Center of the face
    Vector2 center = (Vector2){ position.x + height / 2.0f, position.y + height / 2.0f };

    // --- Distance-based color ---
    float dx = mouse.x - center.x;
    float dy = mouse.y - center.y;
    float dist = sqrtf(dx * dx + dy * dy);

    float max_dist = height * 4;

    // Clamp and normalizing
    float t = 1.0f - fminf(dist / max_dist, 1.0f);

    // Interpolation white - red
    Color color = (Color){
        255,
        (unsigned char)(255 * (1.0f - t)),
        (unsigned char)(255 * (1.0f - t)),
        255
    };
    float texture_scale = GUI_DrawIcon(shape, &icons->Face, color);
    Assert(texture_scale > 0);

    // Determine quadrant relative to center
    int px = 0, py = 0;
    if (mouse.x >= center.x) px = 1; // right
    if (mouse.y >= center.y) py = 1; // bottom

    // Position of pixel (2x2 area)
    // float pixel_size = 2.0f * texture_scale;
    Vector2 pixel_pos = (Vector2){
        position.x + (float)px * texture_scale,
        position.y + (float)py * texture_scale
    };

    DrawRectangleV(Vector2Add((Vector2){ 4 * texture_scale, 6 * texture_scale }, pixel_pos), (Vector2){ texture_scale, texture_scale }, WHITE);
    DrawRectangleV(Vector2Add((Vector2){ 10 * texture_scale, 6 * texture_scale }, pixel_pos), (Vector2){ texture_scale, texture_scale }, WHITE);
}

void GUI_Image(Texture2D texture, Rectangle shape)
{


    if (texture.id == 0) return;

    float tex_ratio = (float)texture.width / (float)texture.height;
    float dst_ratio = shape.width / shape.height;

    Rectangle src = { 0, 0, (float)texture.width, (float)texture.height };
    Rectangle dst = { 0 };

    if (dst_ratio > tex_ratio) {
        // limit height
        dst.height = shape.height;
        dst.width  = shape.height * tex_ratio;
        dst.x = shape.x + (shape.width - dst.width) * 0.5f;
        dst.y = shape.y;
    } else {
        // limit width
        dst.width  = shape.width;
        dst.height = shape.width / tex_ratio;
        dst.x = shape.x;
        dst.y = shape.y + (shape.height - dst.height) * 0.5f;
    }

    GUI_BeginControlScissor();
        DrawTexturePro(texture, src, dst, (Vector2){0,0}, 0.0f, WHITE);
    EndScissorMode();
}
// < END IMAGES

// > BUTTON
void GUI_DrawButton(
    GUI_Box box, const char *text, Texture2D *icon,
    EGUI_ControlStatus status)
{
    Rectangle shape                 = box.shape;
    GUI_State *state                = GUI_CTX.state;
    GUI_FontSetup *font_setup       = GUI_GetFontSetup(box.opt.font);
    GUI_Theme *theme                = &GUI_CTX.setup->theme;
    GUI_ThemeColors theme_colors    = GUI_GetThemeColors(box.opt.colors);

    float border        = font_setup->border;
    float scale         = state->scale;
    float color_change  = theme->color_change;
    float bg_alpha      = theme->bg_alpha;
    float icon_w        = icon != NULL ? GUI_GetIconWidthForShape(shape, border) : 0;

    Color bg_color =    status == EGUI_ControlStatus_Focused  ? theme_colors.bg_color_3 :
                        status == EGUI_ControlStatus_Collide  ? ColorBrightness(theme_colors.bg_color_2, color_change) :
                                                                theme_colors.bg_color_2;
    Color b_color_a =   status == EGUI_ControlStatus_Focused  ? theme_colors.bg_color_3:
                                                                theme_colors.bg_color_0;
    Color b_color_b =   theme_colors.bg_color_2;
    GUI_BeginControlScissor();
        DrawRectangleRec(shape,  ColorAlpha(bg_color, bg_alpha));
        GUI_DrawBorders(shape, b_color_a, b_color_b, border * scale, false);
    EndScissorMode();

    GUI_BeginInnerControlScissor(shape, border, scale);
        GUI_DrawAdjustedTextEx(text,
            (Vector2){ shape.x + icon_w + (border) * scale, shape.y + (border) * scale},
            theme_colors.tx_color_0, scale, box.opt.font);

    if (icon_w > 0) {
        GUI_Icon(icon, GUI_MakePin((Vector2) { shape.x + font_setup->border * state->scale, shape.y + font_setup->border * state->scale }, icon_w), WHITE);
    }
    EndScissorMode();
}

bool GUI_Button(
    GUI_Box box, const char* text, Texture2D* icon)
{
    Rectangle shape = box.shape;
    GUI_BASE_CONTROL_ACTIVATED(shape);

    EGUI_ControlStatus status   = EGUI_ControlStatus_Default;
    bool cursor_active          = is_cursor_over && IsMouseButtonDown(MOUSE_LEFT_BUTTON);

    if (is_cursor_over)  status = EGUI_ControlStatus_Collide;
    if (cursor_active)   status = EGUI_ControlStatus_Focused;
    GUI_DrawButton(box, text, icon, status);
    // TODO@dc: improve colors DrawDebugRect(shape, ColorAlpha(is_cursor_over? RED : BLUE, 0.2));
    return is_active;
}

bool GUI_ButtonMenu(
    GUI_Box box, const void* owner_id, const char* text, Texture2D* icon,
    void (*draw_function)(void))
{
    bool scrolled           = GetMouseWheelMove() != 0;
    bool is_open            = GUI_OverlayOpenedBy(owner_id);
    bool just_interacted    = GUI_Button(box, text, icon);
    if (just_interacted) {
        if (is_open == false) {
            GUI_OverlayOpenFor(owner_id);
        } else {
            GUI_OverlayClose();
        }
    }

    // Update condition
    is_open = GUI_OverlayOpenedBy(owner_id);

    // Update
    if (is_open) {
        if (scrolled) {
            GUI_OverlayClose();
        } else {
            // Set overlay call
            GUI_OverlaySetDrawCall(just_interacted, box.opt.colors, draw_function);
            GUI_OverlaySetOwnerShape(box.shape);
        }
    }

    // Update condition
    is_open = GUI_OverlayOpenedBy(owner_id);
    return is_open;
}

bool GUI_ButtonMenuContents(int x, int x_end, int start_row, EGUI_ThemeColor colors, GUI_MenuItems *items, Rectangle *final_shape)
{
    Assert(items != NULL);
    Assert(items->count > 0);
    Assert(items->selected_value != NULL);
    Assert(final_shape != NULL);

    int visible_rows = items->count - 1;
    if (visible_rows <= 0) {
        *final_shape = (Rectangle){ 0 };
        return false;
    }

    int selected_index = 0;
    for (int i = 0; i < items->count; i++) {
        if (items->elements[i].value == *items->selected_value) {
            selected_index = i;
            break;
        }
    }

    bool changed        = false;
    int final_row       = start_row + visible_rows - 1;
    *final_shape        = GUI_GridBetween(x, start_row, x_end, final_row);
    // Kept on the screen: above or beside its owner when it overflows
    Vector2 offset      = GUI_OverlayFitOffset(*final_shape);
    final_shape->x     += offset.x;
    final_shape->y     += offset.y;
    GUI_DrawShadow(*final_shape);
    if (GUI_OverlayWasJustEnabled() == false) {
        int draw_row = start_row;
        for (int item_index = 0; item_index < items->count; item_index++) {
            if (item_index == selected_index) continue;

            const GUI_MenuItem *item = &items->elements[item_index];
            Rectangle item_shape = GUI_GridBetween(x, draw_row, x_end, draw_row);
            item_shape.x += offset.x;
            item_shape.y += offset.y;
            if (GUI_Button(GUI_MakeBoxColor(item_shape, colors), item->label, GUI_GetIconTexture(item->icon))) {
                changed = *items->selected_value != item->value;
                *items->selected_value = item->value;
            }
            draw_row++;
        }
    }
    return changed;
}
// < END BUTTON

// > TEXT
void GUI_DrawText(
    GUI_Box box, const char* text)
{
    EGUI_Font font                  = box.opt.font;
    Rectangle shape                 = box.shape;
    GUI_State *state                = GUI_CTX.state;
    GUI_FontSetup *font_setup       = GUI_GetFontSetup(font);
    GUI_ThemeColors theme_colors    = GUI_GetThemeColors(box.opt.colors);

    float border    = font_setup->border;
    float scale     = state->scale;

    GUI_BeginControlScissor();
        GUI_DrawAdjustedTextEx(text,
            (Vector2){ shape.x + (border) * scale, shape.y + (border) * scale},
            theme_colors.tx_color_0, scale, font);
    EndScissorMode();
}

void GUI_Text(GUI_Box box, const char* text)
{
    GUI_DrawText(box, text);
}
// < END TEXT

// > INPUTS
// X of the caret at byte `offset`, relative to the inner left edge of the
// input (shape.x + border * scale). Drawing and hit testing both use it.
// It is measured from the start of the caret's line.
float GUI_InputCaretX(const char *buffer, int offset, EGUI_Font font)
{
    GUI_FontSetup *font_setup = GUI_GetFontSetup(font);
    float scale = GUI_CTX.state->scale;
    int line_start = offset;
    while (line_start > 0 && buffer[line_start - 1] != '\n') line_start--;
    return font_setup->blink_delta.x * scale
        + GUI_MeasureAdjustedText(TextSubtext(buffer, line_start, offset - line_start), font).x;
}

// Y of the caret at byte `offset`, relative to its first line: one line
// height (as the text is drawn) per newline before it.
float GUI_InputCaretY(const char *buffer, int offset, EGUI_Font font)
{
    float scale  = GUI_CTX.state->scale;
    float line_h = GUI_MeasureText("a\na", font, scale).y - GUI_MeasureText("a", font, scale).y;
    int   lines  = 0;
    for (int i = 0; i < offset && buffer[i] != '\0'; i++)
        if (buffer[i] == '\n') lines++;
    return lines * line_h;
}

// Horizontal scroll of a focused input with the caret at byte `caret`; the
// text is drawn shifted left by this amount. It keeps `scroll_x` (the scroll
// of the previous frame) while the caret stays `margin` (a fraction of the
// visible width) away from both edges. Past it, it scrolls until the caret is
// `target` away from that edge (`target` >= `margin`). It never scrolls
// further than the end of the text at 90%.
float GUI_InputScrollX(Rectangle shape, const char *buffer, int caret, float scroll_x, float margin, float target, EGUI_Font font)
{
    float end_right = 0.9f;
    float scale     = GUI_CTX.state->scale;
    float visible_w = shape.width - (2.0f * GUI_GetFontSetup(font)->border * scale)
                      - GUI_InputScrollbarW(shape, buffer, font);
    float caret_w   = GUI_GetFontSetup(font)->blink_size.x * scale;
    int   size      = StringSize(buffer);
    float caret_x   = GUI_InputCaretX(buffer, Clamp(caret, 0, size), font);
    float end_x     = 0.0f;     // End of the widest line
    for (int i = 0; i <= size; i++)
        if (i == size || buffer[i] == '\n')
            end_x = fmaxf(end_x, GUI_InputCaretX(buffer, i, font));

    // Right, with the whole caret inside
    if (caret_x + caret_w - scroll_x > visible_w * (1.0f - margin))
        scroll_x = caret_x + caret_w - visible_w * (1.0f - target);
    // Left
    else if (caret_x - scroll_x < visible_w * margin)
        scroll_x = caret_x - visible_w * target;

    if (scroll_x > end_x - visible_w * end_right)
        scroll_x = end_x - visible_w * end_right;
    if (scroll_x < 0) scroll_x = 0;
    return scroll_x;
}

// Vertical scroll of a focused multiline input with the caret at byte
// `caret`; the text is drawn shifted up by this amount. With `show_caret` it
// keeps `scroll_y` while the caret line is inside the input and scrolls just
// enough to show it otherwise (without it, as after the wheel, the caret may
// stay hidden). It never scrolls past the last line.
float GUI_InputScrollY(Rectangle shape, const char *buffer, int caret, float scroll_y, bool show_caret, EGUI_Font font)
{
    GUI_FontSetup *setup = GUI_GetFontSetup(font);
    float scale     = GUI_CTX.state->scale;
    float visible_h = shape.height - (2.0f * setup->border + setup->delta.y) * scale;
    float text_h    = GUI_MeasureText("a", font, scale).y;
    float caret_y   = GUI_InputCaretY(buffer, caret, font);
    float end_y     = GUI_InputCaretY(buffer, StringSize(buffer), font);

    if (show_caret && caret_y + text_h - scroll_y > visible_h)
        scroll_y = caret_y + text_h - visible_h;
    if (show_caret && caret_y < scroll_y)
        scroll_y = caret_y;
    if (scroll_y > end_y + text_h - visible_h)
        scroll_y = end_y + text_h - visible_h;
    if (scroll_y < 0) scroll_y = 0;
    return scroll_y;
}

// Width of the scrollbar of a multiline text taller than the input (drawn
// inside its right border), or 0 without it.
float GUI_InputScrollbarW(Rectangle shape, const char *buffer, EGUI_Font font)
{
    GUI_FontSetup *setup = GUI_GetFontSetup(font);
    float scale     = GUI_CTX.state->scale;
    float text_h    = GUI_MeasureText("a", font, scale).y;
    float end_y     = GUI_InputCaretY(buffer, StringSize(buffer), font);
    float visible_h = shape.height - (2.0f * setup->border + setup->delta.y) * scale;
    return end_y > 0 && end_y + text_h > visible_h ? setup->border * scale * 3 : 0.0f;
}

// Codepoint boundary of the first line of `buffer` whose caret is nearest to
// `x` (relative like GUI_InputCaretX). On a tie it keeps the left one.
int GUI_InputHitTest(const char *buffer, float x, EGUI_Font font)
{
    int   size      = StringSize(buffer);
    int   best      = 0;
    float best_dist = fabsf(GUI_InputCaretX(buffer, 0, font) - x);
    int   offset    = 0;
    while (offset < size && buffer[offset] != '\n') {
        offset = GUI_Utf8Next(buffer, size, offset);
        float dist = fabsf(GUI_InputCaretX(buffer, offset, font) - x);
        if (dist >= best_dist) break;   // Carets only move right
        best      = offset;
        best_dist = dist;
    }
    return best;
}

// Start of line `line` (0 is the first), or of the last line if there are
// fewer.
int GUI_InputLineAt(const char *buffer, int line)
{
    int start = 0;
    for (int i = 0; buffer[i] != '\0' && line > 0; i++) {
        if (buffer[i] == '\n') {
            start = i + 1;
            line--;
        }
    }
    return start;
}

// Codepoint boundary under the mouse, on the line under it, with the text
// drawn shifted left by `scroll_x` and up by `scroll_y`.
int GUI_InputHitTestMouse(Rectangle shape, const char *buffer, float scroll_x, float scroll_y, EGUI_Font font)
{
    GUI_FontSetup *setup = GUI_GetFontSetup(font);
    float scale     = GUI_CTX.state->scale;
    float mouse_x   = GUI_CTX.temp->cursor_current.x - (shape.x + setup->border * scale);
    float mouse_y   = GUI_CTX.temp->cursor_current.y - (shape.y + (setup->border + setup->delta.y) * scale);
    int   start     = GUI_InputLineAt(buffer, (int)fmaxf(0.0f, floorf((mouse_y + scroll_y) / GUI_InputCaretY("\n", 1, font))));
    return start + GUI_InputHitTest(buffer + start, mouse_x + scroll_x, font);
}

void GUI_DrawInput(
    GUI_Box box, char* buffer, int blink_cursor,
    EGUI_ControlStatus status, bool blink)
{
    Rectangle       shape           = box.shape;
    GUI_State       *state          = GUI_CTX.state;
    EGUI_Font       font            = box.opt.font;
    GUI_FontSetup   *font_setup     = GUI_GetFontSetup(font);
    GUI_Theme       *theme          = &GUI_CTX.setup->theme;
    GUI_ThemeColors theme_colors    = GUI_GetThemeColors(box.opt.colors);

    float border        = font_setup->border;
    float scale         = state->scale;
    float color_change  = theme->color_change;
    float bg_alpha      = theme->bg_alpha;

    GUI_BeginControlScissor();
        if (status == EGUI_ControlStatus_Default)
            DrawRectangleRec(shape, ColorAlpha(theme_colors.bg_color_1, bg_alpha));
        else if (status == EGUI_ControlStatus_Collide)
            DrawRectangleRec(shape, ColorAlpha(ColorBrightness(theme_colors.bg_color_1, color_change), bg_alpha));
        else if (status == EGUI_ControlStatus_Focused)
            DrawRectangleRec(shape, ColorAlpha(ColorBrightness(theme_colors.bg_color_1, -color_change), bg_alpha));

        if (status == EGUI_ControlStatus_Focused)
            GUI_DrawBorders(shape, ColorBrightness(theme_colors.bg_color_2, -color_change), ColorBrightness(theme_colors.bg_color_0, color_change), border * scale, false);
        else
            GUI_DrawBorders(shape, theme_colors.bg_color_2, theme_colors.bg_color_0, border * scale, false);
    EndScissorMode();

    // Scroll, kept by GUI_Input
    float scroll_x          = 0.0f;
    float scroll_y          = 0.0f;
    float caret_x           = 0.0f;
    // A multiline caret or selection covers one line of text, as drawn
    bool  multiline         = GUI_CTX.temp->focus_status.type == EGUI_Input_Multi;
    float line_h            = multiline ? GUI_MeasureText("a", font, scale).y : font_setup->blink_size.y * scale;
    float line_top          = shape.y + (border + (multiline ? font_setup->delta.y : font_setup->blink_delta.y)) * scale;
    if (status == EGUI_ControlStatus_Focused) {
        int text_size   = StringSize(buffer);
        int cursor_idx  = Clamp(blink_cursor, 0, text_size);
        caret_x         = GUI_InputCaretX(buffer, cursor_idx, font);
        scroll_x        = GUI_CTX.temp->focus_status.scroll_x;
        scroll_y        = GUI_CTX.temp->focus_status.scroll_y;
        line_top       -= scroll_y;
    }

    GUI_BeginInnerControlScissor(shape, border, scale);
        // Selection of the focused input, behind the text: one rectangle per
        // line, with the width of a space for a selected newline
        if (status == EGUI_ControlStatus_Focused) {
            int text_size   = StringSize(buffer);
            int anchor      = Clamp(GUI_CTX.temp->focus_status.select_anchor, 0, text_size);
            int cursor_idx  = Clamp(blink_cursor, 0, text_size);
            int end         = IntMax(anchor, cursor_idx);
            for (int start = IntMin(anchor, cursor_idx); start < end; ) {
                int   line_end  = start;
                while (line_end < end && buffer[line_end] != '\n') line_end++;
                float start_x   = GUI_InputCaretX(buffer, start, font);
                float end_x     = GUI_InputCaretX(buffer, line_end, font);
                if (line_end < end)
                    end_x += GUI_MeasureText(" ", font, scale).x;
                DrawRectangleRec((Rectangle){
                    shape.x + border * scale + start_x - scroll_x,
                    line_top + GUI_InputCaretY(buffer, start, font),
                    end_x - start_x,
                    line_h
                }, ColorBrightness(theme_colors.bg_color_1, -0.5f));
                start = line_end + 1;
            }
        }

        GUI_DrawAdjustedTextEx(buffer,
            (Vector2) {
                shape.x + (border) * scale - scroll_x,
                shape.y + (border) * scale - scroll_y
            }, theme_colors.tx_color_0, scale, font);


        if (status == EGUI_ControlStatus_Focused && blink) {
            DrawRectangleRec((Rectangle){
                shape.x + border * scale + caret_x - scroll_x,
                line_top + GUI_InputCaretY(buffer, blink_cursor, font),
                font_setup->blink_size.x * scale,
                line_h
            }, ColorAlpha(theme_colors.tx_color_0, font_setup->blink_alpha));
        }
    EndScissorMode();

    // Scrollbar of a multiline text taller than the input, like the one of
    // the windows
    float text_h    = GUI_MeasureText("a", font, scale).y;
    float end_y     = GUI_InputCaretY(buffer, StringSize(buffer), font);
    float visible_h = shape.height - (2.0f * border + font_setup->delta.y) * scale;
    if (GUI_InputScrollbarW(shape, buffer, font) > 0) {
        Rectangle track = {
            shape.x + shape.width - border * scale * 4,
            shape.y + border * scale,
            border * scale * 3,
            shape.height - border * scale * 2
        };
        GUI_BeginControlScissor();
            DrawRectangleRec(track, theme_colors.bg_color_2);
            DrawRectangleRec((Rectangle){
                track.x + border * scale,
                track.y + scroll_y / (end_y + text_h) * track.height,
                border * scale,
                visible_h / (end_y + text_h) * track.height
            }, theme_colors.tx_color_0);
        EndScissorMode();
    }
}

// Whether an input of `type` takes `codepoint` (typed or pasted). A float
// takes a single dot: `has_dot` tells whether the text keeps one.
bool GUI_InputAccepts(EGUI_InputType type, int codepoint, bool has_dot)
{
    switch (type) {
    case EGUI_Input_Text:
        return GUI_Utf8IsLatin1Printable(codepoint);
    case EGUI_Input_Int:
        return codepoint >= '0' && codepoint <= '9';
    case EGUI_Input_Float:
        return (codepoint >= '0' && codepoint <= '9') || (codepoint == '.' && !has_dot);
    case EGUI_Input_Multi:
        return GUI_Utf8IsLatin1Printable(codepoint) || codepoint == '\n';
    }
    return false;
}

void GUI_Input(
    GUI_Box box, void *owner, char *buffer, int buffer_size,
    EGUI_InputType type)
{
    Rectangle shape = box.shape;
    Assert(buffer != NULL);
    Assert(buffer_size > 0);

    bool was_focused = GUI_CTX.temp->control_focus_last == owner;
    GUI_BASE_CONTROL_FOCUSED(owner, shape)

    // Cursor
    if (is_cursor_over) {
        GUI_CTX.temp->cursor = EGUI_Cursor_Text;
    }

    // Focus status
    GUI_FocusStatus *focus_status   = &GUI_CTX.temp->focus_status;
    void            *last_buffer    = focus_status->last_buffer;
    const float     blink_speed     = 0.5f;
    float           blink_timer     = focus_status->blink_timer;
    bool            blink_state     = focus_status->blink_state;
    int             blink_cursor    = focus_status->blink_cursor;
    int             select_anchor   = focus_status->select_anchor;
    bool            select_dragging = focus_status->select_dragging;
    bool            shift           = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    bool            ctrl            = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);

    // Font type
    EGUI_Font font         = box.opt.font;
    // TODO@dc: Improve
    if (font < 0 || font >= EGUI_Font_Count) {
        font = GUI_GetFont();
    }

    // A multiline input whose text is taller than it takes the wheel before
    // its window. Without focus, the wheel gives it the focus as a click
    // there does, and scrolls it this frame
    bool wheel_child = type == EGUI_Input_Multi && is_cursor_over &&
                       GUI_InputScrollbarW(shape, buffer, font) > 0;
    if (wheel_child)
        GUI_CTX.temp->window_wheel_child = true;
    if (wheel_child && GetMouseWheelMove() != 0.0f && !is_focused) {
        GUI_CTX.temp->control_focus_ptr = owner;
        is_focused                      = true;
        just_focused                    = true;
    }

    // Gain focus
    if (just_focused) {
        // Activate blink cursor
        blink_state = true;
        blink_timer = 0;

        // Re-locate cursor
        if (last_buffer != buffer) {
            blink_cursor = 0;
        }
        last_buffer = buffer;

        // Only a focused input was drawn with scroll
        if (!was_focused) {
            focus_status->scroll_x = 0;
            focus_status->scroll_y = 0;
        }
        blink_cursor    = GUI_InputHitTestMouse(shape, buffer, focus_status->scroll_x, focus_status->scroll_y, font);

        // A double click selects the word
        bool double_click = was_focused && GUI_IsDoubleClick();
        if (double_click) {
            GUI_TextWordAt(buffer, StringSize(buffer), blink_cursor, &select_anchor, &blink_cursor);
        // Shift+click extends the selection of the focused input
        } else if (!(was_focused && shift)) {
            select_anchor = blink_cursor;
        }
        select_dragging = !double_click;
    }

    // Focused
    if (is_focused) {
        int text_size   = StringSize(buffer);
        blink_cursor    = GUI_Utf8Floor(buffer, text_size, blink_cursor);
        select_anchor   = GUI_Utf8Floor(buffer, text_size, select_anchor);
        int size_start  = text_size;

        // Drag to select, also just outside the input
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT))
            select_dragging = false;
        // Only when the mouse moves or is outside: text scrolled under a
        // still mouse is not selected
        Vector2 mouse       = GUI_CTX.temp->cursor_current;
        Vector2 mouse_last  = GUI_CTX.temp->cursor_last;
        float   inner_left  = shape.x + GUI_GetFontSetup(font)->border * GUI_CTX.state->scale;
        float   inner_right = shape.x + shape.width - GUI_GetFontSetup(font)->border * GUI_CTX.state->scale;
        bool    mouse_moved = mouse.x != mouse_last.x || mouse.y != mouse_last.y;
        float   inner_top   = shape.y + GUI_GetFontSetup(font)->border * GUI_CTX.state->scale;
        float   inner_bot   = shape.y + shape.height - GUI_GetFontSetup(font)->border * GUI_CTX.state->scale;
        bool    outside     = mouse.x < inner_left || mouse.x > inner_right || mouse.y < inner_top || mouse.y > inner_bot;
        if (select_dragging && !just_focused && (mouse_moved || outside))
            blink_cursor = GUI_InputHitTestMouse(shape, buffer, focus_status->scroll_x, focus_status->scroll_y, font);

        // Handle text input
        int key = GetCharPressed();
        while (key > 0) {
            // Special cases
            //
            if (type == EGUI_Input_Int || type == EGUI_Input_Float) {
                if (key == '-') {
                    // Remove minus
                    if (buffer[0] == '-') {
                        GUI_TextErase(buffer, buffer_size, 0, 1);
                        blink_cursor--;
                        if (blink_cursor < 0) blink_cursor = 0;
                    // Add minus
                    } else {
                        if (GUI_TextInsert(buffer, buffer_size, 0, "-", 1) > 0)
                            blink_cursor++;
                    }
                    text_size = StringSize(buffer);

                    // Already handled, skip.
                    key = GetCharPressed();
                    continue;
                }
            }

            // Default cases; a valid character replaces the selection
            int  select_start   = IntMin(select_anchor, blink_cursor);
            int  select_end     = IntMax(select_anchor, blink_cursor);
            bool has_dot        = memchr(buffer, '.', select_start) != NULL ||
                                  strchr(buffer + select_end, '.') != NULL;

            if (GUI_InputAccepts(type, key, has_dot)) {
                int typed_size = 0;
                const char *typed = CodepointToUTF8(key, &typed_size);
                blink_cursor  = GUI_TextReplace(buffer, buffer_size, select_start, select_end, typed, typed_size);
                select_anchor = blink_cursor;
                text_size = StringSize(buffer);
            }
            key = GetCharPressed();
        }

        // Enter starts a new line, over the selection
        if (type == EGUI_Input_Multi && IsKeyEnterPressed()) {
            blink_cursor  = GUI_TextReplace(buffer, buffer_size,
                IntMin(select_anchor, blink_cursor), IntMax(select_anchor, blink_cursor), "\n", 1);
            select_anchor = blink_cursor;
            text_size = StringSize(buffer);
        }

        // Erase the selection, or else the codepoint before (Backspace) or
        // after (Delete) the caret
        bool selected = select_anchor != blink_cursor;
        if (IsKeyPressed(KEY_BACKSPACE) && (selected || blink_cursor > 0)) {
            int start = selected ? IntMin(select_anchor, blink_cursor) : GUI_Utf8Prev(buffer, text_size, blink_cursor);
            blink_cursor  = GUI_TextErase(buffer, buffer_size, start, IntMax(select_anchor, blink_cursor));
            select_anchor = blink_cursor;
            text_size = StringSize(buffer);
            selected  = false;
        }
        if (IsKeyPressed(KEY_DELETE) && (selected || blink_cursor < text_size)) {
            int end = selected ? IntMax(select_anchor, blink_cursor) : GUI_Utf8Next(buffer, text_size, blink_cursor);
            blink_cursor  = GUI_TextErase(buffer, buffer_size, IntMin(select_anchor, blink_cursor), end);
            select_anchor = blink_cursor;
            text_size = StringSize(buffer);
        }

        // Clipboard: Ctrl+C copies the selection and Ctrl+X cuts it; Ctrl+V
        // replaces it with the characters the input accepts, until one does
        // not fit
        if (ctrl && (IsKeyPressed(KEY_C) || IsKeyPressed(KEY_X)) && select_anchor != blink_cursor) {
            int  start      = IntMin(select_anchor, blink_cursor);
            int  end        = IntMax(select_anchor, blink_cursor);
            char end_byte   = buffer[end];
            buffer[end] = '\0';
            SetClipboardText(buffer + start);
            buffer[end] = end_byte;
            if (IsKeyPressed(KEY_X)) {
                blink_cursor  = GUI_TextErase(buffer, buffer_size, start, end);
                select_anchor = blink_cursor;
                text_size = StringSize(buffer);
            }
        }
        const char *clipboard = ctrl && IsKeyPressed(KEY_V) ? GetClipboardText() : NULL;
        if (clipboard != NULL) {
            blink_cursor = GUI_TextErase(buffer, buffer_size,
                IntMin(select_anchor, blink_cursor), IntMax(select_anchor, blink_cursor));
            for (int i = 0; clipboard[i] != '\0'; ) {
                int codepoint_size  = 0;
                int codepoint       = GetCodepointNext(clipboard + i, &codepoint_size);
                i += codepoint_size;
                if (!GUI_InputAccepts(type, codepoint, strchr(buffer, '.') != NULL))
                    continue;
                int pasted_size = 0;
                const char *pasted = CodepointToUTF8(codepoint, &pasted_size);
                int next = GUI_TextInsert(buffer, buffer_size, blink_cursor, pasted, pasted_size);
                if (next == blink_cursor)
                    break;
                blink_cursor = next;
            }
            select_anchor = blink_cursor;
            text_size = StringSize(buffer);
        }

        // Cursor movement, one codepoint at a time or one word with Ctrl.
        // Shift extends the selection; without it an arrow collapses the
        // selection to its side.
        int  select_start   = IntMin(select_anchor, blink_cursor);
        int  select_end     = IntMax(select_anchor, blink_cursor);
        bool collapse       = select_start != select_end && !shift;
        bool moved          = false;
        if (IsKeyPressed(KEY_LEFT)) {
            blink_cursor =  collapse    ? select_start :
                            ctrl        ? GUI_TextWordPrev(buffer, text_size, blink_cursor) :
                                          GUI_Utf8Prev(buffer, text_size, blink_cursor);
            moved = true;
        }
        if (IsKeyPressed(KEY_RIGHT)) {
            blink_cursor =  collapse    ? select_end :
                            ctrl        ? GUI_TextWordNext(buffer, text_size, blink_cursor) :
                                          GUI_Utf8Next(buffer, text_size, blink_cursor);
            moved = true;
        }
        // Up/Down (one line) and PageUp/PageDown (the lines that fit in the
        // input): the nearest caret to multi_goal_x on that line, or the start or
        // end of the text past the first or last line
        bool up       = IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_PAGE_UP);
        bool down     = IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_PAGE_DOWN);
        bool vertical = type == EGUI_Input_Multi && (up || down);
        if (vertical) {
            if (focus_status->multi_goal_x <= 0)
                focus_status->multi_goal_x = GUI_InputCaretX(buffer, blink_cursor, font);
            float line_h    = GUI_InputCaretY("\n", 1, font);
            float inner_h   = shape.height - 2.0f * GUI_GetFontSetup(font)->border * GUI_CTX.state->scale;
            int   steps     = IsKeyPressed(KEY_PAGE_UP) || IsKeyPressed(KEY_PAGE_DOWN) ? IntMax(1, (int)(inner_h / line_h)) : 1;
            int   line      = 0, last_line = 0;
            for (int i = 0; i < text_size; i++)
                if (buffer[i] == '\n') { last_line++; if (i < blink_cursor) line++; }
            line += up ? -steps : steps;
            int next = GUI_InputLineAt(buffer, line);
            blink_cursor = line < 0         ? 0 :
                           line > last_line ? text_size :
                           next + GUI_InputHitTest(buffer + next, focus_status->multi_goal_x, font);
            moved = true;
        }
        // Home/End: start/end of the caret's line, or of the text with Ctrl
        if (IsKeyPressed(KEY_HOME)) {
            while (blink_cursor > 0 && !(buffer[blink_cursor - 1] == '\n' && !ctrl)) blink_cursor--;
            moved = true;
        }
        if (IsKeyPressed(KEY_END)) {
            while (blink_cursor < text_size && !(buffer[blink_cursor] == '\n' && !ctrl)) blink_cursor++;
            moved = true;
        }
        // Editing or moving without Shift clears the selection
        if (text_size != size_start || (moved && !shift))
            select_anchor = blink_cursor;
        // Select all
        if (ctrl && IsKeyPressed(KEY_A)) {
            select_anchor = 0;
            blink_cursor  = text_size;
            moved = true;
        }
        // Any other caret move or edit forgets the x of Up/Down
        if (!vertical && (blink_cursor != focus_status->blink_cursor || text_size != size_start || just_focused))
            focus_status->multi_goal_x = 0;
        // Keep the caret visible, with a margin of 10% when it moved or the
        // text changed. A click there brings the caret to 30%, so clicking
        // near an edge shows more text. Otherwise (idle frames, resizing) it
        // only has to be inside the input, so the text does not move by itself.
        bool  changed   = blink_cursor != focus_status->blink_cursor || text_size != size_start;
        float margin    = changed ? 0.1f : 0.0f;
        float target    = changed && just_focused ? 0.3f : margin;
        focus_status->scroll_x = GUI_InputScrollX(shape, buffer, blink_cursor, focus_status->scroll_x, margin, target, font);
        // The wheel scrolls a multiline input under the mouse; the caret
        // is kept visible only when it moved or the text changed
        // (only when the text is taller than the input)
        bool  scrolls   = type == EGUI_Input_Multi && is_cursor_over &&
                          GUI_InputScrollbarW(shape, buffer, font) > 0;
        float wheel     = scrolls ? GetMouseWheelMove() : 0.0f;
        focus_status->scroll_y = type == EGUI_Input_Multi ?
            GUI_InputScrollY(shape, buffer, blink_cursor, focus_status->scroll_y - wheel * GUI_SCROLL_SPEED, changed || just_focused, font) : 0.0f;

        // Show the caret right after it moves
        if (moved) {
            blink_state = true;
            blink_timer = 0;
        }

        // Blink update
        if (blink_state)
            blink_timer += GetFrameTime();
        else
            blink_timer -= GetFrameTime();
        // Blink loop
        if (blink_timer > blink_speed)
            blink_state = 0;
        if (blink_timer < 0)
            blink_state = 1;
    }

    EGUI_ControlStatus status =
        is_focused      ? EGUI_ControlStatus_Focused :
        is_cursor_over ? EGUI_ControlStatus_Collide :
                          EGUI_ControlStatus_Default;

    focus_status->last_buffer              = last_buffer;
    focus_status->blink_timer              = blink_timer;
    focus_status->blink_state              = blink_state;
    focus_status->blink_cursor             = blink_cursor;
    focus_status->select_anchor            = select_anchor;
    focus_status->select_dragging          = select_dragging;
    if (is_focused)
        focus_status->type                 = type;

    GUI_DrawInput(box, buffer, blink_cursor, status, blink_state);
}

void GUI_Float(GUI_Box box, float *value, float min, float max)
{
    static char buf_default[256] = {0};
    static char buf_focused[256] = {0};
    GUI_BASE_CONTROL_FOCUSED(value, box.shape)

    if (just_focused) {
        snprintf(buf_focused, sizeof(buf_focused), "%.6g", (double)*value);
    } else {
        snprintf(buf_default, sizeof(buf_default), "%.6g", (double)*value);
    }
    char *buf = is_focused ? buf_focused : buf_default;

    GUI_Input(box, value, buf,
        sizeof(buf_default) /* Intentionally not using buf */,
        EGUI_Input_Float);

    if (is_focused) {
        float parsed;
        if (ParseFloatStrict(buf, &parsed)) {
            *value = Clamp(parsed, min, max);
        }
    }
}
// < END INPUTS


// > CHECK
void GUI_DrawCheck(
    GUI_Box box, bool value, const char *on_txt, const char *off_txt,
    EGUI_ControlStatus status)
{
    Rectangle       shape           = box.shape;
    GUI_State       *state          = GUI_CTX.state;
    EGUI_Font       font            = box.opt.font;
    GUI_FontSetup   *font_setup     = GUI_GetFontSetup(font);
    GUI_Theme       *theme          = &GUI_CTX.setup->theme;
    GUI_ThemeColors theme_colors    = GUI_GetThemeColors(box.opt.colors);

    float border        = font_setup->border;
    float scale         = state->scale;
    float color_change  = theme->color_change;
    float bg_alpha      = theme->bg_alpha;

    Color tx = value ? theme_colors.tx_color_0 : theme_colors.bg_color_0;
    Color bg = value ? theme_colors.bg_color_3 : theme_colors.bg_color_2;
    Color b1 = value ? theme_colors.bg_color_2 : theme_colors.bg_color_0;
    Color b2 = value ? theme_colors.bg_color_0 : theme_colors.bg_color_2;

    GUI_BeginControlScissor();
        if (status == EGUI_ControlStatus_Default)
            DrawRectangleRec(shape, ColorAlpha(bg, bg_alpha));
        else if (status == EGUI_ControlStatus_Collide)
            DrawRectangleRec(shape, ColorAlpha(ColorBrightness(bg, color_change), bg_alpha));
        else if (status == EGUI_ControlStatus_Focused)
            DrawRectangleRec(shape, ColorAlpha(ColorBrightness(bg, -color_change), bg_alpha));

        if (status == EGUI_ControlStatus_Focused)
            GUI_DrawBorders(shape, ColorBrightness(b1, -color_change), ColorBrightness(b2, color_change), border * scale, false);
        else
            GUI_DrawBorders(shape, b1, b2, border * scale, false);
    EndScissorMode();

    GUI_BeginInnerControlScissor(shape, border, scale);
        GUI_DrawAdjustedTextEx(value ? on_txt : off_txt,
            (Vector2){ shape.x + (border) * scale, shape.y + (border) * scale},
            tx, scale, font);
    EndScissorMode();
}

void GUI_Check(
    GUI_Box box, bool *value, const char *on_txt, const char *off_txt)
{
    Rectangle shape = box.shape;

    GUI_BASE_CONTROL_FOCUSED(value, shape)

    // Focused
    if (is_focused) {
        if (is_cursor_active) {
            // Toggle checkbox
            *value = !(*value);
        }
    }

    EGUI_ControlStatus status =
        is_focused      ? EGUI_ControlStatus_Focused :
        is_cursor_over ? EGUI_ControlStatus_Collide :
                          EGUI_ControlStatus_Default;
    GUI_DrawCheck(box, *value, on_txt, off_txt, status);
}
// < END CHECK

#endif
