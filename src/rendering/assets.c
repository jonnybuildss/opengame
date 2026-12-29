#include "og/client.h"

static const char *const material_names[OG_MAT_COUNT] = {
    "Air", "Grass", "Soil", "Stone", "Sand", "Wood", "Leaves", "Snow",
    "Water", "Brick", "Roof", "Road", "Flower", "Cloth", "Crystal"
};
static const char *const model_names[CL_MODEL_COUNT] = {
    "canopy.ogmesh", "grass.ogmesh", "flower.ogmesh", "vehicle.ogmesh"
};
static const char *const sound_names[CL_SND_COUNT] = {
    "step.ogsnd", "jump.ogsnd", "land.ogsnd", "place.ogsnd", "collect.ogsnd",
    "dig.ogsnd", "click.ogsnd", "ambient.ogsnd", "error.ogsnd", "crash.ogsnd", "door.ogsnd"
};

const char *cl_material_name(unsigned m) {
    return m < OG_MAT_COUNT ? material_names[m] : "Unknown";
}

void cl_mesh_free(ClMesh *m) {
    if (!m) return;
    og_free(m->vertices);
    og_free(m->tris);
    memset(m, 0, sizeof(*m));
}

static bool reserve_mesh(ClMesh *m, uint32_t nv, uint32_t nt) {
    if (m->failed) return false;
    if (nv > 65535 || nt > 131072) { m->failed = true; return false; }
    if (nv > m->vertex_cap) {
        uint32_t cap = m->vertex_cap ? m->vertex_cap * 2 : 256;
        while (cap < nv) cap *= 2;
        if (cap > 65535) cap = 65535;
        ClVertex *p = (ClVertex *)og_realloc(m->vertices, (size_t)cap * sizeof(ClVertex));
        if (!p) { m->failed = true; return false; }
        m->vertices = p; m->vertex_cap = cap;
    }
    if (nt > m->tri_cap) {
        uint32_t cap = m->tri_cap ? m->tri_cap * 2 : 256;
        while (cap < nt) cap *= 2;
        if (cap > 131072) cap = 131072;
        ClTri *p = (ClTri *)og_realloc(m->tris, (size_t)cap * sizeof(ClTri));
        if (!p) { m->failed = true; return false; }
        m->tris = p; m->tri_cap = cap;
    }
    return true;
}

static int16_t quantize(float v) {
    float q = roundf(v * CL_MESH_UNITS);
    if (!isfinite(q)) return 0;
    return (int16_t)OG_CLAMP(q, -32768.0f, 32767.0f);
}

static uint8_t lighting(const float a[3], const float b[3], const float c[3]) {
    float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    float nx = uy * vz - uz * vy;
    float ny = uz * vx - ux * vz;
    float nz = ux * vy - uy * vx;
    float len = sqrtf(nx * nx + ny * ny + nz * nz);
    if (len < 1e-8f) return 180;
    nx /= len; ny /= len; nz /= len;
    float d = nx * -0.42f + ny * 0.82f + nz * -0.39f;
    float light = 0.60f + 0.12f * ny + 0.38f * OG_MAX(d, 0.0f);
    return (uint8_t)OG_CLAMP((int)(light * 220.0f + .5f), 0, 255);
}

void cl_mesh_triangle(ClMesh *m, const float a[3], const float b[3], const float c[3],
                      uint8_t material, uint8_t tint, uint8_t flags) {
    if (!reserve_mesh(m, m->vertex_count + 3, m->tri_count + 1)) return;
    const float *p[3] = {a, b, c};
    ClTri *t = &m->tris[m->tri_count++];
    for (int i = 0; i < 3; i++) {
        ClVertex *v = &m->vertices[m->vertex_count];
        v->x = quantize(p[i][0]); v->y = quantize(p[i][1]); v->z = quantize(p[i][2]);
        t->v[i] = (uint16_t)m->vertex_count++;
    }
    t->material = material;
    t->shade = lighting(a, b, c);
    t->tint = tint;
    t->flags = flags;
}

void cl_mesh_quad(ClMesh *m, const float a[3], const float b[3], const float c[3], const float d[3],
                  const float normal[3], uint8_t material, uint8_t tint, uint8_t flags) {
    const float *p[4] = {a, b, c, d};
    float ux = b[0]-a[0], uy = b[1]-a[1], uz = b[2]-a[2];
    float vx = c[0]-a[0], vy = c[1]-a[1], vz = c[2]-a[2];
    float nx = uy*vz-uz*vy, ny = uz*vx-ux*vz, nz = ux*vy-uy*vx;
    if (nx*nx + ny*ny + nz*nz < 1e-12f) {
        ux = c[0]-a[0]; uy = c[1]-a[1]; uz = c[2]-a[2];
        vx = d[0]-a[0]; vy = d[1]-a[1]; vz = d[2]-a[2];
        nx = uy*vz-uz*vy; ny = uz*vx-ux*vz; nz = ux*vy-uy*vx;
    }
    bool flip = normal && nx*normal[0] + ny*normal[1] + nz*normal[2] < 0;
    if (flip) { const float *t = p[1]; p[1] = p[3]; p[3] = t; }
    if (!reserve_mesh(m, m->vertex_count + 4, m->tri_count + 2)) return;
    uint16_t base = (uint16_t)m->vertex_count;
    for (int i = 0; i < 4; i++) {
        ClVertex *v = &m->vertices[m->vertex_count++];
        v->x = quantize(p[i][0]); v->y = quantize(p[i][1]); v->z = quantize(p[i][2]);
    }
    uint8_t shade = lighting(p[0], p[1], p[2]);
    if (fabsf(nx) + fabsf(ny) + fabsf(nz) > 0 && shade == 180) {
        /* Use the other triangle if the first corner is degenerate. */
        float e1[3] = {p[1][0]-p[0][0], p[1][1]-p[0][1], p[1][2]-p[0][2]};
        float e2[3] = {p[2][0]-p[0][0], p[2][1]-p[0][1], p[2][2]-p[0][2]};
        float cx = e1[1]*e2[2]-e1[2]*e2[1], cy = e1[2]*e2[0]-e1[0]*e2[2], cz = e1[0]*e2[1]-e1[1]*e2[0];
        if (cx*cx+cy*cy+cz*cz < 1e-12f) shade = lighting(p[0], p[2], p[3]);
    }
    ClTri t = {{base, (uint16_t)(base+1), (uint16_t)(base+2)}, material, shade, tint, flags};
    m->tris[m->tri_count++] = t;
    t.v[1] = (uint16_t)(base+2); t.v[2] = (uint16_t)(base+3);
    m->tris[m->tri_count++] = t;
}

/* Face mask bits: +X, -X, +Y, -Y, +Z, -Z. */
void cl_mesh_box(ClMesh *m, float x0, float y0, float z0, float x1, float y1, float z1,
                 uint8_t material, uint8_t tint, unsigned mask) {
    static const uint8_t faces[6][4] = {
        {1, 3, 7, 5}, /* +x */
        {0, 4, 6, 2}, /* -x */
        {2, 6, 7, 3}, /* +y */
        {0, 1, 5, 4}, /* -y */
        {4, 5, 7, 6}, /* +z */
        {0, 2, 3, 1}  /* -z */
    };
    if (!mask) return;
    if (!reserve_mesh(m, m->vertex_count + 8, m->tri_count + 12)) return;
    float p[8][3];
    uint16_t base = (uint16_t)m->vertex_count;
    for (int i = 0; i < 8; i++) {
        p[i][0] = (i & 1) ? x1 : x0;
        p[i][1] = (i & 2) ? y1 : y0;
        p[i][2] = (i & 4) ? z1 : z0;
        ClVertex *v = &m->vertices[m->vertex_count++];
        v->x = quantize(p[i][0]); v->y = quantize(p[i][1]); v->z = quantize(p[i][2]);
    }
    for (int f = 0; f < 6; f++) {
        if (!(mask & (1u << f))) continue;
        const uint8_t *q = faces[f];
        uint8_t shade = lighting(p[q[0]], p[q[1]], p[q[2]]);
        ClTri t = {{(uint16_t)(base + q[0]), (uint16_t)(base + q[1]), (uint16_t)(base + q[2])},
                   material, shade, tint, 0};
        m->tris[m->tri_count++] = t;
        t.v[1] = (uint16_t)(base + q[2]);
        t.v[2] = (uint16_t)(base + q[3]);
        m->tris[m->tri_count++] = t;
    }
}

void cl_mesh_append(ClMesh *dst, const ClMesh *src, float x, float y, float z,
                    float scale, int turns, uint8_t extra_flags) {
    if (!src->vertex_count || !src->tri_count) return;
    if (!reserve_mesh(dst, dst->vertex_count + src->vertex_count, dst->tri_count + src->tri_count)) return;
    uint32_t base = dst->vertex_count;
    turns &= 3;
    for (uint32_t i = 0; i < src->vertex_count; i++) {
        float px = src->vertices[i].x / CL_MESH_UNITS * scale;
        float py = src->vertices[i].y / CL_MESH_UNITS * scale;
        float pz = src->vertices[i].z / CL_MESH_UNITS * scale;
        float rx = px, rz = pz;
        if (turns == 1) { rx = pz; rz = -px; }
        else if (turns == 2) { rx = -px; rz = -pz; }
        else if (turns == 3) { rx = -pz; rz = px; }
        ClVertex *v = &dst->vertices[dst->vertex_count++];
        v->x = quantize(x + rx); v->y = quantize(y + py); v->z = quantize(z + rz);
    }
    for (uint32_t i = 0; i < src->tri_count; i++) {
        ClTri t = src->tris[i];
        for (int k = 0; k < 3; k++) t.v[k] = (uint16_t)(t.v[k] + base);
        t.flags |= extra_flags;
        dst->tris[dst->tri_count++] = t;
    }
}

void cl_mesh_bounds(ClMesh *m) {
    static OgAtomic meshes;
    m->id = (uint32_t)og_atomic_add(&meshes, 1);
    if (!m->vertex_count) {
        memset(m->min, 0, sizeof(m->min));
        memset(m->max, 0, sizeof(m->max));
        return;
    }
    for (int k = 0; k < 3; k++) { m->min[k] = 1e30f; m->max[k] = -1e30f; }
    for (uint32_t i = 0; i < m->vertex_count; i++) {
        float p[3] = {m->vertices[i].x / CL_MESH_UNITS, m->vertices[i].y / CL_MESH_UNITS,
                      m->vertices[i].z / CL_MESH_UNITS};
        for (int k = 0; k < 3; k++) {
            if (p[k] < m->min[k]) m->min[k] = p[k];
            if (p[k] > m->max[k]) m->max[k] = p[k];
        }
    }
}

void cl_mesh_shrink(ClMesh *m) {
    if (m->vertex_count && m->vertex_cap > m->vertex_count) {
        m->vertices = (ClVertex *)og_realloc(m->vertices, (size_t)m->vertex_count * sizeof(ClVertex));
        m->vertex_cap = m->vertex_count;
    }
    if (m->tri_count && m->tri_cap > m->tri_count) {
        m->tris = (ClTri *)og_realloc(m->tris, (size_t)m->tri_count * sizeof(ClTri));
        m->tri_cap = m->tri_count;
    }
    cl_mesh_bounds(m);
}

bool cl_mesh_clone(ClMesh *dst, const ClMesh *src) {
    ClMesh t;
    memset(&t, 0, sizeof(t));
    if (src->vertex_count || src->tri_count) {
        if (!reserve_mesh(&t, src->vertex_count, src->tri_count)) { cl_mesh_free(&t); return false; }
        if (src->vertex_count) memcpy(t.vertices, src->vertices, src->vertex_count * sizeof(ClVertex));
        if (src->tri_count) memcpy(t.tris, src->tris, src->tri_count * sizeof(ClTri));
    }
    t.vertex_count = src->vertex_count;
    t.tri_count = src->tri_count;
    t.car = src->car;
    cl_mesh_shrink(&t);
    cl_mesh_free(dst);
    *dst = t;
    return true;
}

#define HEADER_SIZE 52

static bool pack(OgWriter *out, uint8_t type, OgWriter *payload) {
    if (!payload->ok || payload->len > CL_ASSET_MAX) return false;
    uint8_t *compressed = NULL;
    size_t clen = 0;
    const uint8_t *stored = payload->data;
    size_t slen = payload->len;
    uint8_t flags = 0;
    if (payload->len > 64 && og_compress(payload->data, payload->len, &compressed, &clen)) {
        if (clen < payload->len) { stored = compressed; slen = clen; flags = 1; }
    }
    uint8_t hash[32];
    og_hash(hash, payload->data, payload->len);
    og_put(out, "OGCA", 4);
    og_put_u16(out, 1);
    og_put_u8(out, type);
    og_put_u8(out, flags);
    og_put_u32(out, OG_CONTENT_VERSION);
    og_put_u32(out, (uint32_t)payload->len);
    og_put_u32(out, (uint32_t)slen);
    og_put(out, hash, 32);
    og_put(out, stored, slen);
    og_free(compressed);
    return out->ok;
}

static bool unpack(uint8_t type, const uint8_t *data, size_t len, OgReader *r, uint8_t **owned) {
    *owned = NULL;
    if (!data || len < HEADER_SIZE || len > CL_ASSET_MAX + HEADER_SIZE) return false;
    OgReader h = og_reader(data, len);
    char magic[4];
    og_get(&h, magic, 4);
    uint16_t version = og_get_u16(&h);
    uint8_t actual = og_get_u8(&h);
    uint8_t flags = og_get_u8(&h);
    uint32_t content = og_get_u32(&h);
    uint32_t raw = og_get_u32(&h);
    uint32_t stored = og_get_u32(&h);
    uint8_t hash[32], actual_hash[32];
    og_get(&h, hash, 32);
    if (!h.ok || memcmp(magic, "OGCA", 4) || version != 1 || actual != type ||
        flags > 1 || content < OG_CONTENT_MIN || content > OG_CONTENT_VERSION || raw > CL_ASSET_MAX ||
        stored != len - HEADER_SIZE) return false;
    const uint8_t *payload = data + HEADER_SIZE;
    if (flags) {
        if (!og_decompress(payload, stored, raw, owned)) return false;
        payload = *owned;
    } else if (raw != stored) return false;
    og_hash(actual_hash, payload, raw);
    if (!og_equal(hash, actual_hash, 32)) {
        og_free(*owned); *owned = NULL;
        return false;
    }
    *r = og_reader(payload, raw);
    return true;
}

static bool mesh_valid(const ClMesh *m) {
    if (m->failed || m->vertex_count > 65535 || m->tri_count > 131072) return false;
    for (uint32_t i = 0; i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        if (t->material == 0 || t->material >= CL_RENDER_MAT_COUNT ||
            (t->flags & ~(CL_TRI_DOUBLE | CL_TRI_WATER | CL_TRI_DETAIL | CL_TRI_EMISSIVE | CL_TRI_NIGHT |
                          CL_TRI_SHOP))) return false;
        for (int k = 0; k < 3; k++) if (t->v[k] >= m->vertex_count) return false;
    }
    return true;
}

bool cl_mesh_encode(const ClMesh *m, OgWriter *out) {
    if (!mesh_valid(m)) return false;
    OgWriter w; og_writer_init(&w, CL_ASSET_MAX);
    og_put_u32(&w, m->vertex_count);
    og_put_u32(&w, m->tri_count);
    for (uint32_t i = 0; i < m->vertex_count; i++) {
        og_put_u16(&w, (uint16_t)m->vertices[i].x);
        og_put_u16(&w, (uint16_t)m->vertices[i].y);
        og_put_u16(&w, (uint16_t)m->vertices[i].z);
    }
    for (uint32_t i = 0; i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        for (int k = 0; k < 3; k++) og_put_u16(&w, t->v[k]);
        og_put_u8(&w, t->material); og_put_u8(&w, t->shade);
        og_put_u8(&w, t->tint); og_put_u8(&w, t->flags);
    }
    bool ok = pack(out, CL_ASSET_MESH, &w);
    og_writer_free(&w);
    return ok;
}

static int16_t signed16(uint16_t v) {
    return (int16_t)(v <= 32767 ? (int)v : (int)v - 65536);
}

bool cl_mesh_decode(ClMesh *m, const uint8_t *data, size_t len) {
    OgReader r; uint8_t *owned;
    if (!unpack(CL_ASSET_MESH, data, len, &r, &owned)) return false;
    ClMesh t; memset(&t, 0, sizeof(t));
    uint32_t nv = og_get_u32(&r), nt = og_get_u32(&r);
    bool ok = r.ok && nv <= 65535 && nt <= 131072 &&
              (uint64_t)8 + (uint64_t)nv * 6 + (uint64_t)nt * 10 == r.len;
    if (ok && (nv || nt)) ok = reserve_mesh(&t, nv, nt);
    if (ok) {
        for (uint32_t i = 0; i < nv; i++) {
            t.vertices[i].x = signed16(og_get_u16(&r));
            t.vertices[i].y = signed16(og_get_u16(&r));
            t.vertices[i].z = signed16(og_get_u16(&r));
        }
        for (uint32_t i = 0; i < nt; i++) {
            ClTri *tr = &t.tris[i];
            for (int k = 0; k < 3; k++) tr->v[k] = og_get_u16(&r);
            tr->material = og_get_u8(&r); tr->shade = og_get_u8(&r);
            tr->tint = og_get_u8(&r); tr->flags = og_get_u8(&r);
        }
        t.vertex_count = nv; t.tri_count = nt;
        ok = og_reader_done(&r) && mesh_valid(&t);
    }
    og_free(owned);
    if (!ok) { cl_mesh_free(&t); return false; }
    cl_mesh_shrink(&t);
    cl_mesh_free(m);
    *m = t;
    return true;
}

bool cl_materials_encode(const ClMaterials *m, OgWriter *out) {
    OgWriter w; og_writer_init(&w, CL_ASSET_MAX);
    og_put_u8(&w, OG_MAT_COUNT);
    og_put_u8(&w, CL_TEX_SIZE);
    for (int i = 0; i < OG_MAT_COUNT; i++) {
        og_put_u32(&w, m->items[i].color);
        og_put_u8(&w, m->items[i].opacity);
        og_put(&w, m->items[i].texels, sizeof(m->items[i].texels));
    }
    bool ok = pack(out, CL_ASSET_MATERIALS, &w);
    og_writer_free(&w);
    return ok;
}

bool cl_materials_decode(ClMaterials *m, const uint8_t *data, size_t len) {
    OgReader r; uint8_t *owned;
    if (!unpack(CL_ASSET_MATERIALS, data, len, &r, &owned)) return false;
    ClMaterials *t = (ClMaterials *)og_alloc(sizeof(*t));
    bool ok = t != NULL;
    if (ok) {
        *t = *m;
        ok = og_get_u8(&r) == OG_MAT_COUNT;
        ok = (og_get_u8(&r) == CL_TEX_SIZE) && ok;
        for (int i = 0; i < OG_MAT_COUNT && ok; i++) {
            t->items[i].color = og_get_u32(&r);
            t->items[i].opacity = og_get_u8(&r);
            og_get(&r, t->items[i].texels, sizeof(t->items[i].texels));
            if (t->items[i].color > 0xffffff) ok = false;
        }
        ok = ok && og_reader_done(&r);
        if (ok) *m = *t;
    }
    og_free(t); og_free(owned);
    return ok;
}

void cl_sound_free(ClSound *s) {
    if (!s) return;
    og_free(s->samples);
    memset(s, 0, sizeof(*s));
}

static bool sound_valid(uint32_t rate, uint32_t count) {
    return rate >= 8000 && rate <= 48000 && count > 0 && count <= rate * 10 &&
           (uint64_t)count * 2 + 8 <= CL_ASSET_MAX;
}

bool cl_sound_encode(const ClSound *s, OgWriter *out) {
    if (!s->samples || !sound_valid(s->sample_rate, s->count)) return false;
    OgWriter w; og_writer_init(&w, CL_ASSET_MAX);
    og_put_u32(&w, s->sample_rate);
    og_put_u32(&w, s->count);
    for (uint32_t i = 0; i < s->count; i++) og_put_u16(&w, (uint16_t)s->samples[i]);
    bool ok = pack(out, CL_ASSET_SOUND, &w);
    og_writer_free(&w);
    return ok;
}

bool cl_sound_decode(ClSound *s, const uint8_t *data, size_t len) {
    OgReader r; uint8_t *owned;
    if (!unpack(CL_ASSET_SOUND, data, len, &r, &owned)) return false;
    uint32_t rate = og_get_u32(&r), count = og_get_u32(&r);
    ClSound t = {0};
    bool ok = r.ok && sound_valid(rate, count) && r.len == 8 + (size_t)count * 2;
    if (ok) {
        t.samples = (int16_t *)og_alloc((size_t)count * sizeof(int16_t));
        ok = t.samples != NULL;
    }
    if (ok) {
        t.sample_rate = rate; t.count = count;
        for (uint32_t i = 0; i < count; i++) t.samples[i] = signed16(og_get_u16(&r));
        cl_sound_free(s);
        *s = t;
    }
    og_free(owned);
    return ok;
}

/* ---------- Procedural generation ---------- */

static void generate_materials(ClMaterials *m) {
    static const uint32_t colors[OG_MAT_COUNT] = {
        0x000000, 0x78a84b, 0x8b6040, 0x92948c, 0xdccb98, 0x9a6b43,
        0x4f8b45, 0xe9eef0, 0x398fa6, 0xd8b58c, 0xa95543, 0xb7a58a,
        0xe8b84f, 0x4f8290, 0x73d6d0
    };
    for (int mat = 0; mat < OG_MAT_COUNT; mat++) {
        ClMaterial *a = &m->items[mat];
        a->color = colors[mat];
        a->opacity = mat == OG_MAT_WATER ? 185 : 255;
        for (int y = 0; y < CL_TEX_SIZE; y++) {
            for (int x = 0; x < CL_TEX_SIZE; x++) {
                uint64_t h = og_mix64((uint64_t)(mat * 1024 + y * 32 + x) + 1234);
                int n = (int)(h % 25) - 12;
                int v = 224 + n;
                int warm = 0;
                switch (mat) {
                case OG_MAT_GRASS:
                    v = 218 + n + (((x * 3 + y * 5) % 11 == 0) ? 18 : 0);
                    warm = (int)((h >> 8) % 9) - 4;
                    break;
                case OG_MAT_SOIL:
                    v = 215 + n * 2;
                    if ((h >> 12) % 13 == 0) v += 25;
                    break;
                case OG_MAT_STONE: {
                    int row = y / 5;
                    int seam = (x + row * 5) % 8;
                    v = 218 + n + (int)(og_mix64((uint64_t)(row * 7 + (x + row * 5) / 8)) % 18);
                    if (y % 5 == 0 || seam == 0) v -= 30;
                    break;
                }
                case OG_MAT_SAND: v = 232 + n / 2; break;
                case OG_MAT_WOOD:
                    v = 218 + n / 2 + ((x % 4 == 0) ? -25 : 0) + ((y == 0 || y == 8) ? -18 : 0);
                    break;
                case OG_MAT_LEAVES:
                    v = 207 + n * 2 + (((x + y * 2) % 7 < 2) ? 22 : 0);
                    break;
                case OG_MAT_SNOW: v = 240 + n / 3; break;
                case OG_MAT_WATER:
                    v = 220 + (int)(14 * sinf((float)x * .785f + (float)y * .39f)) + n / 3;
                    break;
                case OG_MAT_BRICK: {
                    int off = (y / 4) % 2 ? 4 : 0;
                    v = 230 + n / 2;
                    if (y % 4 == 0 || (x + off) % 8 == 0) v = 190;
                    break;
                }
                case OG_MAT_ROOF:
                    v = 220 + n / 2;
                    if (y % 4 == 3) v -= 35;
                    if ((x + ((y / 4) % 2) * 3) % 6 == 0) v -= 18;
                    break;
                case OG_MAT_ROAD:
                    v = 220 + n;
                    if (((x / 4) + (y / 4)) % 2 == 0) v += 7;
                    if (x % 4 == 0 && y % 4 == 0) v -= 12;
                    break;
                case OG_MAT_FLOWER: v = 235 + n / 2; break;
                case OG_MAT_CLOTH: v = 222 + ((x + y) % 2 ? 8 : -8) + n / 3; break;
                case OG_MAT_CRYSTAL: v = 215 + ((x + y) % 8) * 4; break;
                default: break;
                }
                /* Keep default surfaces subtle; the city uses smooth materials. */
                v = 238 + (v - 224) / 4;
                warm /= 2;
                uint8_t *p = &a->texels[(y * CL_TEX_SIZE + x) * 3];
                p[0] = (uint8_t)OG_CLAMP(v + warm, 0, 255);
                p[1] = (uint8_t)OG_CLAMP(v, 0, 255);
                p[2] = (uint8_t)OG_CLAMP(v - warm, 0, 255);
            }
        }
    }
    static const uint32_t city_colors[CL_RENDER_MAT_COUNT - OG_MAT_COUNT] = {
        0x55585c, 0xb9b6ac, 0xe8e6dc, 0xe0b94e, 0x292c30, 0x777e83,
        0x527f9e, 0x3e8589, 0x304b60, 0xd9b77d, 0xa9a69e, 0xd8ccb2,
        0xb87559, 0xa83e38, 0x365f91, 0x47765a, 0x347d78, 0xd1843e,
        0x79563d, 0xe0b594, 0xb78360, 0x79543e, 0x302823, 0x34465d,
        0x75658d, 0xffe6ad, 0xff4438, 0x45e58a, 0xffc443, 0xc3c7c8,
        0xb59a78
    };
    for (int mat = OG_MAT_COUNT; mat < CL_RENDER_MAT_COUNT; mat++) {
        ClMaterial *a = &m->items[mat];
        a->color = city_colors[mat - OG_MAT_COUNT];
        a->opacity = 255;
        for (int y = 0; y < CL_TEX_SIZE; y++) {
            for (int x = 0; x < CL_TEX_SIZE; x++) {
                uint64_t h = og_mix64((uint64_t)(mat * 1024 + y * 32 + x) + 4321);
                int v = 244 + (int)(h % 9) - 4;
                if (mat == CL_SIDEWALK) {
                    if (x == 0 || y == 0) v = 222;
                    else v = 242 + (int)(h % 5);
                } else if (mat == CL_ASPHALT) {
                    v = 238 + (int)(h % 15) - 7;
                } else if (mat == CL_GLASS_BLUE || mat == CL_GLASS_TEAL || mat == CL_GLASS_DARK) {
                    v = 218 + y * 2 + (x > 10 ? 4 : 0);
                } else if (mat == CL_FLOOR) {
                    v = (x == 0) ? 220 : 240 + (int)(h % 7);
                }
                uint8_t *p = &a->texels[(y * CL_TEX_SIZE + x) * 3];
                p[0] = p[1] = p[2] = (uint8_t)OG_CLAMP(v, 0, 255);
            }
        }
    }
}

/* Low-poly ellipsoid made from rings. */
static void blob(ClMesh *m, float cx, float cy, float cz, float rx, float ry, float rz,
                 uint8_t material, uint8_t tint) {
    const int sides = 7, rings = 4;
    float p[5][7][3];
    for (int j = 0; j <= rings; j++) {
        float phi = 3.14159265f * (float)j / (float)rings;
        for (int i = 0; i < sides; i++) {
            float th = 2 * 3.14159265f * (float)i / (float)sides;
            p[j][i][0] = cx + rx * sinf(phi) * cosf(th);
            p[j][i][1] = cy + ry * cosf(phi);
            p[j][i][2] = cz + rz * sinf(phi) * sinf(th);
        }
    }
    for (int j = 0; j < rings; j++) {
        for (int i = 0; i < sides; i++) {
            int k = (i + 1) % sides;
            uint8_t t = (uint8_t)OG_CLAMP((int)tint + ((i * 7 + j * 5) % 13) - 6, 0, 255);
            /* theta increases from +x toward +z; phi increases downward. */
            if (j > 0)
                cl_mesh_triangle(m, p[j][i], p[j][k], p[j + 1][i], material, t, 0);
            if (j < rings - 1)
                cl_mesh_triangle(m, p[j][k], p[j + 1][k], p[j + 1][i], material, t, 0);
        }
    }
}

static void generate_model(ClMesh *m, int id) {
    cl_mesh_free(m);
    switch (id) {
    case CL_MODEL_CANOPY:
        blob(m, 0, 3.65f, 0, 1.65f, 1.45f, 1.55f, OG_MAT_LEAVES, 128);
        blob(m, -.85f, 3.05f, .35f, 1.05f, .95f, 1.0f, OG_MAT_LEAVES, 116);
        blob(m, .75f, 3.15f, -.45f, 1.1f, 1.05f, 1.05f, OG_MAT_LEAVES, 140);
        break;
    case CL_MODEL_GRASS:
        for (int i = 0; i < 5; i++) {
            float a = (float)i * 1.2566f;
            float dx = cosf(a), dz = sinf(a);
            float p0[3] = {dx * .12f - dz * .09f, 0, dz * .12f + dx * .09f};
            float p1[3] = {dx * .12f + dz * .09f, 0, dz * .12f - dx * .09f};
            float p2[3] = {dx * .38f, .35f + .08f * (float)(i % 3), dz * .38f};
            cl_mesh_triangle(m, p0, p2, p1, OG_MAT_GRASS, (uint8_t)(112 + i * 7), CL_TRI_DOUBLE | CL_TRI_DETAIL);
        }
        break;
    case CL_MODEL_FLOWER: {
        float a[3] = {-.035f, 0, 0}, b[3] = {.035f, 0, 0};
        float c[3] = {.025f, .48f, 0}, d[3] = {-.025f, .48f, 0};
        cl_mesh_triangle(m, a, c, b, OG_MAT_LEAVES, 128, CL_TRI_DOUBLE | CL_TRI_DETAIL);
        cl_mesh_triangle(m, a, d, c, OG_MAT_LEAVES, 128, CL_TRI_DOUBLE | CL_TRI_DETAIL);
        for (int i = 0; i < 5; i++) {
            float t0 = (float)i * 1.256637f, t1 = t0 + .85f, tm = t0 + .42f;
            float center[3] = {0, .49f, 0};
            float p0[3] = {cosf(t0) * .08f, .49f, sinf(t0) * .08f};
            float p1[3] = {cosf(tm) * .23f, .53f, sinf(tm) * .23f};
            float p2[3] = {cosf(t1) * .08f, .49f, sinf(t1) * .08f};
            cl_mesh_triangle(m, center, p1, p0, OG_MAT_FLOWER, 128, CL_TRI_DOUBLE | CL_TRI_DETAIL);
            cl_mesh_triangle(m, center, p2, p1, OG_MAT_FLOWER, 140, CL_TRI_DOUBLE | CL_TRI_DETAIL);
        }
        cl_mesh_box(m, -.055f, .48f, -.055f, .055f, .56f, .055f, OG_MAT_SNOW, 128, 63);
        break;
    }
    case CL_MODEL_VEHICLE:
        /* A parked handcart used only as scenery. */
        cl_mesh_box(m, -.65f, .35f, -1.0f, .65f, .55f, 1.0f, OG_MAT_WOOD, 128, 63);
        cl_mesh_box(m, -.65f, .55f, -1.0f, -.53f, .95f, 1.0f, OG_MAT_WOOD, 145, 63);
        cl_mesh_box(m, .53f, .55f, -1.0f, .65f, .95f, 1.0f, OG_MAT_WOOD, 145, 63);
        cl_mesh_box(m, -.53f, .55f, .88f, .53f, .95f, 1.0f, OG_MAT_WOOD, 135, 63);
        cl_mesh_box(m, -.85f, 0, -.4f, -.65f, .8f, .4f, OG_MAT_ROAD, 75, 63);
        cl_mesh_box(m, .65f, 0, -.4f, .85f, .8f, .4f, OG_MAT_ROAD, 75, 63);
        cl_mesh_box(m, -.45f, .4f, -1.8f, -.35f, .5f, -1.0f, OG_MAT_WOOD, 110, 63);
        cl_mesh_box(m, .35f, .4f, -1.8f, .45f, .5f, -1.0f, OG_MAT_WOOD, 110, 63);
        cl_mesh_box(m, -.4f, .55f, -.3f, .3f, 1.05f, .4f, OG_MAT_CLOTH, 128, 63);
        break;
    default: break;
    }
    cl_mesh_shrink(m);
}

static bool generate_sound(ClSound *s, int id) {
    static const float durations[CL_SND_COUNT] = {.12f, .22f, .18f, .16f, .28f, .20f, .045f, 4.0f, .18f, .9f, .3f};
    uint32_t rate = 22050;
    uint32_t count = (uint32_t)(durations[id] * (float)rate);
    int16_t *samples = (int16_t *)og_alloc((size_t)count * sizeof(int16_t));
    if (!samples) return false;
    uint64_t rng = 0x1234567ULL + (uint64_t)id * 7919;
    float low = 0, lower = 0;
    const float tau = 6.283185307f;
    for (uint32_t i = 0; i < count; i++) {
        float t = (float)i / (float)rate;
        float u = (float)i / (float)count;
        rng = og_mix64(rng);
        float noise = (float)((rng >> 40) & 0xffff) / 32768.0f - 1.0f;
        low += .18f * (noise - low);
        lower += .025f * (noise - lower);
        float env = (1 - u) * (1 - u) * OG_MIN(1.0f, t * 400);
        float v = 0;
        switch (id) {
        case CL_SND_STEP: v = (low * 1.5f + sinf(tau * 95 * t) * .25f) * env * .55f; break;
        case CL_SND_JUMP: v = (sinf(tau * (180 * t + 260 * t * t)) * .35f + low * .3f) * env; break;
        case CL_SND_LAND: v = (lower * 3 + sinf(tau * 70 * t) * .5f) * env * .7f; break;
        case CL_SND_PLACE: v = (sinf(tau * 155 * t) * .45f + sinf(tau * 310 * t) * .2f + low * .5f) * env; break;
        case CL_SND_COLLECT:
            v = (sinf(tau * (u < .4f ? 440 : 660) * t) * .3f + sinf(tau * 880 * t) * .12f) * env;
            break;
        case CL_SND_DIG: v = (low * 1.8f + noise * .15f + sinf(tau * 110 * t) * .2f) * env * .65f; break;
        case CL_SND_CLICK: v = sinf(tau * 720 * t) * env * .25f; break;
        case CL_SND_AMBIENT: {
            float wind = .55f + .25f * sinf(tau * t / 4.0f) + .15f * sinf(tau * 3 * t / 4.0f);
            float drone = sinf(tau * 110 * t) * .035f + sinf(tau * 165 * t) * .025f +
                          sinf(tau * 220 * t) * .015f;
            float chirp = 0;
            if (t > 1.1f && t < 1.45f) {
                float q = (t - 1.1f) / .35f;
                chirp = sinf(tau * (1250 * q * .35f + 180 * q * q)) * sinf(3.14159265f * q) * .08f;
            }
            if (t > 2.7f && t < 2.98f) {
                float q = (t - 2.7f) / .28f;
                chirp = sinf(tau * 1500 * t) * sinf(3.14159265f * q) * .06f;
            }
            v = lower * 2.2f * wind + drone + chirp;
            /* Crossfade-like taper prevents a discontinuity at the loop boundary. */
            float edge = OG_MIN(1.0f, OG_MIN(t, 4.0f - t) * 20.0f);
            v *= OG_MAX(edge, 0.0f);
            break;
        }
        case CL_SND_ERROR: v = sinf(tau * 140 * t) * env * .3f; break;
        case CL_SND_CRASH: {
            /* A dull blow, bending metal, then falling glass. */
            static const float metal[5] = {187, 331, 522, 887, 1433};
            float ring = 0;
            for (int k = 0; k < 5; k++) ring += sinf(tau * metal[k] * t) * expf(-t * (6 + 3 * (float)k));
            float glass = t > .12f && (rng & 1023) < 12 ? noise : 0;
            v = lower * 3.2f * expf(-t * 9) + low * 2.2f * expf(-t * 14) + noise * .3f * expf(-t * 22) +
                ring * .13f + glass * .35f * (1 - u);
            v = OG_CLAMP(v, -1.0f, 1.0f) * OG_MIN(1.0f, t * 400) * OG_MIN(1.0f, (1 - u) * 6);
            break;
        }
        case CL_SND_DOOR: {
            /* The door meets the frame, then the lock closes. */
            float later = t - .055f;
            v = (sinf(tau * 78 * t) * .7f + low * 1.3f) * expf(-t * 26);
            if (later > 0) v += (sinf(tau * 610 * later) * .1f + low * .9f) * expf(-later * 60);
            v *= OG_MIN(1.0f, t * 400);
            break;
        }
        default: break;
        }
        v = OG_CLAMP(v, -1.0f, 1.0f);
        samples[i] = (int16_t)(v * 30000);
    }
    cl_sound_free(s);
    s->samples = samples; s->count = count; s->sample_rate = rate;
    return true;
}

/* ---------- Cache and layered hot reload ---------- */

#define ASSET_COUNT (1 + CL_MODEL_COUNT + CL_SND_COUNT)

static const char *asset_name(int i) {
    if (i == 0) return "materials.ogmat";
    if (i <= CL_MODEL_COUNT) return model_names[i - 1];
    return sound_names[i - 1 - CL_MODEL_COUNT];
}

static bool decode_asset(ClAssets *a, int i, const uint8_t *data, size_t len) {
    if (i == 0) return cl_materials_decode(&a->materials, data, len);
    if (i <= CL_MODEL_COUNT) {
        ClMesh m = {0};
        if (!cl_mesh_decode(&m, data, len)) return false;
        /* Decorative models are bounded to keep chunk geometry local. */
        bool ok = m.vertex_count <= 4096 && m.tri_count <= 4096;
        for (int k = 0; k < 3 && ok; k++)
            if (m.min[k] < -8 || m.max[k] > 8) ok = false;
        if (!ok) { cl_mesh_free(&m); return false; }
        cl_mesh_free(&a->models[i - 1]);
        a->models[i - 1] = m;
        return true;
    }
    return cl_sound_decode(&a->sounds[i - 1 - CL_MODEL_COUNT], data, len);
}

static bool generate_asset(ClAssets *a, int i) {
    if (i == 0) { generate_materials(&a->materials); return true; }
    if (i <= CL_MODEL_COUNT) {
        generate_model(&a->models[i - 1], i - 1);
        return !a->models[i - 1].failed;
    }
    return generate_sound(&a->sounds[i - 1 - CL_MODEL_COUNT], i - 1 - CL_MODEL_COUNT);
}

static bool encode_asset(const ClAssets *a, int i, OgWriter *w) {
    if (i == 0) return cl_materials_encode(&a->materials, w);
    if (i <= CL_MODEL_COUNT) return cl_mesh_encode(&a->models[i - 1], w);
    return cl_sound_encode(&a->sounds[i - 1 - CL_MODEL_COUNT], w);
}

static bool load_base(ClAssets *a, int i, uint64_t *used) {
    char path[CL_PATH];
    uint8_t *data = NULL; size_t len = 0;
    bool have_path = a->cache_dir[0] && og_path(path, sizeof(path), a->cache_dir, asset_name(i));
    if (a->cache_enabled && have_path && og_file_read(path, &data, &len, CL_ASSET_MAX + HEADER_SIZE)) {
        bool ok = decode_asset(a, i, data, len);
        og_free(data);
        if (ok) {
            a->cache_hits++;
            if (used) *used += len;
            return true;
        }
    }
    if (!generate_asset(a, i)) return false;
    if (a->cache_enabled && have_path) {
        OgWriter w; og_writer_init(&w, CL_ASSET_MAX + HEADER_SIZE);
        if (encode_asset(a, i, &w)) {
            uint64_t current = used ? *used : 0;
            if (current + w.len <= a->cache_limit && og_mkdirs(a->cache_dir) &&
                og_file_write_atomic(path, w.data, w.len, false)) {
                a->cache_writes++;
                if (used) *used += w.len;
            }
        }
        og_writer_free(&w);
    }
    return true;
}

static uint64_t fingerprint(const uint8_t *data, size_t len) {
    uint8_t h[32];
    og_hash(h, data, len);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)h[i] << (8 * i);
    return v < 3 ? v + 3 : v;
}
/* Fingerprints 0 = missing, 1 = unreadable. */

static uint64_t observe(const char *dir, int i) {
    char path[CL_PATH];
    if (!dir[0] || !og_path(path, sizeof(path), dir, asset_name(i)) || !og_file_exists(path)) return 0;
    uint8_t *data = NULL; size_t len = 0;
    if (!og_file_read(path, &data, &len, CL_ASSET_MAX + HEADER_SIZE)) return 1;
    uint64_t f = fingerprint(data, len);
    og_free(data);
    return f;
}

static bool apply_asset(ClAssets *a, int i) {
    const char *layers[2] = {a->live_dir, a->managed_dir};
    for (int l = 0; l < 2; l++) {
        char path[CL_PATH];
        if (!layers[l][0] || !og_path(path, sizeof(path), layers[l], asset_name(i))) continue;
        if (!og_file_exists(path)) continue;
        uint8_t *data = NULL; size_t len = 0;
        bool ok = og_file_read(path, &data, &len, CL_ASSET_MAX + HEADER_SIZE) &&
                  (l == 0 || !a->verify_managed || a->verify_managed(a->verify_user, asset_name(i), data, len)) &&
                  decode_asset(a, i, data, len);
        og_free(data);
        if (!ok) {
            a->errors++;
            snprintf(a->status, sizeof(a->status), "Rejected incompatible or invalid asset: %.100s", asset_name(i));
        }
        return ok;
    }
    /* No override remains: restore generated defaults without rewriting cache. */
    return generate_asset(a, i);
}

bool cl_assets_reload(ClAssets *a, bool force) {
    bool changed = false;
    for (int i = 0; i < ASSET_COUNT; i++) {
        uint64_t now[2] = {observe(a->managed_dir, i), observe(a->live_dir, i)};
        if (force || now[0] != a->observed[0][i] || now[1] != a->observed[1][i]) {
            a->observed[0][i] = now[0];
            a->observed[1][i] = now[1];
            if (apply_asset(a, i)) changed = true;
        }
    }
    if (changed) {
        a->generation++;
        a->reloads++;
    }
    return changed;
}

bool cl_assets_init(ClAssets *a, const char *data_dir, bool cache_enabled, uint64_t cache_limit) {
    memset(a, 0, sizeof(*a));
    a->cache_enabled = cache_enabled;
    a->cache_limit = cache_limit;
    if (data_dir && data_dir[0]) {
        if (!og_path(a->cache_dir, sizeof(a->cache_dir), data_dir, "cache/assets-v1") ||
            !og_path(a->live_dir, sizeof(a->live_dir), data_dir, "live")) return false;
    }
    generate_materials(&a->materials);
    uint64_t used = 0;
    for (int i = 0; i < ASSET_COUNT; i++) {
        if (!load_base(a, i, &used)) { cl_assets_free(a); return false; }
    }
    a->initialized = true;
    cl_assets_reload(a, false);
    return true;
}

void cl_assets_free(ClAssets *a) {
    for (int i = 0; i < CL_MODEL_COUNT; i++) cl_mesh_free(&a->models[i]);
    for (int i = 0; i < CL_SND_COUNT; i++) cl_sound_free(&a->sounds[i]);
    memset(a, 0, sizeof(*a));
}

bool cl_assets_replaced(const ClAssets *a, ClSoundId sound) {
    int i = 1 + CL_MODEL_COUNT + (int)sound;
    return a->observed[0][i] > 1 || a->observed[1][i] > 1;
}

bool cl_assets_export(const ClAssets *a, const char *directory) {
    if (!og_mkdirs(directory)) return false;
    bool ok = true;
    for (int i = 0; i < ASSET_COUNT; i++) {
        char path[CL_PATH];
        OgWriter w; og_writer_init(&w, CL_ASSET_MAX + HEADER_SIZE);
        bool one = og_path(path, sizeof(path), directory, asset_name(i)) &&
                   encode_asset(a, i, &w) && og_file_write_atomic(path, w.data, w.len, false);
        og_writer_free(&w);
        ok = ok && one;
    }
    return ok;
}
