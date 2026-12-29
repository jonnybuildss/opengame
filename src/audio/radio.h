#ifndef OG_AUDIO_RADIO_H
#define OG_AUDIO_RADIO_H
#include "songs.h"

typedef struct {
    Band band;
    DspChorus chorus;
    DspEcho echo;
    DspReverb reverb;
    Song song;
    int station;       /* -1 while the radio is off */
    uint64_t number;   /* of the song on this station */
    double clock;      /* seconds of the shared world clock */
    double given, error; /* last clock value from the game; smoothed difference */
    int step;          /* next step of the song */
    bool signed_off;   /* the station has played its signature after the song */
    struct { int frames, piece; float volume; } hits[32]; /* drum hits still to come */
    int hit_count;
    float kick, duck;  /* 1 when the kick sounds, then falls; the same without jumps */
    float level, mix[8]; /* of the station's sounds */
    float volume, hiss;
    float power, lift;   /* recent strength of the music; how much louder to play it */
    float wobble, pop;
    DspFilter top[2], tuning;
    uint32_t random;
} Radio;

void radio_init(Radio *r);
/* Add one block of a station to the left and right channels of out. dial adds the
 * noise between two stations when the station changes. */
void radio_render(Radio *r, int station, double clock, bool dial, DspBus *out);

#endif
