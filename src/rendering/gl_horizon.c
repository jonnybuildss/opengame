#include "gl_internal.h"
#include "og/city.h"

/* Lightweight GPU distant terrain, ocean plane, and city skyline extending view
 * distance far beyond loaded chunks without increasing CPU chunk streaming RAM. */

static void free_hm(const OgGL *gl, GlHorizonMesh *hm) {
    if (hm->vbo) gl->glDeleteBuffers(1, &hm->vbo);
    if (hm->vao) gl->glDeleteVertexArrays(1, &hm->vao);
    memset(hm, 0, sizeof(*hm));
}

void og_gl_horizon_free(ClGL *g) {
    if (!g) return;
    free_hm(&g->gl, &g->horizon_terrain);
    free_hm(&g->gl, &g->horizon_city);
    free_hm(&g->gl, &g->horizon_water);
}

static bool push_vert(GlVert **buf, uint32_t *count, uint32_t *cap, GlVert v) {
    if (*count >= *cap) {
        uint32_t ncap = *cap ? *cap * 2 : 4096;
        if (ncap > 262144) return false;
        GlVert *p = (GlVert *)og_realloc(*buf, (size_t)ncap * sizeof(GlVert));
        if (!p) return false;
        *buf = p;
        *cap = ncap;
    }
    (*buf)[(*count)++] = v;
    return true;
}

static void push_tri(GlVert **buf, uint32_t *count, uint32_t *cap,
                     OgF3 a, OgF3 b, OgF3 c, OgF3 n, uint8_t mat, uint8_t tint, uint8_t flags) {
    GlVert va = {a.x, a.y, a.z, n.x, n.y, n.z, a.x * 0.1f, a.z * 0.1f, mat, tint, flags, 0};
    GlVert vb = {b.x, b.y, b.z, n.x, n.y, n.z, b.x * 0.1f, b.z * 0.1f, mat, tint, flags, 0};
    GlVert vc = {c.x, c.y, c.z, n.x, n.y, n.z, c.x * 0.1f, c.z * 0.1f, mat, tint, flags, 0};
    push_vert(buf, count, cap, va);
    push_vert(buf, count, cap, vb);
    push_vert(buf, count, cap, vc);
}

static void push_box(GlVert **buf, uint32_t *count, uint32_t *cap,
                     float x0, float y0, float z0, float x1, float y1, float z1,
                     uint8_t mat, uint8_t tint, uint8_t flags) {
    OgF3 p000 = f3(x0, y0, z0), p100 = f3(x1, y0, z0), p010 = f3(x0, y1, z0), p110 = f3(x1, y1, z0);
    OgF3 p001 = f3(x0, y0, z1), p101 = f3(x1, y0, z1), p011 = f3(x0, y1, z1), p111 = f3(x1, y1, z1);
    /* Top (+y) */
    push_tri(buf, count, cap, p010, p011, p111, f3(0, 1, 0), mat, tint, flags);
    push_tri(buf, count, cap, p010, p111, p110, f3(0, 1, 0), mat, tint, flags);
    /* Front (+z) */
    push_tri(buf, count, cap, p001, p101, p111, f3(0, 0, 1), mat, tint, flags);
    push_tri(buf, count, cap, p001, p111, p011, f3(0, 0, 1), mat, tint, flags);
    /* Back (-z) */
    push_tri(buf, count, cap, p100, p000, p010, f3(0, 0, -1), mat, tint, flags);
    push_tri(buf, count, cap, p100, p010, p110, f3(0, 0, -1), mat, tint, flags);
    /* Right (+x) */
    push_tri(buf, count, cap, p101, p100, p110, f3(1, 0, 0), mat, tint, flags);
    push_tri(buf, count, cap, p101, p110, p111, f3(1, 0, 0), mat, tint, flags);
    /* Left (-x) */
    push_tri(buf, count, cap, p000, p001, p011, f3(-1, 0, 0), mat, tint, flags);
    push_tri(buf, count, cap, p000, p011, p010, f3(-1, 0, 0), mat, tint, flags);
}

static bool upload_hm(const OgGL *gl, GlHorizonMesh *hm, const GlVert *verts, uint32_t count,
                      double ax, double az, uint64_t seed, float radius) {
    free_hm(gl, hm);
    if (!count || !verts) {
        hm->anchor_x = ax; hm->anchor_z = az; hm->seed = seed; hm->radius = radius; hm->ready = true;
        return true;
    }
    gl->glGenVertexArrays(1, &hm->vao);
    gl->glGenBuffers(1, &hm->vbo);
    gl->glBindVertexArray(hm->vao);
    gl->glBindBuffer(GL_ARRAY_BUFFER, hm->vbo);
    gl->glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)count * sizeof(GlVert)), verts, GL_STATIC_DRAW);
    gl->glEnableVertexAttribArray(0);
    gl->glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlVert), (void *)offsetof(GlVert, px));
    gl->glEnableVertexAttribArray(1);
    gl->glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GlVert), (void *)offsetof(GlVert, nx));
    gl->glEnableVertexAttribArray(2);
    gl->glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GlVert), (void *)offsetof(GlVert, u));
    gl->glEnableVertexAttribArray(3);
    gl->glVertexAttribIPointer(3, 4, GL_UNSIGNED_BYTE, sizeof(GlVert), (void *)offsetof(GlVert, mat));
    gl->glBindVertexArray(0);
    hm->count = count;
    hm->anchor_x = ax;
    hm->anchor_z = az;
    hm->seed = seed;
    hm->radius = radius;
    hm->ready = true;
    return true;
}

static uint8_t horizon_mat(uint64_t seed, double wx, double wz, float h, float ny) {
    if (og_city_contains(wx, wz)) {
        double rx = fabs(og_city_road_offset(wx)), rz = fabs(og_city_road_offset(wz));
        if (rx < 10.0 || rz < 10.0) return CL_ASPHALT;
        int32_t bx = (int32_t)floor(wx / 80.0), bz = (int32_t)floor(wz / 80.0);
        if (og_city_park(seed, bx, bz)) return OG_MAT_GRASS;
        return CL_SIDEWALK;
    }
    if (og_city_country_road(wx, wz)) return CL_ASPHALT;
    if (h <= 0.9f) return OG_MAT_SAND;
    if (ny < 0.72f) return OG_MAT_STONE;
    if (h > 42.0f) return OG_MAT_SNOW;
    if (h > 26.0f) return OG_MAT_STONE;
    return OG_MAT_GRASS;
}

static void build_terrain(ClGL *g, uint64_t seed, double ax, double az, float radius) {
    GlVert *verts = NULL;
    uint32_t count = 0, cap = 0;

    /* Nested clipmap rings: coarse in the distance, finer near the loaded edge. */
    const int rings = 3;
    const float steps[3] = {16.0f, 32.0f, 64.0f};
    const float radii[3] = {320.0f, 832.0f, 1984.0f};

    for (int ri = 0; ri < rings; ri++) {
        float step = steps[ri];
        float r_out = OG_MIN(radii[ri], radius + step);
        float r_in = (ri == 0) ? 0.0f : radii[ri - 1] - step * 0.5f;
        if (r_out <= r_in + step) continue;
        int half = (int)ceilf(r_out / step);
        for (int gz = -half; gz < half; gz++) {
            float z0 = (float)gz * step;
            float z1 = z0 + step;
            float zm = z0 + step * 0.5f;
            for (int gx = -half; gx < half; gx++) {
                float x0 = (float)gx * step;
                float x1 = x0 + step;
                float xm = x0 + step * 0.5f;
                float adist = OG_MAX(fabsf(xm), fabsf(zm));
                if (adist < r_in || adist > r_out) continue;

                double wx0 = ax + x0, wz0 = az + z0;
                double wx1 = ax + x1, wz1 = az + z1;
                float h00 = (float)og_base_height(seed, (int32_t)floor(wx0), (int32_t)floor(wz0));
                float h10 = (float)og_base_height(seed, (int32_t)floor(wx1), (int32_t)floor(wz0));
                float h01 = (float)og_base_height(seed, (int32_t)floor(wx0), (int32_t)floor(wz1));
                float h11 = (float)og_base_height(seed, (int32_t)floor(wx1), (int32_t)floor(wz1));

                /* Slight vertical skirt downward on ring seam to eliminate cracks. */
                float ybias = (ri == 0) ? -0.18f : (ri == 1 ? -0.45f : -0.85f);
                OgF3 a = f3(x0, h00 + ybias, z0);
                OgF3 b = f3(x1, h10 + ybias, z0);
                OgF3 c = f3(x0, h01 + ybias, z1);
                OgF3 d = f3(x1, h11 + ybias, z1);

                OgF3 n1 = f3_norm(f3_cross(f3_sub(d, a), f3_sub(b, a)));
                OgF3 n2 = f3_norm(f3_cross(f3_sub(c, a), f3_sub(d, a)));
                float hm = (h00 + h10 + h01 + h11) * 0.25f;
                uint8_t mat = horizon_mat(seed, ax + xm, az + zm, hm, (n1.y + n2.y) * 0.5f);
                uint8_t tint = 128;

                /* Subtle distant forest/mountain color variation. */
                uint64_t ch = og_city_hash(seed, (int32_t)floor((ax + xm) / 16.0),
                                           (int32_t)floor((az + zm) / 16.0), 777);
                tint = (uint8_t)(118 + (ch % 21));

                GlVert v0 = {a.x, a.y, a.z, n1.x, n1.y, n1.z, (float)(wx0 * 0.08), (float)(wz0 * 0.08), mat, tint, 0, 0};
                GlVert v1 = {d.x, d.y, d.z, n1.x, n1.y, n1.z, (float)(wx1 * 0.08), (float)(wz1 * 0.08), mat, tint, 0, 0};
                GlVert v2 = {b.x, b.y, b.z, n1.x, n1.y, n1.z, (float)(wx1 * 0.08), (float)(wz0 * 0.08), mat, tint, 0, 0};
                push_vert(&verts, &count, &cap, v0);
                push_vert(&verts, &count, &cap, v1);
                push_vert(&verts, &count, &cap, v2);

                GlVert v3 = {a.x, a.y, a.z, n2.x, n2.y, n2.z, (float)(wx0 * 0.08), (float)(wz0 * 0.08), mat, tint, 0, 0};
                GlVert v4 = {c.x, c.y, c.z, n2.x, n2.y, n2.z, (float)(wx0 * 0.08), (float)(wz1 * 0.08), mat, tint, 0, 0};
                GlVert v5 = {d.x, d.y, d.z, n2.x, n2.y, n2.z, (float)(wx1 * 0.08), (float)(wz1 * 0.08), mat, tint, 0, 0};
                push_vert(&verts, &count, &cap, v3);
                push_vert(&verts, &count, &cap, v4);
                push_vert(&verts, &count, &cap, v5);
            }
        }
    }
    upload_hm(&g->gl, &g->horizon_terrain, verts, count, ax, az, seed, radius);
    og_free(verts);
}

static void build_city_skyline(ClGL *g, uint64_t seed, double ax, double az, float radius) {
    GlVert *verts = NULL;
    uint32_t count = 0, cap = 0;
    static const uint8_t walls[6] = {CL_CREAM, CL_TERRACOTTA, CL_CONCRETE, CL_BROWN, CL_WHITE, CL_RED};

    for (int32_t bz = OG_CITY_MIN; bz <= OG_CITY_MAX; bz++) {
        for (int32_t bx = OG_CITY_MIN; bx <= OG_CITY_MAX; bx++) {
            if (!og_city_block(bx, bz) || og_city_park(seed, bx, bz)) continue;
            for (int s = 0; s < 4; s++) {
                OgBuilding d;
                if (!og_city_building(seed, bx, bz, s, &d)) continue;
                OgVec3 c = og_city_point(&d, 0.0, d.depth * 0.5);
                float half_x = (d.facing % 2 == 0) ? d.width * 0.5f : d.depth * 0.5f;
                float half_z = (d.facing % 2 == 0) ? d.depth * 0.5f : d.width * 0.5f;
                float cx = (float)(c.x - ax), cz = (float)(c.z - az);
                float y0 = (float)OG_CITY_GROUND;
                float y1 = y0 + d.height;
                uint8_t mat = (d.type == OG_BLD_OFFICE)
                    ? (((d.hash >> 40) % 3 == 0) ? CL_GLASS_TEAL : ((d.hash >> 40) % 3 == 1) ? CL_GLASS_BLUE : CL_GLASS_DARK)
                    : walls[(d.hash >> 36) % 6];
                /* Tag distant buildings with extra=1 so the horizon shader adds crisp fake lit window grids at night! */
                push_box(&verts, &count, &cap,
                         cx - half_x + 0.1f, y0, cz - half_z + 0.1f,
                         cx + half_x - 0.1f, y1, cz + half_z - 0.1f,
                         mat, 128, (d.type == OG_BLD_OFFICE) ? CL_TRI_NIGHT : 0);
                /* Roof spire + red aviation beacon on tall skyscrapers. */
                if (d.type == OG_BLD_OFFICE && d.floors >= 10) {
                    push_box(&verts, &count, &cap,
                             cx - 0.25f, y1, cz - 0.25f,
                             cx + 0.25f, y1 + 8.0f, cz + 0.25f,
                             CL_SILVER, 128, 0);
                    push_box(&verts, &count, &cap,
                             cx - 0.45f, y1 + 7.7f, cz - 0.45f,
                             cx + 0.45f, y1 + 8.5f, cz + 0.45f,
                             CL_SIGNAL_RED, 128, CL_TRI_EMISSIVE);
                }
            }
        }
    }
    upload_hm(&g->gl, &g->horizon_city, verts, count, ax, az, seed, radius);
    og_free(verts);
}

static void build_ocean(ClGL *g, uint64_t seed, double ax, double az, float radius) {
    GlVert *verts = NULL;
    uint32_t count = 0, cap = 0;
    float r = OG_MAX(radius, 1200.0f);
    int grid = 20;
    float step = (r * 2.0f) / (float)grid;
    for (int gz = 0; gz < grid; gz++) {
        float z0 = -r + (float)gz * step, z1 = z0 + step;
        for (int gx = 0; gx < grid; gx++) {
            float x0 = -r + (float)gx * step, x1 = x0 + step;
            OgF3 a = f3(x0, -0.02f, z0), b = f3(x1, -0.02f, z0);
            OgF3 c = f3(x0, -0.02f, z1), d = f3(x1, -0.02f, z1);
            push_tri(&verts, &count, &cap, a, d, b, f3(0, 1, 0), OG_MAT_WATER, 128, CL_TRI_WATER);
            push_tri(&verts, &count, &cap, a, c, d, f3(0, 1, 0), OG_MAT_WATER, 128, CL_TRI_WATER);
        }
    }
    upload_hm(&g->gl, &g->horizon_water, verts, count, ax, az, seed, radius);
    og_free(verts);
}

void og_gl_horizon_update(ClGL *g, uint64_t seed, OgVec3 origin, float radius) {
    if (!g) return;
    double ax = floor(origin.x / 64.0) * 64.0;
    double az = floor(origin.z / 64.0) * 64.0;
    bool need_terrain = !g->horizon_terrain.ready || g->horizon_terrain.seed != seed ||
                        fabsf(g->horizon_terrain.radius - radius) > 32.0f ||
                        fabs(origin.x - g->horizon_terrain.anchor_x) > 96.0 ||
                        fabs(origin.z - g->horizon_terrain.anchor_z) > 96.0;
    if (need_terrain) {
        build_terrain(g, seed, ax, az, radius);
        build_ocean(g, seed, ax, az, radius);
    }
    if (!g->horizon_city.ready || g->horizon_city.seed != seed) {
        build_city_skyline(g, seed, 0.0, 0.0, radius);
    }
}
