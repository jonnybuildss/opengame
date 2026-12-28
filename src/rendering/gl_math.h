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

static inline OgMat4 m4_identity(void) {
    OgMat4 r = {{0}};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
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

static inline OgMat4 m4_ortho(float l, float r, float b, float t, float n, float f) {
    OgMat4 m = {{0}};
    m.m[0] = 2.0f / (r - l);
    m.m[5] = 2.0f / (t - b);
    m.m[10] = -2.0f / (f - n);
    m.m[12] = -(r + l) / (r - l);
    m.m[13] = -(t + b) / (t - b);
    m.m[14] = -(f + n) / (f - n);
    m.m[15] = 1.0f;
    return m;
}

/* OpenGL right-handed view matrix matching the existing camera basis:
 * +right = (-cos yaw, 0, sin yaw), +up = cross(forward, right)? Note existing
 * render.c defines right = (-cy, 0, sy), up = (-sy*sp, cp, -cy*sp), fwd = (sy*cp, sp, cy*cp).
 * Verify right x up = forward? Actually right x up = (cy*sp*cy - ...):
 * Let's compute: right=(-cy,0,sy), up=(-sy*sp,cp,-cy*sp).
 * right x up = (0*(-cy*sp)-sy*cp, sy*(-sy*sp)-(-cy)*(-cy*sp), (-cy)*cp-0)
 *            = (-sy*cp, -sp, -cy*cp) = -forward!
 * PERFECT! So (right, up, -forward) IS a right-handed OpenGL basis (determinant +1)! */
static inline OgMat4 m4_view_basis(const float right[3], const float up[3], const float fwd[3], OgF3 pos) {
    OgMat4 m = m4_identity();
    m.m[0] = right[0]; m.m[4] = right[1]; m.m[8] = right[2];
    m.m[1] = up[0];    m.m[5] = up[1];    m.m[9] = up[2];
    m.m[2] = -fwd[0];  m.m[6] = -fwd[1];  m.m[10] = -fwd[2];
    m.m[12] = -(right[0] * pos.x + right[1] * pos.y + right[2] * pos.z);
    m.m[13] = -(up[0] * pos.x + up[1] * pos.y + up[2] * pos.z);
    m.m[14] = -(-fwd[0] * pos.x - fwd[1] * pos.y - fwd[2] * pos.z);
    return m;
}

static inline OgMat4 m4_look_at(OgF3 eye, OgF3 target, OgF3 world_up) {
    OgF3 f = f3_norm(f3_sub(target, eye));
    OgF3 s = f3_norm(f3_cross(f, world_up));
    OgF3 u = f3_cross(s, f);
    float r[3] = {s.x, s.y, s.z}, up[3] = {u.x, u.y, u.z}, fw[3] = {f.x, f.y, f.z};
    return m4_view_basis(r, up, fw, eye);
}

/* Model matrix matching render.c yaw convention:
 * local +z -> (sin yaw, 0, cos yaw), local +x -> (cos yaw, 0, -sin yaw). */
static inline OgMat4 m4_model_yaw(float tx, float ty, float tz, float yaw) {
    float sy = sinf(yaw), cy = cosf(yaw);
    OgMat4 m = m4_identity();
    m.m[0] = cy;  m.m[2] = -sy;
    m.m[8] = sy;  m.m[10] = cy;
    m.m[12] = tx; m.m[13] = ty; m.m[14] = tz;
    return m;
}

static inline bool m4_invert(const OgMat4 *src, OgMat4 *dst) {
    const float *m = src->m;
    float inv[16];
    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (fabsf(det) < 1e-12f || !isfinite(det)) return false;
    det = 1.0f / det;
    for (int i = 0; i < 16; i++) dst->m[i] = inv[i] * det;
    return true;
}

static inline void m4_transform_point(const OgMat4 *m, const float in[3], float out[3]) {
    float w = m->m[3]*in[0] + m->m[7]*in[1] + m->m[11]*in[2] + m->m[15];
    float iw = fabsf(w) > 1e-8f ? 1.0f / w : 1.0f;
    out[0] = (m->m[0]*in[0] + m->m[4]*in[1] + m->m[8]*in[2] + m->m[12]) * iw;
    out[1] = (m->m[1]*in[0] + m->m[5]*in[1] + m->m[9]*in[2] + m->m[13]) * iw;
    out[2] = (m->m[2]*in[0] + m->m[6]*in[1] + m->m[10]*in[2] + m->m[14]) * iw;
}

#endif
