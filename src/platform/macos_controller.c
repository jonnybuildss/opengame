#include "macos_controller.h"
#include <IOKit/pwr_mgt/IOPMLib.h>

/* Apple's GameController framework knows the controllers of all makers, and learns
 * about them while the game's window handles its events. It is written in Objective-C,
 * whose runtime can be called from C. */

void *objc_autoreleasePoolPush(void);
void objc_autoreleasePoolPop(void *pool);

/* Older systems lack some methods. Calling one of those would end the game. */
static SEL method(id object, const char *name) {
    SEL selector = sel_registerName(name);
    return object && class_respondsToSelector(object_getClass(object), selector) ? selector : NULL;
}

static id get(id from, const char *name) {
    SEL s = method(from, name);
    return s ? ((id (*)(id, SEL))objc_msgSend)(from, s) : NULL;
}

static float value(id from) {
    SEL s = method(from, "value");
    return s ? ((float (*)(id, SEL))objc_msgSend)(from, s) : 0;
}

static bool pressed(id button) {
    SEL s = method(button, "isPressed");
    return s && ((BOOL (*)(id, SEL))objc_msgSend)(button, s);
}

bool ogp_pad_apple(id controller, OgPad *out) {
    static const struct { const char *name; int button; } buttons[] = {
        {"buttonA", OG_PAD_SOUTH}, {"buttonB", OG_PAD_EAST},
        {"buttonX", OG_PAD_WEST}, {"buttonY", OG_PAD_NORTH},
        {"leftShoulder", OG_PAD_LEFT_SHOULDER}, {"rightShoulder", OG_PAD_RIGHT_SHOULDER},
        {"buttonOptions", OG_PAD_BACK}, {"buttonMenu", OG_PAD_START},
        {"leftThumbstickButton", OG_PAD_LEFT_STICK}, {"rightThumbstickButton", OG_PAD_RIGHT_STICK}
    };
    memset(out, 0, sizeof(*out));
    id pad = get(controller, "extendedGamepad");
    if (!pad) return false;
    for (size_t i = 0; i < OG_ARRAY_LEN(buttons); i++)
        ogp_pad_set(out, buttons[i].button, pressed(get(pad, buttons[i].name)));
    id cross = get(pad, "dpad");
    ogp_pad_set(out, OG_PAD_UP, pressed(get(cross, "up")));
    ogp_pad_set(out, OG_PAD_DOWN, pressed(get(cross, "down")));
    ogp_pad_set(out, OG_PAD_LEFT, pressed(get(cross, "left")));
    ogp_pad_set(out, OG_PAD_RIGHT, pressed(get(cross, "right")));
    id left = get(pad, "leftThumbstick"), right = get(pad, "rightThumbstick");
    out->left_x = value(get(left, "xAxis"));
    out->left_y = value(get(left, "yAxis"));
    out->right_x = value(get(right, "xAxis"));
    out->right_y = value(get(right, "yAxis"));
    out->left_trigger = value(get(pad, "leftTrigger"));
    out->right_trigger = value(get(pad, "rightTrigger"));

    id category = get(controller, "productCategory");
    SEL utf8 = method(category, "UTF8String");
    const char *name = utf8 ? ((const char *(*)(id, SEL))objc_msgSend)(category, utf8) : NULL;
    if (name && strstr(name, "Dual")) out->kind = OG_PAD_PLAYSTATION; /* DualShock 4, DualSense */
    else if (name && (strstr(name, "Switch") || strstr(name, "Joy-Con"))) out->kind = OG_PAD_NINTENDO;
    return true;
}

/* The system waits to see whether these two are held to take a screenshot. The game
 * wants to know at once. */
static void claim(id controller) {
    static const char *const names[] = {"buttonOptions", "buttonMenu"};
    for (size_t i = 0; i < OG_ARRAY_LEN(names); i++) {
        id button = get(get(controller, "extendedGamepad"), names[i]);
        SEL s = method(button, "setPreferredSystemGestureState:");
        if (s) ((void (*)(id, SEL, long))objc_msgSend)(button, s, 2 /* disabled */);
    }
}

bool og_pad_read(OgPad *out) {
    static bool tried;
    static OgLib *framework;
    static id controllers, claimed;
    if (!tried) {
        tried = true;
        /* Never closed: the framework keeps threads of its own. */
        framework = og_lib_open("/System/Library/Frameworks/GameController.framework/GameController");
        if (framework) controllers = (id)objc_getClass("GCController");
    }
    memset(out, 0, sizeof(*out));
    if (!controllers) return false;
    void *pool = objc_autoreleasePoolPush();
    id current = get(controllers, "current");
    if (!current) current = get(get(controllers, "controllers"), "firstObject");
    if (current && current != claimed) claim(current);
    claimed = current;
    bool found = ogp_pad_apple(current, out);
    objc_autoreleasePoolPop(pool);
    return found;
}

void og_pad_bump(float strength, float seconds) {
    /* Needs Core Haptics, which reports mistakes with exceptions that C cannot catch. */
    (void)strength;
    (void)seconds;
}

void og_pad_close(void) {}

void og_keep_awake(void) {
    static IOPMAssertionID activity;
    IOPMAssertionDeclareUserActivity(CFSTR("Playing with a controller"), kIOPMUserActiveLocal, &activity);
}
