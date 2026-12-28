#include "gl_internal.h"

/* Deterministic seamless periodic noise helpers for procedural PBR textures. */
static float hash2p(int ix, int iy, int period, uint32_t seed) {
    ix = ((ix % period) + period) % period;
    iy = ((iy % period) + period) % period;
    uint64_t h = og_mix64((uint64_t)(uint32_t)ix * 0x9e3779b185ebca87ULL ^
                          (uint64_t)(uint32_t)iy * 0xc2b2ae3d27d4eb4fULL ^
                          (uint64_t)seed * 0x165667b19e3779f9ULL);
    return (float)(h & 0xffffffu) / 16777216.0f;
}

static float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

static float pnoise(float u, float v, int period, uint32_t seed) {
    float x = u * (float)period;
    float y = v * (float)period;
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = fade(x - (float)ix), fy = fade(y - (float)iy);
    float a = hash2p(ix, iy, period, seed);
    float b = hash2p(ix + 1, iy, period, seed);
    float c = hash2p(ix, iy + 1, period, seed);
    float d = hash2p(ix + 1, iy + 1, period, seed);
    float ab = a + (b - a) * fx;
    float cd = c + (d - c) * fx;
    return ab + (cd - ab) * fy;
}

static float pfbm(float u, float v, int base_period, int octaves, uint32_t seed) {
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    int p = base_period;
    for (int i = 0; i < octaves; i++) {
        sum += pnoise(u, v, p, seed + (uint32_t)(i * 101)) * amp;
        norm += amp;
        amp *= 0.5f;
        p *= 2;
    }
    return norm > 0.0f ? sum / norm : 0.5f;
}

static float pvoronoi(float u, float v, int cells, uint32_t seed) {
    float x = u * (float)cells, y = v * (float)cells;
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    float best = 9.0f;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            float rx = (float)dx + hash2p(ix + dx, iy + dy, cells, seed) * 0.85f + 0.075f - fx;
            float ry = (float)dy + hash2p(ix + dx, iy + dy, cells, seed + 77u) * 0.85f + 0.075f - fy;
            float d = sqrtf(rx * rx + ry * ry);
            if (d < best) best = d;
        }
    }
    return OG_CLAMP(best, 0.0f, 1.0f);
}

static void unpack_rgb(uint32_t c, float out[3]) {
    out[0] = (float)((c >> 16) & 255) / 255.0f;
    out[1] = (float)((c >> 8) & 255) / 255.0f;
    out[2] = (float)(c & 255) / 255.0f;
}

static uint8_t u8(float v) {
    int i = (int)(OG_CLAMP(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    return (uint8_t)OG_CLAMP(i, 0, 255);
}

static void sample_material_texel(int mat, const ClMaterial *base, float u, float v,
                                  float rgb[3], float *height, float *rough, float *metal) {
    float base_rgb[3];
    unpack_rgb(base->color, base_rgb);
    float n1 = pfbm(u, v, 4, 4, (uint32_t)(mat * 37 + 11));
    float n2 = pfbm(u, v, 16, 2, (uint32_t)(mat * 53 + 29));
    float h = 0.5f;
    float r = 0.80f;
    float m = 0.0f;
    float cr = base_rgb[0], cg = base_rgb[1], cb = base_rgb[2];
    const float tau = 6.28318530718f;

    switch (mat) {
    case OG_MAT_GRASS: {
        float tuft = pfbm(u, v, 6, 4, 101);
        float blade = pnoise(u * 1.0f, v * 0.5f, 32, 107);
        float fine = pvoronoi(u, v, 14, 113);
        h = tuft * 0.45f + blade * 0.35f + (1.0f - fine) * 0.20f;
        float warm = (tuft - 0.5f) * 0.14f;
        float mult = 0.78f + h * 0.42f;
        cr = cr * mult + warm * 0.6f;
        cg = cg * mult + warm * 0.15f + (blade - 0.5f) * 0.08f;
        cb = cb * mult - warm * 0.3f;
        r = 0.82f + (1.0f - blade) * 0.12f;
        break;
    }
    case OG_MAT_SOIL: {
        float clod = pvoronoi(u, v, 10, 201);
        float pebble = pvoronoi(u, v, 20, 211);
        h = n1 * 0.5f + (1.0f - clod) * 0.35f + (pebble < 0.22f ? 0.25f : 0.0f);
        float mult = 0.72f + h * 0.48f;
        cr *= mult; cg *= mult; cb *= mult;
        if (pebble < 0.18f) { cr += 0.10f; cg += 0.09f; cb += 0.08f; }
        r = 0.86f + n2 * 0.10f;
        break;
    }
    case OG_MAT_STONE: {
        int rows = 4, cols = 2;
        float fy = v * (float)rows;
        int row = (int)floorf(fy);
        float ly = fy - (float)row;
        float fx = u * (float)cols + ((row & 1) ? 0.5f : 0.0f);
        int col = (int)floorf(fx);
        float lx = fx - (float)col;
        float mortar_x = OG_MIN(lx, 1.0f - lx) * 2.0f;
        float mortar_y = OG_MIN(ly, 1.0f - ly) * 2.0f;
        float edge = OG_MIN(mortar_x * 1.4f, mortar_y);
        float bevel = OG_CLAMP(edge / 0.14f, 0.0f, 1.0f);
        float block_var = hash2p(col, row, 8, 307) * 0.20f - 0.10f;
        h = bevel * (0.72f + n1 * 0.22f + n2 * 0.08f);
        float mult = (bevel < 0.5f ? 0.68f : 0.90f + block_var) * (0.86f + n1 * 0.26f);
        cr *= mult; cg *= mult; cb *= mult;
        r = bevel < 0.5f ? 0.94f : (0.72f + n2 * 0.18f);
        break;
    }
    case OG_MAT_SAND: {
        float ripple = 0.5f + 0.5f * sinf(v * tau * 4.0f + n1 * 3.8f);
        float grain = hash2p((int)(u * 256.0f), (int)(v * 256.0f), 256, 401);
        h = ripple * 0.55f + n2 * 0.35f + grain * 0.10f;
        float mult = 0.88f + h * 0.22f;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.80f + (1.0f - grain) * 0.14f;
        break;
    }
    case OG_MAT_WOOD: {
        float planks = 4.0f;
        float fx = u * planks;
        int plank = (int)floorf(fx);
        float lx = fx - (float)plank;
        float seam = OG_CLAMP(OG_MIN(lx, 1.0f - lx) / 0.055f, 0.0f, 1.0f);
        float end_seam = (plank & 1) ? fabsf(v - 0.5f) : OG_MIN(v, 1.0f - v);
        float joint = OG_CLAMP(end_seam / 0.025f, 0.0f, 1.0f);
        float grain = 0.5f + 0.5f * sinf((u * 28.0f + pfbm(u, v * 0.5f, 4, 3, 503) * 5.0f + (float)plank * 1.7f) * 3.14159f);
        float pvar = hash2p(plank, 0, 8, 509) * 0.16f - 0.08f;
        h = seam * joint * (0.7f + grain * 0.22f + n2 * 0.08f);
        float mult = (0.72f + 0.28f * seam * joint) * (0.86f + grain * 0.18f + pvar);
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.58f + (1.0f - grain) * 0.22f;
        break;
    }
    case OG_MAT_LEAVES: {
        float cell = pvoronoi(u, v, 10, 601);
        float vein = pfbm(u, v, 8, 3, 607);
        h = (1.0f - cell) * 0.65f + vein * 0.35f;
        float mult = 0.68f + h * 0.58f;
        cr *= mult;
        cg *= mult + 0.04f;
        cb *= mult * 0.95f;
        r = 0.52f + cell * 0.25f;
        break;
    }
    case OG_MAT_SNOW: {
        float drift = pfbm(u, v, 4, 3, 701);
        float sparkle = hash2p((int)(u * 256.0f), (int)(v * 256.0f), 256, 709);
        h = drift * 0.78f + n2 * 0.22f;
        float mult = 0.92f + h * 0.12f;
        cr = cr * mult - (1.0f - drift) * 0.04f;
        cg = cg * mult - (1.0f - drift) * 0.01f;
        cb = cb * mult + (1.0f - drift) * 0.03f;
        r = sparkle > 0.985f ? 0.12f : (0.58f + (1.0f - drift) * 0.22f);
        break;
    }
    case OG_MAT_WATER: {
        float w = 0.5f + 0.25f * sinf((u + v * 0.5f) * tau * 2.0f) + 0.25f * cosf((v - u * 0.3f) * tau * 3.0f);
        h = w;
        cr *= 0.92f + w * 0.12f;
        cg *= 0.95f + w * 0.10f;
        cb *= 0.98f + w * 0.08f;
        r = 0.05f;
        break;
    }
    case OG_MAT_BRICK: {
        int rows = 8, cols = 4;
        float fy = v * (float)rows;
        int row = (int)floorf(fy);
        float ly = fy - (float)row;
        float fx = u * (float)cols + ((row & 1) ? 0.5f : 0.0f);
        int col = (int)floorf(fx);
        float lx = fx - (float)col;
        float sx = OG_CLAMP((OG_MIN(lx, 1.0f - lx) - 0.025f) / 0.045f, 0.0f, 1.0f);
        float sy = OG_CLAMP((OG_MIN(ly, 1.0f - ly) - 0.06f) / 0.07f, 0.0f, 1.0f);
        float brick = sx * sy;
        float bv = hash2p(col, row, 16, 809);
        float bt = hash2p(col, row, 16, 811);
        h = 0.20f + brick * (0.68f + n2 * 0.12f);
        if (brick < 0.5f) {
            /* Mortar seam */
            float mm = 0.72f + n2 * 0.10f;
            cr = 0.68f * mm; cg = 0.65f * mm; cb = 0.60f * mm;
            r = 0.95f;
        } else {
            float mult = 0.80f + bv * 0.34f - (1.0f - n1) * 0.12f;
            cr = cr * mult + (bt - 0.5f) * 0.10f;
            cg = cg * mult + (bt - 0.5f) * 0.04f;
            cb = cb * mult - (bt - 0.5f) * 0.04f;
            r = 0.78f + (1.0f - bv) * 0.16f;
        }
        break;
    }
    case OG_MAT_ROOF: {
        int rows = 6, cols = 6;
        float fy = v * (float)rows;
        int row = (int)floorf(fy);
        float ly = fy - (float)row;
        float fx = u * (float)cols + ((row & 1) ? 0.5f : 0.0f);
        int col = (int)floorf(fx);
        float lx = fx - (float)col;
        float overlap = ly; /* ramps downward for shingle overlap */
        float gap = OG_CLAMP(OG_MIN(lx, 1.0f - lx) / 0.06f, 0.0f, 1.0f);
        float tv = hash2p(col, row, 16, 907) * 0.16f - 0.08f;
        h = (0.25f + overlap * 0.70f) * gap + n2 * 0.08f;
        float ao = 0.70f + 0.30f * OG_CLAMP(ly * 2.5f, 0.0f, 1.0f);
        float mult = ao * (0.90f + tv + n1 * 0.14f);
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.68f + n2 * 0.18f;
        break;
    }
    case CL_ASPHALT:
    case OG_MAT_ROAD: {
        float agg = hash2p((int)(u * 256.0f), (int)(v * 256.0f), 256, 1009);
        float coarse = pfbm(u, v, 8, 4, 1013);
        float track = 0.5f + 0.5f * cosf(u * tau * 2.0f);
        float crack_n = fabsf(pfbm(u, v, 3, 4, 1021) - 0.5f);
        float crack = crack_n < 0.012f ? (crack_n / 0.012f) : 1.0f;
        h = (0.35f + coarse * 0.35f + agg * 0.30f) * (0.55f + 0.45f * crack);
        float mult = (0.76f + coarse * 0.28f + (agg - 0.5f) * 0.18f - track * 0.08f) * (0.55f + 0.45f * crack);
        cr *= mult; cg *= mult; cb *= mult;
        if (mat == CL_ASPHALT) {
            /* Slightly cooler, richer dark tarmac like modern city roads. */
            cr *= 0.80f; cg *= 0.82f; cb *= 0.86f;
        }
        r = 0.66f + (1.0f - track) * 0.12f + (agg - 0.5f) * 0.18f;
        if (crack < 0.9f) r = 0.90f;
        break;
    }
    case CL_SIDEWALK: {
        int tiles = 2;
        float fx = u * (float)tiles, fy = v * (float)tiles;
        int tx = (int)floorf(fx), ty = (int)floorf(fy);
        float lx = fx - (float)tx, ly = fy - (float)ty;
        float jx = OG_CLAMP((OG_MIN(lx, 1.0f - lx) - 0.008f) / 0.025f, 0.0f, 1.0f);
        float jy = OG_CLAMP((OG_MIN(ly, 1.0f - ly) - 0.008f) / 0.025f, 0.0f, 1.0f);
        float slab = jx * jy;
        float tv = hash2p(tx, ty, 4, 1103) * 0.08f - 0.04f;
        float stain = pfbm(u, v, 4, 4, 1109);
        float agg = hash2p((int)(u * 256.0f), (int)(v * 256.0f), 256, 1117);
        h = (0.30f + slab * 0.60f) + (stain * 0.07f + agg * 0.04f);
        float mult = (0.66f + 0.34f * slab) * (0.88f + stain * 0.16f + tv + (agg - 0.5f) * 0.06f);
        cr *= mult; cg *= mult; cb *= mult;
        r = slab < 0.5f ? 0.95f : (0.76f + (1.0f - stain) * 0.14f);
        break;
    }
    case CL_CONCRETE: {
        int panels = 2;
        float fy = v * (float)panels;
        float ly = fy - floorf(fy);
        float seam = OG_CLAMP((OG_MIN(ly, 1.0f - ly) - 0.005f) / 0.02f, 0.0f, 1.0f);
        float fx = u * 2.0f;
        float lx = fx - floorf(fx);
        float vseam = OG_CLAMP((OG_MIN(lx, 1.0f - lx) - 0.005f) / 0.02f, 0.0f, 1.0f);
        float s = seam * vseam;
        float streak = pfbm(u * 1.0f, v * 0.25f, 8, 3, 1201);
        float pore = hash2p((int)(u * 128.0f), (int)(v * 128.0f), 128, 1213);
        float tie = (fabsf(lx - 0.18f) < 0.025f || fabsf(lx - 0.82f) < 0.025f) &&
                    (fabsf(ly - 0.22f) < 0.025f || fabsf(ly - 0.78f) < 0.025f) ? 0.55f : 1.0f;
        h = s * tie * (0.72f + n1 * 0.18f + (pore < 0.08f ? -0.15f : 0.0f));
        float mult = (0.76f + 0.24f * s) * (0.85f + n1 * 0.18f + (streak - 0.5f) * 0.10f) * (0.78f + 0.22f * tie);
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.78f + n2 * 0.16f;
        break;
    }
    case CL_CREAM:
    case CL_TERRACOTTA: {
        float trowel = pfbm(u, v, 6, 4, (uint32_t)(mat * 17));
        float grit = pnoise(u, v, 48, (uint32_t)(mat * 31));
        h = trowel * 0.65f + grit * 0.35f;
        float mult = 0.88f + h * 0.20f;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.76f + grit * 0.16f;
        break;
    }
    case CL_METAL:
    case CL_SILVER: {
        float brush = pnoise(u * 0.25f, v, 64, 1301) * 0.5f + pfbm(u, v, 8, 2, 1307) * 0.5f;
        h = 0.45f + brush * 0.18f;
        float mult = 0.90f + brush * 0.20f;
        cr *= mult; cg *= mult; cb *= mult;
        r = (mat == CL_SILVER) ? (0.20f + brush * 0.12f) : (0.30f + brush * 0.16f);
        m = 0.88f;
        break;
    }
    case CL_FLOOR: {
        int planks = 6;
        float fx = u * (float)planks;
        int plank = (int)floorf(fx);
        float lx = fx - (float)plank;
        float seam = OG_CLAMP(OG_MIN(lx, 1.0f - lx) / 0.04f, 0.0f, 1.0f);
        float grain = 0.5f + 0.5f * sinf((u * 40.0f + n1 * 4.5f + (float)plank * 2.1f) * 3.14159f);
        float pvar = hash2p(plank, 0, 8, 1409) * 0.14f - 0.07f;
        h = seam * (0.72f + grain * 0.18f);
        float mult = (0.75f + 0.25f * seam) * (0.90f + grain * 0.14f + pvar);
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.34f + (1.0f - grain) * 0.14f;
        break;
    }
    case CL_GLASS_BLUE:
    case CL_GLASS_TEAL:
    case CL_GLASS_DARK:
    case CL_GLASS_LIT: {
        float warp = pfbm(u, v, 2, 2, 1501);
        h = 0.5f + (warp - 0.5f) * 0.08f;
        r = 0.05f;
        m = 0.15f;
        break;
    }
    case OG_MAT_CLOTH:
    case CL_DENIM: {
        float wx = 0.5f + 0.5f * sinf(u * tau * (mat == CL_DENIM ? 24.0f : 16.0f));
        float wy = 0.5f + 0.5f * sinf((v + (mat == CL_DENIM ? u * 0.5f : 0.0f)) * tau * (mat == CL_DENIM ? 24.0f : 16.0f));
        h = 0.35f + (wx * 0.5f + wy * 0.5f) * 0.45f + n1 * 0.15f;
        float mult = 0.88f + h * 0.20f;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.86f + (1.0f - wx * wy) * 0.08f;
        break;
    }
    case OG_MAT_CRYSTAL: {
        float facet = pvoronoi(u, v, 5, 1601);
        h = 1.0f - facet;
        float mult = 0.85f + h * 0.35f;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.08f;
        m = 0.25f;
        break;
    }
    case CL_SKIN_LIGHT:
    case CL_SKIN_MEDIUM:
    case CL_SKIN_DARK: {
        h = 0.5f + (n2 - 0.5f) * 0.08f;
        float mult = 0.96f + n1 * 0.08f;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.62f;
        break;
    }
    case CL_HAIR: {
        float strand = pnoise(u * 1.0f, v * 0.25f, 48, 1709);
        h = 0.3f + strand * 0.6f;
        float mult = 0.78f + strand * 0.36f;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.46f + (1.0f - strand) * 0.14f;
        break;
    }
    case CL_WHITE:
    case CL_YELLOW: {
        float micro = n2 * 0.12f;
        h = 0.5f + (n2 - 0.5f) * 0.12f;
        float mult = 0.94f + micro;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.44f + (1.0f - n2) * 0.14f;
        break;
    }
    case CL_DARK: {
        h = 0.5f + (n2 - 0.5f) * 0.18f;
        float mult = 0.88f + n1 * 0.22f;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.52f + n2 * 0.18f;
        m = 0.12f;
        break;
    }
    case CL_LAMP:
    case CL_SIGNAL_RED:
    case CL_SIGNAL_GREEN:
    case CL_SIGNAL_AMBER: {
        float ring = 0.5f + 0.5f * cosf(sqrtf((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f)) * 40.0f);
        h = 0.5f + ring * 0.12f;
        r = 0.15f;
        break;
    }
    default: {
        /* Clean architectural/automotive paint with gentle micro-variation. */
        float fine = n1 * 0.08f + n2 * 0.04f;
        h = 0.5f + (n2 - 0.5f) * 0.08f;
        float mult = 0.94f + fine;
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.46f + (1.0f - n1) * 0.16f;
        break;
    }
    }

    rgb[0] = OG_CLAMP(cr, 0.0f, 1.0f);
    rgb[1] = OG_CLAMP(cg, 0.0f, 1.0f);
    rgb[2] = OG_CLAMP(cb, 0.0f, 1.0f);
    *height = h;
    *rough = OG_CLAMP(r, 0.04f, 1.0f);
    *metal = OG_CLAMP(m, 0.0f, 1.0f);
}

static bool build_noise_tex(ClGL *g) {
    const OgGL *gl = &g->gl;
    const int N = 256;
    uint8_t *buf = (uint8_t *)og_alloc((size_t)N * (size_t)N * 4);
    if (!buf) return false;
    for (int y = 0; y < N; y++) {
        float v = ((float)y + 0.5f) / (float)N;
        for (int x = 0; x < N; x++) {
            float u = ((float)x + 0.5f) / (float)N;
            float r = pnoise(u, v, 8, 9001);
            float gg = pfbm(u, v, 4, 5, 9011);
            float b = pvoronoi(u, v, 6, 9029);
            float a = hash2p(x, y, N, 9041);
            uint8_t *p = &buf[((size_t)y * (size_t)N + (size_t)x) * 4];
            p[0] = u8(r);
            p[1] = u8(gg);
            p[2] = u8(b);
            p[3] = u8(a);
        }
    }
    if (!g->tex_noise) gl->glGenTextures(1, &g->tex_noise);
    gl->glBindTexture(GL_TEXTURE_2D, g->tex_noise);
    gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    gl->glGenerateMipmap(GL_TEXTURE_2D);
    og_free(buf);
    return true;
}

bool og_gl_build_textures(ClGL *g, const ClMaterials *mats, int size) {
    if (!g || !mats) return false;
    const OgGL *gl = &g->gl;
    size = OG_CLAMP(size, 64, 256);
    if (size > gl->max_tex_size) size = gl->max_tex_size;

    if (!g->tex_noise && !build_noise_tex(g)) return false;

    size_t pixels = (size_t)size * (size_t)size;
    size_t layer_bytes = pixels * 4;
    uint8_t *albedo = (uint8_t *)og_alloc(layer_bytes);
    uint8_t *normal = (uint8_t *)og_alloc(layer_bytes);
    float *heights = (float *)og_alloc(pixels * sizeof(float));
    float *roughs = (float *)og_alloc(pixels * sizeof(float));
    float *metals = (float *)og_alloc(pixels * sizeof(float));
    if (!albedo || !normal || !heights || !roughs || !metals) {
        og_free(albedo); og_free(normal); og_free(heights); og_free(roughs); og_free(metals);
        return false;
    }

    if (!g->tex_albedo) gl->glGenTextures(1, &g->tex_albedo);
    if (!g->tex_normal) gl->glGenTextures(1, &g->tex_normal);
    gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    gl->glBindTexture(GL_TEXTURE_2D_ARRAY, g->tex_albedo);
    gl->glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, size, size, CL_RENDER_MAT_COUNT,
                     0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    gl->glBindTexture(GL_TEXTURE_2D_ARRAY, g->tex_normal);
    gl->glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, size, size, CL_RENDER_MAT_COUNT,
                     0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    float strength = (size >= 256) ? 3.2f : (size >= 128 ? 2.4f : 1.8f);
    for (int mat = 0; mat < CL_RENDER_MAT_COUNT; mat++) {
        for (int y = 0; y < size; y++) {
            float v = ((float)y + 0.5f) / (float)size;
            for (int x = 0; x < size; x++) {
                float u = ((float)x + 0.5f) / (float)size;
                float rgb[3], h, r, m;
                sample_material_texel(mat, &mats->items[mat], u, v, rgb, &h, &r, &m);
                size_t idx = (size_t)y * (size_t)size + (size_t)x;
                heights[idx] = h;
                roughs[idx] = r;
                metals[idx] = m;
                albedo[idx * 4 + 0] = u8(rgb[0]);
                albedo[idx * 4 + 1] = u8(rgb[1]);
                albedo[idx * 4 + 2] = u8(rgb[2]);
                albedo[idx * 4 + 3] = u8(h);
            }
        }
        /* Derive periodic tangent-space normals from heightfield using central differences. */
        for (int y = 0; y < size; y++) {
            int ym = (y + size - 1) % size;
            int yp = (y + 1) % size;
            for (int x = 0; x < size; x++) {
                int xm = (x + size - 1) % size;
                int xp = (x + 1) % size;
                float dx = (heights[(size_t)y * (size_t)size + (size_t)xp] -
                            heights[(size_t)y * (size_t)size + (size_t)xm]) * strength;
                float dy = (heights[(size_t)yp * (size_t)size + (size_t)x] -
                            heights[(size_t)ym * (size_t)size + (size_t)x]) * strength;
                float nx = -dx, ny = -dy, nz = 1.0f;
                float inv = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
                size_t idx = (size_t)y * (size_t)size + (size_t)x;
                normal[idx * 4 + 0] = u8(nx * inv * 0.5f + 0.5f);
                normal[idx * 4 + 1] = u8(ny * inv * 0.5f + 0.5f);
                normal[idx * 4 + 2] = u8(roughs[idx]);
                normal[idx * 4 + 3] = u8(metals[idx]);
            }
        }
        gl->glBindTexture(GL_TEXTURE_2D_ARRAY, g->tex_albedo);
        gl->glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, mat, size, size, 1,
                            GL_RGBA, GL_UNSIGNED_BYTE, albedo);
        gl->glBindTexture(GL_TEXTURE_2D_ARRAY, g->tex_normal);
        gl->glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, mat, size, size, 1,
                            GL_RGBA, GL_UNSIGNED_BYTE, normal);
    }

    GLuint arrs[2] = {g->tex_albedo, g->tex_normal};
    for (int i = 0; i < 2; i++) {
        gl->glBindTexture(GL_TEXTURE_2D_ARRAY, arrs[i]);
        gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
        gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
        if (gl->max_anisotropy > 1.0f)
            gl->glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                                OG_MIN(gl->max_anisotropy, 8.0f));
        gl->glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    }

    g->tex_size_built = size;
    og_free(albedo); og_free(normal); og_free(heights); og_free(roughs); og_free(metals);
    return true;
}

void og_gl_free_textures(ClGL *g) {
    if (!g) return;
    const OgGL *gl = &g->gl;
    if (g->tex_albedo) { gl->glDeleteTextures(1, &g->tex_albedo); g->tex_albedo = 0; }
    if (g->tex_normal) { gl->glDeleteTextures(1, &g->tex_normal); g->tex_normal = 0; }
    if (g->tex_noise) { gl->glDeleteTextures(1, &g->tex_noise); g->tex_noise = 0; }
    if (g->tex_ui) { gl->glDeleteTextures(1, &g->tex_ui); g->tex_ui = 0; }
    g->ui_w = g->ui_h = 0;
    g->tex_size_built = 0;
}
