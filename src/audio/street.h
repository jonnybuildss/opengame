#ifndef OG_AUDIO_STREET_H
#define OG_AUDIO_STREET_H
#include "dsp.h"
#include "og/sound.h"

typedef struct {
    bool on;
    float starter, flare;     /* seconds of the starter motor left; extra speed after it */
    float rpm, load, running;
    int gear;
    float shift;              /* seconds until the next gear is in */
    float phase, strength;    /* of the cylinder that fires */
    int cylinder;
    float pipe[1024], damp;
    uint32_t at;
    float whirr, whirr_gain;
    DspFilter tone, rumble;
} Engine;

typedef struct {
    float level, phase[2];
    DspFilter filter;
} Horn;

typedef struct {
    uint32_t id;
    bool used, seen;
    float left, right, pitch, cutoff, speed, phase;
    DspFilter filter;
    Horn horn;
} PassingCar;

/* Something that happens now and then in the distance. */
enum { CALL_BIRD, CALL_DOG, CALL_HORN, CALL_SIREN, CALL_THUNDER, CALL_KINDS };

typedef struct {
    bool active;
    int kind, count;          /* chirps, barks or honks still to come */
    float time, length, pause;
    float hz, bend, volume, pan;
    float phase[2];
    DspFilter filter;
} Call;

/* A value that wanders between 0 and 1. */
typedef struct { float value, target, wait; } Drift;

typedef struct {
    Engine engine;
    float road_gain, wind_gain, skid;
    DspFilter road, rush, squeal[2];
    float squeal_phase;
    Horn horn;

    PassingCar cars[CL_SOUND_CARS];
    Call calls[6];
    float wait[CALL_KINDS];   /* seconds until the next one */
    Drift gust, traffic, chatter;
    float city, nature, night, wind, rain, muffled;
    float cricket[2], cricket_beat[2];
    DspFilter hum, whoosh, air, drops, patter, wall[2];
    DspReverb reverb;
    uint32_t random;
} Street;

void street_init(Street *s);
/* Add one block of vehicles and surroundings. age is the time in seconds since
 * the game described the scene. */
void street_render(Street *s, const ClScene *scene, float age, float effects, float ambient, DspBus *out);

#endif
