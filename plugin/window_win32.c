// The window on Windows: a child of the host's window with its own 60 Hz timer.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <stdlib.h>

#include "window.h"

const char *const WINDOW_TYPE = "HWND";

struct Pane {
    Editor *editor;
    HWND hwnd;
    HCURSOR cursors[3];
    int cursor, width, height;
    BOOL held, watching;
};

#ifdef __MINGW32__
int _fltused = 1; // Blood objects expect Microsoft's runtime, where this says that floats are used
#endif

static const wchar_t CLASS_NAME[] = L"drip.editor";
static int class_users;

double window_seconds(void) {
    LARGE_INTEGER now, rate;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&rate);
    return (double)now.QuadPart / (double)rate.QuadPart;
}

static void paint(HDC dc, Picture p) {
    if (!p.pixels) return;
    // Naming the masks lets Windows take the pixels as they are, red first.
    struct { BITMAPINFOHEADER head; DWORD masks[3]; } info = {
        {sizeof(BITMAPINFOHEADER), p.width, -p.height, 1, 32, BI_BITFIELDS, 0, 0, 0, 0, 0},
        {0x000000FF, 0x0000FF00, 0x00FF0000},
    };
    for (int i = 0; i < p.count; i++) {
        const int32_t *r = p.rects + i * 4;
        int w = r[0] + r[2] > p.width ? p.width - r[0] : r[2];
        int h = r[1] + r[3] > p.height ? p.height - r[1] : r[3];
        if (w <= 0 || h <= 0) continue;
        // Hand over only the rows that changed, so the source always starts at its own top.
        info.head.biHeight = -h;
        SetDIBitsToDevice(dc, r[0], r[1], (DWORD)w, (DWORD)h, r[0], 0, 0, (UINT)h, p.pixels + (size_t)r[1] * (size_t)p.width, (BITMAPINFO *)&info, DIB_RGB_COLORS);
    }
}

static void point(Pane *w, int kind, int x, int y, double delta) {
    int fine = (GetKeyState(VK_SHIFT) | GetKeyState(VK_CONTROL)) < 0;
    editor_pointer(w->editor, kind, (double)x / w->width, (double)y / w->height, delta, fine);
}

static LRESULT CALLBACK handle(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    Pane *w = (Pane *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!w) return DefWindowProcW(hwnd, message, wp, lp);
    switch (message) {
        case WM_TIMER: {
            HDC dc = GetDC(hwnd);
            paint(dc, editor_tick(w->editor));
            ReleaseDC(hwnd, dc);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps;
            paint(BeginPaint(hwnd, &ps), editor_picture(w->editor));
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_MOUSEMOVE:
            if (!w->watching) {
                TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, hwnd, 0};
                w->watching = TrackMouseEvent(&t);
            }
            point(w, POINTER_MOVE, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), 0);
            return 0;
        case WM_MOUSELEAVE:
            w->watching = FALSE;
            if (!w->held) editor_pointer(w->editor, POINTER_MOVE, -1, -1, 0, 0);
            return 0;
        case WM_LBUTTONDOWN:
            w->held = TRUE;
            SetCapture(hwnd);
            point(w, POINTER_DOWN, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), 0);
            return 0;
        case WM_LBUTTONUP:
            w->held = FALSE;
            point(w, POINTER_UP, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), 0);
            ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            if (w->held) {
                w->held = FALSE;
                editor_blur(w->editor);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &at);
            point(w, POINTER_WHEEL, at.x, at.y, -GET_WHEEL_DELTA_WPARAM(wp) * 100.0 / WHEEL_DELTA);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) != HTCLIENT) break;
            SetCursor(w->cursors[w->cursor]);
            return TRUE;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

static HINSTANCE module(void) {
    HMODULE m = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(void *)&class_users, &m);
    return m;
}

Pane *window_open(Editor *editor, void *parent, void *run_loop, int width, int height) {
    (void)run_loop;
    Pane *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    if (class_users++ == 0) {
        WNDCLASSW c = {0};
        c.lpfnWndProc = handle;
        c.hInstance = module();
        c.lpszClassName = CLASS_NAME;
        RegisterClassW(&c);
    }
    w->editor = editor;
    w->width = width;
    w->height = height;
    w->cursors[0] = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    w->cursors[1] = LoadCursorW(NULL, (LPCWSTR)IDC_HAND);
    w->cursors[2] = LoadCursorW(NULL, (LPCWSTR)IDC_SIZEALL);
    w->hwnd = CreateWindowExW(0, CLASS_NAME, L"drip", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, width, height, (HWND)parent, NULL, module(), NULL);
    if (!w->hwnd) {
        if (--class_users == 0) UnregisterClassW(CLASS_NAME, module());
        free(w);
        return NULL;
    }
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, (LONG_PTR)w);
    SetTimer(w->hwnd, 1, 15, NULL);
    ShowWindow(w->hwnd, SW_SHOWNA);
    return w;
}

void window_close(Pane *w) {
    KillTimer(w->hwnd, 1);
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, 0);
    DestroyWindow(w->hwnd);
    if (--class_users == 0) UnregisterClassW(CLASS_NAME, module());
    free(w);
}

void window_resize(Pane *w, int width, int height) {
    w->width = width;
    w->height = height;
    MoveWindow(w->hwnd, 0, 0, width, height, TRUE);
}

void window_cursor(Pane *w, int cursor) {
    if (cursor == w->cursor || cursor < 0 || cursor > 2) return;
    w->cursor = cursor;
    POINT at;
    if (GetCursorPos(&at) && WindowFromPoint(at) == w->hwnd) SetCursor(w->cursors[cursor]);
}
