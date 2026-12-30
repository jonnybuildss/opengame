#include "windows_internal.h"
#include "gl_context.h"
#include <windowsx.h>

struct OgWindow {
    HWND hwnd;
    OgInput input;
    int width, height;
    int fb_width, fb_height; /* cached software frame */
    int ui_width, ui_height; /* last presented frame, including OpenGL */
    uint32_t *frame;
    bool capture_requested, captured, raw;
    bool fullscreen;
    LONG_PTR saved_style;
    WINDOWPLACEMENT saved_placement;
    bool have_mouse;
    int last_x, last_y;
    bool have_absolute;
    LONG abs_x, abs_y;
    WCHAR high_surrogate;
    int wheel_remainder;
    HWND gl_hwnd; /* covers this window while OpenGL draws */
    HDC gl_dc;
    HGLRC gl;
    struct OgWindow *next;
};

void ogp_window_pointer(OgWindow *w, int x, int y) {
    if (w->captured) return;
    w->input.mouse_x = x;
    w->input.mouse_y = y;
}

static OgWindow *windows;
static const wchar_t class_name[] = L"OpenGamePlatformWindow";

static int map_key(WPARAM vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return (int)vk;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return '0' + (int)(vk - VK_NUMPAD0);
    if (vk >= VK_F1 && vk <= VK_F12) return OG_KEY_F1 + (int)(vk - VK_F1);
    switch (vk) {
    case VK_SPACE: return OG_KEY_SPACE;
    case VK_ESCAPE: return OG_KEY_ESCAPE;
    case VK_RETURN: return OG_KEY_ENTER;
    case VK_BACK: return OG_KEY_BACKSPACE;
    case VK_TAB: return OG_KEY_TAB;
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return OG_KEY_SHIFT;
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return OG_KEY_CTRL;
    case VK_LEFT: return OG_KEY_LEFT;
    case VK_RIGHT: return OG_KEY_RIGHT;
    case VK_UP: return OG_KEY_UP;
    case VK_DOWN: return OG_KEY_DOWN;
    case VK_DELETE: return OG_KEY_DELETE;
    case VK_HOME: return OG_KEY_HOME;
    case VK_END: return OG_KEY_END;
    case VK_OEM_1: return ';';
    case VK_OEM_PLUS: return '=';
    case VK_OEM_COMMA: return ',';
    case VK_OEM_MINUS: return '-';
    case VK_OEM_PERIOD: return '.';
    case VK_OEM_2: return '/';
    case VK_OEM_3: return '`';
    case VK_OEM_4: return '[';
    case VK_OEM_5: return '\\';
    case VK_OEM_6: return ']';
    case VK_OEM_7: return '\'';
    default: return 0;
    }
}

static void update_size(OgWindow *w) {
    RECT r;
    if (GetClientRect(w->hwnd, &r)) {
        w->width = r.right - r.left;
        w->height = r.bottom - r.top;
        if (w->gl_hwnd)
            SetWindowPos(w->gl_hwnd, NULL, 0, 0, w->width, w->height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static void clip_cursor(OgWindow *w) {
    RECT r;
    if (!GetClientRect(w->hwnd, &r)) return;
    POINT center = {(r.right - r.left) / 2, (r.bottom - r.top) / 2};
    ClientToScreen(w->hwnd, &center);
    RECT clip = {center.x, center.y, center.x + 1, center.y + 1};
    ClipCursor(&clip);
    SetCursorPos(center.x, center.y);
}

static void apply_capture(OgWindow *w, bool active) {
    if (active == w->captured) return;
    if (active) {
        RAWINPUTDEVICE dev = {0x01, 0x02, 0, w->hwnd};
        w->raw = RegisterRawInputDevices(&dev, 1, sizeof(dev)) != FALSE;
        w->have_absolute = false;
        w->captured = true;
        SetCapture(w->hwnd);
        clip_cursor(w);
        SetCursor(NULL);
    } else {
        w->captured = false;
        if (w->raw) {
            RAWINPUTDEVICE dev = {0x01, 0x02, RIDEV_REMOVE, NULL};
            RegisterRawInputDevices(&dev, 1, sizeof(dev));
            w->raw = false;
        }
        ClipCursor(NULL);
        if (GetCapture() == w->hwnd) ReleaseCapture();
        SetCursor(LoadCursorW(NULL, IDC_ARROW));
        w->have_mouse = false;
    }
}

static void draw(OgWindow *w, HDC dc, const uint32_t *pixels, int width, int height) {
    if (!pixels || width <= 0 || height <= 0 || w->width <= 0 || w->height <= 0) return;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, 0, 0, w->width, w->height, 0, 0, width, height,
                  pixels, &bi, DIB_RGB_COLORS, SRCCOPY);
}

static void mouse_position(OgWindow *w, int x, int y) {
    if (!w->captured) {
        if (w->have_mouse) {
            w->input.mouse_dx += (float)(x - w->last_x);
            w->input.mouse_dy += (float)(y - w->last_y);
        }
        ogp_window_pointer(w, x, y);
    } else if (!w->raw) {
        int cx = w->width / 2, cy = w->height / 2;
        w->input.mouse_dx += (float)(x - cx);
        w->input.mouse_dy += (float)(y - cy);
        if (x != cx || y != cy) clip_cursor(w);
    }
    w->last_x = x;
    w->last_y = y;
    w->have_mouse = true;
}

static void raw_input(OgWindow *w, LPARAM lp) {
    RAWINPUT ri;
    UINT size = sizeof(ri);
    UINT got = GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER));
    if (got == (UINT)-1 || got < sizeof(RAWINPUTHEADER) || ri.header.dwType != RIM_TYPEMOUSE) return;
    if (!w->captured || !w->raw) return;
    const RAWMOUSE *m = &ri.data.mouse;
    if (m->usFlags & MOUSE_MOVE_ABSOLUTE) {
        if (w->have_absolute) {
            /* Absolute raw input uses normalized coordinates in the range 0..65535. */
            bool virtual_desktop = (m->usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
            int sw = GetSystemMetrics(virtual_desktop ? SM_CXVIRTUALSCREEN : SM_CXSCREEN);
            int sh = GetSystemMetrics(virtual_desktop ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
            w->input.mouse_dx += (float)(m->lLastX - w->abs_x) * (float)sw / 65535.0f;
            w->input.mouse_dy += (float)(m->lLastY - w->abs_y) * (float)sh / 65535.0f;
        }
        w->abs_x = m->lLastX;
        w->abs_y = m->lLastY;
        w->have_absolute = true;
    } else {
        w->input.mouse_dx += (float)m->lLastX;
        w->input.mouse_dy += (float)m->lLastY;
    }
}

static void mouse_button(OgWindow *w, int button, bool down, LPARAM lp) {
    ogp_window_pointer(w, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
    ogp_input_button(&w->input, button, down);
    if (!w->captured) {
        bool any = w->input.mouse_down[0] || w->input.mouse_down[1] || w->input.mouse_down[2];
        if (any) SetCapture(w->hwnd);
        else if (GetCapture() == w->hwnd) ReleaseCapture();
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    OgWindow *w;
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        w = (OgWindow *)cs->lpCreateParams;
        w->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
    } else {
        w = (OgWindow *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (!w) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CLOSE:
        w->input.quit = true;
        return 0;
    case WM_DESTROY:
        w->input.quit = true;
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        w->hwnd = NULL;
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc) {
            if (w->frame) draw(w, dc, w->frame, w->fb_width, w->fb_height);
            else FillRect(dc, &ps.rcPaint, (HBRUSH)GetStockObject(BLACK_BRUSH));
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        update_size(w);
        if (w->captured) clip_cursor(w);
        return 0;
    case WM_MOVE:
        if (w->captured) clip_cursor(w);
        return 0;
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        if (!w->fullscreen && r)
            SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETFOCUS:
        ogp_input_focus(&w->input, true);
        if (w->capture_requested) apply_capture(w, true);
        return 0;
    case WM_KILLFOCUS:
        apply_capture(w, false);
        ogp_input_focus(&w->input, false);
        w->high_surrogate = 0;
        w->have_mouse = false;
        return 0;
    case WM_CAPTURECHANGED:
        if (w->captured && (HWND)lp != hwnd) {
            /* Another window took capture; release ours. */
            w->captured = false;
            if (w->raw) {
                RAWINPUTDEVICE dev = {0x01, 0x02, RIDEV_REMOVE, NULL};
                RegisterRawInputDevices(&dev, 1, sizeof(dev));
                w->raw = false;
            }
            ClipCursor(NULL);
            w->capture_requested = false;
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(w->captured ? NULL : LoadCursorW(NULL, IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP: {
        bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        int key = map_key(wp);
        ogp_input_key(&w->input, key, down);
        if (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) {
            /* Preserve system shortcuts such as Alt+F4. */
            if (wp == VK_F4 || wp == VK_SPACE) break;
            return 0;
        }
        return 0;
    }
    case WM_SYSCHAR:
        return 0;
    case WM_CHAR: {
        WCHAR c = (WCHAR)wp;
        if (c >= 0xd800 && c <= 0xdbff) {
            w->high_surrogate = c;
        } else if (c >= 0xdc00 && c <= 0xdfff) {
            if (w->high_surrogate) {
                uint32_t cp = 0x10000u + (((uint32_t)w->high_surrogate - 0xd800u) << 10) + ((uint32_t)c - 0xdc00u);
                ogp_input_codepoint(&w->input, cp);
            }
            w->high_surrogate = 0;
        } else {
            w->high_surrogate = 0;
            ogp_input_codepoint(&w->input, c);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        mouse_position(w, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_INPUT:
        raw_input(w, lp);
        break;
    case WM_LBUTTONDOWN: mouse_button(w, 0, true, lp); return 0;
    case WM_LBUTTONUP: mouse_button(w, 0, false, lp); return 0;
    case WM_RBUTTONDOWN: mouse_button(w, 1, true, lp); return 0;
    case WM_RBUTTONUP: mouse_button(w, 1, false, lp); return 0;
    case WM_MBUTTONDOWN: mouse_button(w, 2, true, lp); return 0;
    case WM_MBUTTONUP: mouse_button(w, 2, false, lp); return 0;
    case WM_MOUSEWHEEL:
        w->wheel_remainder += GET_WHEEL_DELTA_WPARAM(wp);
        w->input.wheel += w->wheel_remainder / WHEEL_DELTA;
        w->wheel_remainder %= WHEEL_DELTA;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

OgWindow *og_window_create(const char *title, int width, int height, bool shown) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) return NULL;
    wchar_t *wt = ogw_wide(title ? title : "opengame");
    if (!wt) return NULL;
    OgWindow *w = og_calloc(1, sizeof(*w));
    if (!w) { og_free(wt); return NULL; }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.lpszClassName = class_name;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        og_free(wt); og_free(w); return NULL;
    }

    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT r = {0, 0, width, height};
    AdjustWindowRectEx(&r, style, FALSE, 0);
    HWND hwnd = CreateWindowExW(0, class_name, wt, style, CW_USEDEFAULT, CW_USEDEFAULT,
                                r.right - r.left, r.bottom - r.top, NULL, NULL, instance, w);
    og_free(wt);
    if (!hwnd) { og_free(w); return NULL; }

    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi) {
        RECT adjusted = {0, 0, width, height};
        if (AdjustWindowRectExForDpi(&adjusted, style, FALSE, 0, dpi))
            SetWindowPos(hwnd, NULL, 0, 0, adjusted.right - adjusted.left, adjusted.bottom - adjusted.top,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    RECT wr;
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) && GetWindowRect(hwnd, &wr)) {
        int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
        int aw = mi.rcWork.right - mi.rcWork.left, ah = mi.rcWork.bottom - mi.rcWork.top;
        if (ww > aw || wh > ah) {
            ww = OG_MIN(ww, aw);
            wh = OG_MIN(wh, ah);
            SetWindowPos(hwnd, NULL, mi.rcWork.left + (aw - ww) / 2, mi.rcWork.top + (ah - wh) / 2,
                         ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    w->next = windows;
    windows = w;
    if (shown) {
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
    }
    update_size(w);
    w->input.focused = GetFocus() == hwnd;
    return w;
}

void og_window_destroy(OgWindow *w) {
    if (!w) return;
    og_window_gl_destroy(w);
    if (w->hwnd) {
        apply_capture(w, false);
        if (GetCapture() == w->hwnd) ReleaseCapture();
        DestroyWindow(w->hwnd);
    }
    for (OgWindow **p = &windows; *p; p = &(*p)->next) {
        if (*p == w) { *p = w->next; break; }
    }
    og_free(w->frame);
    og_free(w);
}

void og_window_poll(OgWindow *w, OgInput *input) {
    if (!w) return;
    ogp_input_begin(&w->input);
    MSG msg;
    /* Bound each poll so continuous input cannot stall rendering. */
    for (int i = 0; i < 4096 && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE); i++) {
        if (msg.message == WM_QUIT) {
            w->input.quit = true;
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (w->hwnd && w->capture_requested && !w->captured && GetFocus() == w->hwnd)
        apply_capture(w, true);
    ogp_input_copy(input, &w->input, w->width, w->height, w->ui_width, w->ui_height);
}

void og_window_present(OgWindow *w, const uint32_t *pixels, int width, int height) {
    if (!w || !w->hwnd || !pixels || width <= 0 || height <= 0) return;
    if ((size_t)width > SIZE_MAX / sizeof(uint32_t) / (size_t)height) return;
    size_t bytes = (size_t)width * (size_t)height * sizeof(uint32_t);
    bool same = w->frame && w->fb_width == width && w->fb_height == height;
    if (!same) {
        uint32_t *frame = og_realloc(w->frame, bytes);
        if (frame) w->frame = frame;
        else {
            og_free(w->frame);
            w->frame = NULL;
        }
    }
    w->ui_width = w->fb_width = width;
    w->ui_height = w->fb_height = height;
    if (w->frame) memcpy(w->frame, pixels, bytes);
    update_size(w);
    HDC dc = GetDC(w->hwnd);
    if (dc) {
        draw(w, dc, pixels, width, height);
        ReleaseDC(w->hwnd, dc);
    }
}

void og_window_capture(OgWindow *w, bool captured) {
    if (!w || !w->hwnd) return;
    w->capture_requested = captured;
    apply_capture(w, captured && GetFocus() == w->hwnd);
}

void og_window_size(OgWindow *w, int *width, int *height) {
    if (w && w->hwnd) update_size(w);
    if (width) *width = w ? w->width : 0;
    if (height) *height = w ? w->height : 0;
}

void og_window_fullscreen(OgWindow *w, bool fullscreen) {
    if (!w || !w->hwnd || w->fullscreen == fullscreen) return;
    if (fullscreen) {
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
        w->saved_style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
        memset(&w->saved_placement, 0, sizeof(w->saved_placement));
        w->saved_placement.length = sizeof(w->saved_placement);
        if (!GetWindowPlacement(w->hwnd, &w->saved_placement)) return;
        w->fullscreen = true;
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, (w->saved_style & ~(LONG_PTR)WS_OVERLAPPEDWINDOW) | WS_POPUP);
        SetWindowPos(w->hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        w->fullscreen = false;
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, w->saved_style);
        SetWindowPlacement(w->hwnd, &w->saved_placement);
        SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    update_size(w);
}

/* Clipboard */
static HWND clipboard_owner(bool *temporary) {
    *temporary = false;
    for (OgWindow *w = windows; w; w = w->next)
        if (w->hwnd) return w->hwnd;
    HWND h = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
                             GetModuleHandleW(NULL), NULL);
    *temporary = h != NULL;
    return h;
}

static bool open_clipboard(HWND owner) {
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(owner)) return true;
        Sleep(2);
    }
    return false;
}

bool og_clipboard_get(char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    bool temporary;
    HWND owner = clipboard_owner(&temporary);
    bool ok = false;
    if (open_clipboard(owner)) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            const wchar_t *text = GlobalLock(h);
            if (text) {
                size_t max = GlobalSize(h) / sizeof(wchar_t);
                size_t n = 0;
                while (n < max && text[n]) n++;
                if (n < max && n < INT_MAX) {
                    wchar_t *copy = og_alloc((n + 1) * sizeof(wchar_t));
                    if (copy) {
                        size_t j = 0;
                        for (size_t i = 0; i < n; i++) {
                            if (text[i] == L'\r' && i + 1 < n && text[i + 1] == L'\n') continue;
                            copy[j++] = text[i];
                        }
                        copy[j] = 0;
                        char *utf8 = ogw_utf8(copy);
                        if (utf8) ok = og_copy(out, cap, utf8);
                        og_free(utf8);
                        og_free(copy);
                    }
                }
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    if (temporary) DestroyWindow(owner);
    return ok;
}

bool og_clipboard_set(const char *text) {
    if (!text) return false;
    wchar_t *w = ogw_wide(text);
    if (!w) return false;
    size_t n = wcslen(w), extra = 0;
    for (size_t i = 0; i < n; i++)
        if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r')) extra++;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (n + extra + 1) * sizeof(wchar_t));
    if (!mem) { og_free(w); return false; }
    wchar_t *dst = GlobalLock(mem);
    if (!dst) { GlobalFree(mem); og_free(w); return false; }
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r')) dst[j++] = L'\r';
        dst[j++] = w[i];
    }
    dst[j] = 0;
    GlobalUnlock(mem);
    og_free(w);

    bool temporary;
    HWND owner = clipboard_owner(&temporary);
    bool ok = false;
    if (owner && open_clipboard(owner)) {
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem)) ok = true;
        CloseClipboard();
    }
    if (!ok) GlobalFree(mem);
    if (temporary) DestroyWindow(owner);
    return ok;
}

/* OpenGL draws into a child that covers the window. The way a window stores its pixels
 * can be set only once, and Windows may never show ordinary drawing again in a window
 * that OpenGL has used. Without the child the game could not go back to drawing with
 * the processor. */
static const wchar_t gl_class[] = L"OpenGameOpenGL";

#define WGL_FUNCTIONS(F) \
    F(HGLRC, wglCreateContext, (HDC)) \
    F(BOOL, wglDeleteContext, (HGLRC)) \
    F(BOOL, wglMakeCurrent, (HDC, HGLRC)) \
    F(PROC, wglGetProcAddress, (LPCSTR))

static struct {
    HMODULE lib;
    bool tried;
#define DECLARE(ret, name, params) ret (WINAPI *name) params;
    WGL_FUNCTIONS(DECLARE)
#undef DECLARE
    HGLRC (WINAPI *create)(HDC, HGLRC, const int *);
    BOOL (WINAPI *interval)(int);
} WGL;

static LRESULT CALLBACK gl_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST: return HTTRANSPARENT; /* the mouse belongs to the window below */
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(hwnd, NULL); return 0;
    default: return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

/* Some drivers return small numbers instead of NULL for a function they do not have. */
static void *gl_function(const char *name) {
    PROC p = WGL.wglGetProcAddress(name);
    intptr_t value = (intptr_t)p;
    if (value >= -1 && value <= 3) p = GetProcAddress(WGL.lib, name);
    void *out = NULL;
    memcpy(&out, &p, sizeof(out));
    return out;
}

static HWND gl_window(HWND parent, int width, int height, HDC *dc) {
    PIXELFORMATDESCRIPTOR format;
    memset(&format, 0, sizeof(format));
    format.nSize = sizeof(format);
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.iPixelType = PFD_TYPE_RGBA;
    format.cColorBits = 24;
    HWND hwnd = CreateWindowExW(WS_EX_NOPARENTNOTIFY, gl_class, L"",
                                parent ? WS_CHILD | WS_VISIBLE : WS_POPUP, 0, 0, OG_MAX(width, 1),
                                OG_MAX(height, 1), parent, NULL, GetModuleHandleW(NULL), NULL);
    if (!hwnd) return NULL;
    *dc = GetDC(hwnd); /* the class gives every window one of its own */
    int chosen = *dc ? ChoosePixelFormat(*dc, &format) : 0;
    if (chosen && SetPixelFormat(*dc, chosen, &format)) return hwnd;
    DestroyWindow(hwnd);
    return NULL;
}

/* Contexts of a chosen version come from a function that only an existing context can
 * find, so a simple one is created first in a window that nobody sees. */
static bool load_wgl(void) {
    if (WGL.tried) return WGL.create != NULL;
    WGL.tried = true;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = gl_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = gl_class;
    WGL.lib = LoadLibraryExW(L"opengl32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!WGL.lib || !RegisterClassExW(&wc)) return false;
    bool ok = true;
#define LOAD(ret, name, params) { \
        FARPROC p = GetProcAddress(WGL.lib, #name); \
        memcpy(&WGL.name, &p, sizeof(p)); \
        if (!p) ok = false; \
    }
    WGL_FUNCTIONS(LOAD)
#undef LOAD
    HDC dc = NULL;
    HWND hwnd = ok ? gl_window(NULL, 1, 1, &dc) : NULL;
    HGLRC simple = hwnd ? WGL.wglCreateContext(dc) : NULL;
    if (simple && WGL.wglMakeCurrent(dc, simple)) {
        void *p = gl_function("wglCreateContextAttribsARB");
        memcpy(&WGL.create, &p, sizeof(p));
        p = gl_function("wglSwapIntervalEXT");
        memcpy(&WGL.interval, &p, sizeof(p));
        WGL.wglMakeCurrent(NULL, NULL);
    }
    if (simple) WGL.wglDeleteContext(simple);
    if (hwnd) DestroyWindow(hwnd);
    return WGL.create != NULL;
}

bool og_window_gl_create(OgWindow *w) {
    if (!w) return false;
    if (w->gl) return true;
    if (!load_wgl()) return false;
    static const int version[] = {
        0x2091 /* major */, 3, 0x2092 /* minor */, 3, 0x9126 /* profile */, 1 /* core */, 0
    };
    w->gl_hwnd = gl_window(w->hwnd, w->width, w->height, &w->gl_dc);
    if (w->gl_hwnd) w->gl = WGL.create(w->gl_dc, NULL, version);
    if (!w->gl || !WGL.wglMakeCurrent(w->gl_dc, w->gl)) {
        og_window_gl_destroy(w);
        return false;
    }
    if (WGL.interval) WGL.interval(1);
    return true;
}

void og_window_gl_destroy(OgWindow *w) {
    if (!w) return;
    if (w->gl) {
        WGL.wglMakeCurrent(NULL, NULL);
        WGL.wglDeleteContext(w->gl);
    }
    if (w->gl_hwnd) DestroyWindow(w->gl_hwnd);
    w->gl = NULL;
    w->gl_dc = NULL;
    w->gl_hwnd = NULL;
}

bool og_window_gl_make_current(OgWindow *w) {
    return w && w->gl && WGL.wglMakeCurrent(w->gl_dc, w->gl);
}

void og_window_gl_swap(OgWindow *w, int ui_width, int ui_height) {
    if (!w || !w->gl) return;
    w->ui_width = ui_width;
    w->ui_height = ui_height;
    SwapBuffers(w->gl_dc);
}

void *og_window_gl_proc(OgWindow *w, const char *name) {
    return w && w->gl ? gl_function(name) : NULL;
}
