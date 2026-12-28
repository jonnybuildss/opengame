#include "models.h"

#define TAU 6.28318530718f
#define PI_M 3.14159265359f

typedef struct { float x, y, z; } MV;

static MV mv(float x, float y, float z) { return (MV){x, y, z}; }
static MV mv_add(MV a, MV b) { return mv(a.x + b.x, a.y + b.y, a.z + b.z); }
static MV mv_sub(MV a, MV b) { return mv(a.x - b.x, a.y - b.y, a.z - b.z); }
static MV mv_mul(MV a, float s) { return mv(a.x * s, a.y * s, a.z * s); }
static MV mv_cross(MV a, MV b) {
    return mv(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static MV mv_norm(MV a) {
    float l = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
    return l > 1e-7f ? mv(a.x / l, a.y / l, a.z / l) : mv(0, 1, 0);
}
static void mv_arr(MV v, float o[3]) { o[0] = v.x; o[1] = v.y; o[2] = v.z; }

static void mquad(ClMesh *m, MV a, MV b, MV c, MV d, MV n, uint8_t mat, uint8_t tint, uint8_t flags) {
    float p[4][3], nn[3];
    mv_arr(a, p[0]); mv_arr(b, p[1]); mv_arr(c, p[2]); mv_arr(d, p[3]);
    mv_arr(n, nn);
    cl_mesh_quad(m, p[0], p[1], p[2], p[3], nn, mat, tint, flags);
}

static void mbox(ClMesh *m, float x0, float y0, float z0, float x1, float y1, float z1,
                 uint8_t mat, uint8_t tint, uint8_t flags) {
    uint32_t s = m->tri_count;
    cl_mesh_box(m, x0, y0, z0, x1, y1, z1, mat, tint, 63);
    if (flags)
        for (uint32_t i = s; i < m->tri_count; i++) m->tris[i].flags |= flags;
}

static void mtube(ClMesh *m, MV a, MV c, float ra, float rc, int sides, uint8_t mat, uint8_t tint) {
    MV axis = mv_norm(mv_sub(c, a));
    MV ref = fabsf(axis.y) < 0.9f ? mv(0, 1, 0) : mv(1, 0, 0);
    MV u = mv_norm(mv_cross(axis, ref)), v = mv_cross(axis, u);
    for (int i = 0; i < sides; i++) {
        float t0 = TAU * (float)i / (float)sides;
        float t1 = TAU * (float)(i + 1) / (float)sides;
        MV n0 = mv_add(mv_mul(u, cosf(t0)), mv_mul(v, sinf(t0)));
        MV n1 = mv_add(mv_mul(u, cosf(t1)), mv_mul(v, sinf(t1)));
        mquad(m, mv_add(a, mv_mul(n0, ra)), mv_add(a, mv_mul(n1, ra)),
              mv_add(c, mv_mul(n1, rc)), mv_add(c, mv_mul(n0, rc)),
              mv_add(n0, n1), mat, tint, 0);
    }
}

static void mtube_cap(ClMesh *m, MV a, MV c, float ra, float rc, int sides, uint8_t mat, uint8_t tint) {
    MV axis = mv_norm(mv_sub(c, a));
    MV ref = fabsf(axis.y) < 0.9f ? mv(0, 1, 0) : mv(1, 0, 0);
    MV u = mv_norm(mv_cross(axis, ref)), v = mv_cross(axis, u);
    for (int i = 0; i < sides; i++) {
        float t0 = TAU * (float)i / (float)sides;
        float t1 = TAU * (float)(i + 1) / (float)sides;
        MV n0 = mv_add(mv_mul(u, cosf(t0)), mv_mul(v, sinf(t0)));
        MV n1 = mv_add(mv_mul(u, cosf(t1)), mv_mul(v, sinf(t1)));
        MV p0 = mv_add(a, mv_mul(n0, ra)), p1 = mv_add(a, mv_mul(n1, ra));
        MV q0 = mv_add(c, mv_mul(n0, rc)), q1 = mv_add(c, mv_mul(n1, rc));
        mquad(m, p0, p1, q1, q0, mv_add(n0, n1), mat, tint, 0);
        mquad(m, a, p1, p0, a, mv_mul(axis, -1.0f), mat, tint, 0);
        mquad(m, c, q0, q1, c, axis, mat, tint, 0);
    }
}

static void mellipsoid(ClMesh *m, MV center, MV r, int sides, int rings, uint8_t mat, uint8_t tint) {
    for (int j = 0; j < rings; j++) {
        float p0 = PI_M * (float)j / (float)rings;
        float p1 = PI_M * (float)(j + 1) / (float)rings;
        for (int i = 0; i < sides; i++) {
            float t0 = TAU * (float)i / (float)sides;
            float t1 = TAU * (float)(i + 1) / (float)sides;
            MV n[4] = {
                mv(sinf(p0) * cosf(t0), cosf(p0), sinf(p0) * sinf(t0)),
                mv(sinf(p0) * cosf(t1), cosf(p0), sinf(p0) * sinf(t1)),
                mv(sinf(p1) * cosf(t1), cosf(p1), sinf(p1) * sinf(t1)),
                mv(sinf(p1) * cosf(t0), cosf(p1), sinf(p1) * sinf(t0))
            };
            MV p[4];
            for (int k = 0; k < 4; k++)
                p[k] = mv(center.x + n[k].x * r.x, center.y + n[k].y * r.y, center.z + n[k].z * r.z);
            MV nn = mv_add(mv_add(n[0], n[1]), mv_add(n[2], n[3]));
            mquad(m, p[0], p[1], p[2], p[3], nn, mat, tint, 0);
        }
    }
}

/* ---------- Detailed Multi-Style Procedural Cars ---------- */
static void build_wheel(ClMesh *m, float side, float z, float radius, float width) {
    int segs = 14;
    float x_in = side * (0.98f - width);
    float x_out = side * 0.99f;
    MV a = mv(x_in, radius, z), c = mv(x_out, radius, z);
    /* Treaded tire cylinder */
    mtube(m, a, c, radius, radius, segs, CL_DARK, 108);
    /* Sidewall & recessed brake disc + silver multi-spoke rim */
    float x_cap = side * 0.995f;
    float x_rim = side * 1.015f;
    float x_hub = side * 1.026f;
    for (int i = 0; i < segs; i++) {
        float t0 = TAU * (float)i / (float)segs;
        float t1 = TAU * (float)(i + 1) / (float)segs;
        float c0 = cosf(t0), s0 = sinf(t0), c1 = cosf(t1), s1 = sinf(t1);
        float rim_r = radius * 0.62f;
        /* Tire sidewall ring */
        mquad(m,
              mv(x_cap, radius + radius * c0, z + radius * s0),
              mv(x_cap, radius + radius * c1, z + radius * s1),
              mv(x_cap, radius + rim_r * c1, z + rim_r * s1),
              mv(x_cap, radius + rim_r * c0, z + rim_r * s0),
              mv(side, 0, 0), CL_DARK, 120, 0);
        /* Inner dark wheel barrel (shows behind spokes) */
        mquad(m,
              mv(x_cap - side * 0.04f, radius, z),
              mv(x_cap - side * 0.04f, radius + rim_r * c0, z + rim_r * s0),
              mv(x_cap - side * 0.04f, radius + rim_r * c1, z + rim_r * s1),
              mv(x_cap - side * 0.04f, radius, z),
              mv(side, 0, 0), CL_DARK, 85, 0);
        /* Rim outer lip */
        mquad(m,
              mv(x_rim, radius + rim_r * c0, z + rim_r * s0),
              mv(x_rim, radius + rim_r * c1, z + rim_r * s1),
              mv(x_rim, radius + rim_r * 0.84f * c1, z + rim_r * 0.84f * s1),
              mv(x_rim, radius + rim_r * 0.84f * c0, z + rim_r * 0.84f * s0),
              mv(side, 0, 0), CL_SILVER, 138, 0);
    }
    /* 5 crisp alloy spokes */
    for (int sp = 0; sp < 5; sp++) {
        float ang = TAU * (float)sp / 5.0f;
        float ca = cosf(ang), sa = sinf(ang);
        MV p0 = mv(x_hub, radius + ca * 0.055f, z + sa * 0.055f);
        MV p1 = mv(x_rim, radius + ca * (radius * 0.56f), z + sa * (radius * 0.56f));
        mtube(m, p0, p1, 0.028f, 0.022f, 4, CL_SILVER, 145);
    }
    /* Center lug hub */
    mtube_cap(m, mv(x_cap, radius, z), mv(x_hub + side * 0.01f, radius, z), 0.075f, 0.068f, 8, CL_SILVER, 130);
}

void cl_model_build_car(ClMesh *m, unsigned color) {
    cl_mesh_free(m);
    static const uint8_t colors[8] = {CL_RED, CL_BLUE, CL_SILVER, CL_WHITE, CL_TEAL, CL_DARK, CL_ORANGE, CL_GREEN};
    uint8_t paint = colors[color % 8];
    /* Body styles: 0 sedan, 1 sport coupe, 2 SUV/crossover, 3 luxury GT */
    int style = (color == 1 || color == 6) ? 1 : (color == 4 || color == 7) ? 2 : (color == 2 || color == 5) ? 3 : 0;

    float roof_y = (style == 2) ? 1.66f : (style == 1 ? 1.41f : 1.49f);
    float hood_y = (style == 2) ? 1.06f : (style == 1 ? 0.87f : 0.94f);
    float trunk_y = (style == 2) ? 1.12f : (style == 1 ? 0.92f : 0.98f);
    float wheel_r = (style == 2) ? 0.39f : 0.35f;
    float roof_back = (style == 2) ? -1.85f : (style == 1 ? -1.05f : -0.92f);
    float rear_win_bot = (style == 2) ? -2.06f : -1.58f;
    float len_f = (style == 1) ? 2.28f : 2.22f;
    float len_b = (style == 2) ? -2.18f : -2.24f;
    float zs[7] = {len_b, -1.96f, -1.35f, 0.0f, 1.18f, 1.94f, len_f};
    float ws[7] = {0.74f, 0.90f, 0.95f, 0.94f, 0.94f, 0.88f, 0.72f};
    float bot[7] = {0.34f, 0.28f, 0.26f, 0.26f, 0.26f, 0.28f, 0.30f};
    float top[7] = {trunk_y * 0.85f, trunk_y, trunk_y + 0.04f, 1.01f, hood_y + 0.05f, hood_y, hood_y * 0.78f};

    /* Sculpted lower body hull with chamfered beltline & hood creases */
    for (int i = 0; i < 6; i++) {
        float z0 = zs[i], z1 = zs[i + 1];
        float m0 = ws[i] * 1.03f, m1 = ws[i + 1] * 1.03f;
        float mid0 = (bot[i] + top[i]) * 0.56f;
        float mid1 = (bot[i + 1] + top[i + 1]) * 0.56f;
        for (int s = -1; s <= 1; s += 2) {
            float sd = (float)s;
            /* Lower door / rocker panel */
            mquad(m, mv(sd * ws[i], bot[i], z0), mv(sd * m0, mid0, z0),
                  mv(sd * m1, mid1, z1), mv(sd * ws[i + 1], bot[i + 1], z1),
                  mv(sd, -0.1f, 0), paint, 118, 0);
            /* Upper flared shoulder panel */
            mquad(m, mv(sd * m0, mid0, z0), mv(sd * (ws[i] * 0.94f), top[i], z0),
                  mv(sd * (ws[i + 1] * 0.94f), top[i + 1], z1), mv(sd * m1, mid1, z1),
                  mv(sd, 0.25f, 0), paint, 134, 0);
        }
        /* Top deck (trunk / belt / hood) */
        mquad(m, mv(-ws[i] * 0.94f, top[i], z0), mv(ws[i] * 0.94f, top[i], z0),
              mv(ws[i + 1] * 0.94f, top[i + 1], z1), mv(-ws[i + 1] * 0.94f, top[i + 1], z1),
              mv(0, 1, 0), paint, 136, 0);
        /* Underbody floor pan */
        mquad(m, mv(-ws[i], bot[i], z0), mv(-ws[i + 1], bot[i + 1], z1),
              mv(ws[i + 1], bot[i + 1], z1), mv(ws[i], bot[i], z0),
              mv(0, -1, 0), CL_DARK, 90, 0);
    }
    /* Front & rear sculpted fascias */
    mquad(m, mv(-0.72f, bot[6], len_f), mv(0.72f, bot[6], len_f),
          mv(0.68f, top[6], len_f), mv(-0.68f, top[6], len_f), mv(0, 0, 1), paint, 128, 0);
    mquad(m, mv(-0.74f, bot[0], len_b), mv(0.74f, bot[0], len_b),
          mv(0.70f, top[0], len_b), mv(-0.70f, top[0], len_b), mv(0, 0, -1), paint, 122, 0);

    /* Subtle hood power dome crease on coupe & luxury GT */
    if (style == 1 || style == 3) {
        mbox(m, -0.42f, hood_y - 0.02f, 1.12f, 0.42f, hood_y + 0.045f, 1.92f, paint, 140, 0);
    }

    /* Dark rocker side skirts */
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s * 0.93f;
        mbox(m, x - 0.04f, 0.24f, -0.95f, x + 0.04f, 0.34f, 0.95f, CL_DARK, 110, 0);
        /* Chrome door handles */
        mbox(m, (float)s * 0.94f, 0.86f, -0.18f, (float)s * 0.99f, 0.90f, 0.02f, CL_SILVER, 140, 0);
        if (style != 1)
            mbox(m, (float)s * 0.94f, 0.86f, -0.92f, (float)s * 0.99f, 0.90f, -0.74f, CL_SILVER, 140, 0);
    }

    /* Greenhouse: sloped windshield, contoured roof, A/B/C pillars & side glass */
    MV wa = mv(-0.80f, top[4], 1.08f), wc = mv(0.80f, top[4], 1.08f);
    MV wd = mv(0.67f, roof_y, 0.40f), we = mv(-0.67f, roof_y, 0.40f);
    MV wf = mv(-0.67f, roof_y, roof_back), wg = mv(0.67f, roof_y, roof_back);
    MV wh = mv(0.81f, top[1], rear_win_bot), wk = mv(-0.81f, top[1], rear_win_bot);

    mquad(m, wa, wc, wd, we, mv(0, 1, 1), CL_GLASS_DARK, 128, 0);
    mquad(m, we, wd, wg, wf, mv(0, 1, 0), paint, 138, 0);
    mquad(m, wf, wg, wh, wk, mv(0, 1, -1), CL_GLASS_DARK, 128, 0);
    mquad(m, wc, wh, wg, wd, mv(1, 0.25f, 0), CL_GLASS_BLUE, 108, 0);
    mquad(m, wa, wk, wf, we, mv(-1, 0.25f, 0), CL_GLASS_BLUE, 108, 0);

    for (int s = -1; s <= 1; s += 2) {
        float sd = (float)s;
        /* A, B, and C pillars */
        mtube(m, mv(sd * 0.81f, top[4], 1.07f), mv(sd * 0.67f, roof_y, 0.40f), 0.042f, 0.036f, 4, paint, 128);
        mtube(m, mv(sd * 0.82f, 0.99f, -0.22f), mv(sd * 0.675f, roof_y, -0.22f), 0.040f, 0.034f, 4, CL_DARK, 120);
        mtube(m, mv(sd * 0.81f, top[1], rear_win_bot), mv(sd * 0.67f, roof_y, roof_back), 0.055f, 0.048f, 4, paint, 128);
        /* Side wing mirrors on thin stalk */
        mtube(m, mv(sd * 0.89f, 0.98f, 0.72f), mv(sd * 1.04f, 1.03f, 0.68f), 0.025f, 0.022f, 4, CL_DARK, 120);
        mbox(m, sd > 0 ? 0.96f : -1.14f, 1.00f, 0.60f, sd > 0 ? 1.14f : -0.96f, 1.11f, 0.78f, paint, 132, 0);
        /* SUV roof rails */
        if (style == 2) {
            mbox(m, sd * 0.56f - 0.025f, roof_y, -1.65f, sd * 0.56f + 0.025f, roof_y + 0.07f, 0.28f, CL_SILVER, 135, 0);
        }
    }

    /* Sport rear lip spoiler on coupes */
    if (style == 1) {
        mbox(m, -0.78f, trunk_y + 0.06f, len_b + 0.06f, 0.78f, trunk_y + 0.11f, len_b + 0.28f, paint, 138, 0);
        for (int s = -1; s <= 1; s += 2)
            mbox(m, (float)s * 0.52f - 0.04f, trunk_y - 0.05f, len_b + 0.14f,
                 (float)s * 0.52f + 0.04f, trunk_y + 0.08f, len_b + 0.22f, CL_DARK, 120, 0);
    }

    /* Four detailed multi-spoke wheels */
    for (int s = -1; s <= 1; s += 2) {
        build_wheel(m, (float)s, 1.38f, wheel_r, 0.25f);
        build_wheel(m, (float)s, -1.38f, wheel_r, 0.25f);
    }

    /* Front grille slats, lower splitter, emissive headlights & DRL strips */
    mbox(m, -0.74f, 0.24f, len_f - 0.12f, 0.74f, 0.34f, len_f + 0.06f, CL_DARK, 110, 0);
    mbox(m, -0.38f, 0.43f, len_f - 0.02f, 0.38f, 0.62f, len_f + 0.025f, CL_DARK, 95, 0);
    for (int slat = 0; slat < 3; slat++) {
        float sy = 0.47f + (float)slat * 0.05f;
        mbox(m, -0.36f, sy, len_f + 0.015f, 0.36f, sy + 0.018f, len_f + 0.036f, CL_SILVER, 145, 0);
    }
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s * 0.56f;
        /* Dark headlight bezel + bright emissive lens */
        mbox(m, x - 0.20f, 0.58f, len_f - 0.02f, x + 0.20f, 0.74f, len_f + 0.02f, CL_DARK, 115, 0);
        mbox(m, x - 0.17f, 0.61f, len_f + 0.005f, x + 0.17f, 0.72f, len_f + 0.042f, CL_LAMP, 128, CL_TRI_EMISSIVE);
        /* Rear wrap-around emissive red taillight bar + bumper reflector */
        mbox(m, x - 0.24f, 0.61f, len_b - 0.038f, x + 0.24f, 0.76f, len_b + 0.01f, CL_SIGNAL_RED, 128, CL_TRI_EMISSIVE);
        /* Dual chrome exhaust pipes */
        mtube(m, mv((float)s * 0.46f, 0.30f, len_b + 0.04f), mv((float)s * 0.46f, 0.30f, len_b - 0.07f),
              0.042f, 0.042f, 8, CL_SILVER, 140);
    }
    /* Rear diffuser & crisp license plates */
    mbox(m, -0.72f, 0.24f, len_b - 0.04f, 0.72f, 0.36f, len_b + 0.10f, CL_DARK, 100, 0);
    mbox(m, -0.24f, 0.44f, len_b - 0.025f, 0.24f, 0.56f, len_b + 0.005f, CL_WHITE, 138, 0);
    mbox(m, -0.22f, 0.36f, len_f + 0.01f, 0.22f, 0.43f, len_f + 0.035f, CL_WHITE, 138, 0);

    cl_mesh_shrink(m);
}

/* ---------- Detailed Articulated People with Varied Outfits & Hair ---------- */
void cl_model_build_character(ClMesh *m, uint32_t variant, float animation) {
    cl_mesh_free(m);
    static const uint8_t shirts[8] = {CL_TEAL, CL_RED, CL_BLUE, CL_ORANGE, CL_CREAM, CL_PURPLE, CL_GREEN, CL_WHITE};
    static const uint8_t accents[8] = {CL_DARK, CL_CREAM, CL_WHITE, CL_DARK, CL_BROWN, CL_WHITE, CL_DARK, CL_BLUE};
    static const uint8_t skins[5] = {CL_SKIN_LIGHT, CL_SKIN_MEDIUM, CL_SKIN_DARK, CL_SKIN_LIGHT, CL_SKIN_MEDIUM};
    static const uint8_t hairs[6] = {CL_HAIR, CL_BROWN, CL_DARK, CL_TERRACOTTA, CL_HAIR, CL_CREAM};
    uint8_t shirt = shirts[variant % 8];
    uint8_t trim = accents[(variant + 2) % 8];
    uint8_t skin = skins[(variant * 3) % 5];
    uint8_t hair = hairs[(variant * 5) % 6];
    uint8_t pants = (variant % 3 == 0) ? CL_DARK : (variant % 3 == 1 ? CL_DENIM : CL_BROWN);
    uint8_t shoe = (variant % 2 == 0) ? CL_DARK : CL_WHITE;
    int hair_style = (int)(variant % 6);
    bool jacket = (variant % 3 == 0);
    bool backpack = (variant % 4 == 1);
    bool long_sleeve = (variant % 2 == 0);

    bool moving = fabsf(animation) > 0.001f;
    float s1 = moving ? sinf(animation) : 0.0f;
    float c1 = moving ? cosf(animation) : 0.0f;
    /* Vertical bounce (2x per stride) + gentle torso twist & hip tilt */
    float bob = moving ? fabsf(s1) * 0.042f : 0.0f;
    float sway_x = moving ? c1 * 0.014f : 0.0f;

    /* Articulated legs with knee bend on swing phase */
    for (int side_i = -1; side_i <= 1; side_i += 2) {
        float sd = (float)side_i;
        float phase = (side_i < 0) ? s1 : -s1;
        float cos_p = (side_i < 0) ? c1 : -c1;
        float hip_z = phase * 0.16f;
        float lift = moving ? OG_MAX(0.0f, cos_p) * 0.09f : 0.0f;
        float knee_z = phase * 0.24f + lift * 0.55f;
        float ankle_z = phase * 0.34f - lift * 0.35f;

        MV hip = mv(sd * 0.105f + sway_x, 0.90f + bob, 0.0f);
        MV knee = mv(sd * 0.108f + sway_x * 0.5f, 0.49f + bob * 0.5f + lift * 0.55f, knee_z);
        MV ankle = mv(sd * 0.110f, 0.10f + lift, ankle_z);

        mtube_cap(m, hip, knee, 0.098f, 0.074f, 8, pants, 128);
        mtube_cap(m, knee, ankle, 0.074f, 0.056f, 8, pants, 122);
        /* Sneaker with crisp white sole & toe cap */
        mellipsoid(m, mv(ankle.x, ankle.y - 0.04f, ankle.z + 0.045f), mv(0.074f, 0.055f, 0.135f), 8, 4, shoe, 128);
        mellipsoid(m, mv(ankle.x, ankle.y - 0.072f, ankle.z + 0.048f), mv(0.078f, 0.022f, 0.142f), 8, 2, CL_WHITE, 138);
        (void)hip_z;
    }

    /* Pelvis + belt + metallic buckle */
    mellipsoid(m, mv(sway_x, 0.94f + bob, 0.0f), mv(0.195f, 0.125f, 0.122f), 10, 4, pants, 126);
    mtube_cap(m, mv(sway_x, 0.985f + bob, 0.0f), mv(sway_x, 1.03f + bob, 0.0f), 0.188f, 0.186f, 10, CL_DARK, 118);
    mbox(m, sway_x - 0.03f, 0.98f + bob, 0.118f, sway_x + 0.03f, 1.035f + bob, 0.142f, CL_SILVER, 145, 0);

    /* Tapered torso with optional open jacket lapels & shirt center */
    mellipsoid(m, mv(sway_x, 1.21f + bob, 0.0f), mv(0.205f, 0.245f, 0.138f), 10, 5, jacket ? trim : shirt, 128);
    mellipsoid(m, mv(sway_x, 1.38f + bob, 0.0f), mv(0.245f, 0.105f, 0.135f), 10, 4, jacket ? trim : shirt, 132);
    if (jacket) {
        mbox(m, sway_x - 0.065f, 1.04f + bob, 0.085f, sway_x + 0.065f, 1.44f + bob, 0.145f, shirt, 134, 0);
    }
    /* Collar ring */
    mtube_cap(m, mv(sway_x, 1.425f + bob, 0.0f), mv(sway_x, 1.465f + bob, 0.0f), 0.102f, 0.088f, 10, trim, 128);

    /* Optional backpack on select pedestrians */
    if (backpack) {
        mbox(m, sway_x - 0.145f, 1.06f + bob, -0.22f, sway_x + 0.145f, 1.40f + bob, -0.09f, trim, 122, 0);
        mbox(m, sway_x - 0.11f, 1.09f + bob, -0.255f, sway_x + 0.11f, 1.24f + bob, -0.21f, CL_DARK, 118, 0);
    }

    /* Articulated arms with natural elbow bend & sculpted hands */
    for (int side_i = -1; side_i <= 1; side_i += 2) {
        float sd = (float)side_i;
        float swing = moving ? (-sd * s1 * 0.28f) : 0.0f;
        MV shoulder = mv(sd * 0.238f + sway_x, 1.385f + bob, 0.0f);
        MV elbow = mv(sd * 0.278f + sway_x, 1.125f + bob, swing * 0.45f - 0.02f);
        MV hand = mv(sd * 0.270f + sway_x, 0.895f + bob, swing * 0.95f + 0.08f);
        uint8_t upper_m = jacket ? trim : shirt;
        uint8_t fore_m = long_sleeve ? upper_m : skin;
        mtube_cap(m, shoulder, elbow, 0.078f, 0.062f, 8, upper_m, 128);
        mtube_cap(m, elbow, hand, 0.058f, 0.044f, 8, fore_m, 126);
        mellipsoid(m, hand, mv(0.042f, 0.062f, 0.040f), 7, 3, skin, 128);
    }

    /* Neck & sculpted head */
    mtube_cap(m, mv(sway_x, 1.44f + bob, 0.0f), mv(sway_x, 1.545f + bob, 0.0f), 0.064f, 0.058f, 8, skin, 125);
    MV head = mv(sway_x, 1.645f + bob, 0.01f);
    mellipsoid(m, head, mv(0.104f, 0.132f, 0.114f), 12, 7, skin, 128);
    /* Ears, nose, brows & expressive eyes */
    for (int s = -1; s <= 1; s += 2) {
        mellipsoid(m, mv(head.x + (float)s * 0.104f, head.y - 0.005f, head.z - 0.005f),
                   mv(0.016f, 0.028f, 0.020f), 5, 3, skin, 120);
        mellipsoid(m, mv(head.x + (float)s * 0.042f, head.y + 0.022f, head.z + 0.101f),
                   mv(0.015f, 0.013f, 0.012f), 5, 2, CL_DARK, 100);
        mbox(m, head.x + (float)s * 0.042f - 0.020f, head.y + 0.042f, head.z + 0.098f,
             head.x + (float)s * 0.042f + 0.020f, head.y + 0.052f, head.z + 0.112f, hair, 115, 0);
    }
    mellipsoid(m, mv(head.x, head.y - 0.008f, head.z + 0.116f), mv(0.020f, 0.030f, 0.028f), 6, 3, skin, 124);

    /* Varied hairstyles / headwear */
    uint8_t htint = (uint8_t)(112 + (variant % 4) * 10);
    if (hair_style == 0) {
        /* Short clean crop */
        mellipsoid(m, mv(head.x, head.y + 0.072f, head.z - 0.018f), mv(0.112f, 0.078f, 0.120f), 10, 4, hair, htint);
        mellipsoid(m, mv(head.x, head.y + 0.01f, head.z - 0.075f), mv(0.102f, 0.095f, 0.056f), 8, 4, hair, htint);
    } else if (hair_style == 1) {
        /* Wavy bob */
        mellipsoid(m, mv(head.x, head.y + 0.068f, head.z - 0.022f), mv(0.122f, 0.088f, 0.130f), 10, 4, hair, htint);
        mellipsoid(m, mv(head.x, head.y - 0.035f, head.z - 0.072f), mv(0.124f, 0.135f, 0.074f), 9, 4, hair, htint);
    } else if (hair_style == 2) {
        /* Baseball cap */
        mellipsoid(m, mv(head.x, head.y + 0.076f, head.z - 0.008f), mv(0.115f, 0.076f, 0.124f), 10, 4, trim, 132);
        mbox(m, head.x - 0.095f, head.y + 0.048f, head.z + 0.06f,
             head.x + 0.095f, head.y + 0.062f, head.z + 0.195f, trim, 122, 0);
    } else if (hair_style == 3) {
        /* Ponytail */
        mellipsoid(m, mv(head.x, head.y + 0.075f, head.z - 0.016f), mv(0.112f, 0.078f, 0.120f), 10, 4, hair, htint);
        mtube_cap(m, mv(head.x, head.y + 0.02f, head.z - 0.12f),
                  mv(head.x, head.y - 0.14f, head.z - 0.165f + fabsf(s1) * 0.04f),
                  0.045f, 0.026f, 7, hair, htint);
    } else if (hair_style == 4) {
        /* Knit beanie */
        mellipsoid(m, mv(head.x, head.y + 0.088f, head.z - 0.016f), mv(0.116f, 0.096f, 0.126f), 10, 5, shirt, 118);
        mtube_cap(m, mv(head.x, head.y + 0.04f, head.z - 0.01f), mv(head.x, head.y + 0.085f, head.z - 0.01f),
                  0.119f, 0.119f, 10, trim, 126);
    } else {
        /* Fuller curly crown */
        mellipsoid(m, mv(head.x, head.y + 0.082f, head.z - 0.022f), mv(0.132f, 0.105f, 0.138f), 10, 5, hair, htint);
    }

    cl_mesh_shrink(m);
}

/* ---------- Multi-Species Detailed Organic Trees ---------- */
void cl_model_build_tree(ClMesh *m, const ClAssets *assets, float x, float y, float z, uint8_t variant) {
    (void)assets;
    int species = variant % 4;
    float scale = 0.90f + (float)(variant % 7) * 0.055f;
    float rot = (float)(variant % 12) * (TAU / 12.0f);
    float cr = cosf(rot), sr = sinf(rot);

    MV base = mv(x, y, z);
    uint8_t bark = (species == 2) ? CL_CREAM : CL_BROWN;
    uint8_t btint = (species == 2) ? 136 : (uint8_t)(116 + (variant % 24));

    /* Helper lambda-style offset macro using rotation */
    #define TP(lx, ly, lz) mv(x + cr * (lx) * scale + sr * (lz) * scale, y + (ly) * scale, z - sr * (lx) * scale + cr * (lz) * scale)

    if (species == 1) {
        /* Conifer / Spruce: straight trunk + drooping layered needle whorls */
        mtube(m, base, TP(0, 6.2f, 0), 0.25f * scale, 0.06f * scale, 7, bark, btint);
        int tiers = 5;
        for (int t = 0; t < tiers; t++) {
            float fy = 1.65f + (float)t * 1.05f;
            float rad = (2.15f - (float)t * 0.36f) * scale;
            float h = (1.65f - (float)t * 0.10f) * scale;
            uint8_t lt = (uint8_t)(98 + t * 9 + (variant % 12));
            MV tip = TP(0, fy + h / scale, 0);
            int segs = 9;
            for (int i = 0; i < segs; i++) {
                float a0 = TAU * (float)i / (float)segs + (float)t * 0.35f;
                float a1 = TAU * (float)(i + 1) / (float)segs + (float)t * 0.35f;
                float droop = (i % 2 == 0) ? -0.18f * scale : 0.06f * scale;
                MV p0 = mv(x + cosf(a0) * rad, y + fy * scale + droop, z + sinf(a0) * rad);
                MV p1 = mv(x + cosf(a1) * rad, y + fy * scale - droop, z + sinf(a1) * rad);
                MV n = mv_add(mv(cosf((a0 + a1) * 0.5f), 0.65f, sinf((a0 + a1) * 0.5f)), mv(0, 0, 0));
                float q[3][3];
                mv_arr(p0, q[0]); mv_arr(p1, q[1]); mv_arr(tip, q[2]);
                (void)n;
                cl_mesh_triangle(m, q[0], q[2], q[1], OG_MAT_LEAVES, lt, 0);
                /* Underside closure so looking up feels lush & solid */
                float c0[3] = {x, y + (fy + 0.25f) * scale, z};
                cl_mesh_triangle(m, q[0], q[1], c0, OG_MAT_LEAVES, (uint8_t)(lt - 18), 0);
            }
        }
    } else if (species == 2) {
        /* Ornamental Birch / Maple: graceful curved pale trunk + airy dual crown */
        MV p1 = TP(0.18f, 1.9f, 0.08f);
        MV p2 = TP(0.08f, 3.6f, -0.10f);
        mtube(m, base, p1, 0.19f * scale, 0.14f * scale, 7, bark, btint);
        mtube(m, p1, p2, 0.14f * scale, 0.09f * scale, 6, bark, btint);
        mtube(m, p1, TP(-0.85f, 3.7f, 0.42f), 0.09f * scale, 0.05f * scale, 5, bark, btint);
        mtube(m, p2, TP(0.95f, 4.4f, -0.35f), 0.08f * scale, 0.04f * scale, 5, bark, btint);
        uint8_t base_t = (variant % 3 == 0) ? 142 : 128;
        mellipsoid(m, TP(0.0f, 4.5f, 0.0f), mv(1.55f * scale, 1.15f * scale, 1.48f * scale), 8, 4, OG_MAT_LEAVES, base_t);
        mellipsoid(m, TP(-0.95f, 3.9f, 0.50f), mv(1.05f * scale, 0.85f * scale, 1.00f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)(base_t - 10));
        mellipsoid(m, TP(0.95f, 4.25f, -0.45f), mv(1.00f * scale, 0.88f * scale, 0.96f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)(base_t + 10));
        mellipsoid(m, TP(0.18f, 5.15f, 0.15f), mv(0.92f * scale, 0.72f * scale, 0.88f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)(base_t + 16));
    } else if (species == 3) {
        /* Tall Park Elm / Layered Urban Shade Tree */
        MV p1 = TP(-0.08f, 2.2f, 0.05f);
        MV p2 = TP(0.04f, 4.0f, -0.05f);
        mtube(m, base, p1, 0.24f * scale, 0.17f * scale, 7, bark, btint);
        mtube(m, p1, p2, 0.17f * scale, 0.11f * scale, 6, bark, btint);
        mtube(m, p1, TP(0.95f, 3.9f, 0.35f), 0.10f * scale, 0.05f * scale, 5, bark, btint);
        mtube(m, p1, TP(-0.88f, 4.1f, -0.32f), 0.10f * scale, 0.05f * scale, 5, bark, btint);
        int d = (int)(variant % 19) - 9;
        mellipsoid(m, TP(0.0f, 4.85f, 0.0f), mv(1.85f * scale, 1.35f * scale, 1.75f * scale), 8, 4, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(130 + d, 95, 165));
        mellipsoid(m, TP(1.05f, 4.15f, 0.42f), mv(1.15f * scale, 0.90f * scale, 1.10f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(118 + d, 95, 165));
        mellipsoid(m, TP(-1.02f, 4.30f, -0.38f), mv(1.12f * scale, 0.92f * scale, 1.05f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(140 + d, 95, 165));
        mellipsoid(m, TP(0.1f, 5.75f, 0.05f), mv(1.18f * scale, 0.85f * scale, 1.12f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(146 + d, 95, 165));
    } else {
        /* Broadleaf Oak: flared root buttresses + spreading branches + full lush crown */
        for (int r = 0; r < 3; r++) {
            float ra = TAU * (float)r / 3.0f + rot;
            mtube(m, mv(x + cosf(ra) * 0.42f * scale, y, z + sinf(ra) * 0.42f * scale),
                  mv(x, y + 0.85f * scale, z), 0.12f * scale, 0.22f * scale, 5, bark, btint);
        }
        MV mid = TP(0.06f, 2.05f, -0.04f);
        MV top = TP(-0.08f, 3.65f, 0.06f);
        mtube(m, base, mid, 0.28f * scale, 0.20f * scale, 8, bark, btint);
        mtube(m, mid, top, 0.20f * scale, 0.12f * scale, 7, bark, btint);
        mtube(m, mid, TP(1.05f, 3.55f, 0.30f), 0.12f * scale, 0.06f * scale, 5, bark, btint);
        mtube(m, mid, TP(-0.98f, 3.65f, -0.45f), 0.11f * scale, 0.055f * scale, 5, bark, btint);
        int d = (int)(variant % 21) - 10;
        mellipsoid(m, TP(0.0f, 4.15f, 0.0f), mv(1.95f * scale, 1.45f * scale, 1.85f * scale), 8, 4, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(128 + d, 95, 165));
        mellipsoid(m, TP(-1.15f, 3.65f, -0.48f), mv(1.25f * scale, 1.00f * scale, 1.20f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(114 + d, 95, 165));
        mellipsoid(m, TP(1.18f, 3.60f, 0.42f), mv(1.22f * scale, 1.02f * scale, 1.15f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(138 + d, 95, 165));
        mellipsoid(m, TP(0.25f, 3.55f, -1.05f), mv(1.08f * scale, 0.90f * scale, 1.02f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(122 + d, 95, 165));
        mellipsoid(m, TP(-0.15f, 5.05f, 0.12f), mv(1.25f * scale, 0.92f * scale, 1.18f * scale), 7, 3, OG_MAT_LEAVES, (uint8_t)OG_CLAMP(144 + d, 95, 165));
    }

    #undef TP
}
