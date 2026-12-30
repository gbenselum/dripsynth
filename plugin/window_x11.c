// The window on Linux: an X11 child of the host's window, woken by the host's own loop.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "vst3_c_api.h"
#include "window.h"

const char *const WINDOW_TYPE = "X11EmbedWindowID";

struct Pane {
    // The host's loop calls these two when something arrives and every 16 ms.
    Steinberg_Linux_IEventHandlerVtbl *events;
    Steinberg_Linux_ITimerHandlerVtbl *timer;
    Steinberg_Linux_IRunLoop *loop;
    Editor *editor;
    Display *display;
    XID xid;
    GC gc;
    Cursor cursors[3];
    XImage *image;
    uint32_t *pixels; // the picture with red and blue swapped, as X wants it
    int room, cursor;
    int width, height;
};

double window_seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static void paint(Pane *w, Picture p) {
    if (!p.pixels) return;
    if (!w->image || w->image->width != p.width || w->image->height != p.height) {
        if (w->image) {
            w->image->data = NULL;
            XDestroyImage(w->image);
            w->image = NULL;
        }
        if (w->room < p.width * p.height) {
            uint32_t *more = realloc(w->pixels, (size_t)p.width * (size_t)p.height * 4);
            if (!more) return;
            w->pixels = more;
            w->room = p.width * p.height;
        }
        int screen = DefaultScreen(w->display);
        w->image = XCreateImage(w->display, DefaultVisual(w->display, screen), (unsigned)DefaultDepth(w->display, screen), ZPixmap, 0, (char *)w->pixels, (unsigned)p.width, (unsigned)p.height, 32, p.width * 4);
        if (!w->image) return;
    }
    for (int i = 0; i < p.count; i++) {
        const int32_t *r = p.rects + i * 4;
        int x1 = r[0] + r[2] > p.width ? p.width : r[0] + r[2];
        int y1 = r[1] + r[3] > p.height ? p.height : r[1] + r[3];
        if (x1 <= r[0] || y1 <= r[1]) continue;
        for (int y = r[1]; y < y1; y++) {
            const uint32_t *in = p.pixels + (size_t)y * (size_t)p.width;
            uint32_t *out = w->pixels + (size_t)y * (size_t)p.width;
            for (int x = r[0]; x < x1; x++) {
                uint32_t c = in[x];
                out[x] = (c & 0xFF00FF00) | (c & 0xFF) << 16 | (c >> 16 & 0xFF);
            }
        }
        XPutImage(w->display, w->xid, w->gc, w->image, r[0], r[1], r[0], r[1], (unsigned)(x1 - r[0]), (unsigned)(y1 - r[1]));
    }
    XFlush(w->display);
}

static void drain(Pane *w) {
    while (XPending(w->display)) {
        XEvent e;
        XNextEvent(w->display, &e);
        double x = (double)e.xbutton.x / w->width, y = (double)e.xbutton.y / w->height;
        int fine = (e.xbutton.state & (ShiftMask | ControlMask)) != 0;
        switch (e.type) {
            case Expose:
                if (e.xexpose.count == 0) paint(w, editor_picture(w->editor));
                break;
            case MotionNotify:
                // Only the newest place matters.
                if (XEventsQueued(w->display, QueuedAlready)) {
                    XEvent next;
                    XPeekEvent(w->display, &next);
                    if (next.type == MotionNotify) break;
                }
                editor_pointer(w->editor, POINTER_MOVE, x, y, 0, fine);
                break;
            case ButtonPress:
                if (e.xbutton.button == Button1) editor_pointer(w->editor, POINTER_DOWN, x, y, 0, fine);
                if (e.xbutton.button == Button4) editor_pointer(w->editor, POINTER_WHEEL, x, y, -100, fine);
                if (e.xbutton.button == Button5) editor_pointer(w->editor, POINTER_WHEEL, x, y, 100, fine);
                break;
            case ButtonRelease:
                if (e.xbutton.button == Button1) editor_pointer(w->editor, POINTER_UP, x, y, 0, fine);
                break;
            case LeaveNotify:
                if (!(e.xcrossing.state & Button1Mask)) editor_pointer(w->editor, POINTER_MOVE, -1, -1, 0, 0);
                break;
        }
    }
}

// The host never keeps these handlers longer than the window, so there is nothing to count.
static Steinberg_uint32 SMTG_STDMETHODCALLTYPE one(void *p) { (void)p; return 1; }

static Steinberg_tresult SMTG_STDMETHODCALLTYPE events_query(void *p, const Steinberg_TUID iid, void **out) {
    int mine = memcmp(iid, Steinberg_FUnknown_iid, 16) == 0 || memcmp(iid, Steinberg_Linux_IEventHandler_iid, 16) == 0;
    *out = mine ? p : NULL;
    return mine ? Steinberg_kResultOk : Steinberg_kNoInterface;
}
static void SMTG_STDMETHODCALLTYPE events_ready(void *p, Steinberg_Linux_FileDescriptor fd) {
    (void)fd;
    drain((Pane *)((char *)p - offsetof(Pane, events)));
}
static Steinberg_Linux_IEventHandlerVtbl EVENTS = {events_query, one, one, events_ready};

static Steinberg_tresult SMTG_STDMETHODCALLTYPE timer_query(void *p, const Steinberg_TUID iid, void **out) {
    int mine = memcmp(iid, Steinberg_FUnknown_iid, 16) == 0 || memcmp(iid, Steinberg_Linux_ITimerHandler_iid, 16) == 0;
    *out = mine ? p : NULL;
    return mine ? Steinberg_kResultOk : Steinberg_kNoInterface;
}
static void SMTG_STDMETHODCALLTYPE timer_tick(void *p) {
    Pane *w = (Pane *)((char *)p - offsetof(Pane, timer));
    drain(w);
    paint(w, editor_tick(w->editor));
}
static Steinberg_Linux_ITimerHandlerVtbl TIMER = {timer_query, one, one, timer_tick};

Pane *window_open(Editor *editor, void *parent, void *run_loop, int width, int height) {
    if (!run_loop) return NULL; // without the host's loop nothing would ever move
    Steinberg_Linux_IRunLoop *loop = run_loop;
    Pane *w = calloc(1, sizeof *w);
    Display *display = w ? XOpenDisplay(NULL) : NULL;
    if (!display || DefaultDepth(display, DefaultScreen(display)) < 24) {
        if (display) XCloseDisplay(display);
        loop->lpVtbl->release(loop);
        free(w);
        return NULL;
    }
    w->events = &EVENTS;
    w->timer = &TIMER;
    w->loop = loop;
    w->editor = editor;
    w->display = display;
    w->width = width;
    w->height = height;
    w->xid = XCreateSimpleWindow(display, (XID)(uintptr_t)parent, 0, 0, (unsigned)width, (unsigned)height, 0, 0, 0);
    XSetWindowBackgroundPixmap(display, w->xid, None); // no flash of black between sizes
    XSelectInput(display, w->xid, ExposureMask | PointerMotionMask | ButtonPressMask | ButtonReleaseMask | LeaveWindowMask);
    long embed[2] = {0, 1};
    Atom info = XInternAtom(display, "_XEMBED_INFO", False);
    XChangeProperty(display, w->xid, info, info, 32, PropModeReplace, (unsigned char *)embed, 2);
    w->gc = XCreateGC(display, w->xid, 0, NULL);
    w->cursors[0] = XCreateFontCursor(display, XC_left_ptr);
    w->cursors[1] = XCreateFontCursor(display, XC_hand2);
    w->cursors[2] = XCreateFontCursor(display, XC_fleur);
    XMapWindow(display, w->xid);
    XFlush(display);
    loop->lpVtbl->registerEventHandler(loop, (Steinberg_Linux_IEventHandler *)&w->events, ConnectionNumber(display));
    loop->lpVtbl->registerTimer(loop, (Steinberg_Linux_ITimerHandler *)&w->timer, 16);
    return w;
}

void window_close(Pane *w) {
    w->loop->lpVtbl->unregisterEventHandler(w->loop, (Steinberg_Linux_IEventHandler *)&w->events);
    w->loop->lpVtbl->unregisterTimer(w->loop, (Steinberg_Linux_ITimerHandler *)&w->timer);
    w->loop->lpVtbl->release(w->loop);
    if (w->image) {
        w->image->data = NULL;
        XDestroyImage(w->image);
    }
    for (int i = 0; i < 3; i++) XFreeCursor(w->display, w->cursors[i]);
    XFreeGC(w->display, w->gc);
    XDestroyWindow(w->display, w->xid);
    XCloseDisplay(w->display);
    free(w->pixels);
    free(w);
}

void window_resize(Pane *w, int width, int height) {
    w->width = width;
    w->height = height;
    XResizeWindow(w->display, w->xid, (unsigned)width, (unsigned)height);
    XFlush(w->display);
}

void window_cursor(Pane *w, int cursor) {
    if (cursor == w->cursor || cursor < 0 || cursor > 2) return;
    w->cursor = cursor;
    XDefineCursor(w->display, w->xid, w->cursors[cursor]);
}
