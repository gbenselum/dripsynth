// The plugin's picture in a host's window. drip.c draws it; one window_*.c per system shows it.
#ifndef DRIP_WINDOW_H
#define DRIP_WINDOW_H

#include <stdint.h>

typedef struct Editor Editor;
typedef struct Pane Pane;

typedef struct Picture {
    const uint32_t *pixels; // one 0xAABBGGRR per pixel, no gaps between rows
    int width, height;
    const int32_t *rects; // x, y, width and height of each part that changed
    int count;
} Picture;

// Each system's file has these.
Pane *window_open(Editor *editor, void *parent, void *run_loop, int width, int height);
void window_close(Pane *w);
void window_resize(Pane *w, int width, int height);
void window_cursor(Pane *w, int cursor); // 0 arrow, 1 finger, 2 grabbing hand
double window_seconds(void);
extern const char *const WINDOW_TYPE;

// drip.c has these. Places are fractions of the window's width and height.
void editor_pointer(Editor *e, int kind, double x, double y, double delta, int fine);
void editor_blur(Editor *e);
Picture editor_tick(Editor *e);            // draws the next frame, about 60 times a second
Picture editor_picture(const Editor *e);   // the last frame again, all of it
void editor_density(Editor *e, double pixels_per_unit);

enum { POINTER_MOVE, POINTER_DOWN, POINTER_UP, POINTER_DOUBLE, POINTER_WHEEL };

#endif
