#ifndef OG_CITY_AUDIO_H
#define OG_CITY_AUDIO_H
#include "og/sound.h"

#define CITY_AUDIO_OTHERS 8

/* What the game remembers between frames to describe its sounds. */
typedef struct {
    ClSongInfo song;       /* on the chosen station */
    double song_checked;
    double panel_until;    /* the radio panel is visible until then */
    double save_at;        /* when to save the chosen station; 0 if it is saved */
    bool driving;
    /* Other players' cars, whose speed follows from their movement. */
    struct { uint64_t id; OgVec3 position, velocity; } others[CITY_AUDIO_OTHERS];
} CityAudio;

#endif
