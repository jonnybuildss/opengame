#include "street.h"

#define BLOCK_SECONDS (DSP_BLOCK / DSP_RATE)
#define IDLE 820.0f          /* turns per minute */
#define FASTEST 6000.0f
#define SOUND_SPEED 343.0f   /* metres per second */

static float between(Street *s, float low, float high) {
    return low + (high - low) * (dsp_noise(&s->random) * .5f + .5f);
}

/* Move a value toward a target over about the given number of seconds. */
static void glide(float *value, float target, float seconds) {
    *value = target + (*value - target) * dsp_fade(seconds);
}

static float drift(Street *s, Drift *d, float seconds) {
    d->wait -= BLOCK_SECONDS;
    if (d->wait <= 0) {
        d->wait = between(s, .5f, 1.5f) * seconds;
        d->target = between(s, 0, 1);
    }
    glide(&d->value, d->target, seconds * .4f);
    return d->value;
}

void street_init(Street *s) {
    memset(s, 0, sizeof(*s));
    s->random = 0x5bd1e995u;
    for (int i = 0; i < CALL_KINDS; i++) s->wait[i] = between(s, 4, 20);
    s->gust.value = s->traffic.value = s->chatter.value = .5f;
}

/* ---------- The player's car ---------- */

static void change_gear(Engine *e, float speed, float gas, float *wheels) {
    static const float top[5] = {9, 15, 22, 30, 44}; /* m/s at the highest engine speed */
    *wheels = speed / top[e->gear] * FASTEST;
    if (e->shift > 0) { e->shift -= BLOCK_SECONDS; return; }
    int gear = e->gear;
    if (gear < 4 && *wheels > (gas > .1f ? 5300 : 3300)) gear++;
    else if (gear > 0 && *wheels < 1900) gear--;
    if (gear == e->gear) return;
    e->gear = gear;
    e->shift = .2f;
    *wheels = speed / top[gear] * FASTEST;
}

/* Four cylinders that fire one after another into an exhaust pipe. */
static void add_engine(Street *s, const ClScene *scene, DspBus *out, float volume) {
    static const float uneven[4] = {1, .86f, .95f, .78f};
    Engine *e = &s->engine;
    if (scene->driving != e->on) {
        e->on = scene->driving;
        if (e->on) { e->starter = .55f; e->gear = 0; e->shift = 0; }
    }
    if (!e->on && e->running < .001f) { e->rpm = 0; return; }

    float speed = fabsf(scene->speed), gas = OG_CLAMP(scene->throttle, 0.0f, 1.0f), wheels;
    change_gear(e, speed, gas, &wheels);
    float target = OG_MAX(IDLE * (1 + .03f * (s->gust.value - .5f)), wheels);
    /* The clutch slips while the car starts to move. */
    if (e->gear == 0 && speed < 6) target = OG_MAX(target, IDLE + gas * 1700);
    if (e->starter > 0) {
        e->starter -= BLOCK_SECONDS;
        target = 230;
        gas = 0;
        if (e->starter <= 0) e->flare = 1100;
    }
    e->flare *= dsp_fade(.35f);
    if (!e->on) target = gas = 0;
    glide(&e->rpm, target + (e->starter > 0 ? 0 : e->flare), e->shift > 0 ? .09f : .06f);
    glide(&e->load, e->shift > 0 ? 0 : gas, .07f);
    float before = e->running;
    glide(&e->running, e->on ? (e->starter > 0 ? .25f : 1) : 0, e->on ? .08f : .16f);

    const float fast = OG_CLAMP(e->rpm / FASTEST, 0.0f, 1.1f);
    const float step = OG_MAX(e->rpm, 1.0f) / 30 / DSP_RATE; /* two of the four fire in each turn */
    const float sharp = 1.5f + 1.2f * e->load + .6f * fast;
    const float rough = .25f + .35f * e->load;
    const float gain = volume * (.4f + .6f * e->load) * (.42f + .58f * fast) * .44f;
    DspTuning tone = dsp_tune(260 + 900 * e->load + 1500 * fast * sqrtf(fast), .9f);
    DspTuning rumble = dsp_tune(38, .7f);
    float whirr = e->whirr_gain;
    glide(&e->whirr_gain, e->starter > 0 ? .11f : 0, .03f);
    for (int i = 0; i < DSP_BLOCK; i++) {
        e->phase += step;
        if (e->phase >= 1) {
            e->phase -= 1;
            e->cylinder = (e->cylinder + 1) & 3;
            e->strength = uneven[e->cylinder] * (1 + .1f * dsp_noise(&s->random));
        }
        float u = e->phase * sharp, bang = 0;
        if (u < 1) bang = e->strength * (1 - u) * (1 - u) * OG_MIN(1.0f, e->phase * 20);
        float x = bang * (1 + rough * dsp_noise(&s->random)) - .3f / sharp;
        float back = e->pipe[(e->at - 331) & 1023];
        e->damp += .4f * (back - e->damp);
        x -= .5f * e->damp;
        e->pipe[e->at++ & 1023] = x;
        x = dsp_filter(&e->rumble, &rumble, x).high;
        x = dsp_filter(&e->tone, &tone, x).low;
        float t = (float)i / DSP_BLOCK;
        x *= gain * (before + (e->running - before) * t);
        if (e->whirr_gain > .0005f) {
            e->whirr += 97 / DSP_RATE;
            if (e->whirr >= 1) e->whirr -= 1;
            x += (e->whirr - .5f) * volume * (whirr + (e->whirr_gain - whirr) * t) * (1 + .8f * dsp_sin(dsp_wrap(e->starter * 9)));
        }
        out->left[i] += x;
        out->right[i] += x;
    }
}

/* Two reeds that are a third apart. */
static void add_horn(Horn *h, bool on, float hz, float left, float right, float reverb, DspBus *out) {
    if (!on && h->level < .001f) return;
    float before = h->level;
    glide(&h->level, on ? 1.0f : 0.0f, on ? .012f : .035f);
    DspTuning t = dsp_tune(OG_MIN(hz * 7, 4000.0f), .9f);
    float step[2] = {hz / DSP_RATE, hz * 1.26f / DSP_RATE};
    for (int i = 0; i < DSP_BLOCK; i++) {
        float x = 0;
        for (int k = 0; k < 2; k++) {
            h->phase[k] += step[k];
            if (h->phase[k] >= 1) h->phase[k] -= 1;
            x += dsp_soft(3 * dsp_sin(h->phase[k]) + dsp_sin(dsp_wrap(2 * h->phase[k])));
        }
        x = dsp_filter(&h->filter, &t, x * .5f).low * (before + (h->level - before) * (float)i / DSP_BLOCK);
        out->left[i] += x * left;
        out->right[i] += x * right;
        out->reverb[i] += x * reverb;
    }
}

static void add_wheels(Street *s, const ClScene *scene, const float *noise, DspBus *out, float volume) {
    float speed = scene->driving ? OG_MIN(fabsf(scene->speed) / 32, 1.2f) : 0;
    float road = s->road_gain, wind = s->wind_gain, skid = s->skid;
    glide(&s->road_gain, .24f * speed, .08f);
    glide(&s->wind_gain, .2f * speed * speed, .08f);
    glide(&s->skid, scene->driving ? OG_CLAMP(scene->skid, 0.0f, 1.0f) : 0, .06f);
    if (s->road_gain < .0005f && s->skid < .0005f) return;
    DspTuning low = dsp_tune(170 + 380 * speed, .7f), rush = dsp_tune(420 + 700 * speed, .6f);
    s->squeal_phase = dsp_wrap(s->squeal_phase + BLOCK_SECONDS * 7);
    float waver = 1 + .05f * dsp_sin(s->squeal_phase) + .04f * (noise[0] + noise[DSP_BLOCK / 2]);
    DspTuning squeal[2] = {dsp_tune(980 * waver, 9), dsp_tune(1530 * waver, 7)};
    for (int i = 0; i < DSP_BLOCK; i++) {
        float t = (float)i / DSP_BLOCK;
        float x = dsp_filter(&s->road, &low, noise[i]).low * (road + (s->road_gain - road) * t);
        x += dsp_filter(&s->rush, &rush, noise[i]).band * (wind + (s->wind_gain - wind) * t) * .7f;
        float q = dsp_filter(&s->squeal[0], &squeal[0], noise[i]).band + .6f * dsp_filter(&s->squeal[1], &squeal[1], noise[i]).band;
        x += dsp_soft(q * .5f) * (skid + (s->skid - skid) * t) * .24f;
        out->left[i] += x * volume;
        out->right[i] += x * volume;
        out->reverb[i] += q * skid * .02f * volume;
    }
}

/* ---------- Other cars ---------- */

static PassingCar *find_car(Street *s, uint32_t id) {
    PassingCar *unused = NULL;
    for (int i = 0; i < CL_SOUND_CARS; i++) {
        if (s->cars[i].used && s->cars[i].id == id) return &s->cars[i];
        if (!s->cars[i].used && !unused) unused = &s->cars[i];
    }
    if (unused) {
        memset(unused, 0, sizeof(*unused));
        unused->used = true;
        unused->id = id;
    }
    return unused;
}

static void add_car(PassingCar *p, const ClScene *scene, const ClSoundCar *car, float age,
                    const float *noise, DspBus *out, float volume) {
    float gain = 0, pan = 0, pitch = 1, cutoff = 300, speed = 0, room = 0;
    if (car) {
        double x = car->position.x + car->velocity.x * age - scene->position.x - scene->velocity.x * age;
        double z = car->position.z + car->velocity.z * age - scene->position.z - scene->velocity.z * age;
        float distance = OG_MAX((float)hypot(x, z), .5f);
        float ahead = (float)(sin(scene->yaw) * x + cos(scene->yaw) * z) / distance;
        float side = (float)(-cos(scene->yaw) * x + sin(scene->yaw) * z) / distance;
        float closing = -(float)((x * (car->velocity.x - scene->velocity.x) +
                                  z * (car->velocity.z - scene->velocity.z)) / distance);
        speed = (float)hypot(car->velocity.x, car->velocity.z);
        /* Sounds that come closer are higher, and lower once they have passed. */
        pitch = SOUND_SPEED / (SOUND_SPEED - OG_CLAMP(closing, -60.0f, 60.0f));
        gain = 1 / (1 + distance * distance / 40);
        room = OG_MIN(.25f, distance * .004f);
        if (distance > 90) gain = 0;
        pan = side * distance / (distance + 2.5f);
        cutoff = (260 + 95 * speed) * pitch * (ahead < 0 ? .8f : 1) / (1 + distance / 90);
    }
    float left = p->left, right = p->right;
    float loud = volume * gain;
    if (p->pitch <= 0) { p->pitch = pitch; p->cutoff = cutoff; p->speed = speed; }
    glide(&p->left, loud * sqrtf(.5f * (1 - pan)) * 1.414f, .04f);
    glide(&p->right, loud * sqrtf(.5f * (1 + pan)) * 1.414f, .04f);
    glide(&p->pitch, pitch, .04f);
    glide(&p->cutoff, cutoff, .04f);
    glide(&p->speed, speed, .1f);
    if (!car && p->left + p->right < .0002f && p->horn.level < .001f) { p->used = false; return; }

    add_horn(&p->horn, car && car->horn, (330 + (float)(p->id * 2654435761u >> 26)) * p->pitch,
             p->left * .9f, p->right * .9f, (p->left + p->right) * (.1f + room), out);
    if (p->left + p->right + left + right < .002f) return;
    DspTuning t = dsp_tune(p->cutoff, .7f);
    float step = (27 + 3.4f * p->speed) * p->pitch / DSP_RATE;       /* engine */
    float hiss = .06f + .055f * p->speed, hum = .12f + .004f * p->speed;  /* tyres */
    const int from = (int)(p->id & 3) * 16;
    for (int i = 0; i < DSP_BLOCK; i++) {
        p->phase += step;
        if (p->phase >= 1) p->phase -= 1;
        float saw = 1 - 2 * p->phase;
        float x = dsp_filter(&p->filter, &t, noise[(i + from) & (DSP_BLOCK - 1)] * hiss + saw * saw * saw * hum).low;
        float at = (float)i / DSP_BLOCK;
        out->left[i] += x * (left + (p->left - left) * at);
        out->right[i] += x * (right + (p->right - right) * at);
    }
}

static void add_traffic(Street *s, const ClScene *scene, float age, const float *noise, DspBus *out, float volume) {
    for (int i = 0; i < CL_SOUND_CARS; i++) s->cars[i].seen = false;
    age = OG_CLAMP(age, 0.0f, .25f);
    for (int i = 0; i < OG_MIN(scene->car_count, CL_SOUND_CARS); i++) {
        PassingCar *p = find_car(s, scene->cars[i].id);
        if (!p || p->seen) continue;
        p->seen = true;
        add_car(p, scene, &scene->cars[i], age, noise, out, volume);
    }
    for (int i = 0; i < CL_SOUND_CARS; i++)
        if (s->cars[i].used && !s->cars[i].seen) add_car(&s->cars[i], scene, NULL, age, noise, out, volume);
}

/* ---------- Things that happen in the distance ---------- */

static void begin(Street *s, int kind, float volume) {
    Call *c = NULL;
    for (int i = 0; i < (int)OG_ARRAY_LEN(s->calls) && !c; i++) if (!s->calls[i].active) c = &s->calls[i];
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->active = true;
    c->kind = kind;
    c->pan = between(s, -.9f, .9f);
    c->volume = volume * between(s, .5f, 1);
    switch (kind) {
    case CALL_BIRD:
        c->count = (int)between(s, 3, 9);
        c->hz = between(s, 2400, 4700);
        c->bend = between(s, -.35f, .35f);
        c->length = between(s, .05f, .13f);
        c->pause = between(s, .03f, .12f);
        break;
    case CALL_DOG:
        c->count = (int)between(s, 2, 5);
        c->hz = between(s, 260, 420);
        c->length = .13f;
        c->pause = between(s, .18f, .5f);
        break;
    case CALL_HORN:
        c->count = (int)between(s, 1, 3.5f);
        c->hz = between(s, 330, 440);
        c->length = between(s, .15f, .7f);
        c->pause = .12f;
        break;
    case CALL_SIREN:
        c->count = 1;
        c->hz = 900;
        c->bend = between(s, -.6f, .6f); /* moves across */
        c->length = between(s, 11, 18);
        break;
    default:
        c->count = 1;
        c->hz = between(s, 70, 140);
        c->length = between(s, 3, 6);
        break;
    }
}

static void add_call(Street *s, Call *c, DspBus *out) {
    float u = c->time / c->length, hz = c->hz, volume, reverb = .5f, cutoff = 5000, resonance = .7f;
    if (u >= 1) {
        if (c->time < c->length + c->pause) { c->time += BLOCK_SECONDS; return; }
        if (--c->count <= 0) { c->active = false; return; }
        c->time = u = 0;
        if (c->kind == CALL_BIRD) c->hz *= between(s, .92f, 1.09f);
    }
    float next = OG_MIN((c->time + BLOCK_SECONDS) / c->length, 1.0f);
    float swell[2] = {4 * u * (1 - u), 4 * next * (1 - next)};
    float pan = c->pan;
    switch (c->kind) {
    case CALL_BIRD: hz *= 1 + c->bend * u; cutoff = 9000; break;
    case CALL_DOG: hz *= 1.25f - .5f * u; cutoff = 850; resonance = 2.2f; break;
    case CALL_HORN: cutoff = 900; swell[0] = OG_MIN(1.0f, swell[0] * 4); swell[1] = OG_MIN(1.0f, swell[1] * 4); break;
    case CALL_SIREN:
        hz += 330 * dsp_sin(dsp_wrap(c->time * .28f));
        cutoff = 1300; reverb = 1.2f;
        pan = OG_CLAMP(c->pan + c->bend * (u - .5f), -1.0f, 1.0f);
        break;
    default: cutoff = c->hz * (1.6f - u); swell[0] *= 1 - u; swell[1] *= 1 - next; reverb = 1; break;
    }
    c->time += BLOCK_SECONDS;
    volume = c->volume;
    DspTuning t = dsp_tune(cutoff, resonance);
    float left = volume * sqrtf(.5f * (1 - pan)), right = volume * sqrtf(.5f * (1 + pan));
    for (int i = 0; i < DSP_BLOCK; i++) {
        float x;
        c->phase[0] += hz / DSP_RATE;
        if (c->phase[0] >= 1) c->phase[0] -= 1;
        c->phase[1] += hz * 1.26f / DSP_RATE;
        if (c->phase[1] >= 1) c->phase[1] -= 1;
        switch (c->kind) {
        case CALL_BIRD: x = dsp_sin(c->phase[0]); break;
        case CALL_DOG: x = (1 - 2 * c->phase[0]) + .7f * dsp_noise(&s->random); break;
        case CALL_THUNDER: x = 5 * dsp_noise(&s->random); break;
        case CALL_HORN: x = dsp_soft(3 * dsp_sin(c->phase[0])) + dsp_soft(3 * dsp_sin(c->phase[1])); break;
        default: x = dsp_soft(2 * dsp_sin(c->phase[0])); break;
        }
        x = dsp_filter(&c->filter, &t, x).low * (swell[0] + (swell[1] - swell[0]) * (float)i / DSP_BLOCK);
        out->left[i] += x * left;
        out->right[i] += x * right;
        out->reverb[i] += x * volume * reverb;
    }
}

static void add_calls(Street *s, DspBus *out, float volume) {
    float day = 1 - s->night;
    const struct { float likely, least, most, volume; } plan[CALL_KINDS] = {
        [CALL_BIRD] = {day * OG_MIN(1.0f, s->nature + .25f * s->city) * (1 - s->rain), 1.2f, 6, .06f},
        [CALL_DOG] = {(.25f + .75f * s->night) * OG_MAX(s->city, .5f * s->nature), 35, 110, .035f},
        [CALL_HORN] = {s->city * (.3f + .7f * day), 14, 60, .035f},
        [CALL_SIREN] = {s->city, 110, 300, .02f},
        [CALL_THUNDER] = {s->rain > .6f ? s->rain : 0, 9, 40, .5f}
    };
    for (int i = 0; i < CALL_KINDS; i++) {
        /* Time passes more slowly where something is unlikely. */
        s->wait[i] -= BLOCK_SECONDS * plan[i].likely;
        if (s->wait[i] > 0) continue;
        s->wait[i] = between(s, plan[i].least, plan[i].most);
        begin(s, i, plan[i].volume * volume);
    }
    for (int i = 0; i < (int)OG_ARRAY_LEN(s->calls); i++) if (s->calls[i].active) add_call(s, &s->calls[i], out);
}

/* ---------- Surroundings ---------- */

static void add_air(Street *s, const float *noise, DspBus *out, float volume) {
    float gust = drift(s, &s->gust, 2.5f), traffic = drift(s, &s->traffic, 4), chatter = drift(s, &s->chatter, 1.2f);
    float day = 1 - s->night;
    float hum_gain = volume * s->city * (.45f + .55f * day) * .7f;
    float whoosh_gain = volume * s->city * (.3f + .7f * day) * traffic * traffic * .2f;
    float wind_gain = volume * (.12f + .88f * s->wind) * (.25f + .75f * gust) * .22f;
    float rain_gain = volume * s->rain * (.8f + .2f * chatter) * .075f;
    float cricket_gain = volume * s->night * (s->nature + .15f * s->city) * (1 - s->rain) * .015f;
    DspTuning hum = dsp_tune(85, .6f), whoosh = dsp_tune(330 + 260 * traffic, .8f);
    DspTuning air = dsp_tune(190 + 330 * gust * (.4f + .6f * s->wind), 1.1f);
    DspTuning drops = dsp_tune(2600, .6f), patter = dsp_tune(700, .7f);
    for (int k = 0; k < 2; k++) s->cricket_beat[k] = dsp_wrap(s->cricket_beat[k] + BLOCK_SECONDS * (k ? 1.7f : 1.45f));
    for (int i = 0; i < DSP_BLOCK; i++) {
        float n = noise[i], other = noise[DSP_BLOCK - 1 - i];
        float middle = dsp_filter(&s->hum, &hum, n).low * hum_gain +
                       dsp_filter(&s->whoosh, &whoosh, n).band * whoosh_gain;
        float wind = dsp_filter(&s->air, &air, other).band * wind_gain;
        float left = middle + wind, right = middle + wind * .7f;
        if (rain_gain > .0001f) {
            float a = dsp_filter(&s->drops, &drops, n).high, b = dsp_filter(&s->patter, &patter, other).band;
            left += (a + b) * rain_gain;
            right += (b - a) * rain_gain;
        }
        if (cricket_gain > .0001f) {
            /* Three short pulses, then a pause. */
            float pulse[2];
            for (int k = 0; k < 2; k++) {
                float beat = s->cricket_beat[k] * 8;
                float part = beat - (float)(int)beat;
                pulse[k] = beat < 3 ? 4 * part * (1 - part) : 0;
                s->cricket[k] += (k ? 4650.0f : 4310.0f) / DSP_RATE;
                if (s->cricket[k] >= 1) s->cricket[k] -= 1;
                pulse[k] *= dsp_sin(s->cricket[k]) * cricket_gain;
            }
            left += pulse[0] + .25f * pulse[1];
            right += pulse[1] + .25f * pulse[0];
        }
        out->left[i] += left;
        out->right[i] += right;
    }
}

void street_render(Street *s, const ClScene *scene, float age, float effects, float ambient, DspBus *out) {
    float noise[DSP_BLOCK];
    for (int i = 0; i < DSP_BLOCK; i++) noise[i] = dsp_noise(&s->random);
    glide(&s->city, OG_CLAMP(scene->city, 0.0f, 1.0f), 1.5f);
    glide(&s->nature, OG_CLAMP(scene->nature, 0.0f, 1.0f), 1.5f);
    glide(&s->night, OG_CLAMP(scene->night, 0.0f, 1.0f), 1.5f);
    glide(&s->wind, OG_CLAMP(scene->wind, 0.0f, 1.0f), 1);
    glide(&s->rain, OG_CLAMP(scene->rain, 0.0f, 1.0f), 1);
    glide(&s->muffled, OG_CLAMP(scene->muffled, 0.0f, 1.0f), .15f);

    /* Walls and windows take away the high tones of everything outside. */
    DspBus outside;
    memset(&outside, 0, sizeof(outside));
    add_air(s, noise, &outside, ambient);
    add_calls(s, &outside, ambient);
    add_traffic(s, scene, age, noise, &outside, effects);
    dsp_reverb(&s->reverb, &outside, 1.9f, .3f);
    float open = 1 - s->muffled;
    DspTuning wall = dsp_tune(420 * powf(45, open), .6f);
    float through = .4f + .6f * open;
    for (int i = 0; i < DSP_BLOCK; i++) {
        out->left[i] += dsp_filter(&s->wall[0], &wall, outside.left[i]).low * through;
        out->right[i] += dsp_filter(&s->wall[1], &wall, outside.right[i]).low * through;
    }

    add_engine(s, scene, out, effects);
    add_wheels(s, scene, noise, out, effects);
    add_horn(&s->horn, scene->driving && scene->horn, 405, .15f * effects, .15f * effects, 0, out);
}
