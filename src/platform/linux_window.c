#include "internal.h"
#include "gl_context.h"
#include <errno.h>
#include <poll.h>

/* Minimal Xlib ABI declarations avoid a build dependency on X11 headers. */
typedef struct _XDisplay Display;
typedef unsigned long XID;
typedef XID Window, Drawable, Pixmap, Cursor, Atom, KeySym;
typedef unsigned long Time;
typedef struct _XGC *GC;
typedef struct _XIM *XIM;
typedef struct _XIC *XIC;

typedef struct {
    void *ext_data;
    XID visualid;
    int c_class;
    unsigned long red_mask, green_mask, blue_mask;
    int bits_per_rgb, map_entries;
} Visual;

/* The second argument describes the error. */
typedef int (*XErrorHandler)(Display *, void *);

typedef struct _XImage {
    int width, height, xoffset, format;
    char *data;
    int byte_order, bitmap_unit, bitmap_bit_order, bitmap_pad;
    int depth, bytes_per_line, bits_per_pixel;
    unsigned long red_mask, green_mask, blue_mask;
    char *obdata;
    struct {
        struct _XImage *(*create_image)(struct _XImage *);
        int (*destroy_image)(struct _XImage *);
    } f;
} XImage;

typedef struct {
    unsigned long pixel;
    unsigned short red, green, blue;
    char flags, pad;
} XColor;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window;
} XAnyEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window, root, subwindow;
    Time time;
    int x, y, x_root, y_root;
    unsigned int state, keycode;
    int same_screen;
} XKeyEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window, root, subwindow;
    Time time;
    int x, y, x_root, y_root;
    unsigned int state, button;
    int same_screen;
} XButtonEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window, root, subwindow;
    Time time;
    int x, y, x_root, y_root;
    unsigned int state;
    char is_hint;
    int same_screen;
} XMotionEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window;
    int mode, detail;
} XFocusEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window;
    int x, y, width, height, count;
} XExposeEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window event, window;
    int x, y, width, height, border_width;
    Window above;
    int override_redirect;
} XConfigureEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window;
    Atom message_type;
    int format;
    union { char b[20]; short s[10]; long l[5]; } data;
} XClientMessageEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window;
    Atom selection;
    Time time;
} XSelectionClearEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window owner, requestor;
    Atom selection, target, property;
    Time time;
} XSelectionRequestEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window requestor;
    Atom selection, target, property;
    Time time;
} XSelectionEvent;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window;
    Atom atom;
    Time time;
    int state;
} XPropertyEvent;

typedef union {
    int type;
    XAnyEvent any;
    XKeyEvent key;
    XButtonEvent button;
    XMotionEvent motion;
    XFocusEvent focus;
    XExposeEvent expose;
    XConfigureEvent configure;
    XClientMessageEvent client;
    XSelectionClearEvent clear;
    XSelectionRequestEvent request;
    XSelectionEvent selection;
    XPropertyEvent property;
    long pad[24];
} XEvent;

enum {
    X_KeyPress = 2, X_KeyRelease = 3, X_ButtonPress = 4, X_ButtonRelease = 5,
    X_MotionNotify = 6, X_FocusIn = 9, X_FocusOut = 10, X_Expose = 12,
    X_DestroyNotify = 17, X_ConfigureNotify = 22, X_PropertyNotify = 28,
    X_SelectionClear = 29, X_SelectionRequest = 30, X_SelectionNotify = 31,
    X_ClientMessage = 33, X_MappingNotify = 34
};
#define X_KEY_PRESS_MASK       (1L << 0)
#define X_KEY_RELEASE_MASK     (1L << 1)
#define X_BUTTON_PRESS_MASK    (1L << 2)
#define X_BUTTON_RELEASE_MASK  (1L << 3)
#define X_POINTER_MOTION_MASK  (1L << 6)
#define X_EXPOSURE_MASK        (1L << 15)
#define X_STRUCTURE_MASK       (1L << 17)
#define X_SUBNOTIFY_MASK       (1L << 19)
#define X_SUBREDIRECT_MASK     (1L << 20)
#define X_FOCUS_MASK           (1L << 21)
#define X_PROPERTY_MASK        (1L << 22)

#define X_FUNCTIONS(F) \
 F(Display *, XOpenDisplay, (const char *)) \
 F(int, XCloseDisplay, (Display *)) \
 F(int, XDefaultScreen, (Display *)) \
 F(Window, XRootWindow, (Display *, int)) \
 F(Visual *, XDefaultVisual, (Display *, int)) \
 F(int, XDefaultDepth, (Display *, int)) \
 F(Window, XCreateSimpleWindow, (Display *, Window, int, int, unsigned, unsigned, unsigned, unsigned long, unsigned long)) \
 F(int, XDestroyWindow, (Display *, Window)) \
 F(int, XSelectInput, (Display *, Window, long)) \
 F(int, XMapWindow, (Display *, Window)) \
 F(Atom, XInternAtom, (Display *, const char *, int)) \
 F(int, XSetWMProtocols, (Display *, Window, Atom *, int)) \
 F(int, XStoreName, (Display *, Window, const char *)) \
 F(int, XChangeProperty, (Display *, Window, Atom, Atom, int, int, const unsigned char *, int)) \
 F(GC, XCreateGC, (Display *, Drawable, unsigned long, void *)) \
 F(int, XFreeGC, (Display *, GC)) \
 F(int, XPending, (Display *)) \
 F(int, XNextEvent, (Display *, XEvent *)) \
 F(int, XPeekEvent, (Display *, XEvent *)) \
 F(int, XFlush, (Display *)) \
 F(XImage *, XCreateImage, (Display *, Visual *, unsigned, int, int, char *, unsigned, unsigned, int, int)) \
 F(int, XPutImage, (Display *, Drawable, GC, XImage *, int, int, int, int, unsigned, unsigned)) \
 F(int, XFree, (void *)) \
 F(KeySym, XLookupKeysym, (XKeyEvent *, int)) \
 F(int, XWarpPointer, (Display *, Window, Window, int, int, unsigned, unsigned, int, int)) \
 F(int, XQueryPointer, (Display *, Window, Window *, Window *, int *, int *, int *, int *, unsigned *)) \
 F(int, XGrabPointer, (Display *, Window, int, unsigned, int, int, Window, Cursor, Time)) \
 F(int, XUngrabPointer, (Display *, Time)) \
 F(Pixmap, XCreateBitmapFromData, (Display *, Drawable, const char *, unsigned, unsigned)) \
 F(Cursor, XCreatePixmapCursor, (Display *, Pixmap, Pixmap, XColor *, XColor *, unsigned, unsigned)) \
 F(int, XFreePixmap, (Display *, Pixmap)) \
 F(int, XFreeCursor, (Display *, Cursor)) \
 F(int, XDefineCursor, (Display *, Window, Cursor)) \
 F(int, XUndefineCursor, (Display *, Window)) \
 F(int, XSendEvent, (Display *, Window, int, long, XEvent *)) \
 F(int, XSetSelectionOwner, (Display *, Atom, Window, Time)) \
 F(Window, XGetSelectionOwner, (Display *, Atom)) \
 F(int, XConvertSelection, (Display *, Atom, Atom, Atom, Window, Time)) \
 F(int, XGetWindowProperty, (Display *, Window, Atom, long, long, int, Atom, Atom *, int *, unsigned long *, unsigned long *, unsigned char **)) \
 F(int, XDeleteProperty, (Display *, Window, Atom)) \
 F(int, XConnectionNumber, (Display *)) \
 F(int, XRefreshKeyboardMapping, (XEvent *)) \
 F(XIM, XOpenIM, (Display *, void *, char *, char *)) \
 F(int, XCloseIM, (XIM)) \
 F(XIC, XCreateIC, (XIM, ...)) \
 F(void, XDestroyIC, (XIC)) \
 F(void, XSetICFocus, (XIC)) \
 F(int, Xutf8LookupString, (XIC, XKeyEvent *, char *, int, KeySym *, int *)) \
 F(int, XFilterEvent, (XEvent *, Window)) \
 F(int, XSync, (Display *, int)) \
 F(XErrorHandler, XSetErrorHandler, (XErrorHandler))

/* GLX offers OpenGL contexts. Its functions take and return pointers to private data. */
typedef void *GLXFBConfig;
typedef void *GLXContext;
#define GLX_FUNCTIONS(F) \
 F(GLXFBConfig *, glXChooseFBConfig, (Display *, int, const int *, int *)) \
 F(int, glXGetFBConfigAttrib, (Display *, GLXFBConfig, int, int *)) \
 F(int, glXMakeCurrent, (Display *, XID, GLXContext)) \
 F(void, glXDestroyContext, (Display *, GLXContext)) \
 F(void, glXSwapBuffers, (Display *, XID)) \
 F(void *, glXGetProcAddressARB, (const unsigned char *))

static struct {
    OgLib *lib;
#define DECLARE(ret, name, params) ret (*name) params;
    X_FUNCTIONS(DECLARE)
#undef DECLARE
} X;

static struct {
    OgLib *lib;
    bool tried;
#define DECLARE(ret, name, params) ret (*name) params;
    GLX_FUNCTIONS(DECLARE)
#undef DECLARE
    GLXContext (*create)(Display *, GLXFBConfig, GLXContext, int, const int *);
    void (*interval)(Display *, XID, int);
    int (*interval_mesa)(unsigned);
} GLX;

#define DEFERRED_MAX 256
#define CLIPBOARD_MAX (1024 * 1024)

struct OgWindow {
    Window win;
    GC gc;
    XIC ic;
    OgInput input;
    int width, height;
    int fb_width, fb_height; /* cached software frame */
    int ui_width, ui_height; /* last presented frame, including OpenGL */
    uint32_t *frame;
    uint8_t *scaled;
    size_t scaled_size;
    Cursor hidden;
    bool capture_requested, captured;
    bool have_mouse;
    int last_x, last_y;
    unsigned pending_warps;
    int key_map[256];
    GLXContext gl; /* set while OpenGL draws into this window */
    struct OgWindow *next;
};

void ogp_window_pointer(OgWindow *w, int x, int y) {
    if (w->captured) return;
    w->input.mouse_x = x;
    w->input.mouse_y = y;
}

static struct {
    Display *dpy;
    Window root;
    Visual *visual;
    int depth;
    XIM im;
    OgWindow *windows;
    Window clipboard_window;
    Atom wm_delete, wm_protocols, utf8, clipboard, targets, text, property, incr;
    Atom net_wm_name, net_wm_state, net_wm_fullscreen;
    char *clip;
    size_t clip_len;
    XEvent deferred[DEFERRED_MAX];
    int deferred_count;
} display;

static bool load_x11(void) {
    if (X.lib) return true;
    OgLib *lib = og_lib_open("libX11.so.6");
    if (!lib) lib = og_lib_open("libX11.so");
    if (!lib) return false;
    bool ok = true;
#define LOAD(ret, name, params) \
    OGP_LOAD_SYM(lib, X.name, #name); \
    if (!X.name) ok = false;
    X_FUNCTIONS(LOAD)
#undef LOAD
    if (!ok) {
        og_lib_close(lib);
        memset(&X, 0, sizeof(X));
        return false;
    }
    X.lib = lib;
    return true;
}

static Atom atom(const char *name) { return X.XInternAtom(display.dpy, name, 0); }

static bool open_display(void) {
    if (display.dpy) return true;
    if (!load_x11()) return false;
    Display *d = X.XOpenDisplay(NULL);
    if (!d) return false;
    display.dpy = d;
    int screen = X.XDefaultScreen(d);
    display.root = X.XRootWindow(d, screen);
    display.visual = X.XDefaultVisual(d, screen);
    display.depth = X.XDefaultDepth(d, screen);
    display.wm_delete = atom("WM_DELETE_WINDOW");
    display.wm_protocols = atom("WM_PROTOCOLS");
    display.utf8 = atom("UTF8_STRING");
    display.clipboard = atom("CLIPBOARD");
    display.targets = atom("TARGETS");
    display.text = atom("TEXT");
    display.property = atom("OG_CLIPBOARD");
    display.incr = atom("INCR");
    display.net_wm_name = atom("_NET_WM_NAME");
    display.net_wm_state = atom("_NET_WM_STATE");
    display.net_wm_fullscreen = atom("_NET_WM_STATE_FULLSCREEN");
    display.clipboard_window = X.XCreateSimpleWindow(d, display.root, 0, 0, 1, 1, 0, 0, 0);
    if (display.clipboard_window)
        X.XSelectInput(d, display.clipboard_window, X_PROPERTY_MASK);
    display.im = X.XOpenIM(d, NULL, NULL, NULL);
    return true;
}

static int map_key(KeySym k) {
    if (k >= 'a' && k <= 'z') return (int)(k - 'a' + 'A');
    if (k >= 32 && k <= 126) return (int)k;
    if (k >= 0xffb0 && k <= 0xffb9) return '0' + (int)(k - 0xffb0); /* keypad */
    if (k >= 0xffbe && k <= 0xffc9) return OG_KEY_F1 + (int)(k - 0xffbe);
    switch (k) {
    case 0xff1b: return OG_KEY_ESCAPE;
    case 0xff0d: case 0xff8d: return OG_KEY_ENTER;
    case 0xff08: return OG_KEY_BACKSPACE;
    case 0xff09: case 0xfe20: return OG_KEY_TAB;
    case 0xffe1: case 0xffe2: return OG_KEY_SHIFT;
    case 0xffe3: case 0xffe4: return OG_KEY_CTRL;
    case 0xff51: return OG_KEY_LEFT;
    case 0xff53: return OG_KEY_RIGHT;
    case 0xff52: return OG_KEY_UP;
    case 0xff54: return OG_KEY_DOWN;
    case 0xffff: return OG_KEY_DELETE;
    case 0xff50: return OG_KEY_HOME;
    case 0xff57: return OG_KEY_END;
    default: return 0;
    }
}

static unsigned mask_shift(unsigned long mask) {
    unsigned s = 0;
    if (!mask) return 0;
    while (!(mask & 1)) { mask >>= 1; s++; }
    return s;
}

static unsigned long convert_channel(unsigned value, unsigned long mask) {
    if (!mask) return 0;
    unsigned shift = mask_shift(mask);
    unsigned long max = mask >> shift;
    return ((unsigned long)value * max / 255) << shift;
}

static void redraw(OgWindow *w) {
    if (w->gl || !w->frame || w->width <= 0 || w->height <= 0) return;
    Visual *v = display.visual;
    int depth = display.depth;
    XImage *im = X.XCreateImage(display.dpy, v, (unsigned)depth, 2 /* ZPixmap */, 0,
                                NULL, (unsigned)w->width, (unsigned)w->height, 32, 0);
    if (!im) return;
    int bpp = im->bits_per_pixel;
    if ((bpp != 32 && bpp != 24 && bpp != 16 && bpp != 8) || im->bytes_per_line <= 0) {
        im->f.destroy_image(im);
        return;
    }
    size_t stride = (size_t)im->bytes_per_line;
    if ((size_t)w->height > SIZE_MAX / stride) { im->f.destroy_image(im); return; }
    size_t needed = stride * (size_t)w->height;
    if (needed > w->scaled_size) {
        uint8_t *p = og_realloc(w->scaled, needed);
        if (!p) { im->f.destroy_image(im); return; }
        w->scaled = p;
        w->scaled_size = needed;
    }

    bool native = bpp == 32 && v->red_mask == 0xff0000 && v->green_mask == 0xff00 &&
                  v->blue_mask == 0xff;
    const uint16_t endian = 1;
    bool little = *(const uint8_t *)&endian == 1;
    int bytes = bpp / 8;
    for (int y = 0; y < w->height; y++) {
        const uint32_t *src = w->frame + (size_t)((int64_t)y * w->fb_height / w->height) * (size_t)w->fb_width;
        uint8_t *dst = w->scaled + (size_t)y * stride;
        if (native && little && im->byte_order == 0 && w->width == w->fb_width) {
            memcpy(dst, src, (size_t)w->width * 4);
            continue;
        }
        for (int x = 0; x < w->width; x++) {
            uint32_t c = src[(int64_t)x * w->fb_width / w->width];
            unsigned long pixel;
            if (native) pixel = c & 0xffffff;
            else pixel = convert_channel((c >> 16) & 255, v->red_mask) |
                         convert_channel((c >> 8) & 255, v->green_mask) |
                         convert_channel(c & 255, v->blue_mask);
            for (int b = 0; b < bytes; b++) {
                int index = im->byte_order == 0 ? b : bytes - 1 - b;
                dst[(size_t)x * (size_t)bytes + (size_t)index] = (uint8_t)(pixel >> (8 * b));
            }
        }
    }
    im->data = (char *)w->scaled;
    X.XPutImage(display.dpy, w->win, w->gc, im, 0, 0, 0, 0, (unsigned)w->width, (unsigned)w->height);
    im->data = NULL;
    im->f.destroy_image(im);
    X.XFlush(display.dpy);
}

static void warp_center(OgWindow *w) {
    int cx = w->width / 2, cy = w->height / 2;
    X.XWarpPointer(display.dpy, 0, w->win, 0, 0, 0, 0, cx, cy);
    w->pending_warps++;
    w->last_x = cx;
    w->last_y = cy;
}

static void apply_capture(OgWindow *w, bool active) {
    if (active == w->captured) return;
    if (active) {
        unsigned mask = X_BUTTON_PRESS_MASK | X_BUTTON_RELEASE_MASK | X_POINTER_MOTION_MASK;
        int r = X.XGrabPointer(display.dpy, w->win, 0, mask, 1, 1, w->win, w->hidden, 0);
        if (r != 0) return;
        w->captured = true;
        w->pending_warps = 0;
        if (w->hidden) X.XDefineCursor(display.dpy, w->win, w->hidden);
        Window root = 0, child = 0;
        int rx = 0, ry = 0, x = 0, y = 0;
        unsigned buttons = 0;
        X.XQueryPointer(display.dpy, w->win, &root, &child, &rx, &ry, &x, &y, &buttons);
        w->last_x = w->width / 2;
        w->last_y = w->height / 2;
        if (x != w->last_x || y != w->last_y) warp_center(w);
    } else {
        w->captured = false;
        X.XUngrabPointer(display.dpy, 0);
        X.XUndefineCursor(display.dpy, w->win);
        w->pending_warps = 0;
        w->have_mouse = false;
    }
    X.XFlush(display.dpy);
}

/* Clipboard serving */
static void selection_request(const XSelectionRequestEvent *r) {
    XEvent reply;
    memset(&reply, 0, sizeof(reply));
    reply.selection.type = X_SelectionNotify;
    reply.selection.display = display.dpy;
    reply.selection.requestor = r->requestor;
    reply.selection.selection = r->selection;
    reply.selection.target = r->target;
    reply.selection.time = r->time;
    reply.selection.property = 0;
    Atom prop = r->property ? r->property : r->target;

    if (display.clip && r->owner == display.clipboard_window) {
        if (r->target == display.targets) {
            Atom list[3] = {display.targets, display.utf8, 31 /* XA_STRING */};
            X.XChangeProperty(display.dpy, r->requestor, prop, 4 /* XA_ATOM */, 32, 0,
                              (const unsigned char *)list, 3);
            reply.selection.property = prop;
        } else if (r->target == display.utf8 || r->target == display.text) {
            X.XChangeProperty(display.dpy, r->requestor, prop, display.utf8, 8, 0,
                              (const unsigned char *)display.clip, (int)display.clip_len);
            reply.selection.property = prop;
        } else if (r->target == 31) {
            uint8_t *latin = og_alloc(display.clip_len + 1);
            if (latin) {
                size_t n = 0;
                for (size_t i = 0; i < display.clip_len;) {
                    uint32_t cp = 0;
                    size_t k = ogp_utf8_decode(display.clip + i, display.clip_len - i, &cp);
                    if (!k) break;
                    latin[n++] = cp <= 255 ? (uint8_t)cp : (uint8_t)'?';
                    i += k;
                }
                X.XChangeProperty(display.dpy, r->requestor, prop, 31, 8, 0, latin, (int)n);
                og_free(latin);
                reply.selection.property = prop;
            }
        }
    }
    X.XSendEvent(display.dpy, r->requestor, 0, 0, &reply);
    X.XFlush(display.dpy);
}

static OgWindow *find_window(Window win) {
    for (OgWindow *w = display.windows; w; w = w->next)
        if (w->win == win) return w;
    return NULL;
}

static void key_text(OgWindow *w, XKeyEvent *e) {
    if (w->ic) {
        char buf[128];
        KeySym sym = 0;
        int status = 0;
        int n = X.Xutf8LookupString(w->ic, e, buf, (int)sizeof(buf) - 1, &sym, &status);
        if (n > 0 && n < (int)sizeof(buf)) {
            buf[n] = 0;
            ogp_input_text(&w->input, buf);
        }
        return;
    }
    /* XLookupKeysym index 1 is the shifted symbol. Handle Caps Lock separately. */
    KeySym base = X.XLookupKeysym(e, 0);
    KeySym shifted = X.XLookupKeysym(e, 1);
    bool shift = (e->state & 1) != 0;
    bool caps = (e->state & 2) != 0;
    bool letter = (base >= 'a' && base <= 'z') || (base >= 'A' && base <= 'Z');
    if (letter && caps) shift = !shift;
    KeySym k = shift && shifted ? shifted : base;
    if (e->state & 4) return; /* Control */
    uint32_t cp = 0;
    if ((k >= 0x20 && k <= 0x7e) || (k >= 0xa0 && k <= 0xff)) cp = (uint32_t)k;
    else if ((k & 0xff000000UL) == 0x01000000UL) cp = (uint32_t)(k & 0xffffff);
    else if (k >= 0xffb0 && k <= 0xffb9) cp = '0' + (uint32_t)(k - 0xffb0);
    if (cp) ogp_input_codepoint(&w->input, cp);
}

static void handle_event(XEvent *e, bool have_next_repeat) {
    if (e->type == X_SelectionRequest) { selection_request(&e->request); return; }
    if (e->type == X_SelectionClear) {
        if (e->clear.selection == display.clipboard) {
            og_free(display.clip);
            display.clip = NULL;
            display.clip_len = 0;
        }
        return;
    }
    if (e->type == X_MappingNotify) {
        X.XRefreshKeyboardMapping(e);
        return;
    }

    Window target = e->any.window;
    if (e->type == X_ConfigureNotify) target = e->configure.window;
    OgWindow *w = find_window(target);
    if (!w) return;

    bool filtered = false;
    if (w->ic && (e->type == X_KeyPress || e->type == X_KeyRelease))
        filtered = X.XFilterEvent(e, w->win) != 0;

    switch (e->type) {
    case X_KeyPress: {
        unsigned code = e->key.keycode & 255;
        int key = map_key(X.XLookupKeysym(&e->key, 0));
        w->key_map[code] = key;
        ogp_input_key(&w->input, key, true);
        if (!filtered) key_text(w, &e->key);
        break;
    }
    case X_KeyRelease: {
        unsigned code = e->key.keycode & 255;
        if (!have_next_repeat) {
            ogp_input_key(&w->input, w->key_map[code], false);
            w->key_map[code] = 0;
        }
        break;
    }
    case X_ButtonPress:
    case X_ButtonRelease: {
        bool down = e->type == X_ButtonPress;
        unsigned b = e->button.button;
        ogp_window_pointer(w, e->button.x, e->button.y);
        if (b == 1) ogp_input_button(&w->input, 0, down);
        else if (b == 3) ogp_input_button(&w->input, 1, down);
        else if (b == 2) ogp_input_button(&w->input, 2, down);
        else if (down && b == 4) w->input.wheel++;
        else if (down && b == 5) w->input.wheel--;
        break;
    }
    case X_MotionNotify: {
        int x = e->motion.x, y = e->motion.y;
        if (w->captured) {
            if (w->pending_warps && x == w->width / 2 && y == w->height / 2) {
                w->pending_warps--;
                w->last_x = x;
                w->last_y = y;
                break;
            }
            w->input.mouse_dx += (float)(x - w->last_x);
            w->input.mouse_dy += (float)(y - w->last_y);
            warp_center(w);
        } else {
            if (w->have_mouse) {
                w->input.mouse_dx += (float)(x - w->last_x);
                w->input.mouse_dy += (float)(y - w->last_y);
            }
            w->last_x = x;
            w->last_y = y;
            w->have_mouse = true;
            ogp_window_pointer(w, x, y);
        }
        break;
    }
    case X_FocusIn:
    case X_FocusOut:
        if (e->focus.detail == 5 || e->focus.detail == 6) break; /* pointer notifications */
        if (e->focus.mode == 1 || e->focus.mode == 2) break;     /* keyboard grabs */
        if (e->type == X_FocusIn) {
            ogp_input_focus(&w->input, true);
            if (w->ic) X.XSetICFocus(w->ic);
            if (w->capture_requested) apply_capture(w, true);
        } else {
            apply_capture(w, false);
            ogp_input_focus(&w->input, false);
            memset(w->key_map, 0, sizeof(w->key_map));
            w->have_mouse = false;
        }
        break;
    case X_ConfigureNotify:
        if (e->configure.width > 0 && e->configure.height > 0) {
            bool changed = w->width != e->configure.width || w->height != e->configure.height;
            w->width = e->configure.width;
            w->height = e->configure.height;
            if (changed && w->captured) {
                w->pending_warps = 0;
                warp_center(w);
            }
        }
        break;
    case X_Expose:
        if (e->expose.count == 0) redraw(w);
        break;
    case X_ClientMessage:
        if (e->client.message_type == display.wm_protocols && e->client.format == 32 &&
            (Atom)e->client.data.l[0] == display.wm_delete)
            w->input.quit = true;
        break;
    case X_DestroyNotify:
        w->input.quit = true;
        w->win = 0;
        break;
    default:
        break;
    }
}

/* Retrieve the next event and determine whether it is an auto-repeat release. */
static bool next_event(XEvent *e, bool *repeat) {
    if (!X.XPending(display.dpy)) return false;
    X.XNextEvent(display.dpy, e);
    *repeat = false;
    if (e->type == X_KeyRelease && X.XPending(display.dpy)) {
        XEvent next;
        X.XPeekEvent(display.dpy, &next);
        if (next.type == X_KeyPress && next.key.keycode == e->key.keycode &&
            next.key.time == e->key.time && next.key.window == e->key.window)
            *repeat = true;
    }
    return true;
}

OgWindow *og_window_create(const char *title, int width, int height, bool shown) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) return NULL;
    if (!title) title = "opengame";
    if (!ogp_utf8_valid(title, strlen(title)) || !open_display()) return NULL;
    OgWindow *w = og_calloc(1, sizeof(*w));
    if (!w) return NULL;
    w->width = width;
    w->height = height;
    w->win = X.XCreateSimpleWindow(display.dpy, display.root, 0, 0,
                                   (unsigned)width, (unsigned)height, 0, 0, 0);
    if (!w->win) { og_free(w); return NULL; }
    w->gc = X.XCreateGC(display.dpy, w->win, 0, NULL);
    if (!w->gc) {
        X.XDestroyWindow(display.dpy, w->win);
        og_free(w);
        return NULL;
    }
    X.XSelectInput(display.dpy, w->win,
                   X_KEY_PRESS_MASK | X_KEY_RELEASE_MASK | X_BUTTON_PRESS_MASK |
                   X_BUTTON_RELEASE_MASK | X_POINTER_MOTION_MASK | X_EXPOSURE_MASK |
                   X_STRUCTURE_MASK | X_FOCUS_MASK | X_PROPERTY_MASK);
    X.XSetWMProtocols(display.dpy, w->win, &display.wm_delete, 1);
    X.XStoreName(display.dpy, w->win, title);
    X.XChangeProperty(display.dpy, w->win, display.net_wm_name, display.utf8, 8, 0,
                      (const unsigned char *)title, (int)strlen(title));

    char zero[8] = {0};
    Pixmap bitmap = X.XCreateBitmapFromData(display.dpy, w->win, zero, 8, 8);
    if (bitmap) {
        XColor color;
        memset(&color, 0, sizeof(color));
        w->hidden = X.XCreatePixmapCursor(display.dpy, bitmap, bitmap, &color, &color, 0, 0);
        X.XFreePixmap(display.dpy, bitmap);
    }
    if (display.im) {
        w->ic = X.XCreateIC(display.im, "inputStyle", (unsigned long)(0x0008 | 0x0400),
                            "clientWindow", w->win, "focusWindow", w->win, (char *)NULL);
    }
    w->next = display.windows;
    display.windows = w;
    if (shown) X.XMapWindow(display.dpy, w->win);
    X.XFlush(display.dpy);
    return w;
}

void og_window_destroy(OgWindow *w) {
    if (!w) return;
    og_window_gl_destroy(w);
    if (w->captured) apply_capture(w, false);
    if (w->ic) X.XDestroyIC(w->ic);
    if (w->hidden) X.XFreeCursor(display.dpy, w->hidden);
    if (w->gc) X.XFreeGC(display.dpy, w->gc);
    if (w->win) X.XDestroyWindow(display.dpy, w->win);
    for (OgWindow **p = &display.windows; *p; p = &(*p)->next) {
        if (*p == w) { *p = w->next; break; }
    }
    X.XFlush(display.dpy);
    og_free(w->frame);
    og_free(w->scaled);
    og_free(w);
}

void og_window_poll(OgWindow *w, OgInput *input) {
    if (!w) return;
    ogp_input_begin(&w->input);
    int count = display.deferred_count;
    /* Deferred events are copied because handling them does not add new ones. */
    for (int i = 0; i < count; i++) handle_event(&display.deferred[i], false);
    display.deferred_count = 0;

    XEvent e;
    bool repeat;
    for (int i = 0; i < 4096 && next_event(&e, &repeat); i++) handle_event(&e, repeat);
    if (w->win && w->capture_requested && !w->captured && w->input.focused)
        apply_capture(w, true);
    X.XFlush(display.dpy);
    ogp_input_copy(input, &w->input, w->width, w->height, w->ui_width, w->ui_height);
}

void og_window_present(OgWindow *w, const uint32_t *pixels, int width, int height) {
    if (!w || !w->win || !pixels || width <= 0 || height <= 0) return;
    if ((size_t)width > SIZE_MAX / sizeof(uint32_t) / (size_t)height) return;
    size_t bytes = (size_t)width * (size_t)height * sizeof(uint32_t);
    if (!w->frame || width != w->fb_width || height != w->fb_height) {
        uint32_t *p = og_realloc(w->frame, bytes);
        if (!p) return;
        w->frame = p;
    }
    memcpy(w->frame, pixels, bytes);
    w->ui_width = w->fb_width = width;
    w->ui_height = w->fb_height = height;
    redraw(w);
}

void og_window_capture(OgWindow *w, bool captured) {
    if (!w || !w->win) return;
    w->capture_requested = captured;
    apply_capture(w, captured && w->input.focused);
}

void og_window_size(OgWindow *w, int *width, int *height) {
    if (width) *width = w ? w->width : 0;
    if (height) *height = w ? w->height : 0;
}

void og_window_fullscreen(OgWindow *w, bool fullscreen) {
    if (!w || !w->win) return;
    XEvent e;
    memset(&e, 0, sizeof(e));
    e.client.type = X_ClientMessage;
    e.client.display = display.dpy;
    e.client.window = w->win;
    e.client.message_type = display.net_wm_state;
    e.client.format = 32;
    e.client.data.l[0] = fullscreen ? 1 : 0;
    e.client.data.l[1] = (long)display.net_wm_fullscreen;
    e.client.data.l[3] = 1;
    X.XSendEvent(display.dpy, display.root, 0, X_SUBREDIRECT_MASK | X_SUBNOTIFY_MASK, &e);
    X.XFlush(display.dpy);
}

/* Clipboard reading */
typedef struct {
    uint8_t *data;
    size_t len;
    Atom type;
} ClipData;

static bool read_property(ClipData *out, bool append) {
    Atom type = 0;
    int format = 0;
    unsigned long items = 0, after = 0;
    unsigned char *data = NULL;
    int r = X.XGetWindowProperty(display.dpy, display.clipboard_window, display.property,
                                 0, CLIPBOARD_MAX / 4, 1, 0 /* AnyPropertyType */,
                                 &type, &format, &items, &after, &data);
    bool ok = false;
    if (r == 0 && type == display.incr && !append) {
        out->type = type;
        ok = true;
    } else if (r == 0 && format == 8 && after == 0) {
        size_t base = append ? out->len : 0;
        if (items <= CLIPBOARD_MAX - base) {
            uint8_t *p = og_realloc(out->data, base + items + 1);
            if (p) {
                out->data = p;
                if (items) memcpy(p + base, data, items);
                out->len = base + (size_t)items;
                p[out->len] = 0;
                if (!append) out->type = type;
                ok = true;
            }
        }
    }
    if (data) X.XFree(data);
    return ok;
}

/* Wait for a clipboard event while retaining unrelated input events. */
static bool wait_clipboard(int wanted, XEvent *out, double deadline) {
    for (;;) {
        XEvent e;
        bool repeat;
        while (next_event(&e, &repeat)) {
            if (wanted == X_SelectionNotify && e.type == X_SelectionNotify &&
                e.selection.requestor == display.clipboard_window) {
                *out = e;
                return true;
            }
            if (wanted == X_PropertyNotify && e.type == X_PropertyNotify &&
                e.property.window == display.clipboard_window &&
                e.property.atom == display.property && e.property.state == 0) {
                *out = e;
                return true;
            }
            if (e.type == X_SelectionRequest || e.type == X_SelectionClear) {
                handle_event(&e, false);
            } else if (display.deferred_count < DEFERRED_MAX) {
                display.deferred[display.deferred_count++] = e;
            } else {
                handle_event(&e, repeat);
            }
        }
        double remaining = deadline - og_time();
        if (remaining <= 0) return false;
        struct pollfd p = {X.XConnectionNumber(display.dpy), POLLIN, 0};
        int ms = (int)(remaining * 1000.0) + 1;
        int r = poll(&p, 1, ms);
        if (r < 0 && errno != EINTR) return false;
        if (r > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL))) return false;
    }
}

static bool fetch_clipboard(Atom target, ClipData *out) {
    double deadline = og_time() + 1.0;
    X.XDeleteProperty(display.dpy, display.clipboard_window, display.property);
    X.XConvertSelection(display.dpy, display.clipboard, target, display.property,
                        display.clipboard_window, 0);
    X.XFlush(display.dpy);
    XEvent e;
    if (!wait_clipboard(X_SelectionNotify, &e, deadline) || !e.selection.property) return false;
    if (!read_property(out, false)) return false;
    if (out->type != display.incr) return true;

    /* Incremental transfer: deleting each chunk requests the next one. */
    out->type = target;
    for (;;) {
        if (!wait_clipboard(X_PropertyNotify, &e, deadline)) return false;
        size_t before = out->len;
        if (!read_property(out, true)) return false;
        if (out->len == before) return true;
    }
}

bool og_clipboard_get(char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    if (!open_display() || !display.clipboard_window) return false;
    Window owner = X.XGetSelectionOwner(display.dpy, display.clipboard);
    if (!owner) return false;
    if (owner == display.clipboard_window && display.clip)
        return og_copy(out, cap, display.clip);

    ClipData d;
    memset(&d, 0, sizeof(d));
    bool ok = fetch_clipboard(display.utf8, &d);
    if (!ok) {
        og_free(d.data);
        memset(&d, 0, sizeof(d));
        ok = fetch_clipboard(31 /* XA_STRING */, &d);
    }
    if (ok) {
        if (d.type == 31) {
            size_t n = 0;
            for (size_t i = 0; i < d.len && ok; i++) {
                char bytes[4];
                size_t k = ogp_utf8_encode(d.data[i], bytes);
                if (n + k >= cap) { ok = false; break; }
                memcpy(out + n, bytes, k);
                n += k;
            }
            if (ok) out[n] = 0;
        } else if (d.len < cap && ogp_utf8_valid((const char *)d.data, d.len) &&
                   !memchr(d.data, 0, d.len)) {
            memcpy(out, d.data, d.len);
            out[d.len] = 0;
        } else ok = false;
    }
    if (!ok) out[0] = 0;
    og_free(d.data);
    return ok;
}

bool og_clipboard_set(const char *text) {
    if (!text) return false;
    size_t n = strlen(text);
    if (n > CLIPBOARD_MAX || !ogp_utf8_valid(text, n)) return false;
    if (!open_display() || !display.clipboard_window) return false;
    char *copy = ogp_strdup(text);
    if (!copy) return false;
    X.XSetSelectionOwner(display.dpy, display.clipboard, display.clipboard_window, 0);
    if (X.XGetSelectionOwner(display.dpy, display.clipboard) != display.clipboard_window) {
        og_free(copy);
        return false;
    }
    og_free(display.clip);
    display.clip = copy;
    display.clip_len = n;
    X.XFlush(display.dpy);
    return true;
}

static bool load_glx(void) {
    if (GLX.tried) return GLX.lib != NULL;
    GLX.tried = true;
    OgLib *lib = og_lib_open("libGL.so.1");
    if (!lib) return false;
    bool ok = true;
#define LOAD(ret, name, params) \
    OGP_LOAD_SYM(lib, GLX.name, #name); \
    if (!GLX.name) ok = false;
    GLX_FUNCTIONS(LOAD)
#undef LOAD
    if (!ok) { og_lib_close(lib); return false; }
    GLX.lib = lib;
    void *p = GLX.glXGetProcAddressARB((const unsigned char *)"glXCreateContextAttribsARB");
    memcpy(&GLX.create, &p, sizeof(p));
    p = GLX.glXGetProcAddressARB((const unsigned char *)"glXSwapIntervalEXT");
    memcpy(&GLX.interval, &p, sizeof(p));
    p = GLX.glXGetProcAddressARB((const unsigned char *)"glXSwapIntervalMESA");
    memcpy(&GLX.interval_mesa, &p, sizeof(p));
    return true;
}

/* OpenGL must draw with the visual that every window here has. Then the game can go
 * back to drawing with the processor in the same window. */
static GLXFBConfig gl_config(void) {
    static const int wanted[] = {
        0x8010 /* GLX_DRAWABLE_TYPE */, 1, 0x8011 /* GLX_RENDER_TYPE */, 1, 5 /* GLX_DOUBLEBUFFER */, 1,
        8 /* GLX_RED_SIZE */, 8, 9 /* GLX_GREEN_SIZE */, 8, 10 /* GLX_BLUE_SIZE */, 8, 0
    };
    int count = 0;
    GLXFBConfig found = NULL;
    GLXFBConfig *all = GLX.glXChooseFBConfig(display.dpy, X.XDefaultScreen(display.dpy), wanted, &count);
    for (int i = 0; all && i < count && !found; i++) {
        int visual = 0;
        if (!GLX.glXGetFBConfigAttrib(display.dpy, all[i], 0x800B /* GLX_VISUAL_ID */, &visual) &&
            (XID)visual == display.visual->visualid) found = all[i];
    }
    if (all) X.XFree(all);
    return found;
}

static bool gl_refused;

/* Without its own handler, Xlib ends the program when a driver refuses a request. */
static int note_error(Display *d, void *event) {
    (void)d; (void)event;
    gl_refused = true;
    return 0;
}

bool og_window_gl_create(OgWindow *w) {
    if (!w) return false;
    if (w->gl) return true;
    if (!load_glx() || !GLX.create) return false;
    static const int version[] = {
        0x2091 /* major */, 3, 0x2092 /* minor */, 3, 0x9126 /* profile */, 1 /* core */, 0
    };
    X.XSync(display.dpy, 0);
    gl_refused = false;
    XErrorHandler before = X.XSetErrorHandler(note_error);
    GLXFBConfig config = gl_config();
    GLXContext gl = config ? GLX.create(display.dpy, config, NULL, 1, version) : NULL;
    bool ok = gl && GLX.glXMakeCurrent(display.dpy, w->win, gl);
    X.XSync(display.dpy, 0);
    if (gl && (!ok || gl_refused)) {
        GLX.glXMakeCurrent(display.dpy, 0, NULL);
        GLX.glXDestroyContext(display.dpy, gl);
        gl = NULL;
    } else if (gl) {
        if (GLX.interval) GLX.interval(display.dpy, w->win, 1);
        else if (GLX.interval_mesa) GLX.interval_mesa(1);
    }
    X.XSync(display.dpy, 0);
    X.XSetErrorHandler(before);
    w->gl = gl;
    return gl != NULL;
}

void og_window_gl_destroy(OgWindow *w) {
    if (!w || !w->gl) return;
    GLX.glXMakeCurrent(display.dpy, 0, NULL);
    GLX.glXDestroyContext(display.dpy, w->gl);
    w->gl = NULL;
}

bool og_window_gl_make_current(OgWindow *w) {
    return w && w->gl && GLX.glXMakeCurrent(display.dpy, w->win, w->gl);
}

void og_window_gl_swap(OgWindow *w, int ui_width, int ui_height) {
    if (!w || !w->gl) return;
    w->ui_width = ui_width;
    w->ui_height = ui_height;
    GLX.glXSwapBuffers(display.dpy, w->win);
}

void *og_window_gl_proc(OgWindow *w, const char *name) {
    return w && w->gl ? GLX.glXGetProcAddressARB((const unsigned char *)name) : NULL;
}
