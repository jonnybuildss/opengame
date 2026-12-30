#include "gl_internal.h"
#include "og/city.h"

/* Draws the world with OpenGL. The game hands over everything near the player between
 * cl_gl_begin() and cl_gl_end(), which then draws it several times: from the sky and from
 * the lights to know what is in shadow, from below the water for reflections, and at last
 * from the camera. All positions are relative to the camera, so they stay exact far away
 * from the center of the world. docs/architecture/client.md describes the order. */

#define PI_F 3.14159265358979323846f
#define NEAR_PLANE .08f
#define ABOVE_SIZE 1024        /* the view from the sky */
#define ABOVE_RADIUS 96.0f
#define LAMP_REACH 24.0f

bool og_gl_allow_software;

static const GlQuality qualities[CL_QUALITY_COUNT] = {
    [CL_QUALITY_LOW] = {
        .scale = .8f, .megapixels = 1.0f, .samples = 1, .cascades = 1, .shadow_size = 1024, .shadow_taps = 1,
        .glows = 3, .lights = 4, .particles = 1500, .texture = 128, .landscape = 700, .detail = 36},
    [CL_QUALITY_MEDIUM] = {
        .scale = 1, .megapixels = 1.7f, .samples = 2, .cascades = 2, .shadow_size = 1536, .shadow_taps = 2,
        .lamp_shadows = 1, .lamp_size = 512, .mirror = .35f, .occlusion = 6, .glows = 4,
        .lights = 8, .particles = 4000, .texture = 128, .landscape = 1100, .detail = 64},
    [CL_QUALITY_HIGH] = {
        .scale = 1, .megapixels = 2.8f, .samples = 4, .cascades = 3, .shadow_size = 2048, .shadow_taps = 3,
        .lamp_shadows = 2, .lamp_size = 512, .mirror = .5f, .occlusion = 8, .glows = 5, .rays = true,
        .lights = 16, .particles = 8000, .texture = 256, .landscape = 1600, .detail = 100},
    [CL_QUALITY_ULTRA] = {
        .scale = 1, .megapixels = 6, .samples = 4, .cascades = 3, .shadow_size = 3072, .shadow_taps = 4,
        .lamp_shadows = 4, .lamp_size = 1024, .mirror = .75f, .occlusion = 14, .glows = 5, .rays = true,
        .lights = 24, .particles = 16000, .texture = 256, .landscape = 1984, .detail = 150}
};

const GlQuality *og_gl_quality(int quality) { return &qualities[OG_CLAMP(quality, 0, CL_QUALITY_COUNT - 1)]; }

static float smooth(float low, float high, float v) {
    v = OG_CLAMP((v - low) / (high - low), 0.0f, 1.0f);
    return v * v * (3 - 2 * v);
}

/* From the colors of a screen to the brightness that is calculated with. */
static OgF3 linear(float r, float g, float b) { return f3(powf(r, 2.2f), powf(g, 2.2f), powf(b, 2.2f)); }

static void store(float out[4], OgF3 v, float w) { out[0] = v.x; out[1] = v.y; out[2] = v.z; out[3] = w; }

static void set4(float out[4], float x, float y, float z, float w) { out[0] = x; out[1] = y; out[2] = z; out[3] = w; }

/* ---------- Pictures ---------- */

/* Textures are always bound to their own unit. The one behind the last is for all other
 * work, so creating a texture never replaces one that a program is about to use. */
static void use_texture(const OgGL *gl, int unit, GLenum target, GLuint texture) {
    gl->glActiveTexture(GL_TEXTURE0 + (GLenum)unit);
    gl->glBindTexture(target, texture);
    gl->glActiveTexture(GL_TEXTURE0 + GL_UNIT_COUNT);
}

static void free_target(const OgGL *gl, GlTarget *t) {
    GLuint both[2] = {t->color, t->depth};
    if (t->samples > 1) gl->glDeleteRenderbuffers(2, both);
    else gl->glDeleteTextures(2, both);
    gl->glDeleteFramebuffers(1, &t->frame);
    memset(t, 0, sizeof(*t));
}

static GLuint make_layer(const OgGL *gl, int width, int height, int samples, GLenum format) {
    GLuint id = 0;
    if (!format) return 0;
    if (samples > 1) {
        gl->glGenRenderbuffers(1, &id);
        gl->glBindRenderbuffer(GL_RENDERBUFFER, id);
        gl->glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, format, width, height);
        return id;
    }
    bool depth = format == GL_DEPTH_COMPONENT24;
    GLenum parts = depth ? GL_DEPTH_COMPONENT : format == GL_RG16F ? GL_RG : format == GL_R11F_G11F_B10F ? GL_RGB
                                                                                                        : GL_RGBA;
    GLenum type = depth ? GL_UNSIGNED_INT : format == GL_RGBA8 ? GL_UNSIGNED_BYTE : GL_HALF_FLOAT;
    gl->glGenTextures(1, &id);
    gl->glBindTexture(GL_TEXTURE_2D, id);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, (GLint)format, width, height, 0, parts, type, NULL);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, depth ? GL_NEAREST : GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, depth ? GL_NEAREST : GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return id;
}

/* Have a picture of this size. A format of 0 leaves that part out. */
static bool make_target(ClGL *g, GlTarget *t, int width, int height, int samples, GLenum color, GLenum depth) {
    const OgGL *gl = &g->gl;
    width = OG_CLAMP(width, 1, gl->max_tex_size);
    height = OG_CLAMP(height, 1, gl->max_tex_size);
    if (t->frame && t->width == width && t->height == height && t->samples == samples) return true;
    free_target(gl, t);
    t->width = width; t->height = height; t->samples = samples;
    t->color = make_layer(gl, width, height, samples, color);
    t->depth = make_layer(gl, width, height, samples, depth);
    gl->glGenFramebuffers(1, &t->frame);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, t->frame);
    if (samples > 1) {
        gl->glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t->color);
        gl->glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t->depth);
    } else {
        gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->color, 0);
        gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t->depth, 0);
    }
    return gl->glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static void free_shadows(const OgGL *gl, GlShadows *s) {
    gl->glDeleteFramebuffers(GL_LAMP_SHADOWS, s->frames);
    gl->glDeleteTextures(1, &s->texture);
    memset(s, 0, sizeof(*s));
}

/* Pictures of distances. Reading one compares a distance with the stored one. */
static bool make_shadows(ClGL *g, GlShadows *s, int size, int layers) {
    const OgGL *gl = &g->gl;
    size = OG_CLAMP(size, 1, gl->max_tex_size);
    layers = OG_CLAMP(layers, 1, GL_LAMP_SHADOWS);
    if (s->texture && s->size == size && s->layers == layers) return true;
    free_shadows(gl, s);
    s->size = size; s->layers = layers;
    gl->glGenTextures(1, &s->texture);
    gl->glBindTexture(GL_TEXTURE_2D_ARRAY, s->texture);
    gl->glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, size, size, layers, 0,
                     GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    static const float far_away[4] = {1, 1, 1, 1};
    gl->glTexParameterfv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BORDER_COLOR, far_away);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    gl->glGenFramebuffers(layers, s->frames);
    for (int i = 0; i < layers; i++) {
        gl->glBindFramebuffer(GL_FRAMEBUFFER, s->frames[i]);
        gl->glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, s->texture, 0, i);
        gl->glDrawBuffer(GL_NONE);
        gl->glReadBuffer(GL_NONE);
        if (gl->glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
        gl->glClear(GL_DEPTH_BUFFER_BIT);
    }
    return true;
}

static void into_target(const OgGL *gl, const GlTarget *t) {
    gl->glBindFramebuffer(GL_FRAMEBUFFER, t->frame);
    gl->glViewport(0, 0, t->width, t->height);
}

static void copy_target(const OgGL *gl, const GlTarget *from, const GlTarget *to) {
    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, from->frame);
    gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to->frame);
    gl->glBlitFramebuffer(0, 0, from->width, from->height, 0, 0, to->width, to->height,
                          GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
}

/* All pictures that depend on the size of the window and on the quality. */
static bool make_targets(ClGL *g, float dynamic) {
    const GlQuality *q = og_gl_quality(g->quality);
    float scale = q->scale * (dynamic > 0 ? dynamic : 1);
    float pixels = (float)g->width * (float)g->height * scale * scale;
    if (pixels > q->megapixels * 1e6f) scale *= sqrtf(q->megapixels * 1e6f / pixels);
    int w = OG_MAX(16, (int)((float)g->width * scale)), h = OG_MAX(16, (int)((float)g->height * scale));
    int samples = OG_MAX(1, OG_MIN(q->samples, g->gl.max_samples));
    bool ok = make_target(g, &g->scene, w, h, samples, GL_RGBA16F, GL_DEPTH_COMPONENT24) &&
              make_target(g, &g->resolved, w, h, 1, GL_RGBA16F, GL_DEPTH_COMPONENT24) &&
              make_target(g, &g->tone, w, h, 1, GL_RGBA8, 0) &&
              make_target(g, &g->mirror, (int)((float)w * q->mirror), (int)((float)h * q->mirror), 1,
                          GL_R11F_G11F_B10F, GL_DEPTH_COMPONENT24) &&
              make_target(g, &g->occlusion, q->occlusion ? w / 2 : 1, q->occlusion ? h / 2 : 1, 1, GL_RG16F, 0) &&
              make_target(g, &g->smooth, q->occlusion ? w / 2 : 1, q->occlusion ? h / 2 : 1, 1, GL_RG16F, 0) &&
              make_shadows(g, &g->shadows, q->shadow_size, q->cascades) &&
              make_shadows(g, &g->lamps, q->lamp_size, q->lamp_shadows) &&
              make_shadows(g, &g->above, ABOVE_SIZE, 1);
    for (int i = 0; ok && i < GL_GLOWS; i++) {
        bool used = i < q->glows;
        ok = make_target(g, &g->glow[i], used ? w >> (i + 1) : 1, used ? h >> (i + 1) : 1, 1, GL_R11F_G11F_B10F, 0);
    }
    return ok;
}

/* ---------- Weather and time of day ---------- */

enum { CLOUDS, RAIN, SNOW, STORM, WET, HEAT, WIND, HAZE, WEATHER_PARTS };

static void change_weather(ClGL *g, int weather, float dt) {
    static const float goals[CL_WEATHER_COUNT][WEATHER_PARTS] = {
        [CL_WEATHER_CLEAR] = {.22f, 0, 0, 0, 0, 0, .25f, .00045f},
        [CL_WEATHER_CLOUDY] = {.74f, 0, 0, 0, 0, 0, .45f, .0009f},
        [CL_WEATHER_RAIN] = {.92f, .8f, 0, 0, .9f, 0, .7f, .0022f},
        [CL_WEATHER_STORM] = {1, 1, 0, 1, 1, 0, 1.4f, .0030f},
        [CL_WEATHER_HEATWAVE] = {.10f, 0, 0, 0, 0, 1, .18f, .0011f},
        [CL_WEATHER_SNOW] = {.88f, 0, .92f, 0, 0, 0, .6f, .0028f}
    };
    const float *goal = goals[OG_CLAMP(weather, 0, CL_WEATHER_COUNT - 1)];
    for (int i = 0; i < WEATHER_PARTS; i++) {
        /* Streets need longer to dry than to get wet. */
        float speed = i == WET ? (goal[i] > g->weather[i] ? .12f : .03f) : .4f;
        float step = g->weather_known ? 1 - expf(-dt * speed) : 1;
        g->weather[i] += (goal[i] - g->weather[i]) * step;
    }
    g->weather_known = true;
    float wind = g->weather[WIND];
    g->cloud_drift[0] = fmod(g->cloud_drift[0] + dt * (.0016 + .0040 * wind) * .82, 4096);
    g->cloud_drift[1] = fmod(g->cloud_drift[1] + dt * (.0016 + .0040 * wind) * .57, 4096);
    g->rain_drift[0] = fmod(g->rain_drift[0] + dt * 2.2 * wind, 64);
    g->rain_drift[1] = fmod(g->rain_drift[1] + dt * 1.4 * wind, 64);

    g->flash = OG_MAX(0.0f, g->flash - dt * 3.5f);
    g->flash_wait -= dt;
    if (g->weather[STORM] < .3f) {
        g->flash = 0;
        g->flash_wait = 3;
    } else if (g->flash_wait <= 0) {
        uint64_t h = og_mix64((uint64_t)(g->clock * 1000) ^ g->number);
        g->bolt[0] = (float)(h & 0xffff) / 65536 * 2 * PI_F;
        g->bolt[1] = (float)(h >> 16 & 0xffff) / 6553.6f;
        g->flash = g->weather[STORM];
        g->flash_wait = 4 + (float)(h >> 32 & 0xffff) / 65536 * 8;
    }
}

/* Where the sun stands and which colors that gives to the sky and to all light. The sun is
 * up from 6:00 to 18:30, and the moon always stands on the opposite side. */
static void light_of_day(ClGL *g, float hour) {
    GlFrame *f = &g->frame;
    /* Small steps, so the edges of shadows do not crawl in every frame. */
    hour = floorf(fmodf(hour + 24, 24) * 150) / 150;
    bool day = hour >= 6 && hour < 18.5f;
    float arc = day ? (hour - 6) / 12.5f : 1 + fmodf(hour - 18.5f + 24, 24) / 11.5f;
    OgF3 sun = f3_norm(f3(cosf(arc * PI_F) * .85f, sinf(arc * PI_F) * .84f, -.42f));
    OgF3 moon = f3_mul(sun, -1);
    if (moon.y > 0) moon = f3_norm(f3(moon.x, moon.y + .10f, moon.z));
    const float *w = g->weather;
    float night = OG_CLAMP((.05f - sun.y) / .24f, 0.0f, 1.0f);
    float low = (sun.y - .04f) / .17f, dusk = expf(-low * low);

    OgF3 zenith = f3_mix(f3_mix(linear(.22f, .47f, .83f), linear(.20f, .31f, .55f), dusk * .85f),
                         linear(.035f, .05f, .12f), night);
    OgF3 horizon = f3_mix(f3_mix(linear(.72f, .84f, .95f), linear(.88f, .70f, .60f), dusk * .9f),
                          linear(.09f, .12f, .21f), night);
    OgF3 shine = f3_mix(linear(1, .95f, .86f), linear(1, .60f, .28f), dusk);
    float over = OG_CLAMP(w[CLOUDS] * 1.25f - .3f, 0.0f, 1.0f);
    zenith = f3_mix(zenith, f3_mix(linear(.50f, .56f, .63f), linear(.05f, .065f, .10f), night), over * .85f);
    horizon = f3_mix(horizon, f3_mix(linear(.70f, .74f, .78f), linear(.09f, .11f, .16f), night), over * .85f);
    zenith = f3_mul(zenith, 1 - .55f * w[STORM]);
    horizon = f3_mul(horizon, 1 - .45f * w[STORM]);
    horizon = f3_mix(horizon, f3_mix(linear(.86f, .89f, .93f), linear(.16f, .19f, .27f), night), w[SNOW] * .6f);
    horizon = f3_mix(horizon, linear(.97f, .85f, .66f), w[HEAT] * .4f * (1 - night));

    bool moonlit = sun.y <= 0;
    OgF3 lit = moonlit ? moon : sun;
    float strength = moonlit ? .16f * smooth(0, .22f, moon.y) : 1.55f * smooth(0, .14f, sun.y);
    strength *= 1 - .93f * over;
    /* A light that stands very low would cast endless shadows. */
    lit = f3_norm(f3(lit.x, OG_MAX(lit.y, .10f), lit.z));
    store(f->lit, lit, strength);
    store(f->lit_color, f3_mul(moonlit ? linear(.70f, .80f, 1) : shine, strength), 1);
    store(f->sun, sun, smooth(-.12f, .03f, sun.y));
    store(f->moon, moon, smooth(-.02f, .12f, moon.y) * smooth(.3f, .9f, night));
    store(f->sun_color, shine, 1);
    store(f->zenith, zenith, 1);
    store(f->horizon, horizon, 1);
    /* The light of the whole sky. In the evening it is less colorful than the sky itself. */
    OgF3 ambient = f3_mix(zenith, horizon, .45f - .15f * dusk);
    float gray = f3_dot(ambient, f3(.2126f, .7152f, .0722f));
    ambient = f3_mix(ambient, f3(gray * .92f, gray, gray * 1.16f), .55f + .15f * dusk);
    ambient = f3_add(ambient, f3(.004f, .006f, .011f));
    ambient = f3_add(ambient, f3_mul(f3(.14f, .17f, .27f), g->flash));
    store(f->ambient, ambient, 1);
    set4(f->weather, w[CLOUDS], w[RAIN], w[SNOW], w[WET]);
    set4(f->sky, night, dusk, g->flash, w[STORM]);
    bool under = g->camera.position.y < 0;
    set4(f->mood, (float)g->clock, w[WIND], w[HEAT] * (1 - night), under ? 1.0f : 0.0f);
    set4(f->fog, og_gl_quality(g->quality)->landscape, w[HAZE], og_gl_quality(g->quality)->detail,
         .82f + .84f * night + over * (.30f + .60f * night));
    set4(f->drift, (float)g->cloud_drift[0], (float)g->cloud_drift[1],
         (float)g->rain_drift[0], (float)g->rain_drift[1]);
    OgVec3 at = g->camera.position;
    set4(f->city, (float)(at.x - og_city_center_axis(at.x)), (float)(at.z - og_city_center_axis(at.z)), 0, 0);
}

/* ---------- The list of what is drawn ---------- */

/* Keep the nearest lights, sorted by distance, and one more than will be used. */
static void add_light(ClGL *g, GlLight light, float distance) {
    int limit = og_gl_quality(g->quality)->lights + 1;
    if (g->light_count == limit && distance >= g->light_distance[limit - 1]) return;
    int i = g->light_count < limit ? g->light_count++ : limit - 1;
    for (; i > 0 && g->light_distance[i - 1] > distance; i--) {
        g->lights[i] = g->lights[i - 1];
        g->light_distance[i] = g->light_distance[i - 1];
    }
    g->lights[i] = light;
    g->light_distance[i] = distance;
}

static void add_lights(ClGL *g, const GlDraw *d) {
    float on = OG_MAX(smooth(.08f, .40f, g->frame.sky[0]), .5f * g->weather[STORM]);
    for (int i = 0; i < d->mesh->light_count; i++) {
        GlLight l = d->mesh->lights[i];
        if (l.kind != GL_LIGHT_ROOM && on <= 0) continue;
        float power = l.kind == GL_LIGHT_ROOM ? 1 : on;
        float x = l.x, dx = l.dx;
        l.x = x * d->cosine + l.z * d->sine + d->x;
        l.z = l.z * d->cosine - x * d->sine + d->z;
        l.y += d->y;
        l.dx = dx * d->cosine + l.dz * d->sine;
        l.dz = l.dz * d->cosine - dx * d->sine;
        l.r *= power; l.g *= power; l.b *= power;
        float ahead = l.x * g->forward[0] + l.y * g->forward[1] + l.z * g->forward[2];
        float distance = sqrtf(l.x * l.x + l.y * l.y + l.z * l.z);
        if (distance < 150 && ahead > -l.radius) add_light(g, l, distance);
    }
}

void cl_gl_mesh(ClRenderer *r, const ClMesh *m, OgVec3 offset, float yaw, const ClMaterials *materials,
                bool water, bool chunk) {
    ClGL *g = r->gpu;
    /* The first call brings the whole mesh. Only previews come with the water. */
    if (!g->drawing || (water && materials == g->materials)) return;
    if (chunk) {
        int32_t x = og_chunk_of(offset.x + 8) - g->loaded_x, z = og_chunk_of(offset.z + 8) - g->loaded_z;
        if (x >= 0 && x < GL_LOADED && z >= 0 && z < GL_LOADED) g->loaded_map[z * GL_LOADED + x] = 255;
    }
    const GlMesh *mesh = og_gl_mesh(g, m);
    if (!mesh) return;
    if (g->draw_count == g->draw_capacity) {
        uint32_t capacity = g->draw_capacity ? g->draw_capacity * 2 : 512;
        GlDraw *p = og_realloc(g->draws, capacity * sizeof(*p));
        if (!p) return;
        g->draws = p;
        g->draw_capacity = capacity;
    }
    GlDraw *d = &g->draws[g->draw_count++];
    *d = (GlDraw){.mesh = mesh, .x = (float)(offset.x - g->camera.position.x),
                  .y = (float)(offset.y - g->camera.position.y), .z = (float)(offset.z - g->camera.position.z),
                  .sine = sinf(yaw), .cosine = cosf(yaw), .opacity = 1, .chunk = chunk};
    if (materials != g->materials) d->opacity = (float)materials->items[m->tris[0].material].opacity / 255;
    const float at[3] = {d->x, d->y, d->z};
    float turned = 0;
    if (yaw != 0) {
        float x = OG_MAX(fabsf(m->min[0]), fabsf(m->max[0])), z = OG_MAX(fabsf(m->min[2]), fabsf(m->max[2]));
        turned = sqrtf(x * x + z * z);
    }
    for (int k = 0; k < 3; k++) {
        d->lo[k] = at[k] + (turned > 0 && k != 1 ? -turned : m->min[k]);
        d->hi[k] = at[k] + (turned > 0 && k != 1 ? turned : m->max[k]);
        float outside = OG_MAX(OG_MAX(d->lo[k], -d->hi[k]), 0.0f);
        d->distance += outside * outside;
    }
    add_lights(g, d);
}

/* The sides of what the camera sees: left, right, bottom, top, and near. */
typedef struct { float side[5][4]; } Planes;

static Planes find_planes(const OgMat4 *m) {
    Planes planes;
    for (int k = 0; k < 4; k++) {
        float w = m->m[k * 4 + 3];
        planes.side[0][k] = w + m->m[k * 4];
        planes.side[1][k] = w - m->m[k * 4];
        planes.side[2][k] = w + m->m[k * 4 + 1];
        planes.side[3][k] = w - m->m[k * 4 + 1];
        planes.side[4][k] = w + m->m[k * 4 + 2];
    }
    return planes;
}

static bool in_view(const Planes *planes, const GlDraw *d) {
    for (int i = 0; i < 5; i++) {
        const float *p = planes->side[i];
        float most = p[3];
        for (int k = 0; k < 3; k++) most += p[k] * (p[k] > 0 ? d->hi[k] : d->lo[k]);
        if (most < 0) return false;
    }
    return true;
}

static void place_mesh(ClGL *g, const GlProgram *p, const GlDraw *d, float w) {
    g->gl.glUniform4f(p->place, d->x, d->y, d->z, w);
    g->gl.glUniform2f(p->turn, d->sine, d->cosine);
    g->gl.glBindVertexArray(d->mesh->vao);
}

static void draw(ClGL *g, uint32_t first, uint32_t count) {
    if (count) g->gl.glDrawArrays(GL_TRIANGLES, (GLint)first, (GLsizei)count);
}

static void draw_whole(ClGL *g, const GlProgram *p) {
    g->gl.glUseProgram(p->id);
    g->gl.glBindVertexArray(g->empty);
    g->gl.glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void send_frame(ClGL *g, const GlFrame *f) {
    g->gl.glBindBuffer(GL_UNIFORM_BUFFER, g->block);
    g->gl.glBufferData(GL_UNIFORM_BUFFER, sizeof(*f), f, GL_STREAM_DRAW);
    g->gl.glBindBufferBase(GL_UNIFORM_BUFFER, 0, g->block);
}

/* ---------- Shadows ---------- */

/* A view without perspective: x, y and z are its center along the three directions. */
static OgMat4 straight_view(OgF3 right, OgF3 up, OgF3 back, float x, float y, float z, float radius, float depth) {
    OgMat4 m = {{right.x / radius, up.x / radius, -back.x / depth, 0,
                 right.y / radius, up.y / radius, -back.y / depth, 0,
                 right.z / radius, up.z / radius, -back.z / depth, 0,
                 -x / radius, -y / radius, z / depth, 1}};
    return m;
}

static float extent(OgF3 axis, const GlDraw *d) {
    return (fabsf(axis.x) * (d->hi[0] - d->lo[0]) + fabsf(axis.y) * (d->hi[1] - d->lo[1]) +
            fabsf(axis.z) * (d->hi[2] - d->lo[2])) * .5f;
}

static float middle(OgF3 axis, const GlDraw *d) {
    return (axis.x * (d->hi[0] + d->lo[0]) + axis.y * (d->hi[1] + d->lo[1]) + axis.z * (d->hi[2] + d->lo[2])) * .5f;
}

static void begin_shadow(ClGL *g, GLuint frame, int size, const OgMat4 *into) {
    const OgGL *gl = &g->gl;
    gl->glBindFramebuffer(GL_FRAMEBUFFER, frame);
    gl->glViewport(0, 0, size, size);
    gl->glClear(GL_DEPTH_BUFFER_BIT);
    gl->glUseProgram(g->program.shadow.id);
    gl->glUniformMatrix4fv(g->program.shadow.a, 1, GL_FALSE, into->m);
}

/* The shadows of the sun or the moon: a fine picture for near places, coarser ones for
 * more distant ones. They only move in whole pixels, so their edges stay calm. */
static void cast_sun(ClGL *g) {
    const GlQuality *q = og_gl_quality(g->quality);
    static const float radii[GL_CASCADES][GL_CASCADES] = {{48}, {24, 95}, {19, 60, 180}};
    GlFrame *f = &g->frame;
    int count = q->cascades;
    f->counts[1] = 0;
    if (f->lit[3] <= .001f) return;
    OgF3 back = f3(f->lit[0], f->lit[1], f->lit[2]);
    OgF3 right = f3_norm(f3_cross(f3(0, 0, 1), back)), up = f3_cross(back, right);
    OgVec3 c = g->camera.position;
    float cp = sqrtf(g->forward[0] * g->forward[0] + g->forward[2] * g->forward[2]);
    for (int i = 0; i < count; i++) {
        float radius = radii[count - 1][i], texel = 2 * radius / (float)g->shadows.size;
        OgF3 center = f3(g->forward[0] * radius * .6f, 0, g->forward[2] * radius * .6f);
        center = f3_mul(center, cp > .2f ? 1.0f : 0.0f);
        double wx = right.x * c.x + right.y * c.y + right.z * c.z, wy = up.x * c.x + up.y * c.y + up.z * c.z;
        float x = (float)(floor((wx + f3_dot(right, center)) / texel) * texel - wx);
        float y = (float)(floor((wy + f3_dot(up, center)) / texel) * texel - wy);
        float z = f3_dot(back, center), depth = radius + 90;
        f->cascade[i] = straight_view(right, up, back, x, y, z, radius, depth);
        f->texel[i] = texel;
        begin_shadow(g, g->shadows.frames[i], g->shadows.size, &f->cascade[i]);
        for (uint32_t k = 0; k < g->draw_count; k++) {
            const GlDraw *d = &g->draws[k];
            if (d->opacity < 1 || fabsf(middle(right, d) - x) > radius + extent(right, d) ||
                fabsf(middle(up, d) - y) > radius + extent(up, d) ||
                middle(back, d) - z < -depth - extent(back, d)) continue;
            place_mesh(g, &g->program.shadow, d, 0);
            draw(g, 0, d->mesh->solid + (i == 0 && d->distance < 30 * 30 ? d->mesh->detail : 0));
        }
        f->counts[1]++;
    }
}

static void cast_lamps(ClGL *g) {
    GlFrame *f = &g->frame;
    for (int i = 0; i < (int)f->counts[2]; i++) {
        const GlLight *l = &f->light[i];
        const float right[3] = {1, 0, 0}, up[3] = {0, 0, -1}, down[3] = {0, -1, 0};
        f->lamp[i] = m4_mul(m4_perspective(122, 1, .6f, LAMP_REACH),
                            m4_view_basis(right, up, down, f3(l->x, l->y, l->z)));
        begin_shadow(g, g->lamps.frames[i], g->lamps.size, &f->lamp[i]);
        for (uint32_t k = 0; k < g->draw_count; k++) {
            const GlDraw *d = &g->draws[k];
            if (d->opacity < 1 || d->lo[0] > l->x + l->radius || d->hi[0] < l->x - l->radius ||
                d->lo[2] > l->z + l->radius || d->hi[2] < l->z - l->radius || d->lo[1] > l->y) continue;
            place_mesh(g, &g->program.shadow, d, 0);
            draw(g, 0, d->mesh->solid);
        }
    }
}

/* The view from the sky shows what lies under a roof: no rain falls there, and it is
 * darker. It is only drawn again when another chunk was loaded or the player has moved on. */
static void look_from_above(ClGL *g) {
    GlFrame *f = &g->frame;
    double x = floor(g->camera.position.x / 16 + .5) * 16, z = floor(g->camera.position.z / 16 + .5) * 16;
    float cx = (float)(x - g->camera.position.x), cz = (float)(z - g->camera.position.z);
    float height = (float)(OG_CITY_GROUND + 40 - g->camera.position.y);
    f->above = straight_view(f3(1, 0, 0), f3(0, 0, -1), f3(0, 1, 0), cx, -cz, height, ABOVE_RADIUS, 160);
    uint64_t key = og_mix64((uint64_t)(int64_t)x * 31 ^ (uint64_t)(int64_t)z);
    uint32_t count = 0;
    for (uint32_t i = 0; i < g->draw_count; i++) {
        const GlDraw *d = &g->draws[i];
        if (!d->chunk || d->lo[0] > cx + ABOVE_RADIUS || d->hi[0] < cx - ABOVE_RADIUS ||
            d->lo[2] > cz + ABOVE_RADIUS || d->hi[2] < cz - ABOVE_RADIUS) continue;
        key += og_mix64(d->mesh->id);
        count++;
    }
    f->texel[3] = count > 0 ? 1.0f : 0.0f;
    if (!count || key == g->above_key) return;
    g->above_key = key;
    begin_shadow(g, g->above.frames[0], g->above.size, &f->above);
    for (uint32_t i = 0; i < g->draw_count; i++) {
        const GlDraw *d = &g->draws[i];
        if (!d->chunk || d->lo[0] > cx + ABOVE_RADIUS || d->hi[0] < cx - ABOVE_RADIUS ||
            d->lo[2] > cz + ABOVE_RADIUS || d->hi[2] < cz - ABOVE_RADIUS) continue;
        place_mesh(g, &g->program.shadow, d, 0);
        draw(g, 0, d->mesh->solid);
    }
}

/* Choose the lights. Those at the edge of the selection are weak, so none appears suddenly. */
static void choose_lights(ClGL *g) {
    const GlQuality *q = og_gl_quality(g->quality);
    GlFrame *f = &g->frame;
    int count = OG_MIN(g->light_count, q->lights), shaded = 0;
    float end = g->light_count > q->lights ? g->light_distance[q->lights] : 150;
    for (int i = 0; i < count; i++) {
        float power = OG_CLAMP((end - g->light_distance[i]) / (end * .2f), 0.0f, 1.0f);
        g->lights[i].r *= power; g->lights[i].g *= power; g->lights[i].b *= power;
    }
    for (int pass = 0, at = 0; pass < 2; pass++) for (int i = 0; i < count; i++) {
        bool first = g->lights[i].kind == GL_LIGHT_LAMP && g->light_distance[i] < 60 && shaded < q->lamp_shadows;
        if (pass == 0 && first) { f->light[at++] = g->lights[i]; g->lights[i].radius = -1; shaded++; }
        else if (pass == 1 && g->lights[i].radius > 0) f->light[at++] = g->lights[i];
    }
    set4(f->counts, (float)count, 0, (float)shaded, (float)q->shadow_taps);
}

/* ---------- Passes ---------- */

static int nearer(const void *a, const void *b) {
    float x = ((const GlDraw *)a)->distance, y = ((const GlDraw *)b)->distance;
    return (x > y) - (x < y);
}

static void draw_landscape(ClGL *g, const GlProgram *p, const GlLandscape *part, float w) {
    if (!part->count) return;
    g->gl.glUseProgram(p->id);
    g->gl.glUniform4f(p->place, (float)(g->landscape_x - g->camera.position.x), (float)-g->camera.position.y,
                      (float)(g->landscape_z - g->camera.position.z), w);
    g->gl.glBindVertexArray(part->vao);
    draw(g, 0, part->count);
}

/* Everything solid, from near to far, and then the sky where nothing else is. */
static void draw_world(ClGL *g, ClRenderer *r, const OgMat4 *view, bool mirrored) {
    const OgGL *gl = &g->gl;
    Planes planes = find_planes(view);
    float detail = og_gl_quality(g->quality)->detail;
    gl->glEnable(GL_CULL_FACE);
    gl->glUseProgram(g->program.world.id);
    for (uint32_t i = 0; i < g->draw_count; i++) {
        const GlDraw *d = &g->draws[i];
        bool shown = d->opacity >= 1 && in_view(&planes, d) && !(mirrored && d->hi[1] + g->frame.camera[1] < 0);
        if (!mirrored) shown ? r->stats.chunks_visible++ : r->stats.chunks_culled++;
        if (!shown) continue;
        uint32_t count = d->mesh->solid;
        if (!mirrored && d->distance < detail * detail) count += d->mesh->detail;
        place_mesh(g, &g->program.world, d, d->mesh->car ? 1.0f : 0.0f);
        draw(g, 0, count);
        if (!mirrored) r->stats.drawn += count / 3;
    }
    draw_landscape(g, &g->program.landscape, &g->land, 0);
    gl->glDisable(GL_CULL_FACE);
    gl->glDepthMask(GL_FALSE);
    draw_whole(g, &g->program.sky);
    gl->glDepthMask(GL_TRUE);
}

/* The camera below the surface sees what the water reflects. */
static void draw_mirror(ClGL *g, ClRenderer *r) {
    const OgGL *gl = &g->gl;
    GlFrame f = g->frame;
    float sy = sinf(g->camera.yaw), cy = cosf(g->camera.yaw), sp = -sinf(g->camera.pitch), cp = cosf(g->camera.pitch);
    const float right[3] = {-cy, 0, sy}, up[3] = {-sy * sp, cp, -cy * sp}, forward[3] = {sy * cp, sp, cy * cp};
    float below = (float)(-2 * g->camera.position.y);
    f.view = g->frame.mirror = m4_mul(g->projection, m4_view_basis(right, up, forward, f3(0, below, 0)));
    m4_invert(&f.view, &f.inverse);
    set4(f.eye, 0, below, 0, 1);
    f.counts[3] = 1;
    send_frame(g, &f);
    into_target(gl, &g->mirror);
    gl->glClear(GL_DEPTH_BUFFER_BIT);
    gl->glEnable(GL_CLIP_DISTANCE0);
    draw_world(g, r, &f.view, true);
    gl->glDisable(GL_CLIP_DISTANCE0);
}

static bool any_water(const ClGL *g) {
    if (g->sea.count) return true;
    for (uint32_t i = 0; i < g->draw_count; i++)
        if (g->draws[i].mesh->water && g->draws[i].opacity >= 1) return true;
    return false;
}

static void draw_water(ClGL *g, const OgMat4 *view, bool mirror, bool known) {
    const OgGL *gl = &g->gl;
    const GlProgram *p = &g->program.water;
    Planes planes = find_planes(view);
    int slot = (int)(g->number % GL_QUERIES);
    if (g->looking[slot]) {
        GLuint seen = 1;
        gl->glGetQueryObjectuiv(g->sights[slot], GL_QUERY_RESULT, &seen);
        g->water_seen = seen ? 0 : g->water_seen + 1;
    }
    gl->glUseProgram(p->id);
    gl->glUniform1f(p->a, mirror);
    gl->glUniform1f(p->b, known);
    use_texture(gl, GL_UNIT_MIRROR, GL_TEXTURE_2D, g->mirror.color);
    use_texture(gl, GL_UNIT_SCENE, GL_TEXTURE_2D, g->resolved.color);
    use_texture(gl, GL_UNIT_DEPTH, GL_TEXTURE_2D, g->resolved.depth);
    gl->glBeginQuery(GL_ANY_SAMPLES_PASSED, g->sights[slot]);
    gl->glUniform2f(p->turn, 1, 0);
    draw_landscape(g, p, &g->sea, GL_FAR_UNITS);
    gl->glUniform2f(p->turn, 0, 0);
    for (uint32_t i = 0; i < g->draw_count; i++) {
        const GlDraw *d = &g->draws[i];
        if (!d->mesh->water || d->opacity < 1 || !in_view(&planes, d)) continue;
        gl->glUniform4f(p->place, d->x, d->y, d->z, GL_UNITS);
        gl->glBindVertexArray(d->mesh->vao);
        draw(g, d->mesh->solid + d->mesh->detail, d->mesh->water);
    }
    gl->glEndQuery(GL_ANY_SAMPLES_PASSED);
    g->looking[slot] = true;
}

/* What shows where something would be built is drawn like solid things, but the shader mixes
 * its color with the scene behind it. So overlapping parts look like one. Each triangle is
 * there for both directions, and only the side that faces the camera counts. */
static void draw_previews(ClGL *g) {
    const OgGL *gl = &g->gl;
    bool any = false;
    for (uint32_t i = 0; i < g->draw_count && !any; i++) any = g->draws[i].opacity < 1;
    if (!any) return;
    copy_target(gl, &g->scene, &g->resolved);
    into_target(gl, &g->scene);
    use_texture(gl, GL_UNIT_SCENE, GL_TEXTURE_2D, g->resolved.color);
    gl->glEnable(GL_CULL_FACE);
    gl->glUseProgram(g->program.world.id);
    for (uint32_t i = 0; i < g->draw_count; i++) {
        const GlDraw *d = &g->draws[i];
        if (d->opacity >= 1) continue;
        place_mesh(g, &g->program.world, d, -OG_MAX(d->opacity, .02f));
        draw(g, 0, d->mesh->solid + d->mesh->detail + d->mesh->water);
    }
    gl->glDisable(GL_CULL_FACE);
}

static void draw_weather(ClGL *g) {
    const OgGL *gl = &g->gl;
    const GlFrame *f = &g->frame;
    gl->glBindVertexArray(g->empty);
    if (f->sky[2] > .02f) {
        gl->glBlendFunc(GL_ONE, GL_ONE);
        gl->glUseProgram(g->program.lightning.id);
        gl->glUniform4f(g->program.lightning.place, cosf(g->bolt[0]), 0, sinf(g->bolt[0]), g->bolt[1]);
        gl->glDrawArrays(GL_TRIANGLE_STRIP, 0, 50);
        gl->glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    float most = OG_MAX(f->weather[1], f->weather[2]);
    if (most > .03f && f->mood[3] < .5f) {
        gl->glUseProgram(g->program.particles.id);
        gl->glUniform4f(g->program.particles.place, g->right[0], g->right[1], g->right[2],
                        f->weather[2] > f->weather[1] ? 1.0f : 0.0f);
        gl->glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4,
                                  (GLsizei)((float)og_gl_quality(g->quality)->particles * most));
    }
}

/* From the finished scene to colors on the screen. */
static void finish_picture(ClGL *g) {
    const OgGL *gl = &g->gl;
    const GlQuality *q = og_gl_quality(g->quality);
    const GlFrame *f = &g->frame;
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDepthMask(GL_FALSE);
    use_texture(gl, GL_UNIT_SCENE, GL_TEXTURE_2D, g->resolved.color);
    use_texture(gl, GL_UNIT_DEPTH, GL_TEXTURE_2D, g->resolved.depth);
    bool occlusion = q->occlusion && f->mood[3] < .5f;
    if (occlusion) {
        const GlProgram *p = &g->program.occlusion;
        into_target(gl, &g->occlusion);
        gl->glUseProgram(p->id);
        gl->glUniform1f(p->a, (float)q->occlusion);
        gl->glUniform1f(p->b, (float)g->resolved.height * .5f * g->projection.m[5]);
        draw_whole(g, p);
        into_target(gl, &g->smooth);
        use_texture(gl, GL_UNIT_PICTURE, GL_TEXTURE_2D, g->occlusion.color);
        draw_whole(g, &g->program.smooth);
    }
    use_texture(gl, GL_UNIT_OCCLUSION, GL_TEXTURE_2D, g->smooth.color);
    into_target(gl, &g->glow[0]);
    draw_whole(g, &g->program.bright);
    for (int i = 1; i < q->glows; i++) {
        into_target(gl, &g->glow[i]);
        use_texture(gl, GL_UNIT_PICTURE, GL_TEXTURE_2D, g->glow[i - 1].color);
        draw_whole(g, &g->program.down);
    }
    gl->glEnable(GL_BLEND);
    gl->glBlendFunc(GL_ONE, GL_ONE);
    for (int i = q->glows - 2; i >= 0; i--) {
        into_target(gl, &g->glow[i]);
        use_texture(gl, GL_UNIT_PICTURE, GL_TEXTURE_2D, g->glow[i + 1].color);
        draw_whole(g, &g->program.up);
    }
    gl->glDisable(GL_BLEND);
    use_texture(gl, GL_UNIT_GLOW, GL_TEXTURE_2D, g->glow[0].color);

    float sun[3] = {f->sun[0], f->sun[1], f->sun[2]}, at[3] = {0}, beams = 0;
    float ahead = sun[0] * g->forward[0] + sun[1] * g->forward[1] + sun[2] * g->forward[2];
    if (q->rays && ahead > .2f && f->mood[3] < .5f) {
        for (int k = 0; k < 3; k++) sun[k] *= 100;
        m4_transform_point(&f->view, sun, at);
        beams = smooth(.2f, .7f, ahead) * f->sun[3] * (1 - .8f * f->weather[0]);
    }
    into_target(gl, &g->tone);
    gl->glUseProgram(g->program.tone.id);
    gl->glUniform4f(g->program.tone.place, at[0] * .5f + .5f, at[1] * .5f + .5f, beams, occlusion);
    draw_whole(g, &g->program.tone);

    gl->glBindFramebuffer(GL_FRAMEBUFFER, g->out);
    gl->glViewport(0, 0, g->out_width, g->out_height);
    use_texture(gl, GL_UNIT_PICTURE, GL_TEXTURE_2D, g->tone.color);
    draw_whole(g, &g->program.finish);
    gl->glDepthMask(GL_TRUE);
    gl->glEnable(GL_DEPTH_TEST);
}

/* ---------- A frame ---------- */

/* Common beginning of a frame of the game and of the menu. */
static bool begin_frame(ClRenderer *r, double time) {
    ClGL *g = r->gpu;
    const OgGL *gl = &g->gl;
    g->drawing = false;
    if (g->failed || !og_window_gl_make_current(g->window)) { g->failed = true; return false; }
    g->number++;
    double dt = g->last > 0 ? OG_CLAMP(time - g->last, 0.0, .25) : 0;
    g->last = time;
    g->clock = fmod(g->clock + dt, 3600);
    g->quality = r->quality;
    og_window_size(g->window, &g->width, &g->height);
    g->width = OG_MAX(g->width, 1);
    g->height = OG_MAX(g->height, 1);
    g->out = 0;
    g->out_width = g->width;
    g->out_height = g->height;
    if (r->copy) {
        if (!make_target(g, &g->copy, r->width, r->height, 1, GL_RGBA8, 0)) { g->failed = true; return false; }
        g->out = g->copy.frame;
        g->out_width = r->width;
        g->out_height = r->height;
    }
    int slot = (int)(g->number % GL_QUERIES);
    if (g->timing[slot]) {
        uint64_t ns = 0;
        gl->glGetQueryObjectui64v(g->timers[slot], GL_QUERY_RESULT, &ns);
        /* A driver without a graphics card may count the first frame from the start of the computer. */
        float ms = OG_MIN((float)ns / 1e6f, 1000);
        r->gpu_ms = r->gpu_ms > 0 ? r->gpu_ms + (ms - r->gpu_ms) * .15f : ms;
    }
    gl->glBeginQuery(GL_TIME_ELAPSED, g->timers[slot]);
    g->timing[slot] = true;
    og_gl_textures_start(g);
    return true;
}

void cl_gl_begin(ClRenderer *r, const ClCamera *camera, double time) {
    ClGL *g = r->gpu;
    double before = g->last;
    if (!begin_frame(r, time)) return;
    if (!make_targets(g, r->dynamic_scale) || !og_gl_textures_ready(g, !g->albedo)) {
        g->failed = true;
        return;
    }
    og_gl_forget_meshes(g);
    const GlQuality *q = og_gl_quality(g->quality);
    memset(&g->frame, 0, sizeof(g->frame));
    g->camera = *camera;
    memcpy(g->right, r->right, sizeof(g->right));
    memcpy(g->up, r->up, sizeof(g->up));
    memcpy(g->forward, r->forward, sizeof(g->forward));
    change_weather(g, r->weather, before > 0 ? (float)OG_CLAMP(time - before, 0.0, .25) : 0);
    light_of_day(g, r->hour);
    if (r->seed) og_gl_landscape(g, r->seed, camera->position, q->landscape);

    GlFrame *f = &g->frame;
    float far_plane = q->landscape * 1.5f, fov = OG_CLAMP(camera->fov, 40.0f, 120.0f);
    g->projection = m4_perspective(fov, (float)g->width / (float)g->height, NEAR_PLANE, far_plane);
    f->view = m4_mul(g->projection, m4_view_basis(g->right, g->up, g->forward, f3(0, 0, 0)));
    m4_invert(&f->view, &f->inverse);
    f->mirror = f->view;
    set4(f->camera, (float)(camera->position.x - floor(camera->position.x / 1024) * 1024), (float)camera->position.y,
         (float)(camera->position.z - floor(camera->position.z / 1024) * 1024), far_plane);
    g->loaded_x = og_chunk_of(camera->position.x) - GL_LOADED / 2;
    g->loaded_z = og_chunk_of(camera->position.z) - GL_LOADED / 2;
    memset(g->loaded_map, 0, sizeof(g->loaded_map));
    set4(f->screen, 1 / (float)g->scene.width, 1 / (float)g->scene.height,
         (float)(og_chunk_of(g->landscape_x) - g->loaded_x), (float)(og_chunk_of(g->landscape_z) - g->loaded_z));
    g->draw_count = 0;
    g->light_count = 0;
    g->drawing = true;
}

void cl_gl_end(ClRenderer *r) {
    ClGL *g = r->gpu;
    const OgGL *gl = &g->gl;
    if (!g->drawing) return;
    g->drawing = false;
    const GlQuality *q = og_gl_quality(g->quality);
    GlFrame *f = &g->frame;
    if (g->draw_count) qsort(g->draws, g->draw_count, sizeof(*g->draws), nearer);
    choose_lights(g);
    gl->glBindTexture(GL_TEXTURE_2D, g->loaded);
    gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GL_LOADED, GL_LOADED, GL_RED, GL_UNSIGNED_BYTE, g->loaded_map);
    use_texture(gl, GL_UNIT_ALBEDO, GL_TEXTURE_2D_ARRAY, g->albedo);
    use_texture(gl, GL_UNIT_SURFACE, GL_TEXTURE_2D_ARRAY, g->surface);
    use_texture(gl, GL_UNIT_NOISE, GL_TEXTURE_2D, g->noise);
    use_texture(gl, GL_UNIT_LOADED, GL_TEXTURE_2D, g->loaded);
    use_texture(gl, GL_UNIT_SCENE, GL_TEXTURE_2D, g->resolved.color);
    use_texture(gl, GL_UNIT_SHADOWS, GL_TEXTURE_2D_ARRAY, g->shadows.texture);
    use_texture(gl, GL_UNIT_LAMPS, GL_TEXTURE_2D_ARRAY, g->lamps.texture);
    use_texture(gl, GL_UNIT_ABOVE, GL_TEXTURE_2D_ARRAY, g->above.texture);

    /* Shadows. Things in front of a picture are pressed onto its edge instead of cut off. */
    send_frame(g, f);
    gl->glDisable(GL_CULL_FACE);
    gl->glEnable(GL_DEPTH_CLAMP);
    gl->glEnable(GL_POLYGON_OFFSET_FILL);
    gl->glPolygonOffset(1.5f, 2);
    look_from_above(g);
    cast_sun(g);
    gl->glDisable(GL_DEPTH_CLAMP);
    cast_lamps(g);
    gl->glDisable(GL_POLYGON_OFFSET_FILL);

    /* The best water costs a second view of the world, so only while some can be seen. */
    bool water = any_water(g), rich = water && g->water_seen < 8;
    bool mirror = rich && q->mirror > 0 && g->camera.position.y > .1;
    if (mirror) draw_mirror(g, r);
    send_frame(g, f);
    into_target(gl, &g->scene);
    gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    draw_world(g, r, &f->view, false);
    if (rich) {
        copy_target(gl, &g->scene, &g->resolved);
        into_target(gl, &g->scene);
    }
    gl->glEnable(GL_BLEND);
    gl->glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (water) draw_water(g, &f->view, mirror, rich);
    draw_previews(g);
    gl->glDepthMask(GL_FALSE);
    draw_weather(g);
    gl->glDepthMask(GL_TRUE);
    gl->glDisable(GL_BLEND);
    copy_target(gl, &g->scene, &g->resolved);
    finish_picture(g);
}

void cl_renderer_menu_backdrop(ClRenderer *r, double time) {
    if (!r->gpu || !begin_frame(r, time)) return;
    ClGL *g = r->gpu;
    const OgGL *gl = &g->gl;
    og_gl_textures_ready(g, false);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, g->out);
    gl->glViewport(0, 0, g->out_width, g->out_height);
    gl->glDisable(GL_DEPTH_TEST);
    gl->glUseProgram(g->program.menu.id);
    gl->glUniform1f(g->program.menu.a, (float)g->clock);
    gl->glUniform1f(g->program.menu.b, (float)g->out_width / (float)g->out_height);
    draw_whole(g, &g->program.menu);
    gl->glEnable(GL_DEPTH_TEST);
    g->weather_known = false; /* the next world starts with its own weather */
}

void cl_renderer_ui_begin(ClRenderer *r) {
    if (r->gpu && r->pixels) memset(r->pixels, 0, (size_t)r->width * (size_t)r->height * sizeof(*r->pixels));
}

/* Lay the interface over the picture. Its colors are already multiplied by their opacity. */
static void draw_interface(ClGL *g, const ClRenderer *r) {
    const OgGL *gl = &g->gl;
    if (!g->interface) gl->glGenTextures(1, &g->interface);
    gl->glBindTexture(GL_TEXTURE_2D, g->interface);
    if (g->interface_width != r->width || g->interface_height != r->height) {
        gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, r->width, r->height, 0, GL_BGRA, GL_UNSIGNED_BYTE, r->pixels);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        g->interface_width = r->width;
        g->interface_height = r->height;
    } else
        gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, r->width, r->height, GL_BGRA, GL_UNSIGNED_BYTE, r->pixels);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, g->out);
    gl->glViewport(0, 0, g->out_width, g->out_height);
    use_texture(gl, GL_UNIT_PICTURE, GL_TEXTURE_2D, g->interface);
    gl->glDisable(GL_DEPTH_TEST);
    gl->glEnable(GL_BLEND);
    gl->glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    draw_whole(g, &g->program.picture);
    gl->glDisable(GL_BLEND);
    gl->glEnable(GL_DEPTH_TEST);
}

/* Bring the finished picture into the memory of the game, with the top row first. */
static void read_picture(ClGL *g, ClRenderer *r) {
    const OgGL *gl = &g->gl;
    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, g->copy.frame);
    gl->glReadPixels(0, 0, r->width, r->height, GL_BGRA, GL_UNSIGNED_BYTE, r->pixels);
    for (int y = 0; y < r->height; y++) {
        uint32_t *row = r->pixels + (size_t)y * (size_t)r->width;
        uint32_t *other = r->pixels + (size_t)(r->height - 1 - y) * (size_t)r->width;
        for (int x = 0; x < r->width; x++) {
            uint32_t pixel = row[x] & 0xffffff;
            if (y < r->height / 2) { row[x] = other[x] & 0xffffff; other[x] = pixel; }
            else if (y * 2 + 1 == r->height) row[x] = pixel;
        }
    }
    gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    gl->glBlitFramebuffer(0, 0, r->width, r->height, 0, 0, g->width, g->height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
}

bool cl_renderer_present(ClRenderer *r) {
    ClGL *g = r->gpu;
    if (!g || g->failed) return false;
    draw_interface(g, r);
    if (r->copy && g->out) read_picture(g, r);
    g->gl.glEndQuery(GL_TIME_ELAPSED);
    /* Asking for errors makes the processor wait for the graphics card, so only sometimes. */
    for (int i = r->copy || g->number % 128 == 0 ? 16 : 0; i > 0; i--) {
        GLenum error = g->gl.glGetError();
        if (!error) break;
        g->errors++;
        if (error != GL_OUT_OF_MEMORY && error != GL_CONTEXT_LOST) continue;
        g->failed = true;
        return false;
    }
    og_window_gl_swap(g->window, r->width, r->height);
    return true;
}

/* Choose the size of the 3D picture so that the graphics card is ready in time. A sharp
 * picture is worth more than a rate above 60. */
bool cl_gl_dynamic(ClRenderer *r, int target_fps) {
    float budget = 850.0f / (float)OG_CLAMP(target_fps, 30, 60), ms = r->gpu_ms;
    int step = (int)lroundf(OG_CLAMP(r->dynamic_scale, .5f, 1.0f) * 10);
    if (ms <= 0) return false;
    if (step == 5 && ms > 25) return true;
    if (ms > budget) step = OG_MIN(step - 1, (int)((float)step * sqrtf(budget / ms)));
    else if (ms * (float)((step + 1) * (step + 1)) < budget * .85f * (float)(step * step)) step++;
    r->dynamic_scale = (float)OG_CLAMP(step, 5, 10) / 10;
    return false;
}

/* ---------- Beginning and end ---------- */

/* These draw with the processor, more slowly than the game's own renderer does. */
static bool is_software(const char *name) {
    static const char *const names[] = {"llvmpipe", "softpipe", "SWR", "SwiftShader", "GDI Generic",
                                        "Software Renderer", "Software Rasterizer", "Basic Render"};
    for (size_t i = 0; i < OG_ARRAY_LEN(names); i++) if (strstr(name, names[i])) return true;
    return false;
}

static bool start(ClGL *g) {
    if (!og_gl_load(&g->gl, g->window)) return false;
    if (is_software(g->gl.renderer_name) && !og_gl_allow_software) return false;
    const OgGL *gl = &g->gl;
    gl->glActiveTexture(GL_TEXTURE0 + GL_UNIT_COUNT);
    gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl->glGenVertexArrays(1, &g->empty);
    gl->glGenBuffers(1, &g->block);
    send_frame(g, &g->frame); /* All shaders have this block, and it must exist before the first drawing. */
    gl->glGenQueries(GL_QUERIES, g->timers);
    gl->glGenQueries(GL_QUERIES, g->sights);
    gl->glGenTextures(1, &g->loaded);
    gl->glBindTexture(GL_TEXTURE_2D, g->loaded);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, GL_LOADED, GL_LOADED, 0, GL_RED, GL_UNSIGNED_BYTE, g->loaded_map);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl->glDepthFunc(GL_LEQUAL);
    gl->glEnable(GL_DEPTH_TEST);
    gl->glCullFace(GL_BACK);
    if (!og_gl_build_programs(g) || !og_gl_noise(g)) return false;
    og_gl_textures_start(g);
    return gl->glGetError() == 0;
}

bool cl_renderer_attach_window(ClRenderer *r, struct OgWindow *window, const ClMaterials *materials) {
    if (r->gpu) return true;
    if (!og_window_gl_create(window)) return false;
    ClGL *g = og_calloc(1, sizeof(*g));
    if (!g) { og_window_gl_destroy(window); return false; }
    g->window = window;
    g->materials = materials;
    g->quality = r->quality;
    r->gpu = g;
    r->gpu_ms = 0;
    if (!start(g)) { cl_renderer_detach_window(r); return false; }
    og_copy(r->gpu_name, sizeof(r->gpu_name), g->gl.renderer_name);
    return true;
}

void cl_renderer_detach_window(ClRenderer *r) {
    ClGL *g = r->gpu;
    if (!g) return;
    const OgGL *gl = &g->gl;
    /* Without its functions nothing was created. */
    if (gl->glGetError && og_window_gl_make_current(g->window)) {
        GlTarget *targets[] = {&g->scene, &g->resolved, &g->mirror, &g->occlusion, &g->smooth, &g->tone, &g->copy};
        for (size_t i = 0; i < OG_ARRAY_LEN(targets); i++) free_target(gl, targets[i]);
        for (int i = 0; i < GL_GLOWS; i++) free_target(gl, &g->glow[i]);
        free_shadows(gl, &g->shadows);
        free_shadows(gl, &g->lamps);
        free_shadows(gl, &g->above);
        og_gl_free_landscape(g);
        og_gl_free_programs(g);
        gl->glDeleteQueries(GL_QUERIES, g->timers);
        gl->glDeleteQueries(GL_QUERIES, g->sights);
        gl->glDeleteBuffers(1, &g->block);
        gl->glDeleteVertexArrays(1, &g->empty);
    }
    og_gl_free_meshes(g);
    og_gl_free_textures(g);
    og_free(g->draws);
    og_window_gl_destroy(g->window);
    og_free(g);
    r->gpu = NULL;
    r->gpu_ms = 0;
    r->gpu_name[0] = 0;
}
