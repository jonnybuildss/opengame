#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include "internal.h"
#include "gl_context.h"

/* Support both manual reference counting and ARC. */
#if __has_feature(objc_arc)
#define OG_RELEASE(object) ((void)0)
#else
#define OG_RELEASE(object) [(object) release]
#endif

@class OGView;
@class OGWindowDelegate;

struct OgWindow {
    NSWindow *window;
    OGView *view;
    OGWindowDelegate *delegate;
    OgInput input;
    int fb_width, fb_height;
    uint32_t *frame;
    bool capture_requested, captured;
    float wheel_remainder;
    int key_map[256];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSOpenGLContext *gl_ctx;
#pragma clang diagnostic pop
    OgLib *gl_lib;
    bool gl_active;
};

static void apply_capture(OgWindow *w, bool active);

static int map_keycode(unsigned short code) {
    switch (code) {
    case 0x00: return 'A'; case 0x0B: return 'B'; case 0x08: return 'C';
    case 0x02: return 'D'; case 0x0E: return 'E'; case 0x03: return 'F';
    case 0x05: return 'G'; case 0x04: return 'H'; case 0x22: return 'I';
    case 0x26: return 'J'; case 0x28: return 'K'; case 0x25: return 'L';
    case 0x2E: return 'M'; case 0x2D: return 'N'; case 0x1F: return 'O';
    case 0x23: return 'P'; case 0x0C: return 'Q'; case 0x0F: return 'R';
    case 0x01: return 'S'; case 0x11: return 'T'; case 0x20: return 'U';
    case 0x09: return 'V'; case 0x0D: return 'W'; case 0x07: return 'X';
    case 0x10: return 'Y'; case 0x06: return 'Z';
    case 0x1D: case 0x52: return '0';
    case 0x12: case 0x53: return '1';
    case 0x13: case 0x54: return '2';
    case 0x14: case 0x55: return '3';
    case 0x15: case 0x56: return '4';
    case 0x17: case 0x57: return '5';
    case 0x16: case 0x58: return '6';
    case 0x1A: case 0x59: return '7';
    case 0x1C: case 0x5B: return '8';
    case 0x19: case 0x5C: return '9';
    case 0x31: return OG_KEY_SPACE;
    case 0x35: return OG_KEY_ESCAPE;
    case 0x24: case 0x4C: return OG_KEY_ENTER;
    case 0x33: return OG_KEY_BACKSPACE;
    case 0x30: return OG_KEY_TAB;
    case 0x7B: return OG_KEY_LEFT;
    case 0x7C: return OG_KEY_RIGHT;
    case 0x7E: return OG_KEY_UP;
    case 0x7D: return OG_KEY_DOWN;
    case 0x75: return OG_KEY_DELETE;
    case 0x73: return OG_KEY_HOME;
    case 0x77: return OG_KEY_END;
    case 0x7A: return OG_KEY_F1;
    case 0x78: return OG_KEY_F2;
    case 0x63: return OG_KEY_F3;
    case 0x76: return OG_KEY_F4;
    case 0x60: return OG_KEY_F5;
    case 0x61: return OG_KEY_F6;
    case 0x62: return OG_KEY_F7;
    case 0x64: return OG_KEY_F8;
    case 0x65: return OG_KEY_F9;
    case 0x6D: return OG_KEY_F10;
    case 0x67: return OG_KEY_F11;
    case 0x6F: return OG_KEY_F12;
    case 0x18: return '=';
    case 0x1B: return '-';
    case 0x1E: return ']';
    case 0x21: return '[';
    case 0x27: return '\'';
    case 0x29: return ';';
    case 0x2A: return '\\';
    case 0x2B: return ',';
    case 0x2C: return '/';
    case 0x2F: return '.';
    case 0x32: return '`';
    default: return 0;
    }
}

@interface OGView : NSView {
@public
    OgWindow *owner;
}
@end

@implementation OGView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }

- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    if (owner && owner->gl_active) return;
    NSGraphicsContext *context = [NSGraphicsContext currentContext];
    if (!context) return;
    CGContextRef cg = [context CGContext];
    if (!owner || !owner->frame) {
        CGContextSetRGBFillColor(cg, 0, 0, 0, 1);
        CGContextFillRect(cg, NSRectToCGRect([self bounds]));
        return;
    }
    size_t bytes = (size_t)owner->fb_width * (size_t)owner->fb_height * 4;
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, owner->frame, bytes, NULL);
    CGImageRef image = NULL;
    if (space && provider) {
        image = CGImageCreate((size_t)owner->fb_width, (size_t)owner->fb_height, 8, 32,
                              (size_t)owner->fb_width * 4, space,
                              (CGBitmapInfo)kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaNoneSkipFirst,
                              provider, NULL, false, kCGRenderingIntentDefault);
    }
    if (image) {
        CGContextSetInterpolationQuality(cg, kCGInterpolationNone);
        CGContextDrawImage(cg, NSRectToCGRect([self bounds]), image);
        CGImageRelease(image);
    }
    if (provider) CGDataProviderRelease(provider);
    if (space) CGColorSpaceRelease(space);
}

- (void)updateTrackingAreas {
    for (NSTrackingArea *area in [self trackingAreas]) [self removeTrackingArea:area];
    NSTrackingArea *area = [[NSTrackingArea alloc]
        initWithRect:NSZeroRect
        options:NSTrackingMouseMoved | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
        owner:self userInfo:nil];
    [self addTrackingArea:area];
    OG_RELEASE(area);
    [super updateTrackingAreas];
}

- (void)recordPosition:(NSEvent *)event {
    if (!owner || owner->captured) return;
    NSPoint p = [self convertPoint:[event locationInWindow] fromView:nil];
    NSRect b = [self bounds];
    int width = 0, height = 0;
    og_window_size(owner, &width, &height);
    if (b.size.width <= 0 || b.size.height <= 0) return;
    int x = (int)floor((p.x - b.origin.x) * width / b.size.width);
    int y = (int)floor((b.origin.y + b.size.height - p.y) * height / b.size.height);
    ogp_input_mouse(&owner->input, x, y, width, height, owner->fb_width, owner->fb_height);
}

- (void)recordMotion:(NSEvent *)event {
    if (!owner) return;
    owner->input.mouse_dx += (float)[event deltaX];
    owner->input.mouse_dy += (float)[event deltaY];
    [self recordPosition:event];
}
- (void)mouseMoved:(NSEvent *)e { [self recordMotion:e]; }
- (void)mouseDragged:(NSEvent *)e { [self recordMotion:e]; }
- (void)rightMouseDragged:(NSEvent *)e { [self recordMotion:e]; }
- (void)otherMouseDragged:(NSEvent *)e { [self recordMotion:e]; }

- (void)button:(int)button down:(BOOL)down event:(NSEvent *)e {
    if (!owner) return;
    [self recordPosition:e];
    ogp_input_button(&owner->input, button, down != NO);
}
- (void)mouseDown:(NSEvent *)e { [self button:0 down:YES event:e]; }
- (void)mouseUp:(NSEvent *)e { [self button:0 down:NO event:e]; }
- (void)rightMouseDown:(NSEvent *)e { [self button:1 down:YES event:e]; }
- (void)rightMouseUp:(NSEvent *)e { [self button:1 down:NO event:e]; }
- (void)otherMouseDown:(NSEvent *)e {
    if ([e buttonNumber] == 2) [self button:2 down:YES event:e];
}
- (void)otherMouseUp:(NSEvent *)e {
    if ([e buttonNumber] == 2) [self button:2 down:NO event:e];
}

- (void)scrollWheel:(NSEvent *)e {
    if (!owner) return;
    float delta = (float)[e scrollingDeltaY];
    if ([e hasPreciseScrollingDeltas]) delta /= 10.0f;
    owner->wheel_remainder += delta;
    int steps = (int)owner->wheel_remainder;
    owner->input.wheel += steps;
    owner->wheel_remainder -= (float)steps;
}

- (void)keyDown:(NSEvent *)e {
    if (!owner) return;
    unsigned code = [e keyCode] & 255;
    int key = map_keycode((unsigned short)code);
    /* Prefer the character produced by the active keyboard layout. */
    NSString *plain = [e charactersIgnoringModifiers];
    if ([plain length] == 1) {
        unichar c = [plain characterAtIndex:0];
        if (c >= 'a' && c <= 'z') key = (int)(c - 'a' + 'A');
        else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) key = (int)c;
    }
    if ([e isARepeat] && owner->key_map[code]) key = owner->key_map[code];
    owner->key_map[code] = key;
    ogp_input_key(&owner->input, key, true);

    NSEventModifierFlags mods = [e modifierFlags];
    if (!(mods & (NSEventModifierFlagCommand | NSEventModifierFlagControl))) {
        NSString *chars = [e characters];
        NSUInteger n = [chars length];
        for (NSUInteger i = 0; i < n; i++) {
            uint32_t cp = [chars characterAtIndex:i];
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (i + 1 < n) {
                    uint32_t lo = [chars characterAtIndex:i + 1];
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        i++;
                    } else continue;
                } else continue;
            }
            if (cp >= 0xF700 && cp <= 0xF8FF) continue;
            ogp_input_codepoint(&owner->input, cp);
        }
    }
}

- (void)keyUp:(NSEvent *)e {
    if (!owner) return;
    unsigned code = [e keyCode] & 255;
    int key = owner->key_map[code] ? owner->key_map[code] : map_keycode((unsigned short)code);
    ogp_input_key(&owner->input, key, false);
    owner->key_map[code] = 0;
}

- (void)flagsChanged:(NSEvent *)e {
    if (!owner) return;
    NSEventModifierFlags mods = [e modifierFlags];
    ogp_input_key(&owner->input, OG_KEY_SHIFT, (mods & NSEventModifierFlagShift) != 0);
    ogp_input_key(&owner->input, OG_KEY_CTRL, (mods & NSEventModifierFlagControl) != 0);
    if ([e keyCode] == 0x37 || [e keyCode] == 0x36) {
        if (!(mods & NSEventModifierFlagCommand)) {
            /* Cocoa can omit key-up events while Command is held. */
            for (int i = 0; i < 256; i++) {
                if (owner->key_map[i]) {
                    ogp_input_key(&owner->input, owner->key_map[i], false);
                    owner->key_map[i] = 0;
                }
            }
        }
    }
}

- (BOOL)performKeyEquivalent:(NSEvent *)e {
    if (owner && ([e type] == NSEventTypeKeyDown) &&
        ([e modifierFlags] & NSEventModifierFlagCommand)) {
        NSString *s = [e charactersIgnoringModifiers];
        if ([s isEqualToString:@"q"]) {
            owner->input.quit = true;
            return YES;
        }
    }
    return [super performKeyEquivalent:e];
}
@end

@interface OGWindowDelegate : NSObject <NSWindowDelegate> {
@public
    OgWindow *owner;
}
@end

@implementation OGWindowDelegate
- (BOOL)windowShouldClose:(NSWindow *)sender {
    (void)sender;
    if (owner) owner->input.quit = true;
    return NO;
}
- (void)windowDidBecomeKey:(NSNotification *)n {
    (void)n;
    if (!owner) return;
    ogp_input_focus(&owner->input, true);
    if (owner->capture_requested) apply_capture(owner, true);
}
- (void)windowDidResignKey:(NSNotification *)n {
    (void)n;
    if (!owner) return;
    apply_capture(owner, false);
    ogp_input_focus(&owner->input, false);
    memset(owner->key_map, 0, sizeof(owner->key_map));
}
- (void)windowDidResize:(NSNotification *)n {
    (void)n;
    if (!owner || !owner->gl_active || !owner->gl_ctx) return;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [owner->gl_ctx update];
#pragma clang diagnostic pop
}
@end

static void apply_capture(OgWindow *w, bool active) {
    if (w->captured == active) return;
    w->captured = active;
    if (active) {
        NSRect b = [w->view bounds];
        NSPoint center = [w->view convertPoint:NSMakePoint(NSMidX(b), NSMidY(b)) toView:nil];
        NSRect screen = [w->window convertRectToScreen:NSMakeRect(center.x, center.y, 0, 0)];
        CGFloat top = NSMaxY([[[NSScreen screens] firstObject] frame]);
        CGPoint p = CGPointMake(screen.origin.x, top - screen.origin.y);
        CGWarpMouseCursorPosition(p);
        CGAssociateMouseAndMouseCursorPosition(false);
        [NSCursor hide];
    } else {
        CGAssociateMouseAndMouseCursorPosition(true);
        [NSCursor unhide];
    }
}

OgWindow *og_window_create(const char *title, int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) return NULL;
    if (!title) title = "opengame";
    OgWindow *w = og_calloc(1, sizeof(*w));
    if (!w) return NULL;
    @autoreleasepool {
        NSString *name = [NSString stringWithUTF8String:title];
        if (!name) { og_free(w); return NULL; }
        static bool initialized = false;
        NSApplication *app = [NSApplication sharedApplication];
        if (!initialized) {
            [app setActivationPolicy:NSApplicationActivationPolicyRegular];
            [app finishLaunching];
            initialized = true;
        }
        NSUInteger style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
        NSRect rect = NSMakeRect(0, 0, width, height);
        w->window = [[NSWindow alloc] initWithContentRect:rect styleMask:style
                                                 backing:NSBackingStoreBuffered defer:NO];
        if (!w->window) { og_free(w); return NULL; }
        [w->window setReleasedWhenClosed:NO];
        [w->window setTitle:name];
        [w->window setAcceptsMouseMovedEvents:YES];
        [w->window setCollectionBehavior:[w->window collectionBehavior] |
                                         NSWindowCollectionBehaviorFullScreenPrimary];
        w->view = [[OGView alloc] initWithFrame:rect];
        w->view->owner = w;
        [w->view setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
        [w->window setContentView:w->view];
        w->delegate = [[OGWindowDelegate alloc] init];
        w->delegate->owner = w;
        [w->window setDelegate:w->delegate];
        [w->window center];
        [w->window makeKeyAndOrderFront:nil];
        [w->window makeFirstResponder:w->view];
        [app activateIgnoringOtherApps:YES];
        w->input.focused = [w->window isKeyWindow] != NO;
    }
    return w;
}

void og_window_destroy(OgWindow *w) {
    if (!w) return;
    og_window_gl_destroy(w);
    @autoreleasepool {
        apply_capture(w, false);
        w->view->owner = NULL;
        w->delegate->owner = NULL;
        [w->window setDelegate:nil];
        [w->window close];
        OG_RELEASE(w->window);
        OG_RELEASE(w->view);
        OG_RELEASE(w->delegate);
        og_free(w->frame);
        og_free(w);
    }
}

void og_window_poll(OgWindow *w, OgInput *input) {
    if (!w) return;
    ogp_input_begin(&w->input);
    @autoreleasepool {
        for (int i = 0; i < 4096; i++) {
            NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                               untilDate:[NSDate distantPast]
                                                  inMode:NSDefaultRunLoopMode
                                                 dequeue:YES];
            if (!event) break;
            [NSApp sendEvent:event];
        }
        [NSApp updateWindows];
    }
    if (input) *input = w->input;
}

void og_window_present(OgWindow *w, const uint32_t *pixels, int width, int height) {
    if (!w || !pixels || width <= 0 || height <= 0) return;
    if ((size_t)width > SIZE_MAX / sizeof(uint32_t) / (size_t)height) return;
    size_t bytes = (size_t)width * (size_t)height * sizeof(uint32_t);
    if (!w->frame || width != w->fb_width || height != w->fb_height) {
        uint32_t *p = og_realloc(w->frame, bytes);
        if (!p) return;
        w->frame = p;
    }
    memcpy(w->frame, pixels, bytes);
    w->fb_width = width;
    w->fb_height = height;
    @autoreleasepool {
        [w->view setNeedsDisplay:YES];
        [w->view displayIfNeeded];
    }
}

void og_window_capture(OgWindow *w, bool captured) {
    if (!w) return;
    w->capture_requested = captured;
    apply_capture(w, captured && [w->window isKeyWindow]);
}

void og_window_size(OgWindow *w, int *width, int *height) {
    int x = 0, y = 0;
    if (w) {
        NSRect backing = [w->view convertRectToBacking:[w->view bounds]];
        x = (int)llround(backing.size.width);
        y = (int)llround(backing.size.height);
    }
    if (width) *width = x;
    if (height) *height = y;
}

void og_window_fullscreen(OgWindow *w, bool fullscreen) {
    if (!w) return;
    bool current = ([w->window styleMask] & NSWindowStyleMaskFullScreen) != 0;
    if (current != fullscreen) [w->window toggleFullScreen:nil];
}

bool og_clipboard_get(char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    bool ok = false;
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        NSString *s = [pb stringForType:NSPasteboardTypeString];
        if (s) {
            const char *utf8 = [s UTF8String];
            if (utf8) {
                size_t n = [s lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
                if (n < cap && strlen(utf8) == n) {
                    memcpy(out, utf8, n + 1);
                    ok = true;
                }
            }
        }
    }
    return ok;
}

bool og_clipboard_set(const char *text) {
    if (!text || !ogp_utf8_valid(text, strlen(text))) return false;
    bool ok = false;
    @autoreleasepool {
        NSString *s = [NSString stringWithUTF8String:text];
        if (s) {
            NSPasteboard *pb = [NSPasteboard generalPasteboard];
            [pb clearContents];
            ok = [pb setString:s forType:NSPasteboardTypeString] != NO;
        }
    }
    return ok;
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

bool og_window_gl_create(OgWindow *w) {
    if (!w || !w->view) return false;
    if (w->gl_active && w->gl_ctx) return true;
    bool ok = false;
    @autoreleasepool {
        OgLib *lib = og_lib_open("/System/Library/Frameworks/OpenGL.framework/OpenGL");
        if (!lib) return false;
        NSOpenGLPixelFormatAttribute attrs[] = {
            NSOpenGLPFAColorSize, 24,
            NSOpenGLPFAAlphaSize, 8,
            NSOpenGLPFADepthSize, 24,
            NSOpenGLPFADoubleBuffer,
            NSOpenGLPFAAccelerated,
            NSOpenGLPFAOpenGLProfile, NSOpenGLProfileVersion3_2Core,
            0
        };
        NSOpenGLPixelFormat *fmt = [[NSOpenGLPixelFormat alloc] initWithAttributes:attrs];
        if (!fmt) {
            NSOpenGLPixelFormatAttribute fallback[] = {
                NSOpenGLPFAColorSize, 24,
                NSOpenGLPFAAlphaSize, 8,
                NSOpenGLPFADepthSize, 24,
                NSOpenGLPFADoubleBuffer,
                NSOpenGLPFAOpenGLProfile, NSOpenGLProfileVersion3_2Core,
                0
            };
            fmt = [[NSOpenGLPixelFormat alloc] initWithAttributes:fallback];
        }
        if (!fmt) {
            og_lib_close(lib);
            return false;
        }
        NSOpenGLContext *ctx = [[NSOpenGLContext alloc] initWithFormat:fmt shareContext:nil];
        OG_RELEASE(fmt);
        if (!ctx) {
            og_lib_close(lib);
            return false;
        }
        [w->view setWantsBestResolutionOpenGLSurface:YES];
        [ctx setView:w->view];
        [ctx makeCurrentContext];
        int swap = 1;
        [ctx setValues:&swap forParameter:NSOpenGLContextParameterSwapInterval];
        w->gl_ctx = ctx;
        w->gl_lib = lib;
        w->gl_active = true;
        ok = true;
    }
    return ok;
}

void og_window_gl_destroy(OgWindow *w) {
    if (!w) return;
    @autoreleasepool {
        if (w->gl_ctx) {
            if ([NSOpenGLContext currentContext] == w->gl_ctx)
                [NSOpenGLContext clearCurrentContext];
            [w->gl_ctx clearDrawable];
            OG_RELEASE(w->gl_ctx);
            w->gl_ctx = nil;
        }
        if (w->gl_lib) {
            og_lib_close(w->gl_lib);
            w->gl_lib = NULL;
        }
        w->gl_active = false;
    }
}

bool og_window_gl_make_current(OgWindow *w) {
    if (!w || !w->gl_active || !w->gl_ctx) return false;
    @autoreleasepool {
        [w->gl_ctx makeCurrentContext];
    }
    return true;
}

void og_window_gl_swap(OgWindow *w) {
    if (!w || !w->gl_active || !w->gl_ctx) return;
    @autoreleasepool {
        [w->gl_ctx flushBuffer];
    }
}

void og_window_gl_size(OgWindow *w, int *width, int *height) {
    if (w && w->gl_active && w->gl_ctx) {
        @autoreleasepool {
            [w->gl_ctx update];
        }
    }
    og_window_size(w, width, height);
}

void og_window_gl_swap_interval(OgWindow *w, int interval) {
    if (!w || !w->gl_active || !w->gl_ctx) return;
    @autoreleasepool {
        int v = interval ? 1 : 0;
        [w->gl_ctx setValues:&v forParameter:NSOpenGLContextParameterSwapInterval];
    }
}

void *og_window_gl_proc(OgWindow *w, const char *name) {
    if (!w || !w->gl_lib || !name) return NULL;
    return og_lib_sym(w->gl_lib, name);
}

#pragma clang diagnostic pop
