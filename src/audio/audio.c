#include "mixer.h"

#define CHUNK 960 /* frames mixed at once: 20 ms */

void cl_audio_init(ClAudio *a, ClSound *sounds) {
    memset(a, 0, sizeof(*a));
    a->sounds = sounds;
    a->master = .7f;
    a->effects = a->music = 1;
    a->ambient = .5f;
    a->random = 0x9e3779b9u;
}

void cl_audio_lock(ClAudio *a) { if (a->mixer) og_mutex_lock(a->mixer->lock); }
void cl_audio_unlock(ClAudio *a) { if (a->mixer) og_mutex_unlock(a->mixer->lock); }

void cl_audio_volumes(ClAudio *a, float master, float effects, float music, float ambient) {
    cl_audio_lock(a);
    a->master = OG_CLAMP(master, 0.0f, 1.0f);
    a->effects = OG_CLAMP(effects, 0.0f, 1.0f);
    a->music = OG_CLAMP(music, 0.0f, 1.0f);
    a->ambient = OG_CLAMP(ambient, 0.0f, 1.0f);
    cl_audio_unlock(a);
}

void cl_audio_scene(ClAudio *a, const ClScene *scene) {
    if (!a->mixer) return;
    cl_audio_lock(a);
    a->mixer->next = *scene;
    a->mixer->changed = true;
    a->ambient_enabled = scene->loop;
    cl_audio_unlock(a);
}

void cl_audio_play(ClAudio *a, ClSoundId sound, float volume, float pan) {
    cl_audio_lock(a);
    if (!a->sounds || (int)sound < 0 || sound >= CL_SND_COUNT || !a->sounds[sound].samples) {
        cl_audio_unlock(a);
        return;
    }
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
    cl_audio_unlock(a);
}

static float sample(const ClSound *s, double cursor, bool loop) {
    uint32_t i = (uint32_t)cursor;
    if (i >= s->count) return 0;
    uint32_t j = i + 1;
    if (j >= s->count) j = loop ? 0 : i;
    float f = (float)(cursor - i);
    return ((float)s->samples[i] * (1 - f) + (float)s->samples[j] * f) / 32768.0f;
}

/* Sounds from the assets. */
static void add_voices(ClAudio *a, float *left, float *right, int frames) {
    if (!a->sounds) return;
    for (int v = 0; v < 16; v++) {
        if (!a->voices[v].active) continue;
        const ClSound *s = &a->sounds[a->voices[v].sound];
        double step = (double)s->sample_rate / 48000.0 * a->voices[v].pitch;
        for (int n = 0; n < frames; n++) {
            if (!s->samples || a->voices[v].cursor >= s->count) {
                a->voices[v].active = false;
                break;
            }
            float value = sample(s, a->voices[v].cursor, false) * a->effects;
            left[n] += value * a->voices[v].left;
            right[n] += value * a->voices[v].right;
            a->voices[v].cursor += step;
        }
    }
    const ClSound *amb = &a->sounds[CL_SND_AMBIENT];
    if (!a->ambient_enabled || !amb->samples || !amb->count) return;
    for (int n = 0; n < frames; n++) {
        if (a->ambient_cursor >= amb->count) a->ambient_cursor = 0;
        float value = sample(amb, a->ambient_cursor, true) * a->ambient;
        left[n] += value;
        right[n] += value;
        a->ambient_cursor += (double)amb->sample_rate / 48000.0;
    }
}

void cl_audio_mix(ClAudio *a, int16_t *out, int frames) {
    ClMixer *m = a->mixer;
    while (frames > 0) {
        float left[CHUNK] = {0}, right[CHUNK] = {0};
        int count = OG_MIN(frames, CHUNK);
        cl_audio_lock(a);
        add_voices(a, left, right, count);
        float master = a->master, effects = a->effects, music = a->music, ambient = a->ambient;
        if (m && m->changed) {
            if (m->next.clock != m->scene.clock) m->clock = m->next.clock;
            m->scene = m->next;
            m->age = 0;
            m->changed = false;
        }
        cl_audio_unlock(a);

        for (int n = 0; m && n < count; n++) {
            if (m->played >= DSP_BLOCK) mixer_block(m, effects, music, ambient);
            left[n] += m->left[m->played];
            right[n] += m->right[m->played++];
        }
        for (int n = 0; n < count; n++) {
            out[n * 2] = (int16_t)(dsp_soft(left[n] * master) * 32767);
            out[n * 2 + 1] = (int16_t)(dsp_soft(right[n] * master) * 32767);
        }
        a->mixed_frames += (uint64_t)count;
        out += count * 2;
        frames -= count;
    }
}

/* ---------- Playing in the background ---------- */

/* Seconds between attempts to find a device, and after which a device that takes no
 * sound counts as unplugged. Wireless headphones may need two seconds to start. */
static double device_retry = 2, device_patience = 5;

static void play(void *user) {
    ClAudio *a = (ClAudio *)user;
    int16_t samples[CHUNK * 2];
    double retry = 0, taken = 0;
    bool open = false;
    og_thread_urgent();
    while (!og_atomic_load(&a->mixer->stop)) {
        double now = og_time();
        if (open && now - taken > device_patience) {
            og_audio_close();
            open = false;
        }
        /* This does nothing while the device is open. If it was lost, or the player chose
         * another one, the platform has closed it, and the current one is opened at once. */
        if (now >= retry) {
            bool was_open = open;
            open = og_audio_open();
            if (!open) retry = now + device_retry;
            else if (!was_open) taken = now;
        }
        /* The device queues 80 ms. Stay a little below that, so that new sounds
         * are heard sooner. */
        while (og_audio_writable() >= CHUNK * 2) {
            cl_audio_mix(a, samples, CHUNK);
            og_audio_write(samples, CHUNK);
            taken = now;
        }
        og_sleep_ms(open ? 5 : 30);
    }
    if (og_audio_writable() >= CHUNK) {
        /* Fade out instead of stopping in the middle of a sound. */
        cl_audio_mix(a, samples, CHUNK);
        for (int i = 0; i < CHUNK * 2; i++) samples[i] = (int16_t)(samples[i] * (CHUNK - i / 2) / CHUNK);
        og_audio_write(samples, CHUNK);
        og_sleep_ms(80);
    }
    og_audio_close();
}

bool cl_audio_prepare(ClAudio *a) {
    if (a->mixer) return true;
    ClMixer *m = (ClMixer *)og_alloc(sizeof(*m));
    if (!m) return false;
    mixer_init(m);
    m->lock = og_mutex_create();
    if (!m->lock) {
        og_free(m);
        return false;
    }
    a->mixer = m;
    return true;
}

bool cl_audio_start(ClAudio *a) {
    if (!cl_audio_prepare(a)) return false;
    if (!a->mixer->thread) a->mixer->thread = og_thread_start(play, a);
    if (!a->mixer->thread) cl_audio_stop(a);
    return a->mixer != NULL;
}

void cl_audio_stop(ClAudio *a) {
    ClMixer *m = a->mixer;
    if (!m) return;
    og_atomic_store(&m->stop, 1);
    if (m->thread) og_thread_join(m->thread);
    a->mixer = NULL;
    og_mutex_destroy(m->lock);
    og_free(m);
}
