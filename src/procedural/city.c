#include "og/city.h"
#include "og/physics.h"
#include "og/civ.h"

#define CPI 3.14159265358979323846

uint64_t og_city_hash(uint64_t seed, int32_t x, int32_t z, uint64_t salt) {
    uint64_t a = ((uint64_t)(uint32_t)x << 32) | (uint32_t)z;
    return og_mix64(og_mix64(seed ^ salt) ^ og_mix64(a + salt));
}

static const int8_t country_grid[OG_COUNTRIES][2] = {
    {0, 0}, {1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, 1}, {-1, -1}, {1, -1}
};

void og_country_center(int country, double *x, double *z) {
    country = OG_CLAMP(country, 0, OG_COUNTRIES - 1);
    *x = (double)country_grid[country][0] * OG_COUNTRY_SIZE;
    *z = (double)country_grid[country][1] * OG_COUNTRY_SIZE;
}

int og_country_at(double x, double z) {
    double gx = floor((x + OG_COUNTRY_SIZE * .5) / OG_COUNTRY_SIZE);
    double gz = floor((z + OG_COUNTRY_SIZE * .5) / OG_COUNTRY_SIZE);
    int ix = (int)OG_CLAMP(gx, -1.0, 1.0), iz = (int)OG_CLAMP(gz, -1.0, 1.0);
    for (int i = 0; i < OG_COUNTRIES; i++)
        if (country_grid[i][0] == ix && country_grid[i][1] == iz) return i;
    return 0;
}

int32_t og_city_origin(int32_t block) {
    /* Any number is allowed here: damaged worlds are checked with this function, too. */
    if (block < -OG_COUNTRY_BLOCKS / 2) return -OG_COUNTRY_BLOCKS;
    return block < OG_COUNTRY_BLOCKS - OG_COUNTRY_BLOCKS / 2 ? 0 : OG_COUNTRY_BLOCKS;
}

double og_city_center_axis(double c) {
    double g = floor((c + OG_COUNTRY_SIZE * .5) / OG_COUNTRY_SIZE);
    return OG_CLAMP(g, -1.0, 1.0) * OG_COUNTRY_SIZE;
}

bool og_city_block(int32_t bx, int32_t bz) {
    bx -= og_city_origin(bx);
    bz -= og_city_origin(bz);
    return bx >= OG_CITY_MIN && bx <= OG_CITY_MAX && bz >= OG_CITY_MIN && bz <= OG_CITY_MAX;
}

bool og_city_intersection(int32_t ix, int32_t iz) {
    ix -= og_city_origin(ix);
    iz -= og_city_origin(iz);
    return ix >= OG_CITY_MIN && ix <= OG_CITY_MAX + 1 && iz >= OG_CITY_MIN && iz <= OG_CITY_MAX + 1;
}

void og_site(int country, int kind, OgSite *s) {
    static const double offsets[OG_SITE_COUNT][2] = {
        {520, 300}, {-520, 320}, {300, -540}, {-320, -540}, {560, -300}
    };
    double cx, cz;
    og_country_center(country, &cx, &cz);
    kind = OG_CLAMP(kind, 0, OG_SITE_COUNT - 1);
    s->country = country;
    s->kind = kind;
    s->x = cx + offsets[kind][0];
    s->z = cz + offsets[kind][1];
    s->half = kind == OG_SITE_STADIUM ? 48.0f : 36.0f;
}

bool og_site_near(double x, double z, double margin, OgSite *out) {
    int c = og_country_at(x, z);
    for (int k = 0; k < OG_SITE_COUNT; k++) {
        OgSite s;
        og_site(c, k, &s);
        if (fabs(x - s.x) <= s.half + margin && fabs(z - s.z) <= s.half + margin) {
            if (out) *out = s;
            return true;
        }
    }
    return false;
}

const char *og_site_name(int kind) {
    static const char *const names[OG_SITE_COUNT] = {"Farm", "Mine", "Factory", "Stadium", "Military base"};
    return kind >= 0 && kind < OG_SITE_COUNT ? names[kind] : "Site";
}

bool og_city_park(uint64_t seed, int32_t bx, int32_t bz) {
    if (!og_city_block(bx, bz)) return false;
    int32_t lx = bx - og_city_origin(bx), lz = bz - og_city_origin(bz);
    if ((lx == 1 && lz == 0) || (lx == -2 && lz == 1) || (lx == 2 && lz == -3) ||
        (lx == -3 && lz == -2) || (lx == 0 && lz == 3) || (lx == 3 && lz == 2)) return true;
    if (abs(lx) <= 1 && abs(lz) <= 1) return false;
    return og_city_hash(seed, bx, bz, 11) % 13 == 0;
}

bool og_city_contains(double x, double z) {
    double e = OG_CITY_EDGE + OG_SIDEWALK_OUTER;
    x -= og_city_center_axis(x);
    z -= og_city_center_axis(z);
    return x >= -e && x <= e && z >= -e && z <= e;
}

double og_city_local(double c) {
    return c - floor(c / OG_CITY_BLOCK) * OG_CITY_BLOCK;
}

double og_city_road_offset(double c) {
    double l = og_city_local(c);
    return l > OG_CITY_BLOCK * .5 ? l - OG_CITY_BLOCK : l;
}

bool og_city_country_road(double x, double z) {
    /* The two central avenues continue into the surrounding countryside. */
    return fabs(x - og_city_center_axis(x)) < 4.0 || fabs(z - og_city_center_axis(z)) < 4.0;
}

float og_city_inward_yaw(const OgBuilding *b) {
    return (float)(b->facing * CPI * .5);
}

OgVec3 og_city_point(const OgBuilding *b, double u, double v) {
    OgVec3 p = {b->x, OG_CITY_GROUND, b->z};
    switch (b->facing & 3) {
    case 0: p.x += u; p.z += v; break;
    case 1: p.x += v; p.z -= u; break;
    case 2: p.x -= u; p.z -= v; break;
    default: p.x -= v; p.z += u; break;
    }
    return p;
}

void og_city_local_point(const OgBuilding *b, double x, double z, double *u, double *v) {
    double dx = x - b->x, dz = z - b->z;
    switch (b->facing & 3) {
    case 0: *u = dx; *v = dz; break;
    case 1: *u = -dz; *v = dx; break;
    case 2: *u = -dx; *v = -dz; break;
    default: *u = dz; *v = -dx; break;
    }
}

bool og_city_building(uint64_t seed, int32_t bx, int32_t bz, int slot, OgBuilding *b) {
    if (slot < 0 || slot > 3 || !og_city_block(bx, bz) || og_city_park(seed, bx, bz)) return false;
    memset(b, 0, sizeof(*b));
    uint64_t h = og_city_hash(seed, bx * 4 + slot, bz, 101);
    int qx = slot & 1, qz = slot >> 1;
    b->bx = bx; b->bz = bz; b->slot = slot; b->hash = h;

    unsigned pick = (unsigned)(h % 100);
    int center = OG_MAX(abs((bx - og_city_origin(bx)) * 2 + 1), abs((bz - og_city_origin(bz)) * 2 + 1));
    if (pick < 30) b->type = OG_BLD_APARTMENT;
    else if (pick < (center <= 3 ? 58u : 43u)) b->type = OG_BLD_OFFICE;
    else if (pick < 72) b->type = OG_BLD_SHOP;
    else if (pick < 86) b->type = OG_BLD_CAFE;
    else b->type = OG_BLD_RESTAURANT;

    /* Guarantee a varied, useful neighborhood around the starting point. */
    bool fixed = true;
    int facing = 0;
    if (bx == 0 && bz == 0 && slot == 0) { b->type = OG_BLD_CAFE; facing = 1; }
    else if (bx == 0 && bz == 0 && slot == 2) { b->type = OG_BLD_SHOP; facing = 1; }
    else if (bx == 0 && bz == 0 && slot == 1) { b->type = OG_BLD_OFFICE; facing = 0; }
    else if (bx == 0 && bz == 0 && slot == 3) { b->type = OG_BLD_APARTMENT; facing = 3; }
    else if (bx == -1 && bz == 0 && slot == 1) { b->type = OG_BLD_RESTAURANT; facing = 3; }
    else if (bx == -1 && bz == 0 && slot == 3) { b->type = OG_BLD_OFFICE; facing = 3; }
    else if (bx == 0 && bz == -1 && slot == 2) { b->type = OG_BLD_APARTMENT; facing = 2; }
    else if (bx == -1 && bz == -1 && slot == 3) { b->type = OG_BLD_OFFICE; facing = 2; }
    else fixed = false;

    if (!fixed) {
        bool along_x = ((qx + qz + (int)((h >> 8) & 1)) & 1) == 0;
        if (along_x) facing = qx == 0 ? 1 : 3;
        else facing = qz == 0 ? 0 : 2;
    }
    b->facing = facing;

    double lot = 24.5;
    double x0 = (double)bx * OG_CITY_BLOCK + (qx ? 41.0 : 14.5);
    double z0 = (double)bz * OG_CITY_BLOCK + (qz ? 41.0 : 14.5);
    float vary = (float)((h >> 12) % 5) * .5f;
    float vary2 = (float)((h >> 16) % 5) * .5f;
    b->width = (float)lot - vary;
    b->depth = (float)lot - 1.0f - vary2;
    if (b->type == OG_BLD_OFFICE) {
        b->width = (float)lot - vary * .6f;
        b->depth = (float)lot - 1.0f - vary2 * .5f;
    }

    switch (b->type) {
    case OG_BLD_APARTMENT: b->floors = 4 + (int)((h >> 20) % 5); break;
    case OG_BLD_OFFICE:
        b->floors = (center <= 3 ? 11 : 7) + (int)((h >> 20) % (center <= 3 ? 10 : 6));
        break;
    case OG_BLD_SHOP: b->floors = 2 + (int)((h >> 20) % 3); break;
    case OG_BLD_CAFE: b->floors = 2 + (int)((h >> 20) % 3); break;
    default: b->floors = 2 + (int)((h >> 20) % 4); break;
    }
    if (bx == -1 && bz == 0 && slot == 3) b->floors = 18;
    if (bx == 0 && bz == 0 && slot == 1) b->floors = 15;
    b->height = 4.2f + (float)(b->floors - 1) * 3.2f;
    b->enterable = b->type >= OG_BLD_SHOP || (b->type == OG_BLD_APARTMENT && ((h >> 28) % 3) == 0);

    double cx = x0 + lot * .5, cz = z0 + lot * .5;
    switch (facing) {
    case 0: b->x = cx; b->z = z0; break;
    case 1: b->x = x0; b->z = cz; break;
    case 2: b->x = cx; b->z = z0 + lot; break;
    default: b->x = x0 + lot; b->z = cz; break;
    }

    static const char *const apartments[] = {"Linden Apartments", "Harbor Residences", "Cedar Court", "Westbridge Apartments"};
    static const char *const offices[] = {"Meridian Tower", "Northline Offices", "Summit Center", "Union Square Tower"};
    static const char *const shops[] = {"Daily Market", "Corner Grocer", "Fresh Basket", "Neighborhood Store"};
    static const char *const cafes[] = {"Morning Cup Cafe", "Blue Door Cafe", "Juniper Cafe", "Sidewalk Coffee"};
    static const char *const restaurants[] = {"Olive Table", "Red Lantern Kitchen", "Garden Bistro", "Copper Pot"};
    unsigned n = (unsigned)((h >> 32) % 4);
    switch (b->type) {
    case OG_BLD_APARTMENT: b->name = apartments[n]; break;
    case OG_BLD_OFFICE: b->name = offices[n]; break;
    case OG_BLD_SHOP: b->name = shops[n]; break;
    case OG_BLD_CAFE: b->name = cafes[n]; break;
    default: b->name = restaurants[n]; break;
    }
    return true;
}

bool og_city_business(const OgBuilding *b) {
    return b->type == OG_BLD_SHOP || b->type == OG_BLD_CAFE || b->type == OG_BLD_RESTAURANT;
}

OgVec3 og_city_shopkeeper(const OgBuilding *b) {
    return og_city_point(b, 0, 9.0);
}

bool og_city_inside(const OgBuilding *b, OgVec3 p) {
    double u, v;
    og_city_local_point(b, p.x, p.z, &u, &v);
    return fabs(u) < b->width * .5 && v > 0 && v < b->depth &&
           p.y < OG_CITY_GROUND + b->height;
}

static OgAABB local_box(const OgBuilding *b, double u0, double v0, double u1, double v1,
                        double y0, double y1) {
    OgVec3 a = og_city_point(b, u0, v0), c = og_city_point(b, u1, v1);
    OgAABB r = {{OG_MIN(a.x, c.x), OG_CITY_GROUND + y0, OG_MIN(a.z, c.z)},
                {OG_MAX(a.x, c.x), OG_CITY_GROUND + y1, OG_MAX(a.z, c.z)}};
    return r;
}

int og_city_building_boxes(const OgBuilding *b, OgAABB out[OG_CITY_BOXES]) {
    double w = b->width * .5, d = b->depth, h = b->height;
    int n = 0;
    if (!b->enterable) {
        out[n++] = local_box(b, -w, 0, w, d, 0, h);
        return n;
    }
    const double t = .3;
    out[n++] = local_box(b, -w, 0, -w + t, d, 0, 4.0);
    out[n++] = local_box(b, w - t, 0, w, d, 0, 4.0);
    out[n++] = local_box(b, -w, d - t, w, d, 0, 4.0);
    out[n++] = local_box(b, -w, 0, -1.6, t, 0, 4.0);
    out[n++] = local_box(b, 1.6, 0, w, t, 0, 4.0);
    out[n++] = local_box(b, -1.6, 0, 1.6, t, 2.9, 4.0);
    out[n++] = local_box(b, -w, 0, w, d, 4.0, h);
    if (og_city_business(b)) {
        out[n++] = local_box(b, -3.5, 7.6, 3.5, 8.4, 0, 1.1); /* counter */
        out[n++] = local_box(b, -3.5, 10.4, 3.5, 11.0, 0, 2.2); /* back bar */
    } else {
        out[n++] = local_box(b, -7.5, 5.0, -4.5, 6.0, 0, .85); /* sofa */
        out[n++] = local_box(b, 4.5, 5.0, 7.5, 6.0, 0, .85);
    }
    for (int side = -1; side <= 1; side += 2) {
        for (int row = 0; row < 2; row++) {
            double u = side * 6.8, v = 3.5 + row * 5.5;
            if (b->type == OG_BLD_SHOP)
                out[n++] = local_box(b, u - .55, v - 1.6, u + .55, v + 1.6, 0, 1.8);
            else if (b->type != OG_BLD_APARTMENT || row == 1)
                out[n++] = local_box(b, u - .8, v - .8, u + .8, v + .8, 0, .78);
        }
    }
    out[n++] = local_box(b, -w + .3, d - 1.2, -w + 3.0, d - .3, 0, 1.0);
    out[n++] = local_box(b, w - 3.0, d - 1.2, w - .3, d - .3, 0, 1.0);
    return n;
}

static void prop(OgCityProp *out, int *n, double x, double z, float yaw, uint8_t type, uint8_t variant) {
    if (*n >= OG_CITY_PROPS) return;
    out[*n] = (OgCityProp){x, z, yaw, type, variant};
    (*n)++;
}

int og_city_props(uint64_t seed, int32_t bx, int32_t bz, OgCityProp out[OG_CITY_PROPS]) {
    int n = 0;
    if (!og_city_block(bx, bz)) return 0;
    double X = (double)bx * OG_CITY_BLOCK, Z = (double)bz * OG_CITY_BLOCK;
    uint64_t h = og_city_hash(seed, bx, bz, 303);
    for (int side = 0; side < 4; side++) {
        for (int k = 0; k < 6; k++) {
            double along = 20.0 + k * 8.8;
            uint8_t type;
            double inset = 10.85;
            if (k == 0 || k == 3) type = OG_PROP_LAMP;
            else if (k == 2) type = OG_PROP_BENCH;
            else type = OG_PROP_TREE;
            if (type == OG_PROP_BENCH) inset = 11.0;
            double x, z;
            float yaw;
            /* yaw points from the curb toward the road. */
            switch (side) {
            case 0: x = X + inset; z = Z + along; yaw = (float)(-CPI * .5); break;
            case 1: x = X + 80 - inset; z = Z + along; yaw = (float)(CPI * .5); break;
            case 2: x = X + along; z = Z + inset; yaw = (float)CPI; break;
            default: x = X + along; z = Z + 80 - inset; yaw = 0; break;
            }
            uint64_t q = og_mix64(h + (uint64_t)(side * 16 + k));
            prop(out, &n, x, z, yaw, type, (uint8_t)q);
        }
        double along = 40.0;
        double x, z;
        switch (side) {
        case 0: x = X + 10.8; z = Z + along; break;
        case 1: x = X + 69.2; z = Z + along; break;
        case 2: x = X + along; z = Z + 10.8; break;
        default: x = X + along; z = Z + 69.2; break;
        }
        prop(out, &n, x, z, 0, OG_PROP_BIN, (uint8_t)side);
    }
    /* Signals at opposite corners; each faces approaching traffic. */
    prop(out, &n, X + 10.8, Z + 10.8, 0, OG_PROP_SIGNAL, 0);
    prop(out, &n, X + 69.2, Z + 69.2, (float)CPI, OG_PROP_SIGNAL, 1);
    prop(out, &n, X + 13.0, Z + 12.8, 0, OG_PROP_PLANTER, (uint8_t)(h >> 8));
    prop(out, &n, X + 67.0, Z + 67.2, 0, OG_PROP_PLANTER, (uint8_t)(h >> 16));

    if (og_city_park(seed, bx, bz)) {
        for (int i = 0; i < 5; i++) {
            for (int j = 0; j < 5; j++) {
                if (i == 2 || j == 2) continue;
                uint64_t q = og_mix64(h + (uint64_t)(100 + i * 5 + j));
                double x = X + 19 + i * 10.5 + (double)(q % 3) - 1;
                double z = Z + 19 + j * 10.5 + (double)((q >> 4) % 3) - 1;
                prop(out, &n, x, z, 0, OG_PROP_TREE, (uint8_t)(q >> 8));
            }
        }
        for (int k = 0; k < 4; k++) {
            double off = k < 2 ? 25.0 : 55.0;
            double s = (k & 1) ? 1 : -1;
            prop(out, &n, X + 40 + s * 2.6, Z + off, (float)(s > 0 ? -CPI * .5 : CPI * .5),
                 OG_PROP_BENCH, 0);
            prop(out, &n, X + off, Z + 40 + s * 2.6, (float)(s > 0 ? CPI : 0), OG_PROP_BENCH, 0);
        }
    }
    return n;
}

bool og_city_prop_box(const OgCityProp *p, OgAABB *out) {
    double rx = .2, rz = .2, h = 1;
    switch (p->type) {
    case OG_PROP_TREE: rx = rz = .24; h = 3.5; break;
    case OG_PROP_LAMP: rx = rz = .13; h = 6.5; break;
    case OG_PROP_SIGNAL: rx = rz = .14; h = 4.0; break;
    case OG_PROP_BENCH:
        if (fabsf(sinf(p->yaw)) > .5f) { rx = .32; rz = .95; }
        else { rx = .95; rz = .32; }
        h = .9;
        break;
    case OG_PROP_PLANTER: rx = rz = .75; h = .65; break;
    case OG_PROP_BIN: rx = rz = .28; h = 1.0; break;
    default: return false;
    }
    *out = (OgAABB){{p->x - rx, OG_CITY_GROUND, p->z - rz},
                    {p->x + rx, OG_CITY_GROUND + h, p->z + rz}};
    return true;
}

static bool overlaps(OgAABB a, OgAABB b) {
    return a.max.x >= b.min.x && a.min.x <= b.max.x &&
           a.max.y >= b.min.y && a.min.y <= b.max.y &&
           a.max.z >= b.min.z && a.min.z <= b.max.z;
}

/* Cache collision geometry for recently visited blocks. */
typedef struct {
    bool valid;
    uint64_t seed;
    int32_t bx, bz;
    int count;
    OgAABB boxes[4 * OG_CITY_BOXES + OG_CITY_PROPS + 1];
} BlockCollision;

#if defined(_MSC_VER)
static __declspec(thread) BlockCollision block_cache[4];
#else
static _Thread_local BlockCollision block_cache[4];
#endif

static const BlockCollision *block_collision(uint64_t seed, int32_t bx, int32_t bz) {
    for (int i = 0; i < 4; i++) {
        BlockCollision *c = &block_cache[i];
        if (c->valid && c->seed == seed && c->bx == bx && c->bz == bz) return c;
    }
    unsigned index = (unsigned)(((uint32_t)bx & 1u) | (((uint32_t)bz & 1u) << 1));
    BlockCollision *c = &block_cache[index];
    c->valid = true; c->seed = seed; c->bx = bx; c->bz = bz; c->count = 0;
    for (int s = 0; s < 4; s++) {
        OgBuilding b;
        if (!og_city_building(seed, bx, bz, s, &b)) continue;
        c->count += og_city_building_boxes(&b, &c->boxes[c->count]);
    }
    OgCityProp props[OG_CITY_PROPS];
    int n = og_city_props(seed, bx, bz, props);
    for (int i = 0; i < n; i++) {
        OgAABB b;
        if (og_city_prop_box(&props[i], &b)) c->boxes[c->count++] = b;
    }
    if (og_city_park(seed, bx, bz)) {
        double cx = (double)bx * 80 + 40, cz = (double)bz * 80 + 40;
        c->boxes[c->count++] = (OgAABB){{cx - 4, OG_CITY_GROUND, cz - 4},
                                      {cx + 4, OG_CITY_GROUND + .8, cz + 4}};
    }
    return c;
}

int og_site_boxes(const OgSite *s, OgAABB out[OG_SITE_BOXES]) {
    static const float layout[OG_SITE_COUNT][OG_SITE_BOXES][5] = {
        /* x0, z0, x1, z1, height */
        {{-34, -34, -20, -22, 8}, {22, -34, 28, -28, 14}, {22, 22, 34, 34, 5}},
        {{-30, -30, -12, -14, 10}, {10, 10, 28, 26, 7}, {-6, -6, 6, 6, 18}},
        {{-30, -20, 10, 20, 12}, {14, -20, 30, 0, 9}, {16, 8, 20, 12, 30}, {24, 8, 28, 12, 26}},
        {{-40, -40, 40, -26, 9}, {-40, 26, 40, 40, 9}, {-46, -24, -36, 24, 7}, {36, -24, 46, 24, 7}},
        {{-34, -34, 34, -33, 4}, {-34, 33, 34, 34, 4}, {-34, -33, -33, 33, 4},
         {33, -33, 34, -6, 4}, {33, 6, 34, 33, 4}, {-26, -26, -8, -14, 5}, {-26, 14, -8, 26, 5},
         {8, -24, 24, -12, 6}, {8, 12, 24, 24, 6}, {-3, -3, 3, 3, 12}}
    };
    int n = 0;
    for (int i = 0; i < OG_SITE_BOXES; i++) {
        const float *b = layout[s->kind][i];
        if (b[4] <= 0) break;
        out[n++] = (OgAABB){{s->x + b[0], OG_CITY_GROUND, s->z + b[1]},
                            {s->x + b[2], OG_CITY_GROUND + b[4], s->z + b[3]}};
    }
    return n;
}

void og_city_visit(const OgWorld *w, OgAABB q, OgCityVisitor visit, void *user) {
    if (w->civ && w->civ->rng) {
        for (int i = 0; i < CIV_BUILDS; i++) {
            const CivBuild *b = &w->civ->builds[i];
            if (!b->active) continue;
            double h = og_civ_build_half(b->kind);
            if (q.max.x < b->x - h || q.min.x > b->x + h || q.max.z < b->z - h || q.min.z > b->z + h) continue;
            double y = og_world_height(w, b->x, b->z);
            OgAABB box = {{b->x - h, y - 2, b->z - h}, {b->x + h, y + og_civ_build_height(b->kind), b->z + h}};
            if (overlaps(box, q) && !visit(user, box)) return;
        }
    }
    OgSite site;
    if (og_site_near((q.min.x + q.max.x) * .5, (q.min.z + q.max.z) * .5,
                     OG_MAX(q.max.x - q.min.x, q.max.z - q.min.z) * .5 + 1, &site)) {
        OgAABB boxes[OG_SITE_BOXES];
        int n = og_site_boxes(&site, boxes);
        for (int i = 0; i < n; i++)
            if (overlaps(boxes[i], q) && !visit(user, boxes[i])) return;
    }
    double limit = OG_COUNTRY_SIZE + OG_CITY_EDGE + 20;
    if (q.max.x < -limit || q.min.x > limit || q.max.z < -limit || q.min.z > limit) return;
    int32_t x0 = (int32_t)floor(OG_MAX(q.min.x, -limit) / OG_CITY_BLOCK);
    int32_t x1 = (int32_t)floor(OG_MIN(q.max.x, limit) / OG_CITY_BLOCK);
    int32_t z0 = (int32_t)floor(OG_MAX(q.min.z, -limit) / OG_CITY_BLOCK);
    int32_t z1 = (int32_t)floor(OG_MIN(q.max.z, limit) / OG_CITY_BLOCK);
    for (int32_t bx = x0; bx <= x1; bx++) {
        for (int32_t bz = z0; bz <= z1; bz++) {
            if (!og_city_block(bx, bz)) continue;
            const BlockCollision *c = block_collision(w->seed, bx, bz);
            for (int i = 0; i < c->count; i++)
                if (overlaps(c->boxes[i], q) && !visit(user, c->boxes[i])) return;
        }
    }
}
bool og_city_parked_car(uint64_t seed, int32_t bx, int32_t bz, int slot, OgCar *c) {
    if (!og_city_block(bx, bz) || slot < 0 || slot > 3) return false;
    uint64_t h = og_city_hash(seed, bx * 4 + slot, bz, 707);
    bool start = bx == 0 && bz == 0 && slot == 0;
    if (!start && h % 4 == 0) return false;
    memset(c, 0, sizeof(*c));
    double X = (double)bx * 80, Z = (double)bz * 80;
    c->bx = bx; c->bz = bz; c->slot = slot;
    c->position.y = OG_CITY_GROUND;
    c->color = (uint8_t)((h >> 8) % 8);
    c->owner = -1;
    switch (slot) {
    case 0: c->position.x = X + 8.7; c->position.z = Z + 23; c->yaw = (float)CPI; break;
    case 1: c->position.x = X + 71.3; c->position.z = Z + 54; c->yaw = 0; break;
    case 2: c->position.x = X + 54; c->position.z = Z + 8.7; c->yaw = (float)(-CPI * .5); break;
    default: c->position.x = X + 25; c->position.z = Z + 71.3; c->yaw = (float)(CPI * .5); break;
    }
    if (start) c->color = 0;
    return true;
}

bool og_city_car(const OgWorld *w, int32_t bx, int32_t bz, int slot, OgCar *out) {
    if (!og_city_parked_car(w->seed, bx, bz, slot, out)) return false;
    for (int i = 0; i < w->member_count; i++) {
        const OgMember *m = &w->members[i];
        const OgLife *l = &m->life;
        if (l->has_car && l->car_x == bx && l->car_z == bz && l->car_slot == slot) {
            out->owner = i;
            out->driving = l->driving != 0;
            if (l->driving) {
                out->position = (OgVec3){m->x, m->y, m->z};
                out->yaw = m->yaw;
            } else {
                out->position = (OgVec3){l->park_x, l->park_y, l->park_z};
                out->yaw = l->park_yaw;
            }
            return true;
        }
    }
    return true;
}

bool og_city_nearest_car(const OgWorld *w, OgVec3 p, double range, int member, OgCar *out) {
    bool found = false;
    double best = range;
    int32_t bx = (int32_t)floor(p.x / 80), bz = (int32_t)floor(p.z / 80);
    for (int dz = -1; dz <= 1; dz++) {
        for (int dx = -1; dx <= 1; dx++) {
            for (int s = 0; s < 4; s++) {
                OgCar c;
                if (!og_city_car(w, bx + dx, bz + dz, s, &c)) continue;
                if (c.driving && c.owner != member) continue;
                double d = hypot(c.position.x - p.x, c.position.z - p.z);
                if (d <= best && fabs(c.position.y - p.y) < 2.5) {
                    best = d; *out = c; found = true;
                }
            }
        }
    }
    /* Cars left elsewhere by players. */
    for (int i = 0; i < w->member_count; i++) {
        const OgLife *l = &w->members[i].life;
        if (!l->has_car) continue;
        OgCar c;
        if (!og_city_car(w, l->car_x, l->car_z, l->car_slot, &c)) continue;
        if (c.driving && c.owner != member) continue;
        double d = hypot(c.position.x - p.x, c.position.z - p.z);
        if (d <= best && fabs(c.position.y - p.y) < 2.5) {
            best = d; *out = c; found = true;
        }
    }
    return found;
}

typedef struct {
    OgVec3 p;
    double fx, fz;
    bool hit;
} CarQuery;

static bool car_overlap(OgVec3 p, double fx, double fz, double half_w, double half_l, OgAABB b) {
    if (b.max.y <= p.y + .3 || b.min.y >= p.y + 1.45) return false;
    double cx = (b.min.x + b.max.x) * .5 - p.x;
    double cz = (b.min.z + b.max.z) * .5 - p.z;
    double ex = (b.max.x - b.min.x) * .5, ez = (b.max.z - b.min.z) * .5;
    double rx = -fz, rz = fx;
    /* Separating axes: world x/z and the car's forward/right axes. */
    if (fabs(cx) >= ex + fabs(fx) * half_l + fabs(rx) * half_w) return false;
    if (fabs(cz) >= ez + fabs(fz) * half_l + fabs(rz) * half_w) return false;
    double cf = cx * fx + cz * fz, cr = cx * rx + cz * rz;
    if (fabs(cf) >= half_l + ex * fabs(fx) + ez * fabs(fz)) return false;
    if (fabs(cr) >= half_w + ex * fabs(rx) + ez * fabs(rz)) return false;
    return true;
}

static bool car_visit(void *user, OgAABB b) {
    CarQuery *q = (CarQuery *)user;
    if (car_overlap(q->p, q->fx, q->fz, .92, 2.2, b)) { q->hit = true; return false; }
    return true;
}

static bool other_car(const CarQuery *q, const OgCar *c) {
    double dx = c->position.x - q->p.x, dz = c->position.z - q->p.z;
    if (dx * dx + dz * dz > 25 || fabs(c->position.y - q->p.y) > 2) return false;
    double axes[4][2] = {
        {q->fx, q->fz}, {-q->fz, q->fx},
        {sin(c->yaw), cos(c->yaw)}, {-cos(c->yaw), sin(c->yaw)}
    };
    for (int i = 0; i < 4; i++) {
        double ax = axes[i][0], az = axes[i][1];
        double a = 2.2 * fabs(q->fx * ax + q->fz * az) + .92 * fabs(-q->fz * ax + q->fx * az);
        double b = 2.2 * fabs(sin(c->yaw) * ax + cos(c->yaw) * az) +
                   .92 * fabs(-cos(c->yaw) * ax + sin(c->yaw) * az);
        if (fabs(dx * ax + dz * az) >= a + b) return false;
    }
    return true;
}

bool og_car_blocked(const OgWorld *w, OgVec3 p, float yaw, int member) {
    if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) || !isfinite(yaw) ||
        fabs(p.x) >= OG_WORLD_LIMIT - 4 || fabs(p.z) >= OG_WORLD_LIMIT - 4) return true;
    CarQuery q = {p, sin(yaw), cos(yaw), false};
    OgAABB area = {{p.x - 2.5, p.y + .3, p.z - 2.5}, {p.x + 2.5, p.y + 1.45, p.z + 2.5}};
    og_city_visit(w, area, car_visit, &q);
    if (q.hit) return true;

    /* Legacy edits and countryside objects. */
    bool check_other = w->edit_count || !og_city_contains(p.x - 3, p.z - 3) ||
                       !og_city_contains(p.x + 3, p.z + 3);
    for (int i = -1; i <= 1 && check_other; i++) {
        for (int j = -1; j <= 1; j++) {
            OgVec3 s = {p.x + q.fx * i * 1.3 - q.fz * j * .6, p.y + .25,
                        p.z + q.fz * i * 1.3 + q.fx * j * .6};
            double terrain = og_world_height(w, s.x, s.z);
            if (terrain > p.y + 1.0) return true;
            if (terrain < -0.2) return true; /* deep water */
            if (og_body_blocked(w, s, .3, 1.1)) return true;
        }
    }

    int32_t bx = (int32_t)floor(p.x / 80), bz = (int32_t)floor(p.z / 80);
    for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++)
            for (int s = 0; s < 4; s++) {
                OgCar c;
                if (!og_city_parked_car(w->seed, bx + dx, bz + dz, s, &c)) continue;
                double ddx = c.position.x - p.x, ddz = c.position.z - p.z;
                if (ddx * ddx + ddz * ddz > 25) continue;
                og_city_car(w, c.bx, c.bz, c.slot, &c);
                if (c.owner >= 0) continue; /* handled below */
                if (other_car(&q, &c)) return true;
            }
    for (int i = 0; i < w->member_count; i++) {
        if (i == member || !w->members[i].life.has_car) continue;
        const OgLife *l = &w->members[i].life;
        OgCar c;
        if (og_city_car(w, l->car_x, l->car_z, l->car_slot, &c) && other_car(&q, &c)) return true;
    }
    return false;
}

void og_car_step(const OgWorld *w, OgDrive *d, double throttle, double steer, bool handbrake,
                 double dt, int member) {
    if (!(dt > 0)) return;
    if (dt > .25) dt = .25;
    throttle = OG_CLAMP(throttle, -1, 1);
    steer = OG_CLAMP(steer, -1, 1);
    int steps = (int)ceil(dt / (1.0 / 60.0));
    double h = dt / steps;
    d->collided = false;
    double boost = 1.0;
    if (w->civ && w->civ->rng && member >= 0 && member < w->member_count)
        boost += .12 * w->civ->players[member].car_model;
    double top = OG_CAR_MAX_SPEED * boost;
    for (int i = 0; i < steps; i++) {
        double v = d->speed;
        if (handbrake) {
            double drop = 22.0 * h;
            v = fabs(v) <= drop ? 0 : v - (v > 0 ? drop : -drop);
        } else if (throttle > 0) {
            if (v < -.1) v = OG_MIN(0, v + 18.0 * h);
            else v += 7.5 * boost * throttle * (1.0 - .55 * v / top) * h;
        } else if (throttle < 0) {
            if (v > .1) v = OG_MAX(0, v + 16.0 * throttle * h);
            else v += 4.5 * throttle * h;
        } else {
            double drop = (1.4 + fabs(v) * .08) * h;
            v = fabs(v) <= drop ? 0 : v - (v > 0 ? drop : -drop);
        }
        v = OG_CLAMP(v, -OG_CAR_MAX_REVERSE, top);
        double speed_factor = OG_MIN(1.0, fabs(v) / 4.0);
        double turn = 1.65 / (1.0 + fabs(v) / 24.0);
        /* Positive steer means right; rightward turning decreases yaw. */
        float yaw = d->yaw - (float)(steer * turn * speed_factor * (v < 0 ? -1 : 1) * h);
        if (yaw > (float)CPI) yaw -= (float)(2 * CPI);
        if (yaw < -(float)CPI) yaw += (float)(2 * CPI);
        OgVec3 p = d->position;
        p.x += sin(yaw) * v * h;
        p.z += cos(yaw) * v * h;
        p.y = og_world_height(w, p.x, p.z);
        if (fabs(v) < 1e-9) { d->speed = 0; continue; }
        if (og_car_blocked(w, p, yaw, member)) {
            /* Allow sliding along a wall by trying each axis separately. */
            bool moved = false;
            OgVec3 a = d->position;
            a.x = p.x;
            a.y = og_world_height(w, a.x, a.z);
            OgVec3 b = d->position;
            b.z = p.z;
            b.y = og_world_height(w, b.x, b.z);
            if (fabs(a.x - d->position.x) > fabs(b.z - d->position.z) * .3 &&
                fabs(a.x - d->position.x) > 1e-6 && !og_car_blocked(w, a, d->yaw, member)) {
                d->position = a; moved = true;
            } else if (fabs(b.z - d->position.z) > 1e-6 && !og_car_blocked(w, b, d->yaw, member)) {
                d->position = b; moved = true;
            }
            d->speed = moved ? v * .82 : 0;
            if (fabs(d->speed) < .3) d->speed = 0;
            d->collided = true;
        } else {
            d->position = p;
            d->yaw = yaw;
            d->speed = v;
        }
    }
}

bool og_car_exit(const OgWorld *w, OgVec3 p, float yaw, OgVec3 *out) {
    static const double candidates[][2] = {
        {1.65, 0}, {-1.65, 0}, {1.65, 1.2}, {-1.65, 1.2},
        {1.65, -1.2}, {-1.65, -1.2}, {0, 3.0}, {0, -3.0},
        {2.5, 0}, {-2.5, 0}, {2.5, 2.5}, {-2.5, 2.5}, {2.5, -2.5}, {-2.5, -2.5}
    };
    double fx = sin(yaw), fz = cos(yaw);
    for (size_t i = 0; i < OG_ARRAY_LEN(candidates); i++) {
        double side = candidates[i][0], along = candidates[i][1];
        OgVec3 q = {p.x - fz * side + fx * along, 0, p.z + fx * side + fz * along};
        if (fabs(q.x) >= OG_WORLD_LIMIT - 4 || fabs(q.z) >= OG_WORLD_LIMIT - 4) continue;
        q.y = og_world_height(w, q.x, q.z);
        if (fabs(q.y - p.y) > 1.5 || q.y < 0) continue;
        if (og_body_blocked(w, q, .3, 1.75)) continue;
        /* Do not exit through a wall between the car and the candidate. */
        OgVec3 from = {p.x, p.y + 1.0, p.z};
        OgVec3 dir = {q.x - p.x, 0, q.z - p.z};
        double len = hypot(dir.x, dir.z);
        OgHit hit = og_world_raycast(w, from, dir, len);
        if (hit.hit && hit.distance < len - .05) continue;
        *out = q;
        return true;
    }
    return false;
}

OgVec3 og_city_safe_position(const OgWorld *w, OgVec3 p) {
    if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) ||
        fabs(p.x) >= OG_WORLD_LIMIT - 4 || fabs(p.z) >= OG_WORLD_LIMIT - 4)
        return og_world_spawn(w);
    double ground = og_world_height(w, p.x, p.z);
    OgVec3 q = p;
    if (q.y < ground) q.y = ground;
    if (!og_body_blocked(w, q, .3, 1.75)) {
        double support = og_ground_height(w, q, .3);
        /* Preserve legitimate elevated positions only when supported. */
        if (q.y <= support + 2.5) return q;
    }
    for (int r = 1; r <= 32; r++) {
        int count = 8 * r;
        for (int k = 0; k < count; k++) {
            double angle = 2 * CPI * k / count;
            OgVec3 s = {p.x + cos(angle) * r, 0, p.z + sin(angle) * r};
            if (fabs(s.x) >= OG_WORLD_LIMIT - 4 || fabs(s.z) >= OG_WORLD_LIMIT - 4) continue;
            s.y = og_world_height(w, s.x, s.z);
            if (s.y < 0) continue;
            if (!og_body_blocked(w, s, .3, 1.75)) return s;
        }
    }
    return og_world_spawn(w);
}

void og_life_init(OgLife *l) {
    memset(l, 0, sizeof(*l));
    l->cash = OG_START_CASH;
    l->energy = 100;
}

bool og_life_valid(const OgLife *l) {
    if (l->cash > 10000000 || l->energy > 100 || l->delivery > 1 ||
        l->driving > 1 || l->has_car > 1 || l->deliveries > 10000000) return false;
    for (int i = 0; i < OG_LIFE_ITEMS; i++) if (l->items[i] > 99) return false;
    if (l->delivery) {
        if (!og_city_block(l->dest_x, l->dest_z) || l->dest_slot > 3 || l->reward > 1000) return false;
    }
    if (l->driving && !l->has_car) return false;
    if (l->has_car) {
        if (!og_city_block(l->car_x, l->car_z) || l->car_slot > 3) return false;
        if (!isfinite(l->park_x) || !isfinite(l->park_y) || !isfinite(l->park_z) ||
            !isfinite(l->park_yaw) || fabs(l->park_x) > OG_WORLD_LIMIT ||
            fabs(l->park_z) > OG_WORLD_LIMIT || l->park_y < -1024 || l->park_y > 4096) return false;
    }
    return true;
}

void og_life_encode(OgWriter *w, const OgLife *l) {
    og_put_u32(w, l->cash);
    for (int i = 0; i < OG_LIFE_ITEMS; i++) og_put_u16(w, l->items[i]);
    og_put_u8(w, l->energy);
    og_put_u8(w, l->delivery);
    og_put_i32(w, l->dest_x); og_put_i32(w, l->dest_z);
    og_put_u8(w, l->dest_slot);
    og_put_u16(w, l->reward);
    og_put_u32(w, l->deliveries);
    og_put_u8(w, l->driving); og_put_u8(w, l->has_car);
    og_put_i32(w, l->car_x); og_put_i32(w, l->car_z);
    og_put_u8(w, l->car_slot);
    og_put_f64(w, l->park_x); og_put_f64(w, l->park_y); og_put_f64(w, l->park_z);
    og_put_f32(w, l->park_yaw);
}

void og_life_decode(OgReader *r, OgLife *l) {
    memset(l, 0, sizeof(*l));
    l->cash = og_get_u32(r);
    for (int i = 0; i < OG_LIFE_ITEMS; i++) l->items[i] = og_get_u16(r);
    l->energy = og_get_u8(r);
    l->delivery = og_get_u8(r);
    l->dest_x = og_get_i32(r); l->dest_z = og_get_i32(r);
    l->dest_slot = og_get_u8(r);
    l->reward = og_get_u16(r);
    l->deliveries = og_get_u32(r);
    l->driving = og_get_u8(r); l->has_car = og_get_u8(r);
    l->car_x = og_get_i32(r); l->car_z = og_get_i32(r);
    l->car_slot = og_get_u8(r);
    l->park_x = og_get_f64(r); l->park_y = og_get_f64(r); l->park_z = og_get_f64(r);
    l->park_yaw = og_get_f32(r);
}

bool og_life_equal(const OgLife *a, const OgLife *b) {
    return a->cash == b->cash && !memcmp(a->items, b->items, sizeof(a->items)) &&
           a->energy == b->energy && a->delivery == b->delivery &&
           a->dest_x == b->dest_x && a->dest_z == b->dest_z &&
           a->dest_slot == b->dest_slot && a->reward == b->reward &&
           a->deliveries == b->deliveries && a->driving == b->driving &&
           a->has_car == b->has_car && a->car_x == b->car_x && a->car_z == b->car_z &&
           a->car_slot == b->car_slot && a->park_x == b->park_x &&
           a->park_y == b->park_y && a->park_z == b->park_z && a->park_yaw == b->park_yaw;
}

const char *og_city_item_name(int item) {
    static const char *const names[OG_LIFE_ITEMS] = {"Coffee", "Restaurant meal", "Groceries", "Flowers"};
    return item >= 0 && item < OG_LIFE_ITEMS ? names[item] : "Item";
}

int og_city_item_price(int item) {
    static const int prices[OG_LIFE_ITEMS] = {4, 18, 12, 10};
    return item >= 0 && item < OG_LIFE_ITEMS ? prices[item] : 0;
}

int og_city_business_item(const OgBuilding *b, int choice) {
    switch (b->type) {
    case OG_BLD_CAFE: return choice == 0 ? OG_ITEM_COFFEE : OG_ITEM_GROCERIES;
    case OG_BLD_RESTAURANT: return choice == 0 ? OG_ITEM_MEAL : OG_ITEM_COFFEE;
    case OG_BLD_SHOP: return choice == 0 ? OG_ITEM_GROCERIES : OG_ITEM_FLOWERS;
    default: return -1;
    }
}

const char *og_city_district(double x, double z) {
    if (!og_city_contains(x, z)) {
        OgSite s;
        if (og_site_near(x, z, 10, &s)) return og_site_name(s.kind);
        return "Countryside";
    }
    x -= og_city_center_axis(x);
    z -= og_city_center_axis(z);
    int32_t bx = (int32_t)floor(x / 80), bz = (int32_t)floor(z / 80);
    if (abs(bx * 2 + 1) <= 3 && abs(bz * 2 + 1) <= 3) return "Downtown";
    if (x < 0 && z < 0) return "West End";
    if (x >= 0 && z < 0) return "North Quarter";
    if (x < 0) return "Garden District";
    return "East Market";
}
