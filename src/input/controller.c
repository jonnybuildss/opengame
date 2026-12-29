#include "og/client.h"
#include "og/controller.h"

#define REST .16f          /* sticks do not rest exactly in the middle, */
#define EDGE .94f          /* and some do not reach the edge */
#define LOOK_SPEED 3.4f    /* radians per second */
#define POINTER_SPEED .55f /* screens per second */

/* The left stick also counts as four buttons, for menus. */
enum { STICK_UP = OG_PAD_BUTTONS, STICK_DOWN, STICK_LEFT, STICK_RIGHT };

/* How far something has moved on its way from the rest to the edge, 0 to 1. */
static float travel(float amount) {
    return OG_CLAMP((amount - REST) / (EDGE - REST), 0.0f, 1.0f);
}

static void stick(float x, float y, float *out_x, float *out_y) {
    float length = sqrtf(x * x + y * y);
    float scale = length > 0 ? travel(length) / length : 0;
    *out_x = x * scale;
    *out_y = y * scale;
}

/* All buttons that are down. The sticks and triggers have to come back further than
 * they had to go, or they would flicker on the way. */
static uint32_t buttons_down(const ClPad *p, const OgPad *s) {
    uint32_t down = s->buttons & (OG_PAD_BIT(OG_PAD_LEFT_TRIGGER) - 1);
    if (s->left_trigger > (p->held & OG_PAD_BIT(OG_PAD_LEFT_TRIGGER) ? .4f : .6f))
        down |= OG_PAD_BIT(OG_PAD_LEFT_TRIGGER);
    if (s->right_trigger > (p->held & OG_PAD_BIT(OG_PAD_RIGHT_TRIGGER) ? .4f : .6f))
        down |= OG_PAD_BIT(OG_PAD_RIGHT_TRIGGER);

    const struct { int button; float amount; } ways[] = {
        {STICK_UP, s->left_y}, {STICK_DOWN, -s->left_y}, {STICK_LEFT, -s->left_x}, {STICK_RIGHT, s->left_x}
    };
    int most = 0;
    for (int i = 0; i < 4; i++) {
        if (p->held & OG_PAD_BIT(ways[i].button) && ways[i].amount > .4f)
            return down | OG_PAD_BIT(ways[i].button);
        if (ways[i].amount > ways[most].amount) most = i;
    }
    return ways[most].amount > .6f ? down | OG_PAD_BIT(ways[most].button) : down;
}

static bool keyboard_or_mouse(ClPad *p, const OgInput *in) {
    /* A desk that shakes moves the mouse a little. */
    bool used = abs(in->mouse_x - p->mouse_x) > 2 || abs(in->mouse_y - p->mouse_y) > 2 ||
                fabsf(in->mouse_dx) + fabsf(in->mouse_dy) > 2 || in->wheel || in->text_len ||
                in->mouse_pressed[0] || in->mouse_pressed[1] || in->mouse_pressed[2];
    for (int i = 0; i < OG_KEY_COUNT && !used; i++) used = in->pressed[i];
    p->mouse_x = in->mouse_x;
    p->mouse_y = in->mouse_y;
    return used;
}

typedef struct { int button, key; } Button;

/* The triggers and shoulder buttons build on foot, the others only in build mode. */
static const Button building[] = {
    {OG_PAD_RIGHT_SHOULDER, 'B'}, {OG_PAD_LEFT_SHOULDER, 'C'},
    {OG_PAD_RIGHT_TRIGGER, 'G'}, {OG_PAD_LEFT_TRIGGER, 'X'},
    {OG_PAD_EAST, 'R'}, {OG_PAD_WEST, 'Z'}, {OG_PAD_NORTH, 'Q'}
};
enum { BUILDING_ON_FOOT = 4 };

static void press(uint32_t down, const Button *buttons, size_t count, bool *want) {
    for (size_t i = 0; i < count; i++)
        if (down & OG_PAD_BIT(buttons[i].button)) want[buttons[i].key] = true;
}

static void play(ClPad *p, const OgPad *s, uint32_t down, uint32_t pressed, const int *keys, OgInput *in, bool *want) {
    const Button always[] = {
        {OG_PAD_SOUTH, keys[CL_ACT_JUMP]}, /* the handbrake in a car */
        {OG_PAD_DOWN, keys[CL_ACT_CHAT]}, {OG_PAD_START, keys[CL_ACT_PAUSE]},
        {OG_PAD_BACK, 'M'}, {OG_PAD_UP, OG_KEY_TAB}, {OG_PAD_RIGHT_STICK, 'V'}
    };
    const Button city[] = {
        {OG_PAD_WEST, keys[CL_ACT_INVENTORY]}, /* talk, or the horn of a car */
        {OG_PAD_NORTH, keys[CL_ACT_REMOVE]},   /* get into a car or out of it */
        {OG_PAD_LEFT, keys[CL_ACT_PREVIOUS]}, {OG_PAD_RIGHT, keys[CL_ACT_NEXT]} /* the radio */
    };
    bool build = p->use == CL_PAD_BUILD;
    press(down, always, OG_ARRAY_LEN(always), want);
    if (!build) press(down, city, OG_ARRAY_LEN(city), want);

    if (p->use == CL_PAD_DRIVE) {
        /* Small movements steer finely. */
        float x = travel(fabsf(s->left_x));
        p->steer = copysignf(x * sqrtf(x), s->left_x);
        p->gas = OG_CLAMP((s->right_trigger - .06f) / .88f, 0.0f, 1.0f);
        p->brake = OG_CLAMP((s->left_trigger - .06f) / .88f, 0.0f, 1.0f);
        if (down & OG_PAD_BIT(OG_PAD_RIGHT_SHOULDER)) want[keys[CL_ACT_JUMP]] = true;
        return;
    }
    stick(s->left_x, s->left_y, &p->move_x, &p->move_y);
    press(down, building, build ? OG_ARRAY_LEN(building) : BUILDING_ON_FOOT, want);
    if (build) {
        /* Another block. Sprinting also descends in the air, so it ends with the button. */
        in->wheel += !!(pressed & OG_PAD_BIT(OG_PAD_RIGHT)) - !!(pressed & OG_PAD_BIT(OG_PAD_LEFT));
        p->sprint = down & OG_PAD_BIT(OG_PAD_LEFT_STICK);
    } else {
        if (pressed & OG_PAD_BIT(OG_PAD_LEFT_STICK)) p->sprint = !p->sprint;
        if (p->move_x * p->move_x + p->move_y * p->move_y < .25f) p->sprint = false;
    }
    if (p->sprint) want[keys[CL_ACT_SPRINT]] = true;
}

static void menu(ClPad *p, const OgPad *s, uint32_t down, uint32_t pressed, float dt, OgInput *in, bool *want) {
    /* Nintendo prints A on the right button and expects it to confirm. */
    bool nintendo = s->kind == OG_PAD_NINTENDO;
    uint32_t confirm = OG_PAD_BIT(nintendo ? OG_PAD_EAST : OG_PAD_SOUTH);
    uint32_t cancel = OG_PAD_BIT(nintendo ? OG_PAD_SOUTH : OG_PAD_EAST) | OG_PAD_BIT(OG_PAD_START);
    float x, y;
    if (p->use == CL_PAD_MAP) {
        stick(s->left_x, s->left_y, &x, &y);
        if (p->pointer_x >= 0) {
            float step = POINTER_SPEED * sqrtf(x * x + y * y) * dt;
            p->pointer_x = OG_CLAMP(p->pointer_x + x * step * .5625f, 0.0f, 1.0f); /* wide screens */
            p->pointer_y = OG_CLAMP(p->pointer_y - y * step, 0.0f, 1.0f);
            if (pressed & confirm) in->mouse_pressed[0] = true;
        }
        want[OG_KEY_ESCAPE] = down & (cancel | OG_PAD_BIT(OG_PAD_BACK));
        return;
    }
    want[OG_KEY_UP] = down & (OG_PAD_BIT(OG_PAD_UP) | OG_PAD_BIT(STICK_UP));
    want[OG_KEY_DOWN] = down & (OG_PAD_BIT(OG_PAD_DOWN) | OG_PAD_BIT(STICK_DOWN));
    want[OG_KEY_LEFT] = down & (OG_PAD_BIT(OG_PAD_LEFT) | OG_PAD_BIT(STICK_LEFT));
    want[OG_KEY_RIGHT] = down & (OG_PAD_BIT(OG_PAD_RIGHT) | OG_PAD_BIT(STICK_RIGHT));
    want[OG_KEY_ENTER] = down & confirm;
    want[OG_KEY_ESCAPE] = down & cancel;
    if (p->use == CL_PAD_TYPE) {
        want[OG_KEY_BACKSPACE] = down & OG_PAD_BIT(OG_PAD_WEST);
        want[OG_KEY_SHIFT] = down & (OG_PAD_BIT(OG_PAD_LEFT_SHOULDER) | OG_PAD_BIT(OG_PAD_RIGHT_SHOULDER));
        if (pressed & OG_PAD_BIT(OG_PAD_NORTH) && in->text_len + 1 < sizeof(in->text)) {
            in->text[in->text_len++] = ' ';
            in->text[in->text_len] = 0;
        }
        return;
    }
    stick(s->right_x, s->right_y, &x, &y);
    p->scroll = y == 0 ? 0 : p->scroll + y * dt * 14;
    int steps = (int)p->scroll;
    in->wheel += steps;
    p->scroll -= (float)steps;
}

void cl_pad_update(ClPad *p, const OgPad *state, ClPadUse use, const int *keys,
                   float sensitivity, double dt, OgInput *in) {
    OgPad nothing;
    memset(&nothing, 0, sizeof(nothing));
    nothing.kind = p->kind;
    const OgPad *s = state ? state : &nothing;
    bool others = keyboard_or_mouse(p, in);
    uint32_t held = buttons_down(p, s);
    if (use != p->use) {
        /* Whatever is still down was meant for the screen before. */
        p->ignored |= p->held;
        p->use = use;
        p->pointer_x = p->pointer_y = -1;
        p->sprint = false;
        p->scroll = 0;
    }
    p->ignored &= held;
    uint32_t down = held & ~p->ignored, pressed = held & ~p->held;
    p->held = held;
    p->kind = s->kind;
    p->connected = state != NULL;
    if (others || !state) p->active = false;
    if (pressed || fabsf(s->left_x) + fabsf(s->left_y) > .6f || fabsf(s->right_x) + fabsf(s->right_y) > .6f)
        p->active = true;

    bool want[OG_KEY_COUNT] = {false};
    float time = (float)OG_CLAMP(dt, 0.0, .1);
    p->move_x = p->move_y = p->turn_x = p->turn_y = p->steer = p->gas = p->brake = 0;
    if (use == CL_PAD_WALK || use == CL_PAD_DRIVE || use == CL_PAD_BUILD) {
        play(p, s, down, pressed, keys, in, want);
        float x, y;
        stick(s->right_x, s->right_y, &x, &y);
        /* Small movements aim, large ones turn around. */
        float speed = LOOK_SPEED * sensitivity * sqrtf(x * x + y * y) * time;
        p->turn_x = x * speed;
        p->turn_y = y * speed * .65f;
    } else menu(p, s, down, pressed, time, in, want);

    for (int i = 1; i < OG_KEY_COUNT; i++) {
        if (want[i]) {
            if (!p->keys[i] && !in->down[i]) in->pressed[i] = true;
            in->down[i] = true;
        } else if (p->keys[i] && !in->down[i]) in->released[i] = true;
        p->keys[i] = want[i];
    }
}

const char *cl_pad_button(OgPadKind kind, int button) {
    static const char *const names[][OG_PAD_BUTTONS] = {
        {"A", "B", "X", "Y", "LB", "RB", "View", "Menu", "LS", "RS",
         "D-pad up", "D-pad down", "D-pad left", "D-pad right", "LT", "RT"},
        {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "Share", "Options", "L3", "R3",
         "D-pad up", "D-pad down", "D-pad left", "D-pad right", "L2", "R2"},
        {"B", "A", "Y", "X", "L", "R", "-", "+", "LS", "RS",
         "D-pad up", "D-pad down", "D-pad left", "D-pad right", "ZL", "ZR"}
    };
    if (button < 0 || button >= OG_PAD_BUTTONS || (size_t)kind >= OG_ARRAY_LEN(names)) return "";
    return names[kind][button];
}

const char *cl_pad_key(const ClPad *p, const char *key) {
    static const struct { const char *key; int button; } others[] = {
        {"E", OG_PAD_WEST}, {"Esc", OG_PAD_START}, {"Space", OG_PAD_SOUTH}, {"Shift", OG_PAD_LEFT_STICK}
    };
    if (!p->active) return key;
    for (size_t i = 0; i < OG_ARRAY_LEN(others); i++)
        if (!strcmp(key, others[i].key)) return cl_pad_button(p->kind, others[i].button);
    for (size_t i = 0; i < OG_ARRAY_LEN(building); i++)
        if (key[0] == building[i].key && !key[1]) return cl_pad_button(p->kind, building[i].button);
    return key;
}

const char *cl_pad_hint(const ClPad *p, const char *text, char *out, size_t cap) {
    if (!p->active || !cap) return text;
    size_t n = 0;
    for (const char *c = text; *c && n + 1 < cap; c++) {
        bool first = c == text || (c - text >= 2 && c[-1] == ' ' && c[-2] == ' ');
        int button = c[0] == 'E' ? OG_PAD_WEST : c[0] == 'F' ? OG_PAD_NORTH : -1;
        if (!first || button < 0 || c[1] != ' ' || c[2] != ' ') {
            out[n++] = *c;
            continue;
        }
        for (const char *name = cl_pad_button(p->kind, button); *name && n + 1 < cap; name++) out[n++] = *name;
    }
    out[n] = 0;
    return out;
}
