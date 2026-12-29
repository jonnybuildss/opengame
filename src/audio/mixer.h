#ifndef OG_AUDIO_MIXER_H
#define OG_AUDIO_MIXER_H
#include "radio.h"
#include "street.h"

typedef struct ClMixer {
    OgMutex *lock;            /* for ClAudio, next and changed */
    OgThread *thread;
    OgAtomic stop;
    ClScene next;             /* latest description from the game */
    bool changed;

    /* Everything below belongs to the thread that mixes. */
    ClScene scene;
    float age;                /* seconds since the game described the scene */
    double clock;             /* of the world; continues while the game is busy */
    float volume[3];          /* effects, music, surroundings; these follow the settings */
    Radio radio;
    float music_volume, pan, muffled, small;
    DspFilter wall[2], speaker;
    Street street;
    float left[DSP_BLOCK], right[DSP_BLOCK]; /* the block that is being played */
    int played;               /* frames of it that have been used */
} ClMixer;

void mixer_init(ClMixer *m);
/* Calculate the next block of everything except the sounds from the assets. */
void mixer_block(ClMixer *m, float effects, float music, float ambient);

#endif
