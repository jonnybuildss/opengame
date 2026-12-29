#include "../src/gameplay/runtime.h"
#include "../src/gameplay/building_ui.h"
#include "../src/networking/internal.h"
#include "../src/audio/mixer.h"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const double frame = 1.0 / 60;

static void place(App *a, OgVec3 p) {
    OgSession *s = a->session;
    int i = og_world_member(s->world, a->identity.public_key);
    OgMember *m = &s->world->members[i], *r = &s->replicated->members[i];
    m->x = r->x = p.x; m->y = r->y = p.y; m->z = r->z = p.z;
    og_body_init(&a->body, p);
    a->previous_position = p;
}

/* What the player hears one frame later. */
static const ClScene *listen(App *a) {
    a->now += frame;
    city_sound(a, frame);
    return &a->audio.mixer->next;
}

static void press(App *a, int key) {
    memset(a->ui.in.pressed, 0, sizeof(a->ui.in.pressed));
    a->ui.in.pressed[key] = true;
    process_input(a);
    memset(a->ui.in.pressed, 0, sizeof(a->ui.in.pressed));
}

static bool find_place(const OgWorld *w, uint8_t type, OgBuilding *b) {
    for (int bx = OG_CITY_MIN; bx <= OG_CITY_MAX; bx++) for (int bz = OG_CITY_MIN; bz <= OG_CITY_MAX; bz++)
        for (int s = 0; s < 4; s++)
            if (og_city_building(w->seed, bx, bz, s, b) && b->type == type && b->enterable) return true;
    return false;
}

static void test_places(App *a, const OgWorld *w) {
    for (int i = 0; i < CITY_TRAFFIC; i++) a->city.traffic[i].active = false;
    static const uint8_t types[] = {OG_BLD_CAFE, OG_BLD_RESTAURANT, OG_BLD_SHOP};
    static const int places[] = {CL_PLACE_CAFE, CL_PLACE_RESTAURANT, CL_PLACE_SHOP};
    for (int i = 0; i < 3; i++) {
        OgBuilding b;
        CHECK(find_place(w, types[i], &b));
        place(a, og_city_point(&b, 0, -3));
        const ClScene *scene = listen(a);
        int station = scene->music.station;
        CHECK(station == cl_radio_for(places[i], b.hash >> 16));
        CHECK(scene->music.muffled > .3f && !scene->music.small && scene->muffled == 0);
        float outside = scene->music.volume;
        CHECK(outside > .1f);
        place(a, og_city_point(&b, 0, 5));
        scene = listen(a);
        CHECK(scene->music.station == station && scene->music.small && scene->music.volume > outside);
        CHECK(scene->muffled > .5f && !scene->driving);
    }

    /* The sides are right: a door in the direction of +x is on the left when
     * looking toward +z. */
    OgBuilding b;
    CHECK(find_place(w, OG_BLD_CAFE, &b));
    OgVec3 door = og_city_point(&b, 0, -1);
    place(a, (OgVec3){door.x - 4, door.y, door.z});
    a->yaw = 0;
    CHECK(listen(a)->music.pan < -.2f);
    a->yaw = 3.14159265f;
    CHECK(listen(a)->music.pan > .2f);
    a->yaw = 0;

    /* The countryside has no music, no traffic and more birds. */
    CHECK(listen(a)->city == 1 && listen(a)->nature < 1);
    place(a, (OgVec3){900, og_world_height(w, 900, 900), 900});
    const ClScene *scene = listen(a);
    CHECK(scene->city == 0 && scene->nature == 1 && scene->music.station == CL_RADIO_OFF);

    a->city.has_hour_override = true;
    a->city.hour_override = 12;
    CHECK(listen(a)->night == 0);
    a->city.hour_override = 23;
    CHECK(listen(a)->night == 1);
    a->city.hour_override = 3;
    CHECK(listen(a)->night == 1);
    a->city.has_hour_override = false;
}

static void test_traffic(App *a) {
    place(a, (OgVec3){0, 8, 0});
    CityTraffic *t = &a->city.traffic[0];
    memset(t, 0, sizeof(*t));
    t->active = true;
    t->position = (OgVec3){0, 8, -8};
    t->speed = 5;
    const ClScene *scene = listen(a);
    CHECK(scene->car_count == 1 && scene->cars[0].id && fabs(scene->cars[0].velocity.z - 5) < .01);
    CHECK(!scene->cars[0].horn);
    /* A driver who has to wait for the player honks, but not all the time. */
    t->speed = 0;
    int honking = 0;
    for (int i = 0; i < 100; i++) {
        t->waiting = (float)i * .1f;
        scene = listen(a);
        honking += scene->cars[0].horn;
        CHECK(!scene->cars[0].horn || t->waiting > 2);
    }
    CHECK(honking > 3 && honking < 30);

    /* The station that is playing is only replaced by clearly louder music. */
    t->active = false;
    CityTraffic *cars[2] = {NULL, NULL};
    int stations[2] = {CL_RADIO_OFF, CL_RADIO_OFF};
    for (int i = 0; i < CITY_TRAFFIC * 8 && !cars[1]; i++) {
        int n = cars[0] ? 1 : 0, station = city_car_station(i % CITY_TRAFFIC, (unsigned)i / CITY_TRAFFIC);
        CityTraffic *car = &a->city.traffic[i % CITY_TRAFFIC];
        if (station == CL_RADIO_OFF || station == stations[0] || car == cars[0]) continue;
        memset(car, 0, sizeof(*car));
        car->active = true;
        car->color = (uint8_t)(i / CITY_TRAFFIC);
        car->position = (OgVec3){n ? 5 : -5, 8, 0};
        cars[n] = car;
        stations[n] = station;
    }
    CHECK(cars[1] != NULL);
    if (!cars[1]) return;
    int station = listen(a)->music.station, changes = 0;
    CHECK(station == stations[0] || station == stations[1]);
    for (int i = 0; i < 60; i++) {
        cars[0]->position.x = i % 2 ? -4.6 : -5.4;
        int now = listen(a)->music.station;
        changes += now != station;
        station = now;
    }
    CHECK(changes == 0);
    cars[station == stations[1]]->position.x *= 2;
    CHECK(listen(a)->music.station != station);
    cars[0]->active = cars[1]->active = false;

    /* Some cars play music, and not all of them the same station. */
    int loud = 0, played = 0;
    for (int i = 0; i < CITY_TRAFFIC * 8; i++) {
        int heard = city_car_station(i % CITY_TRAFFIC, (unsigned)i / CITY_TRAFFIC);
        if (heard == CL_RADIO_OFF) continue;
        loud++;
        played |= 1 << heard;
    }
    CHECK(loud > CITY_TRAFFIC / 2 && loud < CITY_TRAFFIC * 3);
    CHECK(played & (played - 1));
}

static int saved_station(const App *a) {
    ClSettings s;
    char error[256];
    cl_settings_defaults(&s);
    return cl_settings_load(&s, a->settings_path, error, sizeof(error)) ? s.radio_station : -1;
}

static void test_car(App *a, const OgWorld *w) {
    OgCar car;
    CHECK(og_city_parked_car(w->seed, 0, 0, 0, &car));
    place(a, (OgVec3){car.position.x + 1.8, 8, car.position.z});
    CHECK(!listen(a)->driving);
    press(a, 'F');
    CHECK(a->city.driving);
    a->settings.radio_station = 1;
    const ClScene *scene = listen(a);
    CHECK(scene->driving && scene->music.station == 0 && scene->music.dial && scene->music.volume == 1);
    CHECK(a->sound.panel_until > a->now && a->sound.song.title[0]);
    CHECK(scene->throttle == 0 && !scene->horn && scene->skid == 0);

    /* Pedals, horn and tires follow the keys. */
    a->ui.in.down['W'] = true;
    CHECK(listen(a)->throttle == 1);
    a->ui.in.down['S'] = true;
    CHECK(listen(a)->throttle == 0);
    a->ui.in.down['W'] = false;
    a->city.car_speed = 20;
    CHECK(listen(a)->throttle == 0 && listen(a)->skid > 0);
    a->city.car_speed = 0;
    CHECK(listen(a)->throttle == 1);
    a->ui.in.down['S'] = false;
    a->city.car_speed = 20;
    CHECK(listen(a)->speed == 20 && listen(a)->skid == 0);
    a->ui.in.down[OG_KEY_SPACE] = true;
    CHECK(listen(a)->skid > .5f);
    a->ui.in.down[OG_KEY_SPACE] = false;
    a->city.car_speed = 0;
    a->ui.in.down['E'] = true;
    press(a, 'E');
    CHECK(listen(a)->horn && a->screen == SCR_PLAY);
    a->ui.in.down['E'] = false;
    CHECK(!listen(a)->horn);
    a->city.first_person = true;
    float inside = listen(a)->muffled;
    a->city.first_person = false;
    CHECK(inside > listen(a)->muffled);

    /* No key works while a menu is open. */
    a->ui.in.down['W'] = a->ui.in.down['E'] = true;
    app_screen(a, SCR_PAUSE);
    CHECK(listen(a)->throttle == 0 && !listen(a)->horn && listen(a)->music.station == 0);
    app_screen(a, SCR_PLAY);
    a->ui.in.down['W'] = a->ui.in.down['E'] = false;

    /* The dial goes through every station and off, in both directions. */
    int count = cl_radio_count();
    for (int i = 1; i <= count + 1; i++) {
        press(a, 'R');
        int expected = i < count ? i : i == count ? CL_RADIO_OFF : 0;
        CHECK(listen(a)->music.station == expected);
    }
    press(a, 'Q');
    CHECK(listen(a)->music.station == CL_RADIO_OFF && !a->sound.song.title[0]);
    press(a, 'Q');
    CHECK(listen(a)->music.station == count - 1);
    app_render(a, 1);
    /* The choice is written once, soon after the last change. */
    CHECK(a->sound.save_at > a->now);
    a->now += 3;
    listen(a);
    CHECK(a->sound.save_at == 0 && saved_station(a) == count);
    /* A station of a newer version is ignored. */
    a->settings.radio_station = count + 4;
    CHECK(listen(a)->music.station == CL_RADIO_OFF);
    press(a, 'R');
    CHECK(listen(a)->music.station == 0);
    press(a, 'F');
    CHECK(!a->city.driving && !listen(a)->driving);
}

/* A guest receives the count of ticks only now and then. */
static void test_clock(App *a, OgWorld *w) {
    og_session_update(a->session, frame);
    double clock = listen(a)->clock;
    for (int i = 0; i < 120; i++) { og_session_update(a->session, frame); listen(a); }
    CHECK(fabs(listen(a)->clock - clock - 2) < .1);
    CHECK(fabs(listen(a)->clock - (double)w->tick / a->settings.tick_rate) < .3);

    uint8_t host[32], id[16];
    memcpy(host, w->coordinator, 32);
    memcpy(id, w->id, 16);
    for (int rate = 60; rate >= 30; rate -= 30) {
        memset(w->coordinator, rate, 32);
        memset(w->id, rate, 16);
        w->tick = 90000;
        clock = listen(a)->clock;
        CHECK(clock == 90000.0 / a->settings.tick_rate);
        int jumps = 0;
        for (int second = 1; second <= 40; second++) {
            for (int i = 0; i < 60; i++) {
                double before = clock;
                clock = listen(a)->clock;
                if (fabs(clock - before - frame) > .001) jumps++;
            }
            if (second % 8 == 0) w->tick = 90000 + (uint64_t)(second * rate);
        }
        /* It may jump once, when it finds out how fast the host counts. */
        CHECK(jumps <= (rate == a->settings.tick_rate ? 0 : 1));
        listen(a);
        CHECK(fabs(a->sound.clock - (double)w->tick / rate) < .3);
    }
    memcpy(w->coordinator, host, 32);
    memcpy(w->id, id, 16);
}

/* A recording from the player replaces the calculated surroundings. */
static void test_recording(App *a) {
    char live[CL_PATH], file[CL_PATH];
    CHECK(!listen(a)->loop);
    og_path(live, sizeof(live), a->data_dir, "live");
    og_path(file, sizeof(file), live, "ambient.ogsnd");
    CHECK(cl_assets_export(&a->assets, live));
    app_reload(a, false);
    CHECK(listen(a)->loop && a->audio.ambient_enabled);
    CHECK(og_file_remove(file));
    app_reload(a, false);
    CHECK(!listen(a)->loop && !a->audio.ambient_enabled);
}

int main(void) {
    App *a = (App *)og_calloc(1, sizeof(App));
    if (!a) return 1;
    char root[CL_PATH], hex[17];
    uint8_t random[8];
    CHECK(og_random(random, sizeof(random)));
    og_hex_encode(random, sizeof(random), hex);
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(root, sizeof(root), "%s/opengame-city-sound-test-%s", tmp, hex);
    CHECK(og_mkdirs(root));
    og_copy(a->data_dir, sizeof(a->data_dir), root);
    og_path(a->identity_path, sizeof(a->identity_path), root, "identity.key");
    og_path(a->settings_path, sizeof(a->settings_path), root, "settings.cfg");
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
    cl_audio_init(&a->audio, a->assets.sounds);
    size_t before = og_mem_stats().current;
    CHECK(cl_audio_prepare(&a->audio));
    if (!a->audio.mixer) return 1;
    size_t sound = og_mem_stats().current - before;
    a->now = 1000;

    /* The chosen station plays softly in the main menu. */
    CHECK(listen(a)->music.station == 0 && listen(a)->music.volume < 1 && listen(a)->city == 0);
    a->settings.radio_station = 0;
    CHECK(listen(a)->music.station == CL_RADIO_OFF);

    CHECK(app_create(a, "Sound", 42));
    if (!a->session) return 1;
    app_tick(a, frame);
    CHECK(a->player_ready);
    OgWorld *w = og_session_world(a->session);
    test_places(a, w);
    test_traffic(a);
    test_car(a, w);
    test_clock(a, w);
    test_recording(a);

    /* Leaving soon after a change still saves the station. */
    a->settings.radio_station = 3;
    a->sound.save_at = a->now + 2;
    CHECK(app_close_world(a));
    before = og_mem_stats().current;
    city_sound_stop(a);
    CHECK(!a->audio.mixer && saved_station(a) == 3);
    /* The sound took no more memory while playing, and gives all of it back. */
    CHECK(sound > 0 && before - og_mem_stats().current == sound);

    building_free(a);
    city_free(a);
    cl_stream_free(&a->stream, NULL);
    cl_renderer_free(&a->renderer);
    cl_mesh_free(&a->character);
    cl_assets_free(&a->assets);
    og_free(a);
    printf("city sound tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
