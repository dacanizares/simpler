#include "x11win.h"

#include <math.h>
#include <stdlib.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xinerama.h>

static struct {
    Display *display;
    Window  window;
    bool    fullscreen;
} X11;

// > WINDOW
// The editor's top-level window: the client whose _NET_WM_PID is this process.
static Window FindOwnWindow(Display *display)
{
    Atom client_list = XInternAtom(display, "_NET_CLIENT_LIST", False);
    Atom wm_pid      = XInternAtom(display, "_NET_WM_PID", False);
    Atom type;
    int format;
    unsigned long count = 0, after = 0;
    unsigned char *data = NULL;
    Window found = 0;
    if (XGetWindowProperty(display, DefaultRootWindow(display), client_list, 0, 4096, False, XA_WINDOW,
                           &type, &format, &count, &after, &data) != Success) return 0;
    for (unsigned long i = 0; i < count && found == 0; i++) {
        Window candidate = ((Window *)data)[i];
        unsigned char *pid = NULL;
        unsigned long pid_count = 0;
        if (XGetWindowProperty(display, candidate, wm_pid, 0, 1, False, XA_CARDINAL,
                               &type, &format, &pid_count, &after, &pid) == Success && pid_count == 1 &&
            *(unsigned long *)pid == (unsigned long)getpid()) found = candidate;
        if (pid != NULL) XFree(pid);
    }
    if (data != NULL) XFree(data);
    return found;
}

static bool Connect(void)
{
    if (X11.display == NULL) X11.display = XOpenDisplay(NULL);
    if (X11.display == NULL) return false;
    if (X11.window == 0) X11.window = FindOwnWindow(X11.display);
    return X11.window != 0;
}

static void SendMessage(const char *type, long a0, long a1, long a2, long a3, long a4)
{
    XEvent event = { 0 };
    event.xclient.type         = ClientMessage;
    event.xclient.window       = X11.window;
    event.xclient.message_type = XInternAtom(X11.display, type, False);
    event.xclient.format       = 32;
    event.xclient.data.l[0] = a0;
    event.xclient.data.l[1] = a1;
    event.xclient.data.l[2] = a2;
    event.xclient.data.l[3] = a3;
    event.xclient.data.l[4] = a4;
    XSendEvent(X11.display, DefaultRootWindow(X11.display), False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
}
// < WINDOW

// > FULLSCREEN
static bool SameRect(const XineramaScreenInfo *screen, View_Rect rect)
{
    return fabsf((float)screen->x_org - rect.x) < 0.5f && fabsf((float)screen->y_org - rect.y) < 0.5f &&
           fabsf((float)screen->width - rect.width) < 0.5f && fabsf((float)screen->height - rect.height) < 0.5f;
}

bool X11Win_SpanFullscreen(const View_Rect *monitors, int count)
{
    if (!Connect()) return false;
    int screen_count = 0;
    XineramaScreenInfo *screens = XineramaQueryScreens(X11.display, &screen_count);
    if (screens == NULL) return false;
    // The window manager spans the bounding box of the top, bottom, left and right monitors.
    int top = -1, bottom = -1, left = -1, right = -1;
    for (int i = 0; i < screen_count; i++) {
        bool used = false;
        for (int m = 0; m < count && !used; m++) used = SameRect(&screens[i], monitors[m]);
        if (!used) continue;
        if (top < 0    || screens[i].y_org < screens[top].y_org) top = i;
        if (bottom < 0 || screens[i].y_org + screens[i].height > screens[bottom].y_org + screens[bottom].height) bottom = i;
        if (left < 0   || screens[i].x_org < screens[left].x_org) left = i;
        if (right < 0  || screens[i].x_org + screens[i].width > screens[right].x_org + screens[right].width) right = i;
    }
    XFree(screens);
    if (top < 0) return false;
    SendMessage("_NET_WM_FULLSCREEN_MONITORS", top, bottom, left, right, 1);
    SendMessage("_NET_WM_STATE", 1, (long)XInternAtom(X11.display, "_NET_WM_STATE_FULLSCREEN", False), 0, 1, 0);
    XFlush(X11.display);
    X11.fullscreen = true;
    return true;
}

void X11Win_LeaveFullscreen(void)
{
    if (!X11.fullscreen || !Connect()) return;
    SendMessage("_NET_WM_STATE", 0, (long)XInternAtom(X11.display, "_NET_WM_STATE_FULLSCREEN", False), 0, 1, 0);
    XFlush(X11.display);
    X11.fullscreen = false;
}
// < FULLSCREEN
