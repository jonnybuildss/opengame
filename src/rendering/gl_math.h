#ifndef OG_GL_MATH_H
#define OG_GL_MATH_H

#include "og/core.h"

/* Column-major 4x4 matrix math for OpenGL 3.3 Core. */
typedef struct { float m[16]; } OgMat4;
typedef struct { float x, y, z; } OgF3;

static inline OgF3 f3(float x, float y, float z) { return (OgF3){x, y, z}; }
static inline OgF3 f3_add(OgF3 a, OgF3 b) { return f3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline OgF3 f3_sub(OgF3 a, OgF3 b) { return f3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline OgF3 f3_mul(OgF3 a, float s) { return f3(a.x * s, a.y * s, a.z * s); }
static inline float f3_dot(OgF3 a, OgF3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline OgF3 f3_cross(OgF3 a, OgF3 b) {
    return f3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline float f3_len(OgF3 a) { return sqrtf(f3_dot(a, a)); }
static inline OgF3 f3_norm(OgF3 a) {
    float l = f3_len(a);
    return l > 1e-7f ? f3_mul(a, 1.0f / l) : f3(0, 1, 0);
}
static inline OgF3 f3_mix(OgF3 a, OgF3 b, float t) {
    return f3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
}

static inline OgMat4 m4_mul(OgMat4 a, OgMat4 b) {
    OgMat4 r = {{0}};
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            float sum = 0.0f;
            for (int k = 0; k < 4; k++)
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            r.m[col * 4 + row] = sum;
        }
    }
    return r;
}

static inline OgMat4 m4_perspective(float fov_deg, float aspect, float near_p, float far_p) {
    OgMat4 r = {{0}};
    float f = 1.0f / tanf(fov_deg * 0.00872664625997f); /* pi / 360 */
    r.m[0] = f / OG_MAX(aspect, 0.05f);
    r.m[5] = f;
    r.m[10] = -(far_p + near_p) / (far_p - near_p);
    r.m[11] = -1.0f;
    r.m[14] = -(2.0f * far_p * near_p) / (far_p - near_p);
    return r;
}

/* The view of a camera at this place. OpenGL looks along -z, so the third row points backward. */
static inline OgMat4 m4_view_basis(const float right[3], const float up[3], const float forward[3], OgF3 pos) {
    OgMat4 m = {{0}};
    for (int i = 0; i < 3; i++) {
        m.m[i * 4] = right[i];
        m.m[i * 4 + 1] = up[i];
        m.m[i * 4 + 2] = -forward[i];
    }
    for (int row = 0; row < 3; row++)
        m.m[12 + row] = -(m.m[row] * pos.x + m.m[4 + row] * pos.y + m.m[8 + row] * pos.z);
    m.m[15] = 1.0f;
    return m;
}

/* From the 2x2 determinants of the first two columns (s) and of the last two (c). */
static inline bool m4_invert(const OgMat4 *src, OgMat4 *dst) {
    const float *a = src->m, *b = a + 4, *c = a + 8, *d = a + 12;
    float s0 = a[0] * b[1] - b[0] * a[1], c0 = c[0] * d[1] - d[0] * c[1];
    float s1 = a[0] * b[2] - b[0] * a[2], c1 = c[0] * d[2] - d[0] * c[2];
    float s2 = a[0] * b[3] - b[0] * a[3], c2 = c[0] * d[3] - d[0] * c[3];
    float s3 = a[1] * b[2] - b[1] * a[2], c3 = c[1] * d[2] - d[1] * c[2];
    float s4 = a[1] * b[3] - b[1] * a[3], c4 = c[1] * d[3] - d[1] * c[3];
    float s5 = a[2] * b[3] - b[2] * a[3], c5 = c[2] * d[3] - d[2] * c[3];
    float det = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
    if (fabsf(det) < 1e-12f || !isfinite(det)) return false;
    float inverse[16] = {
        b[1] * c5 - b[2] * c4 + b[3] * c3, a[2] * c4 - a[1] * c5 - a[3] * c3,
        d[1] * s5 - d[2] * s4 + d[3] * s3, c[2] * s4 - c[1] * s5 - c[3] * s3,
        b[2] * c2 - b[0] * c5 - b[3] * c1, a[0] * c5 - a[2] * c2 + a[3] * c1,
        d[2] * s2 - d[0] * s5 - d[3] * s1, c[0] * s5 - c[2] * s2 + c[3] * s1,
        b[0] * c4 - b[1] * c2 + b[3] * c0, a[1] * c2 - a[0] * c4 - a[3] * c0,
        d[0] * s4 - d[1] * s2 + d[3] * s0, c[1] * s2 - c[0] * s4 - c[3] * s0,
        b[1] * c1 - b[0] * c3 - b[2] * c0, a[0] * c3 - a[1] * c1 + a[2] * c0,
        d[1] * s1 - d[0] * s3 - d[2] * s0, c[0] * s3 - c[1] * s1 + c[2] * s0
    };
    for (int i = 0; i < 16; i++) dst->m[i] = inverse[i] / det;
    return true;
}

static inline void m4_transform_point(const OgMat4 *m, const float in[3], float out[3]) {
    float w = m->m[3] * in[0] + m->m[7] * in[1] + m->m[11] * in[2] + m->m[15];
    float iw = fabsf(w) > 1e-8f ? 1.0f / w : 1.0f;
    for (int i = 0; i < 3; i++)
        out[i] = (m->m[i] * in[0] + m->m[4 + i] * in[1] + m->m[8 + i] * in[2] + m->m[12 + i]) * iw;
}

#endif
