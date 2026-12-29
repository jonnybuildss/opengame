#include "../src/gameplay/runtime.h"
#include "../src/gameplay/building_ui.h"
#include "og/civ.h"
#include "../src/networking/internal.h"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void place(App *a, OgVec3 p) {
    OgSession *s = a->session;
    int i = og_world_member(s->world, a->identity.public_key);
    OgMember *m = &s->world->members[i], *r = &s->replicated->members[i];
    m->x = r->x = p.x; m->y = r->y = p.y; m->z = r->z = p.z;
    og_body_init(&a->body, p);
    a->previous_position = p;
}

static void press(App *a, int key) {
    memset(a->ui.in.pressed, 0, sizeof(a->ui.in.pressed));
    a->ui.in.pressed[key] = true;
    process_input(a);
    memset(a->ui.in.pressed, 0, sizeof(a->ui.in.pressed));
}

static OgAction act(uint8_t type, int x, int y, int z, unsigned amount) {
    OgAction a;
    memset(&a, 0, sizeof(a));
    a.type = type; a.x = x; a.y = y; a.z = z; a.amount = amount;
    return a;
}

static void test_layout(void) {
    for (int bx = OG_CITY_MIN; bx <= OG_CITY_MAX; bx++) {
        for (int bz = OG_CITY_MIN; bz <= OG_CITY_MAX; bz++) {
            for (int s = 0; s < 4; s++) {
                OgBuilding a, b;
                bool x = og_city_building(42, bx, bz, s, &a);
                bool y = og_city_building(42, bx, bz, s, &b);
                CHECK(x == y);
                if (x) {
                    CHECK(a.x == b.x && a.z == b.z && a.height == b.height);
                    CHECK(a.height >= 7);
                }
            }
        }
    }
    CHECK(!og_city_contains(400, 400));
    CHECK(og_base_height(42, 0, 0) == OG_CITY_GROUND);
}

int main(void) {
    test_layout();
    App *a = (App *)og_calloc(1, sizeof(App));
    if (!a) return 1;
    char root[CL_PATH];
    uint8_t random[8];
    CHECK(og_random(random, sizeof(random)));
    char hex[17];
    og_hex_encode(random, sizeof(random), hex);
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(root, sizeof(root), "%s/opengame-city-test-%s", tmp, hex);
    CHECK(og_mkdirs(root));
    og_copy(a->data_dir, sizeof(a->data_dir), root);
    og_path(a->identity_path, sizeof(a->identity_path), root, "identity.key");
    cl_settings_defaults(&a->settings);
    a->opt.headless = true;
    a->opt.no_updates = true;
    a->ui.binding = -1;
    a->ui.in.focused = true;
    a->create_access = OG_ACCESS_INVITE;
    CHECK(og_identity_load(&a->identity, a->identity_path, "Tester"));
    CHECK(cl_assets_init(&a->assets, root, false, 0));
    CHECK(cl_stream_init(&a->stream));
    CHECK(cl_renderer_resize(&a->renderer, 640, 360, .5f));
    cl_audio_init(&a->audio, &a->assets.sounds[0]);

    CHECK(app_quick_play(a));
    if (!a->session) return 1;
    app_tick(a, 1.0 / 60);
    CHECK(a->player_ready);
    OgWorld *w = og_session_world(a->session);
    OgMember *m = city_member(a);
    CHECK(m && m->life.cash == OG_START_CASH);
    CHECK(!a->city.first_person);

    /* Every generated building and its entrance are consistent. */
    for (int bx = -1; bx <= 1; bx++) for (int bz = -1; bz <= 1; bz++)
        for (int s = 0; s < 4; s++) {
            OgBuilding b;
            if (!og_city_building(w->seed, bx, bz, s, &b)) continue;
            OgVec3 inside = og_city_point(&b, 0, 2);
            if (b.enterable) {
                CHECK(!og_body_blocked(w, inside, .3, 1.75));
                CHECK(!og_body_blocked(w, og_city_point(&b, 0, 0), .3, 1.75));
            } else CHECK(og_body_blocked(w, inside, .3, 1.75));
        }

    /* Legacy controls no longer modify the world. */
    a->ui.in.mouse_pressed[0] = true;
    process_input(a);
    a->ui.in.mouse_pressed[0] = false;
    a->ui.in.mouse_pressed[1] = true;
    process_input(a);
    a->ui.in.mouse_pressed[1] = false;
    CHECK(w->edit_count == 0);

    /* Exercise both menus through the shared input dispatcher. */
    press(a, 'B'); CHECK(a->screen == SCR_PLAY && building_active(a));
    app_render(a, 1);
    press(a, 'C'); CHECK(a->screen == SCR_BUILDING);
    app_render(a, 1);
    press(a, OG_KEY_ESCAPE); CHECK(a->screen == SCR_PLAY && building_active(a));
    press(a, 'B'); CHECK(!building_active(a));
    press(a, 'O'); CHECK(a->screen == SCR_CIV && a->civ.page == P_HOME);
    app_render(a, 1);
    press(a, 'O'); CHECK(a->screen == SCR_PLAY);
    press(a, 'J'); CHECK(a->screen == SCR_CIV && a->civ.page == P_WORK);
    press(a, OG_KEY_ESCAPE); CHECK(a->screen == SCR_PLAY);
    press(a, 'K'); CHECK(a->screen == SCR_CIV && a->civ.page == P_MARKET);
    press(a, OG_KEY_ESCAPE); CHECK(a->screen == SCR_PLAY);
    press(a, 'N'); CHECK(a->screen == SCR_CIV && a->civ.page == P_NEWS);
    press(a, OG_KEY_ESCAPE); CHECK(a->screen == SCR_PLAY);
    CHECK(cl_bind_key(&a->settings, CL_ACT_CHAT, 'B'));
    press(a, 'B'); CHECK(a->screen == SCR_CHAT && !building_active(a));
    press(a, OG_KEY_ESCAPE); CHECK(a->screen == SCR_PLAY);
    CHECK(cl_bind_key(&a->settings, CL_ACT_CHAT, 'T'));
    press(a, 'V'); CHECK(a->city.first_person);
    press(a, 'V'); CHECK(!a->city.first_person);
    press(a, 'M'); CHECK(a->screen == SCR_MAP);
    app_render(a, 1);
    press(a, 'M'); CHECK(a->screen == SCR_PLAY);
    press(a, OG_KEY_TAB); CHECK(a->screen == SCR_PHONE);
    for (int tab = 0; tab < 4; tab++) { a->city.phone_tab = tab; app_render(a, 1); }
    press(a, OG_KEY_ESCAPE); CHECK(a->screen == SCR_PLAY);

    /* Walking at vehicle speed is rejected before entering a car. */
    OgVec3 p = {m->x, m->y, m->z};
    OgVec3 fast = {p.x, p.y, p.z + 20};
    og_session_move(a->session, fast, 0, 0);
    CHECK(fabs(m->z - p.z) < .001);

    /* Enter the starting car. */
    OgCar car;
    CHECK(og_city_parked_car(w->seed, 0, 0, 0, &car));
    place(a, (OgVec3){car.position.x + 1.8, 8, car.position.z});
    press(a, 'F');
    CHECK(m->life.driving && a->city.driving);

    /* Reverse the initial heading by driving; first test forward and reverse. */
    OgVec3 start = a->body.position;
    a->ui.in.down['W'] = true;
    for (int i = 0; i < 60; i++) { app_tick(a, 1.0 / 60); og_sleep_ms(2); }
    CHECK(a->city.car_speed > 3);
    CHECK(hypot(a->body.position.x - start.x, a->body.position.z - start.z) > 1);
    a->ui.in.down['W'] = false;
    a->ui.in.down[OG_KEY_SPACE] = true;
    for (int i = 0; i < 60; i++) app_tick(a, 1.0 / 60);
    a->ui.in.down[OG_KEY_SPACE] = false;
    CHECK(fabs(a->city.car_speed) < .01);

    OgDrive d = {{1.85, 8, 30}, 0, 0, false};
    /* Use a clear stretch of road for independent physics checks. */
    d.position = (OgVec3){-1.85, 8, 30};
    for (int i = 0; i < 60; i++) og_car_step(w, &d, 1, 0, false, 1.0 / 60, 0);
    CHECK(d.position.z > 32);
    float yaw = d.yaw;
    for (int i = 0; i < 15; i++) og_car_step(w, &d, 1, 1, false, 1.0 / 60, 0);
    CHECK(d.yaw < yaw);
    for (int i = 0; i < 120; i++) og_car_step(w, &d, 0, 0, true, 1.0 / 60, 0);
    CHECK(fabs(d.speed) < .01);
    d.yaw = 0;
    OgVec3 before = d.position;
    for (int i = 0; i < 60; i++) og_car_step(w, &d, -1, 0, false, 1.0 / 60, 0);
    CHECK(d.speed < 0 && d.position.z < before.z);

    /* Drive directly into a building. */
    d = (OgDrive){{11.5, 8, 31.0}, 1.5707963f, 0, false};
    bool collided = false;
    for (int i = 0; i < 180; i++) {
        og_car_step(w, &d, 1, 0, false, 1.0 / 60, 0);
        if (d.collided) collided = true;
    }
    CHECK(collided);
    CHECK(d.position.x < 14.5);

    /* Authority rejects excessive vehicle movement and movement through walls. */
    place(a, (OgVec3){-1.85, 8, 30});
    m->yaw = 0;
    a->session->players[0].move_budget = 30;
    a->session->players[0].last_move = og_time();
    og_session_move(a->session, (OgVec3){-1.85, 8, 35}, 0, 0);
    CHECK(fabs(m->z - 35) < .001);
    og_session_move(a->session, (OgVec3){-1.85, 8, 150}, 0, 0);
    CHECK(fabs(m->z - 35) < .001);

    place(a, (OgVec3){11.5, 8, 31.0});
    m->yaw = 1.5707963f;
    a->session->players[0].move_budget = 30;
    og_session_move(a->session, (OgVec3){17, 8, 31.0}, 1.5707963f, 0);
    CHECK(fabs(m->x - 11.5) < .001);

    /* Exit safely. */
    place(a, (OgVec3){-1.85, 8, 30});
    m->yaw = 0;
    a->city.car_yaw = 0;
    a->city.car_speed = 0;
    press(a, 'F');
    CHECK(!m->life.driving && !a->city.driving);
    CHECK(!og_body_blocked(w, a->body.position, .3, 1.75));
    CHECK(og_city_car(w, 0, 0, 0, &car));
    CHECK(fabs(car.position.x + 1.85) < .001 && fabs(car.position.z - 30) < .001);

    /* Purchases require proximity and sufficient cash. */
    OgBuilding cafe;
    CHECK(og_city_building(w->seed, 0, 0, 0, &cafe));
    OgAction buy = act(OG_ACT_BUY, 0, 0, 0, 0);
    CHECK(!og_session_action(a->session, &buy));
    place(a, og_city_point(&cafe, 0, 6.5));
    uint32_t cash = m->life.cash;
    press(a, 'E');
    CHECK(a->screen == SCR_DIALOGUE);
    app_render(a, 1);
    CHECK(og_session_action(a->session, &buy));
    CHECK(m->life.cash == cash - 4);
    CHECK(m->life.items[OG_ITEM_COFFEE] == 1);
    press(a, OG_KEY_ESCAPE);

    /* Delivery lifecycle. */
    OgAction start_job = act(OG_ACT_START_DELIVERY, 0, 0, 0, 0);
    OgAction finish = act(OG_ACT_COMPLETE_DELIVERY, 0, 0, 0, 0);
    CHECK(og_session_action(a->session, &start_job));
    CHECK(m->life.delivery == 1);
    CHECK(!og_session_action(a->session, &finish));
    CHECK(!og_session_action(a->session, &start_job));
    OgBuilding dest;
    CHECK(og_city_building(w->seed, m->life.dest_x, m->life.dest_z, m->life.dest_slot, &dest));
    place(a, og_city_point(&dest, 0, 1));
    cash = m->life.cash;
    uint16_t reward = m->life.reward;
    CHECK(og_session_action(a->session, &finish));
    CHECK(m->life.cash == cash + reward);
    CHECK(!m->life.delivery && m->life.deliveries == 1);
    CHECK(!og_session_action(a->session, &finish));

    OgAction use = act(OG_ACT_USE_ITEM, 0, 0, 0, OG_ITEM_COFFEE);
    CHECK(og_session_action(a->session, &use));
    CHECK(m->life.items[OG_ITEM_COFFEE] == 0 && m->life.energy == 100);

    /* Ambient population remains bounded while moving around. */
    OgVec3 ped_before = a->city.pedestrians[0].position;
    for (int i = 0; i < 120; i++) app_tick(a, 1.0 / 60);
    int peds = 0, traffic = 0;
    for (int i = 0; i < CITY_PEDESTRIANS; i++) {
        CityPedestrian *q = &a->city.pedestrians[i];
        if (q->active) {
            peds++;
            CHECK(hypot(q->position.x - a->body.position.x, q->position.z - a->body.position.z) < 140);
        }
    }
    for (int i = 0; i < CITY_TRAFFIC; i++) {
        CityTraffic *t = &a->city.traffic[i];
        if (t->active) {
            traffic++;
            CHECK(fabs(og_city_road_offset(t->position.x)) < 10.5 ||
                  fabs(og_city_road_offset(t->position.z)) < 10.5);
        }
    }
    CHECK(peds > 10 && traffic > 3);
    CHECK(hypot(ped_before.x - a->city.pedestrians[0].position.x,
                ped_before.z - a->city.pedestrians[0].position.z) > .1);

    /* Pedestrian conversation. */
    place(a, (OgVec3){a->city.pedestrians[0].position.x,
                      8, a->city.pedestrians[0].position.z + 1});
    press(a, 'E');
    CHECK(a->screen == SCR_DIALOGUE);
    app_render(a, 1);
    press(a, OG_KEY_ESCAPE);

    /* Reject an overdraft without changing the wallet, then persist a real deposit. */
    int country = og_civ_player_country(w, 0);
    uint32_t balance = w->civ->players[0].wallet[country];
    OgAction deposit = act(OG_ACT_CIV, 0, 0, 0, m->life.cash + 1);
    deposit.material = CIV_OP_DEPOSIT;
    cash = m->life.cash;
    CHECK(!og_session_action(a->session, &deposit));
    CHECK(m->life.cash == cash && w->civ->players[0].wallet[country] == balance);
    deposit.amount = 10;
    CHECK(og_session_action(a->session, &deposit));
    CHECK(m->life.cash == cash - 10 && w->civ->players[0].wallet[country] > balance);
    balance = w->civ->players[0].wallet[country];

    /* Persist economy and vehicle state. */
    cash = m->life.cash;
    CHECK(app_save(a));
    CHECK(app_close_world(a));
    CHECK(app_quick_play(a));
    app_tick(a, 1.0 / 60);
    m = city_member(a);
    CHECK(m && m->life.cash == cash && m->life.deliveries == 1 && m->life.has_car);
    CHECK(og_session_world(a->session)->civ->players[0].wallet[country] == balance);
    CHECK(app_close_world(a));

    /* A saved player inside a new building is moved to a safe location. */
    OgWorld loaded;
    CHECK(og_world_alloc(&loaded));
    CHECK(app_load(a, "My City"));
    w = og_session_world(a->session);
    CHECK(og_world_copy(&loaded, w));
    CHECK(app_close_world(a));
    OgBuilding closed;
    bool found = false;
    for (int s = 0; s < 4 && !found; s++)
        if (og_city_building(loaded.seed, 0, 0, s, &closed) && !closed.enterable) found = true;
    CHECK(found);
    if (found) {
        OgVec3 inside = og_city_point(&closed, 0, 5);
        loaded.members[0].x = inside.x;
        loaded.members[0].y = 20;
        loaded.members[0].z = inside.z;
        OgSessionConfig cfg;
        og_session_config_defaults(&cfg);
        OgSession *s = og_session_create(&loaded, NULL, &a->identity, &cfg);
        CHECK(s != NULL);
        if (s) {
            OgWorld *sw = og_session_world(s);
            OgVec3 q = {sw->members[0].x, sw->members[0].y, sw->members[0].z};
            CHECK(!og_body_blocked(sw, q, .3, 1.75));
            CHECK(fabs(q.y - og_world_height(sw, q.x, q.z)) < .01);
            og_session_destroy(s);
        }
    }
    og_world_free(&loaded);

    building_free(a);
    city_free(a);
    cl_stream_free(&a->stream, NULL);
    cl_renderer_free(&a->renderer);
    cl_mesh_free(&a->character);
    cl_assets_free(&a->assets);
    og_free(a);
    printf("city tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
