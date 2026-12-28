#ifndef OG_SOUND_H
#define OG_SOUND_H
#include "og/client.h"

/* Radio, vehicles and background sounds. All of them are calculated while they
 * play. The game describes what surrounds the player once per frame; a thread of
 * the mixer turns the description into sound. */

#define CL_RADIO_OFF (-1)
#define CL_SOUND_CARS 24

/* ---------- Radio ---------- */

typedef struct {
    char title[48], artist[48];
    double position; /* seconds since the song started */
} ClSongInfo;

int cl_radio_count(void);
const char *cl_radio_name(int station);
const char *cl_radio_style(int station);
uint32_t cl_radio_color(int station);
/* Where music plays. Each station names the places that it suits. */
enum { CL_PLACE_CAR = 1, CL_PLACE_CAFE = 2, CL_PLACE_RESTAURANT = 4, CL_PLACE_SHOP = 8 };
/* A station that suits a place. The same choice always gives the same station. */
int cl_radio_for(int place, uint64_t choice);
/* The song that a station plays at a time of the shared world clock, in seconds. */
void cl_radio_song(int station, double clock, ClSongInfo *out);

/* ---------- What the player hears ---------- */

typedef struct {
    int station;    /* CL_RADIO_OFF for none */
    float volume;   /* 0 to 1 */
    float pan;      /* -1 left to 1 right */
    float muffled;  /* 0 to 1: through a wall or a closed window */
    bool small;     /* from a small speaker */
    bool dial;      /* with the noise between two stations */
} ClMusic;

typedef struct {
    uint32_t id;               /* a car keeps its number while it can be heard */
    OgVec3 position, velocity; /* metres, metres per second */
    bool horn;
} ClSoundCar;

typedef struct {
    double clock;              /* of the shared world, in seconds */
    OgVec3 position, velocity; /* of the player */
    float yaw;                 /* direction the player looks in */
    float muffled;             /* 0 outdoors, 1 inside a building */
    ClMusic music;

    bool driving, horn;        /* the player's own car */
    float speed;               /* metres per second, negative in reverse */
    float throttle, skid;      /* 0 to 1 */

    ClSoundCar cars[CL_SOUND_CARS];
    int car_count;

    /* Surroundings, each 0 to 1. */
    float city, nature, night, wind, rain;
    bool loop;                 /* repeat the ambient sound from the assets instead */
} ClScene;

/* cl_audio_prepare adds radio, vehicles and surroundings to cl_audio_mix.
 * cl_audio_start also plays the result on a thread of its own. It succeeds
 * without a sound device, and uses one as soon as it appears. */
bool cl_audio_prepare(ClAudio *a);
bool cl_audio_start(ClAudio *a);
void cl_audio_stop(ClAudio *a);
void cl_audio_volumes(ClAudio *a, float master, float effects, float music, float ambient);
void cl_audio_scene(ClAudio *a, const ClScene *scene);
/* Hold this lock while replacing the samples in ClAudio.sounds. */
void cl_audio_lock(ClAudio *a);
void cl_audio_unlock(ClAudio *a);

#endif
