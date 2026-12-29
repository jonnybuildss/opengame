#include "instruments.h"

float note_hz(float note) {
    return 440 * exp2f((note - 69) / 12);
}

/* Fill a string with noise. Its loop then keeps only the pitch of its length. */
static void pluck(Voice *v) {
    float period = DSP_RATE / v->hz;
    period = OG_CLAMP(period, 8.0f, (float)STRING_LONGEST - 4);
    v->line_length = (int)(period - .6f);
    float rest = period - .5f - (float)v->line_length; /* the damping takes half a frame */
    v->line_tune = (1 - rest) / (1 + rest);
    v->line_loss = powf(10, -3 * period / (DSP_RATE * OG_MAX(v->sound->decay, .05f)));
    v->line_at = 0;
    v->line_damp = v->line_in = v->line_out = 0;
    float smooth = 0, sum = 0;
    float bright = OG_CLAMP(v->sound->color * (.6f + .4f * v->volume), .02f, 1.0f);
    for (int i = 0; i < v->line_length; i++) {
        smooth += bright * (dsp_noise(&v->random) - smooth);
        v->line[i] = smooth;
        sum += smooth;
    }
    /* Plucking a string near its end removes some overtones. */
    int pick = v->line_length / 5;
    float mean = sum / (float)v->line_length, power = 0;
    for (int i = v->line_length - 1; i >= 0; i--) {
        v->line[i] = v->line[i] - mean - (i >= pick ? .7f * (v->line[i - pick] - mean) : 0);
        power += v->line[i] * v->line[i];
    }
    float gain = .35f / sqrtf(power / (float)v->line_length + 1e-9f);
    for (int i = 0; i < v->line_length; i++) v->line[i] *= gain;
}

void band_note(Band *b, const Instrument *sound, int part, float note, float volume, int delay, int length) {
    if (!sound || length <= 0 || volume <= 0) return;
    Voice *v = NULL;
    float hz = note_hz(note);
    /* Plucking a string again ends what it played before. */
    for (int i = 0; i < VOICES && sound->wave == WAVE_STRING; i++) {
        Voice *o = &b->voices[i];
        if (o->sound == sound && o->part == (part & 7) && fabsf(o->hz - hz) < hz * .01f) o->stopped = true;
    }
    for (int i = 0; i < VOICES && !v; i++) if (!b->voices[i].sound) v = &b->voices[i];
    if (!v) {
        /* Replace the quietest voice, preferably one that is fading already. */
        float least = 1e9f;
        for (int i = 0; i < VOICES; i++) {
            Voice *o = &b->voices[i];
            float score = o->started ? o->level * o->volume * o->sound->level + (o->released ? 0 : 1) : 2;
            if (score < least) { least = score; v = o; }
        }
    }
    b->random = b->random * 1664525u + 1013904223u;
    size_t keep = offsetof(Voice, line);
    memset(v, 0, keep);
    v->sound = sound;
    v->part = part & 7;
    v->delay = OG_MAX(delay, 0);
    v->length = length;
    v->hz = hz;
    v->from = sound->glide > 0 && b->last_hz[v->part] > 0 ? b->last_hz[v->part] : v->hz;
    b->last_hz[v->part] = v->hz;
    v->slide = 1;
    v->volume = volume;
    v->open = 1;
    v->random = b->random;
    for (int k = 0; k < 3; k++) v->phase[k] = (float)((b->random >> (8 * k)) & 255) / 256.0f;
    if (sound->wave != WAVE_SAW && sound->wave != WAVE_PULSE) v->phase[0] = 0;
    if (sound->wave == WAVE_STRING) pluck(v);
}

void band_drum(Band *b, const Drum *sound, int piece, float volume) {
    if (!sound || piece < 0 || piece >= DRUM_COUNT || volume <= 0) return;
    const DrumVoice *before = &b->drums[piece][b->drum[piece]];
    float metal[6];
    memcpy(metal, before->metal, sizeof(metal));
    b->drums[piece][b->drum[piece]].stopped = true;
    b->drum[piece] ^= 1;
    DrumVoice *v = &b->drums[piece][b->drum[piece]];
    b->random = b->random * 1664525u + 1013904223u;
    memset(v, 0, sizeof(*v));
    memcpy(v->metal, metal, sizeof(metal));
    v->sound = sound;
    v->volume = volume;
    v->tone = v->noise = 1;
    v->random = b->random;
    /* A closed hi-hat stops an open one. */
    if (piece == DRUM_HAT) b->drums[DRUM_OPEN][0].stopped = b->drums[DRUM_OPEN][1].stopped = true;
}

void band_silence(Band *b) {
    for (int i = 0; i < VOICES; i++) b->voices[i].sound = NULL;
    for (int i = 0; i < DRUM_COUNT; i++) b->drums[i][0].sound = b->drums[i][1].sound = NULL;
    memset(b->last_hz, 0, sizeof(b->last_hz));
}

/* The corner of a saw is rounded within one frame. Without this, high notes
 * would contain tones that do not belong to them. */
static void add_saw(float *out, float *phase, float step, float gain) {
    float p = *phase;
    for (int i = 0; i < DSP_BLOCK; i++) {
        float y = 2 * p - 1;
        if (p < step) { float t = p / step; y -= t + t - t * t - 1; }
        else if (p > 1 - step) { float t = (p - 1) / step; y -= t * t + t + t + 1; }
        out[i] += y * gain;
        p += step;
        if (p >= 1) p -= 1;
    }
    *phase = p;
}

static float corner(float p, float step) {
    if (p < step) { float t = p / step; return t + t - t * t - 1; }
    if (p > 1 - step) { float t = (p - 1) / step; return t * t + t + t + 1; }
    return 0;
}

static void add_pulse(float *out, float *phase, float step, float width, float gain) {
    float p = *phase;
    width = OG_CLAMP(width, .05f, .95f);
    for (int i = 0; i < DSP_BLOCK; i++) {
        float q = p - width;
        if (q < 0) q += 1;
        float y = (p < width ? 1.0f : -1.0f) + corner(p, step) - corner(q, step);
        out[i] += (y - (2 * width - 1)) * gain;
        p += step;
        if (p >= 1) p -= 1;
    }
    *phase = p;
}

static void render_wave(Voice *v, float *out, float step) {
    const Instrument *s = v->sound;
    float p = v->phase[0];
    switch (s->wave) {
    case WAVE_SINE:
        for (int i = 0; i < DSP_BLOCK; i++) {
            out[i] = dsp_sin(p);
            p += step;
            if (p >= 1) p -= 1;
        }
        break;
    case WAVE_TRIANGLE:
        for (int i = 0; i < DSP_BLOCK; i++) {
            out[i] = 4 * fabsf(p - .5f) - 1;
            p += step;
            if (p >= 1) p -= 1;
        }
        break;
    case WAVE_BELL: {
        float depth = s->color * (.35f + .65f * v->open) * (.5f + .5f * v->volume);
        float hard = s->breath * v->open * v->open * v->open;
        float bend_step = OG_MIN(step * s->ratio, .45f);
        float tick_step = OG_MIN(step * 14, .45f), tick = v->phase[1];
        for (int i = 0; i < DSP_BLOCK; i++) {
            out[i] = dsp_sin(dsp_wrap(p + depth * dsp_sin(v->bend))) + hard * dsp_sin(tick);
            p += step;
            if (p >= 1) p -= 1;
            v->bend += bend_step;
            if (v->bend >= 1) v->bend -= 1;
            tick += tick_step;
            if (tick >= 1) tick -= 1;
        }
        v->phase[1] = tick;
        break;
    }
    case WAVE_ORGAN:
        for (int i = 0; i < DSP_BLOCK; i++) {
            out[i] = .55f * dsp_sin(p) + .4f * dsp_sin(dsp_wrap(2 * p)) + .25f * dsp_sin(dsp_wrap(3 * p)) +
                     .14f * dsp_sin(dsp_wrap(4 * p)) + .08f * dsp_sin(dsp_wrap(6 * p));
            p += step;
            if (p >= 1) p -= 1;
        }
        break;
    case WAVE_STRING: {
        float loss = v->released ? v->line_loss * .985f : v->line_loss;
        for (int i = 0; i < DSP_BLOCK; i++) {
            float x = v->line[v->line_at];
            out[i] = x;
            float mean = loss * .5f * (x + v->line_damp);
            v->line_damp = x;
            float tuned = v->line_tune * (mean - v->line_out) + v->line_in;
            v->line_in = mean;
            v->line_out = tuned;
            v->line[v->line_at] = tuned + 1e-18f;
            if (++v->line_at >= v->line_length) v->line_at = 0;
        }
        break;
    }
    default: { /* saw and pulse */
        memset(out, 0, sizeof(float) * DSP_BLOCK);
        int copies = OG_CLAMP(s->copies, 1, 3);
        float gain = copies == 1 ? .8f : copies == 2 ? .5f : .38f;
        for (int k = 0; k < copies; k++) {
            float cents = copies == 1 ? 0 : s->detune * ((float)k - (float)(copies - 1) * .5f);
            float st = OG_MIN(step * exp2f(cents / 1200), .45f);
            if (s->wave == WAVE_SAW) add_saw(out, &v->phase[k], st, gain);
            else add_pulse(out, &v->phase[k], st, s->color, gain);
        }
        return;
    }
    }
    v->phase[0] = p;
}

static void render_voice(Voice *v, DspBus *bus, float mix, float bend) {
    const Instrument *s = v->sound;
    if (!v->started) {
        if (v->delay >= DSP_BLOCK) { v->delay -= DSP_BLOCK; return; }
        v->started = true;
    }
    const float seconds = DSP_BLOCK / DSP_RATE;

    /* Volume at the end of this block. */
    float level = v->level;
    if (v->length <= 0) v->released = true;
    v->length -= DSP_BLOCK;
    if (v->stopped) level = 0;
    else if (v->released) level *= dsp_fade(s->release * .4f);
    else if (v->time < s->attack) level = OG_MIN(1.0f, level + seconds / s->attack);
    else if (s->wave == WAVE_STRING) level = 1; /* strings fade by themselves */
    else level = s->sustain + (OG_MAX(level, v->time < s->attack + seconds ? 1.0f : level) - s->sustain) * dsp_fade(s->decay * .5f);
    v->time += seconds;
    v->open *= dsp_fade(s->sweep_time * .5f);

    float hz = v->hz;
    if (s->glide > 0) {
        v->slide *= dsp_fade(s->glide * .4f);
        hz *= powf(v->from / v->hz, v->slide);
    }
    if (s->vibrato > 0) {
        float fade = OG_CLAMP(v->time * 2.5f - .4f, 0.0f, 1.0f);
        hz *= exp2f(s->vibrato * fade * dsp_sin(dsp_wrap(v->time * 5.3f)) / 1200);
    }
    float step = OG_MIN(hz * bend / DSP_RATE, .45f);

    float out[DSP_BLOCK];
    render_wave(v, out, step);
    if (s->sub > 0) {
        for (int i = 0; i < DSP_BLOCK; i++) {
            out[i] += s->sub * dsp_sin(v->low);
            v->low += step * .5f;
            if (v->low >= 1) v->low -= 1;
        }
    }
    if (s->breath > 0 && s->wave != WAVE_BELL)
        for (int i = 0; i < DSP_BLOCK; i++) out[i] += s->breath * dsp_noise(&v->random);
    if (s->cutoff > 0) {
        float cutoff = s->cutoff * sqrtf(v->hz / 261.6f) * exp2f(s->sweep * v->open * (.5f + .5f * v->volume));
        DspTuning t = dsp_tune(cutoff, s->resonance);
        for (int i = 0; i < DSP_BLOCK; i++) out[i] = dsp_filter(&v->filter, &t, out[i]).low;
    }

    float gain = s->level * v->volume;
    float left = gain * sqrtf(.5f * (1 - s->pan)) * 1.41421356f, right = gain * sqrtf(.5f * (1 + s->pan)) * 1.41421356f;
    float at = v->gain, change = (level * mix - v->gain) / DSP_BLOCK;
    for (int i = 0; i < DSP_BLOCK; i++) {
        at += change;
        float x = out[i] * at;
        bus->left[i] += x * left;
        bus->right[i] += x * right;
        bus->chorus[i] += x * gain * s->chorus;
        bus->echo[i] += x * gain * s->echo;
        bus->reverb[i] += x * gain * s->reverb;
    }
    v->level = level;
    v->gain = level * mix;
    if ((v->time > s->attack || v->stopped) && level < .0006f) v->sound = NULL;
    if (s->wave == WAVE_STRING && v->time > s->decay * 1.5f) v->sound = NULL;
}

static void render_drum(DrumVoice *v, DspBus *bus, float mix) {
    static const float ring[6] = {317.4f, 465.9f, 571.4f, 808.1f, 835.0f, 1236.8f};
    const Drum *s = v->sound;
    const float seconds = DSP_BLOCK / DSP_RATE;
    float tone = s->tone > 0 ? v->tone * dsp_fade(s->tone_time) : 0;
    float noise = v->noise * dsp_fade(s->noise_time);
    if (s->tone <= 0) v->tone = 0;
    float step = (s->low + (s->high - s->low) * expf(-v->time / OG_MAX(s->fall, .001f))) / DSP_RATE;
    DspTuning bottom = dsp_tune(OG_MAX(s->bottom, 20.0f), .7f), top = dsp_tune(s->top > 0 ? s->top : 18000, .7f);
    /* The bursts of a clap are 10 ms apart. */
    float gate = 1;
    if (s->bursts > 0 && v->time < (float)s->bursts * .010f) {
        float t = v->time * 100;
        gate = 1 - (t - (float)(int)t) * .85f;
        noise = v->noise;
    }
    if (v->stopped) tone = noise = 0;
    float left = mix * v->volume * (1 - s->pan * .7f), right = mix * v->volume * (1 + s->pan * .7f);
    float send = mix * v->volume * s->reverb;
    for (int i = 0; i < DSP_BLOCK; i++) {
        float t = (float)i / DSP_BLOCK;
        float x = 0;
        if (s->tone > 0) {
            x = s->tone * (v->tone + (tone - v->tone) * t) * dsp_sin(v->phase);
            v->phase += step;
            if (v->phase >= 1) v->phase -= 1;
        }
        float n = s->noise * dsp_noise(&v->random);
        if (s->metal > 0) {
            float m = 0;
            for (int k = 0; k < 6; k++) {
                v->metal[k] += ring[k] * 1.7f / DSP_RATE;
                if (v->metal[k] >= 1) v->metal[k] -= 1;
                m += v->metal[k] < .5f ? 1.0f : -1.0f;
            }
            n += s->metal * m * .25f;
        }
        n = dsp_filter(&v->bottom, &bottom, n).high;
        n = dsp_filter(&v->top, &top, n).low;
        x += n * gate * (v->noise + (noise - v->noise) * t);
        bus->left[i] += x * left;
        bus->right[i] += x * right;
        bus->reverb[i] += x * send;
    }
    v->tone = tone;
    v->noise = noise;
    v->time += seconds;
    if (v->tone < .0006f && v->noise < .0006f) v->sound = NULL;
}

void band_render(Band *b, DspBus *bus, const float mix[8], float bend) {
    for (int i = 0; i < VOICES; i++)
        if (b->voices[i].sound) render_voice(&b->voices[i], bus, mix[b->voices[i].part], bend);
    for (int i = 0; i < DRUM_COUNT; i++)
        for (int k = 0; k < 2; k++)
            if (b->drums[i][k].sound) render_drum(&b->drums[i][k], bus, mix[0]);
}
