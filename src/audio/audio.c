#include "og/client.h"

void cl_audio_init(ClAudio *a, ClSound *sounds) {
    memset(a, 0, sizeof(*a));
    a->sounds = sounds;
    a->master = .7f;
    a->ambient = .5f;
    a->random = 0x9e3779b9u;
}

void cl_audio_play(ClAudio *a, ClSoundId sound, float volume, float pan) {
    if (!a->sounds || sound < 0 || sound >= CL_SND_COUNT || !a->sounds[sound].samples) return;
    int slot = -1;
    for (int i = 0; i < 16; i++) if (!a->voices[i].active) { slot = i; break; }
    if (slot < 0) {
        /* Replace the voice closest to completion. */
        double best = -1;
        for (int i = 0; i < 16; i++) {
            const ClSound *s = &a->sounds[a->voices[i].sound];
            double progress = s->count ? a->voices[i].cursor / s->count : 1;
            if (progress > best) { best = progress; slot = i; }
        }
    }
    a->random = a->random * 1664525u + 1013904223u;
    volume = OG_CLAMP(volume, 0, 1);
    pan = OG_CLAMP(pan, -1, 1);
    a->voices[slot].active = true;
    a->voices[slot].sound = (uint8_t)sound;
    a->voices[slot].cursor = 0;
    a->voices[slot].left = volume * sqrtf((1 - pan) * .5f) * 1.41421356f;
    a->voices[slot].right = volume * sqrtf((1 + pan) * .5f) * 1.41421356f;
    a->voices[slot].pitch = .94f + (float)((a->random >> 16) % 120) / 1000.0f;
}

static float sample(const ClSound *s, double cursor, bool loop) {
    uint32_t i = (uint32_t)cursor;
    if (i >= s->count) return 0;
    uint32_t j = i + 1;
    if (j >= s->count) j = loop ? 0 : i;
    float f = (float)(cursor - i);
    return ((float)s->samples[i] * (1 - f) + (float)s->samples[j] * f) / 32768.0f;
}

void cl_audio_mix(ClAudio *a, int16_t *out, int frames) {
    if (frames <= 0) return;
    for (int n = 0; n < frames; n++) {
        float left = 0, right = 0;
        if (a->sounds) {
            for (int v = 0; v < 16; v++) {
                if (!a->voices[v].active) continue;
                const ClSound *s = &a->sounds[a->voices[v].sound];
                if (!s->samples || a->voices[v].cursor >= s->count) {
                    a->voices[v].active = false;
                    continue;
                }
                float value = sample(s, a->voices[v].cursor, false);
                left += value * a->voices[v].left;
                right += value * a->voices[v].right;
                a->voices[v].cursor += (double)s->sample_rate / 48000.0 * a->voices[v].pitch;
            }
            const ClSound *amb = &a->sounds[CL_SND_AMBIENT];
            if (a->ambient_enabled && amb->samples && amb->count) {
                if (a->ambient_cursor >= amb->count) a->ambient_cursor = 0;
                float value = sample(amb, a->ambient_cursor, true) * a->ambient;
                left += value; right += value;
                a->ambient_cursor += (double)amb->sample_rate / 48000.0;
            }
        }
        left *= a->master; right *= a->master;
        left = OG_CLAMP(left, -1, 1); right = OG_CLAMP(right, -1, 1);
        out[n * 2] = (int16_t)(left * 32767);
        out[n * 2 + 1] = (int16_t)(right * 32767);
    }
    a->mixed_frames += (uint64_t)frames;
}

void cl_audio_pump(ClAudio *a) {
    int available = og_audio_writable();
    if (available > 4800) available = 4800;
    int16_t buffer[512 * 2];
    while (available > 0) {
        int n = OG_MIN(available, 512);
        cl_audio_mix(a, buffer, n);
        og_audio_write(buffer, n);
        available -= n;
    }
}
