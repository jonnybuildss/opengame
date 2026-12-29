#include "gl_internal.h"
#include "og/city.h"

/* The meshes of the game in the memory of the graphics card. Finished meshes never change
 * and each has its own number, so one upload is enough. */

#define FORGET_AFTER 300       /* frames without being shown */

void og_gl_vertex_array(const OgGL *gl, GLuint *vao, GLuint *vbo, const GlVertex *vertices, uint32_t count) {
    gl->glGenVertexArrays(1, vao);
    gl->glGenBuffers(1, vbo);
    gl->glBindVertexArray(*vao);
    gl->glBindBuffer(GL_ARRAY_BUFFER, *vbo);
    gl->glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)count * sizeof(*vertices)), vertices, GL_STATIC_DRAW);
    gl->glEnableVertexAttribArray(0);
    gl->glVertexAttribPointer(0, 4, GL_SHORT, GL_FALSE, sizeof(*vertices), (const void *)offsetof(GlVertex, x));
    gl->glEnableVertexAttribArray(1);
    gl->glVertexAttribPointer(1, 4, GL_BYTE, GL_TRUE, sizeof(*vertices), (const void *)offsetof(GlVertex, nx));
    gl->glEnableVertexAttribArray(2);
    gl->glVertexAttribIPointer(2, 4, GL_UNSIGNED_BYTE, sizeof(*vertices),
                               (const void *)offsetof(GlVertex, material));
    gl->glBindVertexArray(0);
}

static void free_mesh(ClGL *g, GlMesh *e) {
    g->gl.glDeleteBuffers(1, &e->vbo);
    g->gl.glDeleteVertexArrays(1, &e->vao);
    g->mesh_bytes -= (size_t)(e->solid + e->detail + e->water) * sizeof(GlVertex);
    og_free(e);
}

/* Surfaces in the same group share their normals, which makes them look round. */
static uint8_t round_group(uint8_t material) {
    switch (material) {
    case OG_MAT_LEAVES: return 1;
    case OG_MAT_GRASS: case OG_MAT_SOIL: case OG_MAT_SAND: case OG_MAT_SNOW: return 2;
    case CL_SKIN_LIGHT: case CL_SKIN_MEDIUM: case CL_SKIN_DARK: case CL_HAIR: case CL_DENIM: return 3;
    case CL_RED: case CL_BLUE: case CL_GREEN: case CL_TEAL: case CL_ORANGE: case CL_WHITE:
    case CL_SILVER: case CL_PURPLE: return 4;
    case OG_MAT_STONE: return 5;
    default: return 0;
    }
}

/* A lit window is a quad: two triangles that follow each other and share an edge. */
static bool window_pair(const ClMesh *m, uint32_t i) {
    if (i + 1 >= m->tri_count) return false;
    const ClTri *a = &m->tris[i], *b = a + 1;
    if (!(a->flags & CL_TRI_NIGHT) || !(b->flags & CL_TRI_NIGHT)) return false;
    int shared = 0;
    for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) shared += a->v[j] == b->v[k];
    return shared == 2;
}

/* In which corner of its window a vertex lies: bit 0 is right, bit 1 is up. */
static uint8_t window_corner(const ClMesh *m, uint32_t first, const ClVertex *v) {
    int x0 = 32767, x1 = -32768, y0 = 32767, y1 = -32768, z0 = 32767, z1 = -32768;
    for (int k = 0; k < 6; k++) {
        const ClVertex *p = &m->vertices[m->tris[first + (uint32_t)k / 3].v[k % 3]];
        x0 = OG_MIN(x0, p->x); x1 = OG_MAX(x1, p->x);
        y0 = OG_MIN(y0, p->y); y1 = OG_MAX(y1, p->y);
        z0 = OG_MIN(z0, p->z); z1 = OG_MAX(z1, p->z);
    }
    bool right = x1 - x0 >= z1 - z0 ? v->x * 2 > x0 + x1 : v->z * 2 > z0 + z1;
    return (uint8_t)(right | (v->y * 2 > y0 + y1) << 1);
}

typedef struct {
    int16_t x, y, z;
    uint8_t group;
    OgF3 sum;
} Corner;

static Corner *find_corner(Corner *table, uint32_t mask, const ClVertex *v, uint8_t group) {
    uint64_t h = og_mix64(((uint64_t)(uint16_t)v->x << 32) ^ ((uint64_t)(uint16_t)v->y << 16) ^
                          (uint16_t)v->z ^ ((uint64_t)group << 48));
    for (uint32_t i = (uint32_t)h & mask;; i = (i + 1) & mask) {
        Corner *c = &table[i];
        if (!c->group) {
            c->x = v->x; c->y = v->y; c->z = v->z;
            c->group = group;
            return c;
        }
        if (c->x == v->x && c->y == v->y && c->z == v->z && c->group == group) return c;
    }
}

static OgF3 face_normal(const ClMesh *m, const ClTri *t) {
    const ClVertex *a = &m->vertices[t->v[0]], *b = &m->vertices[t->v[1]], *c = &m->vertices[t->v[2]];
    return f3_norm(f3_cross(f3((float)(b->x - a->x), (float)(b->y - a->y), (float)(b->z - a->z)),
                            f3((float)(c->x - a->x), (float)(c->y - a->y), (float)(c->z - a->z))));
}

static int8_t snorm(float v) { return (int8_t)lroundf(OG_CLAMP(v, -1.0f, 1.0f) * 127.0f); }

static void add_light(GlMesh *e, GlLight light) {
    if (e->light_count < GL_MESH_LIGHTS) e->lights[e->light_count++] = light;
}

/* Lamps are triangles that shine. One light stands for all triangles of a lamp. */
static void find_lights(GlMesh *e, const ClMesh *m) {
    float head[4] = {0}, tail[4] = {0};
    for (uint32_t i = 0; i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        if (!(t->flags & CL_TRI_EMISSIVE) || (t->material != CL_LAMP && t->material != CL_SIGNAL_RED)) continue;
        float p[3] = {0};
        for (int k = 0; k < 3; k++) {
            const ClVertex *v = &m->vertices[t->v[k]];
            p[0] += v->x / (3 * CL_MESH_UNITS);
            p[1] += v->y / (3 * CL_MESH_UNITS);
            p[2] += v->z / (3 * CL_MESH_UNITS);
        }
        if (m->car) {
            float *sum = t->material == CL_LAMP ? head : tail;
            for (int k = 0; k < 3; k++) sum[k] += p[k];
            sum[3]++;
            continue;
        }
        if (t->material != CL_LAMP) continue;
        bool known = false;
        for (int k = 0; k < e->light_count; k++) {
            float dx = e->lights[k].x - p[0], dy = e->lights[k].y - p[1], dz = e->lights[k].z - p[2];
            if (dx * dx + dy * dy + dz * dz < 4.5f) known = true;
        }
        if (known) continue;
        if (p[1] > OG_CITY_GROUND + 5.0f && p[1] < OG_CITY_GROUND + 9.0f)
            add_light(e, (GlLight){p[0], p[1] - .22f, p[2], 23, 4.6f, 3.25f, 1.75f, GL_LIGHT_LAMP,
                                   0, -1, 0, .49f});
        else add_light(e, (GlLight){p[0], p[1] - 1, p[2], 9, 2.2f, 1.8f, 1.35f, GL_LIGHT_ROOM, 0, -1, 0, 0});
    }
    if (head[3] > 0)
        /* Higher than the lamps, or the light would only brush over the street. */
        add_light(e, (GlLight){head[0] / head[3], head[1] / head[3] + .7f, head[2] / head[3] + .1f, 34,
                               13, 12.2f, 10.4f, GL_LIGHT_HEAD, 0, -.17f, .985f, .83f});
    if (tail[3] > 0)
        add_light(e, (GlLight){tail[0] / tail[3], tail[1] / tail[3], tail[2] / tail[3] - .1f, 7,
                               .9f, .07f, .04f, GL_LIGHT_TAIL, 0, 0, -1, 0});
}

static GlMesh *upload(ClGL *g, const ClMesh *m) {
    uint32_t counts[3] = {0}, round = 0;
    for (uint32_t i = 0; i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        int part = t->flags & CL_TRI_WATER ? 2 : t->flags & CL_TRI_DETAIL ? 1 : 0;
        /* Triangles that are seen from both sides are stored once for each side. */
        counts[part] += t->flags & CL_TRI_DOUBLE ? 6 : 3;
        if (round_group(t->material)) round++;
    }
    uint32_t total = counts[0] + counts[1] + counts[2];
    if (total > g->scratch_capacity) {
        GlVertex *p = og_realloc(g->scratch, (size_t)total * sizeof(*p));
        if (!p) return NULL;
        g->scratch = p;
        g->scratch_capacity = total;
    }
    uint32_t slots = 16;
    while (slots < round * 6) slots *= 2;
    Corner *corners = round ? og_calloc(slots, sizeof(*corners)) : NULL;
    GlMesh *e = og_calloc(1, sizeof(*e));
    if (!e || (round && !corners)) { og_free(corners); og_free(e); return NULL; }

    for (uint32_t i = 0; round && i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        uint8_t group = round_group(t->material);
        if (!group) continue;
        OgF3 n = face_normal(m, t);
        for (int k = 0; k < 3; k++) {
            Corner *c = find_corner(corners, slots - 1, &m->vertices[t->v[k]], group);
            c->sum = f3_add(c->sum, n);
        }
    }
    uint32_t next[3] = {0, counts[0], counts[0] + counts[1]}, window = UINT32_MAX;
    for (uint32_t i = 0; i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        if (window != UINT32_MAX && i > window + 1) window = UINT32_MAX;
        if (window == UINT32_MAX && window_pair(m, i)) window = i;
        int part = t->flags & CL_TRI_WATER ? 2 : t->flags & CL_TRI_DETAIL ? 1 : 0;
        uint8_t group = round_group(t->material);
        OgF3 n = face_normal(m, t);
        float ax = fabsf(n.x), ay = fabsf(n.y), az = fabsf(n.z);
        int16_t axis = ay >= ax && ay >= az ? 1 : ax >= az ? 0 : 2;
        int low = OG_MIN(OG_MIN(m->vertices[t->v[0]].y, m->vertices[t->v[1]].y), m->vertices[t->v[2]].y);
        int high = OG_MAX(OG_MAX(m->vertices[t->v[0]].y, m->vertices[t->v[1]].y), m->vertices[t->v[2]].y);
        bool plant = part == 1 && (t->material == OG_MAT_GRASS || t->material == OG_MAT_FLOWER ||
                                   t->material == OG_MAT_LEAVES);
        const ClVertex *first = &m->vertices[m->tris[window == UINT32_MAX ? i : window].v[0]];
        uint64_t random = og_mix64((uint64_t)(uint16_t)first->x << 32 ^ (uint64_t)(uint16_t)first->y << 16 ^
                                   (uint16_t)first->z ^ (uint64_t)m->id << 48);
        GlVertex v[3];
        for (int k = 0; k < 3; k++) {
            const ClVertex *p = &m->vertices[t->v[k]];
            OgF3 smooth = n;
            if (group) {
                smooth = f3_norm(find_corner(corners, slots - 1, p, group)->sum);
                if (f3_dot(smooth, n) < .56f) smooth = n; /* keep sharp edges */
            }
            /* Blades of grass stand still where they touch the ground. */
            int8_t sway = plant ? (int8_t)(p->y == low && high > low ? 0 : 127)
                                : t->material == OG_MAT_LEAVES ? 127 : 0;
            uint8_t extra = 0;
            if (window != UINT32_MAX) {
                sway = (int8_t)(random & 127);
                extra = window_corner(m, window, p);
            }
            v[k] = (GlVertex){p->x, p->y, p->z, axis, snorm(smooth.x), snorm(smooth.y), snorm(smooth.z), sway,
                              t->material < CL_RENDER_MAT_COUNT ? t->material : OG_MAT_STONE, t->tint,
                              (uint8_t)(window != UINT32_MAX ? t->flags : t->flags & ~CL_TRI_NIGHT), extra};
        }
        for (int k = 0; k < 3; k++) g->scratch[next[part]++] = v[k];
        if (!(t->flags & CL_TRI_DOUBLE)) continue;
        for (int k = 2; k >= 0; k--) {
            GlVertex back = v[k];
            back.nx = (int8_t)-back.nx; back.ny = (int8_t)-back.ny; back.nz = (int8_t)-back.nz;
            g->scratch[next[part]++] = back;
        }
    }
    og_free(corners);

    e->id = m->id;
    e->solid = counts[0]; e->detail = counts[1]; e->water = counts[2];
    e->car = m->car;
    find_lights(e, m);
    og_gl_vertex_array(&g->gl, &e->vao, &e->vbo, g->scratch, total);
    g->mesh_bytes += (size_t)total * sizeof(GlVertex);
    return e;
}

static GlMesh **find_slot(GlMesh **table, uint32_t capacity, uint32_t id) {
    uint32_t i = id & (capacity - 1);
    while (table[i] && table[i]->id != id) i = (i + 1) & (capacity - 1);
    return &table[i];
}

/* Keep the meshes that have been shown since then, in a table that has room for more. */
static bool rebuild(ClGL *g, uint64_t before) {
    uint32_t keep = 0, capacity = 256;
    for (uint32_t i = 0; i < g->mesh_capacity; i++)
        if (g->meshes[i] && g->meshes[i]->used >= before) keep++;
    while (capacity < keep * 4) capacity *= 2;
    GlMesh **table = og_calloc(capacity, sizeof(*table));
    if (!table) return false;
    for (uint32_t i = 0; i < g->mesh_capacity; i++) {
        GlMesh *e = g->meshes[i];
        if (!e) continue;
        if (e->used >= before) *find_slot(table, capacity, e->id) = e;
        else free_mesh(g, e);
    }
    og_free(g->meshes);
    g->meshes = table;
    g->mesh_capacity = capacity;
    g->mesh_count = keep;
    return true;
}

const GlMesh *og_gl_mesh(ClGL *g, const ClMesh *m) {
    if (!m->id || !m->tri_count) return NULL;
    if ((g->mesh_count + 1) * 2 > g->mesh_capacity && !rebuild(g, 0)) return NULL;
    GlMesh **slot = find_slot(g->meshes, g->mesh_capacity, m->id);
    if (!*slot) {
        *slot = upload(g, m);
        if (!*slot) return NULL;
        g->mesh_count++;
    }
    (*slot)->used = g->number;
    return *slot;
}

/* Called between two frames, because the current one still points to meshes. */
void og_gl_forget_meshes(ClGL *g) {
    if (g->number % (FORGET_AFTER / 2) == 0 && g->number > FORGET_AFTER) rebuild(g, g->number - FORGET_AFTER);
}

void og_gl_free_meshes(ClGL *g) {
    for (uint32_t i = 0; i < g->mesh_capacity; i++)
        if (g->meshes[i]) free_mesh(g, g->meshes[i]);
    og_free(g->meshes);
    og_free(g->scratch);
    g->meshes = NULL;
    g->scratch = NULL;
    g->mesh_count = g->mesh_capacity = g->scratch_capacity = 0;
}
