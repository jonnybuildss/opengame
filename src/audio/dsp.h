#ifndef OG_AUDIO_DSP_H
#define OG_AUDIO_DSP_H
#include "og/core.h"
#include <math.h>

/* Building blocks for sounds that are calculated while they play. Phases count
 * periods and stay between 0 and 1. */

#define DSP_RATE 48000.0f
#define DSP_BLOCK 64 /* frames between updates of volume, pitch and filters */

/* sin(2 pi phase), accurate to about 0.1 %. */
static inline float dsp_sin(float phase) {
    float x = phase - .5f;
    float y = x * (16 * fabsf(x) - 8);
    return y * (.775f + .225f * fabsf(y));
}

/* Bring a phase above -16 back between 0 and 1. */
static inline float dsp_wrap(float phase) {
    phase += 16;
    return phase - (float)(int32_t)phase;
}

static inline float dsp_noise(uint32_t *random) {
    *random = *random * 1664525u + 1013904223u;
    return (float)(int32_t)*random * 4.6566129e-10f;
}

/* Limit smoothly to -1..1. Quiet sounds stay unchanged. */
static inline float dsp_soft(float x) {
    x = OG_CLAMP(x, -3.0f, 3.0f);
    float q = x * x;
    return x * (27 + q) / (27 + 9 * q);
}

/* Share of a distance that remains after one block, for changes that take about
 * the given number of seconds. */
static inline float dsp_fade(float seconds) {
    return expf(-(float)DSP_BLOCK / (DSP_RATE * OG_MAX(seconds, .0005f)));
}

/* Factor for a change in decibels: 6 is twice as strong, -6 half. */
static inline float dsp_gain(float decibels) { return powf(10, decibels / 20); }

/* State-variable filter that stays stable while its frequency changes. */
typedef struct { float a, b; } DspFilter;
typedef struct { float k, a1, a2, a3; } DspTuning;

static inline DspTuning dsp_tune(float hz, float resonance) {
    float g = tanf(3.14159265f * OG_CLAMP(hz, 10.0f, 21000.0f) / DSP_RATE);
    DspTuning t;
    t.k = 1 / OG_MAX(resonance, .3f);
    t.a1 = 1 / (1 + g * (g + t.k));
    t.a2 = g * t.a1;
    t.a3 = g * t.a2;
    return t;
}

typedef struct { float low, band, high; } DspBands;

static inline DspBands dsp_filter(DspFilter *f, const DspTuning *t, float in) {
    float d = in - f->b;
    float band = t->a1 * f->a + t->a2 * d;
    float low = f->b + t->a2 * f->a + t->a3 * d;
    f->a = 2 * band - f->a;
    f->b = 2 * low - f->b;
    DspBands out = {low, band, in - t->k * band - low};
    return out;
}

/* One block of the final sound and of the sound sent to each effect. */
typedef struct {
    float left[DSP_BLOCK], right[DSP_BLOCK];
    float chorus[DSP_BLOCK], echo[DSP_BLOCK], reverb[DSP_BLOCK];
} DspBus;

typedef struct {
    float line[2048];
    uint32_t at;
    float phase;
} DspChorus;

typedef struct {
    float line[2][32768];
    uint32_t at;
    float damp[2];
} DspEcho;

typedef struct {
    float diffuse[2][512];
    float line[4][4096];
    float damp[4];
    uint32_t at;
} DspReverb;

/* Add an effect to the left and right channels of the bus. */
void dsp_chorus(DspChorus *c, DspBus *bus);
void dsp_echo(DspEcho *e, DspBus *bus, float seconds, float feedback);
void dsp_reverb(DspReverb *r, DspBus *bus, float seconds, float brightness);

#endif
