#include "gl_internal.h"

/* The renderer that needs no graphics card. While OpenGL draws, everything goes to
 * gl_render.c, and only pixels is used here, for the interface. */

#define NEAR_PLANE .08f
#define PI_F 3.14159265358979323846f

typedef struct {
    float x, y, z;       /* camera space */
    float u, v;
} ClipVertex;

typedef struct {
    float x, y;
    float iz, uz, vz;
} ScreenVertex;

OgVec3 cl_direction(float yaw, float pitch) {
    OgVec3 d = {sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch)};
    return d;
}

void cl_renderer_free(ClRenderer *r) {
    cl_renderer_detach_window(r);
    og_free(r->pixels);
    og_free(r->depth);
    og_free(r->scene);
    og_free(r->scratch);
    memset(r, 0, sizeof(*r));
}

bool cl_renderer_resize(ClRenderer *r, int width, int height, float scale) {
    width = OG_CLAMP(width, 160, 2560);
    height = OG_CLAMP(height, 120, 1600);
    if (!isfinite(scale)) scale = 1;
    scale = OG_CLAMP(scale, .25f, 1.0f);
    if (r->gpu) scale = 1;
    int sw = OG_MAX(80, (int)((float)width * scale));
    int sh = OG_MAX(60, (int)((float)height * scale));
    if (r->pixels && r->width == width && r->height == height &&
        r->scene_width == sw && r->scene_height == sh && !r->scene == (r->gpu != NULL)) return true;

    uint32_t *pixels = r->pixels;
    bool new_pixels = !pixels || r->width != width || r->height != height;
    if (new_pixels) {
        pixels = (uint32_t *)og_alloc((size_t)width * (size_t)height * sizeof(uint32_t));
        if (!pixels) return false;
    }
    uint32_t *scene = r->gpu ? NULL : og_alloc((size_t)sw * (size_t)sh * sizeof(uint32_t));
    float *depth = r->gpu ? NULL : og_alloc((size_t)sw * (size_t)sh * sizeof(float));
    if (!r->gpu && (!scene || !depth)) {
        if (new_pixels) og_free(pixels);
        og_free(scene); og_free(depth);
        return false;
    }
    if (new_pixels) og_free(r->pixels);
    og_free(r->scene); og_free(r->depth);
    r->pixels = pixels; r->scene = scene; r->depth = depth;
    r->width = width; r->height = height;
    r->scene_width = sw; r->scene_height = sh;
    if (r->dynamic_scale <= 0) r->dynamic_scale = 1;
    return true;
}

static uint32_t mix_color(uint32_t a, uint32_t b, unsigned t) {
    unsigned inv = 256 - t;
    uint32_t rb = (((a & 0xff00ff) * inv + (b & 0xff00ff) * t) >> 8) & 0xff00ff;
    uint32_t g = (((a & 0x00ff00) * inv + (b & 0x00ff00) * t) >> 8) & 0x00ff00;
    return rb | g;
}

void cl_renderer_begin(ClRenderer *r, const ClCamera *cam, float distance, double time) {
    r->origin = cam->position;
    float sy = sinf(cam->yaw), cy = cosf(cam->yaw);
    float sp = sinf(cam->pitch), cp = cosf(cam->pitch);
    r->forward[0] = sy * cp; r->forward[1] = sp; r->forward[2] = cy * cp;
    r->right[0] = -cy; r->right[1] = 0; r->right[2] = sy;
    r->up[0] = -sy * sp; r->up[1] = cp; r->up[2] = -cy * sp;
    float fov = OG_CLAMP(cam->fov, 40.0f, 120.0f);
    r->focal = (float)r->scene_height * .5f / tanf(fov * PI_F / 360.0f);
    r->distance = OG_MAX(distance, 8.0f);
    float night = OG_CLAMP(r->night, 0, 1);
    r->fog_color = mix_color(0xc5dce5, 0x18243b, (unsigned)(night * 256));
    memset(&r->stats, 0, sizeof(r->stats));

    if (r->gpu) {
        cl_gl_begin(r, cam, time);
        return;
    }

    int w = r->scene_width, h = r->scene_height;
    /* Sun direction in camera space. */
    float sun[3] = {-.42f, .48f, -.76f};
    float sl = sqrtf(sun[0]*sun[0] + sun[1]*sun[1] + sun[2]*sun[2]);
    for (int k = 0; k < 3; k++) sun[k] /= sl;
    float sx = sun[0]*r->right[0] + sun[1]*r->right[1] + sun[2]*r->right[2];
    float syy = sun[0]*r->up[0] + sun[1]*r->up[1] + sun[2]*r->up[2];
    float sz = sun[0]*r->forward[0] + sun[1]*r->forward[1] + sun[2]*r->forward[2];
    float sunx = -10000, suny = -10000;
    if (sz > .01f) {
        sunx = (float)w * .5f + sx / sz * r->focal;
        suny = (float)h * .5f - syy / sz * r->focal;
    }
    float radius = (float)h * .035f;

    for (int y = 0; y < h; y++) {
        float vy = ((float)h * .5f - ((float)y + .5f)) / r->focal;
        float center_up = r->forward[1] + r->up[1] * vy;
        uint32_t *row = r->scene + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            float vx = (((float)x + .5f) - (float)w * .5f) / r->focal;
            float elevation = center_up + r->right[1] * vx;
            uint32_t color;
            if (elevation <= 0) color = r->fog_color;
            else {
                float t = elevation * 1.65f;
                if (t > 1) t = 1;
                uint32_t zenith = mix_color(0x5b9fc9, 0x080f24, (unsigned)(night * 256));
                color = mix_color(r->fog_color, zenith, (unsigned)(t * 256));
            }
            if (!r->low_spec && night < .5f && sz > .01f) {
                float dx = (float)x - sunx, dy = (float)y - suny;
                float dd = dx * dx + dy * dy;
                if (dd < radius * radius * 9) {
                    if (dd < radius * radius) color = 0xfff4cf;
                    else {
                        float glow = 1 - (sqrtf(dd) - radius) / (2 * radius);
                        color = mix_color(color, 0xfff0c0, (unsigned)(OG_CLAMP(glow, 0, 1) * 90));
                    }
                }
            }
            row[x] = color;
        }
        memset(r->depth + (size_t)y * (size_t)w, 0, (size_t)w * sizeof(float));
    }
}

static float plane_distance(const ClRenderer *r, const ClipVertex *v, int plane) {
    float hx = (float)r->scene_width * .5f / r->focal;
    float hy = (float)r->scene_height * .5f / r->focal;
    switch (plane) {
    case 0: return v->z - NEAR_PLANE;
    case 1: return r->distance - v->z;
    case 2: return v->x + hx * v->z;
    case 3: return hx * v->z - v->x;
    case 4: return v->y + hy * v->z;
    default: return hy * v->z - v->y;
    }
}

bool cl_renderer_visible(const ClRenderer *r, const ClMesh *m, OgVec3 offset) {
    if (!m->tri_count) return false;
    float hx = (float)r->scene_width * .5f / r->focal;
    float hy = (float)r->scene_height * .5f / r->focal;
    unsigned outside = 63;
    float ox = (float)(offset.x - r->origin.x);
    float oy = (float)(offset.y - r->origin.y);
    float oz = (float)(offset.z - r->origin.z);
    for (int i = 0; i < 8; i++) {
        float x = ox + ((i & 1) ? m->max[0] : m->min[0]);
        float y = oy + ((i & 2) ? m->max[1] : m->min[1]);
        float z = oz + ((i & 4) ? m->max[2] : m->min[2]);
        float cx = x*r->right[0] + y*r->right[1] + z*r->right[2];
        float cy = x*r->up[0] + y*r->up[1] + z*r->up[2];
        float cz = x*r->forward[0] + y*r->forward[1] + z*r->forward[2];
        unsigned code = 0;
        if (cz < NEAR_PLANE) code |= 1;
        if (cz > r->distance) code |= 2;
        if (cx < -hx * cz) code |= 4;
        if (cx > hx * cz) code |= 8;
        if (cy < -hy * cz) code |= 16;
        if (cy > hy * cz) code |= 32;
        outside &= code;
    }
    return outside == 0;
}

typedef struct {
    uint32_t color;
    const uint8_t *texture;
    int light;
    int alpha;
    bool water;
} Shade;

static void raster(ClRenderer *r, const ClipVertex *a, const ClipVertex *b, const ClipVertex *c,
                   const Shade *sh, bool double_sided) {
    const ClipVertex *in[3] = {a, b, c};
    ScreenVertex v[3];
    float hw = (float)r->scene_width * .5f, hh = (float)r->scene_height * .5f;
    for (int i = 0; i < 3; i++) {
        float iz = 1.0f / in[i]->z;
        v[i].x = hw + in[i]->x * iz * r->focal;
        v[i].y = hh - in[i]->y * iz * r->focal;
        v[i].iz = iz;
        v[i].uz = in[i]->u * iz;
        v[i].vz = in[i]->v * iz;
    }
    float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) -
                 (v[1].y - v[0].y) * (v[2].x - v[0].x);
    if (fabsf(area) < 1e-7f) return;
    /* Right-handed outward winding becomes clockwise on a y-down screen. */
    if (area > 0 && !double_sided) return;

    float inv = 1.0f / area;
    float dx1 = v[1].x - v[0].x, dy1 = v[1].y - v[0].y;
    float dx2 = v[2].x - v[0].x, dy2 = v[2].y - v[0].y;
    float iz1 = v[1].iz - v[0].iz, iz2 = v[2].iz - v[0].iz;
    float u1 = v[1].uz - v[0].uz, u2 = v[2].uz - v[0].uz;
    float t1 = v[1].vz - v[0].vz, t2 = v[2].vz - v[0].vz;
    float dizx = (iz1 * dy2 - iz2 * dy1) * inv;
    float dizy = (dx1 * iz2 - dx2 * iz1) * inv;
    float dux = (u1 * dy2 - u2 * dy1) * inv;
    float duy = (dx1 * u2 - dx2 * u1) * inv;
    float dvx = (t1 * dy2 - t2 * dy1) * inv;
    float dvy = (dx1 * t2 - dx2 * t1) * inv;

    ScreenVertex s0 = v[0], s1 = v[1], s2 = v[2], tmp;
    if (s0.y > s1.y) { tmp = s0; s0 = s1; s1 = tmp; }
    if (s1.y > s2.y) { tmp = s1; s1 = s2; s2 = tmp; }
    if (s0.y > s1.y) { tmp = s0; s0 = s1; s1 = tmp; }
    if (s2.y - s0.y < 1e-6f) return;

    int ystart = (int)ceilf(s0.y - .5f);
    int yend = (int)ceilf(s2.y - .5f);
    ystart = OG_MAX(ystart, 0);
    yend = OG_MIN(yend, r->scene_height);
    if (ystart >= yend) return;

    float long_dx = (s2.x - s0.x) / (s2.y - s0.y);
    float top_dx = s1.y > s0.y ? (s1.x - s0.x) / (s1.y - s0.y) : 0;
    float bot_dx = s2.y > s1.y ? (s2.x - s1.x) / (s2.y - s1.y) : 0;

    int base_r = (int)((sh->color >> 16) & 255) * sh->light / 256;
    int base_g = (int)((sh->color >> 8) & 255) * sh->light / 256;
    int base_b = (int)(sh->color & 255) * sh->light / 256;
    base_r = OG_MIN(base_r, 255); base_g = OG_MIN(base_g, 255); base_b = OG_MIN(base_b, 255);

    float fog_start = r->distance * .48f;
    float fog_range = r->distance - fog_start;
    float inv_fog = 256.0f / fog_range;
    r->stats.drawn++;

    for (int y = ystart; y < yend; y++) {
        float py = (float)y + .5f;
        float xa = s0.x + (py - s0.y) * long_dx;
        float xb = py < s1.y ? s0.x + (py - s0.y) * top_dx : s1.x + (py - s1.y) * bot_dx;
        if (xa > xb) { float t = xa; xa = xb; xb = t; }
        int xs = (int)ceilf(xa - .5f), xe = (int)ceilf(xb - .5f);
        xs = OG_MAX(xs, 0); xe = OG_MIN(xe, r->scene_width);
        if (xs >= xe) continue;

        float px = (float)xs + .5f - v[0].x;
        float qy = py - v[0].y;
        float iz = v[0].iz + dizx * px + dizy * qy;
        float uz = v[0].uz + dux * px + duy * qy;
        float vz = v[0].vz + dvx * px + dvy * qy;
        size_t index = (size_t)y * (size_t)r->scene_width + (size_t)xs;

        /* Perspective correction is evaluated every eight pixels; intermediate
         * samples use linear interpolation within each short span. */
        for (int x = xs; x < xe;) {
            int span = OG_MIN(8, xe - x);
            float z0 = 1.0f / OG_MAX(iz, 1e-8f);
            float iz_end = iz + dizx * (float)span;
            float z1 = 1.0f / OG_MAX(iz_end, 1e-8f);
            float u0 = uz * z0, w0 = vz * z0;
            float u_end = (uz + dux * (float)span) * z1;
            float w_end = (vz + dvx * (float)span) * z1;
            float step = 1.0f / (float)span;
            float du = (u_end - u0) * step, dw = (w_end - w0) * step;
            float f0 = (z0 - fog_start) * inv_fog;
            float f1 = (z1 - fog_start) * inv_fog;
            f0 = OG_CLAMP(f0, 0, 256); f1 = OG_CLAMP(f1, 0, 256);
            float df = (f1 - f0) * step;

            for (int k = 0; k < span; k++, x++, index++) {
                if (iz > r->depth[index]) {
                    int rr = base_r, gg = base_g, bb = base_b;
                    if (sh->texture) {
                        int tx = (int)floorf(u0 * CL_TEX_SIZE) & (CL_TEX_SIZE - 1);
                        int ty = (int)floorf(w0 * CL_TEX_SIZE) & (CL_TEX_SIZE - 1);
                        const uint8_t *tex = sh->texture + (ty * CL_TEX_SIZE + tx) * 3;
                        rr = (rr * tex[0]) >> 8;
                        gg = (gg * tex[1]) >> 8;
                        bb = (bb * tex[2]) >> 8;
                    } else {
                        rr = (rr * 224) >> 8; gg = (gg * 224) >> 8; bb = (bb * 224) >> 8;
                    }
                    uint32_t color = ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
                    if (f0 >= 1) color = mix_color(color, r->fog_color, (unsigned)f0);
                    if (sh->water) {
                        color = mix_color(r->scene[index], color, (unsigned)sh->alpha);
                    } else {
                        r->depth[index] = iz;
                    }
                    r->scene[index] = color;
                    r->stats.pixels++;
                }
                iz += dizx; uz += dux; vz += dvx;
                u0 += du; w0 += dw; f0 += df;
            }
        }
    }
}

static void draw_triangle(ClRenderer *r, const ClipVertex *a, const ClipVertex *b,
                          const ClipVertex *c, const ClTri *tri, const ClMaterials *materials) {
    float hx = (float)r->scene_width * .5f / r->focal;
    float hy = (float)r->scene_height * .5f / r->focal;
    const ClipVertex *p[3] = {a, b, c};
    unsigned codes[3];
    for (int i = 0; i < 3; i++) {
        unsigned code = 0;
        const ClipVertex *v = p[i];
        if (v->z < NEAR_PLANE) code |= 1;
        if (v->z > r->distance) code |= 2;
        if (v->x < -hx * v->z) code |= 4;
        if (v->x > hx * v->z) code |= 8;
        if (v->y < -hy * v->z) code |= 16;
        if (v->y > hy * v->z) code |= 32;
        codes[i] = code;
    }
    if (codes[0] & codes[1] & codes[2]) return;

    bool two = (tri->flags & CL_TRI_DOUBLE) != 0;
    if (!two) {
        /* Reject triangles whose outward normal points away from the camera. */
        float ux = b->x-a->x, uy = b->y-a->y, uz = b->z-a->z;
        float vx = c->x-a->x, vy = c->y-a->y, vz = c->z-a->z;
        float nx = uy*vz-uz*vy, ny = uz*vx-ux*vz, nz = ux*vy-uy*vx;
        /* Camera coordinates are left-handed: +x right, +y up, +z forward.
         * The transformed normal therefore reverses the usual orientation test. */
        float facing = nx*a->x + ny*a->y + nz*a->z;
        if (facing < 0) return;
    }

    uint8_t mat = tri->material < CL_RENDER_MAT_COUNT ? tri->material : OG_MAT_STONE;
    const ClMaterial *material = &materials->items[mat];
    Shade sh;
    sh.color = material->color;
    if (mat == OG_MAT_FLOWER) {
        static const uint32_t flowers[4] = {0xf2cf62, 0xe98c78, 0xf0e6d2, 0xb99ad6};
        int index = ((int)tri->tint - 32) / 56;
        sh.color = flowers[OG_CLAMP(index, 0, 3)];
    }
    int tint = mat == OG_MAT_FLOWER ? 128 : tri->tint;
    sh.light = (int)tri->shade * tint / 128 * 256 / 220;
    sh.texture = r->textures ? material->texels : NULL;
    sh.water = (tri->flags & CL_TRI_WATER) != 0;
    sh.alpha = material->opacity;
    if (tri->flags & CL_TRI_EMISSIVE) {
        sh.light = 275;
        sh.texture = NULL;
    } else if ((tri->flags & CL_TRI_NIGHT) && r->night > .35f) {
        sh.light = 250;
        sh.texture = NULL;
    } else {
        if (tri->flags & CL_TRI_NIGHT) sh.color = 0x52788c;
        if (r->night > 0) {
            float n = OG_CLAMP(r->night, 0, 1);
            unsigned rr = (sh.color >> 16) & 255, gg = (sh.color >> 8) & 255, bb = sh.color & 255;
            rr = (unsigned)((float)rr * (1 - .68f * n));
            gg = (unsigned)((float)gg * (1 - .62f * n));
            bb = (unsigned)((float)bb * (1 - .43f * n));
            sh.color = (rr << 16) | (gg << 8) | bb;
        }
    }

    if (!(codes[0] | codes[1] | codes[2])) {
        raster(r, a, b, c, &sh, two);
        return;
    }

    ClipVertex buffers[2][12];
    buffers[0][0] = *a; buffers[0][1] = *b; buffers[0][2] = *c;
    int count = 3, current = 0;
    unsigned combined = codes[0] | codes[1] | codes[2];
    for (int plane = 0; plane < 6 && count >= 3; plane++) {
        if (!(combined & (1u << plane))) continue;
        ClipVertex *src = buffers[current], *dst = buffers[current ^ 1];
        int out = 0;
        ClipVertex prev = src[count - 1];
        float dp = plane_distance(r, &prev, plane);
        for (int i = 0; i < count; i++) {
            ClipVertex cur = src[i];
            float dc = plane_distance(r, &cur, plane);
            if ((dp >= 0) != (dc >= 0)) {
                float t = dp / (dp - dc);
                ClipVertex q = {
                    prev.x + (cur.x-prev.x)*t,
                    prev.y + (cur.y-prev.y)*t,
                    prev.z + (cur.z-prev.z)*t,
                    prev.u + (cur.u-prev.u)*t,
                    prev.v + (cur.v-prev.v)*t
                };
                if (out < 12) dst[out++] = q;
            }
            if (dc >= 0 && out < 12) dst[out++] = cur;
            prev = cur; dp = dc;
        }
        count = out;
        current ^= 1;
    }
    for (int i = 1; i + 1 < count; i++)
        raster(r, &buffers[current][0], &buffers[current][i], &buffers[current][i+1], &sh, two);
}

void cl_renderer_mesh(ClRenderer *r, const ClMesh *m, OgVec3 offset, float yaw,
                      const ClMaterials *materials, bool water) {
    if (r->gpu) {
        cl_gl_mesh(r, m, offset, yaw, materials, water, false);
        return;
    }
    if (!m->tri_count || !r->scene) return;
    bool rotated = yaw != 0;
    if (!rotated && !cl_renderer_visible(r, m, offset)) {
        if (!water) r->stats.chunks_culled++;
        return;
    }
    if (!water) r->stats.chunks_visible++;

    /* Scratch storage is bounded by the mesh format and reused across calls. */
    if (r->scratch_cap < m->vertex_count) {
        uint32_t cap = m->vertex_count;
        ClipVertex *p = (ClipVertex *)og_realloc(r->scratch, (size_t)cap * sizeof(ClipVertex));
        if (!p) return;
        r->scratch = p; r->scratch_cap = cap;
    }
    ClipVertex *scratch = (ClipVertex *)r->scratch;

    float ox = (float)(offset.x - r->origin.x);
    float oy = (float)(offset.y - r->origin.y);
    float oz = (float)(offset.z - r->origin.z);
    float sy = sinf(yaw), cy = cosf(yaw);

    /* Combine rotation and camera transform into one affine transform. */
    const float *axes[3] = {r->right, r->up, r->forward};
    float mat[3][3], trans[3];
    for (int k = 0; k < 3; k++) {
        const float *a = axes[k];
        /* Local +z maps to (sin(yaw), 0, cos(yaw)); local +x maps to
         * (cos(yaw), 0, -sin(yaw)). */
        mat[k][0] = (a[0] * cy - a[2] * sy) / CL_MESH_UNITS;
        mat[k][1] = a[1] / CL_MESH_UNITS;
        mat[k][2] = (a[0] * sy + a[2] * cy) / CL_MESH_UNITS;
        trans[k] = a[0]*ox + a[1]*oy + a[2]*oz;
    }
    for (uint32_t i = 0; i < m->vertex_count; i++) {
        const ClVertex *v = &m->vertices[i];
        float x = v->x, y = v->y, z = v->z;
        scratch[i].x = mat[0][0]*x + mat[0][1]*y + mat[0][2]*z + trans[0];
        scratch[i].y = mat[1][0]*x + mat[1][1]*y + mat[1][2]*z + trans[1];
        scratch[i].z = mat[2][0]*x + mat[2][1]*y + mat[2][2]*z + trans[2];
    }

    float center_x = ox + (m->min[0] + m->max[0]) * .5f;
    float center_z = oz + (m->min[2] + m->max[2]) * .5f;
    float detail_limit = r->low_spec ? 24.0f : 48.0f;
    bool skip_detail = center_x*center_x + center_z*center_z >
                       (detail_limit + 12) * (detail_limit + 12);

    for (uint32_t i = 0; i < m->tri_count; i++) {
        const ClTri *t = &m->tris[i];
        bool is_water = (t->flags & CL_TRI_WATER) != 0;
        if (is_water != water) continue;
        if (skip_detail && (t->flags & CL_TRI_DETAIL)) continue;
        const ClVertex *p0 = &m->vertices[t->v[0]];
        const ClVertex *p1 = &m->vertices[t->v[1]];
        const ClVertex *p2 = &m->vertices[t->v[2]];
        ClipVertex a = scratch[t->v[0]], b = scratch[t->v[1]], c = scratch[t->v[2]];

        float ux = (float)(p1->x-p0->x), uy = (float)(p1->y-p0->y), uz = (float)(p1->z-p0->z);
        float vx = (float)(p2->x-p0->x), vy = (float)(p2->y-p0->y), vz = (float)(p2->z-p0->z);
        float nx = fabsf(uy*vz-uz*vy), ny = fabsf(uz*vx-ux*vz), nz = fabsf(ux*vy-uy*vx);
        const ClVertex *pp[3] = {p0, p1, p2};
        ClipVertex *out[3] = {&a, &b, &c};
        for (int k = 0; k < 3; k++) {
            if (ny >= nx && ny >= nz) {
                out[k]->u = pp[k]->x / CL_MESH_UNITS;
                out[k]->v = pp[k]->z / CL_MESH_UNITS;
            } else if (nx >= nz) {
                out[k]->u = pp[k]->z / CL_MESH_UNITS;
                out[k]->v = pp[k]->y / CL_MESH_UNITS;
            } else {
                out[k]->u = pp[k]->x / CL_MESH_UNITS;
                out[k]->v = pp[k]->y / CL_MESH_UNITS;
            }
        }
        r->stats.triangles++;
        draw_triangle(r, &a, &b, &c, t, materials);
    }
}

void cl_renderer_chunk(ClRenderer *r, const ClMesh *m, int32_t cx, int32_t cz,
                       const ClMaterials *materials, bool water) {
    OgVec3 offset = {(double)cx * OG_CHUNK_SIZE, 0, (double)cz * OG_CHUNK_SIZE};
    if (r->gpu) cl_gl_mesh(r, m, offset, 0, materials, water, true);
    else cl_renderer_mesh(r, m, offset, 0, materials, water);
}

void cl_renderer_end(ClRenderer *r) {
    if (r->gpu) {
        cl_gl_end(r);
        return;
    }
    if (!r->pixels) return;
    if (r->width == r->scene_width && r->height == r->scene_height) {
        memcpy(r->pixels, r->scene, (size_t)r->width * (size_t)r->height * sizeof(uint32_t));
        return;
    }
    /* Bilinear filtering keeps the scaled 3D image smooth. */
    for (int y = 0; y < r->height; y++) {
        float fy = ((float)y + .5f) * (float)r->scene_height / (float)r->height - .5f;
        fy = OG_CLAMP(fy, 0, (float)(r->scene_height - 1));
        int sy = (int)fy, sy1 = OG_MIN(sy + 1, r->scene_height - 1);
        unsigned ty = (unsigned)((fy - (float)sy) * 256);
        const uint32_t *row0 = r->scene + (size_t)sy * (size_t)r->scene_width;
        const uint32_t *row1 = r->scene + (size_t)sy1 * (size_t)r->scene_width;
        uint32_t *dst = r->pixels + (size_t)y * (size_t)r->width;
        float step = (float)r->scene_width / (float)r->width;
        for (int x = 0; x < r->width; x++) {
            float fx = ((float)x + .5f) * step - .5f;
            fx = OG_CLAMP(fx, 0, (float)(r->scene_width - 1));
            int sx = (int)fx, sx1 = OG_MIN(sx + 1, r->scene_width - 1);
            unsigned tx = (unsigned)((fx - (float)sx) * 256);
            uint32_t a = mix_color(row0[sx], row0[sx1], tx);
            uint32_t b = mix_color(row1[sx], row1[sx1], tx);
            dst[x] = mix_color(a, b, ty);
        }
    }
}

bool cl_renderer_dynamic(ClRenderer *r, double frame_ms, int target_fps) {
    if (r->gpu) return cl_gl_dynamic(r, target_fps);
    if (r->dynamic_scale <= 0) r->dynamic_scale = 1;
    double target = 1000.0 / (double)OG_MAX(target_fps, 15);
    if (frame_ms > target * 1.12) r->dynamic_scale -= .08f;
    else if (frame_ms < target * .72) r->dynamic_scale += .025f;
    r->dynamic_scale = OG_CLAMP(r->dynamic_scale, .4f, 1.0f);
    return false;
}

bool cl_renderer_project(const ClRenderer *r, OgVec3 world, float *x, float *y) {
    float px = (float)(world.x-r->origin.x), py = (float)(world.y-r->origin.y);
    float pz = (float)(world.z-r->origin.z);
    float cx = px*r->right[0] + py*r->right[1] + pz*r->right[2];
    float cy = px*r->up[0] + py*r->up[1] + pz*r->up[2];
    float cz = px*r->forward[0] + py*r->forward[1] + pz*r->forward[2];
    if (cz < NEAR_PLANE || cz > r->distance) return false;
    float sx = (float)r->scene_width*.5f + cx/cz*r->focal;
    float sy = (float)r->scene_height*.5f - cy/cz*r->focal;
    *x = sx * (float)r->width / (float)r->scene_width;
    *y = sy * (float)r->height / (float)r->scene_height;
    return *x >= 0 && *y >= 0 && *x < (float)r->width && *y < (float)r->height;
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

bool cl_write_image(const char *path, const uint32_t *pixels, int width, int height) {
    if (!path || !pixels || width <= 0 || height <= 0) return false;
    const char *ext = strrchr(path, '.');
    if (!ext) return false;
    bool bmp = !strcmp(ext, ".bmp") || !strcmp(ext, ".BMP");
    bool ppm = !strcmp(ext, ".ppm") || !strcmp(ext, ".PPM");
    if (!bmp && !ppm) return false;
    OgWriter w;
    og_writer_init(&w, (size_t)width * (size_t)height * 4 + 128);
    if (bmp) {
        size_t stride = ((size_t)width * 3 + 3) & ~(size_t)3;
        uint8_t header[54] = {0};
        header[0] = 'B'; header[1] = 'M';
        put32(header + 2, (uint32_t)(54 + stride * (size_t)height));
        put32(header + 10, 54); put32(header + 14, 40);
        put32(header + 18, (uint32_t)width); put32(header + 22, (uint32_t)height);
        header[26] = 1; header[28] = 24;
        put32(header + 34, (uint32_t)(stride * (size_t)height));
        og_put(&w, header, sizeof(header));
        for (int y = height - 1; y >= 0; y--) {
            for (int x = 0; x < width; x++) {
                uint32_t c = pixels[(size_t)y * (size_t)width + (size_t)x];
                uint8_t bgr[3] = {(uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16)};
                og_put(&w, bgr, 3);
            }
            static const uint8_t pad[3] = {0};
            og_put(&w, pad, stride - (size_t)width * 3);
        }
    } else {
        char header[64];
        int n = snprintf(header, sizeof(header), "P6\n%d %d\n255\n", width, height);
        og_put(&w, header, (size_t)n);
        for (size_t i = 0; i < (size_t)width * (size_t)height; i++) {
            uint32_t c = pixels[i];
            uint8_t rgb[3] = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
            og_put(&w, rgb, 3);
        }
    }
    bool ok = w.ok && og_file_write_atomic(path, w.data, w.len, false);
    og_writer_free(&w);
    return ok;
}
