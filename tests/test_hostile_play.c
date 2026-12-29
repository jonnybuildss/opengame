/* A guest shows whatever world the host sends, and plays in it. This test opens the menus,
 * the map, and the view with well-formed worlds that a dishonest host has filled with odd
 * numbers, and presses any keys.
 *
 *     test_hostile_play [seconds for each part] [seed] [part]
 */
#define P_COUNT PAGE_COUNT /* the pages of the economy; in hostile.h, these are people */
#include "../src/gameplay/building_ui.h"
#include "../src/gameplay/runtime.h"
#undef P_COUNT
#include "hostile.h"
#include "../src/networking/internal.h"

static App *a;
static OgWorld sample_storage, *sample = &sample_storage, *target;

/* What shows something of the world. */
static const AppScreen screens[] = {SCR_PLAY, SCR_PLAY, SCR_MAP, SCR_PHONE, SCR_DIALOGUE, SCR_BUILDING,
                                    SCR_CIV, SCR_CIV, SCR_CIV, SCR_CIV, SCR_PLAYERS, SCR_RESOURCES};

static bool start(const char *dir) {
    a = (App *)og_calloc(1, sizeof(*a));
    target = og_world_new();
    if (!a || !target) return false;
    sample_world(sample);
    og_copy(a->data_dir, sizeof(a->data_dir), dir);
    og_path(a->identity_path, sizeof(a->identity_path), dir, "identity.key");
    og_path(a->settings_path, sizeof(a->settings_path), dir, "settings.cfg");
    cl_settings_defaults(&a->settings);
    a->settings.ui_scale = 50; /* the same menus with fewer pixels, which take most of the time */
    a->opt.headless = a->opt.no_updates = a->opt.no_audio = a->opt.loopback = true;
    a->identity = people[P_OWNER];
    if (!cl_assets_init(&a->assets, dir, false, 0) || !cl_stream_init(&a->stream) ||
        !cl_renderer_resize(&a->renderer, 320, 180, .5f)) return false;
    cl_audio_init(&a->audio, a->assets.sounds);
    app_apply_settings(a, false);

    OgSessionConfig c;
    og_session_config_defaults(&c);
    c.port = 0;
    c.loopback_only = true;
    c.discovery = false;
    OgWorld *w = og_world_new();
    if (!w || !og_world_copy(w, sample)) return false;
    a->session = og_session_create(w, NULL, &a->identity, &c);
    og_world_delete(w);
    if (!a->session) return false;
    for (int i = 0; i < 600 && !a->player_ready; i++) app_tick(a, 1.0 / 60);
    return a->player_ready;
}

static void press(int key) { a->ui.in.pressed[key] = a->ui.in.down[key] = true; }

static void frame(void) {
    static const int keys[] = {OG_KEY_ENTER, OG_KEY_ENTER, OG_KEY_ENTER, OG_KEY_LEFT, OG_KEY_RIGHT, OG_KEY_DOWN,
                               OG_KEY_UP, OG_KEY_SPACE, 'W', 'E', 'G', 'X', 'C', 'B', 'R', 'Z', 'Q', 'M', 'O', 'P', 'T'};
    const double dt = 1.0 / 60;
    a->now += dt;
    a->ui.in.focused = true;
    for (uint32_t n = pick(3); n; n--) press(keys[pick(OG_ARRAY_LEN(keys))]);
    if (pick(2)) a->ui.focus = (int)pick(40);
    process_input(a);
    if (!a->session) exit(1);
    app_tick(a, dt);
    if (pick(24)) ui_draw(a);
    else app_render(a, 1);
    memset(&a->ui.in, 0, sizeof(a->ui.in));
    if (!pick(4)) og_session_update(a->session, dt);
    CHECK(og_world_validate(a->session->world));
}

/* Showing something does not change it. */
static void look(void) {
    uint8_t was[32], is[32];
    world_hash(was, a->session->world);
    ui_draw(a);
    world_hash(is, a->session->world);
    CHECK(!memcmp(was, is, 32));
}

static void show(void) {
    OgWriter w;
    og_writer_init(&w, 1 << 20);
    CHECK(og_world_copy(target, sample));
    odd_numbers(target);
    bool accepted = og_world_encode_format(target, &w, OG_SAVE_EXTENDED);
    if (!pick(16)) damage(&w);
    uint8_t *data = exact(w.data, w.len);
    accepted = accepted && og_world_decode(target, data, w.len);
    free(data);
    og_writer_free(&w);
    if (!accepted || og_world_member(target, a->identity.public_key) < 0) return;
    if (pick(8)) {
        played++;
        check_references(target);
    } else play(target);
    /* What was chosen in the menus stays the same when the world changes. */
    CHECK(og_world_copy(a->session->world, target) && og_world_copy(a->session->replicated, target));
    for (int n = 0; n < 8; n++) {
        bool known = false;
        for (size_t i = 0; i < OG_ARRAY_LEN(screens); i++) known |= a->screen == screens[i];
        if (!known || !pick(3)) {
            a->screen = screens[pick(OG_ARRAY_LEN(screens))];
            if (!pick(3)) a->civ.page = (int)pick(PAGE_COUNT);
            if (!pick(8)) a->civ.world_map = !a->civ.world_map;
            if (!pick(8)) a->city.phone_tab = (int)pick(6);
        }
        frame();
        if (!pick(4)) look();
    }
    if (!pick(32)) cl_stream_update(&a->stream, a->session, &a->assets, a->body.position, 1, 4, true);
}

int main(int argc, char **argv) {
    static const Part parts[] = {{"show", 500, show}};
    char dir[CL_PATH], hex[17];
    uint8_t random[8];
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    if (!og_random(random, sizeof(random))) return 1;
    og_hex_encode(random, 8, hex);
    snprintf(dir, sizeof(dir), "%s/opengame-hostile-play-%s", tmp, hex);
    if (!og_mkdirs(dir) || !start(dir)) {
        fprintf(stderr, "Could not start the game\n");
        return 1;
    }
    int result = run_parts(parts, OG_ARRAY_LEN(parts), argc, argv);
    og_session_destroy(a->session);
    cl_stream_free(&a->stream, NULL);
    cl_renderer_free(&a->renderer);
    cl_mesh_free(&a->character);
    building_free(a);
    city_free(a);
    cl_assets_free(&a->assets);
    og_free(a);
    return result;
}
