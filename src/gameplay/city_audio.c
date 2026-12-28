#include "app.h"

/* Describes to the mixer what the player hears. See og/sound.h. */

static int chosen_station(const App *a) {
    int station = a->settings.radio_station - 1;
    return station >= 0 && station < cl_radio_count() ? station : CL_RADIO_OFF;
}

/* Seconds for which the world has existed. Stations follow this clock, so that
 * everyone who listens to a station hears the same part of the same song.
 *
 * Only the host counts the ticks of the world. The others see the count when
 * somebody changes the world, so they keep time on their own in between. They
 * also have to find out how fast the host counts. */
static double world_clock(App *a, const OgWorld *w, double dt) {
    CityAudio *s = &a->sound;
    if (memcmp(s->world, w->id, sizeof(s->world))) {
        memcpy(s->world, w->id, sizeof(s->world));
        s->tick = s->first_tick = w->tick;
        s->first_time = a->now;
        s->tick_rate = OG_MAX(1, a->settings.tick_rate);
        s->clock = (double)w->tick / s->tick_rate;
        return s->clock;
    }
    s->clock += dt;
    if (w->tick == s->tick) return s->clock;
    s->tick = w->tick;
    double elapsed = a->now - s->first_time;
    if (!memcmp(w->coordinator, a->identity.public_key, 32)) s->tick_rate = OG_MAX(1, a->settings.tick_rate);
    else if (elapsed > 5 && w->tick > s->first_tick) {
        double rate = (double)(w->tick - s->first_tick) / elapsed;
        int likely = (int)(rate / 10 + .5) * 10;
        if (likely > 0 && fabs(rate - likely) < 3) s->tick_rate = likely;
    }
    double clock = (double)w->tick / s->tick_rate;
    if (fabs(clock - s->clock) > .25) s->clock = clock;
    return s->clock;
}

static bool in_control(const App *a) {
    return a->screen == SCR_PLAY && (a->ui.in.focused || !a->window);
}

static bool held(const App *a, ClControl control) { return a->ui.in.down[a->settings.keys[control]]; }

/* Music from a place in the world. Only the loudest is heard, and the station that
 * is already playing has to be clearly quieter before another one replaces it. */
static void hear_music(App *a, ClMusic *music, OgVec3 from, int station, float loud, float muffled) {
    double x = from.x - a->body.position.x, z = from.z - a->body.position.z;
    double distance = hypot(x, z);
    float volume = loud / (1 + (float)(distance * distance) / 45);
    if (station == CL_RADIO_OFF || volume < .02f) return;
    float rank = station == a->sound.nearby ? volume * 1.6f : volume;
    if (music->station != CL_RADIO_OFF && rank <= a->sound.nearby_volume) return;
    a->sound.nearby_volume = rank;
    double side = -cos(a->yaw) * x + sin(a->yaw) * z;
    *music = (ClMusic){station, volume, (float)(side / (distance + 3)), muffled, false, false};
}

static void hear_buildings(App *a, const OgWorld *w, ClScene *scene) {
    OgVec3 p = a->body.position;
    int32_t bx = (int32_t)floor(p.x / OG_CITY_BLOCK), bz = (int32_t)floor(p.z / OG_CITY_BLOCK);
    for (int slot = 0; slot < 4; slot++) {
        OgBuilding b;
        if (!og_city_building(w->seed, bx, bz, slot, &b) || !b.enterable) continue;
        int place = b.type == OG_BLD_CAFE ? CL_PLACE_CAFE :
                    b.type == OG_BLD_RESTAURANT ? CL_PLACE_RESTAURANT : CL_PLACE_SHOP;
        int station = og_city_business(&b) ? cl_radio_for(place, b.hash >> 16) : CL_RADIO_OFF;
        if (og_city_inside(&b, p)) {
            scene->muffled = .8f;
            scene->music = (ClMusic){station, .9f, 0, 0, true, false};
            return;
        }
        hear_music(a, &scene->music, og_city_point(&b, 0, -1), station, .4f, .6f);
    }
}

static ClSoundCar *add_car(ClScene *scene, uint32_t id, OgVec3 position, OgVec3 velocity) {
    if (scene->car_count >= CL_SOUND_CARS) return NULL;
    ClSoundCar *car = &scene->cars[scene->car_count++];
    *car = (ClSoundCar){id, position, velocity, false};
    return car;
}

int city_car_station(int index, unsigned color) {
    uint64_t taste = og_mix64((uint64_t)index * 256 + color + 1);
    return taste % 5 ? CL_RADIO_OFF : cl_radio_for(CL_PLACE_CAR, taste >> 8);
}

static void hear_traffic(App *a, ClScene *scene) {
    for (int i = 0; i < CITY_TRAFFIC; i++) {
        const CityTraffic *t = &a->city.traffic[i];
        if (!t->active) continue;
        OgVec3 velocity = {sin(t->yaw) * t->speed, 0, cos(t->yaw) * t->speed};
        ClSoundCar *car = add_car(scene, (uint32_t)i + 1, t->position, velocity);
        /* Drivers behind a car that does not move become impatient. */
        float patience = 2.5f + (float)(i % 4);
        if (car && t->waiting > patience) car->horn = fmodf(t->waiting - patience, 3.6f) < .4f;
        hear_music(a, &scene->music, t->position, city_car_station(i, t->color), .6f, .72f);
    }
}

static void hear_players(App *a, const OgWorld *w, double dt, ClScene *scene) {
    const ClEntities *e = &a->entities;
    int count = 0;
    for (uint32_t i = 0; i < e->count && count < CITY_AUDIO_OTHERS; i++) {
        if (!(e->mask[i] & CL_COMP_CHARACTER)) continue;
        int member = og_world_member(w, e->owner[i]);
        if (member < 0 || !w->members[member].life.driving) continue;
        OgVec3 now = e->position[i], before = now, velocity = {0, 0, 0};
        for (int k = count; k < CITY_AUDIO_OTHERS; k++) {
            if (a->sound.others[k].id != e->id[i]) continue;
            before = a->sound.others[k].position;
            velocity = a->sound.others[k].velocity;
            break;
        }
        if (dt > 0) {
            double share = OG_MIN(1.0, dt * 8);
            velocity.x += ((now.x - before.x) / dt - velocity.x) * share;
            velocity.z += ((now.z - before.z) / dt - velocity.z) * share;
        }
        if (hypot(velocity.x, velocity.z) > 2 * OG_CAR_MAX_SPEED) velocity = (OgVec3){0, 0, 0};
        a->sound.others[count].id = e->id[i];
        a->sound.others[count].position = now;
        a->sound.others[count].velocity = velocity;
        count++;
        add_car(scene, 1000 + (uint32_t)(e->id[i] & 0xffffff), now, velocity);
    }
    for (; count < CITY_AUDIO_OTHERS; count++) a->sound.others[count].id = 0;
}

static void hear_own_car(App *a, ClScene *scene) {
    float speed = (float)a->city.car_speed, fast = fabsf(speed);
    scene->driving = true;
    scene->speed = speed;
    scene->muffled = a->city.first_person ? .45f : .1f;
    scene->music = (ClMusic){chosen_station(a), 1, 0, 0, false, true};
    bool brake = a->screen != SCR_PLAY; /* the car stops while a menu is open */
    if (in_control(a)) {
        bool forward = held(a, CL_ACT_FORWARD), back = held(a, CL_ACT_BACK);
        if (forward != back && (forward ? speed > -.1f : speed < .1f)) scene->throttle = 1;
        brake = held(a, CL_ACT_JUMP);
        scene->horn = held(a, CL_ACT_INVENTORY);
        if (back && !forward && speed > 9) scene->skid = .3f;
        if (held(a, CL_ACT_LEFT) != held(a, CL_ACT_RIGHT) && fast > 15)
            scene->skid = OG_MAX(scene->skid, (fast - 15) / 30);
    }
    if (brake) {
        scene->throttle = 0;
        if (fast > 3) scene->skid = OG_MIN(1.0f, .3f + fast / 16);
    }
}

static void surroundings(App *a, const OgWorld *w, ClScene *scene) {
    OgVec3 p = a->body.position;
    double beyond = OG_MAX(fabs(p.x), fabs(p.z)) - OG_CITY_EDGE;
    scene->city = 1 - (float)OG_CLAMP(beyond / 160, 0.0, 1.0);
    scene->nature = 1 - scene->city;
    if (og_city_park(w->seed, (int32_t)floor(p.x / OG_CITY_BLOCK), (int32_t)floor(p.z / OG_CITY_BLOCK))) {
        scene->nature = OG_MAX(scene->nature, .8f);
        scene->city *= .6f;
    }
    float hour = city_hour(a);
    scene->night = hour < 12 ? OG_CLAMP((7 - hour) / 2, 0.0f, 1.0f) : OG_CLAMP((hour - 19.5f) / 2, 0.0f, 1.0f);
    scene->wind = .15f + .4f * scene->nature;
}

/* Once per frame. */
void city_sound(App *a, double dt) {
    CityAudio *s = &a->sound;
    const OgWorld *w = a->session && a->player_ready ? og_session_world(a->session) : NULL;
    double clock = w ? world_clock(a, w, dt) : a->now;
    if (s->save_at > 0 && a->now >= s->save_at) {
        s->save_at = 0;
        app_apply_settings(a, true);
    }

    /* Show the radio when the player gets into a car and when a song begins. */
    bool driving = w && a->city.driving;
    if (driving && !s->driving) s->panel_until = a->now + 6;
    if (driving && a->now >= s->song_checked + 1) {
        ClSongInfo song;
        cl_radio_song(chosen_station(a), clock, &song);
        if (strcmp(song.title, s->song.title) && song.title[0]) s->panel_until = a->now + 6;
        s->song = song;
        s->song_checked = a->now;
    }
    s->driving = driving;
    if (!a->audio.mixer) return;

    ClScene scene;
    memset(&scene, 0, sizeof(scene));
    scene.clock = clock;
    scene.music.station = CL_RADIO_OFF;
    if (w) {
        scene.position = a->body.position;
        scene.velocity = a->body.velocity;
        scene.yaw = a->yaw;
        scene.loop = cl_assets_replaced(&a->assets, CL_SND_AMBIENT);
        surroundings(a, w, &scene);
        hear_traffic(a, &scene);
        hear_players(a, w, dt, &scene);
        if (driving) hear_own_car(a, &scene);
        else hear_buildings(a, w, &scene);
        s->nearby = scene.music.station;
    } else scene.music = (ClMusic){chosen_station(a), .5f, 0, 0, false, false};
    cl_audio_scene(&a->audio, &scene);
}

void city_sound_stop(App *a) {
    if (a->sound.save_at > 0 && !cl_settings_save(&a->settings, a->settings_path))
        fprintf(stderr, "Could not save the radio station.\n");
    a->sound.save_at = 0;
    cl_audio_stop(&a->audio);
}

/* Switch to the next or previous station; the radio is off between the last and
 * the first. */
void city_radio(App *a, int direction) {
    int count = cl_radio_count() + 1;
    a->settings.radio_station = og_floor_mod(chosen_station(a) + 1 + direction, count);
    a->sound.song_checked = 0;
    a->sound.panel_until = a->now + 6;
    a->sound.save_at = a->now + 2;
}

static void fitted(AppUI *u, int x, int y, int width, const char *text, uint32_t color, float size) {
    int needed = ui_text_width(u, text, size);
    if (needed > width) size *= (float)width / (float)needed;
    ui_text(u, x, y, text, color, size);
}

void city_radio_hud(App *a, int right, int bottom) {
    AppUI *u = &a->ui;
    double left = a->sound.panel_until - a->now;
    if (left <= 0) return;
    unsigned alpha = (unsigned)(220 * OG_MIN(1.0, left * 3));
    int station = chosen_station(a);
    const int width = 236, height = 68, x = right - width, y = bottom - height;
    ui_round(u, x, y, width, height, 6, 0x111b26, alpha);
    ui_round(u, x + 11, y + 12, 4, height - 24, 2, cl_radio_color(station), alpha);
    if (alpha < 120) return;
    char song[112];
    snprintf(song, sizeof(song), "%s - %s", a->sound.song.title, a->sound.song.artist);
    fitted(u, x + 25, y + 11, width - 36, cl_radio_name(station), 0xffffff, 1.6f);
    fitted(u, x + 25, y + 31, width - 36, station == CL_RADIO_OFF ? "Q and R change the station" : song, 0xdce5ed, 1.15f);
    fitted(u, x + 25, y + 48, width - 36, cl_radio_style(station), 0x9fb0c0, 1.1f);
}
