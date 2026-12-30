#include "../src/gameplay/app.h"
#include "../src/gameplay/building_ui.h"
#include "../src/platform/internal.h"
#include "../include/og/building.h"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); } } while (0)

static char root[CL_PATH];

static bool parse(const char *const *args, int n) {
    AppOptions o;
    char error[256];
    char *argv[32];
    argv[0] = "opengame";
    for (int i = 0; i < n; i++) argv[i+1] = (char *)args[i];
    return cli_parse(&o, n+1, argv, error, sizeof(error));
}
#define ARGS(...) parse((const char *const[]){__VA_ARGS__}, (int)(sizeof((const char *const[]){__VA_ARGS__})/sizeof(char *)))

static void test_cli(void) {
    CHECK(ARGS("--help"));
    CHECK(ARGS("--data-dir", "data", "--headless", "--create", "World", "--seed", "12", "--frames", "3"));
    CHECK(ARGS("--dedicated", "--load", "World", "--port", "0"));
    CHECK(ARGS("--join", "invitation"));
    CHECK(ARGS("--join-public", "127.0.0.1:27840"));
    CHECK(ARGS("--relay-server", "--port", "27840"));
    CHECK(ARGS("--dedicated", "--load", "World", "--internet-address", "203.0.113.5:27840"));
    CHECK(ARGS("--dedicated", "--load", "World", "--internet-address", "203.0.113.5"));
    CHECK(!ARGS("--dedicated", "--load", "World", "--internet-address", "example.com"));
    CHECK(!ARGS("--dedicated", "--load", "World", "--internet-address", "0.0.0.0:27840"));
    CHECK(!ARGS("--dedicated", "--load", "World", "--internet-address", "203.0.113.5:0"));
    CHECK(ARGS("--screenshot", "a.ppm"));
    CHECK(!ARGS("--unknown"));
    CHECK(!ARGS("--data-dir"));
    CHECK(!ARGS("--data-dir", "--host"));
    CHECK(!ARGS("--frames", "0"));
    CHECK(!ARGS("--frames", "2x"));
    CHECK(!ARGS("--port", "65536"));
    CHECK(!ARGS("--headless", "--headless", "--create", "a"));
    CHECK(!ARGS("--create", "a", "--load", "b"));
    CHECK(!ARGS("--host"));
    CHECK(!ARGS("--screenshot", "a.png"));
    CHECK(!ARGS("--seed", "1"));
    CHECK(!ARGS("--relay-server", "--create", "a"));
    CHECK(!ARGS("--join", "a", "--join-public", "127.0.0.1"));
    CHECK(!ARGS("--seconds", "nan"));
    CHECK(!ARGS("--force"));
    CHECK(!ARGS("--help", "--version"));
}

static void test_settings(void) {
    ClSettings s, t;
    cl_settings_defaults(&s);
    CHECK(cl_settings_validate(&s));
    char path[CL_PATH], error[160];
    og_path(path, sizeof(path), root, "settings.cfg");
    s.volume = 35;
    CHECK(s.internet && !s.internet_address[0]);
    og_copy(s.internet_address, sizeof(s.internet_address), "203.0.113.5:27840");
    CHECK(cl_bind_key(&s, CL_ACT_FORWARD, 'S'));
    CHECK(s.keys[CL_ACT_FORWARD] == 'S' && s.keys[CL_ACT_BACK] == 'W');
    CHECK(!cl_bind_key(&s, CL_ACT_JUMP, '1'));
    CHECK(cl_settings_save(&s, path));
    cl_settings_defaults(&t);
    CHECK(cl_settings_load(&t, path, error, sizeof(error)));
    CHECK(t.volume == 35 && t.keys[CL_ACT_FORWARD] == 'S');
    CHECK(!strcmp(t.internet_address, s.internet_address));

    const char *bad[] = {
        "version=2\n", "volume=3\n", "version=1\nvolume=101\n",
        "version=1\nunknown=1\n", "version=1\nvolume=1\nvolume=2\n",
        "version=1\nkey_forward=84\n", "version=1\nram_mb=64\ncontribution_memory=128\n"
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(bad); i++) {
        CHECK(!cl_settings_parse(&t, bad[i], strlen(bad[i]), error, sizeof(error)));
        CHECK(t.volume == 35);
    }

    /* Whatever a newer version saved, every setting that is still usable counts. */
    static const char newer[] =
        "version=2\nvolume=20\nadded_later=1\nrender_distance=1000\nauto_update=0\n"
        "key_forward=49\nfov=80\nfov=90\n";
    CHECK(og_file_write_atomic(path, newer, sizeof(newer) - 1, false));
    cl_settings_defaults(&s);
    cl_settings_defaults(&t);
    CHECK(!cl_settings_load(&t, path, error, sizeof(error)) && t.volume == s.volume);
    CHECK(cl_settings_load_saved(&t, path, error, sizeof(error)) && error[0]);
    CHECK(t.volume == 20 && !t.auto_update && t.fov == 80);
    CHECK(t.render_distance == s.render_distance && t.keys[CL_ACT_FORWARD] == 'W');
    CHECK(cl_settings_validate(&t) && cl_settings_save(&t, path));
    CHECK(cl_settings_load_saved(&s, path, error, sizeof(error)) && !error[0]);
    CHECK(!memcmp(&s, &t, sizeof(s)));

    uint64_t a = 0, b = 0;
    CHECK(cl_parse_seed("18446744073709551615", &a) && a == UINT64_MAX);
    CHECK(!cl_parse_seed("18446744073709551616", &a));
    CHECK(cl_parse_seed("forest", &a) && cl_parse_seed("forest", &b) && a == b);
}

static void test_assets(void) {
    ClAssets *a = (ClAssets *)og_calloc(1, sizeof(*a));
    CHECK(a != NULL);
    if (!a) return;
    char dir[CL_PATH], live[CL_PATH], managed[CL_PATH], path[CL_PATH];
    og_path(dir, sizeof(dir), root, "assets-test");
    CHECK(cl_assets_init(a, dir, true, 16*1024*1024));
    CHECK(a->cache_writes > 0);
    cl_assets_free(a);
    CHECK(cl_assets_init(a, dir, true, 16*1024*1024));
    CHECK(a->cache_hits > 0);

    OgWriter w;
    og_writer_init(&w, CL_ASSET_MAX + 100);
    CHECK(cl_mesh_encode(&a->models[CL_MODEL_CANOPY], &w));
    ClMesh m = {0};
    CHECK(cl_mesh_decode(&m, w.data, w.len));
    CHECK(m.vertex_count == a->models[CL_MODEL_CANOPY].vertex_count);
    CHECK(m.tri_count == a->models[CL_MODEL_CANOPY].tri_count);
    for (size_t n = 0; n < w.len; n += OG_MAX((size_t)1, w.len/20))
        CHECK(!cl_mesh_decode(&m, w.data, n));
    w.data[w.len-1] ^= 1;
    CHECK(!cl_mesh_decode(&m, w.data, w.len));
    w.data[w.len-1] ^= 1;
    w.data[4] = 2;
    CHECK(!cl_mesh_decode(&m, w.data, w.len));
    cl_mesh_free(&m);
    og_writer_free(&w);

    og_copy(live, sizeof(live), a->live_dir);
    og_path(managed, sizeof(managed), dir, "managed");
    CHECK(og_mkdirs(managed));
    og_copy(a->managed_dir, sizeof(a->managed_dir), managed);

    uint32_t original = a->materials.items[OG_MAT_GRASS].color;
    a->materials.items[OG_MAT_GRASS].color = 0x123456;
    og_writer_init(&w, CL_ASSET_MAX + 100);
    CHECK(cl_materials_encode(&a->materials, &w));
    og_path(path, sizeof(path), managed, "materials.ogmat");
    CHECK(og_file_write_atomic(path, w.data, w.len, false));
    a->materials.items[OG_MAT_GRASS].color = original;
    CHECK(cl_assets_reload(a, false));
    CHECK(a->materials.items[OG_MAT_GRASS].color == 0x123456);

    CHECK(og_mkdirs(live));
    a->materials.items[OG_MAT_GRASS].color = 0x654321;
    og_writer_reset(&w);
    CHECK(cl_materials_encode(&a->materials, &w));
    og_path(path, sizeof(path), live, "materials.ogmat");
    CHECK(og_file_write_atomic(path, w.data, w.len, false));
    CHECK(cl_assets_reload(a, false));
    CHECK(a->materials.items[OG_MAT_GRASS].color == 0x654321);

    const char invalid[] = "invalid";
    CHECK(og_file_write_atomic(path, invalid, sizeof(invalid), false));
    CHECK(!cl_assets_reload(a, false));
    CHECK(a->materials.items[OG_MAT_GRASS].color == 0x654321);
    CHECK(a->errors > 0);
    CHECK(og_file_remove(path));
    CHECK(cl_assets_reload(a, false));
    CHECK(a->materials.items[OG_MAT_GRASS].color == 0x123456);
    og_path(path, sizeof(path), managed, "materials.ogmat");
    CHECK(og_file_remove(path));
    CHECK(cl_assets_reload(a, false));
    CHECK(a->materials.items[OG_MAT_GRASS].color == original);

    og_writer_reset(&w);
    CHECK(cl_sound_encode(&a->sounds[CL_SND_JUMP], &w));
    ClSound sound = {0};
    CHECK(cl_sound_decode(&sound, w.data, w.len));
    CHECK(sound.count == a->sounds[CL_SND_JUMP].count);
    cl_sound_free(&sound);
    og_writer_free(&w);
    cl_assets_free(a);
    og_free(a);
}

static void test_entities(void) {
    ClEntities *e = (ClEntities *)og_calloc(1, sizeof(*e));
    ClEntities *d = (ClEntities *)og_calloc(1, sizeof(*d));
    CHECK(e && d);
    if (!e || !d) { og_free(e); og_free(d); return; }
    cl_entities_clear(e);
    uint64_t a = cl_entity_create(e, 100);
    uint64_t b = cl_entity_create(e, 0);
    CHECK(a == 100 && b != 0 && b != a);
    CHECK(cl_entity_create(e, 100) == 0);
    CHECK(cl_entity_set_transform(e, a, (OgVec3){1,2,3}, .5f));
    CHECK(cl_entity_set_transform(e, b, (OgVec3){20,0,0}, 0));
    uint64_t out[4];
    CHECK(cl_entities_query(e, (OgVec3){0,0,0}, 5, 0, out, 4) == 1 && out[0] == a);
    OgWriter w; og_writer_init(&w, 65536);
    CHECK(cl_entities_encode(e, &w));
    CHECK(cl_entities_decode(d, w.data, w.len));
    CHECK(d->count == 2 && cl_entity_find(d, b) >= 0);
    CHECK(!cl_entities_decode(d, w.data, w.len-1));
    CHECK(d->count == 2);
    CHECK(cl_entity_destroy(e, a));
    CHECK(cl_entity_find(e, a) < 0 && cl_entity_find(e, b) >= 0);
    og_writer_free(&w);
    og_free(e); og_free(d);
}

static void test_audio(void) {
    ClSound sounds[CL_SND_COUNT] = {{0}};
    int16_t samples[2205];
    for (int i = 0; i < 2205; i++) samples[i] = 12000;
    sounds[CL_SND_STEP] = (ClSound){22050, 2205, samples};
    sounds[CL_SND_AMBIENT] = (ClSound){22050, 2205, samples};
    ClAudio a;
    cl_audio_init(&a, sounds);
    int16_t out[512*2];
    cl_audio_play(&a, CL_SND_STEP, 1, 0);
    cl_audio_mix(&a, out, 512);
    int peak = 0;
    for (int i = 0; i < 1024; i++) peak = OG_MAX(peak, abs(out[i]));
    CHECK(peak > 1000);
    a.master = 0;
    a.ambient_enabled = true;
    cl_audio_mix(&a, out, 512);
    bool silent = true;
    for (int i = 0; i < 1024; i++) if (out[i]) silent = false;
    CHECK(silent);
    a.master = 1;
    for (int i = 0; i < 30; i++) cl_audio_play(&a, CL_SND_STEP, 1, 1);
    cl_audio_mix(&a, out, 512);
    for (int i = 0; i < 1024; i++) CHECK(out[i] <= 32767 && out[i] >= -32768);
}

static void test_render(void) {
    ClRenderer r = {0};
    ClMaterials *mats = (ClMaterials *)og_calloc(1, sizeof(*mats));
    CHECK(mats != NULL);
    if (!mats) return;
    for (int i = 1; i < OG_MAT_COUNT; i++) {
        mats->items[i].color = 0xff0000;
        mats->items[i].opacity = 255;
    }
    CHECK(cl_renderer_resize(&r, 320, 240, 1));
    ClCamera cam = {{100000000.25, 2, -100000000.5}, 0, 0, 75};
    cl_renderer_begin(&r, &cam, 100, 0);

    ClMesh m = {0};
    /* A wall facing the camera, which looks toward +z. */
    float a[3] = {-2,-2,4}, b[3] = {2,-2,4}, c[3] = {2,2,4}, d[3] = {-2,2,4};
    /* Camera right is -x at yaw 0; determine winding by rendering both and
     * checking that exactly one orientation is visible below. */
    cl_mesh_triangle(&m, a, c, b, OG_MAT_STONE, 128, 0);
    cl_mesh_triangle(&m, a, d, c, OG_MAT_STONE, 128, 0);
    cl_mesh_bounds(&m);
    cl_renderer_mesh(&r, &m, (OgVec3){cam.position.x, cam.position.y, cam.position.z}, 0, mats, false);
    cl_renderer_end(&r);
    size_t center = (size_t)120*320+160;
    CHECK(r.depth[center] > 0);
    CHECK(((r.pixels[center] >> 16) & 255) > 100);

    float depth = r.depth[center];
    cl_renderer_begin(&r, &cam, 100, 0);
    /* Reverse winding: back faces must be culled. */
    for (uint32_t i = 0; i < m.tri_count; i++) {
        uint16_t t = m.tris[i].v[1]; m.tris[i].v[1] = m.tris[i].v[2]; m.tris[i].v[2] = t;
    }
    cl_renderer_mesh(&r, &m, cam.position, 0, mats, false);
    CHECK(r.depth[center] == 0);
    for (uint32_t i = 0; i < m.tri_count; i++) {
        uint16_t t = m.tris[i].v[1]; m.tris[i].v[1] = m.tris[i].v[2]; m.tris[i].v[2] = t;
    }

    /* A more distant wall must not overwrite a nearer one. */
    cl_renderer_begin(&r, &cam, 100, 0);
    cl_renderer_mesh(&r, &m, cam.position, 0, mats, false);
    cl_renderer_mesh(&r, &m, (OgVec3){cam.position.x, cam.position.y, cam.position.z+3}, 0, mats, false);
    CHECK(fabsf(r.depth[center]-depth) < 1e-6f);

    /* Triangle crossing the near plane. */
    cl_mesh_free(&m);
    float p0[3] = {-1,-1,-1}, p1[3] = {1,-1,3}, p2[3] = {0,1,3};
    cl_mesh_triangle(&m, p0, p1, p2, OG_MAT_STONE, 128, CL_TRI_DOUBLE);
    cl_mesh_bounds(&m);
    cl_renderer_begin(&r, &cam, 100, 0);
    cl_renderer_mesh(&r, &m, cam.position, 0, mats, false);
    CHECK(r.stats.drawn > 0);

    CHECK(!cl_renderer_visible(&r, &m, (OgVec3){cam.position.x, cam.position.y, cam.position.z-20}));
    cl_renderer_dynamic(&r, 100, 60);
    CHECK(r.dynamic_scale < 1);

    cl_renderer_end(&r);
    char path[CL_PATH];
    og_path(path, sizeof(path), root, "test.bmp");
    CHECK(cl_write_image(path, r.pixels, r.width, r.height));
    uint8_t *data = NULL; size_t len = 0;
    CHECK(og_file_read(path, &data, &len, 1024*1024));
    CHECK(len == 54 + 320*240*3 && data[0] == 'B' && data[1] == 'M');
    og_free(data);
    og_path(path, sizeof(path), root, "test.ppm");
    CHECK(cl_write_image(path, r.pixels, r.width, r.height));

    cl_mesh_free(&m);
    cl_renderer_free(&r);
    og_free(mats);
}

static void test_menu_pointer(void) {
    App *a = (App *)og_calloc(1, sizeof(*a));
    CHECK(a != NULL);
    if (!a) return;
    cl_settings_defaults(&a->settings);
    app_screen(a, SCR_MAIN);
    CHECK(cl_renderer_resize(&a->renderer, 1920, 1080, .6f));
    if (!a->renderer.pixels) goto done;

    /* Right side of Settings on a 2560 x 1440 display. */
    OgInput raw = {.mouse_x = 696, .mouse_y = 734, .mouse_dx = 9, .mouse_dy = -4};
    OgInput *in = &a->ui.in;
    ogp_input_copy(in, &raw, 2560, 1440, 1920, 1080);
    CHECK(in->mouse_x == 522 && in->mouse_y == 550);
    CHECK(in->mouse_dx == 9 && in->mouse_dy == -4);
    ui_draw(a);
    CHECK(a->screen == SCR_MAIN);
    CHECK(a->renderer.pixels[550 * 1920 + 522] == 0x35658a);
    raw.mouse_pressed[0] = true;
    ogp_input_copy(in, &raw, 2560, 1440, 1920, 1080);
    ui_draw(a);
    CHECK(a->screen == SCR_SETTINGS);

    /* At 125% the top of Settings rounds to row 531. The gap above must be inert. */
    app_screen(a, SCR_MAIN);
    a->settings.ui_scale = 125;
    raw.mouse_x = 1235;
    raw.mouse_y = 1061;
    ogp_input_copy(in, &raw, 3840, 2160, 1920, 1080);
    ui_draw(a);
    CHECK(a->screen == SCR_MAIN && !a->ui.consumed_click);
    raw.mouse_y += 2;
    ogp_input_copy(in, &raw, 3840, 2160, 1920, 1080);
    ui_draw(a);
    CHECK(a->screen == SCR_SETTINGS);

    raw.mouse_x = -1;
    raw.mouse_y = 1800;
    ogp_input_copy(in, &raw, 2794, 1798, 1678, 1080);
    CHECK(in->mouse_x == 0 && in->mouse_y == 1079);
done:
    cl_renderer_free(&a->renderer);
    og_free(a);
}

static void test_game(void) {
    App *a = (App *)og_calloc(1, sizeof(*a));
    CHECK(a != NULL);
    if (!a) return;
    cl_settings_defaults(&a->settings);
    a->settings.ram_mb = 512;
    a->opt.headless = true;
    a->opt.no_updates = true;
    a->ui.binding = -1;
    a->ui.in.focused = true;
    a->create_access = OG_ACCESS_INVITE;
    og_path(a->data_dir, sizeof(a->data_dir), root, "game");
    CHECK(og_mkdirs(a->data_dir));
    og_path(a->identity_path, sizeof(a->identity_path), a->data_dir, "identity.key");
    CHECK(og_identity_load(&a->identity, a->identity_path, "Tester"));
    CHECK(cl_assets_init(&a->assets, a->data_dir, false, 0));
    CHECK(cl_stream_init(&a->stream));
    cl_audio_init(&a->audio, a->assets.sounds);

    CHECK(app_create(a, "Test World", 42));
    if (!a->session) goto done;
    CHECK(!app_create(a, "Another", 1));
    app_tick(a, 1.0/60);
    CHECK(a->player_ready);
    OgWorld *w = og_session_world(a->session);
    CHECK(w && w->seed == 42);

    cl_stream_update(&a->stream, a->session, &a->assets, a->body.position, 2, 100, true);
    ClChunk *c = cl_stream_find(&a->stream, 0, 0);
    CHECK(c && c->ready && c->mesh.tri_count > 0);

    /* Verify that house collision surfaces are present in the generated mesh. */
    if (c) {
        for (int i = 0; i < c->terrain.object_count; i++) {
            OgObject *o = &c->terrain.objects[i];
            if (o->type != OG_OBJ_HOUSE) continue;
            OgAABB boxes[8];
            int n = og_object_boxes(o, boxes);
            CHECK(n == 7);
            for (int b = 0; b < n; b++) {
                bool found = false;
                for (uint32_t v = 0; v < c->mesh.vertex_count; v++) {
                    ClVertex p = c->mesh.vertices[v];
                    if (p.x == (int)lround(boxes[b].min.x*64) &&
                        p.y == (int)lround(boxes[b].min.y*64) &&
                        p.z == (int)lround(boxes[b].min.z*64)) { found = true; break; }
                }
                CHECK(found);
            }
        }
    }

    OgVec3 start = a->body.position;
    a->yaw = 3.14159265f; /* toward -z */
    a->ui.in.down[a->settings.keys[CL_ACT_FORWARD]] = true;
    for (int i = 0; i < 30; i++) app_tick(a, 1.0/60);
    a->ui.in.down[a->settings.keys[CL_ACT_FORWARD]] = false;
    CHECK(a->body.position.z < start.z - 1);
    a->jump_queued = true;
    app_tick(a, 1.0/60);
    CHECK(a->body.position.y > start.y);
    for (int i = 0; i < 120; i++) app_tick(a, 1.0/60);
    CHECK(a->body.grounded);

    /* Look downward and dig. */
    a->pitch = -1.2f;
    int tx = 0, tz = 0;
    app_refresh_target(a);
    CHECK(a->target.hit);
    tx = a->target.x; tz = a->target.z;
    int before = og_base_height(w->seed, tx, tz);
    CHECK(app_interact(a, false));
    const OgEdit *e = og_world_edit(w, OG_EDIT_TERRAIN, tx, 0, tz);
    CHECK(e && e->height == before-1);

    /* Place a block on nearby terrain. */
    a->selected = OG_MAT_WOOD;
    OgMember *member = &w->members[og_world_member(w, a->identity.public_key)];
    uint32_t wood = member->inventory[OG_MAT_WOOD];
    a->yaw = -1.5707963f; /* toward the road, -x */
    a->pitch = -1.0f;
    bool placed = app_interact(a, true);
    CHECK(placed);
    CHECK(member->inventory[OG_MAT_WOOD] + 1 == wood);

    /* Build mode input: toggle on, open the building menu, close, toggle off. */
    building_reset(a);
    a->ui.in.pressed['B'] = true;
    CHECK(building_input(a));
    CHECK(a->building != NULL);
    building_tick(a, 1.0 / 60);
    a->ui.in.pressed['C'] = true;
    CHECK(building_input(a));
    CHECK(a->screen == SCR_BUILDING);
    a->ui.in.pressed[OG_KEY_ESCAPE] = true;
    CHECK(building_input(a));
    CHECK(a->screen == SCR_PLAY);
    /* Creative build mode allows flying up with jump held. */
    int builder = og_world_member(w, a->identity.public_key);
    CHECK(builder >= 0);
    if (builder >= 0) {
        w->build->members[builder].mode = OG_BUILD_MODE_CREATIVE;
        double before_y = a->body.position.y;
        a->ui.in.down[a->settings.keys[CL_ACT_JUMP]] = true;
        for (int i = 0; i < 20; i++) app_tick(a, 1.0 / 60);
        a->ui.in.down[a->settings.keys[CL_ACT_JUMP]] = false;
        CHECK(a->body.position.y > before_y + .5);
        w->build->members[builder].mode = OG_BUILD_MODE_SURVIVAL;
    }
    a->ui.in.pressed['B'] = true;
    CHECK(building_input(a));

    uint64_t revision = w->revision;
    cl_stream_update(&a->stream, a->session, &a->assets, a->body.position, 2, 100, true);
    CHECK(a->stream.revision == revision);
    CHECK(a->stream.rebuilt > 0);

    /* Move far away to verify unloading and negative-coordinate streaming. */
    OgVec3 far = {-200.5, 0, -160.5};
    far.y = og_world_height(w, far.x, far.z);
    cl_stream_update(&a->stream, a->session, &a->assets, far, 1, 100, true);
    CHECK(cl_stream_find(&a->stream, 0, 0) == NULL);
    CHECK(cl_stream_find(&a->stream, og_chunk_of(far.x), og_chunk_of(far.z)) != NULL);
    CHECK(a->stream.unloaded > 0);

    char exported[CL_PATH];
    og_path(exported, sizeof(exported), a->data_dir, "export.ogworld");
    CHECK(app_export_world(a, exported));
    CHECK(app_save(a));
    CHECK(app_close_world(a));
    CHECK(app_load(a, "Test World"));
    w = a->session ? og_session_world(a->session) : NULL;
    CHECK(w && og_world_edit(w, OG_EDIT_TERRAIN, tx, 0, tz) != NULL);
    CHECK(app_close_world(a));
    CHECK(app_import_world(a, exported));
    CHECK(app_close_world(a));
    app_refresh_worlds(a);
    CHECK(a->world_count == 2);
    while (a->world_count) {
        CHECK(app_delete_world(a, 0));
        app_refresh_worlds(a);
        if (failures > 20) break;
    }

done:
    if (a->session) app_close_world(a);
    building_free(a);
    cl_stream_free(&a->stream, a->session);
    cl_assets_free(&a->assets);
    og_free(a);
}

int main(void) {
    uint8_t random[8];
    if (!og_random(random, sizeof(random))) return 1;
    char hex[17];
    og_hex_encode(random, 8, hex);
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(root, sizeof(root), "%s/opengame-client-test-%s", tmp, hex);
    if (!og_mkdirs(root)) return 1;

    test_cli();
    test_settings();
    test_assets();
    test_entities();
    test_audio();
    test_render();
    test_menu_pointer();
    test_game();

    printf("client tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
