#include "og/client.h"

#define HASH_MASK 1023

static unsigned chunk_hash(int32_t cx, int32_t cz) {
    uint64_t h = og_mix64(((uint64_t)(uint32_t)cx << 32) | (uint32_t)cz);
    return (unsigned)h & HASH_MASK;
}

static void rebuild_table(ClStream *s) {
    memset(s->table, 0, sizeof(s->table));
    for (int i = 0; i < CL_MAX_CHUNKS; i++) {
        if (!s->chunks[i].used) continue;
        unsigned h = chunk_hash(s->chunks[i].cx, s->chunks[i].cz);
        while (s->table[h]) h = (h + 1) & HASH_MASK;
        s->table[h] = (uint16_t)(i + 1);
    }
}

ClChunk *cl_stream_find(ClStream *s, int32_t cx, int32_t cz) {
    if (!s->chunks) return NULL;
    unsigned h = chunk_hash(cx, cz);
    for (int n = 0; n < 1024; n++) {
        uint16_t slot = s->table[h];
        if (!slot) return NULL;
        ClChunk *c = &s->chunks[slot - 1];
        if (c->cx == cx && c->cz == cz) return c;
        h = (h + 1) & HASH_MASK;
    }
    return NULL;
}

bool cl_stream_init(ClStream *s) {
    memset(s, 0, sizeof(*s));
    s->chunks = (ClChunk *)og_calloc(CL_MAX_CHUNKS, sizeof(ClChunk));
    return s->chunks != NULL;
}

static size_t mesh_size(const ClMesh *m) {
    return (size_t)m->vertex_cap * sizeof(ClVertex) + (size_t)m->tri_cap * sizeof(ClTri);
}

static void unload(ClStream *s, ClChunk *c, OgSession *session) {
    if (!c->used) return;
    if (!c->ready && session) og_session_cancel_terrain(session, c->cx, c->cz);
    s->mesh_bytes -= mesh_size(&c->mesh);
    cl_mesh_free(&c->mesh);
    memset(c, 0, sizeof(*c));
    s->unloaded++;
}

void cl_stream_clear(ClStream *s, OgSession *session) {
    if (!s->chunks) return;
    for (int i = 0; i < CL_MAX_CHUNKS; i++) unload(s, &s->chunks[i], session);
    memset(s->table, 0, sizeof(s->table));
    s->revision_valid = false;
    s->pending = 0;
    s->mesh_bytes = 0;
}

void cl_stream_free(ClStream *s, OgSession *session) {
    cl_stream_clear(s, session);
    og_free(s->chunks);
    memset(s, 0, sizeof(*s));
}

void cl_stream_invalidate(ClStream *s) {
    if (!s->chunks) return;
    for (int i = 0; i < CL_MAX_CHUNKS; i++)
        if (s->chunks[i].used) s->chunks[i].dirty = true;
}

static void quad(ClMesh *m, const float a[3], const float b[3], const float c[3], const float d[3],
                 uint8_t mat, uint8_t tint, uint8_t flags) {
    cl_mesh_triangle(m, a, b, c, mat, tint, flags);
    cl_mesh_triangle(m, a, c, d, mat, tint, flags);
}

static void local_box(ClMesh *m, const OgAABB *b, int32_t bx, int32_t bz, uint8_t mat, uint8_t tint) {
    cl_mesh_box(m, (float)(b->min.x - bx), (float)b->min.y, (float)(b->min.z - bz),
                (float)(b->max.x - bx), (float)b->max.y, (float)(b->max.z - bz), mat, tint, 63);
}

static void house(ClMesh *m, const OgObject *o, int32_t bx, int32_t bz) {
    OgAABB boxes[8];
    int n = og_object_boxes(o, boxes);
    static const uint8_t wall_tints[4] = {128, 145, 112, 158};
    uint8_t tint = wall_tints[o->variant & 3];
    for (int i = 0; i < n; i++)
        local_box(m, &boxes[i], bx, bz, i == 5 ? OG_MAT_ROOF : OG_MAT_BRICK, i == 5 ? 128 : tint);

    float x = (float)(o->x - bx), y = (float)o->y, z = (float)(o->z - bz);
    float a = x - 3, b = x + 4, c = z - 3, d = z + 4;
    /* Floor is a thin visual layer; the underlying terrain remains the walking surface. */
    float f0[3] = {a + .25f, y + .015f, c + .25f};
    float f1[3] = {a + .25f, y + .015f, d - .25f};
    float f2[3] = {b - .25f, y + .015f, d - .25f};
    float f3[3] = {b - .25f, y + .015f, c + .25f};
    quad(m, f0, f1, f2, f3, OG_MAT_WOOD, 135, 0);

    /* Timber framing and inset-looking windows sit just outside the walls. */
    for (int i = 0; i < 4; i++) {
        float px = (i & 1) ? b - .12f : a - .04f;
        float pz = (i & 2) ? d - .12f : c - .04f;
        cl_mesh_box(m, px, y, pz, px + .16f, y + 3, pz + .16f, OG_MAT_WOOD, 100, 63);
    }
    float windows[2] = {x - 1.8f, x + 2.7f};
    for (int i = 0; i < 2; i++) {
        float wx = windows[i];
        cl_mesh_box(m, wx - .65f, y + 1.05f, c - .035f, wx + .65f, y + 2.15f, c, OG_MAT_WOOD, 95, 63);
        cl_mesh_box(m, wx - .52f, y + 1.17f, c - .05f, wx + .52f, y + 2.03f, c - .035f, OG_MAT_CLOTH, 105, 63);
        cl_mesh_box(m, wx - .04f, y + 1.17f, c - .065f, wx + .04f, y + 2.03f, c - .05f, OG_MAT_SAND, 140, 63);
        cl_mesh_box(m, wx - .72f, y + .98f, c - .16f, wx + .72f, y + 1.08f, c, OG_MAT_WOOD, 140, 63);
    }
    for (int side = 0; side < 2; side++) {
        float wx0 = side ? b : a - .04f;
        float wx1 = side ? b + .04f : a;
        for (int j = 0; j < 2; j++) {
            float wz = z - 1.3f + (float)j * 3.0f;
            cl_mesh_box(m, wx0, y + 1.1f, wz - .7f, wx1, y + 2.15f, wz + .7f, OG_MAT_WOOD, 100, 63);
            float inner0 = side ? b + .04f : a - .055f;
            float inner1 = side ? b + .055f : a - .04f;
            cl_mesh_box(m, inner0, y + 1.22f, wz - .57f, inner1, y + 2.03f, wz + .57f, OG_MAT_CLOTH, 115, 63);
        }
        /* Interior window panels. */
        float ix0 = side ? b - .27f : a + .25f;
        float ix1 = side ? b - .25f : a + .27f;
        cl_mesh_box(m, ix0, y + 1.2f, z, ix1, y + 2.1f, z + 1.2f, OG_MAT_CLOTH, 140, 63);
    }
    /* Door frame follows the collision opening. */
    cl_mesh_box(m, x - .08f, y, c - .06f, x, y + 2.3f, c + .25f, OG_MAT_WOOD, 100, 63);
    cl_mesh_box(m, x + 1.5f, y, c - .06f, x + 1.58f, y + 2.3f, c + .25f, OG_MAT_WOOD, 100, 63);

    /* Low hipped roof above the structural ceiling. */
    float l = a - .45f, r = b + .45f, f = c - .45f, k = d + .45f;
    float base = y + 3.4f, top = y + 4.65f;
    float p0[3] = {l, base, f}, p1[3] = {r, base, f};
    float p2[3] = {r, base, k}, p3[3] = {l, base, k};
    float q0[3] = {x - 1.5f, top, z + .5f}, q1[3] = {x + 2.5f, top, z + .5f};
    uint8_t roof = (o->variant & 1) ? OG_MAT_CLOTH : OG_MAT_ROOF;
    quad(m, p0, q0, q1, p1, roof, 128, 0);
    quad(m, p2, q1, q0, p3, roof, 128, 0);
    cl_mesh_triangle(m, p1, q1, p2, roof, 120, 0);
    cl_mesh_triangle(m, p3, q0, p0, roof, 120, 0);
    cl_mesh_box(m, x + 1.7f, y + 3.8f, z + 1.4f, x + 2.4f, y + 5.0f, z + 2.1f, OG_MAT_STONE, 115, 63);
}

static void object_mesh(ClMesh *m, const OgObject *o, int32_t bx, int32_t bz,
                        const ClAssets *assets, bool low) {
    float x = (float)(o->x - bx) + .5f, y = (float)o->y, z = (float)(o->z - bz) + .5f;
    OgAABB boxes[8];
    int n = og_object_boxes(o, boxes);
    uint64_t h = og_mix64(((uint64_t)(uint32_t)o->x << 32) ^ (uint32_t)o->z ^ o->variant);
    switch (o->type) {
    case OG_OBJ_HOUSE:
        house(m, o, bx, bz);
        break;
    case OG_OBJ_TREE: {
        local_box(m, &boxes[0], bx, bz, OG_MAT_WOOD, 115);
        uint32_t start = m->tri_count;
        float scale = .85f + (float)(o->variant % 7) * .045f;
        cl_mesh_append(m, &assets->models[CL_MODEL_CANOPY], x, y, z, scale, o->variant & 3, 0);
        int delta = (int)(h % 31) - 15;
        for (uint32_t i = start; i < m->tri_count; i++)
            m->tris[i].tint = (uint8_t)OG_CLAMP((int)m->tris[i].tint + delta, 0, 255);
        break;
    }
    case OG_OBJ_ROCK:
        if (n) {
            local_box(m, &boxes[0], bx, bz, OG_MAT_STONE, (uint8_t)(112 + o->variant % 30));
            /* Small moss patch on the upper surface. */
            if (o->variant & 1) {
                float yy = (float)boxes[0].max.y + .008f;
                float p0[3] = {x - .35f, yy, z - .25f}, p1[3] = {x - .3f, yy, z + .3f};
                float p2[3] = {x + .3f, yy, z + .2f}, p3[3] = {x + .2f, yy, z - .3f};
                quad(m, p0, p1, p2, p3, OG_MAT_GRASS, 115, 0);
            }
        }
        break;
    case OG_OBJ_FURNITURE:
        if (n) {
            const OgAABB *b = &boxes[0];
            float x0 = (float)(b->min.x - bx), x1 = (float)(b->max.x - bx);
            float z0 = (float)(b->min.z - bz), z1 = (float)(b->max.z - bz);
            float y0 = (float)b->min.y, y1 = (float)b->max.y;
            /* Cabinet body matches the collision volume. */
            cl_mesh_box(m, x0, y0, z0, x1, y1 - .08f, z1, OG_MAT_WOOD, 112, 63);
            cl_mesh_box(m, x0, y1 - .08f, z0, x1, y1, z1, OG_MAT_WOOD, 150, 63);
            cl_mesh_box(m, x0 + .08f, y0 + .12f, z1, x - .04f, y1 - .16f, z1 + .015f, OG_MAT_CLOTH, 125, 63);
            cl_mesh_box(m, x + .04f, y0 + .12f, z1, x1 - .08f, y1 - .16f, z1 + .015f, OG_MAT_CLOTH, 125, 63);
            cl_mesh_box(m, x - .12f, y1, z - .1f, x + .12f, y1 + .22f, z + .1f, OG_MAT_CRYSTAL, 140, 63);
        }
        break;
    case OG_OBJ_GRASS:
        if (!low)
            cl_mesh_append(m, &assets->models[CL_MODEL_GRASS], x, y, z,
                           .8f + (float)(o->variant % 5) * .12f, o->variant & 3, CL_TRI_DETAIL);
        break;
    case OG_OBJ_FLOWER:
        if (!low) {
            uint32_t start = m->tri_count;
            cl_mesh_append(m, &assets->models[CL_MODEL_FLOWER], x, y, z, 1, o->variant & 3, CL_TRI_DETAIL);
            /* Flower tint encodes a palette selection in the upper bits. */
            for (uint32_t i = start; i < m->tri_count; i++)
                if (m->tris[i].material == OG_MAT_FLOWER)
                    m->tris[i].tint = (uint8_t)(32 + (o->variant % 4) * 56);
        }
        break;
    default: break;
    }
}

static bool terrain_mesh(ClMesh *m, const OgWorld *w, const OgTerrain *t) {
    const int N = OG_CHUNK_SIZE + 1;
    uint32_t nv = (uint32_t)(N * N);
    uint32_t nt = OG_CHUNK_SIZE * OG_CHUNK_SIZE * 2;
    m->vertices = (ClVertex *)og_alloc(nv * sizeof(ClVertex));
    m->tris = (ClTri *)og_alloc(nt * sizeof(ClTri));
    if (!m->vertices || !m->tris) { m->failed = true; return false; }
    m->vertex_cap = nv; m->tri_cap = nt;
    m->vertex_count = nv;
    int32_t bx = t->cx * OG_CHUNK_SIZE, bz = t->cz * OG_CHUNK_SIZE;
    bool edited[OG_CHUNK_SIZE + 1][OG_CHUNK_SIZE + 1];
    for (int z = 0; z < N; z++) {
        for (int x = 0; x < N; x++) {
            int h = t->heights[z * N + x];
            const OgEdit *e = w->edit_count ? og_world_edit(w, OG_EDIT_TERRAIN, bx + x, 0, bz + z) : NULL;
            edited[z][x] = e != NULL;
            if (e) h = e->height;
            ClVertex *v = &m->vertices[z * N + x];
            v->x = (int16_t)(x * 64);
            v->y = (int16_t)OG_CLAMP(h * 64, -32768, 32767);
            v->z = (int16_t)(z * 64);
        }
    }
    for (int z = 0; z < OG_CHUNK_SIZE; z++) {
        for (int x = 0; x < OG_CHUNK_SIZE; x++) {
            int ia = z * N + x, ib = ia + 1, ic = ia + N, id = ic + 1;
            int idx[2][3] = {{ia, id, ib}, {ia, ic, id}};
            uint8_t mat = t->materials[z * OG_CHUNK_SIZE + x];
            if (mat == OG_MAT_AIR || mat >= OG_MAT_COUNT) mat = OG_MAT_GRASS;
            if (edited[z][x] || edited[z][x + 1] || edited[z + 1][x] || edited[z + 1][x + 1]) {
                int h = m->vertices[ia].y / 64;
                if (mat != OG_MAT_ROAD) mat = h <= 0 ? OG_MAT_SAND : OG_MAT_SOIL;
            }
            uint64_t h = og_mix64(((uint64_t)(uint32_t)(bx + x) << 32) ^ (uint32_t)(bz + z) ^ t->seed);
            uint8_t tint = (uint8_t)(121 + h % 15);
            for (int j = 0; j < 2; j++) {
                float p[3][3];
                ClTri *tr = &m->tris[m->tri_count++];
                for (int k = 0; k < 3; k++) {
                    ClVertex v = m->vertices[idx[j][k]];
                    tr->v[k] = (uint16_t)idx[j][k];
                    p[k][0] = v.x / 64.0f; p[k][1] = v.y / 64.0f; p[k][2] = v.z / 64.0f;
                }
                float ux = p[1][0] - p[0][0], uy = p[1][1] - p[0][1], uz = p[1][2] - p[0][2];
                float vx = p[2][0] - p[0][0], vy = p[2][1] - p[0][1], vz = p[2][2] - p[0][2];
                float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
                float len = sqrtf(nx * nx + ny * ny + nz * nz);
                float d = (-.42f * nx + .82f * ny - .39f * nz) / len;
                float light = .60f + .12f * ny / len + .38f * OG_MAX(d, 0);
                tr->material = mat;
                tr->shade = (uint8_t)OG_CLAMP((int)(light * 220 + .5f), 0, 255);
                tr->tint = tint;
                tr->flags = 0;
                if (fabsf(ny / len) < .72f && tr->material == OG_MAT_GRASS) tr->material = OG_MAT_STONE;
            }
        }
    }
    return true;
}

static void partition(ClMesh *m) {
    if (!m->tri_count || m->failed) return;
    uint32_t counts[3] = {0, 0, 0};
    for (uint32_t i = 0; i < m->tri_count; i++) {
        uint8_t f = m->tris[i].flags;
        counts[(f & CL_TRI_WATER) ? 2 : (f & CL_TRI_DETAIL) ? 1 : 0]++;
    }
    ClTri *tmp = (ClTri *)og_alloc((size_t)m->tri_count * sizeof(ClTri));
    if (!tmp) return; /* Renderer also checks flags, so ordering is only an optimization. */
    uint32_t pos[3] = {0, counts[0], counts[0] + counts[1]};
    for (uint32_t i = 0; i < m->tri_count; i++) {
        uint8_t f = m->tris[i].flags;
        tmp[pos[(f & CL_TRI_WATER) ? 2 : (f & CL_TRI_DETAIL) ? 1 : 0]++] = m->tris[i];
    }
    memcpy(m->tris, tmp, (size_t)m->tri_count * sizeof(ClTri));
    og_free(tmp);
}

bool cl_build_chunk(ClMesh *out, const OgWorld *w, const OgTerrain *t,
                    const ClAssets *assets, bool low_spec) {
    ClMesh m = {0};
    int32_t bx = t->cx * 16, bz = t->cz * 16;
    if (!terrain_mesh(&m, w, t)) { cl_mesh_free(out); return false; }

    for (int i = 0; i < t->object_count && i < OG_CHUNK_OBJECTS; i++) {
        const OgObject *o = &t->objects[i];
        if (w->edit_count && og_world_edit(w, OG_EDIT_OBJECT, o->x, 0, o->z)) continue;
        OgObject obj = *o;
        if (obj.type == OG_OBJ_GRASS || obj.type == OG_OBJ_FLOWER) {
            int lx = obj.x - bx, lz = obj.z - bz;
            if (lx >= 0 && lx <= 16 && lz >= 0 && lz <= 16) {
                const OgEdit *e = og_world_edit(w, OG_EDIT_TERRAIN, obj.x, 0, obj.z);
                if (e) obj.y = e->height;
            }
        }
        object_mesh(&m, &obj, bx, bz, assets, low_spec);
    }

    /* Parked scenery beside the starting settlement. */
    if (t->cx == 0 && t->cz == 0) {
        float vx = 4.5f, vz = 4.0f;
        float vy = (float)og_world_height(w, vx, vz);
        cl_mesh_append(&m, &assets->models[CL_MODEL_VEHICLE], vx, vy, vz, 1, 0, 0);
    }

    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        if (e->kind != OG_EDIT_BLOCK || !e->value ||
            og_floor_div(e->x, 16) != t->cx || og_floor_div(e->z, 16) != t->cz) continue;
        float x = (float)(e->x - bx), y = (float)e->y, z = (float)(e->z - bz);
        if (e->value == OG_MAT_WATER) {
            float p0[3] = {x, y + .9f, z}, p1[3] = {x, y + .9f, z + 1};
            float p2[3] = {x + 1, y + .9f, z + 1}, p3[3] = {x + 1, y + .9f, z};
            quad(&m, p0, p1, p2, p3, OG_MAT_WATER, 128, CL_TRI_WATER | CL_TRI_DOUBLE);
            continue;
        }
        unsigned mask = 0;
        static const int dirs[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
        for (int f = 0; f < 6; f++)
            if (!og_world_solid(w, e->x + dirs[f][0], e->y + dirs[f][1], e->z + dirs[f][2]))
                mask |= 1u << f;
        cl_mesh_box(&m, x, y, z, x + 1, y + 1, z + 1, e->value, 128, mask);
    }

    for (int z = 0; z < 16; z++) {
        for (int x = 0; x < 16; x++) {
            int ids[4] = {z * 17 + x, z * 17 + x + 1, (z + 1) * 17 + x, (z + 1) * 17 + x + 1};
            bool wet = false;
            for (int k = 0; k < 4; k++) if (m.vertices[ids[k]].y < 0) wet = true;
            if (!wet) continue;
            float p0[3] = {(float)x, 0, (float)z}, p1[3] = {(float)x, 0, (float)z + 1};
            float p2[3] = {(float)x + 1, 0, (float)z + 1}, p3[3] = {(float)x + 1, 0, (float)z};
            quad(&m, p0, p1, p2, p3, OG_MAT_WATER, 128, CL_TRI_WATER | CL_TRI_DOUBLE);
        }
    }
    if (m.failed) { cl_mesh_free(&m); return false; }
    partition(&m);
    cl_mesh_shrink(&m);
    cl_mesh_free(out);
    *out = m;
    return true;
}

void cl_build_character(ClMesh *m, uint32_t variant, float animation) {
    cl_mesh_free(m);
    float swing = sinf(animation) * .16f;
    uint8_t shirt = (variant & 1) ? OG_MAT_ROOF : OG_MAT_CLOTH;
    uint8_t tint = (uint8_t)(110 + (variant % 5) * 12);
    cl_mesh_box(m, -.23f, 0, -.12f + swing, -.04f, .72f, .12f + swing, OG_MAT_WOOD, 85, 63);
    cl_mesh_box(m, .04f, 0, -.12f - swing, .23f, .72f, .12f - swing, OG_MAT_WOOD, 85, 63);
    cl_mesh_box(m, -.29f, .70f, -.18f, .29f, 1.32f, .18f, shirt, tint, 63);
    cl_mesh_box(m, -.46f, .76f, -.12f - swing, -.29f, 1.28f, .12f - swing, shirt, tint, 63);
    cl_mesh_box(m, .29f, .76f, -.12f + swing, .46f, 1.28f, .12f + swing, shirt, tint, 63);
    cl_mesh_box(m, -.21f, 1.32f, -.20f, .21f, 1.73f, .20f, OG_MAT_SAND, 140, 63);
    cl_mesh_box(m, -.23f, 1.64f, -.22f, .23f, 1.78f, .22f, OG_MAT_WOOD, 90, 63);
    cl_mesh_box(m, -.23f, 1.40f, -.22f, .23f, 1.68f, -.16f, OG_MAT_WOOD, 90, 63);
    cl_mesh_box(m, -.12f, 1.49f, .20f, -.05f, 1.55f, .22f, OG_MAT_WOOD, 60, 63);
    cl_mesh_box(m, .05f, 1.49f, .20f, .12f, 1.55f, .22f, OG_MAT_WOOD, 60, 63);
    cl_mesh_box(m, -.20f, .80f, -.32f, .20f, 1.25f, -.18f, OG_MAT_LEAVES, 110, 63);
    cl_mesh_shrink(m);
}

/* Recompute signatures in place. Each chunk stores its previous signature;
 * accumulate into a temporary array to avoid invalidating unchanged chunks. */
static bool update_signatures(ClStream *s, const OgWorld *w) {
    uint64_t *sig = (uint64_t *)og_calloc(CL_MAX_CHUNKS, sizeof(uint64_t));
    if (!sig) {
        cl_stream_invalidate(s);
        return false;
    }
    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        uint64_t h = og_mix64(((uint64_t)(uint32_t)e->x << 32) | (uint32_t)e->z);
        h = og_mix64(h ^ ((uint64_t)(uint32_t)e->y << 32) ^
                     ((uint64_t)(uint16_t)e->height << 16) ^ ((uint64_t)e->kind << 8) ^ e->value);
        int32_t cx = og_floor_div(e->x, 16), cz = og_floor_div(e->z, 16);
        int minx = 0, maxx = 0, minz = 0, maxz = 0;
        int lx = og_floor_mod(e->x, 16), lz = og_floor_mod(e->z, 16);
        if (e->kind == OG_EDIT_TERRAIN) {
            if (lx == 0) minx = -1;
            if (lz == 0) minz = -1;
        } else if (e->kind == OG_EDIT_BLOCK) {
            if (lx == 0) minx = -1;
            if (lx == 15) maxx = 1;
            if (lz == 0) minz = -1;
            if (lz == 15) maxz = 1;
        }
        for (int dz = minz; dz <= maxz; dz++) {
            for (int dx = minx; dx <= maxx; dx++) {
                /* Diagonal neighbors do not share block faces. */
                if (e->kind == OG_EDIT_BLOCK && dx && dz) continue;
                ClChunk *c = cl_stream_find(s, cx + dx, cz + dz);
                if (c) sig[c - s->chunks] ^= h;
            }
        }
    }
    for (int i = 0; i < CL_MAX_CHUNKS; i++) {
        ClChunk *c = &s->chunks[i];
        if (!c->used) continue;
        if (c->signature != sig[i]) {
            c->signature = sig[i];
            if (c->ready) c->dirty = true;
        }
    }
    og_free(sig);
    return true;
}

static uint64_t single_signature(const OgWorld *w, int32_t cx, int32_t cz) {
    uint64_t sig = 0;
    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        int32_t ex = og_floor_div(e->x, 16), ez = og_floor_div(e->z, 16);
        bool affects = ex == cx && ez == cz;
        if (!affects && e->kind == OG_EDIT_TERRAIN) {
            affects = (e->x == (cx + 1) * 16 || ex == cx) &&
                      (e->z == (cz + 1) * 16 || ez == cz);
        } else if (!affects && e->kind == OG_EDIT_BLOCK) {
            int dx = ex - cx, dz = ez - cz;
            if (dz == 0 && dx == -1) affects = og_floor_mod(e->x, 16) == 15;
            if (dz == 0 && dx == 1) affects = og_floor_mod(e->x, 16) == 0;
            if (dx == 0 && dz == -1) affects = og_floor_mod(e->z, 16) == 15;
            if (dx == 0 && dz == 1) affects = og_floor_mod(e->z, 16) == 0;
        }
        if (affects) {
            uint64_t h = og_mix64(((uint64_t)(uint32_t)e->x << 32) | (uint32_t)e->z);
            h = og_mix64(h ^ ((uint64_t)(uint32_t)e->y << 32) ^
                         ((uint64_t)(uint16_t)e->height << 16) ^ ((uint64_t)e->kind << 8) ^ e->value);
            sig ^= h;
        }
    }
    return sig;
}

static bool terrain_valid(const OgTerrain *t, const OgWorld *w, int32_t cx, int32_t cz) {
    if (t->cx != cx || t->cz != cz || t->seed != w->seed || t->object_count > OG_CHUNK_OBJECTS) return false;
    for (int i = 0; i < 17 * 17; i++)
        if (t->heights[i] < -256 || t->heights[i] > 512) return false;
    for (int i = 0; i < 256; i++)
        if (t->materials[i] >= OG_MAT_COUNT) return false;
    for (int i = 0; i < t->object_count; i++) {
        const OgObject *o = &t->objects[i];
        if (!og_coord_valid(o->x, o->z) || og_floor_div(o->x, 16) != cx ||
            og_floor_div(o->z, 16) != cz || o->type < OG_OBJ_TREE || o->type > OG_OBJ_FURNITURE)
            return false;
    }
    return true;
}

typedef struct { int16_t dx, dz; } Offset;
static int compare_offsets(const void *a, const void *b) {
    const Offset *x = (const Offset *)a, *y = (const Offset *)b;
    int dx = x->dx * x->dx + x->dz * x->dz;
    int dy = y->dx * y->dx + y->dz * y->dz;
    if (dx != dy) return dx < dy ? -1 : 1;
    if (x->dz != y->dz) return x->dz < y->dz ? -1 : 1;
    return x->dx < y->dx ? -1 : x->dx > y->dx ? 1 : 0;
}

void cl_stream_update(ClStream *s, OgSession *session, const ClAssets *assets,
                      OgVec3 position, int radius, double budget_ms, bool immediate) {
    if (!s->chunks || !session) return;
    OgWorld *w = og_session_world(session);
    if (!w) return;
    double start = og_time();
    radius = OG_CLAMP(radius, 1, CL_MAX_CHUNK_RADIUS);
    s->radius = radius;
    int32_t pcx = og_chunk_of(position.x), pcz = og_chunk_of(position.z);
    bool table_dirty = false;

    for (int i = 0; i < CL_MAX_CHUNKS; i++) {
        ClChunk *c = &s->chunks[i];
        if (!c->used) continue;
        int64_t dx = (int64_t)c->cx - pcx, dz = (int64_t)c->cz - pcz;
        if (dx < -radius || dx > radius || dz < -radius || dz > radius ||
            dx * dx + dz * dz > (int64_t)(radius * radius + radius)) {
            unload(s, c, session);
            table_dirty = true;
        }
    }
    if (table_dirty) rebuild_table(s);

    if (!s->revision_valid || s->revision != w->revision) {
        if (update_signatures(s, w)) {
            s->revision = w->revision;
            s->revision_valid = true;
        }
    }

    Offset offsets[CL_MAX_CHUNKS];
    int count = 0;
    for (int dz = -radius; dz <= radius; dz++)
        for (int dx = -radius; dx <= radius; dx++)
            if (dx * dx + dz * dz <= radius * radius + radius) {
                offsets[count].dx = (int16_t)dx;
                offsets[count++].dz = (int16_t)dz;
            }
    qsort(offsets, (size_t)count, sizeof(Offset), compare_offsets);

    unsigned pending = 0;
    for (int i = 0; i < CL_MAX_CHUNKS; i++)
        if (s->chunks[i].used && !s->chunks[i].ready) pending++;

    s->memory_limited = false;
    int free_slot = 0;
    for (int oi = 0; oi < count; oi++) {
        int32_t cx = pcx + offsets[oi].dx, cz = pcz + offsets[oi].dz;
        int lim = OG_WORLD_LIMIT / 16;
        if (cx < -lim || cx > lim || cz < -lim || cz > lim) continue;
        ClChunk *c = cl_stream_find(s, cx, cz);
        if (c && c->ready && !c->dirty) continue;

        double now = og_time();
        if (!immediate && (now - start) * 1000 >= budget_ms) break;

        OgMemStats mem = og_mem_stats();
        if (mem.limit && mem.current > mem.limit - mem.limit / 8) {
            s->memory_limited = true;
            break;
        }

        if (!c) {
            if (!immediate && pending >= 12) continue;
            while (free_slot < CL_MAX_CHUNKS && s->chunks[free_slot].used) free_slot++;
            if (free_slot == CL_MAX_CHUNKS) break;
            c = &s->chunks[free_slot];
            memset(c, 0, sizeof(*c));
            c->used = true; c->cx = cx; c->cz = cz;
            c->requested = now;
            c->signature = single_signature(w, cx, cz);
            unsigned h = chunk_hash(cx, cz);
            while (s->table[h]) h = (h + 1) & HASH_MASK;
            s->table[h] = (uint16_t)(free_slot + 1);
            pending++;
        }

        double gen_start = og_time();
        if (!c->ready) {
            bool got = og_session_terrain(session, cx, cz, &c->terrain);
            if (got && !terrain_valid(&c->terrain, w, cx, cz)) got = false;
            if (got) {
                s->session_results++;
            } else {
                bool central = abs(offsets[oi].dx) <= 1 && abs(offsets[oi].dz) <= 1;
                double timeout = central ? .15 : .75;
                if (!immediate && now - c->requested < timeout) continue;
                og_session_cancel_terrain(session, cx, cz);
                og_generate_terrain(&c->terrain, w->seed, cx, cz);
                s->local_fallbacks++;
            }
        }

        ClMesh mesh = {0};
        if (cl_build_chunk(&mesh, w, &c->terrain, assets, s->low_spec)) {
            s->mesh_bytes -= mesh_size(&c->mesh);
            cl_mesh_free(&c->mesh);
            c->mesh = mesh;
            s->mesh_bytes += mesh_size(&c->mesh);
            if (!c->ready) {
                c->ready = true;
                s->loaded++;
                if (pending) pending--;
            } else {
                s->rebuilt++;
            }
            c->dirty = false;
        } else {
            s->memory_limited = true;
            break;
        }
        s->last_generation_ms = (og_time() - gen_start) * 1000.0;
    }
    s->pending = 0;
    for (int i = 0; i < CL_MAX_CHUNKS; i++)
        if (s->chunks[i].used && (!s->chunks[i].ready || s->chunks[i].dirty)) s->pending++;
    s->last_stream_ms = (og_time() - start) * 1000.0;
}
