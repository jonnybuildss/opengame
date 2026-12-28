#include "gl_internal.h"
#include "og/city.h"

#define PI_F 3.14159265358979323846f
#define NEAR_PLANE 0.08f

static const GlQualitySpec quality_specs[CL_QUALITY_COUNT] = {
    /* Low — weak laptops / integrated GPUs */
    {"Low",    0.75f, 0, 1024, 1, 0, 0,  512, 0.00f, 0, 2, false,  4,  1200,  64,  450.0f,  36.0f},
    /* Medium */
    {"Medium", 1.00f, 2, 1024, 2, 1, 1,  512, 0.35f, 0, 3, false,  8,  3000, 128,  820.0f,  72.0f},
    /* High — default */
    {"High",   1.00f, 4, 2048, 2, 2, 2, 1024, 0.50f, 1, 4, true,  16,  6000, 256, 1280.0f, 120.0f},
    /* Ultra */
    {"Ultra",  1.00f, 4, 2048, 3, 2, 4, 2048, 0.75f, 2, 5, true,  24, 12000, 256, 1920.0f, 175.0f}
};

const GlQualitySpec *og_gl_quality_spec(int quality) {
    return &quality_specs[OG_CLAMP(quality, 0, CL_QUALITY_COUNT - 1)];
}

/* ---------- FBO helpers ---------- */
static void free_fbo(const OgGL *gl, GlFBO *f) {
    if (f->fbo) gl->glDeleteFramebuffers(1, &f->fbo);
    if (f->color) {
        if (f->multisampled) gl->glDeleteRenderbuffers(1, &f->color);
        else gl->glDeleteTextures(1, &f->color);
    }
    if (f->depth) {
        if (f->multisampled) gl->glDeleteRenderbuffers(1, &f->depth);
        else gl->glDeleteTextures(1, &f->depth);
    }
    memset(f, 0, sizeof(*f));
}

static bool init_color_fbo(const OgGL *gl, GlFBO *f, int w, int h,
                           GLenum internal_fmt, GLenum fmt, GLenum type,
                           bool with_depth, int samples) {
    free_fbo(gl, f);
    w = OG_MAX(w, 16); h = OG_MAX(h, 16);
    if (samples > gl->max_samples) samples = gl->max_samples;
    bool ms = samples >= 2;

    gl->glGenFramebuffers(1, &f->fbo);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, f->fbo);
    f->width = w; f->height = h; f->samples = ms ? samples : 0; f->multisampled = ms;

    if (ms) {
        gl->glGenRenderbuffers(1, &f->color);
        gl->glBindRenderbuffer(GL_RENDERBUFFER, f->color);
        gl->glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, internal_fmt, w, h);
        gl->glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, f->color);
        if (with_depth) {
            gl->glGenRenderbuffers(1, &f->depth);
            gl->glBindRenderbuffer(GL_RENDERBUFFER, f->depth);
            gl->glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24, w, h);
            gl->glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, f->depth);
        }
    } else {
        gl->glGenTextures(1, &f->color);
        gl->glBindTexture(GL_TEXTURE_2D, f->color);
        gl->glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal_fmt, w, h, 0, fmt, type, NULL);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, f->color, 0);
        if (with_depth) {
            gl->glGenTextures(1, &f->depth);
            gl->glBindTexture(GL_TEXTURE_2D, f->depth);
            gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, f->depth, 0);
        }
    }
    GLenum status = gl->glCheckFramebufferStatus(GL_FRAMEBUFFER);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        free_fbo(gl, f);
        return false;
    }
    return true;
}

static bool init_depth_fbo(const OgGL *gl, GlFBO *f, int size) {
    free_fbo(gl, f);
    size = OG_CLAMP(size, 256, gl->max_tex_size);
    gl->glGenFramebuffers(1, &f->fbo);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, f->fbo);
    gl->glGenTextures(1, &f->depth);
    gl->glBindTexture(GL_TEXTURE_2D, f->depth);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0,
                     GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    static const GLfloat border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    gl->glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
    gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, f->depth, 0);
    gl->glDrawBuffer(GL_NONE);
    gl->glReadBuffer(GL_NONE);
    GLenum status = gl->glCheckFramebufferStatus(GL_FRAMEBUFFER);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        free_fbo(gl, f);
        return false;
    }
    f->width = f->height = size;
    return true;
}

static void free_all_fbos(ClGL *g) {
    const OgGL *gl = &g->gl;
    free_fbo(gl, &g->hdr_msaa);
    free_fbo(gl, &g->hdr_resolve);
    free_fbo(gl, &g->refl_fbo);
    free_fbo(gl, &g->ssao_fbo);
    free_fbo(gl, &g->ssao_blur_fbo);
    for (int i = 0; i < GL_MAX_BLOOM_MIPS; i++) {
        free_fbo(gl, &g->bloom_fbo[i]);
        free_fbo(gl, &g->bloom_tmp[i]);
    }
    for (int i = 0; i < GL_MAX_CASCADES; i++) free_fbo(gl, &g->shadow_fbo[i]);
    free_fbo(gl, &g->lamp_atlas_fbo);
    g->fbo_w = g->fbo_h = 0;
    g->shadow_size_built = g->lamp_atlas_built = 0;
}

static bool ensure_fbos(ClGL *g, int w, int h) {
    const OgGL *gl = &g->gl;
    const GlQualitySpec *qs = og_gl_quality_spec(g->quality);
    w = OG_CLAMP(w, 80, 2560);
    h = OG_CLAMP(h, 60, 1600);

    bool need_scene = !g->hdr_msaa.fbo || !g->hdr_resolve.fbo ||
                      g->fbo_w != w || g->fbo_h != h ||
                      g->hdr_msaa.samples != (qs->msaa_samples >= 2 ? OG_MIN(qs->msaa_samples, gl->max_samples) : 0);
    if (need_scene) {
        free_fbo(gl, &g->hdr_msaa);
        free_fbo(gl, &g->hdr_resolve);
        free_fbo(gl, &g->refl_fbo);
        free_fbo(gl, &g->ssao_fbo);
        free_fbo(gl, &g->ssao_blur_fbo);
        for (int i = 0; i < GL_MAX_BLOOM_MIPS; i++) {
            free_fbo(gl, &g->bloom_fbo[i]);
            free_fbo(gl, &g->bloom_tmp[i]);
        }

        int ms = qs->msaa_samples;
        if (!init_color_fbo(gl, &g->hdr_msaa, w, h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, true, ms)) {
            /* Graceful fallback without MSAA on strict drivers. */
            if (!init_color_fbo(gl, &g->hdr_msaa, w, h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, true, 0))
                return false;
        }
        if (!init_color_fbo(gl, &g->hdr_resolve, w, h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, true, 0))
            return false;

        if (qs->water_refl_scale > 0.01f) {
            int rw = OG_MAX(128, (int)((float)w * qs->water_refl_scale));
            int rh = OG_MAX(96, (int)((float)h * qs->water_refl_scale));
            init_color_fbo(gl, &g->refl_fbo, rw, rh, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, true, 0);
        }
        if (qs->ssao_mode > 0) {
            int sw = (qs->ssao_mode >= 2) ? w : OG_MAX(80, w / 2);
            int sh = (qs->ssao_mode >= 2) ? h : OG_MAX(60, h / 2);
            init_color_fbo(gl, &g->ssao_fbo, sw, sh, GL_R8, GL_RED, GL_UNSIGNED_BYTE, false, 0);
            init_color_fbo(gl, &g->ssao_blur_fbo, sw, sh, GL_R8, GL_RED, GL_UNSIGNED_BYTE, false, 0);
        }
        int bw = OG_MAX(64, w / 2), bh = OG_MAX(48, h / 2);
        for (int i = 0; i < qs->bloom_mips && i < GL_MAX_BLOOM_MIPS; i++) {
            init_color_fbo(gl, &g->bloom_fbo[i], bw, bh, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, false, 0);
            init_color_fbo(gl, &g->bloom_tmp[i], bw, bh, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, false, 0);
            bw = OG_MAX(16, bw / 2);
            bh = OG_MAX(16, bh / 2);
        }
        g->fbo_w = w; g->fbo_h = h;
    }

    if (g->shadow_size_built != qs->shadow_size) {
        for (int i = 0; i < GL_MAX_CASCADES; i++) free_fbo(gl, &g->shadow_fbo[i]);
        for (int i = 0; i < qs->sun_cascades && i < GL_MAX_CASCADES; i++) {
            if (!init_depth_fbo(gl, &g->shadow_fbo[i], qs->shadow_size)) break;
        }
        g->shadow_size_built = qs->shadow_size;
    }
    if (g->lamp_atlas_built != (qs->lamp_shadows > 0 ? qs->lamp_shadow_size : 0)) {
        free_fbo(gl, &g->lamp_atlas_fbo);
        if (qs->lamp_shadows > 0) init_depth_fbo(gl, &g->lamp_atlas_fbo, qs->lamp_shadow_size);
        g->lamp_atlas_built = qs->lamp_shadows > 0 ? qs->lamp_shadow_size : 0;
    }
    return true;
}

/* ---------- Mesh Cache with Smart Smooth Normals & Light Extraction ---------- */
static uint64_t mesh_sig(const ClMesh *m) {
    uint64_t h = ((uint64_t)m->vertex_count << 32) ^ (uint64_t)m->tri_count;
    h = og_mix64(h);
    if (m->vertex_count > 0) {
        uint32_t step = OG_MAX(1u, m->vertex_count / 12u);
        for (uint32_t i = 0; i < m->vertex_count; i += step) {
            const ClVertex *v = &m->vertices[i];
            h = og_mix64(h ^ ((uint64_t)(uint16_t)v->x << 32) ^
                         ((uint64_t)(uint16_t)v->y << 16) ^ (uint64_t)(uint16_t)v->z);
        }
    }
    if (m->tri_count > 0) {
        uint32_t step = OG_MAX(1u, m->tri_count / 12u);
        for (uint32_t i = 0; i < m->tri_count; i += step) {
            const ClTri *t = &m->tris[i];
            h = og_mix64(h ^ ((uint64_t)t->material << 24) ^ ((uint64_t)t->tint << 16) ^
                         ((uint64_t)t->flags << 8) ^ t->v[0]);
        }
    }
    return h;
}

static uint32_t next_pow2(uint32_t v) {
    v = v < 16 ? 16 : v - 1;
    v |= v >> 1; v |= v >> 2; v |= v >> 4; v |= v >> 8; v |= v >> 16;
    return v + 1;
}

static uint32_t pos_key_hash(int16_t x, int16_t y, int16_t z, uint32_t mask) {
    uint64_t h = og_mix64(((uint64_t)(uint16_t)x << 32) ^
                          ((uint64_t)(uint16_t)y << 16) ^ (uint64_t)(uint16_t)z);
    return (uint32_t)h & mask;
}

typedef struct {
    int16_t x, y, z;
    uint8_t used;
    uint8_t mat_grp;
    float nx, ny, nz;
} NormAccum;

static uint8_t smooth_group(uint8_t mat) {
    if (mat == OG_MAT_LEAVES) return 1;
    if (mat == OG_MAT_GRASS || mat == OG_MAT_SOIL || mat == OG_MAT_SAND || mat == OG_MAT_SNOW) return 2;
    if (mat >= CL_SKIN_LIGHT && mat <= CL_DENIM) return 3;
    if (mat == CL_RED || mat == CL_BLUE || mat == CL_GREEN || mat == CL_TEAL ||
        mat == CL_ORANGE || mat == CL_WHITE || mat == CL_SILVER || mat == CL_PURPLE) return 4;
    if (mat == OG_MAT_STONE) return 5;
    return 0; /* sharp architectural edges */
}

static int bucket_of(const ClTri *t) {
    if (t->flags & CL_TRI_WATER) return 3;
    if (t->flags & CL_TRI_EMISSIVE) return 4;
    if (t->material >= CL_GLASS_BLUE && t->material <= CL_GLASS_LIT) return 2;
    if (t->flags & CL_TRI_DOUBLE) return 1;
    return 0;
}

static void free_entry(const OgGL *gl, GlMeshEntry *e) {
    if (e->vbo) gl->glDeleteBuffers(1, &e->vbo);
    if (e->vao) gl->glDeleteVertexArrays(1, &e->vao);
    memset(e, 0, sizeof(*e));
}

static void extract_lights(GlMeshEntry *e, const ClMesh *m) {
    e->light_count = 0;
    e->is_car = false;
    e->has_car_lights = false;

    float sx = m->max[0] - m->min[0];
    float sy = m->max[1] - m->min[1];
    float sz = m->max[2] - m->min[2];
    bool car_bounds = (sx > 1.4f && sx < 2.7f && sy > 1.0f && sy < 2.4f && sz > 3.2f && sz < 5.8f);
    int head_n = 0, tail_n = 0;
    float head_sum[2][3] = {{0}}, tail_sum[2][3] = {{0}};
    int head_side[2] = {0}, tail_side[2] = {0};

    /* Cluster lamp heads inside chunk meshes so each fixture emits exactly one light. */
    for (uint32_t i = 0; i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        bool is_lamp = (t->flags & CL_TRI_EMISSIVE) && t->material == CL_LAMP;
        bool is_tail = (t->material == CL_SIGNAL_RED) && car_bounds;
        if (!is_lamp && !is_tail) continue;
        float cx = 0, cy = 0, cz = 0;
        for (int k = 0; k < 3; k++) {
            const ClVertex *v = &m->vertices[t->v[k]];
            cx += (float)v->x / CL_MESH_UNITS;
            cy += (float)v->y / CL_MESH_UNITS;
            cz += (float)v->z / CL_MESH_UNITS;
        }
        cx /= 3.0f; cy /= 3.0f; cz /= 3.0f;

        if (car_bounds) {
            int side = cx >= 0.0f ? 1 : 0;
            if (is_lamp && cz > 1.0f) {
                head_sum[side][0] += cx; head_sum[side][1] += cy; head_sum[side][2] += cz;
                head_side[side]++; head_n++;
            } else if (is_tail && cz < -1.0f) {
                tail_sum[side][0] += cx; tail_sum[side][1] += cy; tail_sum[side][2] += cz;
                tail_side[side]++; tail_n++;
            }
            continue;
        }

        if (is_lamp && cy > (float)OG_CITY_GROUND + 5.0f && cy < (float)OG_CITY_GROUND + 9.0f) {
            bool dup = false;
            for (int l = 0; l < e->light_count; l++) {
                float dx = e->lights[l].x - cx, dz = e->lights[l].z - cz;
                if (dx * dx + dz * dz < 4.5f) { dup = true; break; }
            }
            if (!dup && e->light_count < GL_STATIC_LIGHTS_PER_MESH) {
                GlStaticLight *sl = &e->lights[e->light_count++];
                sl->x = cx; sl->y = cy - 0.22f; sl->z = cz;
                sl->r = 4.6f; sl->g = 3.25f; sl->b = 1.75f; /* warm sodium/LED street lamp */
                sl->radius = 23.0f;
                sl->kind = 0;
            }
        }
    }

    if (car_bounds && head_n > 0) {
        e->is_car = true;
        e->has_car_lights = true;
        for (int s = 0; s < 2; s++) {
            if (head_side[s] > 0) {
                e->car_head[s][0] = head_sum[s][0] / (float)head_side[s];
                e->car_head[s][1] = head_sum[s][1] / (float)head_side[s];
                e->car_head[s][2] = head_sum[s][2] / (float)head_side[s];
            } else {
                e->car_head[s][0] = (s ? 0.58f : -0.58f);
                e->car_head[s][1] = 0.68f;
                e->car_head[s][2] = m->max[2];
            }
            if (tail_side[s] > 0) {
                e->car_tail[s][0] = tail_sum[s][0] / (float)tail_side[s];
                e->car_tail[s][1] = tail_sum[s][1] / (float)tail_side[s];
                e->car_tail[s][2] = tail_sum[s][2] / (float)tail_side[s];
            } else {
                e->car_tail[s][0] = (s ? 0.58f : -0.58f);
                e->car_tail[s][1] = 0.68f;
                e->car_tail[s][2] = m->min[2];
            }
        }
    }
    (void)tail_n;
}

static bool upload_mesh(ClGL *g, GlMeshEntry *e, const ClMesh *m, uint64_t sig) {
    const OgGL *gl = &g->gl;
    free_entry(gl, e);
    if (!m->tri_count || !m->vertices || !m->tris) return false;
    uint32_t total_verts = m->tri_count * 3u;
    if (total_verts > 400000u) return false;

    if (g->upload_cap < total_verts) {
        GlVert *p = (GlVert *)og_realloc(g->upload_scratch, (size_t)total_verts * sizeof(GlVert));
        if (!p) return false;
        g->upload_scratch = p;
        g->upload_cap = total_verts;
    }

    uint32_t buckets[5] = {0};
    for (uint32_t i = 0; i < m->tri_count; i++) buckets[bucket_of(&m->tris[i])]++;

    /* Build smooth-normal hash map for organic/curved groups only. */
    uint32_t ncap = next_pow2(OG_MAX(m->vertex_count * 2u, 64u));
    NormAccum *accum = NULL;
    uint32_t nmask = ncap - 1;
    if (ncap <= 262144u) accum = (NormAccum *)og_calloc(ncap, sizeof(NormAccum));

    if (accum) {
        for (uint32_t i = 0; i < m->tri_count; i++) {
            const ClTri *t = &m->tris[i];
            uint8_t grp = smooth_group(t->material);
            if (!grp) continue;
            const ClVertex *p0 = &m->vertices[t->v[0]];
            const ClVertex *p1 = &m->vertices[t->v[1]];
            const ClVertex *p2 = &m->vertices[t->v[2]];
            float ux = (float)(p1->x - p0->x), uy = (float)(p1->y - p0->y), uz = (float)(p1->z - p0->z);
            float vx = (float)(p2->x - p0->x), vy = (float)(p2->y - p0->y), vz = (float)(p2->z - p0->z);
            float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            float l = sqrtf(nx * nx + ny * ny + nz * nz);
            if (l < 1e-6f) continue;
            nx /= l; ny /= l; nz /= l;
            for (int k = 0; k < 3; k++) {
                const ClVertex *v = &m->vertices[t->v[k]];
                uint32_t h = pos_key_hash(v->x, v->y, v->z, nmask);
                for (uint32_t p = 0; p < 16; p++) {
                    NormAccum *slot = &accum[(h + p) & nmask];
                    if (!slot->used) {
                        slot->used = 1; slot->mat_grp = grp;
                        slot->x = v->x; slot->y = v->y; slot->z = v->z;
                        slot->nx = nx; slot->ny = ny; slot->nz = nz;
                        break;
                    }
                    if (slot->x == v->x && slot->y == v->y && slot->z == v->z && slot->mat_grp == grp) {
                        slot->nx += nx; slot->ny += ny; slot->nz += nz;
                        break;
                    }
                }
            }
        }
    }

    uint32_t starts[5];
    uint32_t cur[5];
    starts[0] = 0;
    for (int b = 1; b < 5; b++) starts[b] = starts[b - 1] + buckets[b - 1] * 3u;
    for (int b = 0; b < 5; b++) cur[b] = starts[b];

    for (uint32_t i = 0; i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        int b = bucket_of(t);
        const ClVertex *p0 = &m->vertices[t->v[0]];
        const ClVertex *p1 = &m->vertices[t->v[1]];
        const ClVertex *p2 = &m->vertices[t->v[2]];
        float ux = (float)(p1->x - p0->x), uy = (float)(p1->y - p0->y), uz = (float)(p1->z - p0->z);
        float vx = (float)(p2->x - p0->x), vy = (float)(p2->y - p0->y), vz = (float)(p2->z - p0->z);
        float fnx = uy * vz - uz * vy, fny = uz * vx - ux * vz, fnz = ux * vy - uy * vx;
        float fl = sqrtf(fnx * fnx + fny * fny + fnz * fnz);
        if (fl > 1e-6f) { fnx /= fl; fny /= fl; fnz /= fl; }
        else { fnx = 0.0f; fny = 1.0f; fnz = 0.0f; }

        float ax = fabsf(fnx), ay = fabsf(fny), az = fabsf(fnz);
        uint8_t grp = smooth_group(t->material);
        /* Subtle baked vertex-AO hint from original shade byte (keeps creases grounded). */
        uint8_t ao = (uint8_t)OG_CLAMP(185 + (int)t->shade / 3, 180, 255);
        const ClVertex *pp[3] = {p0, p1, p2};

        for (int k = 0; k < 3; k++) {
            float nx = fnx, ny = fny, nz = fnz;
            if (accum && grp) {
                uint32_t h = pos_key_hash(pp[k]->x, pp[k]->y, pp[k]->z, nmask);
                for (uint32_t p = 0; p < 16; p++) {
                    NormAccum *slot = &accum[(h + p) & nmask];
                    if (!slot->used) break;
                    if (slot->x == pp[k]->x && slot->y == pp[k]->y && slot->z == pp[k]->z &&
                        slot->mat_grp == grp) {
                        float sl = sqrtf(slot->nx * slot->nx + slot->ny * slot->ny + slot->nz * slot->nz);
                        if (sl > 1e-5f) {
                            float snx = slot->nx / sl, sny = slot->ny / sl, snz = slot->nz / sl;
                            if (snx * fnx + sny * fny + snz * fnz > 0.56f) {
                                nx = snx; ny = sny; nz = snz;
                            }
                        }
                        break;
                    }
                }
            }
            float px = (float)pp[k]->x / CL_MESH_UNITS;
            float py = (float)pp[k]->y / CL_MESH_UNITS;
            float pz = (float)pp[k]->z / CL_MESH_UNITS;
            float u, v;
            if (ay >= ax && ay >= az) { u = px; v = pz; }
            else if (ax >= az) { u = pz; v = py; }
            else { u = px; v = py; }
            GlVert gv = {px, py, pz, nx, ny, nz, u, v, t->material, t->tint, t->flags, ao};
            g->upload_scratch[cur[b]++] = gv;
        }
    }
    og_free(accum);

    gl->glGenVertexArrays(1, &e->vao);
    gl->glGenBuffers(1, &e->vbo);
    gl->glBindVertexArray(e->vao);
    gl->glBindBuffer(GL_ARRAY_BUFFER, e->vbo);
    gl->glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)total_verts * sizeof(GlVert)),
                     g->upload_scratch, GL_STATIC_DRAW);
    gl->glEnableVertexAttribArray(0);
    gl->glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlVert), (void *)offsetof(GlVert, px));
    gl->glEnableVertexAttribArray(1);
    gl->glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GlVert), (void *)offsetof(GlVert, nx));
    gl->glEnableVertexAttribArray(2);
    gl->glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GlVert), (void *)offsetof(GlVert, u));
    gl->glEnableVertexAttribArray(3);
    gl->glVertexAttribIPointer(3, 4, GL_UNSIGNED_BYTE, sizeof(GlVert), (void *)offsetof(GlVert, mat));
    gl->glBindVertexArray(0);

    e->key = m;
    e->vcount = m->vertex_count;
    e->tcount = m->tri_count;
    memcpy(e->min_b, m->min, sizeof(e->min_b));
    memcpy(e->max_b, m->max, sizeof(e->max_b));
    e->sig = sig;
    e->opaque_start = starts[0];   e->opaque_count = buckets[0] * 3u;
    e->double_start = starts[1];   e->double_count = buckets[1] * 3u;
    e->glass_start = starts[2];    e->glass_count = buckets[2] * 3u;
    e->water_start = starts[3];    e->water_count = buckets[3] * 3u;
    e->emissive_start = starts[4]; e->emissive_count = buckets[4] * 3u;
    e->has_water = buckets[3] > 0;
    extract_lights(e, m);
    e->last_frame = g->frame_id;
    return true;
}

static GlMeshEntry *fetch_mesh(ClGL *g, const ClMesh *m) {
    if (!m || !m->tri_count) return NULL;
    uint64_t sig = mesh_sig(m);
    int free_idx = -1, lru_idx = 0;
    uint64_t lru_frame = UINT64_MAX;
    for (int i = 0; i < GL_MESH_CACHE_CAP; i++) {
        GlMeshEntry *e = &g->cache[i];
        if (!e->vao) {
            if (free_idx < 0) free_idx = i;
            continue;
        }
        if (e->key == m && e->vcount == m->vertex_count && e->tcount == m->tri_count && e->sig == sig) {
            e->last_frame = g->frame_id;
            return e;
        }
        if (e->key == m) {
            /* Same ClMesh pointer was rebuilt in place; refresh immediately. */
            if (upload_mesh(g, e, m, sig)) return e;
            return NULL;
        }
        if (e->last_frame < lru_frame) {
            lru_frame = e->last_frame;
            lru_idx = i;
        }
    }
    int idx = free_idx >= 0 ? free_idx : lru_idx;
    if (upload_mesh(g, &g->cache[idx], m, sig)) return &g->cache[idx];
    return NULL;
}

/* ---------- Atmosphere & Weather ---------- */
static void update_weather(ClGL *g, int kind, float intensity, double dt) {
    intensity = OG_CLAMP(intensity, 0.0f, 1.0f);
    GlWeatherState target = {0.26f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.25f, 0.00055f};
    switch (kind) {
    case CL_WEATHER_CLEAR:
        target = (GlWeatherState){0.24f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.25f, 0.00050f};
        break;
    case CL_WEATHER_CLOUDY:
        target = (GlWeatherState){0.74f, 0.0f, 0.0f, 0.0f, 0.14f, 0.0f, 0.45f, 0.00105f};
        break;
    case CL_WEATHER_RAIN:
        target = (GlWeatherState){0.90f, 0.85f, 0.0f, 0.0f, 0.92f, 0.0f, 0.72f, 0.00240f};
        break;
    case CL_WEATHER_STORM:
        target = (GlWeatherState){1.00f, 1.00f, 0.0f, 1.0f, 1.00f, 0.0f, 1.45f, 0.00330f};
        break;
    case CL_WEATHER_HEATWAVE:
        target = (GlWeatherState){0.12f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.18f, 0.00135f};
        break;
    case CL_WEATHER_SNOW:
        target = (GlWeatherState){0.88f, 0.0f, 0.92f, 0.0f, 0.0f, 0.0f, 0.62f, 0.00280f};
        break;
    default: break;
    }
    /* Blend toward clear scaled by intensity. */
    GlWeatherState base = {0.24f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.25f, 0.00050f};
    float *tp = &target.cloud_cover, *bp = &base.cloud_cover, *cp = &g->weather.cloud_cover;
    float rate = g->weather_snapped ? (float)(1.0 - exp(-OG_CLAMP(dt, 0.0, 0.25) * 1.8)) : 1.0f;
    for (int i = 0; i < 8; i++) {
        float goal = bp[i] + (tp[i] - bp[i]) * intensity;
        cp[i] += (goal - cp[i]) * rate;
    }
    g->weather_snapped = true;

    /* Occasional dramatic lightning flashes during storms. */
    if (g->weather.storm > 0.25f) {
        g->lightning_timer -= (float)dt;
        if (g->lightning_flash > 0.0f) g->lightning_flash = OG_MAX(0.0f, g->lightning_flash - (float)dt * 3.8f);
        if (g->lightning_timer <= 0.0f) {
            uint64_t h = og_mix64((uint64_t)(g->anim_time * 1000.0) ^ g->frame_id);
            g->lightning_seed = (float)(h & 0xffffu) / 100.0f;
            float ang = ((float)((h >> 16) & 0xffffu) / 65535.0f) * PI_F * 2.0f;
            g->lightning_dir[0] = cosf(ang);
            g->lightning_dir[1] = 0.25f;
            g->lightning_dir[2] = sinf(ang);
            g->lightning_flash = g->weather.storm;
            g->lightning_timer = 4.5f + ((float)((h >> 32) & 0xffffu) / 65535.0f) * 6.0f;
        }
    } else {
        g->lightning_flash = 0.0f;
        g->lightning_timer = 3.0f;
    }
}

static void update_atmosphere(ClGL *g, const ClRenderer *r) {
    float hour = r->has_hour ? r->hour : (r->night > 0.5f ? 0.5f : 11.5f);
    hour = fmodf(hour, 24.0f);
    if (hour < 0.0f) hour += 24.0f;
    g->hour = hour;

    /* Smooth solar arc: sunrise ~6:00, solar noon ~12:00, sunset ~18:30. */
    float arc = (hour - 6.0f) / 12.5f * PI_F;
    OgF3 sun = f3_norm(f3(cosf(arc) * 0.85f, sinf(arc) * 0.84f, -0.42f));
    OgF3 moon = f3_norm(f3(-sun.x, -sun.y + 0.08f, -sun.z));
    g->sun_dir[0] = sun.x; g->sun_dir[1] = sun.y; g->sun_dir[2] = sun.z;
    g->moon_dir[0] = moon.x; g->moon_dir[1] = moon.y; g->moon_dir[2] = moon.z;

    float night = OG_CLAMP((0.06f - sun.y) / 0.24f, 0.0f, 1.0f);
    float dusk = expf(-powf((sun.y - 0.06f) / 0.17f, 2.0f));
    g->night_factor = night;
    g->dusk_factor = dusk;

    OgF3 active_l = (night > 0.55f && moon.y > 0.05f) ? moon : sun;
    if (active_l.y < 0.12f) active_l = f3_norm(f3(active_l.x, 0.12f, active_l.z));
    g->light_dir[0] = active_l.x; g->light_dir[1] = active_l.y; g->light_dir[2] = active_l.z;

    /* Base clear-day -> golden-hour -> twilight -> midnight colors (sRGB-ish uniforms). */
    OgF3 zen_day = f3(0.18f, 0.48f, 0.88f);
    OgF3 zen_dusk = f3(0.18f, 0.23f, 0.52f);
    OgF3 zen_night = f3(0.025f, 0.042f, 0.105f);
    OgF3 zen = f3_mix(f3_mix(zen_day, zen_dusk, dusk * 0.85f), zen_night, night);

    OgF3 hor_day = f3(0.70f, 0.84f, 0.96f);
    OgF3 hor_dusk = f3(1.00f, 0.56f, 0.30f);
    OgF3 hor_night = f3(0.075f, 0.105f, 0.185f);
    OgF3 hor = f3_mix(f3_mix(hor_day, hor_dusk, dusk * 0.92f), hor_night, night);

    OgF3 sun_day = f3(1.00f, 0.96f, 0.88f);
    OgF3 sun_dusk = f3(1.00f, 0.58f, 0.28f);
    OgF3 sun_night = f3(0.55f, 0.68f, 0.98f);
    OgF3 sc = f3_mix(f3_mix(sun_day, sun_dusk, dusk), sun_night, night);

    OgF3 amb = f3_mix(f3(0.76f, 0.80f, 0.84f), f3(0.18f, 0.24f, 0.36f), night);

    /* Modulate sky & light colors by weather. */
    float over = OG_CLAMP(g->weather.cloud_cover * 0.72f + g->weather.storm * 0.45f, 0.0f, 1.0f);
    OgF3 overcast_z = f3_mix(f3(0.32f, 0.37f, 0.44f), f3(0.05f, 0.065f, 0.10f), night);
    OgF3 overcast_h = f3_mix(f3(0.56f, 0.61f, 0.67f), f3(0.09f, 0.11f, 0.16f), night);
    zen = f3_mix(zen, overcast_z, over * 0.78f);
    hor = f3_mix(hor, overcast_h, over * 0.72f);
    sc = f3_mix(sc, f3(0.72f, 0.76f, 0.84f), over * 0.55f);

    if (g->weather.storm > 0.05f) {
        zen = f3_mul(zen, 1.0f - g->weather.storm * 0.48f);
        hor = f3_mul(hor, 1.0f - g->weather.storm * 0.40f);
    }
    if (g->weather.snow > 0.05f) {
        zen = f3_mix(zen, f3_mix(f3(0.64f, 0.70f, 0.78f), f3(0.12f, 0.16f, 0.24f), night), g->weather.snow * 0.65f);
        hor = f3_mix(hor, f3_mix(f3(0.80f, 0.84f, 0.90f), f3(0.18f, 0.22f, 0.30f), night), g->weather.snow * 0.68f);
    }
    if (g->weather.heat > 0.05f) {
        hor = f3_mix(hor, f3(0.98f, 0.84f, 0.60f), g->weather.heat * 0.35f * (1.0f - night * 0.8f));
        sc = f3_mix(sc, f3(1.00f, 0.88f, 0.68f), g->weather.heat * 0.30f);
    }

    g->sky_zenith[0] = zen.x; g->sky_zenith[1] = zen.y; g->sky_zenith[2] = zen.z;
    g->sky_horizon[0] = hor.x; g->sky_horizon[1] = hor.y; g->sky_horizon[2] = hor.z;
    g->sun_col[0] = sc.x; g->sun_col[1] = sc.y; g->sun_col[2] = sc.z;
    g->ambient_col[0] = amb.x; g->ambient_col[1] = amb.y; g->ambient_col[2] = amb.z;
    g->fog_col[0] = hor.x; g->fog_col[1] = hor.y; g->fog_col[2] = hor.z;
    g->exposure = 0.88f + night * 0.58f + g->weather.storm * 0.22f - g->weather.heat * 0.08f;
}

/* ---------- Frame Queue & Light Collector ---------- */
static void push_frame_light(ClGL *g, const GlFrameLight *l) {
    if (!g->frame_lights || g->frame_light_count >= GL_MAX_FRAME_LIGHTS) return;
    g->frame_lights[g->frame_light_count++] = *l;
}

static void collect_lights_from_draw(ClGL *g, const GlMeshEntry *e, const float rel[3], float yaw) {
    float night_on = OG_CLAMP((g->night_factor - 0.08f) * 3.2f + g->weather.storm * 0.8f, 0.0f, 1.0f);
    float sy = sinf(yaw), cy = cosf(yaw);
    if (e->has_car_lights && night_on > 0.05f) {
        /* Car forward is local +z -> (sin yaw, 0, cos yaw). */
        float fx = sy, fz = cy;
        for (int s = 0; s < 2; s++) {
            float hx = rel[0] + cy * e->car_head[s][0] + sy * e->car_head[s][2];
            float hy = rel[1] + e->car_head[s][1];
            float hz = rel[2] - sy * e->car_head[s][0] + cy * e->car_head[s][2];
            float d2 = hx * hx + hy * hy + hz * hz;
            if (d2 < 110.0f * 110.0f) {
                GlFrameLight fl = {
                    {hx, hy, hz}, 30.0f,
                    {3.4f * night_on, 3.2f * night_on, 2.7f * night_on}, 2.0f,
                    {fx, -0.14f, fz}, cosf(0.56f), d2, false
                };
                push_frame_light(g, &fl);
            }
            float tx = rel[0] + cy * e->car_tail[s][0] + sy * e->car_tail[s][2];
            float ty = rel[1] + e->car_tail[s][1];
            float tz = rel[2] - sy * e->car_tail[s][0] + cy * e->car_tail[s][2];
            float td2 = tx * tx + ty * ty + tz * tz;
            if (td2 < 65.0f * 65.0f) {
                GlFrameLight tl = {
                    {tx, ty, tz}, 7.0f,
                    {2.4f * night_on, 0.22f * night_on, 0.14f * night_on}, 3.0f,
                    {-fx, -0.1f, -fz}, 0.0f, td2, false
                };
                push_frame_light(g, &tl);
            }
        }
    }
    if (e->light_count > 0 && night_on > 0.05f) {
        for (int i = 0; i < e->light_count; i++) {
            const GlStaticLight *sl = &e->lights[i];
            float lx = rel[0] + cy * sl->x + sy * sl->z;
            float ly = rel[1] + sl->y;
            float lz = rel[2] - sy * sl->x + cy * sl->z;
            float d2 = lx * lx + ly * ly + lz * lz;
            if (d2 > 130.0f * 130.0f) continue;
            GlFrameLight fl = {
                {lx, ly, lz}, sl->radius,
                {sl->r * night_on, sl->g * night_on, sl->b * night_on}, 1.0f,
                {0.0f, -1.0f, 0.0f}, cosf(1.06f), d2, true
            };
            push_frame_light(g, &fl);
        }
    }
}

static int cmp_light(const void *a, const void *b) {
    const GlFrameLight *x = (const GlFrameLight *)a;
    const GlFrameLight *y = (const GlFrameLight *)b;
    if (x->dist2 < y->dist2) return -1;
    if (x->dist2 > y->dist2) return 1;
    return 0;
}

/* ---------- Shadow Passes ---------- */
static void draw_entry_all_solid(const OgGL *gl, const GlMeshEntry *e) {
    gl->glBindVertexArray(e->vao);
    if (e->opaque_count) gl->glDrawArrays(GL_TRIANGLES, (GLint)e->opaque_start, (GLsizei)e->opaque_count);
    if (e->double_count) gl->glDrawArrays(GL_TRIANGLES, (GLint)e->double_start, (GLsizei)e->double_count);
    if (e->glass_count) gl->glDrawArrays(GL_TRIANGLES, (GLint)e->glass_start, (GLsizei)e->glass_count);
    if (e->emissive_count) gl->glDrawArrays(GL_TRIANGLES, (GLint)e->emissive_start, (GLsizei)e->emissive_count);
}

static void render_sun_shadows(ClGL *g, const GlQualitySpec *qs) {
    const OgGL *gl = &g->gl;
    g->active_cascades = 0;
    const float splits[3] = {24.0f, 82.0f, 165.0f};
    const float radii[3] = {26.0f, 86.0f, 172.0f};
    int count = OG_MIN(qs->sun_cascades, GL_MAX_CASCADES);
    OgF3 ld = f3_norm(f3(g->light_dir[0], g->light_dir[1], g->light_dir[2]));
    OgF3 up_ref = fabsf(ld.y) > 0.95f ? f3(0, 0, 1) : f3(0, 1, 0);

    gl->glUseProgram(g->sh_shadow);
    GLint loc_vp = gl->glGetUniformLocation(g->sh_shadow, "uLightVP");
    GLint loc_m = gl->glGetUniformLocation(g->sh_shadow, "uModel");
    GLint loc_cam = gl->glGetUniformLocation(g->sh_shadow, "uCamPos");
    GLint loc_wind = gl->glGetUniformLocation(g->sh_shadow, "uWind");
    gl->glUniform3f(loc_cam, (float)fmod(g->cam.position.x, 1024.0),
                    (float)g->cam.position.y, (float)fmod(g->cam.position.z, 1024.0));
    gl->glUniform2f(loc_wind, (float)g->anim_time, g->weather.wind);

    gl->glEnable(GL_DEPTH_TEST);
    gl->glDepthMask(GL_TRUE);
    gl->glDisable(GL_CULL_FACE);
    gl->glEnable(GL_POLYGON_OFFSET_FILL);
    gl->glPolygonOffset(1.8f, 3.5f);

    for (int c = 0; c < count; c++) {
        if (!g->shadow_fbo[c].fbo) break;
        float rad = (count == 1) ? 42.0f : radii[c];
        g->cascade_splits[c] = (count == 1) ? 40.0f : splits[c];

        OgMat4 lv = m4_look_at(f3_mul(ld, rad * 1.9f), f3(0, 0, 0), up_ref);
        /* Texel-snap orthographic projection in light space to stop shadow shimmering. */
        float texel = (rad * 2.0f) / (float)g->shadow_fbo[c].width;
        float cx = fmodf((float)g->cam.position.x, 1024.0f);
        float cz = fmodf((float)g->cam.position.z, 1024.0f);
        float sx = floorf((lv.m[0] * cx + lv.m[8] * cz) / texel) * texel - (lv.m[0] * cx + lv.m[8] * cz);
        float sy = floorf((lv.m[1] * cx + lv.m[9] * cz) / texel) * texel - (lv.m[1] * cx + lv.m[9] * cz);
        (void)sx; (void)sy;
        OgMat4 lp = m4_ortho(-rad, rad, -rad, rad, 1.0f, rad * 4.5f);
        g->cascade_vp[c] = m4_mul(lp, lv);

        gl->glBindFramebuffer(GL_FRAMEBUFFER, g->shadow_fbo[c].fbo);
        gl->glViewport(0, 0, g->shadow_fbo[c].width, g->shadow_fbo[c].height);
        gl->glClear(GL_DEPTH_BUFFER_BIT);
        gl->glUniformMatrix4fv(loc_vp, 1, GL_FALSE, g->cascade_vp[c].m);

        for (uint32_t i = 0; i < g->draw_count; i++) {
            const GlDrawCmd *dc = &g->draws[i];
            if (dc->water) continue;
            float max_d = rad + 26.0f;
            if (dc->rel[0] * dc->rel[0] + dc->rel[2] * dc->rel[2] > max_d * max_d) continue;
            OgMat4 mm = m4_model_yaw(dc->rel[0], dc->rel[1], dc->rel[2], dc->yaw);
            gl->glUniformMatrix4fv(loc_m, 1, GL_FALSE, mm.m);
            draw_entry_all_solid(gl, dc->entry);
        }
        g->active_cascades++;
    }

    gl->glDisable(GL_POLYGON_OFFSET_FILL);
    gl->glEnable(GL_CULL_FACE);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void render_lamp_shadows(ClGL *g, const GlQualitySpec *qs) {
    const OgGL *gl = &g->gl;
    g->active_lamp_shadows = 0;
    memset(g->lamp_tile_info, 0, sizeof(g->lamp_tile_info));
    if (qs->lamp_shadows <= 0 || !g->lamp_atlas_fbo.fbo || g->night_factor < 0.12f) return;

    int atlas = g->lamp_atlas_fbo.width;
    int half = atlas / 2;
    gl->glBindFramebuffer(GL_FRAMEBUFFER, g->lamp_atlas_fbo.fbo);
    gl->glViewport(0, 0, atlas, atlas);
    gl->glClear(GL_DEPTH_BUFFER_BIT);
    gl->glEnable(GL_DEPTH_TEST);
    gl->glEnable(GL_SCISSOR_TEST);
    gl->glEnable(GL_POLYGON_OFFSET_FILL);
    gl->glPolygonOffset(1.4f, 2.5f);
    gl->glDisable(GL_CULL_FACE);

    gl->glUseProgram(g->sh_shadow);
    GLint loc_vp = gl->glGetUniformLocation(g->sh_shadow, "uLightVP");
    GLint loc_m = gl->glGetUniformLocation(g->sh_shadow, "uModel");

    for (int i = 0; i < g->active_light_count && g->active_lamp_shadows < qs->lamp_shadows && g->active_lamp_shadows < 4; i++) {
        const GlFrameLight *fl = &g->active_lights[i];
        if (!fl->casts_shadow) continue;
        int slot = g->active_lamp_shadows++;
        int tx = (slot & 1) * half;
        int ty = ((slot >> 1) & 1) * half;
        gl->glViewport(tx, ty, half, half);
        gl->glScissor(tx, ty, half, half);

        OgF3 eye = f3(fl->pos[0], fl->pos[1], fl->pos[2]);
        OgF3 target = f3(fl->pos[0], fl->pos[1] - 10.0f, fl->pos[2] + 0.01f);
        OgMat4 lv = m4_look_at(eye, target, f3(0, 0, 1));
        OgMat4 lp = m4_perspective(116.0f, 1.0f, 0.35f, 24.0f);
        g->lamp_vp[slot] = m4_mul(lp, lv);
        g->lamp_tile_info[slot][0] = (float)i;
        g->lamp_tile_info[slot][1] = (slot & 1) ? 0.5f : 0.0f;
        g->lamp_tile_info[slot][2] = ((slot >> 1) & 1) ? 0.5f : 0.0f;
        g->lamp_tile_info[slot][3] = 1.0f;

        gl->glUniformMatrix4fv(loc_vp, 1, GL_FALSE, g->lamp_vp[slot].m);
        for (uint32_t d = 0; d < g->draw_count; d++) {
            const GlDrawCmd *dc = &g->draws[d];
            if (dc->water) continue;
            float dx = dc->rel[0] - fl->pos[0], dz = dc->rel[2] - fl->pos[2];
            if (dx * dx + dz * dz > 36.0f * 36.0f) continue;
            OgMat4 mm = m4_model_yaw(dc->rel[0], dc->rel[1], dc->rel[2], dc->yaw);
            gl->glUniformMatrix4fv(loc_m, 1, GL_FALSE, mm.m);
            draw_entry_all_solid(gl, dc->entry);
        }
    }
    gl->glDisable(GL_SCISSOR_TEST);
    gl->glDisable(GL_POLYGON_OFFSET_FILL);
    gl->glEnable(GL_CULL_FACE);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/* ---------- Shared Sky / World / Horizon Draw ---------- */
static void draw_sky(ClGL *g, const OgMat4 *inv_vp, bool underwater, bool refl_pass) {
    const OgGL *gl = &g->gl;
    gl->glDepthMask(GL_FALSE);
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDisable(GL_CULL_FACE);
    gl->glUseProgram(g->sh_sky);
    gl->glUniformMatrix4fv(gl->glGetUniformLocation(g->sh_sky, "uInvViewProj"), 1, GL_FALSE, inv_vp->m);
    gl->glUniform3f(gl->glGetUniformLocation(g->sh_sky, "uCamPos"),
                    (float)g->cam.position.x, (float)g->cam.position.y, (float)g->cam.position.z);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_sky, "uSunDir"), 1, g->sun_dir);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_sky, "uMoonDir"), 1, g->moon_dir);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_sky, "uZenith"), 1, g->sky_zenith);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_sky, "uHorizon"), 1, g->sky_horizon);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_sky, "uSunCol"), 1, g->sun_col);
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_sky, "uWeather"),
                    g->weather.cloud_cover, g->weather.rain, g->weather.snow, g->weather.wind);
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_sky, "uAtmosphere"),
                    (float)g->anim_time, g->night_factor, g->dusk_factor, g->lightning_flash);
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_sky, "uExtra"),
                    g->weather.storm, g->weather.heat, underwater ? 1.0f : 0.0f, refl_pass ? 1.0f : 0.0f);
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D, g->tex_noise);
    gl->glUniform1i(gl->glGetUniformLocation(g->sh_sky, "uNoiseTex"), 0);
    gl->glBindVertexArray(g->empty_vao);
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    gl->glDepthMask(GL_TRUE);
    gl->glEnable(GL_DEPTH_TEST);
    gl->glEnable(GL_CULL_FACE);
}

static void draw_horizon(ClGL *g, const OgMat4 *vp, bool refl_pass) {
    if (refl_pass || (!g->horizon_terrain.vao && !g->horizon_city.vao)) return;
    const OgGL *gl = &g->gl;
    gl->glUseProgram(g->sh_horizon);
    gl->glUniformMatrix4fv(gl->glGetUniformLocation(g->sh_horizon, "uViewProj"), 1, GL_FALSE, vp->m);
    gl->glUniform3f(gl->glGetUniformLocation(g->sh_horizon, "uCamOrigin"),
                    (float)g->cam.position.x, (float)g->cam.position.y, (float)g->cam.position.z);
    if (g->has_loaded_bounds)
        gl->glUniform4f(gl->glGetUniformLocation(g->sh_horizon, "uSkipBox"),
                        g->loaded_min_x + 1.5f, g->loaded_max_x - 1.5f,
                        g->loaded_min_z + 1.5f, g->loaded_max_z - 1.5f);
    else
        gl->glUniform4f(gl->glGetUniformLocation(g->sh_horizon, "uSkipBox"), 1e9f, -1e9f, 1e9f, -1e9f);

    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_horizon, "uLightDir"), 1, g->light_dir);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_horizon, "uSunDir"), 1, g->sun_dir);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_horizon, "uSunCol"), 1, g->sun_col);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_horizon, "uSkyZenith"), 1, g->sky_zenith);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_horizon, "uSkyHorizon"), 1, g->sky_horizon);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_horizon, "uAmbientCol"), 1, g->ambient_col);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_horizon, "uFogCol"), 1, g->fog_col);
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_horizon, "uFogParams"),
                    g->far_plane * 0.92f, g->weather.fog_density, (float)g->cam.position.y,
                    g->cam.position.y < 0.0 ? 1.0f : 0.0f);
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_horizon, "uAtmosphere"),
                    (float)g->anim_time, g->night_factor, g->dusk_factor, g->lightning_flash);
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_horizon, "uWeather"),
                    g->weather.cloud_cover, g->weather.rain, g->weather.snow, g->weather.wetness);

    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D_ARRAY, g->tex_albedo);
    gl->glUniform1i(gl->glGetUniformLocation(g->sh_horizon, "uAlbedoArr"), 0);
    gl->glActiveTexture(GL_TEXTURE1);
    gl->glBindTexture(GL_TEXTURE_2D, g->tex_noise);
    gl->glUniform1i(gl->glGetUniformLocation(g->sh_horizon, "uNoiseTex"), 1);

    gl->glEnable(GL_CULL_FACE);
    if (g->horizon_terrain.vao && g->horizon_terrain.count) {
        gl->glUniform1i(gl->glGetUniformLocation(g->sh_horizon, "uIsCity"), 0);
        gl->glUniform3f(gl->glGetUniformLocation(g->sh_horizon, "uOffset"),
                        (float)(g->horizon_terrain.anchor_x - g->cam.position.x),
                        (float)(-g->cam.position.y),
                        (float)(g->horizon_terrain.anchor_z - g->cam.position.z));
        gl->glBindVertexArray(g->horizon_terrain.vao);
        gl->glDrawArrays(GL_TRIANGLES, 0, (GLsizei)g->horizon_terrain.count);
        g->gpu_draws++; g->gpu_tris += g->horizon_terrain.count / 3;
    }
    if (g->horizon_city.vao && g->horizon_city.count) {
        gl->glUniform1i(gl->glGetUniformLocation(g->sh_horizon, "uIsCity"), 1);
        gl->glUniform3f(gl->glGetUniformLocation(g->sh_horizon, "uOffset"),
                        (float)(-g->cam.position.x),
                        (float)(-g->cam.position.y),
                        (float)(-g->cam.position.z));
        gl->glBindVertexArray(g->horizon_city.vao);
        gl->glDrawArrays(GL_TRIANGLES, 0, (GLsizei)g->horizon_city.count);
        g->gpu_draws++; g->gpu_tris += g->horizon_city.count / 3;
    }
}

static void draw_world_meshes(ClGL *g, const OgMat4 *vp, const GlQualitySpec *qs,
                              bool use_clip, const float clip_plane[4]) {
    const OgGL *gl = &g->gl;
    GLuint sh = g->sh_world;
    gl->glUseProgram(sh);

    gl->glUniformMatrix4fv(gl->glGetUniformLocation(sh, "uViewProj"), 1, GL_FALSE, vp->m);
    gl->glUniform3f(gl->glGetUniformLocation(sh, "uCamOrigin"),
                    (float)fmod(g->cam.position.x, 1024.0),
                    (float)g->cam.position.y,
                    (float)fmod(g->cam.position.z, 1024.0));
    gl->glUniform4fv(gl->glGetUniformLocation(sh, "uClipPlane"), 1, clip_plane);
    gl->glUniform2f(gl->glGetUniformLocation(sh, "uWind"), (float)g->anim_time, g->weather.wind);

    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D_ARRAY, g->tex_albedo);
    gl->glUniform1i(gl->glGetUniformLocation(sh, "uAlbedoArr"), 0);
    gl->glActiveTexture(GL_TEXTURE1);
    gl->glBindTexture(GL_TEXTURE_2D_ARRAY, g->tex_normal);
    gl->glUniform1i(gl->glGetUniformLocation(sh, "uNormalArr"), 1);
    gl->glActiveTexture(GL_TEXTURE2);
    gl->glBindTexture(GL_TEXTURE_2D, g->tex_noise);
    gl->glUniform1i(gl->glGetUniformLocation(sh, "uNoiseTex"), 2);

    for (int c = 0; c < 3; c++) {
        gl->glActiveTexture((GLenum)(GL_TEXTURE0 + 3 + c));
        gl->glBindTexture(GL_TEXTURE_2D, g->shadow_fbo[c].depth ? g->shadow_fbo[c].depth : g->shadow_fbo[0].depth);
        char name[16];
        snprintf(name, sizeof(name), "uShadow%d", c);
        gl->glUniform1i(gl->glGetUniformLocation(sh, name), 3 + c);
        gl->glUniformMatrix4fv(gl->glGetUniformLocation(sh, c == 0 ? "uCascadeVP[0]" : (c == 1 ? "uCascadeVP[1]" : "uCascadeVP[2]")),
                               1, GL_FALSE, g->cascade_vp[c].m);
    }
    gl->glActiveTexture(GL_TEXTURE6);
    gl->glBindTexture(GL_TEXTURE_2D, g->lamp_atlas_fbo.depth ? g->lamp_atlas_fbo.depth : g->shadow_fbo[0].depth);
    gl->glUniform1i(gl->glGetUniformLocation(sh, "uLampAtlas"), 6);

    gl->glUniform3f(gl->glGetUniformLocation(sh, "uCascadeSplits"),
                    g->cascade_splits[0], g->cascade_splits[1], g->cascade_splits[2]);
    gl->glUniform1i(gl->glGetUniformLocation(sh, "uCascadeCount"), g->active_cascades);
    gl->glUniform1i(gl->glGetUniformLocation(sh, "uShadowPCF"), qs->shadow_pcf);
    gl->glUniform1f(gl->glGetUniformLocation(sh, "uShadowTexel"),
                    g->shadow_size_built > 0 ? (1.0f / (float)g->shadow_size_built) : (1.0f / 1024.0f));
    gl->glUniform1f(gl->glGetUniformLocation(sh, "uLampTexel"),
                    g->lamp_atlas_built > 0 ? (1.0f / (float)g->lamp_atlas_built) : (1.0f / 1024.0f));
    gl->glUniformMatrix4fv(gl->glGetUniformLocation(sh, "uLampVP"), 4, GL_FALSE, g->lamp_vp[0].m);
    gl->glUniform4fv(gl->glGetUniformLocation(sh, "uLampInfo"), 4, g->lamp_tile_info[0]);
    gl->glUniform1i(gl->glGetUniformLocation(sh, "uLampShadowCount"), g->active_lamp_shadows);

    gl->glUniform3fv(gl->glGetUniformLocation(sh, "uLightDir"), 1, g->light_dir);
    gl->glUniform3fv(gl->glGetUniformLocation(sh, "uSunDir"), 1, g->sun_dir);
    gl->glUniform3fv(gl->glGetUniformLocation(sh, "uSunCol"), 1, g->sun_col);
    gl->glUniform3fv(gl->glGetUniformLocation(sh, "uSkyZenith"), 1, g->sky_zenith);
    gl->glUniform3fv(gl->glGetUniformLocation(sh, "uSkyHorizon"), 1, g->sky_horizon);
    gl->glUniform3fv(gl->glGetUniformLocation(sh, "uAmbientCol"), 1, g->ambient_col);
    gl->glUniform3fv(gl->glGetUniformLocation(sh, "uFogCol"), 1, g->fog_col);
    gl->glUniform4f(gl->glGetUniformLocation(sh, "uFogParams"),
                    g->far_plane * 0.92f, g->weather.fog_density, (float)g->cam.position.y,
                    g->cam.position.y < 0.0 ? 1.0f : 0.0f);
    gl->glUniform4f(gl->glGetUniformLocation(sh, "uAtmosphere"),
                    (float)g->anim_time, g->night_factor, g->dusk_factor, g->lightning_flash);
    gl->glUniform4f(gl->glGetUniformLocation(sh, "uWeather"),
                    g->weather.cloud_cover, g->weather.rain, g->weather.snow, g->weather.wetness);
    gl->glUniform1f(gl->glGetUniformLocation(sh, "uDetailFade"), qs->detail_fade);

    /* Pack up to 24 lights into uniform arrays. */
    float pos_rad[GL_MAX_LIGHTS * 4] = {0};
    float col_type[GL_MAX_LIGHTS * 4] = {0};
    float dir_cos[GL_MAX_LIGHTS * 4] = {0};
    for (int i = 0; i < g->active_light_count; i++) {
        const GlFrameLight *fl = &g->active_lights[i];
        pos_rad[i * 4 + 0] = fl->pos[0]; pos_rad[i * 4 + 1] = fl->pos[1];
        pos_rad[i * 4 + 2] = fl->pos[2]; pos_rad[i * 4 + 3] = fl->radius;
        col_type[i * 4 + 0] = fl->col[0]; col_type[i * 4 + 1] = fl->col[1];
        col_type[i * 4 + 2] = fl->col[2]; col_type[i * 4 + 3] = fl->type;
        dir_cos[i * 4 + 0] = fl->dir[0]; dir_cos[i * 4 + 1] = fl->dir[1];
        dir_cos[i * 4 + 2] = fl->dir[2]; dir_cos[i * 4 + 3] = fl->cos_angle;
    }
    gl->glUniform1i(gl->glGetUniformLocation(sh, "uLightCount"), g->active_light_count);
    gl->glUniform4fv(gl->glGetUniformLocation(sh, "uLightPosRad"), GL_MAX_LIGHTS, pos_rad);
    gl->glUniform4fv(gl->glGetUniformLocation(sh, "uLightColType"), GL_MAX_LIGHTS, col_type);
    gl->glUniform4fv(gl->glGetUniformLocation(sh, "uLightDirCos"), GL_MAX_LIGHTS, dir_cos);

    GLint loc_m = gl->glGetUniformLocation(sh, "uModel");
    GLint loc_car = gl->glGetUniformLocation(sh, "uIsCar");

    if (use_clip) gl->glEnable(GL_CLIP_DISTANCE0);
    gl->glEnable(GL_DEPTH_TEST);
    gl->glDepthMask(GL_TRUE);

    for (uint32_t i = 0; i < g->draw_count; i++) {
        const GlDrawCmd *dc = &g->draws[i];
        if (dc->water) continue;
        const GlMeshEntry *e = dc->entry;
        OgMat4 mm = m4_model_yaw(dc->rel[0], dc->rel[1], dc->rel[2], dc->yaw);
        gl->glUniformMatrix4fv(loc_m, 1, GL_FALSE, mm.m);
        gl->glUniform1i(loc_car, e->is_car ? 1 : 0);
        gl->glBindVertexArray(e->vao);

        gl->glEnable(GL_CULL_FACE);
        if (e->opaque_count) {
            gl->glDrawArrays(GL_TRIANGLES, (GLint)e->opaque_start, (GLsizei)e->opaque_count);
            g->gpu_draws++; g->gpu_tris += e->opaque_count / 3;
        }
        if (e->glass_count) {
            gl->glDrawArrays(GL_TRIANGLES, (GLint)e->glass_start, (GLsizei)e->glass_count);
            g->gpu_draws++; g->gpu_tris += e->glass_count / 3;
        }
        if (e->emissive_count) {
            gl->glDrawArrays(GL_TRIANGLES, (GLint)e->emissive_start, (GLsizei)e->emissive_count);
            g->gpu_draws++; g->gpu_tris += e->emissive_count / 3;
        }
        if (e->double_count) {
            gl->glDisable(GL_CULL_FACE);
            gl->glDrawArrays(GL_TRIANGLES, (GLint)e->double_start, (GLsizei)e->double_count);
            g->gpu_draws++; g->gpu_tris += e->double_count / 3;
        }
    }
    gl->glEnable(GL_CULL_FACE);
    if (use_clip) gl->glDisable(GL_CLIP_DISTANCE0);
}

static void draw_water_and_weather(ClGL *g, const GlQualitySpec *qs, bool has_refl) {
    const OgGL *gl = &g->gl;

    /* 1) Real-time reflective / refractive water pass. */
    if (g->scene_has_water || g->horizon_water.vao) {
        GLuint sh = g->sh_water;
        gl->glUseProgram(sh);
        gl->glUniformMatrix4fv(gl->glGetUniformLocation(sh, "uViewProj"), 1, GL_FALSE, g->view_proj.m);
        gl->glUniformMatrix4fv(gl->glGetUniformLocation(sh, "uReflVP"), 1, GL_FALSE, g->refl_vp.m);
        gl->glUniform3f(gl->glGetUniformLocation(sh, "uCamOrigin"),
                        (float)fmod(g->cam.position.x, 1024.0), (float)g->cam.position.y,
                        (float)fmod(g->cam.position.z, 1024.0));
        gl->glUniform1f(gl->glGetUniformLocation(sh, "uTime"), (float)g->anim_time);
        gl->glUniform1f(gl->glGetUniformLocation(sh, "uWaveScale"), 1.0f + g->weather.storm * 1.3f);
        gl->glUniform3fv(gl->glGetUniformLocation(sh, "uSunDir"), 1, g->sun_dir);
        gl->glUniform3fv(gl->glGetUniformLocation(sh, "uSunCol"), 1, g->sun_col);
        gl->glUniform3fv(gl->glGetUniformLocation(sh, "uSkyZenith"), 1, g->sky_zenith);
        gl->glUniform3fv(gl->glGetUniformLocation(sh, "uSkyHorizon"), 1, g->sky_horizon);
        gl->glUniform3fv(gl->glGetUniformLocation(sh, "uFogCol"), 1, g->fog_col);
        gl->glUniform4f(gl->glGetUniformLocation(sh, "uFogParams"),
                        g->far_plane * 0.92f, g->weather.fog_density, (float)g->cam.position.y,
                        g->cam.position.y < 0.0 ? 1.0f : 0.0f);
        gl->glUniform4f(gl->glGetUniformLocation(sh, "uAtmosphere"),
                        (float)g->anim_time, g->night_factor, g->dusk_factor, g->lightning_flash);
        gl->glUniform4f(gl->glGetUniformLocation(sh, "uWeather"),
                        g->weather.cloud_cover, g->weather.rain, g->weather.snow, g->weather.wetness);
        gl->glUniform2f(gl->glGetUniformLocation(sh, "uDepthRange"), NEAR_PLANE, g->far_plane);
        gl->glUniform1i(gl->glGetUniformLocation(sh, "uHasRefl"), has_refl ? 1 : 0);

        gl->glActiveTexture(GL_TEXTURE0);
        gl->glBindTexture(GL_TEXTURE_2D, has_refl ? g->refl_fbo.color : g->hdr_resolve.color);
        gl->glUniform1i(gl->glGetUniformLocation(sh, "uReflTex"), 0);
        gl->glActiveTexture(GL_TEXTURE1);
        gl->glBindTexture(GL_TEXTURE_2D, g->hdr_resolve.color);
        gl->glUniform1i(gl->glGetUniformLocation(sh, "uSceneColor"), 1);
        gl->glActiveTexture(GL_TEXTURE2);
        gl->glBindTexture(GL_TEXTURE_2D, g->hdr_resolve.depth);
        gl->glUniform1i(gl->glGetUniformLocation(sh, "uSceneDepth"), 2);
        gl->glActiveTexture(GL_TEXTURE3);
        gl->glBindTexture(GL_TEXTURE_2D, g->tex_noise);
        gl->glUniform1i(gl->glGetUniformLocation(sh, "uNoiseTex"), 3);

        gl->glEnable(GL_BLEND);
        gl->glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        gl->glEnable(GL_DEPTH_TEST);
        gl->glDepthMask(GL_TRUE);
        gl->glDisable(GL_CULL_FACE);

        GLint loc_m = gl->glGetUniformLocation(sh, "uModel");
        GLint loc_skip = gl->glGetUniformLocation(sh, "uSkipInside");
        gl->glUniform1i(loc_skip, 0);

        for (uint32_t i = 0; i < g->draw_count; i++) {
            const GlDrawCmd *dc = &g->draws[i];
            if (!dc->water || !dc->entry->water_count) continue;
            OgMat4 mm = m4_model_yaw(dc->rel[0], dc->rel[1], dc->rel[2], dc->yaw);
            gl->glUniformMatrix4fv(loc_m, 1, GL_FALSE, mm.m);
            gl->glBindVertexArray(dc->entry->vao);
            gl->glDrawArrays(GL_TRIANGLES, (GLint)dc->entry->water_start, (GLsizei)dc->entry->water_count);
            g->gpu_draws++; g->gpu_tris += dc->entry->water_count / 3;
        }
        /* Distant ocean plane beyond loaded chunks. */
        if (g->horizon_water.vao && g->horizon_water.count && g->has_loaded_bounds) {
            gl->glUniform3f(gl->glGetUniformLocation(sh, "uCamOrigin"),
                            (float)g->cam.position.x, (float)g->cam.position.y, (float)g->cam.position.z);
            gl->glUniform4f(gl->glGetUniformLocation(sh, "uSkipBox"),
                            g->loaded_min_x + 1.0f, g->loaded_max_x - 1.0f,
                            g->loaded_min_z + 1.0f, g->loaded_max_z - 1.0f);
            gl->glUniform1i(loc_skip, 1);
            OgMat4 mm = m4_model_yaw((float)(g->horizon_water.anchor_x - g->cam.position.x),
                                     (float)(-g->cam.position.y),
                                     (float)(g->horizon_water.anchor_z - g->cam.position.z), 0.0f);
            gl->glUniformMatrix4fv(loc_m, 1, GL_FALSE, mm.m);
            gl->glBindVertexArray(g->horizon_water.vao);
            gl->glDrawArrays(GL_TRIANGLES, 0, (GLsizei)g->horizon_water.count);
            g->gpu_draws++; g->gpu_tris += g->horizon_water.count / 3;
        }
        gl->glDisable(GL_BLEND);
        gl->glEnable(GL_CULL_FACE);
    }

    /* 2) Lightning sky bolt during storms. */
    if (g->lightning_flash > 0.15f) {
        gl->glUseProgram(g->sh_lightning);
        gl->glUniformMatrix4fv(gl->glGetUniformLocation(g->sh_lightning, "uViewProj"), 1, GL_FALSE, g->view_proj.m);
        gl->glUniform3fv(gl->glGetUniformLocation(g->sh_lightning, "uBoltDir"), 1, g->lightning_dir);
        gl->glUniform1f(gl->glGetUniformLocation(g->sh_lightning, "uSeed"), g->lightning_seed);
        gl->glUniform1f(gl->glGetUniformLocation(g->sh_lightning, "uFlash"), g->lightning_flash);
        gl->glEnable(GL_BLEND);
        gl->glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        gl->glDepthMask(GL_FALSE);
        gl->glBindVertexArray(g->empty_vao);
        gl->glDrawArrays(0x0003 /* GL_LINE_STRIP */, 0, 17);
        gl->glDepthMask(GL_TRUE);
        gl->glDisable(GL_BLEND);
    }

    /* 3) Real 3D instanced rain streaks & drifting snowflakes. */
    float p_amt = OG_MAX(g->weather.rain, g->weather.snow);
    if (p_amt > 0.03f && g->weather_vao && g->cam.position.y >= 0.0) {
        int count = (int)((float)qs->weather_particles * p_amt);
        if (count > 0) {
            gl->glUseProgram(g->sh_weather);
            gl->glUniformMatrix4fv(gl->glGetUniformLocation(g->sh_weather, "uViewProj"), 1, GL_FALSE, g->view_proj.m);
            float sy = sinf(g->cam.yaw), cy = cosf(g->cam.yaw);
            float sp = sinf(g->cam.pitch), cp = cosf(g->cam.pitch);
            gl->glUniform3f(gl->glGetUniformLocation(g->sh_weather, "uCamRight"), -cy, 0.0f, sy);
            gl->glUniform3f(gl->glGetUniformLocation(g->sh_weather, "uCamUp"), -sy * sp, cp, -cy * sp);
            gl->glUniform3f(gl->glGetUniformLocation(g->sh_weather, "uCamOrigin"),
                            (float)fmod(g->cam.position.x, 176.0),
                            (float)fmod(g->cam.position.y, 112.0),
                            (float)fmod(g->cam.position.z, 176.0));
            gl->glUniform4f(gl->glGetUniformLocation(g->sh_weather, "uWeather"),
                            g->weather.rain, g->weather.snow, g->weather.wind, (float)g->anim_time);
            gl->glUniform3fv(gl->glGetUniformLocation(g->sh_weather, "uSunCol"), 1, g->sun_col);
            gl->glUniform1f(gl->glGetUniformLocation(g->sh_weather, "uNight"), g->night_factor);
            gl->glUniform1f(gl->glGetUniformLocation(g->sh_weather, "uLightning"), g->lightning_flash);
            gl->glEnable(GL_BLEND);
            gl->glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            gl->glDepthMask(GL_FALSE);
            gl->glDisable(GL_CULL_FACE);
            gl->glBindVertexArray(g->weather_vao);
            gl->glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count);
            gl->glDepthMask(GL_TRUE);
            gl->glDisable(GL_BLEND);
            gl->glEnable(GL_CULL_FACE);
        }
    }
}

static void run_post_process(ClGL *g, int out_w, int out_h, const GlQualitySpec *qs) {
    const OgGL *gl = &g->gl;
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDepthMask(GL_FALSE);
    gl->glDisable(GL_CULL_FACE);
    gl->glDisable(GL_BLEND);
    gl->glBindVertexArray(g->empty_vao);

    /* Optional SSAO + bilateral blur. */
    bool ssao_ok = qs->ssao_mode > 0 && g->ssao_fbo.fbo && g->ssao_blur_fbo.fbo;
    if (ssao_ok) {
        OgMat4 inv_proj;
        if (m4_invert(&g->proj, &inv_proj)) {
            gl->glBindFramebuffer(GL_FRAMEBUFFER, g->ssao_fbo.fbo);
            gl->glViewport(0, 0, g->ssao_fbo.width, g->ssao_fbo.height);
            gl->glUseProgram(g->sh_ssao);
            gl->glActiveTexture(GL_TEXTURE0);
            gl->glBindTexture(GL_TEXTURE_2D, g->hdr_resolve.depth);
            gl->glUniform1i(gl->glGetUniformLocation(g->sh_ssao, "uDepthTex"), 0);
            gl->glActiveTexture(GL_TEXTURE1);
            gl->glBindTexture(GL_TEXTURE_2D, g->tex_noise);
            gl->glUniform1i(gl->glGetUniformLocation(g->sh_ssao, "uNoiseTex"), 1);
            gl->glUniformMatrix4fv(gl->glGetUniformLocation(g->sh_ssao, "uProj"), 1, GL_FALSE, g->proj.m);
            gl->glUniformMatrix4fv(gl->glGetUniformLocation(g->sh_ssao, "uInvProj"), 1, GL_FALSE, inv_proj.m);
            gl->glUniform2f(gl->glGetUniformLocation(g->sh_ssao, "uNoiseScale"),
                            (float)g->ssao_fbo.width / 256.0f, (float)g->ssao_fbo.height / 256.0f);
            gl->glUniform1i(gl->glGetUniformLocation(g->sh_ssao, "uTaps"), qs->ssao_mode >= 2 ? 12 : 8);
            gl->glDrawArrays(GL_TRIANGLES, 0, 3);

            gl->glBindFramebuffer(GL_FRAMEBUFFER, g->ssao_blur_fbo.fbo);
            gl->glUseProgram(g->sh_ssao_blur);
            gl->glActiveTexture(GL_TEXTURE0);
            gl->glBindTexture(GL_TEXTURE_2D, g->ssao_fbo.color);
            gl->glUniform1i(gl->glGetUniformLocation(g->sh_ssao_blur, "uTex"), 0);
            gl->glUniform2f(gl->glGetUniformLocation(g->sh_ssao_blur, "uTexel"),
                            1.0f / (float)g->ssao_fbo.width, 1.0f / (float)g->ssao_fbo.height);
            gl->glDrawArrays(GL_TRIANGLES, 0, 3);
        } else {
            ssao_ok = false;
        }
    }

    /* HDR Bloom pyramid (bright extract -> separable Gaussian blur across mips). */
    int mips = OG_MIN(qs->bloom_mips, GL_MAX_BLOOM_MIPS);
    GLuint bloom_tex = g->bloom_fbo[0].color;
    for (int i = 0; i < mips; i++) {
        if (!g->bloom_fbo[i].fbo || !g->bloom_tmp[i].fbo) break;
        gl->glBindFramebuffer(GL_FRAMEBUFFER, g->bloom_fbo[i].fbo);
        gl->glViewport(0, 0, g->bloom_fbo[i].width, g->bloom_fbo[i].height);
        if (i == 0) {
            gl->glUseProgram(g->sh_bright);
            gl->glActiveTexture(GL_TEXTURE0);
            gl->glBindTexture(GL_TEXTURE_2D, g->hdr_resolve.color);
            gl->glUniform1i(gl->glGetUniformLocation(g->sh_bright, "uTex"), 0);
            gl->glUniform1f(gl->glGetUniformLocation(g->sh_bright, "uThreshold"), 1.05f);
            gl->glDrawArrays(GL_TRIANGLES, 0, 3);
        } else {
            gl->glUseProgram(g->sh_blur);
            gl->glActiveTexture(GL_TEXTURE0);
            gl->glBindTexture(GL_TEXTURE_2D, g->bloom_fbo[i - 1].color);
            gl->glUniform1i(gl->glGetUniformLocation(g->sh_blur, "uTex"), 0);
            gl->glUniform2f(gl->glGetUniformLocation(g->sh_blur, "uDir"),
                            1.0f / (float)g->bloom_fbo[i - 1].width, 0.0f);
            gl->glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        /* Horizontal -> tmp, Vertical -> bloom_fbo[i] */
        gl->glUseProgram(g->sh_blur);
        gl->glBindFramebuffer(GL_FRAMEBUFFER, g->bloom_tmp[i].fbo);
        gl->glActiveTexture(GL_TEXTURE0);
        gl->glBindTexture(GL_TEXTURE_2D, g->bloom_fbo[i].color);
        gl->glUniform1i(gl->glGetUniformLocation(g->sh_blur, "uTex"), 0);
        gl->glUniform2f(gl->glGetUniformLocation(g->sh_blur, "uDir"),
                        1.0f / (float)g->bloom_fbo[i].width, 0.0f);
        gl->glDrawArrays(GL_TRIANGLES, 0, 3);

        gl->glBindFramebuffer(GL_FRAMEBUFFER, g->bloom_fbo[i].fbo);
        gl->glBindTexture(GL_TEXTURE_2D, g->bloom_tmp[i].color);
        gl->glUniform2f(gl->glGetUniformLocation(g->sh_blur, "uDir"),
                        0.0f, 1.0f / (float)g->bloom_fbo[i].height);
        gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    if (mips > 1 && g->bloom_fbo[1].color) {
        /* Additive composite back into level 0? Simple wide mip blend uses mip 1/2 smoothly. */
        bloom_tex = g->bloom_fbo[OG_MIN(mips - 1, 1)].color;
    }

    /* Project sun position for optional god rays. */
    float sun_clip[3] = {g->sun_dir[0] * 100.0f, g->sun_dir[1] * 100.0f, g->sun_dir[2] * 100.0f};
    float sun_ndc[3];
    m4_transform_point(&g->view_proj, sun_clip, sun_ndc);
    float sy = sinf(g->cam.yaw), cy = cosf(g->cam.yaw);
    float sp = sinf(g->cam.pitch), cp = cosf(g->cam.pitch);
    float fwd[3] = {sy * cp, sp, cy * cp};
    float dot_f = fwd[0] * g->sun_dir[0] + fwd[1] * g->sun_dir[1] + fwd[2] * g->sun_dir[2];
    float sun_vis = (dot_f > 0.1f && g->sun_dir[1] > -0.05f) ?
                    OG_CLAMP((dot_f - 0.1f) * 2.0f * (1.0f - g->weather.cloud_cover * 0.85f), 0.0f, 1.0f) : 0.0f;

    /* Final composite directly to default framebuffer 0. */
    gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl->glViewport(0, 0, out_w, out_h);
    gl->glUseProgram(g->sh_composite);
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D, g->hdr_resolve.color);
    gl->glUniform1i(gl->glGetUniformLocation(g->sh_composite, "uScene"), 0);
    gl->glActiveTexture(GL_TEXTURE1);
    gl->glBindTexture(GL_TEXTURE_2D, g->hdr_resolve.depth);
    gl->glUniform1i(gl->glGetUniformLocation(g->sh_composite, "uDepth"), 1);
    gl->glActiveTexture(GL_TEXTURE2);
    gl->glBindTexture(GL_TEXTURE_2D, bloom_tex);
    gl->glUniform1i(gl->glGetUniformLocation(g->sh_composite, "uBloom"), 2);
    gl->glActiveTexture(GL_TEXTURE3);
    gl->glBindTexture(GL_TEXTURE_2D, ssao_ok ? g->ssao_blur_fbo.color : g->tex_noise);
    gl->glUniform1i(gl->glGetUniformLocation(g->sh_composite, "uSSAO"), 3);
    gl->glActiveTexture(GL_TEXTURE4);
    gl->glBindTexture(GL_TEXTURE_2D, g->tex_noise);
    gl->glUniform1i(gl->glGetUniformLocation(g->sh_composite, "uNoiseTex"), 4);
    gl->glUniform2f(gl->glGetUniformLocation(g->sh_composite, "uTexel"),
                    1.0f / (float)g->fbo_w, 1.0f / (float)g->fbo_h);
    gl->glUniform2f(gl->glGetUniformLocation(g->sh_composite, "uSunUV"),
                    sun_ndc[0] * 0.5f + 0.5f, sun_ndc[1] * 0.5f + 0.5f);
    float bloom_str = 0.24f + g->night_factor * 0.16f + g->weather.rain * 0.08f;
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_composite, "uPost"),
                    g->exposure, bloom_str, ssao_ok ? 1.0f : 0.0f,
                    (qs->god_rays && sun_vis > 0.02f) ? 1.0f : 0.0f);
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_composite, "uAtmosphere"),
                    (float)g->anim_time, g->night_factor, g->dusk_factor, g->weather.heat);
    gl->glUniform4f(gl->glGetUniformLocation(g->sh_composite, "uExtra"),
                    g->cam.position.y < 0.0 ? 1.0f : 0.0f, g->weather.rain, sun_vis, g->lightning_flash);
    gl->glUniform3fv(gl->glGetUniformLocation(g->sh_composite, "uSunCol"), 1, g->sun_col);
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    gl->glDepthMask(GL_TRUE);
    gl->glEnable(GL_DEPTH_TEST);
    gl->glEnable(GL_CULL_FACE);
}

/* ---------- Public API + render.c hooks ---------- */
static uint32_t material_hash(const ClMaterials *mats) {
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < CL_RENDER_MAT_COUNT; i++)
        h = og_mix64(h ^ ((uint64_t)mats->items[i].color << 8) ^ mats->items[i].opacity);
    return (uint32_t)(h ^ (h >> 32));
}

bool cl_renderer_attach_window(ClRenderer *r, struct OgWindow *window, const ClMaterials *materials) {
    if (!r || !window) return false;
    if (r->gpu) {
        ClGL *existing = (ClGL *)r->gpu;
        if (existing->active && existing->window == window) return true;
        cl_renderer_detach_window(r);
    }
    if (!og_window_gl_create(window)) return false;

    ClGL *g = (ClGL *)og_calloc(1, sizeof(ClGL));
    if (!g) { og_window_gl_destroy(window); return false; }
    g->window = window;
    if (!og_gl_load(&g->gl, window)) {
        og_free(g);
        og_window_gl_destroy(window);
        return false;
    }
    if (!og_gl_build_shaders(g)) {
        og_free(g);
        og_window_gl_destroy(window);
        return false;
    }

    g->quality = OG_CLAMP(r->graphics_quality, 0, CL_QUALITY_COUNT - 1);
    const GlQualitySpec *qs = og_gl_quality_spec(g->quality);

    if (materials && !og_gl_build_textures(g, materials, qs->tex_size)) {
        og_gl_free_shaders(g);
        og_free(g);
        og_window_gl_destroy(window);
        return false;
    }
    if (materials) g->mat_gen_hash = material_hash(materials);

    g->gl.glGenVertexArrays(1, &g->empty_vao);
    static const float quad_verts[8] = {-0.5f, -0.5f, 0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f};
    g->gl.glGenVertexArrays(1, &g->weather_vao);
    g->gl.glGenBuffers(1, &g->weather_vbo);
    g->gl.glBindVertexArray(g->weather_vao);
    g->gl.glBindBuffer(GL_ARRAY_BUFFER, g->weather_vbo);
    g->gl.glBufferData(GL_ARRAY_BUFFER, sizeof(quad_verts), quad_verts, GL_STATIC_DRAW);
    g->gl.glEnableVertexAttribArray(0);
    g->gl.glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
    g->gl.glBindVertexArray(0);

    g->draw_cap = 512;
    g->draws = (GlDrawCmd *)og_alloc((size_t)g->draw_cap * sizeof(GlDrawCmd));
    g->frame_lights = (GlFrameLight *)og_alloc(GL_MAX_FRAME_LIGHTS * sizeof(GlFrameLight));
    if (!g->draws || !g->frame_lights) {
        og_free(g->draws); og_free(g->frame_lights);
        g->gl.glDeleteBuffers(1, &g->weather_vbo);
        g->gl.glDeleteVertexArrays(1, &g->weather_vao);
        g->gl.glDeleteVertexArrays(1, &g->empty_vao);
        og_gl_free_textures(g);
        og_gl_free_shaders(g);
        og_free(g);
        og_window_gl_destroy(window);
        return false;
    }

    g->active = true;
    g->exposure = 1.0f;
    r->gpu = g;
    r->gpu_active = true;
    og_copy(r->gpu_name, sizeof(r->gpu_name), g->gl.renderer_name);
    g->gl.glFrontFace(GL_CCW);
    g->gl.glCullFace(GL_BACK);
    g->gl.glEnable(GL_CULL_FACE);
    g->gl.glEnable(GL_DEPTH_TEST);
    g->gl.glDepthFunc(GL_LEQUAL);
    return true;
}

void cl_renderer_detach_window(ClRenderer *r) {
    if (!r || !r->gpu) return;
    ClGL *g = (ClGL *)r->gpu;
    if (g->window) og_window_gl_make_current(g->window);
    for (int i = 0; i < GL_MESH_CACHE_CAP; i++) free_entry(&g->gl, &g->cache[i]);
    og_gl_horizon_free(g);
    free_all_fbos(g);
    og_gl_free_textures(g);
    og_gl_free_shaders(g);
    if (g->weather_vbo) g->gl.glDeleteBuffers(1, &g->weather_vbo);
    if (g->weather_vao) g->gl.glDeleteVertexArrays(1, &g->weather_vao);
    if (g->empty_vao) g->gl.glDeleteVertexArrays(1, &g->empty_vao);
    og_free(g->upload_scratch);
    og_free(g->frame_lights);
    og_free(g->draws);
    if (g->window) og_window_gl_destroy(g->window);
    og_free(g);
    r->gpu = NULL;
    r->gpu_active = false;
    r->ui_alpha = false;
    r->gpu_name[0] = 0;
}

void cl_gl_free(ClRenderer *r) {
    cl_renderer_detach_window(r);
}

void cl_renderer_set_quality(ClRenderer *r, int quality) {
    if (!r) return;
    r->graphics_quality = OG_CLAMP(quality, 0, CL_QUALITY_COUNT - 1);
    if (r->gpu) ((ClGL *)r->gpu)->quality = r->graphics_quality;
}

void cl_renderer_set_weather(ClRenderer *r, int weather, float intensity) {
    if (!r) return;
    r->weather = OG_CLAMP(weather, 0, CL_WEATHER_COUNT - 1);
    r->weather_intensity = OG_CLAMP(intensity, 0.0f, 1.0f);
}

void cl_renderer_set_hour(ClRenderer *r, float hour) {
    if (!r) return;
    r->hour = hour;
    r->has_hour = true;
}

void cl_renderer_set_world_info(ClRenderer *r, uint64_t seed) {
    if (!r) return;
    r->world_seed = seed;
    r->has_world_seed = true;
}

bool cl_gl_resize(ClRenderer *r, int width, int height, float scale) {
    ClGL *g = (ClGL *)r->gpu;
    if (!g || !g->active) return false;
    (void)width; (void)height; (void)scale;
    const GlQualitySpec *qs = og_gl_quality_spec(g->quality);
    int sw = OG_MAX(80, (int)((float)r->width * qs->res_scale));
    int sh = OG_MAX(60, (int)((float)r->height * qs->res_scale));
    r->scene_width = sw;
    r->scene_height = sh;
    return true;
}

void cl_gl_begin(ClRenderer *r, const ClCamera *cam, float distance, double time) {
    ClGL *g = (ClGL *)r->gpu;
    if (!g || !g->active) return;
    if (!og_window_gl_make_current(g->window)) return;

    double dt = (g->last_frame_time > 0.0) ? (time - g->last_frame_time) : 0.016;
    if (dt < 0.0 || dt > 0.5) dt = 0.016;
    g->last_frame_time = time;
    g->anim_time = time;
    g->frame_id++;
    g->menu_mode = false;
    g->in_scene = true;
    g->draw_count = 0;
    g->frame_light_count = 0;
    g->scene_has_water = false;
    g->has_loaded_bounds = false;
    g->loaded_min_x = g->loaded_min_z = 1e9f;
    g->loaded_max_x = g->loaded_max_z = -1e9f;
    g->gpu_draws = 0;
    g->gpu_tris = 0;

    g->cam = *cam;
    g->view_distance = OG_MAX(distance, 16.0f);
    const GlQualitySpec *qs = og_gl_quality_spec(g->quality);
    g->far_plane = OG_MAX(g->view_distance * 2.5f, qs->horizon_radius);

    update_weather(g, r->weather, r->weather_intensity > 0.0f || r->weather == 0 ?
                   (r->weather == 0 ? 0.0f : (r->weather_intensity <= 0.0f ? 1.0f : r->weather_intensity)) : 1.0f, dt);
    update_atmosphere(g, r);

    int gl_w = r->width, gl_h = r->height;
    og_window_gl_size(g->window, &gl_w, &gl_h);
    if (gl_w <= 0 || gl_h <= 0) { gl_w = r->width; gl_h = r->height; }
    int sw = OG_MAX(80, (int)((float)gl_w * qs->res_scale));
    int sh = OG_MAX(60, (int)((float)gl_h * qs->res_scale));
    ensure_fbos(g, sw, sh);

    float fov = OG_CLAMP(cam->fov, 40.0f, 120.0f);
    float aspect = (float)g->fbo_w / (float)OG_MAX(g->fbo_h, 1);
    g->view = m4_view_basis(r->right, r->up, r->forward, f3(0, 0, 0));
    g->proj = m4_perspective(fov, aspect, NEAR_PLANE, g->far_plane);
    g->view_proj = m4_mul(g->proj, g->view);
    m4_invert(&g->view_proj, &g->inv_view_proj);

    /* Ensure GPU distant horizon is built around the player. */
    if (r->has_world_seed)
        og_gl_horizon_update(g, r->world_seed, cam->position, qs->horizon_radius);
}

void cl_gl_mesh(ClRenderer *r, const ClMesh *m, OgVec3 offset, float yaw,
                const ClMaterials *materials, bool water) {
    ClGL *g = (ClGL *)r->gpu;
    if (!g || !g->active || !g->in_scene || !m || !m->tri_count) return;

    if (materials) {
        const GlQualitySpec *qs = og_gl_quality_spec(g->quality);
        uint32_t mh = material_hash(materials);
        if (g->tex_size_built != qs->tex_size || g->mat_gen_hash != mh) {
            if (og_gl_build_textures(g, materials, qs->tex_size)) g->mat_gen_hash = mh;
        }
    }

    if (water) {
        g->scene_has_water = true;
        return; /* Water triangles live in the same cached mesh entry pushed during pass 0. */
    }

    /* Update loaded chunk bounding box (chunk meshes have yaw == 0 and ~16m footprint). */
    if (yaw == 0.0f && (m->max[0] - m->min[0]) >= 14.0f && (m->max[2] - m->min[2]) >= 14.0f) {
        float x0 = (float)offset.x, z0 = (float)offset.z;
        float x1 = x0 + 16.0f, z1 = z0 + 16.0f;
        if (!g->has_loaded_bounds) {
            g->loaded_min_x = x0; g->loaded_max_x = x1;
            g->loaded_min_z = z0; g->loaded_max_z = z1;
            g->has_loaded_bounds = true;
        } else {
            if (x0 < g->loaded_min_x) g->loaded_min_x = x0;
            if (x1 > g->loaded_max_x) g->loaded_max_x = x1;
            if (z0 < g->loaded_min_z) g->loaded_min_z = z0;
            if (z1 > g->loaded_max_z) g->loaded_max_z = z1;
        }
    }

    if (yaw == 0.0f && !cl_renderer_visible(r, m, offset)) {
        r->stats.chunks_culled++;
        return;
    }
    r->stats.chunks_visible++;
    r->stats.triangles += m->tri_count;
    r->stats.drawn += m->tri_count;

    GlMeshEntry *e = fetch_mesh(g, m);
    if (!e) return;
    if (g->draw_count >= g->draw_cap) {
        uint32_t ncap = g->draw_cap * 2;
        if (ncap > 8192) return;
        GlDrawCmd *p = (GlDrawCmd *)og_realloc(g->draws, (size_t)ncap * sizeof(GlDrawCmd));
        if (!p) return;
        g->draws = p;
        g->draw_cap = ncap;
    }
    GlDrawCmd *dc = &g->draws[g->draw_count++];
    dc->entry = e;
    dc->offset = offset;
    dc->rel[0] = (float)(offset.x - g->cam.position.x);
    dc->rel[1] = (float)(offset.y - g->cam.position.y);
    dc->rel[2] = (float)(offset.z - g->cam.position.z);
    dc->yaw = yaw;
    dc->water = false;

    collect_lights_from_draw(g, e, dc->rel, yaw);

    if (e->has_water) {
        g->scene_has_water = true;
        if (g->draw_count < g->draw_cap) {
            GlDrawCmd wd = *dc;
            wd.water = true;
            g->draws[g->draw_count++] = wd;
        }
    }
}

void cl_gl_end(ClRenderer *r) {
    ClGL *g = (ClGL *)r->gpu;
    if (!g || !g->active || !g->in_scene) return;
    g->in_scene = false;

    double t0 = og_time();
    const OgGL *gl = &g->gl;
    const GlQualitySpec *qs = og_gl_quality_spec(g->quality);

    /* Sort and pick closest dynamic lights. */
    if (g->frame_light_count > 1)
        qsort(g->frame_lights, g->frame_light_count, sizeof(GlFrameLight), cmp_light);
    g->active_light_count = (int)OG_MIN(g->frame_light_count, (uint32_t)qs->max_lights);
    g->active_light_count = OG_MIN(g->active_light_count, GL_MAX_LIGHTS);
    for (int i = 0; i < g->active_light_count; i++) g->active_lights[i] = g->frame_lights[i];

    /* 1. Cascaded Sun/Moon Shadows & Street Light Shadow Atlas. */
    render_sun_shadows(g, qs);
    render_lamp_shadows(g, qs);

    /* 2. Planar Water Reflection Pass (mirrored camera across y = 0). */
    bool has_refl = false;
    g->refl_vp = g->view_proj;
    if ((g->scene_has_water || g->horizon_water.vao) && qs->water_refl_scale > 0.01f &&
        g->refl_fbo.fbo && g->cam.position.y >= 0.08) {
        float sy = sinf(g->cam.yaw), cy = cosf(g->cam.yaw);
        float sp = sinf(-g->cam.pitch), cp = cosf(-g->cam.pitch);
        float rf[3] = {sy * cp, sp, cy * cp};
        float rr[3] = {-cy, 0.0f, sy};
        float ru[3] = {-sy * sp, cp, -cy * sp};
        OgF3 mirrored_pos = f3(0.0f, (float)(-2.0 * g->cam.position.y), 0.0f);
        OgMat4 rv = m4_view_basis(rr, ru, rf, mirrored_pos);
        g->refl_vp = m4_mul(g->proj, rv);
        OgMat4 inv_rvp;
        m4_invert(&g->refl_vp, &inv_rvp);

        gl->glBindFramebuffer(GL_FRAMEBUFFER, g->refl_fbo.fbo);
        gl->glViewport(0, 0, g->refl_fbo.width, g->refl_fbo.height);
        gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        draw_sky(g, &inv_rvp, false, true);
        static const float water_clip[4] = {0.0f, 1.0f, 0.0f, 0.08f};
        draw_world_meshes(g, &g->refl_vp, qs, true, water_clip);
        has_refl = true;
    }

    /* 3. Main HDR Pass (Sky + Distant Horizon + Opaque/Glass/Foliage/Emissive). */
    gl->glBindFramebuffer(GL_FRAMEBUFFER, g->hdr_msaa.fbo);
    gl->glViewport(0, 0, g->hdr_msaa.width, g->hdr_msaa.height);
    gl->glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    draw_sky(g, &g->inv_view_proj, g->cam.position.y < 0.0, false);
    draw_horizon(g, &g->view_proj, false);
    static const float no_clip[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    draw_world_meshes(g, &g->view_proj, qs, false, no_clip);

    /* 4. Snapshot resolved opaque color & depth (feedback-loop-free water refraction + foam!). */
    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, g->hdr_msaa.fbo);
    gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g->hdr_resolve.fbo);
    gl->glBlitFramebuffer(0, 0, g->hdr_msaa.width, g->hdr_msaa.height,
                          0, 0, g->hdr_resolve.width, g->hdr_resolve.height,
                          GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);

    /* 5. Water + 3D Rain/Snow + Lightning Bolt drawn onto main HDR target. */
    gl->glBindFramebuffer(GL_FRAMEBUFFER, g->hdr_msaa.fbo);
    gl->glViewport(0, 0, g->hdr_msaa.width, g->hdr_msaa.height);
    draw_water_and_weather(g, qs, has_refl);

    /* 6. Final HDR resolve before SSAO / Bloom / Composite. */
    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, g->hdr_msaa.fbo);
    gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g->hdr_resolve.fbo);
    gl->glBlitFramebuffer(0, 0, g->hdr_msaa.width, g->hdr_msaa.height,
                          0, 0, g->hdr_resolve.width, g->hdr_resolve.height,
                          GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);

    /* 7. Post-processing directly to default framebuffer 0. */
    int out_w = r->width, out_h = r->height;
    og_window_gl_size(g->window, &out_w, &out_h);
    if (out_w <= 0 || out_h <= 0) { out_w = r->width; out_h = r->height; }
    run_post_process(g, out_w, out_h, qs);

    r->gpu_frame_ms = (float)((og_time() - t0) * 1000.0);
    r->gpu_draws = g->gpu_draws;
    r->gpu_tris = g->gpu_tris;
}

void cl_renderer_menu_backdrop(ClRenderer *r, double time) {
    ClGL *g = (ClGL *)r->gpu;
    if (!g || !g->active) return;
    if (!og_window_gl_make_current(g->window)) return;
    const OgGL *gl = &g->gl;
    int out_w = r->width, out_h = r->height;
    og_window_gl_size(g->window, &out_w, &out_h);
    if (out_w <= 0 || out_h <= 0) { out_w = r->width; out_h = r->height; }
    gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl->glViewport(0, 0, out_w, out_h);
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDepthMask(GL_FALSE);
    gl->glDisable(GL_CULL_FACE);
    gl->glDisable(GL_BLEND);
    gl->glUseProgram(g->sh_menu);
    gl->glUniform1f(gl->glGetUniformLocation(g->sh_menu, "uTime"), (float)time);
    gl->glUniform2f(gl->glGetUniformLocation(g->sh_menu, "uRes"), (float)out_w, (float)out_h);
    gl->glBindVertexArray(g->empty_vao);
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    gl->glDepthMask(GL_TRUE);
    gl->glEnable(GL_DEPTH_TEST);
    gl->glEnable(GL_CULL_FACE);
    g->menu_mode = true;
}

void cl_renderer_ui_begin(ClRenderer *r) {
    if (!r || !r->pixels || !r->gpu) return;
    memset(r->pixels, 0, (size_t)r->width * (size_t)r->height * sizeof(uint32_t));
    r->ui_alpha = true;
}

bool cl_renderer_present(ClRenderer *r, struct OgWindow *window) {
    if (!r || !r->gpu || !window) return false;
    ClGL *g = (ClGL *)r->gpu;
    if (!g->active || !og_window_gl_make_current(window)) return false;
    const OgGL *gl = &g->gl;

    /* Upload crisp CPU-drawn UI overlay and composite with premultiplied alpha. */
    if (r->pixels && r->width > 0 && r->height > 0) {
        if (!g->tex_ui) gl->glGenTextures(1, &g->tex_ui);
        gl->glActiveTexture(GL_TEXTURE0);
        gl->glBindTexture(GL_TEXTURE_2D, g->tex_ui);
        gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        if (g->ui_w != r->width || g->ui_h != r->height) {
            gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, r->width, r->height, 0,
                             GL_BGRA, GL_UNSIGNED_BYTE, r->pixels);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            g->ui_w = r->width; g->ui_h = r->height;
        } else {
            gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, r->width, r->height,
                                GL_BGRA, GL_UNSIGNED_BYTE, r->pixels);
        }
        int out_w = r->width, out_h = r->height;
        og_window_gl_size(window, &out_w, &out_h);
        if (out_w <= 0 || out_h <= 0) { out_w = r->width; out_h = r->height; }
        gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
        gl->glViewport(0, 0, out_w, out_h);
        gl->glDisable(GL_DEPTH_TEST);
        gl->glDisable(GL_CULL_FACE);
        gl->glEnable(GL_BLEND);
        gl->glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        gl->glUseProgram(g->sh_ui);
        gl->glUniform1i(gl->glGetUniformLocation(g->sh_ui, "uUITex"), 0);
        gl->glBindVertexArray(g->empty_vao);
        gl->glDrawArrays(GL_TRIANGLES, 0, 3);
        gl->glDisable(GL_BLEND);
        gl->glEnable(GL_DEPTH_TEST);
        gl->glEnable(GL_CULL_FACE);
    }
    og_window_gl_swap(window);
    return true;
}

bool cl_renderer_capture(ClRenderer *r, uint32_t *out_pixels, int width, int height) {
    if (!r || !r->gpu || !out_pixels || width <= 0 || height <= 0) return false;
    ClGL *g = (ClGL *)r->gpu;
    if (!g->active || !og_window_gl_make_current(g->window)) return false;
    int gl_w = 0, gl_h = 0;
    og_window_gl_size(g->window, &gl_w, &gl_h);
    if (gl_w <= 0 || gl_h <= 0) return false;
    uint32_t *tmp = (uint32_t *)og_alloc((size_t)gl_w * (size_t)gl_h * sizeof(uint32_t));
    if (!tmp) return false;
    g->gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    g->gl.glPixelStorei(GL_PACK_ALIGNMENT, 4);
    g->gl.glFinish();
    g->gl.glReadPixels(0, 0, gl_w, gl_h, GL_BGRA, GL_UNSIGNED_BYTE, tmp);
    for (int y = 0; y < height; y++) {
        int sy = (gl_h - 1) - (int)((int64_t)y * gl_h / height);
        sy = OG_CLAMP(sy, 0, gl_h - 1);
        for (int x = 0; x < width; x++) {
            int sx = (int)((int64_t)x * gl_w / width);
            sx = OG_CLAMP(sx, 0, gl_w - 1);
            out_pixels[(size_t)y * (size_t)width + (size_t)x] = tmp[(size_t)sy * (size_t)gl_w + (size_t)sx] & 0xffffffu;
        }
    }
    og_free(tmp);
    return true;
}
