#include "og/world.h"

static uint64_t cell_hash(uint64_t seed, int32_t x, int32_t z, uint64_t salt) {
    uint64_t a = og_mix64(seed ^ salt);
    uint64_t b = ((uint64_t)(uint32_t)x << 32) | (uint32_t)z;
    return og_mix64(a ^ og_mix64(b));
}

/* Integer value noise, returning 0..1023. */
static int noise(uint64_t seed, int32_t x, int32_t z, int32_t scale, uint64_t salt) {
    int32_t gx = og_floor_div(x, scale), gz = og_floor_div(z, scale);
    int32_t fx = og_floor_mod(x, scale), fz = og_floor_mod(z, scale);
    int32_t tx = (int32_t)((int64_t)fx * 1024 / scale);
    int32_t tz = (int32_t)((int64_t)fz * 1024 / scale);
    tx = tx * tx * (3072 - 2 * tx) / (1024 * 1024);
    tz = tz * tz * (3072 - 2 * tz) / (1024 * 1024);
    int a = (int)(cell_hash(seed, gx, gz, salt) & 1023);
    int b = (int)(cell_hash(seed, gx + 1, gz, salt) & 1023);
    int c = (int)(cell_hash(seed, gx, gz + 1, salt) & 1023);
    int d = (int)(cell_hash(seed, gx + 1, gz + 1, salt) & 1023);
    int ab = a + (b - a) * tx / 1024;
    int cd = c + (d - c) * tx / 1024;
    return ab + (cd - ab) * tz / 1024;
}

static int smooth_height(uint64_t seed, int32_t x, int32_t z) {
    int n = noise(seed, x, z, 128, 1) * 5 +
            noise(seed, x, z, 48, 2) * 2 +
            noise(seed, x, z, 16, 3);
    int h = (n / 8 - 300) * 48 / 724;
    /* Keep the initial settlement area relatively level. */
    int64_t ax = x < 0 ? -(int64_t)x : x;
    int64_t az = z < 0 ? -(int64_t)z : z;
    int64_t d = OG_MAX(ax, az);
    if (d < 40) {
        int flat = 8;
        if (d <= 20) return flat;
        h = flat + (int)((h - flat) * (d - 20) / 20);
    }
    return h;
}

int og_base_height(uint64_t seed, int32_t x, int32_t z) {
    return smooth_height(seed, x, z);
}

static void add_object(OgTerrain *t, int32_t x, int32_t z, uint8_t type, uint8_t variant) {
    if (t->object_count >= OG_CHUNK_OBJECTS || !og_coord_valid(x, z)) return;
    OgObject *o = &t->objects[t->object_count++];
    o->x = x; o->z = z;
    o->y = (int16_t)og_base_height(t->seed, x, z);
    o->type = type;
    o->variant = variant;
}

void og_generate_terrain(OgTerrain *t, uint64_t seed, int32_t cx, int32_t cz) {
    memset(t, 0, sizeof(*t));
    t->cx = cx; t->cz = cz; t->seed = seed;
    int32_t bx = cx * OG_CHUNK_SIZE, bz = cz * OG_CHUNK_SIZE;
    for (int z = 0; z <= OG_CHUNK_SIZE; z++)
        for (int x = 0; x <= OG_CHUNK_SIZE; x++)
            t->heights[z * (OG_CHUNK_SIZE + 1) + x] = (int16_t)og_base_height(seed, bx + x, bz + z);

    for (int z = 0; z < OG_CHUNK_SIZE; z++) {
        for (int x = 0; x < OG_CHUNK_SIZE; x++) {
            int32_t wx = bx + x, wz = bz + z;
            int h = t->heights[z * (OG_CHUNK_SIZE + 1) + x];
            uint8_t m = OG_MAT_GRASS;
            if (h <= 0) m = OG_MAT_SAND;
            else if (h >= 27) m = OG_MAT_SNOW;
            else if (h >= 21) m = OG_MAT_STONE;
            int rx = og_floor_mod(wx, 128), rz = og_floor_mod(wz, 128);
            if (h > 0 && (rx <= 1 || rz <= 1)) m = OG_MAT_ROAD;
            t->materials[z * OG_CHUNK_SIZE + x] = m;
        }
    }

    /* Settlement plots occur on a regular regional grid. */
    int32_t pcx = og_floor_mod(cx, 8), pcz = og_floor_mod(cz, 8);
    if ((pcx == 0 && pcz == 0) || (pcx == 1 && pcz == 0) || (pcx == 0 && pcz == 1)) {
        uint64_t h = cell_hash(seed, cx, cz, 77);
        int32_t hx = bx + 10, hz = bz + 10;
        if (og_base_height(seed, hx, hz) > 1) {
            add_object(t, hx, hz, OG_OBJ_HOUSE, (uint8_t)(h & 3));
            add_object(t, hx - 2, hz - 1, OG_OBJ_FURNITURE, (uint8_t)((h >> 3) & 3));
        }
    }

    for (int gz = 0; gz < 4; gz++) {
        for (int gx = 0; gx < 4; gx++) {
            uint64_t h = cell_hash(seed, bx + gx * 4, bz + gz * 4, 99);
            int32_t x = bx + gx * 4 + (int32_t)(h % 4);
            int32_t z = bz + gz * 4 + (int32_t)((h >> 4) % 4);
            int height = og_base_height(seed, x, z);
            if (height <= 0) continue;
            int rx = og_floor_mod(x, 128), rz = og_floor_mod(z, 128);
            if (rx <= 2 || rz <= 2 || rx >= 127 || rz >= 127) continue;
            bool settlement = (pcx == 0 && pcz == 0) || (pcx == 1 && pcz == 0) || (pcx == 0 && pcz == 1);
            int lx = x - bx, lz = z - bz;
            if (settlement && lx >= 5 && lx <= 15 && lz >= 5 && lz <= 15) continue;
            if (x >= -3 && x <= 3 && z >= -3 && z <= 3) continue;
            unsigned pick = (unsigned)((h >> 12) % 100);
            int forest = noise(seed, x, z, 64, 5);
            uint8_t variant = (uint8_t)((h >> 24) & 255);
            if (pick < (unsigned)(12 + forest / 32))
                add_object(t, x, z, OG_OBJ_TREE, variant);
            else if (pick < 52)
                add_object(t, x, z, OG_OBJ_GRASS, variant);
            else if (pick < 65)
                add_object(t, x, z, OG_OBJ_FLOWER, variant);
            else if (pick < 73)
                add_object(t, x, z, OG_OBJ_ROCK, variant);
        }
    }
}

static int vertex_height(const OgWorld *w, int32_t x, int32_t z) {
    const OgEdit *e = og_world_edit(w, OG_EDIT_TERRAIN, x, 0, z);
    return e ? e->height : og_base_height(w->seed, x, z);
}

double og_world_height(const OgWorld *w, double x, double z) {
    if (!isfinite(x) || !isfinite(z)) return 0;
    x = OG_CLAMP(x, -OG_WORLD_LIMIT, OG_WORLD_LIMIT);
    z = OG_CLAMP(z, -OG_WORLD_LIMIT, OG_WORLD_LIMIT);
    int32_t ix = (int32_t)floor(x), iz = (int32_t)floor(z);
    double fx = x - ix, fz = z - iz;
    double a = vertex_height(w, ix, iz);
    double b = vertex_height(w, ix + 1, iz);
    double c = vertex_height(w, ix, iz + 1);
    double d = vertex_height(w, ix + 1, iz + 1);
    /* Match the renderer's diagonal from (0,0) to (1,1). */
    if (fx >= fz) return a + (b - a) * fx + (d - b) * fz;
    return a + (d - c) * fx + (c - a) * fz;
}

OgVec3 og_world_spawn(const OgWorld *w) {
    OgVec3 p = {0.5, 0, 0.5};
    p.y = og_world_height(w, p.x, p.z);
    return p;
}

bool og_world_solid(const OgWorld *w, int32_t x, int32_t y, int32_t z) {
    const OgEdit *e = og_world_edit(w, OG_EDIT_BLOCK, x, y, z);
    return e && e->value != OG_MAT_AIR && e->value != OG_MAT_WATER;
}

bool og_terrain_encode(const OgTerrain *t, OgWriter *w) {
    og_put_i32(w, t->cx);
    og_put_i32(w, t->cz);
    og_put_u64(w, t->seed);
    for (int i = 0; i < (OG_CHUNK_SIZE + 1) * (OG_CHUNK_SIZE + 1); i++)
        og_put_u16(w, (uint16_t)t->heights[i]);
    og_put(w, t->materials, sizeof(t->materials));
    og_put_u16(w, t->object_count);
    for (int i = 0; i < t->object_count; i++) {
        const OgObject *o = &t->objects[i];
        og_put_i32(w, o->x); og_put_i32(w, o->z);
        og_put_u16(w, (uint16_t)o->y);
        og_put_u8(w, o->type); og_put_u8(w, o->variant);
    }
    return w->ok;
}

bool og_terrain_decode(OgTerrain *t, OgReader *r) {
    memset(t, 0, sizeof(*t));
    t->cx = og_get_i32(r);
    t->cz = og_get_i32(r);
    t->seed = og_get_u64(r);
    int lim = OG_WORLD_LIMIT / OG_CHUNK_SIZE + 1;
    if (t->cx < -lim || t->cx > lim || t->cz < -lim || t->cz > lim) return false;
    for (int i = 0; i < (OG_CHUNK_SIZE + 1) * (OG_CHUNK_SIZE + 1); i++) {
        uint16_t v = og_get_u16(r);
        memcpy(&t->heights[i], &v, 2);
        if (t->heights[i] < -256 || t->heights[i] > 512) return false;
    }
    og_get(r, t->materials, sizeof(t->materials));
    for (size_t i = 0; i < sizeof(t->materials); i++)
        if (t->materials[i] >= OG_MAT_COUNT) return false;
    t->object_count = og_get_u16(r);
    if (t->object_count > OG_CHUNK_OBJECTS) return false;
    for (int i = 0; i < t->object_count; i++) {
        OgObject *o = &t->objects[i];
        o->x = og_get_i32(r); o->z = og_get_i32(r);
        uint16_t y = og_get_u16(r);
        memcpy(&o->y, &y, 2);
        o->type = og_get_u8(r);
        o->variant = og_get_u8(r);
        if (!og_coord_valid(o->x, o->z) || o->type < OG_OBJ_TREE || o->type > OG_OBJ_FURNITURE ||
            og_floor_div(o->x, OG_CHUNK_SIZE) != t->cx ||
            og_floor_div(o->z, OG_CHUNK_SIZE) != t->cz) return false;
    }
    return r->ok;
}

void og_terrain_hash(const OgTerrain *t, uint8_t out[32]) {
    OgWriter w;
    og_writer_init(&w, 8192);
    if (og_terrain_encode(t, &w)) og_hash(out, w.data, w.len);
    else memset(out, 0, 32);
    og_writer_free(&w);
}
