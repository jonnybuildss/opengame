/* Play the game with a scripted controller. Give a directory to get pictures of it. */
#include "../src/gameplay/pad.h"
#include "../src/gameplay/runtime.h"
#include "../src/gameplay/building_ui.h"
#include "../src/networking/internal.h"
#include "og/building.h"

static App *a;
static OgPad pad;
static bool plugged;
static float bumped;
static int awake;
static const char *pictures;
static unsigned checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

/* These take the place of the real controller. */
bool og_pad_read(OgPad *out) { *out = pad; return plugged; }
void og_pad_bump(float strength, float seconds) { (void)seconds; bumped = OG_MAX(bumped, strength); }
void og_pad_close(void) {}
void og_keep_awake(void) { awake++; }

static void frame(void) {
    const double dt = 1.0 / 60;
    OgInput *in = &a->ui.in;
    a->now += dt;
    in->focused = true;
    app_controller(a, dt);
    process_input(a);
    if (a->session) {
        /* The host limits how far players move in real time. This test runs faster. */
        a->session->players[0].move_budget = 30;
        a->session->players[0].last_move = og_time();
        app_tick(a, dt);
        og_session_update(a->session, dt);
        if (!a->player_ready) app_tick(a, 0);
    }
    if (pictures && a->session && a->player_ready)
        cl_stream_update(&a->stream, a->session, &a->assets, a->body.position, 4, 20, true);
    /* Menus read their input while they are drawn. Drawing the city takes long and changes nothing. */
    static unsigned drawn;
    if (pictures || a->screen != SCR_PLAY || drawn++ % 8 == 0) app_render(a, 1);
    /* The window starts every frame with the keys that are really down: none. */
    memset(in, 0, sizeof(*in));
}

static void frames(int n) { while (n-- > 0) frame(); }

static void tap(int button) {
    pad.buttons |= OG_PAD_BIT(button);
    frame();
    pad.buttons &= ~OG_PAD_BIT(button);
    frame();
}

static void picture(const char *name) {
    char path[CL_PATH];
    if (!pictures) return;
    app_render(a, 1);
    snprintf(path, sizeof(path), "%s/%s.ppm", pictures, name);
    if (!cl_write_image(path, a->renderer.pixels, a->renderer.width, a->renderer.height)) puts("no picture");
}

static double speed(void) { return hypot(a->body.velocity.x, a->body.velocity.z); }

static void place(OgVec3 p, float yaw) {
    OgSession *s = a->session;
    int i = og_world_member(s->world, a->identity.public_key);
    OgMember *members[] = {&s->world->members[i], &s->replicated->members[i]};
    for (int m = 0; m < 2; m++) {
        members[m]->x = p.x; members[m]->y = p.y; members[m]->z = p.z;
        members[m]->yaw = yaw;
    }
    og_body_init(&a->body, p);
    a->previous_position = p;
    a->yaw = yaw;
}

static bool start(const char *dir) {
    a = og_calloc(1, sizeof(*a));
    if (!a) return false;
    og_copy(a->data_dir, sizeof(a->data_dir), dir);
    og_path(a->identity_path, sizeof(a->identity_path), dir, "identity.key");
    og_path(a->settings_path, sizeof(a->settings_path), dir, "settings.cfg");
    cl_settings_defaults(&a->settings);
    a->opt.headless = a->opt.no_updates = a->opt.no_audio = true;
    a->opt.width = 1280;
    a->opt.height = 720;
    a->create_access = OG_ACCESS_INVITE;
    if (!og_identity_load(&a->identity, a->identity_path, "Tester") || !cl_assets_init(&a->assets, dir, false, 0) ||
        !cl_stream_init(&a->stream) || !cl_renderer_resize(&a->renderer, 1280, 720, .5f)) return false;
    cl_audio_init(&a->audio, a->assets.sounds);
    app_apply_settings(a, false);
    app_screen(a, SCR_MAIN);
    return true;
}

static void menus(void) {
    frames(3);
    CHECK(!a->pad.active && a->ui.focus == 0);
    plugged = true;
    frame();
    CHECK(a->pad.connected && !a->pad.active);
    tap(OG_PAD_DOWN);
    CHECK(a->pad.active && a->ui.focus == 1 && awake == 1);
    pad.left_y = 1; /* the stick works as well */
    frames(2);
    pad.left_y = 0;
    frames(2);
    CHECK(a->ui.focus == 0);
    picture("menu");
    tap(OG_PAD_DOWN); /* below "Play" */
    tap(OG_PAD_SOUTH);
    CHECK(a->screen == SCR_CREATE);

    /* Write a name for the world without a keyboard. */
    a->world_name[0] = 0;
    frames(2);
    CHECK(a->ui.field_focused);
    tap(OG_PAD_SOUTH);
    CHECK(a->ui.typing);
    a->ui.type_row = a->ui.type_column = 0;
    tap(OG_PAD_LEFT_SHOULDER);
    tap(OG_PAD_DOWN); tap(OG_PAD_SOUTH);    /* Q */
    tap(OG_PAD_LEFT_SHOULDER);
    tap(OG_PAD_RIGHT); tap(OG_PAD_SOUTH);   /* w */
    tap(OG_PAD_NORTH);                      /* space */
    tap(OG_PAD_UP); tap(OG_PAD_SOUTH);      /* 2 */
    tap(OG_PAD_LEFT); tap(OG_PAD_LEFT); tap(OG_PAD_SOUTH); /* 0, around the edge */
    frames(2);
    CHECK(!strcmp(a->world_name, "Qw 20"));
    picture("typing");
    tap(OG_PAD_WEST);
    CHECK(!strcmp(a->world_name, "Qw 2"));
    CHECK(a->ui.focus == 0 && a->screen == SCR_CREATE);
    tap(OG_PAD_EAST);
    CHECK(!a->ui.typing && a->screen == SCR_CREATE);
    a->ui.in.pressed['K'] = true; /* the player takes the keyboard */
    frame();
    CHECK(!a->pad.active);
    tap(OG_PAD_EAST);
    CHECK(a->screen == SCR_MAIN);

    /* Keys cannot be changed to buttons. */
    app_screen(a, SCR_CONTROLS);
    a->ui.binding = CL_ACT_CHAT;
    tap(OG_PAD_SOUTH);
    CHECK(a->ui.binding == CL_ACT_CHAT && a->settings.keys[CL_ACT_CHAT] == 'T');
    tap(OG_PAD_EAST);
    CHECK(a->ui.binding == -1 && a->screen == SCR_CONTROLS && a->settings.keys[CL_ACT_CHAT] == 'T');
    for (int i = 0; i < 40; i++) tap(OG_PAD_DOWN);
    tap(OG_PAD_UP);
    picture("controls");
}

static void walk(void) {
    /* The button that starts the world is still down when the player appears. */
    app_screen(a, SCR_CREATE);
    og_copy(a->world_name, sizeof(a->world_name), "Pad");
    og_copy(a->world_seed, sizeof(a->world_seed), "1");
    frames(2);
    tap(OG_PAD_DOWN); tap(OG_PAD_DOWN); tap(OG_PAD_DOWN); /* seed, access, create */
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    frames(60);
    CHECK(a->player_ready && a->screen == SCR_PLAY && a->pad.use == CL_PAD_WALK);
    CHECK(a->body.grounded && a->pad.held && !a->ui.in.down[OG_KEY_SPACE]);
    pad.buttons = 0;
    frame();
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    frames(3);
    CHECK(a->body.velocity.y > 1);
    pad.buttons = 0;
    frames(90);

    place((OgVec3){0, 8, -40}, 0);
    frames(30);
    pad.left_y = .55f;
    frames(30);
    double slow = speed();
    pad.left_y = 1;
    frames(30);
    double normal = speed();
    tap(OG_PAD_LEFT_STICK);
    frames(30);
    double fast = speed();
    CHECK(slow > 1 && slow < 2.4 && fabs(normal - 3.6) < .05 && fabs(fast - 7) < .1);
    pad.left_y = 0;
    frames(20);
    pad.left_y = 1;
    frames(30);
    CHECK(fabs(speed() - 3.6) < .05); /* standing still ends sprinting */
    pad.left_x = pad.left_y = .72f;
    frames(30);
    CHECK(speed() < 3.61);
    pad.left_x = pad.left_y = 0;

    float yaw = a->yaw, pitch = a->pitch;
    pad.right_x = 1;
    frames(30);
    CHECK(fabsf(yaw - a->yaw - .5f * 3.4f) < .1f && a->pitch == pitch);
    pad.right_x = 0;
    pad.right_y = 1;
    frames(10);
    CHECK(a->pitch > pitch + .2f);
    a->settings.invert_y = 1;
    pitch = a->pitch;
    frames(10);
    CHECK(a->pitch < pitch - .2f);
    a->settings.invert_y = 0;
    pad.right_y = 0;
    pad.right_x = .1f; /* a worn stick */
    yaw = a->yaw;
    frames(30);
    CHECK(a->yaw == yaw);
    pad.right_x = 0;
    a->pitch = 0;
    frames(5);
    picture("walk");
}

static void pull(float *trigger) {
    *trigger = 1;
    frame();
    *trigger = 0;
    frame();
}

static OgEdit last_block; /* the newest one */
static unsigned blocks(void) {
    const OgWorld *w = og_session_world(a->session);
    unsigned n = 0;
    for (uint32_t i = 0; i < w->edit_count; i++) {
        if (w->edits[i].kind != OG_EDIT_BUILD || w->edits[i].value == OG_BLK_AIR) continue;
        last_block = w->edits[i];
        n++;
    }
    return n;
}

/* Down to a button of the menu, counted from the top, and press it. */
static void choose(int button) {
    for (int i = 0; i < 40 && a->ui.focus != button; i++) tap(OG_PAD_DOWN);
    CHECK(a->ui.focus == button);
    tap(OG_PAD_SOUTH);
}

static void build(void) {
    const OgWorld *w = og_session_world(a->session);
    place((OgVec3){400.5, og_world_height(w, 400.5, 400.5) + .1, 400.5}, 0);
    a->pitch = -.7f;
    frames(30);
    tap(OG_PAD_RIGHT_SHOULDER);
    CHECK(building_active(a) && a->pad.use == CL_PAD_BUILD && strstr(a->notice, "RT place/use") != NULL);
    tap(OG_PAD_LEFT_SHOULDER);
    CHECK(a->screen == SCR_BUILDING && a->pad.use == CL_PAD_MENU);
    int me = og_world_member(w, a->identity.public_key);
    CHECK(og_build_mode(w, me) == OG_BUILD_MODE_SURVIVAL);
    choose(3); /* below "Close", "Blocks" and "Craft" is "Mode", */
    choose(7); /* and below the pages is "Switch to creative mode" */
    CHECK(og_build_mode(w, me) == OG_BUILD_MODE_CREATIVE);
    tap(OG_PAD_EAST);
    CHECK(a->screen == SCR_PLAY && building_active(a));

    frames(5);
    CHECK(blocks() == 0);
    pull(&pad.right_trigger);
    CHECK(blocks() == 1);
    OgEdit first = last_block;
    picture("build");
    tap(OG_PAD_WEST); /* undo */
    CHECK(blocks() == 0);
    tap(OG_PAD_RIGHT);
    tap(OG_PAD_EAST);
    pull(&pad.right_trigger);
    CHECK(blocks() == 1 && last_block.value == first.value + 1 && last_block.height != first.height);
    frames(5);
    pull(&pad.left_trigger);
    CHECK(blocks() == 0);

    double y = a->body.position.y;
    pad.buttons = OG_PAD_BIT(OG_PAD_SOUTH);
    frames(60);
    double high = a->body.position.y;
    CHECK(high > y + 3);
    pad.buttons = OG_PAD_BIT(OG_PAD_LEFT_STICK);
    frames(30);
    CHECK(a->body.position.y < high - 1.5);
    pad.buttons = 0;
    double here = a->body.position.y;
    pad.left_y = 1;
    frames(30);
    pad.left_y = 0;
    CHECK(fabs(a->body.position.y - here) < .01); /* it does not keep going down */
    tap(OG_PAD_RIGHT_SHOULDER);
    CHECK(!building_active(a));
    frames(90);
    a->pitch = 0;
}

static void drive(void) {
    OgCar car;
    CHECK(og_city_parked_car(og_session_world(a->session)->seed, 0, 0, 0, &car));
    place((OgVec3){car.position.x + 1.8, 8, car.position.z}, car.yaw);
    frames(60);
    CHECK(strstr(a->city.prompt, "F  Drive car") != NULL);
    picture("car");
    tap(OG_PAD_NORTH);
    frames(30);
    CHECK(a->city.driving && a->pad.use == CL_PAD_DRIVE);

    place((OgVec3){-1.85, 8, -230}, 0);
    a->city.car_yaw = 0;
    a->city.car_speed = 0;
    pad.right_trigger = .5f;
    frames(60);
    double half = a->city.car_speed;
    a->city.car_speed = 0;
    pad.right_trigger = 1;
    frames(60);
    double full = a->city.car_speed;
    CHECK(half > 2 && half < full * .65 && full > 6);
    picture("drive");
    pad.right_trigger = 0;
    pad.left_trigger = .4f;
    frames(20);
    double gentle = full - a->city.car_speed;
    pad.left_trigger = 1;
    double before = a->city.car_speed;
    frames(20);
    CHECK(gentle > .5 && before - a->city.car_speed > gentle * 1.5);
    frames(90);
    CHECK(a->city.car_speed < -1); /* backwards */
    pad.left_trigger = 0;

    a->city.car_speed = 10;
    float yaw = a->city.car_yaw;
    pad.left_x = .3f;
    frames(10);
    float little = yaw - a->city.car_yaw;
    a->city.car_speed = 10;
    yaw = a->city.car_yaw;
    pad.left_x = 1;
    frames(10);
    CHECK(little > 0 && little < .2f * (yaw - a->city.car_yaw));
    pad.left_x = 0;
    place((OgVec3){-1.85, 8, 20}, 0);
    a->city.car_yaw = 1.5707963f;
    a->city.car_speed = 14;
    pad.right_trigger = 1;
    bumped = 0;
    frames(240);
    CHECK(bumped > .5f);
    bumped = 0;
    a->settings.vibration = 0;
    a->city.car_speed = 14;
    frames(120);
    CHECK(bumped == 0);
    a->settings.vibration = 1;
    pad.right_trigger = 0;
    pad.buttons = OG_PAD_BIT(OG_PAD_RIGHT_SHOULDER); /* handbrake */
    frames(90);
    pad.buttons = 0;
    CHECK(fabs(a->city.car_speed) < .01);
    tap(OG_PAD_NORTH);
    frames(60);
    CHECK(!a->city.driving);
}

static void screens(void) {
    tap(OG_PAD_DOWN);
    CHECK(a->screen == SCR_CHAT && a->ui.field_focused);
    tap(OG_PAD_SOUTH);
    a->ui.type_row = 2;
    a->ui.type_column = 5;
    tap(OG_PAD_SOUTH);
    frame();
    CHECK(a->ui.typing && !strcmp(a->chat_input, "h"));
    picture("chat");
    tap(OG_PAD_START);
    CHECK(a->screen == SCR_PLAY && !a->chat_input[0]);

    tap(OG_PAD_UP);
    CHECK(a->screen == SCR_PHONE);
    tap(OG_PAD_EAST);
    CHECK(a->screen == SCR_PLAY);
    a->city.waypoint = false;
    tap(OG_PAD_BACK);
    CHECK(a->screen == SCR_MAP && a->pad.pointer_x > 0);
    float x = a->pad.pointer_x;
    pad.left_x = -1;
    frames(20);
    pad.left_x = 0;
    CHECK(a->pad.pointer_x < x - .05f);
    tap(OG_PAD_SOUTH);
    CHECK(a->city.waypoint);
    picture("map");
    tap(OG_PAD_BACK);
    CHECK(a->screen == SCR_PLAY);
    bool first = a->city.first_person;
    tap(OG_PAD_RIGHT_STICK);
    CHECK(a->city.first_person != first);
    tap(OG_PAD_START);
    CHECK(a->screen == SCR_PAUSE);
    tap(OG_PAD_START);
    CHECK(a->screen == SCR_PLAY);

    app_screen(a, SCR_SETTINGS);
    a->settings_tab = 1;
    frames(2);
    picture("settings");
    app_screen(a, SCR_CONTROLS);
    pad.right_y = -1;
    frames(40);
    CHECK(a->ui.scroll > 100);
    pad.right_y = 0;
    app_screen(a, SCR_PLAY);
    frames(2);
    pad.left_y = 1;
    frames(5);
    plugged = false; /* the battery is empty */
    frames(2);
    CHECK(a->screen == SCR_PAUSE && !a->pad.active && !a->pad.connected && a->notice[0]);
    picture("unplugged");
    pad.left_y = 0;
    plugged = true;
    frame();
    CHECK(!a->pad.active);
}

int main(int argc, char **argv) {
    char dir[CL_PATH], hex[17];
    uint8_t random[8];
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    if (argc > 1) pictures = argv[1];
    if (!og_random(random, sizeof(random))) return 1;
    og_hex_encode(random, 8, hex);
    snprintf(dir, sizeof(dir), "%s/opengame-controller-test-%s", tmp, hex);
    if (!og_mkdirs(dir) || !start(dir)) {
        fprintf(stderr, "Could not start the game\n");
        return 1;
    }
    menus();
    walk();
    if (a->session) {
        build();
        drive();
        screens();
        CHECK(app_close_world(a));
    }
    cl_stream_free(&a->stream, NULL);
    cl_renderer_free(&a->renderer);
    cl_mesh_free(&a->character);
    building_free(a);
    city_free(a);
    cl_assets_free(&a->assets);
    og_free(a);
    printf("%u checks, %u failures\n", checks, failures);
    return failures != 0;
}
