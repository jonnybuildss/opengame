#include "mixer.h"

void mixer_init(ClMixer *m) {
    memset(m, 0, sizeof(*m));
    radio_init(&m->radio);
    street_init(&m->street);
    m->scene.music.station = m->next.music.station = CL_RADIO_OFF;
    m->played = DSP_BLOCK;
}

static void glide(float *value, float target, float seconds) {
    *value = target + (*value - target) * dsp_fade(seconds);
}

static void add_music(ClMixer *m, const ClMusic *music, double clock, float volume, DspBus *out) {
    DspBus bus;
    memset(&bus, 0, sizeof(bus));
    radio_render(&m->radio, music->station, clock, music->dial, &bus);
    float before = m->music_volume;
    glide(&m->music_volume, volume * OG_CLAMP(music->volume, 0.0f, 1.0f), .06f);
    glide(&m->pan, OG_CLAMP(music->pan, -1.0f, 1.0f), .06f);
    glide(&m->muffled, OG_CLAMP(music->muffled, 0.0f, 1.0f), .1f);
    glide(&m->small, music->small ? 1.0f : 0.0f, .1f);
    if (m->radio.station < 0) return;

    DspTuning wall = dsp_tune(210 * powf(90, 1 - m->muffled), .7f), speaker = dsp_tune(1350, .55f);
    float mono = OG_MAX(m->small, m->muffled);
    float left = sqrtf(1 - m->pan), right = sqrtf(1 + m->pan);
    for (int i = 0; i < DSP_BLOCK; i++) {
        float middle = .5f * (bus.left[i] + bus.right[i]);
        float thin = dsp_filter(&m->speaker, &speaker, middle).band * 1.3f;
        middle += (thin - middle) * m->small;
        float gain = before + (m->music_volume - before) * (float)i / DSP_BLOCK;
        float l = bus.left[i] + (middle - bus.left[i]) * mono, r = bus.right[i] + (middle - bus.right[i]) * mono;
        out->left[i] += dsp_filter(&m->wall[0], &wall, l).low * left * gain;
        out->right[i] += dsp_filter(&m->wall[1], &wall, r).low * right * gain;
    }
}

void mixer_block(ClMixer *m, float effects, float music, float ambient) {
    DspBus out;
    memset(&out, 0, sizeof(out));
    glide(&m->volume[0], effects, .05f);
    glide(&m->volume[1], music, .05f);
    glide(&m->volume[2], m->scene.loop ? 0 : ambient * 2, .05f);
    add_music(m, &m->scene.music, m->clock, m->volume[1], &out);
    street_render(&m->street, &m->scene, m->age, m->volume[0], m->volume[2], &out);
    m->age += DSP_BLOCK / DSP_RATE;
    m->clock += DSP_BLOCK / (double)DSP_RATE;
    memcpy(m->left, out.left, sizeof(m->left));
    memcpy(m->right, out.right, sizeof(m->right));
    m->played = 0;
}
