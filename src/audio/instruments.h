#ifndef OG_AUDIO_INSTRUMENTS_H
#define OG_AUDIO_INSTRUMENTS_H
#include "dsp.h"

typedef enum {
    WAVE_SINE,
    WAVE_TRIANGLE,
    WAVE_SAW,
    WAVE_PULSE,
    WAVE_BELL,   /* a sine bent by another sine: electric pianos, bells, mallets */
    WAVE_ORGAN,
    WAVE_STRING  /* a plucked string */
} WaveType;

typedef struct {
    WaveType wave;
    int copies;                /* detuned copies of a saw or pulse, 1 to 3 */
    float detune;              /* cents between the copies */
    float color;               /* pulse width, depth of a bell, brightness of a string */
    float ratio;               /* bell: pitch of the bending sine relative to the note */
    float sub;                 /* level of a sine one octave lower */
    float breath;              /* level of noise; for a bell, of its hard attack */
    float attack, decay, sustain, release; /* seconds; sustain is a level */
    float cutoff, resonance;   /* low-pass filter in Hz at middle C */
    float sweep, sweep_time;   /* octaves by which each note opens the filter, seconds */
    float vibrato;             /* cents */
    float glide;               /* seconds to slide from the previous note */
    float level, pan;
    float chorus, echo, reverb; /* level sent to each effect */
} Instrument;

typedef struct {
    float high, low, fall;     /* tone that falls from high to low Hz; seconds */
    float tone, tone_time;     /* level and seconds until it fades */
    float noise, noise_time;
    float bottom, top;         /* range of the noise in Hz */
    float metal;               /* level of the ring of a cymbal */
    int bursts;                /* a clap starts with several short bursts */
    float pan, reverb;
} Drum;

enum { DRUM_KICK, DRUM_SNARE, DRUM_CLAP, DRUM_HAT, DRUM_OPEN, DRUM_RIDE, DRUM_TOM, DRUM_SHAKER, DRUM_COUNT };

#define STRING_LONGEST 1024 /* frames in one period of the lowest string */

typedef struct {
    const Instrument *sound; /* NULL if the voice is free */
    int part;                /* musician that plays the note */
    int delay, length;       /* frames until the note starts and is released */
    bool started, released, stopped;
    float hz, from, slide;
    float volume, level, gain;
    float open;              /* falls from 1 to 0 as the filter closes */
    float time;
    float phase[3], bend, low;
    DspFilter filter;
    uint32_t random;
    float line[STRING_LONGEST];
    int line_length, line_at;
    float line_loss, line_damp, line_tune, line_in, line_out;
} Voice;

typedef struct {
    const Drum *sound;
    bool stopped;
    float volume, time, phase, tone, noise;
    float metal[6];
    DspFilter bottom, top;
    uint32_t random;
} DrumVoice;

#define VOICES 32

typedef struct {
    Voice voices[VOICES];
    DrumVoice drums[DRUM_COUNT][2]; /* the last hit fades out while the next one sounds */
    uint8_t drum[DRUM_COUNT];       /* which of the two was hit last */
    float last_hz[8]; /* previous note of each part, for slides */
    uint32_t random;
} Band;

float note_hz(float note); /* 69 is the A at 440 Hz */
void band_note(Band *b, const Instrument *sound, int part, float note, float volume, int delay, int length);
void band_drum(Band *b, const Drum *sound, int piece, float volume);
void band_silence(Band *b);
/* Add one block. mix scales each part, for example to duck it under the kick. */
void band_render(Band *b, DspBus *bus, const float mix[8], float bend);

#endif
