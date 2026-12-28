#ifndef OG_CITY_AUDIO_H
#define OG_CITY_AUDIO_H
#include "og/sound.h"

#define CITY_AUDIO_OTHERS 8

/* The station that a car plays loudly enough to be heard outside, or CL_RADIO_OFF. */
int city_car_station(int index, unsigned color);

/* What the game remembers between frames to describe its sounds. */
typedef struct {
    ClSongInfo song;       /* on the chosen station */
    double song_checked;
    double panel_until;    /* the radio panel is visible until then */
    double save_at;        /* when to save the chosen station; 0 if it is saved */
    bool driving;
    int nearby;            /* the station that the player hears on foot */
    float nearby_volume;
    /* The clock of the world. See world_clock in city_audio.c. */
    uint8_t world[16];
    uint64_t tick, first_tick;
    double clock, first_time;
    int tick_rate;
    /* Other players' cars, whose speed follows from their movement. */
    struct { uint64_t id; OgVec3 position, velocity; } others[CITY_AUDIO_OTHERS];
} CityAudio;

#endif
