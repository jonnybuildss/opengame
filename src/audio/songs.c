#include "songs.h"

static uint64_t mix(uint64_t a, uint64_t b) {
    return og_mix64(a * 0x9e3779b97f4a7c15ULL + b + 0x632be59bd9b4e019ULL);
}

float og_song_chance(const Song *s, int bar, int step, int what) {
    uint64_t place = (uint64_t)(uint32_t)bar << 32 | (uint64_t)(uint32_t)(step & 0xffff) << 8 | (uint64_t)(what & 0xff);
    return (float)(mix(s->seed, place) >> 40) / 16777216.0f;
}

/* Read one chord name such as "Am", "F", "Bbmaj7" or "G7". */
bool og_chord_read(const char **text, int home, Chord *out) {
    static const int8_t letters[7] = {9, 11, 0, 2, 4, 5, 7}; /* A to G */
    static const struct { const char *name; int8_t count, notes[5]; } kinds[] = {
        {"", 3, {0, 4, 7}}, {"m", 3, {0, 3, 7}}, {"7", 4, {0, 4, 7, 10}}, {"m7", 4, {0, 3, 7, 10}},
        {"maj7", 4, {0, 4, 7, 11}}, {"9", 5, {0, 4, 7, 10, 14}}, {"m9", 5, {0, 3, 7, 10, 14}},
        {"maj9", 5, {0, 4, 7, 11, 14}}, {"6", 4, {0, 4, 7, 9}}, {"m6", 4, {0, 3, 7, 9}},
        {"sus2", 3, {0, 2, 7}}, {"sus4", 3, {0, 5, 7}}, {"5", 2, {0, 7}}, {"add9", 4, {0, 4, 7, 14}},
        {"dim", 3, {0, 3, 6}}, {"m7b5", 4, {0, 3, 6, 10}}
    };
    const char *p = *text;
    while (*p == ' ') p++;
    if (*p < 'A' || *p > 'G') return false;
    int root = letters[*p++ - 'A'];
    if (*p == '#') { root++; p++; }
    else if (*p == 'b') { root--; p++; }
    size_t n = strcspn(p, " ");
    for (size_t i = 0; i < OG_ARRAY_LEN(kinds); i++) {
        if (strlen(kinds[i].name) != n || strncmp(kinds[i].name, p, n)) continue;
        out->root = (int8_t)og_floor_mod(root - home, 12);
        out->count = kinds[i].count;
        memcpy(out->notes, kinds[i].notes, sizeof(out->notes));
        *text = p + n;
        return true;
    }
    return false;
}

/* Repeat the written chords until the phrase is full. */
static void write_chords(Chord out[SONG_PHRASE], const char *text, int home) {
    const char *p = text;
    int n = 0;
    while (n < SONG_PHRASE && og_chord_read(&p, home, &out[n])) n++;
    if (!n) out[n++] = (Chord){0, 3, {0, 4, 7, 0, 0}};
    for (int i = n; i < SONG_PHRASE; i++) out[i] = out[i - n];
}

static int choices(const char *const *list, int most) {
    int n = 0;
    while (n < most && list[n]) n++;
    return n;
}

/* ---------- Melodies ---------- */

typedef struct { int8_t notes[12]; int count; } Scale;

static Scale read_scale(const char *text) {
    Scale s = {{0}, 0};
    for (const char *p = text; *p && s.count < 12; ) {
        int v = 0;
        for (; *p >= '0' && *p <= '9'; p++) v = v < 12 ? v * 10 + *p - '0' : v;
        while (*p && (*p < '0' || *p > '9')) p++;
        s.notes[s.count++] = (int8_t)(v % 12);
    }
    if (!s.count) s.count = 1;
    return s;
}

static int scale_note(const Scale *s, int degree) {
    return s->notes[og_floor_mod(degree, s->count)] + 12 * og_floor_div(degree, s->count);
}

/* The degree whose note is closest to the given one. */
static int scale_degree(const Scale *s, int note) {
    int from = (og_floor_div(note, 12) - 1) * s->count, best = from, least = 99;
    for (int d = from; d < from + 3 * s->count; d++) {
        int off = abs(scale_note(s, d) - note);
        if (off < least) { least = off; best = d; }
    }
    return best;
}

static bool in_scale(const Scale *s, int note) { return scale_note(s, scale_degree(s, note)) == note; }

static bool in_chord(const Chord *c, int note) {
    for (int i = 0; i < OG_MIN(c->count, 4); i++)
        if (og_floor_mod(c->root + c->notes[i] - note, 12) == 0) return true;
    return false;
}

/* The nearest note of the chord. direction decides between two equally near
 * ones; if it is given, the note itself does not count. */
static int chord_note(const Chord *c, int note, int direction) {
    if (!direction && in_chord(c, note)) return note;
    for (int off = 1; off < 12; off++) {
        if (direction <= 0 && in_chord(c, note - off)) return note - off;
        if (direction >= 0 && in_chord(c, note + off)) return note + off;
    }
    return note;
}

/* A melody is one idea of two bars that is repeated, answered and brought home:
 * idea, answer, idea, ending. It moves mostly in small steps and rests on notes
 * of the chord, so that it can be sung. */
static void write_tune(Song *s, int which, uint64_t seed) {
    const Station *st = s->station;
    memset(s->tune[which], TUNE_NONE, sizeof(s->tune[which]));
    int rhythms = choices(st->tune, 4);
    if (!rhythms) return;
    const Scale scale = read_scale(st->scale);
    const int low = which ? 0 : -4, high = which ? 14 : 11; /* a chorus is sung higher */
    const int total = st->steps * 2;
    int ideas[2];
    ideas[0] = (int)(mix(seed, 1) % (uint64_t)rhythms);
    ideas[1] = (int)(mix(seed, 2) % (uint64_t)rhythms);
    int note = 0;
    for (int section = 0; section < SONG_PHRASE / 2; section++) {
        const int answer = section & 1;
        const char *rhythm = st->tune[ideas[answer]];
        const uint64_t shape = mix(seed, answer ? 77 : 33);
        const int length = OG_MIN((int)strlen(rhythm), total);
        int final = -1, leap = 0;
        for (int i = 0; i < length; i++) if (strchr("xXo", rhythm[i])) final = i;
        for (int i = 0, n = 0; i < length; i++) {
            if (!strchr("xXo", rhythm[i])) continue;
            static const int8_t moves[16] = {0, 1, 1, 1, 1, -1, -1, -1, -1, -1, 2, 2, -2, -2, 3, -3};
            int move = moves[mix(shape, (uint64_t)n + 10) & 15];
            if (leap) move = leap > 0 ? -1 : 1; /* fill the gap that a leap has left */
            leap = abs(move) > 2 ? move : 0;
            int before = note;
            if (n || answer) {
                note = scale_note(&scale, scale_degree(&scale, before) + move);
                if (note < low || note > high) {
                    move = -move;
                    note = scale_note(&scale, scale_degree(&scale, before) + move);
                }
            } else note = scale_note(&scale, scale_degree(&scale, (low + high) / 2 + (int)(shape >> 60 & 7) - 4));

            const int at = section * total + i;
            const Chord *c = &s->chords[which][at / st->steps];
            int hold = 1;
            while (i + hold < length && rhythm[i + hold] == '-') hold++;
            if (i == final && section == SONG_PHRASE / 2 - 1) {
                /* End at home if the chord allows it. */
                note = chord_note(c, before > 6 ? 12 : 0, 0);
                hold = OG_MAX(hold, OG_MIN(st->beat * 2, total - i));
            } else if (i % (st->beat * 2) == 0 || hold >= st->beat) {
                note = chord_note(c, note, 0);
                if (note == before && move) note = chord_note(c, before, move);
            } else if (!in_chord(c, note)) {
                /* Give way to a note of the chord that is not in the scale. */
                for (int off = -1; off <= 1; off += 2)
                    if (in_chord(c, note + off) && !in_scale(&scale, note + off)) { note += off; break; }
            }
            if (note > high + 3) note -= 12;
            if (note < low - 3) note += 12;
            s->tune[which][at] = (int8_t)note;
            s->held[which][at] = (uint8_t)hold;
            n++;
        }
    }
}

static void add_part(Song *s, int kind, int bars) {
    if (bars <= 0 || s->parts >= (int)OG_ARRAY_LEN(s->part)) return;
    s->part[s->parts].kind = (uint8_t)kind;
    s->part[s->parts].first = (uint8_t)s->bars;
    s->part[s->parts].bars = (uint8_t)bars;
    s->parts++;
    s->bars += bars;
}

/* Fill the time with verses and choruses, with a quiet part before the end. */
static void arrange(Song *s, int total) {
    int intro = total >= 56 ? 8 : 4;
    int left = total - 2 * intro;
    add_part(s, PART_INTRO, intro);
    int blocks = left / 8;
    if (left % 8 >= 4) add_part(s, PART_VERSE, 4);
    int pause = blocks >= 4 ? blocks - 2 : -1;
    for (int i = 0; i < blocks; i++) {
        int kind = i == pause ? PART_BREAK : i == blocks - 1 || (i & 1) ? PART_CHORUS : PART_VERSE;
        add_part(s, kind, 8);
    }
    add_part(s, PART_END, intro);
}

int og_song_part(const Song *s, int bar) {
    for (int i = s->parts - 1; i > 0; i--)
        if (bar >= s->part[i].first) return i;
    return 0;
}

static const char *const people[] = {
    "The Parking Meters", "Nora Vale", "Static Bloom", "Kid Meridian", "The Low Tides", "Juno & the Rivers",
    "Marlo Finch", "Glass Harbour", "Odette Sunday", "The Last Buses", "Pablo Sereno", "Velvet Antenna",
    "Sister Comet", "Little Avalanche", "The Corner Store", "Ezra Bloom", "Tomorrow's Weather", "Luz del Rio",
    "Captain Daylight", "The Borrowed Coats", "Ivy Lane", "Copper Kites", "Theo Marsh", "The Slow Elevators"
};

void og_song_write(Song *s, int station, uint64_t number) {
    memset(s, 0, sizeof(*s));
    station = OG_CLAMP(station, 0, og_station_count - 1);
    const Station *st = &og_stations[station];
    s->station = st;
    /* The name instead of the position: adding a station does not change the others. */
    uint64_t name = 0;
    for (const char *p = st->name; *p; p++) name = mix(name, (uint64_t)(unsigned char)*p);
    s->seed = mix(name, number);

    uint64_t r = mix(s->seed, 1);
    int bpm = st->slowest + (int)(r % (uint64_t)OG_MAX(1, st->fastest - st->slowest + 1));
    s->step_seconds = 60.0 / bpm / st->beat;
    s->start = .4;
    /* Adjust the speed slightly so that a whole number of phrases fills the time. */
    double seconds = SONG_SECONDS - 4.5;
    int bars = 4 * (int)(seconds / (s->step_seconds * st->steps * 4) + .5);
    arrange(s, OG_CLAMP(bars, 24, 120));
    s->step_seconds = seconds / (s->bars * st->steps);
    s->key = (int)(mix(s->seed, 2) % 9) - 4;

    uint64_t a = mix(s->seed, 3), b = mix(s->seed, 4);
    write_chords(s->chords[0], st->verse[a % (uint64_t)OG_MAX(1, choices(st->verse, 3))], st->home);
    write_chords(s->chords[1], st->chorus[b % (uint64_t)OG_MAX(1, choices(st->chorus, 3))], st->home);
    /* The last chord: the home note with the third of the scale. */
    s->last = (Chord){0, 3, {0, strstr(st->scale, " 3") ? 3 : 4, 7, 0, 0}};
    write_tune(s, 0, mix(s->seed, 5));
    write_tune(s, 1, mix(s->seed, 6));
    s->quiet = (uint8_t)(a >> 32 & 1);
    s->loud = (uint8_t)(b >> 32 & 1);
    s->bass = (uint8_t)(mix(s->seed, 7) % (uint64_t)OG_MAX(1, choices(st->bass, 3)));
    s->keys = (uint8_t)(mix(s->seed, 8) % (uint64_t)OG_MAX(1, choices(st->keys, 3)));
    s->run = (uint8_t)(mix(s->seed, 9) % (uint64_t)OG_MAX(1, choices(st->run, 3)));

    uint64_t t = mix(s->seed, 10);
    int first = choices(st->first, 8), second = choices(st->second, 8);
    if (first && second)
        snprintf(s->title, sizeof(s->title), "%s %s", st->first[t % (uint64_t)first],
                 st->second[(t >> 20) % (uint64_t)second]);
    og_copy(s->artist, sizeof(s->artist), people[(t >> 40) % OG_ARRAY_LEN(people)]);
}
