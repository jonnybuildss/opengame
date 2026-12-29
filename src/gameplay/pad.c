#include "pad.h"

static ClPadUse pad_use(const App *a) {
    if (a->ui.typing) return CL_PAD_TYPE;
    if (a->screen == SCR_MAP) return CL_PAD_MAP;
    if (a->screen != SCR_PLAY) return CL_PAD_MENU;
    return a->city.driving ? CL_PAD_DRIVE : building_active(a) ? CL_PAD_BUILD : CL_PAD_WALK;
}

/* The keyboard on the screen: a button on a text field opens it, and what is chosen
 * there arrives as if it had been typed. */
static void typing(App *a) {
    AppUI *u = &a->ui;
    OgInput *in = &u->in;
    if (!a->pad.active || !u->field_focused) u->typing = false;
    u->type_chosen = false;
    if (!u->typing) {
        if (a->pad.active && u->field_focused && in->pressed[OG_KEY_ENTER] && a->screen != SCR_PLAY) {
            u->typing = u->follow_focus = true;
            in->pressed[OG_KEY_ENTER] = false;
        }
        return;
    }
    if (in->pressed[OG_KEY_ESCAPE]) u->typing = false;
    if (in->pressed[OG_KEY_ENTER]) u->type_chosen = true;
    /* This button also confirms the text, which sends a chat message. */
    in->pressed[OG_KEY_ENTER] = !u->typing && a->pad.held & OG_PAD_BIT(OG_PAD_START);
    in->pressed[OG_KEY_ESCAPE] = false;
    if (u->typed && in->text_len + 1 < sizeof(in->text)) {
        in->text[in->text_len++] = u->typed;
        in->text[in->text_len] = 0;
    }
    u->typed = 0;
}

void app_controller(App *a, double dt) {
    OgInput *in = &a->ui.in;
    ClPad *p = &a->pad;
    OgPad state;
    bool connected = og_pad_read(&state), was_active = p->active;
    if (!in->focused) {
        /* Another program is in front. */
        OgPadKind kind = state.kind;
        memset(&state, 0, sizeof(state));
        state.kind = kind;
    }
    if (a->ui.binding >= 0) {
        /* Only keys can be assigned here. The button that goes back gives up. */
        if (state.buttons & (OG_PAD_BIT(OG_PAD_EAST) | OG_PAD_BIT(OG_PAD_START))) a->ui.binding = -1;
        p->ignored = ~0u;
    }
    cl_pad_update(p, connected ? &state : NULL, pad_use(a), a->settings.keys,
                  (float)a->settings.pad_sensitivity / 50, dt, in);
    typing(a);
    if (was_active && !connected && a->screen == SCR_PLAY) {
        app_screen(a, SCR_PAUSE);
        app_notice(a, "The controller was disconnected.");
    }
    if (!p->active) return;
    if (a->now >= a->keep_awake) {
        og_keep_awake();
        a->keep_awake = a->now + 30;
    }
    if (p->use == CL_PAD_MAP && p->pointer_x >= 0) {
        in->mouse_x = (int)(p->pointer_x * (float)a->renderer.width);
        in->mouse_y = (int)(p->pointer_y * (float)a->renderer.height);
    }
}

void app_bump(App *a, float strength, float seconds) {
    if (a->pad.active && a->settings.vibration) og_pad_bump(strength, seconds);
}

void app_pointer(App *a, int x, int y) {
    AppUI *u = &a->ui;
    ClPad *p = &a->pad;
    if (!p->active || a->renderer.width <= 0 || a->renderer.height <= 0) return;
    if (p->pointer_x < 0) {
        p->pointer_x = OG_CLAMP((float)x * u->scale / (float)a->renderer.width, 0.0f, 1.0f);
        p->pointer_y = OG_CLAMP((float)y * u->scale / (float)a->renderer.height, 0.0f, 1.0f);
    }
    x = (int)(p->pointer_x * (float)a->renderer.width / u->scale);
    y = (int)(p->pointer_y * (float)a->renderer.height / u->scale);
    ui_rect(u, x - 12, y - 2, 25, 5, 0x101820, 256);
    ui_rect(u, x - 2, y - 12, 5, 25, 0x101820, 256);
    ui_rect(u, x - 11, y - 1, 23, 3, 0xffffff, 256);
    ui_rect(u, x - 1, y - 11, 3, 23, 0xffffff, 256);
}

void app_controller_help(App *a) {
    static const struct { int button; const char *use; } uses[] = {
        {OG_PAD_SOUTH, "Jump, handbrake"}, {OG_PAD_WEST, "Talk / interact, horn"},
        {OG_PAD_NORTH, "Enter / exit car"}, {OG_PAD_RIGHT_TRIGGER, "Accelerate, place block"},
        {OG_PAD_LEFT_TRIGGER, "Brake / reverse, break block"}, {OG_PAD_LEFT_STICK, "Sprint"},
        {OG_PAD_RIGHT_STICK, "Switch camera"}, {OG_PAD_BACK, "Map"},
        {OG_PAD_UP, "Phone"}, {OG_PAD_DOWN, "Chat"}, {OG_PAD_START, "Pause"},
        {OG_PAD_RIGHT_SHOULDER, "Build mode, handbrake"}, {OG_PAD_LEFT_SHOULDER, "Blocks and crafting"},
        {OG_PAD_LEFT, "Previous radio station or block"}, {OG_PAD_RIGHT, "Next radio station or block"}
    };
    char line[160];
    if (!a->pad.connected) {
        ui_label(a, "Controllers work as soon as you connect them.");
        return;
    }
    ui_label_color(a, "Controller", 0xffffff);
    ui_label(a, "Left stick: walk and steer. Right stick: look around.");
    for (size_t i = 0; i < OG_ARRAY_LEN(uses); i++) {
        snprintf(line, sizeof(line), "%s: %s", cl_pad_button(a->pad.kind, uses[i].button), ui_tr(&a->ui, uses[i].use));
        ui_label(a, line);
    }
}

const char *app_controller_hint(const App *a, char *out, size_t cap) {
    OgPadKind k = a->pad.kind;
    const char *camera = cl_pad_button(k, OG_PAD_RIGHT_STICK), *map = cl_pad_button(k, OG_PAD_BACK);
    const char *car = cl_pad_button(k, OG_PAD_NORTH), *phone = cl_pad_button(k, OG_PAD_UP);
    if (a->city.driving)
        snprintf(out, cap, "%s Accelerate   %s Brake / reverse   Left stick Steer   %s Horn   D-pad Radio   "
                 "%s Exit   %s Camera   %s Map   %s Phone", cl_pad_button(k, OG_PAD_RIGHT_TRIGGER),
                 cl_pad_button(k, OG_PAD_LEFT_TRIGGER), cl_pad_button(k, OG_PAD_WEST), car, camera, map, phone);
    else if (building_active(a))
        snprintf(out, cap, "Left stick Move   %s Jump   %s Camera   %s Map   %s Phone",
                 cl_pad_button(k, OG_PAD_SOUTH), camera, map, phone);
    else
        snprintf(out, cap, "Left stick Move   %s Jump   %s Talk   %s Drive   %s Build   %s Camera   %s Map   %s Phone",
                 cl_pad_button(k, OG_PAD_SOUTH), cl_pad_button(k, OG_PAD_WEST), car,
                 cl_pad_button(k, OG_PAD_RIGHT_SHOULDER), camera, map, phone);
    return out;
}

static bool pushed(const AppUI *u, int key) {
    return u->in.pressed[key] || (u->repeat && u->repeat_key == key);
}

static void keyboard(App *a, int vw, int vh) {
    static const char *const rows[] = {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm,.?", "!-_:;/@#()"};
    enum { ROWS = OG_ARRAY_LEN(rows), COLUMNS = 10, SIZE = 32 };
    AppUI *u = &a->ui;
    u->type_row = (u->type_row + ROWS + pushed(u, OG_KEY_DOWN) - pushed(u, OG_KEY_UP)) % ROWS;
    u->type_column = (u->type_column + COLUMNS + pushed(u, OG_KEY_RIGHT) - pushed(u, OG_KEY_LEFT)) % COLUMNS;
    if (u->in.pressed[OG_KEY_SHIFT]) u->type_capitals = !u->type_capitals;

    int w = COLUMNS * SIZE + 20, x = (vw - w) / 2, y = vh - APP_KEYBOARD_HEIGHT + 4;
    ui_round(u, x, y, w, APP_KEYBOARD_HEIGHT - 12, 10, 0x0b1420, 256);
    for (int row = 0; row < ROWS; row++) {
        for (int column = 0; column < COLUMNS; column++) {
            char key[2] = {rows[row][column], 0};
            if (u->type_capitals && key[0] >= 'a' && key[0] <= 'z') key[0] = (char)(key[0] - 'a' + 'A');
            bool here = row == u->type_row && column == u->type_column;
            int kx = x + 10 + column * SIZE, ky = y + 8 + row * SIZE;
            ui_round(u, kx + 1, ky + 1, SIZE - 2, SIZE - 2, 5, here ? 0x35658a : 0x1c2f43, 256);
            ui_text(u, kx + 10, ky + 8, key, 0xffffff, 2);
            if (here && u->type_chosen) {
                u->typed = key[0];
                cl_audio_play(&a->audio, CL_SND_CLICK, .25f, 0);
            }
        }
    }
    char line[160];
    OgPadKind k = a->pad.kind;
    bool nintendo = k == OG_PAD_NINTENDO, chat = a->screen == SCR_CHAT;
    int done = chat ? OG_PAD_START : nintendo ? OG_PAD_SOUTH : OG_PAD_EAST;
    snprintf(line, sizeof(line), "%s Type   %s Erase   %s Space   %s Capitals   %s %s",
             cl_pad_button(k, nintendo ? OG_PAD_EAST : OG_PAD_SOUTH), cl_pad_button(k, OG_PAD_WEST),
             cl_pad_button(k, OG_PAD_NORTH), cl_pad_button(k, OG_PAD_LEFT_SHOULDER),
             cl_pad_button(k, done), chat ? "Send" : "Done");
    ui_text(u, x + (w - ui_text_width(u, line, 1.1f)) / 2, y + 8 + ROWS * SIZE + 8, line, 0xb9c8d6, 1.1f);
}

void app_controller_menu(App *a) {
    AppUI *u = &a->ui;
    if (!a->pad.active || a->screen == SCR_PLAY || u->scale <= 0) return;
    int vw = (int)((float)a->renderer.width / u->scale), vh = (int)((float)a->renderer.height / u->scale);
    if (u->typing) {
        keyboard(a, vw, vh);
        return;
    }
    char line[96];
    OgPadKind k = a->pad.kind;
    bool nintendo = k == OG_PAD_NINTENDO;
    const char *confirm = cl_pad_button(k, nintendo ? OG_PAD_EAST : OG_PAD_SOUTH);
    const char *cancel = cl_pad_button(k, nintendo ? OG_PAD_SOUTH : OG_PAD_EAST);
    if (u->binding >= 0) snprintf(line, sizeof(line), "%s %s", cancel, ui_tr(u, "Cancel"));
    else snprintf(line, sizeof(line), "%s %s   %s %s", confirm,
                  ui_tr(u, a->screen == SCR_MAP ? "Set waypoint" : u->field_focused ? "Type" : "Select"),
                  cancel, ui_tr(u, a->screen == SCR_MAP ? "Close map" : "Back"));
    int w = ui_text_width(u, line, 1.4f);
    ui_round(u, vw - w - 32, vh - 34, w + 20, 24, 6, 0x111b26, 220);
    ui_text(u, vw - w - 22, vh - 27, line, 0xe4eaf0, 1.4f);
}
