#include "gl_internal.h"

/* All surfaces are computed when the renderer starts, so the game needs no picture files.
 * Every pattern continues on the opposite edge, because the textures are repeated. */

#define WORKERS 4

static float cell(int x, int y, int columns, int rows, uint32_t seed) {
    x %= columns; y %= rows;
    if (x < 0) x += columns;
    if (y < 0) y += rows;
    uint64_t h = og_mix64((uint64_t)x * 0x9e3779b185ebca87ULL ^ (uint64_t)y * 0xc2b2ae3d27d4eb4fULL ^
                          (uint64_t)seed * 0x165667b19e3779f9ULL);
    return (float)(h & 0xffffff) / 16777216.0f;
}

static float ease(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }

static float stretched(float u, float v, int columns, int rows, uint32_t seed) {
    float x = u * (float)columns, y = v * (float)rows;
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = ease(x - (float)ix), fy = ease(y - (float)iy);
    float a = cell(ix, iy, columns, rows, seed), b = cell(ix + 1, iy, columns, rows, seed);
    float c = cell(ix, iy + 1, columns, rows, seed), d = cell(ix + 1, iy + 1, columns, rows, seed);
    float top = a + (b - a) * fx, bottom = c + (d - c) * fx;
    return top + (bottom - top) * fy;
}

static float pnoise(float u, float v, int cells, uint32_t seed) { return stretched(u, v, cells, cells, seed); }

static float pfbm(float u, float v, int cells, int octaves, uint32_t seed) {
    float sum = 0, weight = .5f, all = 0;
    for (int i = 0; i < octaves; i++) {
        sum += pnoise(u, v, cells, seed + (uint32_t)(i * 101)) * weight;
        all += weight;
        weight *= .5f;
        cells *= 2;
    }
    return sum / all;
}

/* The distances to the nearest and the second nearest of many points that are spread at random. */
static float two_nearest(float u, float v, int cells, uint32_t seed, float *second) {
    float x = u * (float)cells, y = v * (float)cells;
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float best = 9, next = 9;
    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
        float px = (float)(ix + dx) + cell(ix + dx, iy + dy, cells, cells, seed) * .85f + .075f - x;
        float py = (float)(iy + dy) + cell(ix + dx, iy + dy, cells, cells, seed + 77) * .85f + .075f - y;
        float d = px * px + py * py;
        next = OG_CLAMP(d, best, next);
        best = OG_MIN(best, d);
    }
    *second = sqrtf(next);
    return OG_MIN(sqrtf(best), 1.0f);
}

static float pvoronoi(float u, float v, int cells, uint32_t seed) {
    float second;
    return two_nearest(u, v, cells, seed, &second);
}

/* Cracks run where two plates meet, not quite straight, and end somewhere: 0 inside, 1 beside. */
static float cracks(float u, float v, int cells, float width, uint32_t seed) {
    float wide = pnoise(u, v, 3, seed + 1);
    float second, bend = .05f / (float)cells;
    float nearest = two_nearest(u + (pfbm(u, v, 16, 3, seed + 2) - .5f) * bend * 4,
                                v + (pfbm(u, v, 16, 3, seed + 3) - .5f) * bend * 4, cells, seed, &second);
    width *= OG_CLAMP((wide - .50f) * 5, 0.0f, 1.0f);
    return width > 0 ? OG_CLAMP((second - nearest) / width, 0.0f, 1.0f) : 1.0f;
}

static uint8_t byte(float v) { return (uint8_t)(OG_CLAMP(v, 0.0f, 1.0f) * 255 + .5f); }

typedef struct {
    float r, g, b;
    float height, rough, metal;
} Texel;

static Texel texel(int mat, uint32_t color, float u, float v) {
    float n1 = pfbm(u, v, 4, 4, (uint32_t)(mat * 37 + 11));
    float n2 = pfbm(u, v, 16, 2, (uint32_t)(mat * 53 + 29));
    float h = 0.5f;
    float r = 0.80f;
    float m = 0.0f;
    float cr = (float)(color >> 16 & 255) / 255, cg = (float)(color >> 8 & 255) / 255;
    float cb = (float)(color & 255) / 255;
    const float tau = 6.28318530718f;

    switch (mat) {
    case OG_MAT_GRASS: {
        float tuft = pfbm(u, v, 6, 4, 101);
        float blade = stretched(u, v, 32, 16, 107);
        float fine = pvoronoi(u, v, 14, 113);
        h = tuft * 0.45f + blade * 0.35f + (1.0f - fine) * 0.20f;
        float warm = (tuft - 0.5f) * 0.10f;
        float mult = 0.78f + h * 0.42f;
        cr = cr * mult + warm * 0.6f;
        cg = cg * mult + warm * 0.15f;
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
        float block_var = cell(col, row, cols, rows, 307) * 0.20f - 0.10f;
        h = bevel * (0.72f + n1 * 0.22f + n2 * 0.08f);
        float mult = (bevel < 0.5f ? 0.68f : 0.90f + block_var) * (0.86f + n1 * 0.26f);
        cr *= mult; cg *= mult; cb *= mult;
        r = bevel < 0.5f ? 0.94f : (0.72f + n2 * 0.18f);
        break;
    }
    case OG_MAT_SAND: {
        float ripple = 0.5f + 0.5f * sinf(v * tau * 4.0f + n1 * 3.8f);
        float grain = cell((int)(u * 256.0f), (int)(v * 256.0f), 256, 256, 401);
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
        float grain = 0.5f + 0.5f * sinf((u * 28.0f + pfbm(u, v, 4, 3, 503) * 5.0f + (float)plank * 1.7f) * 3.14159f);
        float pvar = cell(plank, 0, 8, 8, 509) * 0.16f - 0.08f;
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
        float sparkle = cell((int)(u * 256.0f), (int)(v * 256.0f), 256, 256, 709);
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
        float bv = cell(col, row, cols, rows, 809);
        float bt = cell(col, row, cols, rows, 811);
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
        float tv = cell(col, row, cols, rows, 907) * 0.16f - 0.08f;
        h = (0.25f + overlap * 0.70f) * gap + n2 * 0.08f;
        float ao = 0.70f + 0.30f * OG_CLAMP(ly * 2.5f, 0.0f, 1.0f);
        float mult = ao * (0.90f + tv + n1 * 0.14f);
        cr *= mult; cg *= mult; cb *= mult;
        r = 0.68f + n2 * 0.18f;
        break;
    }
    case CL_ASPHALT:
    case OG_MAT_ROAD: {
        float agg = cell((int)(u * 256.0f), (int)(v * 256.0f), 256, 256, 1009);
        float coarse = pfbm(u, v, 8, 4, 1013);
        float crack = cracks(u, v, 4, 0.035f, 1021);
        h = (0.35f + coarse * 0.35f + agg * 0.30f) * (0.55f + 0.45f * crack);
        float mult = (0.76f + coarse * 0.28f + (agg - 0.5f) * 0.18f) * (0.72f + 0.28f * crack);
        cr *= mult; cg *= mult; cb *= mult;
        if (mat == CL_ASPHALT) {
            /* Slightly cooler, richer dark tarmac like modern city roads. */
            cr *= 0.80f; cg *= 0.82f; cb *= 0.86f;
        }
        r = 0.72f + (agg - 0.5f) * 0.18f;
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
        float tv = cell(tx, ty, 4, 4, 1103) * 0.08f - 0.04f;
        float stain = pfbm(u, v, 4, 4, 1109);
        float agg = cell((int)(u * 256.0f), (int)(v * 256.0f), 256, 256, 1117);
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
        float streak = stretched(u, v, 24, 6, 1201);
        float pore = cell((int)(u * 128.0f), (int)(v * 128.0f), 128, 128, 1213);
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
        float brush = stretched(u, v, 8, 64, 1301) * 0.5f + pfbm(u, v, 8, 2, 1307) * 0.5f;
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
        float pvar = cell(plank, 0, 8, 8, 1409) * 0.14f - 0.07f;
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
        float threads = mat == CL_DENIM ? 24.0f : 16.0f, slope = mat == CL_DENIM ? 0.5f : 0.0f;
        float wx = 0.5f + 0.5f * sinf(u * tau * threads);
        float wy = 0.5f + 0.5f * sinf((v + u * slope) * tau * threads);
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
        float strand = stretched(u, v, 48, 12, 1709);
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

    return (Texel){cr, cg, cb, h, OG_CLAMP(r, 0.04f, 1.0f), OG_CLAMP(m, 0.0f, 1.0f)};
}

typedef struct GlTextureWork {
    OgThread *threads[WORKERS];
    OgAtomic next, done;
    uint32_t colors[CL_RENDER_MAT_COUNT];
    int size;
    uint8_t *albedo, *surface;  /* one picture per material */
} GlTextureWork;

static void draw_material(GlTextureWork *w, int mat, float *heights) {
    int size = w->size;
    size_t start = (size_t)mat * (size_t)size * (size_t)size * 4;
    uint8_t *albedo = w->albedo + start, *surface = w->surface + start;
    for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) {
        size_t i = (size_t)y * (size_t)size + (size_t)x;
        Texel t = texel(mat, w->colors[mat], ((float)x + .5f) / (float)size, ((float)y + .5f) / (float)size);
        heights[i] = t.height;
        albedo[i * 4] = byte(t.r); albedo[i * 4 + 1] = byte(t.g); albedo[i * 4 + 2] = byte(t.b);
        albedo[i * 4 + 3] = byte(t.height);
        surface[i * 4 + 2] = byte(t.rough); surface[i * 4 + 3] = byte(t.metal);
    }
    /* The slope of the heights is the direction in which the surface faces. */
    float strength = size >= 256 ? 3.2f : size >= 128 ? 2.4f : 1.8f;
    for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) {
        size_t row = (size_t)y * (size_t)size;
        float dx = heights[row + (size_t)((x + size - 1) % size)] - heights[row + (size_t)((x + 1) % size)];
        float dy = heights[(size_t)((y + size - 1) % size) * (size_t)size + (size_t)x] -
                   heights[(size_t)((y + 1) % size) * (size_t)size + (size_t)x];
        OgF3 n = f3_norm(f3(dx * strength, dy * strength, 1));
        uint8_t *p = surface + (row + (size_t)x) * 4;
        p[0] = byte(n.x * .5f + .5f);
        p[1] = byte(n.y * .5f + .5f);
    }
}

static void draw_materials(void *arg) {
    GlTextureWork *w = arg;
    float *heights = og_alloc((size_t)w->size * (size_t)w->size * sizeof(*heights));
    for (int mat; heights && (mat = og_atomic_add(&w->next, 1) - 1) < CL_RENDER_MAT_COUNT;) {
        draw_material(w, mat, heights);
        og_atomic_add(&w->done, 1);
    }
    og_free(heights);
}

static void free_work(GlTextureWork *w) {
    if (!w) return;
    og_atomic_store(&w->next, CL_RENDER_MAT_COUNT); /* if it is not finished, stop soon */
    for (int i = 0; i < WORKERS; i++) if (w->threads[i]) og_thread_join(w->threads[i]);
    og_free(w->albedo);
    og_free(w->surface);
    og_free(w);
}

static uint32_t texture_key(const ClGL *g) {
    uint64_t h = (uint64_t)og_gl_quality(g->quality)->texture;
    for (int i = 0; i < CL_RENDER_MAT_COUNT; i++) h = og_mix64(h ^ g->materials->items[i].color);
    return (uint32_t)h | 1;
}

/* Begin to draw the textures again if the colors or the quality have changed. */
void og_gl_textures_start(ClGL *g) {
    uint32_t key = texture_key(g);
    if (g->texture_key == key) return;
    free_work(g->work);
    GlTextureWork *w = g->work = og_calloc(1, sizeof(*w));
    if (!w) return;
    g->texture_key = key;
    for (int i = 0; i < CL_RENDER_MAT_COUNT; i++) w->colors[i] = g->materials->items[i].color;
    for (w->size = og_gl_quality(g->quality)->texture; w->size >= 32; w->size /= 2) {
        size_t bytes = (size_t)w->size * (size_t)w->size * 4 * CL_RENDER_MAT_COUNT;
        w->albedo = og_alloc(bytes);
        w->surface = og_alloc(bytes);
        if (w->albedo && w->surface) break;
        og_free(w->albedo); og_free(w->surface);
        w->albedo = w->surface = NULL;
    }
    if (!w->albedo) return;
    for (int i = 0; i < WORKERS; i++) w->threads[i] = og_thread_start(draw_materials, w);
}

static void load_array(const OgGL *gl, GLuint *texture, int size, const uint8_t *pixels) {
    if (!*texture) gl->glGenTextures(1, texture);
    gl->glBindTexture(GL_TEXTURE_2D_ARRAY, *texture);
    gl->glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, size, size, CL_RENDER_MAT_COUNT, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl->glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (gl->max_anisotropy > 1)
        gl->glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT, OG_MIN(gl->max_anisotropy, 8.0f));
    gl->glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
}

/* Give finished textures to the graphics card. Until then the previous ones stay. */
bool og_gl_textures_ready(ClGL *g, bool wait) {
    GlTextureWork *w = g->work;
    if (!w) return g->albedo != 0;
    if (!wait && og_atomic_load(&w->done) < CL_RENDER_MAT_COUNT) return g->albedo != 0;
    if (w->albedo) {
        for (int i = 0; i < WORKERS; i++) {
            if (w->threads[i]) og_thread_join(w->threads[i]);
            w->threads[i] = NULL;
        }
        draw_materials(w); /* whatever is left if no thread could be started */
    }
    if (og_atomic_load(&w->done) == CL_RENDER_MAT_COUNT) {
        load_array(&g->gl, &g->albedo, w->size, w->albedo);
        load_array(&g->gl, &g->surface, w->size, w->surface);
    }
    free_work(w);
    g->work = NULL;
    return g->albedo != 0;
}

/* Four different kinds of noise, which the shaders use for clouds, waves and variation. */
bool og_gl_noise(ClGL *g) {
    enum { SIZE = 256 };
    const OgGL *gl = &g->gl;
    uint8_t *pixels = og_alloc(SIZE * SIZE * 4);
    if (!pixels) return false;
    for (int y = 0; y < SIZE; y++) for (int x = 0; x < SIZE; x++) {
        float u = ((float)x + .5f) / SIZE, v = ((float)y + .5f) / SIZE;
        uint8_t *p = &pixels[(y * SIZE + x) * 4];
        p[0] = byte(pnoise(u, v, 8, 9001));
        p[1] = byte(pfbm(u, v, 4, 5, 9011));
        p[2] = byte(pvoronoi(u, v, 6, 9029));
        p[3] = byte(cell(x, y, SIZE, SIZE, 9041));
    }
    gl->glGenTextures(1, &g->noise);
    gl->glBindTexture(GL_TEXTURE_2D, g->noise);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (gl->max_anisotropy > 1)
        gl->glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, OG_MIN(gl->max_anisotropy, 8.0f));
    gl->glGenerateMipmap(GL_TEXTURE_2D);
    og_free(pixels);
    return true;
}

void og_gl_free_textures(ClGL *g) {
    GLuint all[] = {g->albedo, g->surface, g->noise, g->loaded, g->interface};
    free_work(g->work);
    g->gl.glDeleteTextures(OG_ARRAY_LEN(all), all);
    g->work = NULL;
    g->albedo = g->surface = g->noise = g->loaded = g->interface = 0;
    g->texture_key = 0;
}
