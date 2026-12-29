/* A sound device that the tests can unplug. The game's own code for the thread is
 * included below, so that it uses this device. */
#define og_audio_open fake_open
#define og_audio_close fake_close
#define og_audio_writable fake_writable
#define og_audio_write fake_write
#include "../src/audio/audio.c"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_AT(c, name, detail) do { checks++; if (!(c)) { failures++; \
    fprintf(stderr, "%s:%d: check failed: %s (%s, %s)\n", __FILE__, __LINE__, #c, name, detail); } } while (0)

static const double block = DSP_BLOCK / (double)DSP_RATE;

/* ---------- Stations and songs ---------- */

/* A rhythm has one character for each step, and at least one note. */
static void check_rhythm(const char *station, const char *rhythm, size_t steps, const char *allowed) {
    CHECK_AT(strlen(rhythm) == steps, station, rhythm);
    CHECK_AT(strspn(rhythm, allowed) == strlen(rhythm), station, rhythm);
    CHECK_AT(strspn(rhythm, "-.") < strlen(rhythm), station, rhythm);
}

static void check_chords(const char *station, const char *text) {
    Chord c;
    int count = 0;
    const char *p = text;
    while (og_chord_read(&p, 0, &c)) count++;
    CHECK_AT(p[strspn(p, " ")] == 0, station, text);
    CHECK_AT(count >= 1 && count <= SONG_PHRASE && SONG_PHRASE % count == 0, station, text);
}

static void test_stations(void) {
    CHECK(cl_radio_count() == og_station_count && og_station_count > 0);
    for (int i = 0; i < og_station_count; i++) {
        const Station *s = &og_stations[i];
        const char *name = s->name;
        CHECK(name && s->style && s->scale);
        size_t steps = (size_t)s->steps;
        CHECK_AT(s->steps >= 4 && s->steps <= SONG_STEPS && s->beat > 0 && s->steps % s->beat == 0, name, "steps");
        CHECK_AT(s->slowest >= 40 && s->slowest <= s->fastest && s->fastest <= 220, name, "speed");
        CHECK_AT(s->verse[0] && s->chorus[0], name, "chords");
        for (int k = 0; k < 3; k++) {
            if (s->verse[k]) check_chords(name, s->verse[k]);
            if (s->chorus[k]) check_chords(name, s->chorus[k]);
            if (s->bass[k]) check_rhythm(name, s->bass[k], steps, "13578a-.");
            if (s->keys[k]) check_rhythm(name, s->keys[k], steps, "xXo-.");
            if (s->run[k]) check_rhythm(name, s->run[k], steps, "xXo-.");
        }
        for (int k = 0; k < 4; k++) if (s->tune[k]) check_rhythm(name, s->tune[k], steps * 2, "xXo-.");
        for (int k = 0; k < 2; k++) for (int d = 0; d < DRUM_COUNT; d++) {
            if (s->quiet[k].hits[d]) check_rhythm(name, s->quiet[k].hits[d], steps, "xXor.");
            if (s->loud[k].hits[d]) check_rhythm(name, s->loud[k].hits[d], steps, "xXor.");
        }
        CHECK_AT(!s->bass[0] || s->bass_sound, name, "bass_sound");
        CHECK_AT(!s->keys[0] || s->keys_sound, name, "keys_sound");
        CHECK_AT(!s->run[0] || s->run_sound, name, "run_sound");
        CHECK_AT(!s->tune[0] || s->tune_sound, name, "tune_sound");
        for (int k = 0; k < 8; k++) CHECK_AT(s->first[k] && s->second[k], name, "words for titles");
        CHECK(cl_radio_name(i) == s->name && cl_radio_style(i) == s->style && cl_radio_color(i) == s->color);
    }
    for (int place = 1; place <= 8; place *= 2) {
        int first = cl_radio_for(place, 7);
        CHECK(first >= 0 && first < og_station_count && og_stations[first].places & place);
        CHECK(cl_radio_for(place, 7) == first);
    }
    CHECK(cl_radio_for(0, 1) == CL_RADIO_OFF);
}

static void test_songs(void) {
    static Song a, b;
    for (int st = 0; st < og_station_count; st++) {
        const char *name = og_stations[st].name;
        int different = 0;
        for (uint64_t n = 0; n < 60; n++) {
            og_song_write(&a, st, n);
            og_song_write(&b, st, n);
            CHECK_AT(!memcmp(&a, &b, sizeof(a)), name, a.title);
            og_song_write(&b, st, n + 1);
            different += strcmp(a.title, b.title) || a.key != b.key;
            double length = a.start + a.bars * a.station->steps * a.step_seconds;
            CHECK_AT(length > SONG_SECONDS - 8 && length < SONG_SECONDS - 2.5, name, a.title);
            double bpm = 60 / (a.step_seconds * a.station->beat);
            CHECK_AT(bpm > a.station->slowest * .9 && bpm < a.station->fastest * 1.1, name, a.title);
            CHECK_AT(a.title[0] && a.artist[0], name, "title");
            int bars = 0, notes = 0;
            for (int i = 0; i < a.parts; i++) {
                CHECK_AT(a.part[i].first == bars, name, a.title);
                bars += a.part[i].bars;
            }
            CHECK_AT(bars == a.bars, name, a.title);
            for (int w = 0; w < 2; w++) for (int i = 0; i < SONG_PHRASE * a.station->steps; i++) {
                int note = a.tune[w][i];
                if (note == TUNE_NONE) continue;
                notes++;
                CHECK_AT(note >= -8 && note <= 18, name, a.title);
                /* Long notes belong to the chord below them. */
                const Chord *c = &a.chords[w][i / a.station->steps];
                bool fits = false;
                for (int k = 0; k < c->count; k++) fits |= og_floor_mod(c->root + c->notes[k] - note, 12) == 0;
                CHECK_AT(fits || a.held[w][i] < a.station->beat, name, a.title);
            }
            CHECK_AT(!a.station->tune[0] || notes >= SONG_PHRASE, name, a.title);
        }
        CHECK_AT(different > 50, name, "songs differ");
    }
    const char *p = "Bbmaj9 F#m7 Hm";
    Chord c;
    CHECK(og_chord_read(&p, 0, &c) && c.root == 10 && c.count == 5 && c.notes[4] == 14);
    CHECK(og_chord_read(&p, 9, &c) && c.root == 9 && c.count == 4 && c.notes[1] == 3);
    CHECK(!og_chord_read(&p, 0, &c));
}

/* ---------- Radio ---------- */

typedef struct { double left, right, peak, silence, longest; bool valid; } Level;

static void listen(Radio *r, int station, double from, double seconds, Level *level) {
    memset(level, 0, sizeof(*level));
    level->valid = true;
    long blocks = (long)(seconds / block);
    for (long i = 0; i < blocks; i++) {
        DspBus out;
        memset(&out, 0, sizeof(out));
        radio_render(r, station, from + (double)i * block, true, &out);
        double loudest = 0;
        for (int k = 0; k < DSP_BLOCK; k++) {
            double left = out.left[k], right = out.right[k];
            if (!(fabs(left) < 4 && fabs(right) < 4)) level->valid = false;
            level->left += left * left;
            level->right += right * right;
            loudest = OG_MAX(loudest, OG_MAX(fabs(left), fabs(right)));
        }
        level->peak = OG_MAX(level->peak, loudest);
        level->silence = loudest < .001 ? level->silence + block : 0;
        level->longest = OG_MAX(level->longest, level->silence);
    }
    double count = (double)blocks * DSP_BLOCK;
    level->left = 10 * log10(level->left / count + 1e-12);
    level->right = 10 * log10(level->right / count + 1e-12);
}

/* World time at which the given song of a station begins. */
static double song_begins(int station, int song) {
    ClSongInfo info;
    cl_radio_song(station, 0, &info);
    return SONG_SECONDS * (song + 1) - info.position;
}

static void test_radio(void) {
    Radio *r = (Radio *)og_alloc(sizeof(*r));
    CHECK(r != NULL);
    if (!r) return;
    for (int st = 0; st < og_station_count; st++) {
        const char *name = og_stations[st].name;
        Level level;
        radio_init(r);
        /* The middle of a song is as loud on every station. */
        listen(r, st, song_begins(st, 0) + 55, 4, &level);
        CHECK_AT(level.valid && level.peak < 1.2, name, "level");
        CHECK_AT(level.left > -30 && level.left < -13, name, "loudness");
        CHECK_AT(fabs(level.left - level.right) < 4, name, "balance");
        CHECK_AT(level.longest < 1, name, "silence");

        /* Tuning in late arrives where a radio that has been on already is. */
        double clock = r->clock;
        Radio *late = (Radio *)og_alloc(sizeof(*late));
        CHECK(late != NULL);
        if (!late) break;
        radio_init(late);
        DspBus out;
        memset(&out, 0, sizeof(out));
        radio_render(late, st, clock, false, &out);
        CHECK_AT(late->number == r->number && abs(late->step - r->step) <= 1, name, r->song.title);
        og_free(late);

        ClSongInfo info;
        cl_radio_song(st, clock, &info);
        CHECK_AT(!strcmp(info.title, r->song.title) && !strcmp(info.artist, r->song.artist), name, info.title);
    }

    /* A clock that jitters by a frame is followed without a jump. */
    int station = 0, step = 0;
    double begin = song_begins(station, 3) + 30;
    radio_init(r);
    DspBus out;
    memset(&out, 0, sizeof(out));
    radio_render(r, station, begin, false, &out);
    for (int i = 0; i < 3000; i++) {
        double jitter = (i % 25) * block - .017;
        step = r->step;
        memset(&out, 0, sizeof(out));
        radio_render(r, station, begin + i * block + jitter, false, &out);
        CHECK(r->step == step || r->step == step + 1);
    }
    CHECK(fabs(r->clock - (begin + 3000 * block)) < .03);
    /* After a jump of the clock it plays from the new place. */
    radio_render(r, station, begin + 60, false, &out);
    CHECK(fabs(r->clock - (begin + 60)) < .01);

    /* Switching off fades out and stops. */
    for (int i = 0; i < 100; i++) radio_render(r, CL_RADIO_OFF, begin, false, &out);
    CHECK(r->station == CL_RADIO_OFF);
    radio_render(r, og_station_count + 5, begin, false, &out);
    CHECK(r->station == CL_RADIO_OFF);
    ClSongInfo info;
    cl_radio_song(CL_RADIO_OFF, begin, &info);
    CHECK(!info.title[0]);
    og_free(r);
}

/* From one song to the next: an ending, the station's signature and a beginning. */
static void test_transition(void) {
    Radio *r = (Radio *)og_alloc(sizeof(*r));
    CHECK(r != NULL);
    if (!r) return;
    radio_init(r);
    Level level;
    double next = song_begins(1, 1);
    listen(r, 1, next - 6, 5.9, &level);
    CHECK(level.valid && level.peak > .01);
    uint64_t number = r->number;
    CHECK(r->signed_off);
    listen(r, 1, next - .1, 3, &level);
    CHECK(r->number == number + 1 && !r->signed_off && r->step > 0);
    CHECK(level.valid && level.longest < 2);
    og_free(r);
}

/* ---------- Street ---------- */

typedef struct { double left, right, high, peak; } Heard;

/* Mean strength of both channels, and of their fast changes. */
static Heard hear(Street *s, const ClScene *scene, double seconds) {
    Heard h = {0, 0, 0, 0};
    long blocks = OG_MAX((long)(seconds / block), 1);
    double last = 0;
    for (long i = 0; i < blocks; i++) {
        DspBus out;
        memset(&out, 0, sizeof(out));
        street_render(s, scene, 0, 1, 1, &out);
        for (int k = 0; k < DSP_BLOCK; k++) {
            h.left += (double)out.left[k] * out.left[k];
            h.right += (double)out.right[k] * out.right[k];
            h.high += (out.left[k] - last) * (out.left[k] - last);
            last = out.left[k];
            h.peak = OG_MAX(h.peak, fabs(last));
        }
    }
    double count = (double)blocks * DSP_BLOCK;
    h.left = sqrt(h.left / count);
    h.right = sqrt(h.right / count);
    h.high = sqrt(h.high / count) / OG_MAX(h.left, 1e-9);
    return h;
}

static void test_street(void) {
    Street *s = (Street *)og_alloc(sizeof(*s));
    CHECK(s != NULL);
    if (!s) return;
    ClScene scene;
    memset(&scene, 0, sizeof(scene));
    scene.music.station = CL_RADIO_OFF;

    /* The engine starts, idles, speeds up through the gears and stops. */
    street_init(s);
    scene.driving = true;
    hear(s, &scene, 2.5);
    CHECK(s->engine.rpm > 700 && s->engine.rpm < 1000 && s->engine.gear == 0);
    Heard idle = hear(s, &scene, .3);
    CHECK(idle.left > .002 && idle.peak < .3);
    int gear = 0;
    float fastest = 0;
    for (float speed = 0; speed < 32; speed += .1f) {
        scene.speed = speed;
        scene.throttle = 1;
        hear(s, &scene, .012);
        CHECK(s->engine.gear == gear || s->engine.gear == gear + 1);
        gear = s->engine.gear;
        fastest = OG_MAX(fastest, s->engine.rpm);
    }
    CHECK(gear == 4 && fastest > 4500 && fastest < 6500);
    Heard fast = hear(s, &scene, .3);
    CHECK(fast.left > idle.left * 1.5 && fast.peak < 1);
    scene.speed = 0;
    scene.throttle = 0;
    hear(s, &scene, 1.5);
    CHECK(s->engine.gear == 0 && s->engine.rpm < 1000);
    scene.horn = true;
    hear(s, &scene, .1);
    CHECK(hear(s, &scene, .1).left > idle.left * 2);
    scene.horn = false;
    scene.driving = false;
    hear(s, &scene, 2);
    CHECK(hear(s, &scene, .2).left < .002);

    /* A car on the right is louder on the right. Looking the other way swaps
     * the sides. */
    street_init(s);
    scene.car_count = 1;
    scene.cars[0] = (ClSoundCar){7, {0, 0, 0}, {0, 0, 0}, false};
    scene.position = (OgVec3){100, 8, 100};
    scene.yaw = 0; /* toward +z; right is -x */
    scene.cars[0].position = (OgVec3){95, 8, 100};
    scene.cars[0].velocity = (OgVec3){0, 0, 6};
    hear(s, &scene, .4);
    Heard right = hear(s, &scene, .3);
    CHECK(right.right > right.left * 1.3);
    scene.yaw = 3.14159265f;
    hear(s, &scene, .4);
    Heard left = hear(s, &scene, .3);
    CHECK(left.left > left.right * 1.3);

    /* The pitch rises for a car that comes closer and falls when it leaves. */
    scene.cars[0].position = (OgVec3){100, 8, 130};
    scene.cars[0].velocity = (OgVec3){0, 0, -14};
    hear(s, &scene, .4);
    CHECK(s->cars[0].used && s->cars[0].pitch > 1.02f);
    scene.cars[0].velocity = (OgVec3){0, 0, 14};
    hear(s, &scene, .4);
    CHECK(s->cars[0].pitch < .98f);
    double near = hear(s, &scene, .2).left;
    scene.cars[0].position.z = 400;
    hear(s, &scene, .6);
    CHECK(hear(s, &scene, .2).left < near / 3);
    scene.car_count = 0;
    hear(s, &scene, .6);
    CHECK(!s->cars[0].used);

    /* Walls keep out high tones, and most of the sound. */
    street_init(s);
    scene.rain = 1;
    hear(s, &scene, 3);
    Heard outside = hear(s, &scene, .3);
    scene.muffled = 1;
    hear(s, &scene, 1);
    Heard inside = hear(s, &scene, .3);
    CHECK(inside.left < outside.left * .7 && inside.high < outside.high * .5);

    /* Every kind of surroundings stays within limits, for a long time. */
    for (int i = 0; i < 8; i++) {
        street_init(s);
        memset(&scene, 0, sizeof(scene));
        scene.music.station = CL_RADIO_OFF;
        scene.city = i & 1 ? 1.0f : 0.0f;
        scene.nature = 1.0f - scene.city;
        scene.night = i & 2 ? 1.0f : 0.0f;
        scene.rain = scene.wind = i & 4 ? 1.0f : 0.0f;
        for (int k = 0; k < CALL_KINDS; k++) s->wait[k] = .1f * (float)k;
        Heard all = hear(s, &scene, 3);
        CHECK(all.left > .0001 && all.peak < 1 && all.left < .3);
    }
    og_free(s);
}

/* ---------- Mixer ---------- */

static double strength(ClAudio *a, int frames) {
    static int16_t out[4096 * 2];
    double sum = 0;
    cl_audio_mix(a, out, frames);
    for (int i = 0; i < frames * 2; i++) sum += (double)out[i] * out[i];
    return sqrt(sum / (frames * 2));
}

static void test_mixer(void) {
    ClSound sounds[CL_SND_COUNT];
    int16_t samples[2205];
    memset(sounds, 0, sizeof(sounds));
    for (int i = 0; i < 2205; i++) samples[i] = 12000;
    sounds[CL_SND_STEP] = (ClSound){22050, 2205, samples};
    ClAudio a;
    cl_audio_init(&a, sounds);
    CHECK(cl_audio_prepare(&a) && a.mixer);
    if (!a.mixer) return;
    CHECK(cl_audio_prepare(&a));
    ClScene scene;
    memset(&scene, 0, sizeof(scene));
    scene.music = (ClMusic){0, 1, 0, 0, false, true};
    scene.clock = song_begins(0, 0) + 60;
    cl_audio_scene(&a, &scene);
    /* Any number of frames may be mixed at a time. */
    CHECK(strength(&a, 4095) < 32768);
    strength(&a, 1);
    strength(&a, 63);
    for (int i = 0; i < 6; i++) strength(&a, 4096);
    double music = strength(&a, 4096);
    CHECK(music > 300);
    CHECK(a.mixed_frames == 4095 + 1 + 63 + 7 * 4096);

    /* Each volume affects its own sounds. */
    cl_audio_volumes(&a, 1, 1, 0, 1);
    for (int i = 0; i < 8; i++) strength(&a, 4096);
    double quiet = strength(&a, 4096);
    CHECK(quiet < music / 10);
    cl_audio_play(&a, CL_SND_STEP, 1, 0);
    CHECK(strength(&a, 1024) > 3000);
    for (int i = 0; i < 4; i++) strength(&a, 4096);
    cl_audio_volumes(&a, 1, 0, 0, 1);
    cl_audio_play(&a, CL_SND_STEP, 1, 0);
    CHECK(strength(&a, 1024) < 1000);
    cl_audio_volumes(&a, 0, 1, 1, 1);
    CHECK(strength(&a, 512) == 0);

    /* A recording can take the place of the calculated surroundings. */
    sounds[CL_SND_AMBIENT] = sounds[CL_SND_STEP];
    scene.music.station = CL_RADIO_OFF;
    scene.city = 1;
    cl_audio_volumes(&a, 1, 1, 1, .5f);
    for (int i = 0; i < 2; i++) {
        scene.loop = i;
        cl_audio_scene(&a, &scene);
        for (int k = 0; k < 12; k++) strength(&a, 4096);
        double heard = strength(&a, 4096);
        CHECK(i ? heard > 5000 && heard < 7000 : heard > 5 && heard < 2000);
    }
    scene.loop = false;
    scene.music.station = 0;
    cl_audio_volumes(&a, 0, 1, 1, 1);
    cl_audio_scene(&a, &scene);
    strength(&a, 512);

    /* The music continues while the clock of the world stands still. */
    double clock = a.mixer->clock;
    for (int i = 0; i < 10; i++) {
        cl_audio_scene(&a, &scene);
        strength(&a, 960);
    }
    CHECK(fabs(a.mixer->clock - clock - .2) < .01);
    cl_audio_stop(&a);
    CHECK(!a.mixer);
    cl_audio_stop(&a);
    CHECK(strength(&a, 256) == 0);
    /* Without a mixer these do nothing. */
    cl_audio_scene(&a, &scene);
    cl_audio_lock(&a);
    cl_audio_unlock(&a);
}

static OgMutex *device_lock;
static struct {
    bool present, stuck; /* plugged in; keeps its buffers without playing them */
    bool overfull;       /* received more than it reported as free */
    bool open;
    double queued, last; /* frames; when some of them were last played */
    int opened;
    long frames;
    int loudest, final;  /* sample */
} device;

static void device_plays(void) {
    double now = og_time();
    if (!device.stuck) device.queued = OG_MAX(0.0, device.queued - (now - device.last) * 48000);
    device.last = now;
}

bool fake_open(void) {
    og_mutex_lock(device_lock);
    if (device.present && !device.open) {
        device.open = true;
        device.stuck = false;
        device.queued = 0;
        device.last = og_time();
        device.opened++;
    }
    bool open = device.open;
    og_mutex_unlock(device_lock);
    return open;
}

void fake_close(void) {
    og_mutex_lock(device_lock);
    device.open = false;
    og_mutex_unlock(device_lock);
}

int fake_writable(void) {
    og_mutex_lock(device_lock);
    if (device.open) device_plays();
    int frames = device.open ? 3840 - (int)ceil(device.queued) : 0;
    og_mutex_unlock(device_lock);
    return frames;
}

void fake_write(const int16_t *samples, int frames) {
    og_mutex_lock(device_lock);
    if (device.open) {
        if (device.queued + frames > 3840) device.overfull = true;
        device.queued += frames;
        device.frames += frames;
        for (int i = 0; i < frames * 2; i++) device.loudest = OG_MAX(device.loudest, abs(samples[i]));
        device.final = abs(samples[frames * 2 - 1]);
    }
    og_mutex_unlock(device_lock);
}

static long device_frames(void) {
    og_mutex_lock(device_lock);
    long frames = device.frames;
    og_mutex_unlock(device_lock);
    return frames;
}

/* Whether the device receives sound within two seconds. */
static bool device_receives(void) {
    long before = device_frames();
    for (double end = og_time() + 2; og_time() < end; og_sleep_ms(2)) if (device_frames() > before) return true;
    return false;
}

static void test_device(void) {
    ClAudio a;
    cl_audio_init(&a, NULL);
    ClScene scene;
    memset(&scene, 0, sizeof(scene));
    scene.clock = song_begins(3, 0) + 60;
    scene.music = (ClMusic){3, 1, 0, 0, false, false};
    device_retry = .02;
    device_patience = .3;

    /* Without a device the game continues. One that appears later is used. */
    memset(&device, 0, sizeof(device));
    CHECK(cl_audio_start(&a));
    cl_audio_scene(&a, &scene);
    og_sleep_ms(60);
    CHECK(device_frames() == 0);
    og_mutex_lock(device_lock);
    device.present = true;
    og_mutex_unlock(device_lock);
    CHECK(device_receives());

    /* It plays at the speed of the device, without waiting for the game. */
    long before = device_frames();
    double start = og_time();
    og_sleep_ms(400);
    double played = (double)(device_frames() - before) / 48000, passed = og_time() - start;
    CHECK(played > passed / 2 && played < passed + .085);
    og_mutex_lock(device_lock);
    CHECK(device.loudest > 1000);
    /* An unplugged device never plays what it has. The thread opens another. */
    int opened = device.opened;
    device.stuck = true;
    og_mutex_unlock(device_lock);
    og_sleep_ms(100);
    CHECK(device_receives());
    og_mutex_lock(device_lock);
    CHECK(device.opened > opened);
    og_mutex_unlock(device_lock);
    cl_audio_stop(&a);
    CHECK(!device.open);
    device_retry = 2;
    device_patience = 5;

    /* A device that reports its loss is replaced at once. */
    CHECK(cl_audio_start(&a));
    cl_audio_scene(&a, &scene);
    for (int i = 0; i < 10; i++) CHECK(device_receives());
    og_mutex_lock(device_lock);
    opened = device.opened;
    device.open = false;
    og_mutex_unlock(device_lock);
    start = og_time();
    CHECK(device_receives() && og_time() - start < .5);
    og_mutex_lock(device_lock);
    CHECK(device.opened == opened + 1);
    og_mutex_unlock(device_lock);
    /* The sound fades out at the end. */
    for (int i = 0; i < 10; i++) CHECK(device_receives());
    cl_audio_stop(&a);
    CHECK(!device.open && !device.overfull && device.final < 40);
}

/* The game keeps changing everything while the thread plays. */
static void test_thread(void) {
    ClSound sounds[CL_SND_COUNT];
    memset(sounds, 0, sizeof(sounds));
    ClAudio a;
    cl_audio_init(&a, sounds);
    memset(&device, 0, sizeof(device));
    device.present = true;
    for (int round = 0; round < 3; round++) {
        CHECK(cl_audio_start(&a));
        CHECK(cl_audio_start(&a));
        double end = og_time() + .15;
        for (int i = 0; og_time() < end; i++) {
            ClScene scene;
            memset(&scene, 0, sizeof(scene));
            scene.clock = 100 + og_time();
            scene.music = (ClMusic){i / 20 % (og_station_count + 1) - 1, 1, 0, 0, false, true};
            scene.driving = i & 32;
            scene.city = 1;
            cl_audio_scene(&a, &scene);
            cl_audio_play(&a, (ClSoundId)(i % CL_SND_COUNT), 1, 0);
            cl_audio_lock(&a);
            int16_t *samples = (int16_t *)og_calloc(400, sizeof(int16_t));
            og_free(sounds[CL_SND_STEP].samples);
            sounds[CL_SND_STEP] = (ClSound){22050, samples ? 400 : 0, samples};
            cl_audio_unlock(&a);
            og_sleep_ms(1);
        }
        cl_audio_stop(&a);
        CHECK(!a.mixer && !device.open && device.opened == round + 1);
    }
    CHECK(device.frames > 48000 / 4);
    og_free(sounds[CL_SND_STEP].samples);
}

int main(void) {
    test_stations();
    test_songs();
    test_radio();
    test_transition();
    test_street();
    test_mixer();
    device_lock = og_mutex_create();
    CHECK(device_lock != NULL);
    if (!device_lock) return 1;
    test_device();
    test_thread();
    og_mutex_destroy(device_lock);
    CHECK(og_mem_stats().current == 0);
    printf("sound tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
