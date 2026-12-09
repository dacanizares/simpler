#pragma once
#ifndef IDE_SYNTAX_HL
 #include "__core.h"
 #include "_grid.h"
#endif


// > SUBMODULE: OVERLAY
// > INDEX
GUI_Overlay     GUI_MakeOverlay(void);
void            GUI_DrawOverlay(void);
bool            GUI_OverlayOpenedBy(const void* owner_id);
bool            GUI_OverlayWasJustEnabled(void);
EGUI_ThemeColor GUI_OverlayColors(void);
void            GUI_OverlayClose(void);
void            GUI_OverlayOpenFor(const void* id);
void            GUI_OverlaySetDrawCall(bool just_enabled, EGUI_ThemeColor colors, void (*draw_function)(void));
void            GUI_OverlaySetFinalShape(Rectangle shape);
void            GUI_OverlaySetOwnerShape(Rectangle shape);
Vector2         GUI_OverlayFitOffset(Rectangle shape);
bool            GUI_OverlayIsDrawing(void);
void            GUI_BeginOverlay(bool force_overflow, bool restore_grid);
void            GUI_EndOverlay(Rectangle final_shape);

// > IMPLEMENTATION
#ifdef IMPLEMENT_ALL
GUI_Overlay GUI_MakeOverlay(void)
{
    GUI_Overlay overlay = {
        .id_ptr             = NULL,
        .draw_state         = { .opt = { .colors = EGUI_ThemeColor_Gray, .font = EGUI_Font_Default }, .grid = GUI_MakeGrid() },
        .colors             = EGUI_ThemeColor_Gray,
        .just_enabled       = false,
        .final_shape        = (Rectangle){0,0,0,0},
        .owner_shape        = (Rectangle){0,0,0,0},
        .is_drawing         = false,
        .function           = NULL,
    };
    return overlay;
}

// Draws the pending overlay (a dropdown list) now, in the current layer.
// Layers are the drawing order, a design decision:
// - GUI_AfterWindowContents calls it after each window: a dropdown opened in
//   a window is drawn with that window, so a window in front covers it.
// - Controls outside the windows go after GUI_UpdateAndDrawWindows, so they
//   are drawn over the windows (as a top bar); GUI_EndDraw calls it last, so
//   an overlay they open is drawn over everything.
// - The application can call it between its own layers for more of them.
// Controls drawn before GUI_UpdateAndDrawWindows are covered by the windows,
// and so is an overlay they open.
void GUI_DrawOverlay(void)
{
    GUI_Overlay *overlay    = &GUI_CTX.temp->overlay;
    bool is_enabled         = overlay->function != NULL && overlay->id_ptr != NULL;

    if (is_enabled) {
        // Draw call
        overlay->function();
        overlay->function = NULL;

        #if DEV_DEBUG_GUI_OVERLAY == 1
        DrawDebugRect(overlay->final_shape, RED);
        #endif
    }
}

bool GUI_OverlayOpenedBy(const void* owner_id)
{
    return GUI_CTX.temp->overlay.id_ptr == owner_id;
}

bool GUI_OverlayWasJustEnabled(void)
{
    return GUI_CTX.temp->overlay.just_enabled;
}

EGUI_ThemeColor GUI_OverlayColors(void)
{
    return GUI_CTX.temp->overlay.colors;
}

void GUI_OverlayClose(void)
{
    GUI_CTX.temp->overlay = GUI_MakeOverlay();
}

void GUI_OverlayOpenFor(const void* id)
{
    Assert(id != NULL);
    GUI_CTX.temp->overlay.id_ptr            = id;
}

void GUI_OverlaySetDrawCall(bool just_enabled, EGUI_ThemeColor colors, void (*draw_function)(void))
{
    GUI_CTX.temp->overlay.draw_state       = GUI_GetDrawState();
    GUI_CTX.temp->overlay.just_enabled     = just_enabled;
    GUI_CTX.temp->overlay.colors           = colors;
    GUI_CTX.temp->overlay.function         = draw_function;
    GUI_CTX.temp->overlay.owner_shape      = (Rectangle){0,0,0,0};   // GUI_ButtonMenu sets it after this
}

void GUI_OverlaySetFinalShape(Rectangle shape)
{
    Assert(GUI_CTX.temp->overlay.id_ptr != NULL);
    Rectangle final_shape = (Rectangle) {
        .x      = shape.x,
        .y      = shape.y,
        .width  = shape.width,
        .height = shape.height
    };

    GUI_CTX.temp->overlay.final_shape = final_shape;
}

void GUI_OverlaySetOwnerShape(Rectangle shape)
{
    GUI_CTX.temp->overlay.owner_shape = shape;
}

// Offset that keeps `shape` (an overlay placed below its owner) on the screen:
// above the owner when it overflows the bottom and fits there (else it stays
// below), and shifted left or right when it overflows a side.
Vector2 GUI_OverlayFitOffset(Rectangle shape)
{
    Rectangle owner     = GUI_CTX.temp->overlay.owner_shape;
    Rectangle limits    = GetScreenRect();
    Vector2 offset      = { 0.0f, 0.0f };

    float above_y       = owner.y - shape.height;
    bool overflows      = shape.y + shape.height > limits.y + limits.height;
    bool fits_above     = owner.height > 0 && above_y >= limits.y;
    if (overflows && fits_above) {
        offset.y = above_y - shape.y;
    }

    float right         = limits.x + limits.width;
    if (shape.x + shape.width > right) {
        offset.x = right - (shape.x + shape.width);
    }
    if (shape.x + offset.x < limits.x) {
        offset.x = limits.x - shape.x;
    }
    return offset;
}

bool GUI_OverlayIsDrawing(void)
{
    return GUI_CTX.temp->overlay.is_drawing;
}

void GUI_BeginOverlay(bool force_overflow, bool restore_grid)
{
    GUI_Overlay *overlay    = &GUI_CTX.temp->overlay;
    // Prepare state: the style where it was opened, and its grid or the screen's
    GUI_SetDrawState(overlay->draw_state);
    if (!restore_grid) {
        GUI_GridResetForScreen();
    }
    GUI_CTX.temp->grid.force_overflow = force_overflow;
    // Begin is drawing
    GUI_CTX.temp->overlay.is_drawing = true;
}

void GUI_EndOverlay(Rectangle final_shape)
{
    bool interacted     = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    bool interactable   = GUI_OverlayWasJustEnabled() == false;
    if (interacted && interactable) {
        GUI_OverlayClose();
    } else {
        GUI_OverlaySetFinalShape(final_shape);
        #if DEV_DEBUG_GUI_OVERLAY
            DrawDebugRect(final_shape, RED);
        #endif
    }
    // End drawing
    GUI_CTX.temp->overlay.is_drawing = false;
}
#endif
