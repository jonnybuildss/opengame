/* The renderer that uses the graphics card. Pictures differ a little between drivers, so
 * this test looks for what must be true for all of them. Without OpenGL, for example on a
 * server without a display, it checks only what the processor computes. If OG_TEST_PICTURES
 * names a directory, every picture is also saved there. */
#include "../src/gameplay/app.h"
#include "../src/platform/internal.h"
#include "../src/rendering/building_render.h"
#include "../src/rendering/gl_internal.h"
#include "og/city.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(c) do { \
    checks++; \
    if (!(c)) { failures++; fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); } \
} while (0)

#define WIDTH 480
#define HEIGHT 270
#define NOON 12.25f

typedef struct { float r, g, b; } Color;

/* A place in the world. The height is above the ground, or above the water with level set. */
typedef struct {
    double x, z;
    float height, yaw, pitch, hour;
    int weather, quality;
    bool level;
} View;

static OgWorld world;
static ClAssets assets;
static OgWindow *window;
static ClRenderer r;
static struct { ClMesh mesh; int32_t x, z; } chunks[128];
static int chunk_count;
static double now;
static uint32_t kept[WIDTH * HEIGHT];

static const View street = {.x = 0, .z = -200, .height = 1.7f, .pitch = .05f, .hour = NOON, .quality = CL_QUALITY_HIGH};

/* ---------- Without a graphics card ---------- */

static void test_inverse(void) {
    uint64_t state = 7;
    float worst = 0;
    for (int n = 0; n < 20000; n++) {
        OgMat4 m, back;
        for (int i = 0; i < 16; i++) m.m[i] = (float)(og_mix64(++state) % 4001) / 1000 - 2;
        if (!m4_invert(&m, &back)) continue;
        float largest = 0;
        for (int i = 0; i < 16; i++) largest = OG_MAX(largest, fabsf(back.m[i]));
        if (largest > 20) continue;
        OgMat4 one = m4_mul(m, back);
        for (int i = 0; i < 16; i++) worst = OG_MAX(worst, fabsf(one.m[i] - (i % 5 == 0 ? 1.0f : 0.0f)));
    }
    CHECK(worst < 1e-3f);
    OgMat4 flat = {{1, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 1}}, unused;
    CHECK(!m4_invert(&flat, &unused));
}

/* Two surfaces in the same place flicker, because a graphics card cannot tell which one is
 * in front. For each triangle, this is the plane it lies in. */
typedef struct {
    int normal[3];
    int64_t distance;
    uint32_t triangle;
} Plane;

static int by_plane(const void *a, const void *b) {
    const Plane *p = a, *q = b;
    for (int k = 0; k < 3; k++) if (p->normal[k] != q->normal[k]) return p->normal[k] < q->normal[k] ? -1 : 1;
    if (p->distance != q->distance) return p->distance < q->distance ? -1 : 1;
    return p->triangle < q->triangle ? -1 : p->triangle > q->triangle;
}

/* The area that two triangles in a plane have in common: cut one along each side of the other. */
static double common_area(double p[3][2], double q[3][2]) {
    double shape[16][2], next[16][2];
    int n = 3;
    memcpy(shape, p, sizeof(double) * 6);
    double turn = (q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) - (q[1][1] - q[0][1]) * (q[2][0] - q[0][0]);
    for (int side = 0; side < 3 && n; side++) {
        const double *a = q[side], *b = q[(side + 1) % 3];
        double sx = turn > 0 ? b[0] - a[0] : a[0] - b[0], sy = turn > 0 ? b[1] - a[1] : a[1] - b[1];
        int m = 0;
        for (int i = 0; i < n; i++) {
            const double *u = shape[i], *v = shape[(i + 1) % n];
            double du = sx * (u[1] - a[1]) - sy * (u[0] - a[0]), dv = sx * (v[1] - a[1]) - sy * (v[0] - a[0]);
            if (du >= 0) { next[m][0] = u[0]; next[m++][1] = u[1]; }
            if ((du > 0 && dv < 0) || (du < 0 && dv > 0)) {
                next[m][0] = u[0] + (v[0] - u[0]) * du / (du - dv);
                next[m++][1] = u[1] + (v[1] - u[1]) * du / (du - dv);
            }
        }
        memcpy(shape, next, sizeof(double) * 2 * (size_t)m);
        n = m;
    }
    double area = 0;
    for (int i = 0; i < n; i++) {
        const double *u = shape[i], *v = shape[(i + 1) % n];
        area += u[0] * v[1] - u[1] * v[0];
    }
    return fabs(area) / 2;
}

static int64_t common_factor(int64_t a, int64_t b) {
    while (b) { int64_t rest = a % b; a = b; b = rest; }
    return a < 0 ? -a : a;
}

/* How many pairs of surfaces that look different lie in the same place and face the same way. */
static int same_place(const ClMesh *m, int32_t cx, int32_t cz) {
    Plane *planes = malloc(m->tri_count * sizeof(*planes));
    uint32_t n = 0;
    int found = 0;
    if (!planes) return 1;
    for (uint32_t i = 0; i < m->tri_count; i++) {
        int64_t v[3][3], normal[3];
        for (int k = 0; k < 3; k++) {
            const ClVertex *p = &m->vertices[m->tris[i].v[k]];
            v[k][0] = p->x; v[k][1] = p->y; v[k][2] = p->z;
        }
        for (int k = 0; k < 3; k++) {
            int a = (k + 1) % 3, b = (k + 2) % 3;
            normal[k] = (v[1][a] - v[0][a]) * (v[2][b] - v[0][b]) - (v[1][b] - v[0][b]) * (v[2][a] - v[0][a]);
        }
        int64_t factor = common_factor(common_factor(normal[0], normal[1]), normal[2]);
        if (!factor) continue;
        Plane *p = &planes[n++];
        *p = (Plane){.triangle = i};
        for (int k = 0; k < 3; k++) {
            p->normal[k] = (int)(normal[k] / factor);
            p->distance += normal[k] / factor * v[0][k];
        }
    }
    qsort(planes, n, sizeof(*planes), by_plane);
    for (uint32_t i = 0; i < n; i++) {
        const int *normal = planes[i].normal;
        int k = 0;
        for (int j = 1; j < 3; j++) if (abs(normal[j]) > abs(normal[k])) k = j;
        double slope = sqrt((double)normal[0] * normal[0] + (double)normal[1] * normal[1] +
                            (double)normal[2] * normal[2]) / abs(normal[k]);
        for (uint32_t j = i + 1; j < n && !memcmp(normal, planes[j].normal, sizeof(planes[j].normal)) &&
                                 planes[j].distance == planes[i].distance; j++) {
            const ClTri *s = &m->tris[planes[i].triangle], *t = &m->tris[planes[j].triangle];
            if (s->material == t->material && s->tint == t->tint) continue;
            double p[3][2], q[3][2];
            for (int c = 0; c < 3; c++) {
                const ClVertex *x = &m->vertices[s->v[c]], *y = &m->vertices[t->v[c]];
                const int16_t f[3] = {x->x, x->y, x->z}, h[3] = {y->x, y->y, y->z};
                p[c][0] = f[(k + 1) % 3]; p[c][1] = f[(k + 2) % 3];
                q[c][0] = h[(k + 1) % 3]; q[c][1] = h[(k + 2) % 3];
            }
            double area = common_area(p, q) * slope / (CL_MESH_UNITS * CL_MESH_UNITS);
            if (area < .002) continue;
            if (!found++) {
                const ClVertex *at = &m->vertices[t->v[0]];
                fprintf(stderr, "chunk %d %d: materials %d and %d share %.3f m2 at %.2f %.2f %.2f\n", (int)cx, (int)cz,
                        s->material, t->material, area, (double)at->x / CL_MESH_UNITS,
                        (double)at->y / CL_MESH_UNITS, (double)at->z / CL_MESH_UNITS);
            }
        }
    }
    free(planes);
    return found;
}

static void test_no_flicker(void) {
    static OgTerrain t;
    for (int country = -1; country < OG_COUNTRIES; country++) {
        /* The last two rounds are for the simpler city of slow computers and for a shore. */
        double x = -500, z = 1220;
        if (country >= 0) og_country_center(country, &x, &z);
        for (int simple = 0; simple <= (country == 0); simple++) {
            int found = 0;
            for (int32_t cz = og_chunk_of(z) - 6; cz <= og_chunk_of(z) + 6; cz++)
                for (int32_t cx = og_chunk_of(x) - 6; cx <= og_chunk_of(x) + 6; cx++) {
                    ClMesh m = {0};
                    og_generate_terrain(&t, world.seed, cx, cz);
                    CHECK(cl_build_chunk(&m, &world, &t, &assets, simple));
                    found += same_place(&m, cx, cz);
                    cl_mesh_free(&m);
                }
            CHECK(found == 0);
        }
    }
}

/* ---------- Pictures ---------- */

static void unload(void) {
    while (chunk_count > 0) cl_mesh_free(&chunks[--chunk_count].mesh);
}

static void load(double x, double z, int radius) {
    static OgTerrain t;
    unload();
    for (int32_t cz = og_chunk_of(z) - radius; cz <= og_chunk_of(z) + radius; cz++)
        for (int32_t cx = og_chunk_of(x) - radius; cx <= og_chunk_of(x) + radius; cx++) {
            if (chunk_count == (int)OG_ARRAY_LEN(chunks)) return;
            og_generate_terrain(&t, world.seed, cx, cz);
            CHECK(cl_build_chunk(&chunks[chunk_count].mesh, &world, &t, &assets, false));
            chunks[chunk_count].x = cx;
            chunks[chunk_count++].z = cz;
        }
}

static void begin(const View *v) {
    double y = v->level ? v->height : og_world_height(&world, v->x, v->z) + v->height;
    ClCamera camera = {{v->x, y, v->z}, v->yaw, v->pitch, 70};
    r.hour = v->hour;
    r.weather = v->weather;
    r.quality = v->quality;
    r.night = v->hour < 6 || v->hour > 19 ? 1.0f : 0.0f; /* only the processor's renderer needs it */
    r.seed = world.seed;
    r.copy = true;
    now += 1. / 60;
    cl_renderer_begin(&r, &camera, 160, now);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < chunk_count; i++)
            cl_renderer_chunk(&r, &chunks[i].mesh, chunks[i].x, chunks[i].z, &assets.materials, pass);
}

static void save(const char *name) {
    const char *directory = getenv("OG_TEST_PICTURES");
    char path[CL_PATH];
    if (!directory || !name) return;
    snprintf(path, sizeof(path), "%s/%s.ppm", directory, name);
    CHECK(cl_write_image(path, r.pixels, r.width, r.height));
}

static void finish(const char *name) {
    cl_renderer_end(&r);
    cl_renderer_ui_begin(&r);
    CHECK(!r.gpu || cl_renderer_present(&r));
    save(name);
}

/* The menu before it ends the weather of the last picture at once. */
static void take(const char *name, const View *v) {
    now += 1. / 60;
    r.copy = false;
    cl_renderer_menu_backdrop(&r, now);
    cl_renderer_ui_begin(&r);
    CHECK(cl_renderer_present(&r));
    begin(v);
    finish(name);
}

/* The average color of a part of the picture. Its corners are given as parts of 1. */
static Color part(float x0, float y0, float x1, float y1) {
    uint64_t sum[3] = {0}, n = 0;
    for (int y = (int)(y0 * (float)r.height); y < (int)(y1 * (float)r.height); y++)
        for (int x = (int)(x0 * (float)r.width); x < (int)(x1 * (float)r.width); x++) {
            uint32_t p = r.pixels[y * r.width + x];
            sum[0] += p >> 16 & 255; sum[1] += p >> 8 & 255; sum[2] += p & 255;
            n++;
        }
    if (!n) n = 1;
    return (Color){(float)sum[0] / (float)n, (float)sum[1] / (float)n, (float)sum[2] / (float)n};
}

static float light(Color c) { return (c.r + c.g + c.b) / 3; }

static float whole_light(void) { return light(part(0, 0, 1, 1)); }

/* How many different colors there are, of 4096 rough ones. */
static int colors(void) {
    static uint8_t seen[4096];
    int count = 0;
    memset(seen, 0, sizeof(seen));
    for (int i = 0; i < r.width * r.height; i++) {
        uint32_t p = r.pixels[i];
        uint8_t *s = &seen[(p >> 12 & 0xf00) | (p >> 8 & 0xf0) | (p >> 4 & 15)];
        if (!*s) count++;
        *s = 1;
    }
    return count;
}

static void keep(void) { memcpy(kept, r.pixels, sizeof(kept)); }

/* How much the average color of small squares differs from the picture that was kept. */
static float difference(float *worst) {
    float sum = 0, most = 0;
    int n = 0;
    for (int y = 0; y + 30 <= HEIGHT; y += 30) for (int x = 0; x + 30 <= WIDTH; x += 30) {
        int d[3] = {0};
        for (int k = 0; k < 900; k++) {
            int at = (y + k / 30) * WIDTH + x + k % 30;
            for (int c = 0; c < 3; c++)
                d[c] += (int)(r.pixels[at] >> (c * 8) & 255) - (int)(kept[at] >> (c * 8) & 255);
        }
        float square = (float)(abs(d[0]) + abs(d[1]) + abs(d[2])) / 2700;
        sum += square;
        most = OG_MAX(most, square);
        n++;
    }
    if (worst) *worst = most;
    return sum / (float)n;
}

static void test_day_and_weather(void) {
    static const char *const names[CL_WEATHER_COUNT] = {"clear", "cloudy", "rain", "storm", "heatwave", "snow"};
    View v = street;
    take("street-day", &v);
    Color sky = part(.44f, .04f, .56f, .3f), road = part(.3f, .8f, .46f, .95f);
    CHECK(colors() > 200);
    CHECK(sky.b > sky.r + 20 && light(sky) > light(road) + 20);
    CHECK(fabsf(road.r - road.b) < 40);
    float day = whole_light();
    CHECK(day > 60 && day < 200);
    keep();
    float ground = light(road);

    v.hour = 23;
    take("street-night", &v);
    CHECK(whole_light() < day * .5f && whole_light() > 4);
    int bright = 0;
    for (int i = 0; i < WIDTH * HEIGHT; i++) bright += (r.pixels[i] >> 16 & 255) > 180;
    CHECK(bright > 200); /* windows and street lamps */

    for (int w = CL_WEATHER_CLOUDY; w < CL_WEATHER_COUNT; w++) {
        v.hour = NOON;
        v.weather = w;
        take(names[w], &v);
        CHECK(colors() > 100);
        CHECK(whole_light() > 40 && whole_light() < 225);
        CHECK(difference(NULL) > 1);
        if (w == CL_WEATHER_SNOW) CHECK(light(part(.3f, .8f, .46f, .95f)) > ground + 40);
    }
}

static void test_qualities(void) {
    static const char *const names[CL_QUALITY_COUNT] = {"low", "medium", "high", "ultra"};
    View v = street;
    take(NULL, &v);
    keep();
    for (int q = 0; q < CL_QUALITY_COUNT; q++) {
        v.quality = q;
        take(names[q], &v);
        float worst, all = difference(&worst);
        CHECK(all < 8 && worst < 40);
    }
}

/* The processor draws the interface, and OpenGL must not change a single opaque pixel. */
static void test_interface(void) {
    AppUI ui = {0};
    ui.r = &r;
    ui.scale = 1;
    for (int menu = 0; menu < 2; menu++) {
        take(NULL, &street);
        uint32_t behind = r.pixels[60 * WIDTH + 200];
        if (menu) {
            now += 1. / 60;
            r.copy = true;
            cl_renderer_menu_backdrop(&r, now);
        } else {
            begin(&street);
            cl_renderer_end(&r);
        }
        cl_renderer_ui_begin(&r);
        ui_rect(&ui, 10, 10, 50, 20, 0x336699, 256);
        ui_rect(&ui, 100, 40, 1, 1, 0xfedcba, 256);
        ui_rect(&ui, 0, HEIGHT - 1, WIDTH, 1, 0x102030, 256);
        ui_rect(&ui, 180, 50, 40, 20, 0xffffff, 128);
        ui_text(&ui, 300, 100, "OpenGame", 0xffffff, 3);
        CHECK(cl_renderer_present(&r));
        save(menu ? "menu" : "interface");
        int wrong = 0, white = 0;
        for (int y = 10; y < 30; y++) for (int x = 10; x < 60; x++) wrong += r.pixels[y * WIDTH + x] != 0x336699;
        for (int x = 0; x < WIDTH; x++) wrong += r.pixels[(HEIGHT - 1) * WIDTH + x] != 0x102030;
        CHECK(wrong == 0);
        CHECK(r.pixels[40 * WIDTH + 100] == 0xfedcba && r.pixels[40 * WIDTH + 101] != 0xfedcba);
        for (int y = 100; y < 130; y++) for (int x = 300; x < 460; x++) white += r.pixels[y * WIDTH + x] == 0xffffff;
        CHECK(white > 100);
        if (menu) CHECK(colors() > 20);
        else for (int c = 0; c < 24; c += 8) {
            int expected = ((int)(behind >> c & 255) + 255) / 2, got = (int)(r.pixels[60 * WIDTH + 200] >> c & 255);
            CHECK(abs(expected - got) < 6);
        }
    }
}

/* The middle of everything that is redder, or bluer, than in the picture that was kept. */
static int find(int shift, float *x, float *y) {
    int n = 0;
    double sx = 0, sy = 0;
    for (int i = 0; i < WIDTH * HEIGHT; i++) {
        int strong = (int)(r.pixels[i] >> shift & 255), other = (int)(r.pixels[i] >> (16 - shift) & 255);
        int was = (int)(kept[i] >> shift & 255) - (int)(kept[i] >> (16 - shift) & 255);
        if (strong - other < was + 60) continue;
        sx += i % r.width + .5;
        sy += i / r.width + .5;
        n++;
    }
    *x = (float)(sx / OG_MAX(n, 1));
    *y = (float)(sy / OG_MAX(n, 1));
    return n;
}

static void test_objects(void) {
    View v = street;
    v.pitch = -.1f;
    double ground = og_world_height(&world, 0, -190);
    OgVec3 place = {1.5, ground + 1, -192};
    ClMesh box = {0};
    float x, y, px, py;
    take(NULL, &v);
    keep();

    /* A box appears where the game believes it to be, for example to write a name above it. */
    cl_mesh_box(&box, -.5f, -.5f, -.5f, .5f, .5f, .5f, CL_SIGNAL_RED, 128, 63);
    cl_mesh_bounds(&box);
    begin(&v);
    cl_renderer_mesh(&r, &box, place, .4f, &assets.materials, false);
    CHECK(cl_renderer_visible(&r, &box, place));
    CHECK(cl_renderer_project(&r, place, &px, &py));
    finish("box");
    CHECK(find(16, &x, &y) > 300);
    CHECK(fabsf(x - px) < 3 && fabsf(y - py) < 6);

    /* It changes with its mesh, and is gone when nobody draws it. */
    cl_mesh_free(&box);
    cl_mesh_box(&box, -.5f, -.5f, -.5f, .5f, .5f, .5f, CL_BLUE, 128, 63);
    cl_mesh_bounds(&box);
    begin(&v);
    cl_renderer_mesh(&r, &box, place, .4f, &assets.materials, false);
    finish(NULL);
    CHECK(find(16, &x, &y) < 20 && find(0, &x, &y) > 300);
    begin(&v);
    finish(NULL);
    CHECK(difference(NULL) < 1);

    /* What shows where something would be built lets the things behind it shine through. */
    ClMaterials glass = assets.materials;
    for (int i = 0; i < CL_RENDER_MAT_COUNT; i++) glass.items[i].opacity = 105;
    ClMesh stairs = {0};
    cl_mesh_free(&box);
    og_build_preview_mesh(&stairs, OG_BLK_STAIRS, 0);
    og_build_block_mesh(&box, OG_BLK_STAIRS, 0, 0, 0, 0, 63);
    cl_mesh_bounds(&box);
    float solid;
    begin(&v);
    cl_renderer_mesh(&r, &box, place, 0, &assets.materials, false);
    finish("solid");
    difference(&solid);
    begin(&v);
    cl_renderer_mesh(&r, &stairs, place, 0, &glass, true);
    finish("preview");
    float through;
    difference(&through);
    CHECK(solid > 3 && through > solid * .15f && through < solid * .85f);
    cl_mesh_free(&stairs);
    cl_mesh_free(&box);

    /* The noon sun stands high in the direction of -z, so the shadow falls ahead of it. */
    Color sunny, shaded;
    cl_mesh_box(&box, -3, 0, -3, 3, .5f, 3, CL_CONCRETE, 128, 63);
    cl_mesh_bounds(&box);
    v.hour = NOON;
    begin(&v);
    finish(NULL);
    sunny = part(.45f, .62f, .55f, .70f);
    begin(&v);
    place = (OgVec3){0, ground + 9, -197};
    cl_renderer_mesh(&r, &box, place, 0, &assets.materials, false);
    finish("shadow");
    shaded = part(.45f, .62f, .55f, .70f);
    CHECK(light(shaded) < light(sunny) * .85f);
    cl_mesh_free(&box);
}

/* More things at once than any list has room for in the beginning, each with its own mesh. */
static void test_many(void) {
    enum { MANY = 1500 };
    ClMesh *many = calloc(MANY, sizeof(*many));
    View v = street;
    float x, y;
    v.pitch = 0;
    if (!many) return;
    take(NULL, &v);
    keep();
    double ground = og_world_height(&world, 0, -190);
    begin(&v);
    for (int i = 0; i < MANY; i++) {
        bool last = i == MANY - 1;
        cl_mesh_box(&many[i], 0, 0, 0, .1f, .1f, .1f, last ? CL_SIGNAL_RED : CL_CONCRETE, 128, 63);
        cl_mesh_bounds(&many[i]);
        OgVec3 place = {(i % 50 - 25) * .2, ground + .1 + i / 50 * .1, -188};
        if (last) place = (OgVec3){-.05, ground + 1.6, -198.5};
        cl_renderer_mesh(&r, &many[i], place, 0, &assets.materials, false);
    }
    uint32_t meshes = r.gpu->mesh_count;
    finish("many");
    CHECK(meshes > MANY && r.gpu->draw_count > MANY);
    CHECK(find(16, &x, &y) > 50);
    /* What was not shown for a while leaves the memory of the graphics card. */
    unload();
    for (int i = 0; i < 700; i++) {
        now += 1. / 60;
        r.gpu->number++;
        og_gl_forget_meshes(r.gpu);
    }
    CHECK(r.gpu->mesh_count == 0 && r.gpu->mesh_bytes == 0);
    for (int i = 0; i < MANY; i++) cl_mesh_free(&many[i]);
    free(many);
}

static void test_water(void) {
    View v = {.x = -497, .z = 1230, .height = 4, .level = true, .yaw = -.38f, .pitch = -.15f, .hour = 15,
              .quality = CL_QUALITY_ULTRA};
    CHECK(og_base_height(world.seed, -502, 1242) < -1);
    load(v.x, v.z, 4);
    take("lake", &v);
    Color lake = part(.4f, .55f, .6f, .75f);
    CHECK(lake.b > lake.r + 5 || lake.g > lake.r + 5);
    CHECK(colors() > 200);
    v = (View){.x = -502, .z = 1242, .height = -1, .level = true, .hour = 15, .quality = CL_QUALITY_HIGH};
    take("under-water", &v);
    lake = part(0, 0, 1, 1);
    CHECK(lake.b > lake.r * 1.3f);
    CHECK(r.gpu->sea.count > 0 && r.gpu->land.count > 0);
}

/* Keep the pointer still as the menu framebuffer changes under it. */
static void check_pointer(void) {
    OgInput in;
    og_window_poll(window, &in);
    CHECK(in.mouse_x == r.width / 2 && in.mouse_y == r.height / 2);
}

/* Any size of the window, also while the quality changes. */
static void test_sizes(void) {
    static const int sizes[][2] = {{640, 360}, {321, 241}, {160, 120}, {163, 700}, {WIDTH, HEIGHT}};
    View v = street;
    for (size_t i = 0; i < OG_ARRAY_LEN(sizes); i++) {
        CHECK(cl_renderer_resize(&r, sizes[i][0], sizes[i][1], 1));
        v.quality = (int)i % CL_QUALITY_COUNT;
        begin(&v);
        finish(NULL);
        CHECK(r.width == sizes[i][0] && r.height == sizes[i][1]);
        check_pointer();
        CHECK(colors() > 50 && whole_light() > 40);
    }
}

static void test_dynamic(void) {
    r.dynamic_scale = 1;
    r.gpu_ms = 12;
    CHECK(!cl_renderer_dynamic(&r, 16, 60) && r.dynamic_scale > .99f);
    r.gpu_ms = 24; /* about the time of a smaller picture shrinks with its area */
    CHECK(!cl_renderer_dynamic(&r, 24, 60) && r.dynamic_scale < .85f && r.dynamic_scale > .6f);
    r.gpu_ms = 200;
    CHECK(!cl_renderer_dynamic(&r, 200, 60) && r.dynamic_scale > .49f && r.dynamic_scale < .51f);
    CHECK(cl_renderer_dynamic(&r, 200, 60)); /* too slow even so: a lower quality is needed */
    r.gpu_ms = 3;
    for (int i = 0; i < 5; i++) CHECK(!cl_renderer_dynamic(&r, 16, 60));
    CHECK(r.dynamic_scale > .99f);
    begin(&street);
    finish(NULL);
    CHECK(colors() > 200);
}

/* The setting can be changed while the game runs. */
static void test_switching(void) {
    now = 1000;
    take(NULL, &street);
    keep();
    CHECK(r.gpu->errors == 0);
    cl_renderer_detach_window(&r);
    CHECK(!r.gpu && !r.gpu_name[0]);

    /* The processor shows the same place in its own way. */
    CHECK(cl_renderer_resize(&r, WIDTH, HEIGHT, 1));
    begin(&street);
    finish("processor");
    CHECK(colors() > 50 && difference(NULL) < 60);
    og_window_present(window, r.pixels, r.width, r.height);
    check_pointer();

    CHECK(cl_renderer_attach_window(&r, window, &assets.materials));
    CHECK(cl_renderer_resize(&r, WIDTH, HEIGHT, 1));
    now = 1000;
    take(NULL, &street);
    CHECK(difference(NULL) < 1);
    check_pointer();
}

static void test_without_opengl(void) {
    CHECK(!r.gpu);
    load(street.x, street.z, 4);
    begin(&street);
    finish("processor");
    CHECK(colors() > 50);
    og_window_present(window, r.pixels, r.width, r.height);
    check_pointer();
}

/* Without a graphics card, Apple's OpenGL translates shaders for many minutes. That of
 * the menu is small, and the menu is what the game draws first. */
static void test_menu_only(void) {
    CHECK(cl_renderer_resize(&r, 160, 120, 1));
    r.copy = true;
    cl_renderer_menu_backdrop(&r, 1);
    cl_renderer_ui_begin(&r);
    CHECK(cl_renderer_present(&r));
    check_pointer();
    save("menu");
    CHECK(colors() > 100 && whole_light() > 10);
    CHECK(r.gpu->errors == 0);
}

static void test_pictures(void) {
    window = og_window_create("OpenGame test", WIDTH, HEIGHT, false);
    CHECK(cl_renderer_resize(&r, WIDTH, HEIGHT, 1));
    if (!window) { puts("skipping pictures: there is no display"); return; }
    int width, height;
    og_window_size(window, &width, &height);
    ogp_window_pointer(window, width / 2, height / 2);
    bool attached = cl_renderer_attach_window(&r, window, &assets.materials);
    if (!attached) {
        test_without_opengl();
        og_gl_allow_software = true;
        attached = cl_renderer_attach_window(&r, window, &assets.materials);
    }
    if (!attached) { puts("skipping pictures: OpenGL 3.3 is missing"); return; }
    printf("drawing with %s\n", r.gpu_name);
    if (!strcmp(r.gpu_name, "Apple Software Renderer")) { test_menu_only(); return; }
    CHECK(cl_renderer_resize(&r, WIDTH, HEIGHT, 1));
    load(street.x, street.z, 4);
    test_day_and_weather();
    test_qualities();
    test_interface();
    test_objects();
    test_sizes();
    test_dynamic();
    test_switching();
    test_many();
    test_water();
    CHECK(r.gpu->errors == 0);
}

int main(void) {
    uint8_t seed[32] = {1};
    char directory[CL_PATH];
    OgIdentity me;
    og_identity_from_seed(&me, seed, "Tester");
    snprintf(directory, sizeof(directory), "og-test-graphics-%llu", (unsigned long long)(og_time() * 1e6));
    if (!og_world_init(&world, "Graphics", 7, &me) || !cl_assets_init(&assets, directory, false, 1 << 20)) {
        fputs("could not prepare the world\n", stderr);
        return 1;
    }
    test_inverse();
    test_no_flicker();
    test_pictures();
    unload();
    cl_renderer_free(&r);
    if (window) og_window_destroy(window);
    cl_assets_free(&assets);
    og_world_free(&world);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
