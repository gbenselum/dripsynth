// The window on a Mac: a view inside the host's, whose layer shows the picture.
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "window.h"

#if __has_include(<Cocoa/Cocoa.h>)
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#else
#include "mac/declarations.h" // for building on another system, which has no Mac headers
#endif

const char *const WINDOW_TYPE = "NSView";

// Every plugin in a host shares one list of class names, so this one is long.
@interface DripSynthEditorView_1 : NSView {
@public
    Editor *editor;
    NSTimer *timer;
    NSTrackingArea *area;
    CGColorSpaceRef space;
    int cursor;
}
- (void)tick:(NSTimer *)t;
@end

struct Pane {
    DripSynthEditorView_1 *view;
};

double window_seconds(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) * 1e-9; }

static void let_go(void *info, const void *data, size_t size) {
    (void)info, (void)size;
    free((void *)data);
}

static void point(DripSynthEditorView_1 *v, int kind, NSEvent *e, double delta) {
    if (!v->editor) return;
    NSPoint at = [v convertPoint:[e locationInWindow] fromView:nil];
    NSRect box = [v bounds];
    int fine = ([e modifierFlags] & (NSEventModifierFlagShift | NSEventModifierFlagCommand)) != 0;
    editor_pointer(v->editor, kind, at.x / box.size.width, 1 - at.y / box.size.height, delta, fine);
}

@implementation DripSynthEditorView_1

- (void)show {
    Picture p = editor_picture(editor);
    if (!p.pixels) return;
    // The screen keeps a picture after we hand it over, and we draw on, so it gets a copy.
    size_t size = (size_t)p.width * (size_t)p.height * 4;
    void *copy = malloc(size);
    if (!copy) return;
    memcpy(copy, p.pixels, size);
    CGDataProviderRef data = CGDataProviderCreateWithData(NULL, copy, size, let_go);
    CGImageRef image = CGImageCreate((size_t)p.width, (size_t)p.height, 8, 32, (size_t)p.width * 4, space, (CGBitmapInfo)kCGImageAlphaNoneSkipLast, data, NULL, false, kCGRenderingIntentDefault);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [[self layer] setContents:(id)image];
    [CATransaction commit];
    CGImageRelease(image);
    CGDataProviderRelease(data);
}

- (void)tick:(NSTimer *)t {
    (void)t;
    if (editor && editor_tick(editor).count > 0) [self show];
}

- (void)measure {
    NSWindow *w = [self window];
    if (editor && w) editor_density(editor, [w backingScaleFactor]);
}
- (void)viewDidMoveToWindow { [self measure]; }
- (void)viewDidChangeBackingProperties { [self measure]; }

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (area) {
        [self removeTrackingArea:area];
        [area release];
    }
    area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                        options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
                                          owner:self
                                       userInfo:nil];
    [self addTrackingArea:area];
}

- (BOOL)acceptsFirstMouse:(NSEvent *)e { (void)e; return YES; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (void)mouseDown:(NSEvent *)e { point(self, POINTER_DOWN, e, 0); }
- (void)mouseUp:(NSEvent *)e { point(self, POINTER_UP, e, 0); }
- (void)mouseMoved:(NSEvent *)e { point(self, POINTER_MOVE, e, 0); }
- (void)mouseDragged:(NSEvent *)e { point(self, POINTER_MOVE, e, 0); }
- (void)mouseEntered:(NSEvent *)e { point(self, POINTER_MOVE, e, 0); }
- (void)mouseExited:(NSEvent *)e {
    (void)e;
    [[NSCursor arrowCursor] set];
    cursor = 0;
    if (editor && [NSEvent pressedMouseButtons] == 0) editor_pointer(editor, POINTER_MOVE, -1, -1, 0, 0);
}
- (void)scrollWheel:(NSEvent *)e {
    // A wheel counts lines, a trackpad counts points.
    double by = [e scrollingDeltaY] * ([e hasPreciseScrollingDeltas] ? 2 : 30);
    if (by != 0) point(self, POINTER_WHEEL, e, -by);
}

- (void)dealloc {
    [area release];
    CGColorSpaceRelease(space);
    [super dealloc];
}

@end

Pane *window_open(Editor *editor, void *parent, void *run_loop, int width, int height) {
    (void)run_loop;
    Pane *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    DripSynthEditorView_1 *v = [[DripSynthEditorView_1 alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
    v->editor = editor;
    v->space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    [v setLayer:[CALayer layer]];
    [v setWantsLayer:YES];
    w->view = v;
    [(NSView *)parent addSubview:v];
    v->timer = [[NSTimer timerWithTimeInterval:1.0 / 60 target:v selector:@selector(tick:) userInfo:nil repeats:YES] retain];
    // The common modes keep it going while a menu is open or a knob is held.
    [[NSRunLoop mainRunLoop] addTimer:v->timer forMode:NSRunLoopCommonModes];
    return w;
}

void window_close(Pane *w) {
    DripSynthEditorView_1 *v = w->view;
    [v->timer invalidate];
    [v->timer release];
    v->editor = NULL;
    [v removeFromSuperview];
    [v release];
    free(w);
}

void window_resize(Pane *w, int width, int height) { [w->view setFrameSize:NSMakeSize(width, height)]; }

void window_cursor(Pane *w, int cursor) {
    if (cursor == w->view->cursor) return;
    w->view->cursor = cursor;
    [cursor == 1 ? [NSCursor pointingHandCursor] : cursor == 2 ? [NSCursor closedHandCursor] : [NSCursor arrowCursor] set];
}
