// X11 window states raylib does not expose (kept apart: Xlib and raylib headers clash).
#ifndef X11WIN_H
#define X11WIN_H

#include <stdbool.h>
#include "viewport.h"

// Fullscreen over the monitors whose desktop rectangles are given (Xinerama monitors with the
// same geometry): covers panels and stays above them while active. False when the editor's
// window is not an X11 window or no monitor matches.
bool X11Win_SpanFullscreen(const View_Rect *monitors, int count);
// Leaves that fullscreen state (no-op when it was not set).
void X11Win_LeaveFullscreen(void);

#endif
