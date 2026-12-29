#include "radio.h"
#include "og/sound.h"

enum { MIX_DRUMS, MIX_BASS, MIX_KEYS, MIX_PAD, MIX_RUN, MIX_TUNE, MIX_SIGNATURE };

/* What a chance decides; each use needs a number of its own. */
enum { WHAT_TIME = 1, WHAT_FORCE, WHAT_FILL, WHAT_INTRO, WHAT_TUNE, WHAT_BREAK, WHAT_SHAPE, WHAT_HIT = 16 };

static const Instrument chime = {
    .wave = WAVE_BELL, .color = .12f, .ratio = 3, .breath = .02f, .attack = .002f, .decay = 1.6f, .sustain = 0,
    .release = .5f, .sweep_time = .5f, .level = .1f, .echo = .2f, .reverb = .5f
};

/* Every station started its first song at a different time. */
static double place(int station, double clock, uint64_t *number) {
    const char *name = og_stations[station].name;
    uint32_t h = 2166136261u;
    for (const char *p = name; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    double t = OG_MAX(clock, 0) + (double)(h % (SONG_SECONDS * 1000));
    double n = floor(t / SONG_SECONDS);
    *number = (uint64_t)n;
    return t - n * SONG_SECONDS;
}

int cl_radio_count(void) { return og_station_count; }

const char *cl_radio_name(int station) {
    return station >= 0 && station < og_station_count ? og_stations[station].name : "Radio off";
}

const char *cl_radio_style(int station) {
    return station >= 0 && station < og_station_count ? og_stations[station].style : "";
}

uint32_t cl_radio_color(int station) {
    return station >= 0 && station < og_station_count ? og_stations[station].color : 0xb9c8d6;
}

int cl_radio_for(int place, uint64_t choice) {
    int suitable = 0;
    for (int i = 0; i < og_station_count; i++) if (og_stations[i].places & place) suitable++;
    if (!suitable) return CL_RADIO_OFF;
    int skip = (int)(choice % (uint64_t)suitable);
    for (int i = 0; i < og_station_count; i++)
        if ((og_stations[i].places & place) && !skip--) return i;
    return CL_RADIO_OFF;
}

void cl_radio_song(int station, double clock, ClSongInfo *out) {
    memset(out, 0, sizeof(*out));
    if (station < 0 || station >= og_station_count) return;
    uint64_t number;
    Song s;
    double at = place(station, clock, &number);
    og_song_write(&s, station, number);
    out->position = at;
    og_copy(out->title, sizeof(out->title), s.title);
    og_copy(out->artist, sizeof(out->artist), s.artist);
}

/* ---------- Playing one step of a song ---------- */

typedef struct {
    Radio *r;
    int delay;       /* frames until the step sounds */
    double missed;   /* seconds since it should have sounded, after tuning in late */
    float force;
} Moment;

static float loudness(char c) {
    return c == 'X' ? 1.0f : c == 'x' ? .78f : c == 'o' ? .42f : 0;
}

static int hold(const char *rhythm, int at, int steps) {
    int n = 1;
    while (at + n < steps && rhythm[at + n] == '-') n++;
    return n;
}

static void sound(const Moment *m, const Instrument *in, int part, int note, float volume, int later, double seconds) {
    double left = seconds - m->missed;
    if (in && left > .02)
        band_note(&m->r->band, in, part, (float)note, volume * m->force, m->delay + later, (int)(left * DSP_RATE));
}

static void hit(const Moment *m, int piece, float volume, int later) {
    Radio *r = m->r;
    if (m->missed > 0 || volume <= 0 || r->hit_count >= (int)OG_ARRAY_LEN(r->hits)) return;
    r->hits[r->hit_count].frames = m->delay + later;
    r->hits[r->hit_count].piece = piece;
    r->hits[r->hit_count].volume = volume;
    r->hit_count++;
}

static int above(int low, int note) { return low + og_floor_mod(note - low, 12); }

/* Notes of a chord within one octave, lowest first. Chords that follow each other
 * then share notes or move them only a little, as a pianist would play them. */
static int stack(const Chord *c, int root, int low, int out[5]) {
    int n = 0;
    for (int i = c->count >= 5 ? 1 : 0; i < c->count; i++) {
        int note = above(low, root + c->notes[i]), k = n++;
        for (; k > 0 && out[k - 1] > note; k--) out[k] = out[k - 1];
        out[k] = note;
    }
    return n;
}

static int bass_note(char c, const Chord *now, int root, int next_root, int low) {
    int note = above(low, root), next = above(low, next_root);
    switch (c) {
    case '1': return note;
    case '3': return note + now->notes[1];
    case '5': return note + now->notes[now->count > 2 ? 2 : 1];
    case '7': return note + (now->count > 3 ? now->notes[3] : 10);
    case '8': return note + 12;
    case 'a': return next > note ? next - 1 : next < note ? next + 1 : note + 7;
    default: return -1;
    }
}

static void play_drums(const Moment *m, const Beat *beat, const char *skip, int bar, int s) {
    const Song *song = &m->r->song;
    double step = song->step_seconds;
    for (int i = 0; i < DRUM_COUNT; i++) {
        const char *rhythm = beat->hits[i];
        if (!rhythm || strchr(skip, '0' + i)) continue;
        float volume = rhythm[s] == 'r' ? .7f : loudness(rhythm[s]);
        volume *= .86f + .28f * og_song_chance(song, bar, s, WHAT_HIT + i);
        hit(m, i, volume, 0);
        if (rhythm[s] == 'r') /* a quick roll */
            for (int k = 1; k < 3; k++) hit(m, i, volume * (.7f + .15f * (float)k), (int)(step * k / 3 * DSP_RATE));
    }
}

static void play_step(Radio *r, int step, int delay, double missed) {
    const Song *song = &r->song;
    const Station *st = song->station;
    int bar = step / st->steps, s = step % st->steps;
    int index = og_song_part(song, bar), kind = song->part[index].kind;
    int within = bar - song->part[index].first, bars = song->part[index].bars;
    bool half = within >= bars / 2, last = within == bars - 1, final = bar == song->bars - 1;
    int which = kind == PART_CHORUS;
    int home = st->home + song->key;

    const Chord *chord = final ? &song->last : &song->chords[which][within % SONG_PHRASE];
    int following = OG_MIN(bar + 1, song->bars - 1), after = og_song_part(song, following);
    const Chord *next = following == song->bars - 1 ? &song->last :
        &song->chords[song->part[after].kind == PART_CHORUS][(following - song->part[after].first) % SONG_PHRASE];
    int root = home + chord->root;

    Moment m = {r, delay, missed, .88f + .24f * og_song_chance(song, bar, s, WHAT_FORCE)};
    if (missed <= 0)
        m.delay += (int)(DSP_RATE * ((s & 1) * st->swing * (float)song->step_seconds +
                                     st->loose * og_song_chance(song, bar, s, WHAT_TIME)));
    float intro = og_song_chance(song, 0, 0, WHAT_INTRO);
    double unit = song->step_seconds;

    /* Drums, with a fill before the next part and a cymbal at its start. */
    if (st->drums && !final) {
        const Beat *beat = which ? &st->loud[song->loud] : &st->quiet[song->quiet];
        bool plays = kind == PART_VERSE || kind == PART_CHORUS || (kind == PART_INTRO && (half || intro > .6f)) ||
                     (kind == PART_END && !half);
        int fill = last && (kind == PART_VERSE || kind == PART_CHORUS) ?
            st->steps - st->beat * (og_song_chance(song, bar, 0, WHAT_FILL) > .5f ? 2 : 1) : st->steps;
        if (plays) play_drums(&m, beat, s < fill ? "" : "12345", bar, s);
        if (plays && s >= fill && og_song_chance(song, bar, s, WHAT_FILL) < .8f)
            hit(&m, og_song_chance(song, bar, s, WHAT_SHAPE) < .5f ? DRUM_SNARE : DRUM_TOM,
                .45f + .5f * (float)(s - fill) / (float)(st->steps - fill), 0);
        if (kind == PART_BREAK && st->duck >= .5f && within >= bars - 2) {
            float rise = (float)((within - bars + 2) * st->steps + s) / (float)(2 * st->steps);
            if (last || !(s & 1)) hit(&m, DRUM_SNARE, .12f + .6f * rise * rise, 0);
        } else if (kind == PART_BREAK && half && st->duck < .5f) play_drums(&m, beat, "01245", bar, s);
        if ((kind == PART_CHORUS || kind == PART_END) && !within && !s && !beat->hits[DRUM_RIDE])
            hit(&m, DRUM_RIDE, .9f, 0);
    }

    /* The last bar holds one chord. */
    if (final) {
        if (s) return;
        int notes[5], n = stack(chord, root, st->keys_low, notes);
        double seconds = unit * st->steps;
        sound(&m, st->bass_sound, MIX_BASS, above(st->bass_low, root), .9f, 0, seconds);
        for (int i = 0; i < n; i++) {
            sound(&m, st->keys_sound, MIX_KEYS, notes[i], .8f, (int)(st->strum * 2 * (float)i * DSP_RATE), seconds);
            sound(&m, st->pad_sound, MIX_PAD, notes[i], .9f, 0, seconds);
        }
        return;
    }

    if (st->bass[0] && (kind == PART_VERSE || kind == PART_CHORUS || (kind == PART_INTRO && half && intro > .35f) ||
                        (kind == PART_END && !half))) {
        const char *rhythm = st->bass[song->bass];
        int note = bass_note(rhythm[s], chord, root, home + next->root, st->bass_low);
        int steps = hold(rhythm, s, st->steps);
        if (note >= 0) sound(&m, st->bass_sound, MIX_BASS, note, .9f, 0, unit * steps * (steps > 1 ? .95 : .8));
    }

    if (st->keys[0]) {
        const char *rhythm = st->keys[song->keys];
        float volume = loudness(rhythm[s]) * (kind == PART_CHORUS ? 1.0f : .85f);
        if (volume > 0) {
            int notes[7], n = 0;
            if (st->strum > 0) { /* guitar: the bass strings below the chord */
                notes[0] = above(st->keys_low - 10, root);
                notes[1] = notes[0] + 7;
                n = 2;
            }
            n += stack(chord, root, st->keys_low + (n ? 2 : 0), notes + n);
            bool upwards = st->strum > 0 && s % st->beat;
            double seconds = unit * hold(rhythm, s, st->steps) * (st->strum > 0 ? 1.3 : .95);
            for (int i = 0; i < n; i++)
                sound(&m, st->keys_sound, MIX_KEYS, notes[i], volume * (upwards && i < 2 ? .4f : 1),
                      (int)(st->strum * (float)(upwards ? n - 1 - i : i) * DSP_RATE), seconds);
        }
    }

    if (st->pad_sound && !s && (kind != PART_VERSE || intro < .5f)) {
        int notes[5], n = stack(chord, root, st->keys_low, notes);
        float volume = kind == PART_VERSE ? .6f : kind == PART_INTRO && !half ? .7f : 1;
        for (int i = 0; i < n; i++) sound(&m, st->pad_sound, MIX_PAD, notes[i], volume, 0, unit * st->steps * 1.02);
    }

    if (st->run[0] && (kind == PART_CHORUS || kind == PART_BREAK || kind == PART_END || !st->keys[0] ||
                       (kind == PART_INTRO && intro < .6f) || (kind == PART_VERSE && index > 3))) {
        const char *rhythm = st->run[song->run];
        float volume = loudness(rhythm[s]);
        if (volume > 0) {
            int notes[5], n = stack(chord, root, st->keys_low + (st->keys[0] ? 12 : 0), notes);
            int count = 0;
            for (int i = 0; i < s; i++) if (loudness(rhythm[i]) > 0) count++;
            int top = st->steps == 12 ? 4 : 5, cycle = 2 * top - 2, k = count % cycle;
            if (k >= top) k = cycle - k;
            sound(&m, st->run_sound, MIX_RUN, notes[k % n] + 12 * (k / n), volume, 0, unit * 1.4);
        }
    }

    float tune = kind == PART_CHORUS ? 1 : kind == PART_VERSE && og_song_chance(song, index, 0, WHAT_TUNE) > .2f ? .85f :
                 kind == PART_BREAK && !half && og_song_chance(song, 0, 0, WHAT_BREAK) > .4f ? .65f : 0;
    int at = (within % SONG_PHRASE) * st->steps + s;
    if (tune > 0 && song->tune[which][at] != TUNE_NONE)
        sound(&m, st->tune_sound, MIX_TUNE, above(st->tune_low, st->home) + song->key + song->tune[which][at],
              tune * (s % st->beat ? .85f : 1), 0, unit * song->held[which][at] * .94);
}

/* ---------- Playing a station ---------- */

static const float LOUD = .055f; /* mean square of both channels in a chorus */

/* Continue in the middle of a song, including notes that are already sounding. */
static void join(Radio *r, double at) {
    const Station *st = r->song.station;
    double step = r->song.step_seconds;
    int total = r->song.bars * st->steps;
    r->step = 0;
    r->signed_off = false;
    if (at < 0) return;
    int now = (int)(at / step) + 1;
    r->step = OG_MIN((now - 1) / st->steps * st->steps, total);
    for (; r->step < OG_MIN(now, total); r->step++) play_step(r, r->step, 0, at - r->step * step + 1e-6);
}

static void tune_in(Radio *r, int station, double clock) {
    band_silence(&r->band);
    memset(&r->echo, 0, sizeof(r->echo));
    memset(&r->reverb, 0, sizeof(r->reverb));
    memset(&r->chorus, 0, sizeof(r->chorus));
    r->hit_count = 0;
    r->power = LOUD;
    r->lift = 1;
    r->kick = r->duck = 0;
    r->volume = 0;
    r->station = station;
    r->clock = r->given = clock;
    r->error = 0;
    if (station < 0) return;
    const Station *st = &og_stations[station];
    r->level = dsp_gain(st->level);
    for (int i = 0; i < 8; i++) r->mix[i] = i < (int)OG_ARRAY_LEN(st->mix) ? dsp_gain(st->mix[i]) : 1;
    double at = place(station, clock, &r->number);
    og_song_write(&r->song, station, r->number);
    join(r, at - r->song.start);
}

/* Follow the game's clock by playing up to 1 % faster or slower. */
static void follow(Radio *r, double clock) {
    const double block = DSP_BLOCK / (double)DSP_RATE;
    if (clock != r->given) {
        r->given = clock;
        double error = clock - r->clock;
        if (fabs(error) > .4) { tune_in(r, r->station, clock); return; }
        r->error += (error - r->error) * .1;
    }
    r->clock += block + OG_CLAMP(r->error * .002, -block * .01, block * .01);
}

void radio_init(Radio *r) {
    memset(r, 0, sizeof(*r));
    r->station = CL_RADIO_OFF;
    r->random = r->band.random = 0x1f123bb5u;
}

void radio_render(Radio *r, int station, double clock, bool dial, DspBus *out) {
    const float block = DSP_BLOCK / DSP_RATE;
    if (station < 0 || station >= og_station_count) station = CL_RADIO_OFF;
    if (station != r->station) {
        /* Fade out, then search for the next station. */
        r->volume = r->station < 0 ? 0 : r->volume - block * 20;
        if (r->volume <= 0) {
            r->hiss = dial && station >= 0 ? 1.0f : 0.0f;
            tune_in(r, station, clock);
        }
    } else {
        follow(r, clock);
        r->volume = OG_MIN(1.0f, r->volume + block * 3);
    }
    if (r->station < 0) return;

    const Station *st = r->song.station;
    uint64_t number;
    double at = place(r->station, r->clock, &number);
    if (number != r->number) {
        r->number = number;
        og_song_write(&r->song, r->station, number);
        r->step = 0;
        r->signed_off = false;
    }
    at -= r->song.start;
    int total = r->song.bars * st->steps;
    while (r->step < total && r->step * r->song.step_seconds < at + block) {
        play_step(r, r->step, (int)((r->step * r->song.step_seconds - at) * DSP_RATE), 0);
        r->step++;
    }
    if (!r->signed_off && at + r->song.start > SONG_SECONDS - 3) {
        static const int8_t signature[3][4] = {{0, 7, 12, 16}, {12, 7, 4, 0}, {0, 4, 7, 12}};
        Moment m = {r, 0, 0, 1};
        for (int i = 0; i < 4; i++)
            sound(&m, &chime, MIX_SIGNATURE, 72 + signature[r->station % 3][i], .9f, i * 7200, i == 3 ? 1.5 : .3);
        r->signed_off = true;
    }

    for (int i = 0; i < r->hit_count; ) {
        if (r->hits[i].frames >= DSP_BLOCK) { r->hits[i++].frames -= DSP_BLOCK; continue; }
        band_drum(&r->band, st->drums ? &st->drums[r->hits[i].piece] : NULL, r->hits[i].piece, r->hits[i].volume);
        if (r->hits[i].piece == DRUM_KICK && r->hits[i].volume > .5f) r->kick = 1;
        r->hits[i] = r->hits[--r->hit_count];
    }

    DspBus bus;
    memset(&bus, 0, sizeof(bus));
    r->duck += (r->kick - r->duck) * .4f;
    r->kick *= dsp_fade(.11f);
    float duck = 1 - st->duck * r->duck;
    float mix[8] = {1, .35f + .65f * duck, duck, duck, duck, .5f + .5f * duck, 1, 1};
    for (int i = 0; i < 8; i++) mix[i] *= r->mix[i];
    float bend = 1;
    if (st->dust > 0) {
        r->wobble = dsp_wrap(r->wobble + block * .55f);
        bend += st->dust * .0022f * dsp_sin(r->wobble);
    }
    band_render(&r->band, &bus, mix, bend);
    dsp_chorus(&r->chorus, &bus);
    dsp_echo(&r->echo, &bus, (float)r->song.step_seconds * st->echo, .42f);
    dsp_reverb(&r->reverb, &bus, st->room, st->bright);

    /* Like a real station, make quiet passages louder, so that they do not get
     * lost in the noise of a car. */
    float power = 0;
    for (int i = 0; i < DSP_BLOCK; i++) power += bus.left[i] * bus.left[i] + bus.right[i] * bus.right[i];
    power *= r->level * r->level / DSP_BLOCK;
    r->power += (power - r->power) * (1 - dsp_fade(power > r->power ? .08f : 1.5f));
    float lift = OG_CLAMP(powf((r->power + 1e-6f) / LOUD, -.22f), 1.0f, 1.9f), before = r->lift;
    r->lift = lift;

    float volume = r->volume * r->level;
    DspTuning top = dsp_tune(st->top > 0 ? st->top : 18000, .7f);
    DspTuning tuning = dsp_tune(700 + 2600 * r->hiss, 1.5f);
    float hiss = r->hiss * dsp_fade(.13f);
    for (int i = 0; i < DSP_BLOCK; i++) {
        float left = bus.left[i], right = bus.right[i];
        if (st->dust > 0) {
            float n = dsp_noise(&r->random);
            r->pop = r->pop * .8f + (n > .99965f ? dsp_noise(&r->random) * .25f : 0) * st->dust;
            left += r->pop + n * .0025f * st->dust;
            right += r->pop * .7f + n * .0025f * st->dust;
        }
        if (st->top > 0) {
            left = dsp_filter(&r->top[0], &top, left).low;
            right = dsp_filter(&r->top[1], &top, right).low;
        }
        float noise = r->hiss > .001f ? dsp_filter(&r->tuning, &tuning, dsp_noise(&r->random)).band *
                                        (r->hiss + (hiss - r->hiss) * (float)i / DSP_BLOCK) * .16f : 0;
        float gain = volume * (before + (lift - before) * (float)i / DSP_BLOCK);
        out->left[i] += dsp_soft(left * gain) + noise;
        out->right[i] += dsp_soft(right * gain) + noise;
    }
    r->hiss = hiss;
}
