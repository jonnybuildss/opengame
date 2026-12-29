#include "og/client.h"
#include "og/controller.h"
#include "../src/platform/controller.h"
#ifdef __APPLE__
#include "../src/platform/macos_controller.h"
#elif defined(__linux__)
#include <fcntl.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

static unsigned checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < .01)

static ClPad p;
static OgPad pad;
static OgInput in;
static ClSettings settings;

/* One frame. keyboard is a key that the player holds down there, or 0. */
static void step(ClPadUse use, int keyboard) {
    static int before;
    memset(in.pressed, 0, sizeof(in.pressed));
    memset(in.released, 0, sizeof(in.released));
    memset(in.down, 0, sizeof(in.down));
    memset(in.mouse_pressed, 0, sizeof(in.mouse_pressed));
    in.mouse_dx = in.mouse_dy = 0;
    in.wheel = 0;
    in.text_len = 0;
    in.text[0] = 0;
    if (keyboard) {
        in.down[keyboard] = true;
        in.pressed[keyboard] = keyboard != before;
    }
    before = keyboard;
    cl_pad_update(&p, &pad, use, settings.keys, 1, 1.0 / 60, &in);
}

static void reset(void) {
    memset(&p, 0, sizeof(p));
    memset(&pad, 0, sizeof(pad));
    memset(&in, 0, sizeof(in));
}

static void test_sticks(void) {
    reset();
    /* The whole circle is as fast in every direction, and the middle is quiet. */
    for (int i = 0; i < 360; i += 5) {
        float angle = (float)i * .0174533f;
        for (int r = 0; r <= 10; r++) {
            pad.left_x = cosf(angle) * (float)r / 10;
            pad.left_y = sinf(angle) * (float)r / 10;
            step(CL_PAD_WALK, 0);
            float length = hypotf(p.move_x, p.move_y);
            if (r <= 1) CHECK(length == 0);
            else CHECK(length > 0 && length < 1.0001f && NEAR(atan2f(p.move_y, p.move_x), atan2f(pad.left_y, pad.left_x)));
            if (r == 10) CHECK(NEAR(length, 1));
        }
    }
    /* A square corner is not faster. */
    pad.left_x = pad.left_y = 1;
    step(CL_PAD_WALK, 0);
    CHECK(NEAR(hypotf(p.move_x, p.move_y), 1));
    CHECK(p.steer == 0 && p.gas == 0 && p.turn_x == 0);

    reset();
    pad.left_x = -1;
    pad.right_trigger = 1;
    pad.left_trigger = .03f;
    step(CL_PAD_DRIVE, 0);
    CHECK(NEAR(p.steer, -1) && NEAR(p.gas, 1) && p.brake == 0 && p.move_x == 0);
    pad.right_x = -.5f;
    step(CL_PAD_DRIVE, 0);
    CHECK(p.turn_x < 0 && p.turn_x > -.03f && p.turn_y == 0);
    step(CL_PAD_MENU, 0);
    CHECK(p.steer == 0 && p.gas == 0 && p.turn_x == 0);
}

static void test_buttons(void) {
    reset();
    const int *keys = settings.keys;
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    step(CL_PAD_WALK, 0);
    CHECK(in.pressed[OG_KEY_SPACE] && in.down[OG_KEY_SPACE] && p.active);
    step(CL_PAD_WALK, 0);
    CHECK(!in.pressed[OG_KEY_SPACE] && in.down[OG_KEY_SPACE]);
    pad.buttons = 0;
    step(CL_PAD_WALK, 0);
    CHECK(!in.down[OG_KEY_SPACE] && in.released[OG_KEY_SPACE]);

    /* A key that was assigned differently. */
    CHECK(cl_bind_key(&settings, CL_ACT_JUMP, 'J'));
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    step(CL_PAD_WALK, 0);
    CHECK(in.pressed['J'] && !in.down[OG_KEY_SPACE]);
    pad.buttons = 0;
    step(CL_PAD_WALK, 0);
    CHECK(cl_bind_key(&settings, CL_ACT_JUMP, OG_KEY_SPACE));

    /* Keyboard and controller hold the same key: it goes up when both let go. */
    step(CL_PAD_WALK, OG_KEY_SPACE);
    CHECK(in.pressed[OG_KEY_SPACE] && !p.active);
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    step(CL_PAD_WALK, OG_KEY_SPACE);
    CHECK(!in.pressed[OG_KEY_SPACE] && in.down[OG_KEY_SPACE] && p.active);
    pad.buttons = 0;
    step(CL_PAD_WALK, OG_KEY_SPACE);
    CHECK(!in.released[OG_KEY_SPACE] && in.down[OG_KEY_SPACE]);

    static const struct { int button; int key; } others[] = {
        {OG_PAD_WEST, 'E'}, {OG_PAD_NORTH, 'F'}, {OG_PAD_BACK, 'M'}, {OG_PAD_START, OG_KEY_ESCAPE},
        {OG_PAD_UP, OG_KEY_TAB}, {OG_PAD_DOWN, 'T'}, {OG_PAD_LEFT, 'Q'}, {OG_PAD_RIGHT, 'R'}, {OG_PAD_RIGHT_STICK, 'V'}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(others); i++) {
        for (int use = CL_PAD_WALK; use <= CL_PAD_DRIVE; use++) {
            pad.buttons = 0;
            step((ClPadUse)use, 0);
            pad.buttons = OG_PAD_BIT(others[i].button);
            step((ClPadUse)use, 0);
            int down = 0;
            for (int k = 0; k < OG_KEY_COUNT; k++) down += in.down[k];
            CHECK(in.pressed[others[i].key] && down == 1);
        }
    }
    CHECK(keys[CL_ACT_INVENTORY] == 'E' && keys[CL_ACT_REMOVE] == 'F');

    /* The triggers and shoulder buttons build on foot, and the others in build mode. */
    static const struct { int button; int key, walk, drive; } build[] = {
        {OG_PAD_RIGHT_SHOULDER, 'B', 'B', OG_KEY_SPACE}, {OG_PAD_LEFT_SHOULDER, 'C', 'C', 0},
        {OG_PAD_RIGHT_TRIGGER, 'G', 'G', 0}, {OG_PAD_LEFT_TRIGGER, 'X', 'X', 0},
        {OG_PAD_EAST, 'R', 0, 0}, {OG_PAD_WEST, 'Z', 'E', 'E'}, {OG_PAD_NORTH, 'Q', 'F', 'F'},
        {OG_PAD_LEFT, 0, 'Q', 'Q'}, {OG_PAD_RIGHT, 0, 'R', 'R'},
        {OG_PAD_SOUTH, OG_KEY_SPACE, OG_KEY_SPACE, OG_KEY_SPACE}, {OG_PAD_START, OG_KEY_ESCAPE, OG_KEY_ESCAPE, OG_KEY_ESCAPE},
        {OG_PAD_LEFT_STICK, OG_KEY_SHIFT, 0, 0}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(build); i++) {
        const struct { ClPadUse use; int key; } expected[] = {
            {CL_PAD_BUILD, build[i].key}, {CL_PAD_WALK, build[i].walk}, {CL_PAD_DRIVE, build[i].drive}
        };
        for (int u = 0; u < 3; u++) {
            reset();
            step(expected[u].use, 0);
            pad.buttons = OG_PAD_BIT(build[i].button);
            pad.left_trigger = build[i].button == OG_PAD_LEFT_TRIGGER ? 1.0f : 0.0f;
            pad.right_trigger = build[i].button == OG_PAD_RIGHT_TRIGGER ? 1.0f : 0.0f;
            step(expected[u].use, 0);
            int down = 0;
            for (int k = 0; k < OG_KEY_COUNT; k++) down += in.down[k];
            CHECK(down == (expected[u].key != 0) && (!down || in.pressed[expected[u].key]));
            int wheel = expected[u].use != CL_PAD_BUILD ? 0 : (build[i].button == OG_PAD_RIGHT) - (build[i].button == OG_PAD_LEFT);
            CHECK(in.wheel == wheel);
            step(expected[u].use, 0);
            CHECK(in.wheel == 0); /* one block at a time */
        }
    }

    /* The button that starts building does not end it again. */
    reset();
    pad.buttons = OG_PAD_BIT(OG_PAD_RIGHT_SHOULDER);
    step(CL_PAD_WALK, 0);
    CHECK(in.pressed['B']);
    step(CL_PAD_BUILD, 0);
    step(CL_PAD_BUILD, 0);
    CHECK(!in.down['B']);
    pad.buttons = 0;
    step(CL_PAD_BUILD, 0);
    pad.buttons = OG_PAD_BIT(OG_PAD_RIGHT_SHOULDER);
    step(CL_PAD_BUILD, 0);
    CHECK(in.pressed['B']);

    /* In build mode, the left stick's button also descends, but only while it is down. */
    reset();
    pad.left_y = 1;
    pad.buttons = OG_PAD_BIT(OG_PAD_LEFT_STICK);
    step(CL_PAD_BUILD, 0);
    CHECK(in.down[OG_KEY_SHIFT]);
    pad.buttons = 0;
    step(CL_PAD_BUILD, 0);
    CHECK(!in.down[OG_KEY_SHIFT] && p.move_y > .9f);

    /* Sprinting lasts until the stick comes back. */
    reset();
    pad.left_y = 1;
    pad.buttons = OG_PAD_BIT(OG_PAD_LEFT_STICK);
    step(CL_PAD_WALK, 0);
    pad.buttons = 0;
    step(CL_PAD_WALK, 0);
    CHECK(in.down[OG_KEY_SHIFT]);
    pad.left_y = .3f;
    step(CL_PAD_WALK, 0);
    pad.left_y = 1;
    step(CL_PAD_WALK, 0);
    CHECK(!in.down[OG_KEY_SHIFT]);
}

static void test_screens(void) {
    /* A button that is down when the screen changes does nothing until it goes up. */
    reset();
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    pad.left_y = 1;
    step(CL_PAD_MENU, 0);
    CHECK(in.pressed[OG_KEY_ENTER] && in.pressed[OG_KEY_UP]);
    step(CL_PAD_WALK, 0);
    CHECK(!in.down[OG_KEY_SPACE] && !in.down[OG_KEY_ENTER] && p.move_y > .9f);
    step(CL_PAD_WALK, 0);
    CHECK(!in.down[OG_KEY_SPACE]);
    pad.buttons = 0;
    step(CL_PAD_WALK, 0);
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    step(CL_PAD_WALK, 0);
    CHECK(in.pressed[OG_KEY_SPACE]);
    step(CL_PAD_MENU, 0);
    CHECK(!in.down[OG_KEY_UP] && !in.down[OG_KEY_ENTER]); /* still walking */
    pad.left_y = 0;
    step(CL_PAD_MENU, 0);
    pad.left_y = -1;
    step(CL_PAD_MENU, 0);
    CHECK(in.pressed[OG_KEY_DOWN]);

    /* A stick near the limit or between two directions does not flicker. */
    reset();
    int presses = 0;
    for (int i = 0; i < 40; i++) {
        pad.left_x = i & 1 ? .57f : .64f;
        pad.left_y = i & 1 ? .64f : .57f;
        step(CL_PAD_MENU, 0);
        presses += in.pressed[OG_KEY_UP] + in.pressed[OG_KEY_RIGHT];
    }
    CHECK(presses == 1);

    /* Nintendo's players expect the right button to confirm. */
    reset();
    pad.kind = OG_PAD_NINTENDO;
    pad.buttons = OG_PAD_BIT(OG_PAD_EAST);
    step(CL_PAD_MENU, 0);
    CHECK(in.pressed[OG_KEY_ENTER] && !in.down[OG_KEY_ESCAPE]);

    reset();
    pad.buttons = OG_PAD_BIT(OG_PAD_NORTH);
    step(CL_PAD_TYPE, 0);
    CHECK(in.text_len == 1 && !strcmp(in.text, " "));
    step(CL_PAD_TYPE, 0);
    CHECK(in.text_len == 0);

    reset();
    pad.right_y = 1;
    int wheel = 0;
    for (int i = 0; i < 60; i++) { step(CL_PAD_MENU, 0); wheel += in.wheel; }
    CHECK(wheel >= 13 && wheel <= 14);

    /* The pointer waits until the map has given it a place, and stays on the screen. */
    reset();
    step(CL_PAD_MAP, 0);
    pad.left_x = 1;
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    step(CL_PAD_MAP, 0);
    CHECK(p.pointer_x < 0 && !in.mouse_pressed[0]);
    p.pointer_x = p.pointer_y = .5f;
    pad.buttons = 0;
    for (int i = 0; i < 300; i++) step(CL_PAD_MAP, 0);
    CHECK(p.pointer_x == 1 && p.pointer_y == .5f);
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    step(CL_PAD_MAP, 0);
    CHECK(in.mouse_pressed[0]);
    step(CL_PAD_MAP, 0);
    CHECK(!in.mouse_pressed[0]);
}

static void test_who_plays(void) {
    reset();
    pad.right_x = .1f; /* a worn stick is not a player */
    step(CL_PAD_WALK, 0);
    CHECK(p.connected && !p.active);
    pad.right_x = 1;
    step(CL_PAD_WALK, 0);
    CHECK(p.active);
    pad.right_x = 0;
    step(CL_PAD_WALK, 0);
    CHECK(p.active);
    in.mouse_x++;
    step(CL_PAD_WALK, 0);
    CHECK(p.active);
    in.mouse_x += 20;
    step(CL_PAD_WALK, 0);
    CHECK(!p.active);

    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    step(CL_PAD_WALK, 0);
    CHECK(p.active && in.down[OG_KEY_SPACE]);
    memset(in.down, 0, sizeof(in.down));
    cl_pad_update(&p, NULL, CL_PAD_WALK, settings.keys, 1, 1.0 / 60, &in); /* disconnected */
    CHECK(!p.active && !p.connected && !in.down[OG_KEY_SPACE] && in.released[OG_KEY_SPACE]);
}

static void test_names(void) {
    char out[64];
    const char *hint = "E  Talk to pedestrian     F  Drive car";
    reset();
    CHECK(cl_pad_hint(&p, hint, out, sizeof(out)) == hint);
    p.active = true;
    CHECK(!strcmp(cl_pad_hint(&p, hint, out, sizeof(out)), "X  Talk to pedestrian     Y  Drive car"));
    p.kind = OG_PAD_PLAYSTATION;
    CHECK(!strcmp(cl_pad_hint(&p, "F  Exit car", out, sizeof(out)), "Triangle  Exit car"));
    CHECK(!strcmp(cl_pad_hint(&p, "E  Deliver package to Block E  ($20)", out, sizeof(out)),
                  "Square  Deliver package to Block E  ($20)"));
    CHECK(!strcmp(cl_pad_hint(&p, "F  Exit car", out, 6), "Trian"));
    CHECK(!strcmp(cl_pad_key(&p, "G"), "R2") && !strcmp(cl_pad_key(&p, "Esc"), "Options"));
    CHECK(!strcmp(cl_pad_key(&p, "Z"), "Square") && !strcmp(cl_pad_key(&p, "Space"), "Cross"));
    CHECK(!strcmp(cl_pad_key(&p, "Gx"), "Gx"));
    p.active = false;
    CHECK(!strcmp(cl_pad_key(&p, "G"), "G") && !strcmp(cl_pad_key(&p, "Esc"), "Esc"));
    for (int kind = OG_PAD_XBOX; kind <= OG_PAD_NINTENDO; kind++)
        for (int i = 0; i < OG_PAD_BUTTONS; i++) CHECK(*cl_pad_button((OgPadKind)kind, i));
    CHECK(!*cl_pad_button(OG_PAD_XBOX, -1) && !*cl_pad_button(OG_PAD_XBOX, OG_PAD_BUTTONS));
}

/* The reports of PlayStation controllers, which Windows does not translate. */
static void test_sony(void) {
    uint8_t r[78];
    OgPad out;
    /* PlayStation 5 with a cable: stick right and up, L2 half, cross, left of the cross. */
    memset(r, 0, sizeof(r));
    r[0] = 0x01; r[1] = 255; r[2] = 0; r[3] = r[4] = 128; r[5] = 128; r[8] = 0x20 | 6; r[9] = 0x20 | 0x40;
    CHECK(ogp_pad_sony(r, 64, true, true, &out));
    CHECK(out.kind == OG_PAD_PLAYSTATION && NEAR(out.left_x, 1) && NEAR(out.left_y, 1) && NEAR(out.right_x, 0));
    CHECK(NEAR(out.left_trigger, .5) && out.right_trigger == 0);
    CHECK(out.buttons == (OG_PAD_BIT(OG_PAD_SOUTH) | OG_PAD_BIT(OG_PAD_LEFT) | OG_PAD_BIT(OG_PAD_START) |
                          OG_PAD_BIT(OG_PAD_LEFT_STICK)));
    /* The same through Bluetooth, one byte later. */
    memmove(r + 2, r + 1, 12);
    r[0] = 0x31;
    OgPad again;
    CHECK(ogp_pad_sony(r, 78, true, false, &again) && !memcmp(&out, &again, sizeof(out)));

    /* PlayStation 4, and the short reports of both through Bluetooth. */
    memset(r, 0, sizeof(r));
    r[0] = 0x01; r[1] = r[2] = r[3] = r[4] = 128; r[5] = 0x80 | 1; r[6] = 0x02 | 0x10; r[9] = 255;
    CHECK(ogp_pad_sony(r, 64, false, true, &out));
    CHECK(out.right_trigger == 1 && out.left_trigger == 0);
    CHECK(out.buttons == (OG_PAD_BIT(OG_PAD_NORTH) | OG_PAD_BIT(OG_PAD_UP) | OG_PAD_BIT(OG_PAD_RIGHT) |
                          OG_PAD_BIT(OG_PAD_RIGHT_SHOULDER) | OG_PAD_BIT(OG_PAD_BACK)));
    CHECK(ogp_pad_sony(r, 78, true, false, &again) && !memcmp(&out, &again, sizeof(out)));
    memmove(r + 3, r + 1, 12);
    r[0] = 0x11;
    CHECK(ogp_pad_sony(r, 78, false, false, &again) && !memcmp(&out, &again, sizeof(out)));

    for (size_t n = 0; n < 12; n++) CHECK(!ogp_pad_sony(r, n < 10 ? n : 0, false, false, &again));
    r[0] = 0x05;
    CHECK(!ogp_pad_sony(r, 78, true, true, &again));
    memset(r, 0xff, sizeof(r)); /* nothing is pressed on the cross with 8 to 15 */
    r[0] = 0x01;
    CHECK(ogp_pad_sony(r, 64, true, true, &out));
    CHECK(!(out.buttons & (OG_PAD_BIT(OG_PAD_UP) | OG_PAD_BIT(OG_PAD_DOWN) | OG_PAD_BIT(OG_PAD_LEFT) | OG_PAD_BIT(OG_PAD_RIGHT))));

    CHECK(NEAR(ogp_pad_axis(-32768, -32768, 32767), -1) && NEAR(ogp_pad_axis(32767, -32768, 32767), 1));
    CHECK(ogp_pad_axis(5, 3, 3) == 0 && ogp_pad_axis(900, 0, 255) == 1);
    CHECK(ogp_pad_axis(INT32_MAX, INT32_MIN, INT32_MAX) == 1);
}

#ifdef __APPLE__
/* Apple's framework can make a controller whose sticks and buttons a program moves. */
static id get(id from, const char *name) { return ((id (*)(id, SEL))objc_msgSend)(from, sel_registerName(name)); }
static void set(id button, float value) { ((void (*)(id, SEL, float))objc_msgSend)(button, sel_registerName("setValue:"), value); }
static void point(id stick, float x, float y) {
    ((void (*)(id, SEL, float, float))objc_msgSend)(stick, sel_registerName("setValueForXAxis:yAxis:"), x, y);
}

static void test_apple(void) {
    id controller = get((id)objc_getClass("GCController"), "controllerWithExtendedGamepad");
    CHECK(controller != NULL);
    if (!controller) return;
    id g = get(controller, "extendedGamepad");
    OgPad out;
    CHECK(ogp_pad_apple(controller, &out) && !out.buttons && out.left_x == 0 && out.kind == OG_PAD_XBOX);
    static const char *const names[] = {
        "buttonA", "buttonB", "buttonX", "buttonY", "leftShoulder", "rightShoulder", "buttonOptions",
        "buttonMenu", "leftThumbstickButton", "rightThumbstickButton"
    };
    for (int i = 0; i < (int)OG_ARRAY_LEN(names); i++) {
        id button = get(g, names[i]);
        CHECK(button != NULL);
        set(button, 1);
        CHECK(ogp_pad_apple(controller, &out) && out.buttons == OG_PAD_BIT(i));
        set(button, 0);
    }
    point(get(g, "dpad"), -1, 1);
    point(get(g, "leftThumbstick"), .5f, -.25f);
    point(get(g, "rightThumbstick"), -1, 1);
    set(get(g, "leftTrigger"), .75f);
    set(get(g, "rightTrigger"), .25f);
    CHECK(ogp_pad_apple(controller, &out));
    CHECK(out.buttons == (OG_PAD_BIT(OG_PAD_LEFT) | OG_PAD_BIT(OG_PAD_UP)));
    CHECK(NEAR(out.left_x, .5) && NEAR(out.left_y, -.25) && NEAR(out.right_x, -1) && NEAR(out.right_y, 1));
    CHECK(NEAR(out.left_trigger, .75) && NEAR(out.right_trigger, .25));
    CHECK(!ogp_pad_apple(NULL, &out) && !ogp_pad_apple((id)objc_getClass("NSObject"), &out));
}
#elif defined(__linux__)
/* The kernel can make controllers that a program moves. This needs access to uinput. */
static int make_pad(int vendor) {
    static const int buttons[] = {
        BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_THUMBL, BTN_THUMBR
    };
    static const int axes[] = {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ, ABS_HAT0X, ABS_HAT0Y};
    int file = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (file < 0) return -1;
    bool good = ioctl(file, UI_SET_EVBIT, EV_KEY) >= 0 && ioctl(file, UI_SET_EVBIT, EV_ABS) >= 0;
    for (size_t i = 0; i < OG_ARRAY_LEN(buttons); i++) good = good && ioctl(file, UI_SET_KEYBIT, buttons[i]) >= 0;
    for (size_t i = 0; i < OG_ARRAY_LEN(axes); i++) {
        struct uinput_abs_setup setup;
        memset(&setup, 0, sizeof(setup));
        setup.code = (uint16_t)axes[i];
        setup.absinfo.minimum = i < 4 ? -32768 : i < 6 ? 0 : -1;
        setup.absinfo.maximum = i < 4 ? 32767 : i < 6 ? 255 : 1;
        good = good && ioctl(file, UI_ABS_SETUP, &setup) >= 0;
    }
    struct uinput_setup setup;
    memset(&setup, 0, sizeof(setup));
    setup.id.bustype = BUS_USB;
    setup.id.vendor = (uint16_t)vendor;
    setup.id.product = 1;
    og_copy(setup.name, sizeof(setup.name), "OpenGame test controller");
    if (good && ioctl(file, UI_DEV_SETUP, &setup) >= 0 && ioctl(file, UI_DEV_CREATE) >= 0) return file;
    close(file);
    return -1;
}

static void send(int file, int type, int code, int value) {
    struct input_event events[2];
    memset(events, 0, sizeof(events));
    events[0].type = (uint16_t)type;
    events[0].code = (uint16_t)code;
    events[0].value = value;
    CHECK(write(file, events, sizeof(events)) == (ssize_t)sizeof(events)); /* with EV_SYN */
}

/* Wait until the controller shows this. */
static bool shows(OgPad *out, OgPadKind kind, uint32_t buttons) {
    for (int i = 0; i < 300; i++) {
        if (og_pad_read(out) && out->kind == kind && out->buttons == buttons) return true;
        og_sleep_ms(10);
    }
    return false;
}

static void test_linux(void) {
    OgPad out;
    int xbox = make_pad(0x045e);
    if (xbox < 0) {
        puts("skipping the virtual controller: no access to /dev/uinput");
        return;
    }
    CHECK(shows(&out, OG_PAD_XBOX, 0));
    static const struct { int code, button; } buttons[] = {
        {BTN_SOUTH, OG_PAD_SOUTH}, {BTN_EAST, OG_PAD_EAST}, {BTN_X, OG_PAD_WEST}, {BTN_Y, OG_PAD_NORTH},
        {BTN_TL, OG_PAD_LEFT_SHOULDER}, {BTN_TR, OG_PAD_RIGHT_SHOULDER}, {BTN_SELECT, OG_PAD_BACK},
        {BTN_START, OG_PAD_START}, {BTN_THUMBL, OG_PAD_LEFT_STICK}, {BTN_THUMBR, OG_PAD_RIGHT_STICK}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(buttons); i++) {
        send(xbox, EV_KEY, buttons[i].code, 1);
        CHECK(shows(&out, OG_PAD_XBOX, OG_PAD_BIT(buttons[i].button)));
        send(xbox, EV_KEY, buttons[i].code, 0);
    }
    send(xbox, EV_ABS, ABS_X, 32767);
    send(xbox, EV_ABS, ABS_Y, 32767);
    send(xbox, EV_ABS, ABS_RX, -32768);
    send(xbox, EV_ABS, ABS_RY, -32768);
    send(xbox, EV_ABS, ABS_Z, 255);
    send(xbox, EV_ABS, ABS_RZ, 51);
    send(xbox, EV_ABS, ABS_HAT0Y, -1);
    CHECK(shows(&out, OG_PAD_XBOX, OG_PAD_BIT(OG_PAD_UP)));
    CHECK(NEAR(out.left_x, 1) && NEAR(out.left_y, -1) && NEAR(out.right_x, -1) && NEAR(out.right_y, 1));
    CHECK(NEAR(out.left_trigger, 1) && NEAR(out.right_trigger, .2));

    /* A second controller takes over when it is used alone. */
    int sony = make_pad(OGP_SONY);
    CHECK(sony >= 0);
    og_sleep_ms(500);
    CHECK(shows(&out, OG_PAD_XBOX, OG_PAD_BIT(OG_PAD_UP)));
    send(xbox, EV_ABS, ABS_X, 0);
    send(xbox, EV_ABS, ABS_Y, 0);
    send(xbox, EV_ABS, ABS_RX, 0);
    send(xbox, EV_ABS, ABS_RY, 0);
    send(xbox, EV_ABS, ABS_Z, 0);
    send(xbox, EV_ABS, ABS_RZ, 0);
    send(xbox, EV_ABS, ABS_HAT0Y, 0);
    CHECK(shows(&out, OG_PAD_XBOX, 0));
    send(sony, EV_KEY, BTN_WEST, 1);
    CHECK(shows(&out, OG_PAD_PLAYSTATION, OG_PAD_BIT(OG_PAD_WEST)));
    ioctl(sony, UI_DEV_DESTROY);
    close(sony);
    CHECK(shows(&out, OG_PAD_XBOX, 0));
    ioctl(xbox, UI_DEV_DESTROY);
    close(xbox);
    bool gone = false;
    for (int i = 0; i < 100 && !gone; i++) { gone = !og_pad_read(&out); og_sleep_ms(10); }
    CHECK(gone && !out.buttons);
    puts("A virtual controller was tested.");
}
#endif

int main(void) {
    cl_settings_defaults(&settings);
    test_sticks();
    test_buttons();
    test_screens();
    test_who_plays();
    test_names();
    test_sony();

    /* Whether or not a controller is connected here. */
    OgPad out;
    for (int i = 0; i < 20; i++) {
        bool found = og_pad_read(&out);
        CHECK(found || !out.buttons);
        og_sleep_ms(1);
    }
    og_pad_bump(0, 0);
#ifdef __APPLE__
    test_apple();
#elif defined(__linux__)
    test_linux();
#endif
    og_pad_close();
    printf("%u checks, %u failures\n", checks, failures);
    return failures != 0;
}
