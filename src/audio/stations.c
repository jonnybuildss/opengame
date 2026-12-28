#include "songs.h"
#include "og/sound.h"

/* ---------- Instruments ---------- */

static const Instrument synth_bass = {
    .wave = WAVE_SAW, .copies = 2, .detune = 9, .sub = .5f, .attack = .003f, .decay = .35f, .sustain = .55f,
    .release = .08f, .cutoff = 900, .resonance = 1.3f, .sweep = 1.8f, .sweep_time = .14f, .level = .22f
};
static const Instrument synth_brass = {
    .wave = WAVE_SAW, .copies = 3, .detune = 16, .attack = .02f, .decay = .9f, .sustain = .6f, .release = .35f,
    .cutoff = 1500, .resonance = .8f, .sweep = 1.1f, .sweep_time = .5f, .level = .075f, .chorus = .5f, .reverb = .2f
};
static const Instrument warm_pad = {
    .wave = WAVE_SAW, .copies = 3, .detune = 20, .attack = .5f, .decay = 2, .sustain = .8f, .release = 1.1f,
    .cutoff = 950, .resonance = .7f, .level = .055f, .chorus = .9f, .reverb = .45f
};
static const Instrument glass_run = {
    .wave = WAVE_PULSE, .copies = 1, .color = .28f, .attack = .002f, .decay = .2f, .sustain = .12f, .release = .12f,
    .cutoff = 2300, .resonance = 1.2f, .sweep = 1.2f, .sweep_time = .1f, .level = .06f, .pan = .3f,
    .echo = .45f, .reverb = .2f
};
static const Instrument neon_lead = {
    .wave = WAVE_SAW, .copies = 2, .detune = 11, .attack = .012f, .decay = .8f, .sustain = .7f, .release = .22f,
    .cutoff = 2900, .resonance = .9f, .sweep = .6f, .sweep_time = .3f, .vibrato = 13, .glide = .05f,
    .level = .125f, .pan = -.08f, .echo = .4f, .reverb = .3f
};
static const Instrument round_bass = {
    .wave = WAVE_TRIANGLE, .sub = .35f, .attack = .008f, .decay = .9f, .sustain = .45f, .release = .1f,
    .cutoff = 700, .resonance = .7f, .sweep = .8f, .sweep_time = .1f, .level = .27f
};
static const Instrument electric_piano = {
    .wave = WAVE_BELL, .color = .17f, .ratio = 1, .breath = .05f, .attack = .003f, .decay = 2.4f, .sustain = .05f,
    .release = .3f, .cutoff = 2600, .resonance = .6f, .sweep_time = .9f, .level = .125f, .chorus = .45f, .reverb = .2f
};
static const Instrument soft_guitar = {
    .wave = WAVE_STRING, .color = .3f, .attack = .002f, .decay = 2.2f, .sustain = 1, .release = .25f,
    .cutoff = 2400, .resonance = .7f, .level = .45f, .pan = -.15f, .echo = .25f, .reverb = .3f
};
static const Instrument deep_bass = {
    .wave = WAVE_TRIANGLE, .sub = 0, .attack = .003f, .decay = 1.9f, .sustain = .25f, .release = .1f,
    .cutoff = 650, .resonance = .8f, .sweep = 1.6f, .sweep_time = .06f, .glide = .06f, .level = .34f
};
static const Instrument music_box = {
    .wave = WAVE_BELL, .color = .13f, .ratio = 3.5f, .breath = .03f, .attack = .002f, .decay = 1.1f, .sustain = 0,
    .release = .4f, .sweep_time = .35f, .level = .1f, .echo = .3f, .reverb = .4f
};
static const Instrument dark_pad = {
    .wave = WAVE_SAW, .copies = 2, .detune = 14, .attack = .3f, .decay = 2, .sustain = .75f, .release = .8f,
    .cutoff = 560, .resonance = .7f, .level = .07f, .chorus = .6f, .reverb = .4f
};
static const Instrument hollow_lead = {
    .wave = WAVE_PULSE, .copies = 1, .color = .5f, .attack = .015f, .decay = .7f, .sustain = .6f, .release = .15f,
    .cutoff = 1700, .resonance = .8f, .vibrato = 10, .glide = .04f, .level = .095f, .echo = .35f, .reverb = .3f
};
static const Instrument club_bass = {
    .wave = WAVE_PULSE, .copies = 2, .color = .42f, .detune = 7, .sub = .6f, .attack = .003f, .decay = .22f,
    .sustain = .35f, .release = .06f, .cutoff = 800, .resonance = 1.6f, .sweep = 1.7f, .sweep_time = .1f, .level = .18f
};
static const Instrument club_organ = {
    .wave = WAVE_ORGAN, .attack = .004f, .decay = .3f, .sustain = .35f, .release = .09f, .cutoff = 3200,
    .resonance = .7f, .sweep = .7f, .sweep_time = .12f, .level = .115f, .echo = .15f, .reverb = .25f
};
static const Instrument club_lead = {
    .wave = WAVE_SAW, .copies = 3, .detune = 24, .attack = .006f, .decay = .35f, .sustain = .5f, .release = .2f,
    .cutoff = 2600, .resonance = .8f, .sweep = 1, .sweep_time = .2f, .level = .085f, .chorus = .4f, .echo = .4f, .reverb = .3f
};
static const Instrument string_bass = {
    .wave = WAVE_STRING, .color = .22f, .attack = .003f, .decay = 1.9f, .sustain = 1, .release = .1f,
    .cutoff = 900, .resonance = .8f, .sub = .1f, .level = 1.5f, .reverb = .06f
};
static const Instrument steel_guitar = {
    .wave = WAVE_STRING, .color = .62f, .attack = .001f, .decay = 2.4f, .sustain = 1, .release = .3f,
    .cutoff = 6500, .resonance = .7f, .level = .2f, .pan = -.25f, .chorus = .12f, .reverb = .18f
};
static const Instrument banjo = {
    .wave = WAVE_STRING, .color = .85f, .attack = .001f, .decay = .7f, .sustain = 1, .release = .15f,
    .cutoff = 7000, .resonance = 1, .level = .17f, .pan = .35f, .reverb = .15f
};
static const Instrument slide_guitar = {
    .wave = WAVE_PULSE, .copies = 2, .color = .36f, .detune = 6, .attack = .045f, .decay = 1.2f, .sustain = .75f,
    .release = .25f, .cutoff = 1900, .resonance = .9f, .vibrato = 16, .glide = .11f, .level = .1f, .pan = .12f,
    .echo = .15f, .reverb = .4f
};
static const Instrument piano = {
    .wave = WAVE_BELL, .color = .3f, .ratio = 1, .breath = .06f, .attack = .002f, .decay = 1.7f, .sustain = .02f,
    .release = .22f, .cutoff = 3600, .resonance = .6f, .sweep_time = .35f, .level = .1f, .chorus = .1f, .reverb = .25f
};
static const Instrument saxophone = {
    .wave = WAVE_SAW, .copies = 1, .breath = .035f, .attack = .035f, .decay = .5f, .sustain = .8f, .release = .12f,
    .cutoff = 1300, .resonance = 1.5f, .sweep = .5f, .sweep_time = .25f, .vibrato = 15, .glide = .035f,
    .level = .13f, .pan = .1f, .reverb = .35f
};
static const Instrument marimba = {
    .wave = WAVE_BELL, .color = .1f, .ratio = 4, .breath = .08f, .attack = .001f, .decay = .5f, .sustain = 0,
    .release = .2f, .sweep_time = .12f, .level = .17f, .pan = -.2f, .echo = .15f, .reverb = .25f
};
static const Instrument nylon_guitar = {
    .wave = WAVE_STRING, .color = .34f, .attack = .002f, .decay = 1.5f, .sustain = 1, .release = .2f,
    .cutoff = 3400, .resonance = .8f, .level = .38f, .pan = .2f, .reverb = .25f
};
static const Instrument trumpet = {
    .wave = WAVE_SAW, .copies = 2, .detune = 8, .attack = .025f, .decay = .4f, .sustain = .75f, .release = .1f,
    .cutoff = 2100, .resonance = 1.1f, .sweep = .8f, .sweep_time = .12f, .vibrato = 9, .level = .115f,
    .echo = .2f, .reverb = .3f
};
static const Instrument cello = {
    .wave = WAVE_SAW, .copies = 2, .detune = 6, .attack = .14f, .decay = 1.5f, .sustain = .85f, .release = .3f,
    .cutoff = 900, .resonance = .9f, .vibrato = 9, .level = .2f, .pan = .2f, .reverb = .4f
};
static const Instrument strings = {
    .wave = WAVE_SAW, .copies = 3, .detune = 17, .attack = .4f, .decay = 2, .sustain = .85f, .release = .8f,
    .cutoff = 1900, .resonance = .7f, .vibrato = 7, .level = .04f, .chorus = .8f, .reverb = .5f
};
static const Instrument violin = {
    .wave = WAVE_SAW, .copies = 1, .breath = .012f, .attack = .09f, .decay = 1, .sustain = .85f, .release = .22f,
    .cutoff = 2700, .resonance = 1.2f, .vibrato = 17, .glide = .03f, .level = .11f, .pan = -.2f, .reverb = .5f
};

/* ---------- Drums ---------- */

static const Drum synth_drums[DRUM_COUNT] = {
    [DRUM_KICK] = {.high = 170, .low = 47, .fall = .026f, .tone = .8f, .tone_time = .12f, .noise = .2f, .noise_time = .004f, .bottom = 900, .top = 8000},
    [DRUM_SNARE] = {.high = 240, .low = 185, .fall = .02f, .tone = .32f, .tone_time = .06f, .noise = .5f, .noise_time = .1f, .bottom = 900, .top = 9000, .reverb = .45f},
    [DRUM_CLAP] = {.noise = .5f, .noise_time = .08f, .bottom = 900, .top = 6000, .bursts = 3, .reverb = .3f},
    [DRUM_HAT] = {.noise = .2f, .noise_time = .02f, .bottom = 7500, .top = 16000, .metal = .2f, .pan = .25f},
    [DRUM_OPEN] = {.noise = .18f, .noise_time = .1f, .bottom = 6500, .top = 16000, .metal = .25f, .pan = .25f},
    [DRUM_RIDE] = {.noise = .22f, .noise_time = .5f, .bottom = 4500, .top = 15000, .metal = .2f, .pan = -.2f, .reverb = .25f},
    [DRUM_TOM] = {.high = 200, .low = 85, .fall = .07f, .tone = .6f, .tone_time = .13f, .noise = .1f, .noise_time = .02f, .bottom = 500, .top = 5000, .pan = -.25f, .reverb = .3f},
    [DRUM_SHAKER] = {.noise = .16f, .noise_time = .028f, .bottom = 5000, .top = 11000, .pan = -.35f}
};
static const Drum dusty_drums[DRUM_COUNT] = {
    [DRUM_KICK] = {.high = 120, .low = 52, .fall = .03f, .tone = .8f, .tone_time = .09f, .noise = .12f, .noise_time = .005f, .bottom = 500, .top = 3000},
    [DRUM_SNARE] = {.high = 260, .low = 200, .fall = .015f, .tone = .25f, .tone_time = .04f, .noise = .42f, .noise_time = .06f, .bottom = 700, .top = 5000, .reverb = .15f},
    [DRUM_CLAP] = {.noise = .35f, .noise_time = .05f, .bottom = 900, .top = 4500, .bursts = 3, .reverb = .2f},
    [DRUM_HAT] = {.noise = .2f, .noise_time = .018f, .bottom = 5000, .top = 9000, .metal = .05f, .pan = .2f},
    [DRUM_OPEN] = {.noise = .16f, .noise_time = .07f, .bottom = 4500, .top = 9000, .metal = .08f, .pan = .2f},
    [DRUM_RIDE] = {.noise = .12f, .noise_time = .3f, .bottom = 3500, .top = 9000, .metal = .1f, .pan = -.2f, .reverb = .2f},
    [DRUM_TOM] = {.high = 330, .low = 300, .fall = .01f, .tone = .3f, .tone_time = .02f, .noise = .1f, .noise_time = .01f, .bottom = 900, .top = 5000, .pan = -.2f, .reverb = .2f},
    [DRUM_SHAKER] = {.noise = .1f, .noise_time = .03f, .bottom = 4000, .top = 8000, .pan = -.3f}
};
static const Drum street_drums[DRUM_COUNT] = {
    [DRUM_KICK] = {.high = 190, .low = 50, .fall = .02f, .tone = .75f, .tone_time = .1f, .noise = .25f, .noise_time = .003f, .bottom = 1200, .top = 9000},
    [DRUM_SNARE] = {.high = 230, .low = 190, .fall = .015f, .tone = .3f, .tone_time = .045f, .noise = .5f, .noise_time = .075f, .bottom = 1300, .top = 11000, .reverb = .2f},
    [DRUM_CLAP] = {.noise = .45f, .noise_time = .09f, .bottom = 1000, .top = 7000, .bursts = 3, .reverb = .25f},
    [DRUM_HAT] = {.noise = .13f, .noise_time = .014f, .bottom = 8000, .top = 17000, .metal = .22f, .pan = .2f},
    [DRUM_OPEN] = {.noise = .13f, .noise_time = .08f, .bottom = 7000, .top = 17000, .metal = .25f, .pan = .2f},
    [DRUM_RIDE] = {.noise = .2f, .noise_time = .5f, .bottom = 5000, .top = 15000, .metal = .2f, .pan = -.2f, .reverb = .3f},
    [DRUM_TOM] = {.high = 150, .low = 70, .fall = .06f, .tone = .55f, .tone_time = .14f, .noise = .05f, .noise_time = .01f, .bottom = 800, .top = 5000, .pan = -.25f, .reverb = .25f},
    [DRUM_SHAKER] = {.noise = .1f, .noise_time = .02f, .bottom = 6000, .top = 12000, .pan = -.3f}
};
static const Drum club_drums[DRUM_COUNT] = {
    [DRUM_KICK] = {.high = 210, .low = 50, .fall = .03f, .tone = .9f, .tone_time = .11f, .noise = .3f, .noise_time = .003f, .bottom = 1500, .top = 9000},
    [DRUM_SNARE] = {.high = 240, .low = 180, .fall = .015f, .tone = .25f, .tone_time = .05f, .noise = .4f, .noise_time = .07f, .bottom = 1200, .top = 9000, .reverb = .3f},
    [DRUM_CLAP] = {.noise = .5f, .noise_time = .08f, .bottom = 1000, .top = 8000, .bursts = 4, .reverb = .35f},
    [DRUM_HAT] = {.noise = .15f, .noise_time = .016f, .bottom = 8000, .top = 17000, .metal = .15f, .pan = .15f},
    [DRUM_OPEN] = {.noise = .22f, .noise_time = .07f, .bottom = 7000, .top = 17000, .metal = .25f, .pan = .15f},
    [DRUM_RIDE] = {.noise = .25f, .noise_time = .7f, .bottom = 4500, .top = 15000, .metal = .2f, .pan = -.2f, .reverb = .35f},
    [DRUM_TOM] = {.high = 180, .low = 90, .fall = .05f, .tone = .5f, .tone_time = .1f, .noise = .05f, .noise_time = .01f, .bottom = 800, .top = 5000, .pan = -.25f, .reverb = .3f},
    [DRUM_SHAKER] = {.noise = .1f, .noise_time = .02f, .bottom = 6000, .top = 13000, .pan = -.35f}
};
static const Drum wooden_drums[DRUM_COUNT] = {
    [DRUM_KICK] = {.high = 130, .low = 62, .fall = .02f, .tone = .7f, .tone_time = .07f, .noise = .15f, .noise_time = .006f, .bottom = 700, .top = 4000, .reverb = .05f},
    [DRUM_SNARE] = {.high = 250, .low = 205, .fall = .01f, .tone = .25f, .tone_time = .04f, .noise = .38f, .noise_time = .065f, .bottom = 1100, .top = 8500, .reverb = .18f},
    [DRUM_CLAP] = {.noise = .4f, .noise_time = .06f, .bottom = 900, .top = 6000, .bursts = 3, .reverb = .25f},
    [DRUM_HAT] = {.noise = .13f, .noise_time = .02f, .bottom = 6500, .top = 14000, .metal = .13f, .pan = .3f},
    [DRUM_OPEN] = {.noise = .13f, .noise_time = .12f, .bottom = 6000, .top = 14000, .metal = .15f, .pan = .3f},
    [DRUM_RIDE] = {.noise = .1f, .noise_time = .3f, .bottom = 5000, .top = 14000, .metal = .15f, .pan = -.3f, .reverb = .15f},
    [DRUM_TOM] = {.high = 170, .low = 105, .fall = .04f, .tone = .5f, .tone_time = .11f, .noise = .08f, .noise_time = .01f, .bottom = 600, .top = 5000, .pan = -.25f, .reverb = .2f},
    [DRUM_SHAKER] = {.noise = .12f, .noise_time = .025f, .bottom = 7000, .top = 14000, .metal = .06f, .pan = -.35f}
};
static const Drum brushed_drums[DRUM_COUNT] = {
    [DRUM_KICK] = {.high = 110, .low = 65, .fall = .02f, .tone = .4f, .tone_time = .06f, .noise = .05f, .noise_time = .006f, .bottom = 500, .top = 3000, .reverb = .08f},
    [DRUM_SNARE] = {.high = 230, .low = 210, .fall = .01f, .tone = .1f, .tone_time = .03f, .noise = .25f, .noise_time = .07f, .bottom = 1500, .top = 8000, .reverb = .2f},
    [DRUM_CLAP] = {.noise = .2f, .noise_time = .05f, .bottom = 900, .top = 6000, .bursts = 3, .reverb = .25f},
    [DRUM_HAT] = {.noise = .13f, .noise_time = .03f, .bottom = 6500, .top = 13000, .metal = .1f, .pan = .3f, .reverb = .08f},
    [DRUM_OPEN] = {.noise = .1f, .noise_time = .12f, .bottom = 6000, .top = 13000, .metal = .15f, .pan = .3f},
    [DRUM_RIDE] = {.high = 3100, .low = 3100, .fall = .01f, .tone = .02f, .tone_time = .16f, .noise = .11f, .noise_time = .2f, .bottom = 5500, .top = 14000, .metal = .16f, .pan = -.25f, .reverb = .15f},
    [DRUM_TOM] = {.high = 160, .low = 110, .fall = .04f, .tone = .35f, .tone_time = .1f, .noise = .05f, .noise_time = .01f, .bottom = 600, .top = 5000, .pan = -.25f, .reverb = .2f},
    [DRUM_SHAKER] = {.noise = .08f, .noise_time = .05f, .bottom = 3000, .top = 9000, .pan = -.2f, .reverb = .1f}
};
static const Drum island_drums[DRUM_COUNT] = {
    [DRUM_KICK] = {.high = 160, .low = 52, .fall = .025f, .tone = .85f, .tone_time = .1f, .noise = .2f, .noise_time = .003f, .bottom = 1000, .top = 7000},
    [DRUM_SNARE] = {.high = 330, .low = 250, .fall = .012f, .tone = .3f, .tone_time = .035f, .noise = .4f, .noise_time = .05f, .bottom = 1200, .top = 9000, .reverb = .15f},
    [DRUM_CLAP] = {.noise = .3f, .noise_time = .06f, .bottom = 1000, .top = 7000, .bursts = 3, .reverb = .2f},
    [DRUM_HAT] = {.noise = .13f, .noise_time = .018f, .bottom = 7500, .top = 15000, .metal = .12f, .pan = .3f},
    [DRUM_OPEN] = {.noise = .13f, .noise_time = .08f, .bottom = 6500, .top = 15000, .metal = .15f, .pan = .3f},
    [DRUM_RIDE] = {.noise = .18f, .noise_time = .45f, .bottom = 4500, .top = 15000, .metal = .2f, .pan = -.2f, .reverb = .25f},
    [DRUM_TOM] = {.high = 300, .low = 235, .fall = .012f, .tone = .38f, .tone_time = .06f, .noise = .05f, .noise_time = .006f, .bottom = 1500, .top = 7000, .pan = -.3f, .reverb = .2f},
    [DRUM_SHAKER] = {.noise = .13f, .noise_time = .025f, .bottom = 5500, .top = 12000, .pan = -.35f}
};

/* ---------- Stations ---------- */

#define FOUR_BEATS .steps = 16, .beat = 4

const Station og_stations[] = {
    {
        .name = "Neon Drive 88.4", .style = "Synthwave", .color = 0xff5fc8,
        .places = CL_PLACE_CAR | CL_PLACE_SHOP, .slowest = 96, .fastest = 112, FOUR_BEATS,
        .home = 9, .scale = "0 3 5 7 10",
        .verse = {"Am F C G", "Am Em F G", "Am C F Dm"},
        .chorus = {"F G Am Am", "F G Em Am", "Am G F G"},
        .quiet = {
            {{[DRUM_KICK] = "X.......X.......", [DRUM_SNARE] = "....X.......X...", [DRUM_HAT] = "..x...x...x...x."}},
            {{[DRUM_KICK] = "X.....x.X.......", [DRUM_SNARE] = "....X.......X...", [DRUM_HAT] = "x.x.x.x.x.x.x.x."}}
        },
        .loud = {
            {{[DRUM_KICK] = "X...X...X...X...", [DRUM_SNARE] = "....X.......X...", [DRUM_HAT] = "x.oxx.oxx.oxx.ox", [DRUM_OPEN] = "..x...x...x...x."}},
            {{[DRUM_KICK] = "X.....X.X.....x.", [DRUM_SNARE] = "....X.......X...", [DRUM_CLAP] = "....x.......x...", [DRUM_HAT] = "x.x.x.x.x.x.x.x."}}
        },
        .bass = {"1.1.1.1.1.1.1.1.", "1.11.11.1.11.15.", "1.8.1.8.1.8.1.8."},
        .keys = {"X---------------", "X-----x---------", "X---......x-----"},
        .run = {"x.x.x.x.x.x.x.x.", "xoxoxoxoxoxoxoxo", "x..x..x.x..x..x."},
        .tune = {"X--x--x---x-x---X-------........", "x-x-x---X-----x-x---X-------....",
                 "X-----x-x---x---X-----------....", "....x-x-X---x-x-X---x---X-------"},
        .bass_sound = &synth_bass, .keys_sound = &synth_brass, .pad_sound = &warm_pad, .run_sound = &glass_run,
        .tune_sound = &neon_lead, .drums = synth_drums, .bass_low = 33, .keys_low = 55, .tune_low = 66,
        .duck = .5f, .room = 1.9f, .bright = .45f, .echo = 3,
        .level = -2.5f, .mix = {-3.9f, 4, 2.6f, -.8f, 4.6f, 4.2f},
        .first = {"Midnight", "Neon", "Chrome", "Electric", "Violet", "Turbo", "Laser", "Afterglow"},
        .second = {"Highway", "Horizon", "Runner", "Skyline", "Hearts", "Arcade", "Mirage", "Avenue"}
    },
    {
        .name = "Corner Cafe 92.1", .style = "Lo-fi beats", .color = 0xe0a96d,
        .places = CL_PLACE_CAFE | CL_PLACE_SHOP, .slowest = 70, .fastest = 84, FOUR_BEATS,
        .swing = .28f, .loose = .007f, .home = 0, .scale = "0 2 4 7 9",
        .verse = {"Dm9 G9 Cmaj9 Am7", "Cmaj9 Em7 Fmaj9 Em7", "Fmaj9 Em7 Dm9 Cmaj9"},
        .chorus = {"Am9 Dm9 Fmaj7 G7", "Fmaj9 G6 Em7 Am9", "Dm9 Em7 Fmaj9 G6"},
        .quiet = {
            {{[DRUM_KICK] = "X......x..x.....", [DRUM_SNARE] = "....X.......X...", [DRUM_HAT] = "x.o.x.o.x.o.x.o."}},
            {{[DRUM_KICK] = "X.........X.....", [DRUM_SNARE] = "....X..o....X...", [DRUM_HAT] = "x.oox.o.x.o.x.oo"}}
        },
        .loud = {
            {{[DRUM_KICK] = "X..x...x..X.....", [DRUM_SNARE] = "....X..o.o..X...", [DRUM_HAT] = "x.o.x.o.x.oox.o.", [DRUM_OPEN] = "..............x."}},
            {{[DRUM_KICK] = "X......x.xX.....", [DRUM_SNARE] = "....X.......X..o", [DRUM_HAT] = "xoxoxoxoxoxoxoxo"}}
        },
        .bass = {"1-------..5-1---", "1---..1---5-..a-", "1-------1---5-a-"},
        .keys = {"X-------..x-----", "X---..x---..x---", "..X-----..x-----"},
        .run = {"........x.x.x.x.", "..x...x...x....."},
        .tune = {"....x-x-X-----------......x-x---", "X---x-x---......x-x-X-----......",
                 "......x-x-x-X-------........x---", "x-x---x-----x---X-----------...."},
        .bass_sound = &round_bass, .keys_sound = &electric_piano, .run_sound = &soft_guitar,
        .tune_sound = &soft_guitar, .drums = dusty_drums, .bass_low = 33, .keys_low = 55, .tune_low = 60,
        .duck = .25f, .room = 1.2f, .bright = .3f, .echo = 3, .dust = 1, .top = 6500,
        .level = -.2f, .mix = {-4.2f, -2.9f, -3.8f, 0, -3.3f, .8f},
        .first = {"Coffee", "Rainy", "Quiet", "Paper", "Slow", "Window", "Blanket", "Sunday"},
        .second = {"Tuesday", "Pages", "Steam", "Letters", "Afternoon", "Lamp", "Notebook", "Umbrella"}
    },
    {
        .name = "Block 101.7", .style = "Hip-hop", .color = 0xf2c14e,
        .places = CL_PLACE_CAR | CL_PLACE_SHOP, .slowest = 132, .fastest = 148, FOUR_BEATS,
        .home = 9, .scale = "0 3 5 7 10",
        .verse = {"Am Am F E", "Am F Am E7", "Am Dm F E"},
        .chorus = {"F G Am Em", "Am F Dm E7", "F Am G Em"},
        .quiet = {
            {{[DRUM_KICK] = "X.....x.........", [DRUM_SNARE] = "........X.......", [DRUM_HAT] = "x.x.x.x.x.x.x.x."}},
            {{[DRUM_KICK] = "X..x......x.....", [DRUM_CLAP] = "........X.......", [DRUM_HAT] = "x.x.x.r.x.x.x.x."}}
        },
        .loud = {
            {{[DRUM_KICK] = "X.....x...x..x..", [DRUM_SNARE] = "........X.......", [DRUM_CLAP] = "........X.......", [DRUM_HAT] = "x.xxx.x.x.r.x.r.", [DRUM_OPEN] = "......x........."}},
            {{[DRUM_KICK] = "X..x..x.......x.", [DRUM_SNARE] = "........X......o", [DRUM_CLAP] = "........x.......", [DRUM_HAT] = "xoxoxorxxoxoxxrr"}}
        },
        .bass = {"1-----1---1--1--", "1--1--1-------5-", "1-----------1---"},
        .keys = {"X-------x-------", "x...x...x...x...", "X-----x-----x---"},
        .run = {"x..x..x...x.x...", "..x...x...x...x."},
        .tune = {"X---x-x---x-X-------x-x-........", "x-x-x-X-----x---x-x-x-X---------",
                 "....x-x-x-x-X---x-------X-------"},
        .bass_sound = &deep_bass, .keys_sound = &music_box, .pad_sound = &dark_pad, .run_sound = &music_box,
        .tune_sound = &hollow_lead, .drums = street_drums, .bass_low = 31, .keys_low = 60, .tune_low = 66,
        .duck = .35f, .room = 2, .bright = .35f, .echo = 4,
        .level = -3.8f, .mix = {-1.7f, -.2f, -1.2f, -1.7f, -1.2f, 2.1f},
        .first = {"Concrete", "Corner", "Golden", "Streetlight", "Late Night", "Rooftop", "Cold", "Double"},
        .second = {"Garden", "Stories", "Checkout", "Sermon", "Summer", "Elevator", "Change", "Shine"}
    },
    {
        .name = "Pulse 104.9", .style = "House", .color = 0x5fd4ff,
        .places = CL_PLACE_CAR | CL_PLACE_SHOP, .slowest = 120, .fastest = 127, FOUR_BEATS,
        .home = 9, .scale = "0 3 5 7 10",
        .verse = {"Am7 Am7 Fmaj7 G", "Am7 Dm7 Fmaj7 Em7", "Fmaj7 Fmaj7 Em7 Am7"},
        .chorus = {"Fmaj7 G Am7 Am7", "Dm7 Em7 Fmaj7 G", "Am7 G Fmaj7 Em7"},
        .quiet = {
            {{[DRUM_KICK] = "X...X...X...X...", [DRUM_HAT] = "..x...x...x...x.", [DRUM_SHAKER] = "x.oxx.oxx.oxx.ox"}},
            {{[DRUM_KICK] = "X...X...X...X...", [DRUM_CLAP] = "....x.......x...", [DRUM_HAT] = "..x...x...x...x."}}
        },
        .loud = {
            {{[DRUM_KICK] = "X...X...X...X...", [DRUM_CLAP] = "....X.......X...", [DRUM_HAT] = "x.x.x.x.x.x.x.x.", [DRUM_OPEN] = "..X...X...X...X.", [DRUM_SHAKER] = "xoxxxoxxxoxxxoxx"}},
            {{[DRUM_KICK] = "X...X...X...X..o", [DRUM_CLAP] = "....X.......X..x", [DRUM_OPEN] = "..X...X...X...X.", [DRUM_SHAKER] = "xoxoxoxoxoxoxoxo", [DRUM_TOM] = "...x..x....x...."}}
        },
        .bass = {"..1...1...1...1.", "1..1..1...1..1..", "..1..1...1..1.5."},
        .keys = {"X..x..x...x..x..", "..X...X...X...X.", "x.x..x.x..x.x..."},
        .run = {"x.xx.xx.x.xx.xx.", "xoxoxoxoxoxoxoxo"},
        .tune = {"X--x--x-X---x---X--x--x-X-------", "x-......x-x-....x-......x---....",
                 "X---x---x-x-x---X-------........"},
        .bass_sound = &club_bass, .keys_sound = &club_organ, .pad_sound = &warm_pad, .run_sound = &glass_run,
        .tune_sound = &club_lead, .drums = club_drums, .bass_low = 33, .keys_low = 57, .tune_low = 66,
        .duck = .75f, .room = 1.7f, .bright = .45f, .echo = 3,
        .level = -4.8f, .mix = {-3.6f, 7.4f, 4.2f, -.7f, 5.6f, 10.6f},
        .first = {"Strobe", "Mirror", "Basement", "Sunrise", "Infinite", "Velvet", "Warehouse", "Ultra"},
        .second = {"Motion", "Floor", "Signal", "Hours", "Ritual", "Lights", "System", "Fever"}
    },
    {
        .name = "Open Road 96.5", .style = "Country", .color = 0x9ad36a,
        .places = CL_PLACE_CAR | CL_PLACE_RESTAURANT, .slowest = 96, .fastest = 122, FOUR_BEATS,
        .loose = .006f, .home = 0, .scale = "0 2 4 7 9",
        .verse = {"C F C G", "C Am F G", "C G F C"},
        .chorus = {"F C G C", "F G C Am", "C G Am F"},
        .quiet = {
            {{[DRUM_KICK] = "X.......X.......", [DRUM_SNARE] = "....x.o.....x.o.", [DRUM_HAT] = "x.x.x.x.x.x.x.x."}},
            {{[DRUM_KICK] = "X.....x.X.......", [DRUM_SNARE] = "....x.......x...", [DRUM_SHAKER] = "x.o.x.o.x.o.x.o."}}
        },
        .loud = {
            {{[DRUM_KICK] = "X...x...X...x...", [DRUM_SNARE] = "o.o.X.oxo.o.X.ox", [DRUM_SHAKER] = "..x...x...x...x."}},
            {{[DRUM_KICK] = "X.....x.X.x.....", [DRUM_SNARE] = "....X.......X...", [DRUM_HAT] = "x.x.x.x.x.x.x.x.", [DRUM_SHAKER] = "x.x.X.x.x.x.X.x."}}
        },
        .bass = {"1-------5-------", "1---1---5---5-a-", "1-----1-5-----a-"},
        .keys = {"X---x-x---x-x-x-", "X-------x---x-x-", "X---x-x-x---x-x-"},
        .run = {"x.xxx.xxx.xxx.xx", "xoxoxoxoxoxoxoxo"},
        .tune = {"X---x-x-X-------x-x-x---X-------", "x-x-X-----x-x---X-----------....",
                 "......x-x-X---x-x---x---X-------"},
        .bass_sound = &string_bass, .keys_sound = &steel_guitar, .run_sound = &banjo, .tune_sound = &slide_guitar,
        .drums = wooden_drums, .bass_low = 31, .keys_low = 50, .tune_low = 60, .strum = .013f,
        .room = 1.1f, .bright = .4f, .echo = 3,
        .level = -1.6f, .mix = {-3.7f, -4.6f, 2.7f, 0, 6.8f, 1.8f},
        .first = {"Dusty", "Old", "Wildflower", "Gravel", "Long Way", "Red Dirt", "Morning", "Two Lane"},
        .second = {"Road", "Town", "Porch", "River", "Home", "Pickup", "Sky", "Fences"}
    },
    {
        .name = "After Hours 89.9", .style = "Jazz", .color = 0xc79bff,
        .places = CL_PLACE_CAFE | CL_PLACE_RESTAURANT, .slowest = 116, .fastest = 152, .steps = 8, .beat = 2,
        .swing = .33f, .loose = .006f, .home = 0, .scale = "0 2 4 5 7 9 11",
        .verse = {"Dm7 G7 Cmaj7 A7", "Cmaj7 Am7 Dm7 G7", "Fm7 Bb7 Cmaj7 A7"},
        .chorus = {"Fmaj7 Fm6 Em7 A7", "Em7 A7 Dm7 G7", "Am7 D7 Dm7 G7"},
        .quiet = {
            {{[DRUM_RIDE] = "x.xxx.xx", [DRUM_HAT] = "..x...x.", [DRUM_KICK] = "o...o..."}},
            {{[DRUM_SHAKER] = "x.xox.xo", [DRUM_HAT] = "..x...x.", [DRUM_SNARE] = "...o...."}}
        },
        .loud = {
            {{[DRUM_RIDE] = "X.xxX.xx", [DRUM_HAT] = "..x...x.", [DRUM_KICK] = "o..o...o", [DRUM_SNARE] = ".....o.."}},
            {{[DRUM_RIDE] = "X.xxX.x.", [DRUM_HAT] = "..x...x.", [DRUM_KICK] = "o.....o.", [DRUM_SNARE] = "...o...x"}}
        },
        .bass = {"1-3-5-a-", "1-5-3-a-", "1-8-5-a-"},
        .keys = {"X..x----", "..X-...x", "x---..x-"},
        .tune = {"x-x-x-xxX---....", "..x-xxx-x-xxX---", "X---x-x-xxx-x---", "....x-xxx-X---x-"},
        .bass_sound = &string_bass, .keys_sound = &piano, .tune_sound = &saxophone, .drums = brushed_drums,
        .bass_low = 31, .keys_low = 55, .tune_low = 58, .room = 1.4f, .bright = .35f, .echo = 2,
        .level = -.8f, .mix = {.6f, -6.5f, -1.1f, 0, 0, 2.8f},
        .first = {"Blue", "Velvet", "Last", "Second", "Lonely", "Empty", "Midnight", "Slow"},
        .second = {"Table", "Taxi", "Umbrella", "Hat", "Piano", "Whisper", "Corner", "Goodbye"}
    },
    {
        .name = "La Ola 99.9", .style = "Latin", .color = 0xff8a5c,
        .places = CL_PLACE_CAR | CL_PLACE_RESTAURANT, .slowest = 88, .fastest = 98, FOUR_BEATS,
        .loose = .003f, .home = 9, .scale = "0 3 5 7 10",
        .verse = {"Am F C G", "Dm Am E7 Am", "Am G F E7"},
        .chorus = {"F G Am C", "Am F G Em", "Dm G C Am"},
        .quiet = {
            {{[DRUM_KICK] = "X...X...X...X...", [DRUM_SNARE] = "...x..x....x..x.", [DRUM_SHAKER] = "x.x.x.x.x.x.x.x."}},
            {{[DRUM_KICK] = "X.......X.......", [DRUM_SNARE] = "...x..x....x..x.", [DRUM_TOM] = "..o...x...o...xx"}}
        },
        .loud = {
            {{[DRUM_KICK] = "X...X...X...X...", [DRUM_SNARE] = "...X..X....X..X.", [DRUM_CLAP] = "......x.......x.", [DRUM_HAT] = "..x...x...x...x.", [DRUM_TOM] = "..x..o.x..x..oxx"}},
            {{[DRUM_KICK] = "X...X...X...X.x.", [DRUM_SNARE] = "...X..X....X..X.", [DRUM_SHAKER] = "xoxxxoxxxoxxxoxx", [DRUM_TOM] = "o..x..o.o..x..ox"}}
        },
        .bass = {"1--1--1-1--1--1-", "1--..1--1--..15-", "1-----1-1-----1-"},
        .keys = {"..x...x...x...x.", "x..x..x.x..x..x.", "..x..x....x..x.."},
        .run = {"x..x..x.x..x..x.", "x.x.x.x.x.x.x.x."},
        .tune = {"X--x--x-X--x--x-X-------x-x-x---", "x-x-x--x--x-X---x-x-x-------....",
                 "X-----x-x-x-X---x---x-x-X-------"},
        .bass_sound = &round_bass, .keys_sound = &marimba, .pad_sound = &warm_pad, .run_sound = &nylon_guitar,
        .tune_sound = &trumpet, .drums = island_drums, .bass_low = 33, .keys_low = 57, .tune_low = 66,
        .duck = .35f, .room = 1.2f, .bright = .4f, .echo = 3,
        .level = -3.7f, .mix = {-3, -.2f, -.1f, -2.1f, 4.8f, 6.8f},
        .first = {"Noche", "Fiesta", "Calle", "Luna", "Fuego", "Arena", "Brisa", "Ritmo"},
        .second = {"de Verano", "del Mar", "del Barrio", "de Abril", "de Oro", "sin Fin", "del Sur", "de Papel"}
    },
    {
        .name = "Grand Hall 91.3", .style = "Classical", .color = 0xf0e6c8,
        .places = CL_PLACE_CAFE | CL_PLACE_RESTAURANT, .slowest = 63, .fastest = 80, .steps = 12, .beat = 4,
        .loose = .009f, .home = 0, .scale = "0 2 4 5 7 9 11",
        .verse = {"C G Am Em F C F G", "C Am Dm G Em Am Dm G", "Am Em F C Dm Am F G"},
        .chorus = {"F G Em Am Dm G C C", "Am E7 Am Dm G C F G"},
        .bass = {"1-----------", "1-------5---"},
        .run = {"x.x.x.x.x.x.", "xoxoxoxoxoxo", "x...x...x..."},
        .tune = {"X-------x---x-------x-x-", "X---x---x---X-----------", "x-x-x-x-X---x-----------",
                 "X-------------x-x---x---"},
        .bass_sound = &cello, .keys_sound = &piano, .pad_sound = &strings, .run_sound = &piano, .tune_sound = &violin,
        .bass_low = 36, .keys_low = 55, .tune_low = 70, .room = 2.8f, .bright = .3f, .echo = 4,
        .level = .3f, .mix = {0, -5.5f, 0, 1.2f, -.4f, 1.1f},
        .first = {"Nocturne", "Prelude", "Waltz", "Serenade", "Elegy", "Minuet", "Romance", "Etude"},
        .second = {"for Winter", "of the Lake", "for a Small Window", "for Two Hands", "by Lamplight",
                   "for an Empty Hall", "of Falling Leaves", "for the Night Train"}
    }
};

const int og_station_count = (int)OG_ARRAY_LEN(og_stations);
