#include "dsp.h"

/* Two copies that drift slightly in pitch make a mono sound wide. */
void dsp_chorus(DspChorus *c, DspBus *bus) {
    const uint32_t mask = OG_ARRAY_LEN(c->line) - 1;
    float delay[2][2];
    for (int k = 0; k < 2; k++) {
        float phase = dsp_wrap(c->phase + (float)k * DSP_BLOCK * .7f / DSP_RATE);
        delay[0][k] = 620 + 150 * dsp_sin(phase);
        delay[1][k] = 780 + 150 * dsp_sin(dsp_wrap(phase + .3f));
    }
    c->phase = dsp_wrap(c->phase + DSP_BLOCK * .7f / DSP_RATE);
    for (int i = 0; i < DSP_BLOCK; i++) {
        c->line[c->at & mask] = bus->chorus[i];
        float out[2];
        for (int k = 0; k < 2; k++) {
            float d = delay[k][0] + (delay[k][1] - delay[k][0]) * (float)i / DSP_BLOCK;
            uint32_t whole = (uint32_t)d;
            float part = d - (float)whole;
            float a = c->line[(c->at - whole) & mask], b = c->line[(c->at - whole - 1) & mask];
            out[k] = a + (b - a) * part;
        }
        bus->left[i] += out[0];
        bus->right[i] += out[1];
        c->at++;
    }
}

/* Repeats that alternate between left and right and become duller. */
void dsp_echo(DspEcho *e, DspBus *bus, float seconds, float feedback) {
    const uint32_t mask = OG_ARRAY_LEN(e->line[0]) - 1;
    uint32_t delay = (uint32_t)(OG_CLAMP(seconds, .02f, .68f) * DSP_RATE);
    for (int i = 0; i < DSP_BLOCK; i++) {
        float left = e->line[0][(e->at - delay) & mask];
        float right = e->line[1][(e->at - delay) & mask];
        e->damp[0] += .35f * (left - e->damp[0]);
        e->damp[1] += .35f * (right - e->damp[1]);
        /* The tiny offset keeps fading sounds out of the slow denormal range. */
        e->line[0][e->at & mask] = bus->echo[i] + e->damp[1] * feedback + 1e-18f;
        e->line[1][e->at & mask] = e->damp[0] * feedback + 1e-18f;
        bus->left[i] += left;
        bus->right[i] += right;
        bus->reverb[i] += (left + right) * .15f;
        e->at++;
    }
}

/* Four delay lines of different length that feed each other. */
void dsp_reverb(DspReverb *r, DspBus *bus, float seconds, float brightness) {
    static const uint16_t length[4] = {2203, 2777, 3191, 3607};
    static const uint16_t spread[2] = {347, 113};
    float gain[4];
    for (int k = 0; k < 4; k++) gain[k] = powf(10, -3 * (float)length[k] / (DSP_RATE * OG_MAX(seconds, .1f))) * .5f;
    for (int i = 0; i < DSP_BLOCK; i++) {
        float in = bus->reverb[i] + 1e-18f;
        for (int k = 0; k < 2; k++) {
            float old = r->diffuse[k][(r->at - spread[k]) & 511];
            float now = in - .6f * old;
            r->diffuse[k][r->at & 511] = now;
            in = old + .6f * now;
        }
        float v[4];
        for (int k = 0; k < 4; k++) {
            float old = r->line[k][(r->at - length[k]) & 4095];
            r->damp[k] += brightness * (old - r->damp[k]);
            v[k] = r->damp[k];
        }
        float a = v[0] + v[1], b = v[0] - v[1], c = v[2] + v[3], d = v[2] - v[3];
        r->line[0][r->at & 4095] = in + (a + c) * gain[0];
        r->line[1][r->at & 4095] = in + (b + d) * gain[1];
        r->line[2][r->at & 4095] = in + (a - c) * gain[2];
        r->line[3][r->at & 4095] = in + (b - d) * gain[3];
        bus->left[i] += (v[0] + v[2]) * .5f;
        bus->right[i] += (v[1] + v[3]) * .5f;
        r->at++;
    }
}
