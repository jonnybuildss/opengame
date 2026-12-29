#ifndef OG_AUDIO_SONGS_H
#define OG_AUDIO_SONGS_H
#include "instruments.h"

#define SONG_SECONDS 160 /* every song ends within this time; then the next one starts */
#define SONG_STEPS 16    /* most steps in a bar */
#define SONG_PHRASE 8    /* bars after which chords and melody repeat */

/* A radio station: everything needed to write and play its songs.
 *
 * Chords are written by name, one for each bar: "Am F C G". Each song moves them
 * to a key of its own.
 *
 * Rhythms have one character for each step of a bar:
 *   x  a note        X  a loud note      o  a quiet note
 *   -  hold it       .  silence
 * Bass lines name the note of the chord instead: 1 3 5 7, 8 for the octave, and
 * a for a step towards the next chord. */
typedef struct {
    const char *hits[DRUM_COUNT];
} Beat;

typedef struct {
    const char *name, *style;
    uint32_t color;
    int places;                 /* where it plays: CL_PLACE_... in og/sound.h */
    int slowest, fastest;       /* beats per minute */
    int steps, beat;            /* steps in a bar and in a beat */
    float swing;                /* how late every second step is, as part of a step */
    float loose;                /* seconds by which musicians miss the exact time */
    int home;                   /* the note that songs return to: 0 is C, 9 is A */
    const char *scale;          /* notes of the melody, in semitones above home */

    const char *verse[3], *chorus[3];
    Beat quiet[2], loud[2];
    const char *bass[3];
    const char *keys[3];
    const char *run[3];         /* fast notes that climb up and down the chord */
    const char *tune[4];        /* rhythms of the melody, two bars each */

    const Instrument *bass_sound, *keys_sound, *pad_sound, *run_sound, *tune_sound;
    const Drum *drums;
    int bass_low, keys_low, tune_low; /* lowest notes: 60 is middle C. The melody moves
                                       * around the first home note from tune_low up. */
    float strum;                /* seconds between the strings of a chord */
    float duck;                 /* how far the kick pushes the other parts down */
    float room, bright;         /* seconds of reverb; its brightness */
    float echo;                 /* steps between echoes */
    float dust;                 /* crackle and wobble of an old record */
    float top;                  /* highest frequency in Hz, 0 for all */
    float level, mix[6];        /* decibels to add to everything, and to drums, bass, keys,
                                 * pad, run and tune */
    const char *first[8], *second[8]; /* words for song titles */
} Station;

extern const Station og_stations[];
extern const int og_station_count;

typedef struct {
    int8_t root;                /* semitones above home */
    int8_t count, notes[5];     /* semitones above the root */
} Chord;

enum { PART_INTRO, PART_VERSE, PART_CHORUS, PART_BREAK, PART_END };
enum { TUNE_NONE = -100 };

typedef struct {
    const Station *station;
    uint64_t seed;
    char title[48], artist[48];
    double step_seconds, start; /* start: seconds of silence before the first bar */
    int key;                    /* semitones added to every written note */
    int bars, parts;
    struct { uint8_t kind, first, bars; } part[16];
    Chord chords[2][SONG_PHRASE], last;  /* verse and chorus; the final chord */
    int8_t tune[2][SONG_PHRASE * SONG_STEPS]; /* semitones from the home note, or TUNE_NONE */
    uint8_t held[2][SONG_PHRASE * SONG_STEPS]; /* steps for which each note sounds */
    uint8_t quiet, loud, bass, keys, run;     /* chosen rhythms */
} Song;

/* The same station and number always give the same song. */
void og_song_write(Song *s, int station, uint64_t number);
bool og_chord_read(const char **text, int home, Chord *out);
int og_song_part(const Song *s, int bar);
/* One value between 0 and 1 for each place in a song. */
float og_song_chance(const Song *s, int bar, int step, int what);

#endif
