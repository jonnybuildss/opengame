#include "gl_internal.h"
#include "city_render.h"

/* What lies beyond the loaded chunks: the ground in coarse steps, the sea, and the
 * buildings of the cities as boxes. The shader leaves out every part that belongs to a
 * loaded chunk, which each vertex names as its home. */

#define RINGS 3
#define SKIRT 8.0f
static const int ring_step[RINGS] = {16, 32, 64};
static const int ring_end[RINGS] = {320, 832, 1984};

typedef struct {
    GlVertex *vertices;
    uint32_t count, capacity;
    bool failed;
    int home_x, home_z;
    int8_t random;             /* of the current building */
} Buffer;

static int16_t far_units(float v) { return (int16_t)lroundf(OG_CLAMP(v * GL_FAR_UNITS, -32767.0f, 32767.0f)); }

static void put(Buffer *b, OgF3 p, OgF3 n, float across, uint8_t material, uint8_t shown) {
    if (b->count == b->capacity) {
        uint32_t capacity = b->capacity ? b->capacity * 2 : 32768;
        GlVertex *v = b->failed ? NULL : og_realloc(b->vertices, capacity * sizeof(*v));
        if (!v) { b->failed = true; return; }
        b->vertices = v;
        b->capacity = capacity;
    }
    /* Chunks more than 127 away are never loaded; 0 stands for them. */
    bool loadable = abs(b->home_x) < 128 && abs(b->home_z) < 128;
    b->vertices[b->count++] = (GlVertex){
        far_units(p.x), far_units(p.y), far_units(p.z), (int16_t)lroundf(across * GL_UNITS),
        (int8_t)lroundf(n.x * 127), (int8_t)lroundf(n.y * 127), (int8_t)lroundf(n.z * 127), b->random,
        material, (uint8_t)(loadable ? b->home_x + 128 : 0), shown, (uint8_t)(loadable ? b->home_z + 128 : 0)
    };
}

/* Corners in counterclockwise order when seen from outside. */
static void quad(Buffer *b, const OgF3 p[4], const OgF3 n[4], float half, uint8_t material, uint8_t shown) {
    static const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; i++) {
        int k = order[i];
        put(b, p[k], n[k], k == 0 || k == 3 ? -half : half, material, shown);
    }
}

static uint8_t ground(uint64_t seed, double x, double z, int height) {
    uint8_t m = og_base_material(seed, x, z, height);
    /* The shader paints the roads, which are narrower than the steps of the ground. */
    if (og_city_contains(x, z)) return m == OG_MAT_GRASS ? OG_MAT_GRASS : CL_SIDEWALK;
    if (m != OG_MAT_ROAD) return m;
    return og_base_material(seed, x + 8, z + 8, height) == OG_MAT_ROAD ? OG_MAT_GRASS
                                                                      : og_base_material(seed, x + 8, z + 8, height);
}

static void add_ring(Buffer *land, Buffer *sea, uint64_t seed, double ax, double az, int index, int end,
                     bool joins_next) {
    int step = ring_step[index], start = index ? ring_end[index - 1] : 0;
    int half = end / step, n = 2 * half + 1;
    float *heights = og_alloc((size_t)n * (size_t)n * sizeof(*heights));
    if (!heights) { land->failed = true; return; }
#define HEIGHT(x, z) heights[(size_t)(z) * (size_t)n + (size_t)(x)]
    for (int z = 0; z < n; z++) for (int x = 0; x < n; x++)
        HEIGHT(x, z) = (float)og_base_height(seed, (int32_t)ax + (x - half) * step, (int32_t)az + (z - half) * step);
    /* The next ring has only every other corner. The ones between lie on its edges. */
    for (int i = 1; joins_next && i < n; i += 2) {
        HEIGHT(i, 0) = (HEIGHT(i - 1, 0) + HEIGHT(i + 1, 0)) * .5f;
        HEIGHT(i, n - 1) = (HEIGHT(i - 1, n - 1) + HEIGHT(i + 1, n - 1)) * .5f;
        HEIGHT(0, i) = (HEIGHT(0, i - 1) + HEIGHT(0, i + 1)) * .5f;
        HEIGHT(n - 1, i) = (HEIGHT(n - 1, i - 1) + HEIGHT(n - 1, i + 1)) * .5f;
    }
    for (int z = 0; z + 1 < n; z++) for (int x = 0; x + 1 < n; x++) {
        int x0 = (x - half) * step, z0 = (z - half) * step;
        if (x0 >= -start && x0 < start && z0 >= -start && z0 < start) continue;
        static const int cx[4] = {0, 0, 1, 1}, cz[4] = {0, 1, 1, 0};
        OgF3 p[4], normal[4];
        float low = 1e9f;
        for (int k = 0; k < 4; k++) {
            int gx = x + cx[k], gz = z + cz[k];
            float h = HEIGHT(gx, gz);
            p[k] = f3((float)((gx - half) * step), h, (float)((gz - half) * step));
            int xa = OG_MAX(gx - 1, 0), xb = OG_MIN(gx + 1, n - 1), za = OG_MAX(gz - 1, 0), zb = OG_MIN(gz + 1, n - 1);
            normal[k] = f3_norm(f3((HEIGHT(xa, gz) - HEIGHT(xb, gz)) / (float)((xb - xa) * step), 1,
                                   (HEIGHT(gx, za) - HEIGHT(gx, zb)) / (float)((zb - za) * step)));
            low = OG_MIN(low, h);
        }
        double wx = ax + x0 + step * .5, wz = az + z0 + step * .5;
        uint8_t material = ground(seed, wx, wz, (int)((p[0].y + p[1].y + p[2].y + p[3].y) * .25f));
        land->home_x = sea->home_x = index ? 1000 : x0 / 16;
        land->home_z = sea->home_z = index ? 1000 : z0 / 16;
        quad(land, p, normal, 0, material, GL_SHOW_GROUND);
        if (low < 0) {
            OgF3 s[4] = {p[0], p[1], p[2], p[3]}, up[4];
            for (int k = 0; k < 4; k++) { s[k].y = 0; up[k] = f3(0, 1, 0); }
            quad(sea, s, up, 0, OG_MAT_WATER, GL_SHOW_GROUND);
        }
        /* Close the gap to loaded chunks, whose edges follow the ground more exactly. */
        for (int k = 0; index == 0 && k < 4; k++) {
            int j = (k + 1) % 4;
            OgF3 edge[4] = {p[j], p[k], p[k], p[j]}, same[4] = {normal[j], normal[k], normal[k], normal[j]};
            edge[2].y -= SKIRT;
            edge[3].y -= SKIRT;
            /* Seen from outside: along the edge, then down, then back. */
            OgF3 out[4] = {edge[0], edge[3], edge[2], edge[1]}, on[4] = {same[0], same[3], same[2], same[1]};
            quad(land, out, on, 0, material, GL_SHOW_GROUND);
        }
    }
#undef HEIGHT
    og_free(heights);
}

/* The four sides and the top. In the local directions of a building, side 0 is the front. */
static void box(Buffer *b, const OgBuilding *d, double ax, double az, float half, float front, float back,
                float y0, float y1, uint8_t material, uint8_t sides, uint8_t top) {
    const float u[4] = {-half, half, half, -half}, v[4] = {front, front, back, back};
    OgF3 low[4], high[4], normal[4];
    for (int k = 0; k < 4; k++) {
        OgVec3 p = og_city_point(d, u[k], v[k]);
        low[k] = f3((float)(p.x - ax), OG_CITY_GROUND + y0, (float)(p.z - az));
        high[k] = f3(low[k].x, OG_CITY_GROUND + y1, low[k].z);
    }
    for (int k = 0; k < 4; k++) {
        int j = (k + 1) % 4;
        OgF3 side[4] = {low[j], low[k], high[k], high[j]};
        OgF3 out = f3_norm(f3_cross(f3_sub(side[1], side[0]), f3_sub(side[3], side[0])));
        for (int i = 0; i < 4; i++) normal[i] = out;
        quad(b, side, normal, f3_len(f3_sub(low[j], low[k])) * .5f, material, sides);
    }
    OgF3 roof[4] = {high[3], high[2], high[1], high[0]};
    for (int i = 0; i < 4; i++) normal[i] = f3(0, 1, 0);
    quad(b, roof, normal, 0, top, GL_SHOW_WALL);
}

static void add_building(Buffer *b, const OgBuilding *d, double ax, double az) {
    float half = d->width * .5f, h = d->height;
    if (d->type != OG_BLD_OFFICE) {
        box(b, d, ax, az, half, 0, d->depth, 0, h + .65f, cl_city_wall(d), GL_SHOW_WINDOWS, CL_METAL);
        return;
    }
    uint8_t glass = cl_city_glass(d);
    bool setback = d->floors >= 12;
    float upper = setback ? 4.2f + (float)(d->floors - 4) * 3.2f : h;
    box(b, d, ax, az, half, 0, d->depth, 0, 4.2f, CL_CONCRETE, GL_SHOW_WALL, CL_CONCRETE);
    box(b, d, ax, az, half - 1, 1, d->depth - 1, 4.2f, upper, glass, GL_SHOW_GLASS, CL_SILVER);
    if (setback) box(b, d, ax, az, half - 3.5f, 3.5f, d->depth - 3.5f, upper, h, glass, GL_SHOW_GLASS, CL_SILVER);
    float middle = d->depth * .5f;
    box(b, d, ax, az, .12f, middle - .12f, middle + .12f, h, h + 7, CL_SILVER, GL_SHOW_WALL, CL_SILVER);
    if (d->floors >= 10)
        box(b, d, ax, az, .3f, middle - .3f, middle + .3f, h + 7, h + 7.6f, CL_SIGNAL_RED, GL_SHOW_BEACON,
            CL_SIGNAL_RED);
}

static void add_cities(Buffer *b, uint64_t seed, double ax, double az, double radius) {
    for (int gz = -1; gz <= 1; gz++) for (int gx = -1; gx <= 1; gx++) {
        double cx = gx * (double)OG_COUNTRY_SIZE, cz = gz * (double)OG_COUNTRY_SIZE;
        if (fabs(cx - ax) > radius + OG_CITY_EDGE || fabs(cz - az) > radius + OG_CITY_EDGE) continue;
        for (int bz = OG_CITY_MIN; bz <= OG_CITY_MAX; bz++) for (int bx = OG_CITY_MIN; bx <= OG_CITY_MAX; bx++)
            for (int slot = 0; slot < 4; slot++) {
                OgBuilding d;
                if (!og_city_building(seed, bx + gx * OG_COUNTRY_BLOCKS, bz + gz * OG_COUNTRY_BLOCKS, slot, &d))
                    continue;
                OgVec3 center = og_city_point(&d, 0, d.depth * .5);
                if (fabs(center.x - ax) > radius || fabs(center.z - az) > radius) continue;
                b->home_x = og_chunk_of(center.x) - og_chunk_of(ax);
                b->home_z = og_chunk_of(center.z) - og_chunk_of(az);
                b->random = (int8_t)(d.hash >> 50 & 127);
                add_building(b, &d, ax, az);
            }
    }
}

static void free_part(const OgGL *gl, GlLandscape *part) {
    if (part->vao) gl->glDeleteVertexArrays(1, &part->vao);
    if (part->vbo) gl->glDeleteBuffers(1, &part->vbo);
    memset(part, 0, sizeof(*part));
}

void og_gl_free_landscape(ClGL *g) {
    free_part(&g->gl, &g->land);
    free_part(&g->gl, &g->sea);
    g->landscape_ready = false;
}

static void upload(const OgGL *gl, GlLandscape *part, Buffer *b) {
    free_part(gl, part);
    if (b->count && !b->failed) {
        og_gl_vertex_array(gl, &part->vao, &part->vbo, b->vertices, b->count);
        part->count = b->count;
    }
    og_free(b->vertices);
}

/* Build it around the player, and again after they have moved on or the quality has changed. */
void og_gl_landscape(ClGL *g, uint64_t seed, OgVec3 position, float radius) {
    if (g->landscape_ready && g->landscape_seed == seed && g->landscape_radius == radius &&
        fabs(position.x - g->landscape_x) < 96 && fabs(position.z - g->landscape_z) < 96) return;
    /* Corners stay at the same places, so distant hills do not change their form. */
    double ax = floor(position.x / 64 + .5) * 64, az = floor(position.z / 64 + .5) * 64;
    Buffer land = {0}, sea = {0};
    for (int i = 0; i < RINGS; i++) {
        int end = OG_MIN(ring_end[i], (int)ceilf(radius / (float)ring_step[i]) * ring_step[i]);
        bool last = i + 1 == RINGS || end < ring_end[i] || (float)ring_end[i] >= radius;
        add_ring(&land, &sea, seed, ax, az, i, end, !last);
        if (last) break;
    }
    add_cities(&land, seed, ax, az, OG_MIN(radius, 2000.0f));
    upload(&g->gl, &g->land, &land);
    upload(&g->gl, &g->sea, &sea);
    g->landscape_seed = seed;
    g->landscape_radius = radius;
    g->landscape_x = ax;
    g->landscape_z = az;
    g->landscape_ready = true;
}
