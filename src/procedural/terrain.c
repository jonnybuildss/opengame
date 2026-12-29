#include "og/world.h"
#include "og/building.h"
#include "og/city.h"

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

/* 0 temperate, 1 snow, 2 desert, 3 forest, 4 lakes, 5 highlands. */
static int biome(double x, double z) {
    static const uint8_t b[OG_COUNTRIES] = {0, 1, 4, 2, 3, 0, 4, 5, 2};
    return b[og_country_at(x, z)];
}

int og_base_height(uint64_t seed, int32_t x, int32_t z) {
    int64_t ax = llabs((int64_t)x - (int64_t)og_city_center_axis(x));
    int64_t az = llabs((int64_t)z - (int64_t)og_city_center_axis(z));
    int64_t d = OG_MAX(ax, az);
    int edge = OG_CITY_EDGE + 14;
    if (d <= edge) return OG_CITY_GROUND;
    int n = noise(seed, x, z, 128, 1) * 5 + noise(seed, x, z, 48, 2) * 2;
    int h = 4 + n * 18 / (7 * 1023);
    int bio = biome(x, z);
    /* Fade regional relief in from the country border. */
    int64_t inner = OG_MAX((int64_t)0, (int64_t)(OG_COUNTRY_SIZE / 2) - d);
    int fade = (int)OG_MIN(inner, (int64_t)200);
    if (bio == 5) h += noise(seed, x, z, 256, 11) * 30 / 1023 * fade / 200;
    if (bio == 1) h += noise(seed, x, z, 256, 12) * 20 / 1023 * fade / 200;
    if (bio == 4) h -= noise(seed, x, z, 192, 13) * 14 / 1023 * fade / 200;
    if (bio == 2) h = 4 + (h - 4) * (200 - fade / 2) / 200;
    /* Distant wilderness rises into hills and mountains. */
    int64_t far = OG_MAX(llabs((int64_t)x), llabs((int64_t)z)) - (OG_COUNTRY_SIZE * 3 / 2);
    if (far > 0) {
        int ridge = noise(seed, x, z, 512, 7);
        int lift = (int)OG_MIN(far, (int64_t)1500) * ridge / (1500 * 8);
        h += lift;
    }
    OgSite site;
    if (og_site_near(x, z, 32, &site)) {
        double sd = OG_MAX(fabs(x - site.x), fabs(z - site.z)) - site.half;
        if (sd <= 0) return OG_CITY_GROUND;
        h = OG_CITY_GROUND + (int)((h - OG_CITY_GROUND) * sd / 32);
    }
    /* Gentle countryside, with level ground along the two outgoing avenues. */
    int64_t road = OG_MIN(ax, az);
    if (road < 24) {
        if (road <= 6) h = OG_CITY_GROUND;
        else h = OG_CITY_GROUND + (int)((h - OG_CITY_GROUND) * (road - 6) / 18);
    }
    if (d < edge + 64)
        h = OG_CITY_GROUND + (int)((h - OG_CITY_GROUND) * (d - edge) / 64);
    return h;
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
            uint8_t m = OG_MAT_GRASS;
            double px = wx + .5, pz = wz + .5;
            if (og_city_contains(px, pz)) {
                double rx = fabs(og_city_road_offset(px)), rz = fabs(og_city_road_offset(pz));
                if (rx < OG_ROAD_HALF || rz < OG_ROAD_HALF) m = OG_MAT_ROAD;
                else if (rx < OG_SIDEWALK_OUTER || rz < OG_SIDEWALK_OUTER) m = OG_MAT_STONE;
                else if (!og_city_park(seed, og_floor_div(wx, 80), og_floor_div(wz, 80))) m = OG_MAT_STONE;
            } else if (og_city_country_road(px, pz)) m = OG_MAT_ROAD;
            else if (t->heights[z * (OG_CHUNK_SIZE + 1) + x] > 70) m = OG_MAT_SNOW;
            else if (t->heights[z * (OG_CHUNK_SIZE + 1) + x] > 40) m = OG_MAT_STONE;
            else {
                int bio = biome(px, pz);
                int hh = t->heights[z * (OG_CHUNK_SIZE + 1) + x];
                if (bio == 1) m = OG_MAT_SNOW;
                else if (bio == 2) m = OG_MAT_SAND;
                else if (hh < 2) m = OG_MAT_SAND;
            }
            t->materials[z * OG_CHUNK_SIZE + x] = m;
        }
    }

    for (int gz = 0; gz < 4; gz++) {
        for (int gx = 0; gx < 4; gx++) {
            uint64_t h = cell_hash(seed, bx + gx * 4, bz + gz * 4, 99);
            int32_t x = bx + gx * 4 + (int32_t)(h % 4);
            int32_t z = bz + gz * 4 + (int32_t)((h >> 4) % 4);
            double px = x + .5, pz = z + .5;
            double lx = fabs(px - og_city_center_axis(px)), lz = fabs(pz - og_city_center_axis(pz));
            if (lx < OG_CITY_EDGE + 17 && lz < OG_CITY_EDGE + 17) continue;
            if (lx < 6 || lz < 6) continue;
            if (og_site_near(px, pz, 4, NULL)) continue;
            unsigned pick = (unsigned)((h >> 12) % 100);
            int forest = noise(seed, x, z, 64, 5);
            uint8_t variant = (uint8_t)((h >> 24) & 255);
            int bio = biome(px, pz);
            if (og_base_height(seed, x, z) < 1) continue;
            if (bio == 2) {
                if (pick < 3) add_object(t, x, z, OG_OBJ_ROCK, variant);
                else if (pick < 4) add_object(t, x, z, OG_OBJ_TREE, variant);
                continue;
            }
            if (bio == 3 && pick < 60) { add_object(t, x, z, OG_OBJ_TREE, variant); continue; }
            if (bio == 1) {
                if (pick < 8) add_object(t, x, z, OG_OBJ_TREE, variant);
                else if (pick < 11) add_object(t, x, z, OG_OBJ_ROCK, variant);
                continue;
            }
            if (pick < (unsigned)(10 + forest / 40))
                add_object(t, x, z, OG_OBJ_TREE, variant);
            else if (pick < 45)
                add_object(t, x, z, OG_OBJ_GRASS, variant);
            else if (pick < 53)
                add_object(t, x, z, OG_OBJ_FLOWER, variant);
            else if (pick < 56)
                add_object(t, x, z, OG_OBJ_ROCK, variant);
        }
    }
}
static int vertex_height(const OgWorld *w, int32_t x, int32_t z) {
    const OgEdit *e = w->edit_count ? og_world_edit(w, OG_EDIT_TERRAIN, x, 0, z) : NULL;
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
    OgVec3 p = {12.4, 0, 18.0};
    p.y = og_world_height(w, p.x, p.z);
    return p;
}

bool og_world_solid(const OgWorld *w, int32_t x, int32_t y, int32_t z) {
    const OgEdit *e = og_world_edit(w, OG_EDIT_BLOCK, x, y, z);
    if (e && e->value != OG_MAT_AIR && e->value != OG_MAT_WATER) return true;
    const OgEdit *b = og_world_edit(w, OG_EDIT_BUILD, x, y, z);
    return og_build_block_solid(b);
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
