#include "og/physics.h"
#include "og/building.h"
#include "og/city.h"

/* Small thread-local cache avoids regenerating terrain for every collision query. */
#if defined(_MSC_VER)
static __declspec(thread) OgTerrain cache[16];
static __declspec(thread) unsigned cache_next;
static __declspec(thread) bool cache_valid[16];
#else
static _Thread_local OgTerrain cache[16];
static _Thread_local unsigned cache_next;
static _Thread_local bool cache_valid[16];
#endif

static const OgTerrain *cached_terrain(uint64_t seed, int32_t cx, int32_t cz) {
    for (unsigned i = 0; i < 16; i++)
        if (cache_valid[i] && cache[i].seed == seed && cache[i].cx == cx && cache[i].cz == cz)
            return &cache[i];
    unsigned i = cache_next++ % 16;
    og_generate_terrain(&cache[i], seed, cx, cz);
    cache_valid[i] = true;
    return &cache[i];
}

static OgAABB box(double x0, double y0, double z0, double x1, double y1, double z1) {
    OgAABB b = {{x0, y0, z0}, {x1, y1, z1}};
    return b;
}

int og_object_boxes(const OgObject *o, OgAABB out[8]) {
    double x = o->x + 0.5, y = o->y, z = o->z + 0.5;
    switch (o->type) {
    case OG_OBJ_TREE:
        out[0] = box(x - .25, y, z - .25, x + .25, y + 3.2, z + .25);
        return 1;
    case OG_OBJ_ROCK:
        out[0] = box(x - .6, y - .2, z - .5, x + .6, y + .7, z + .5);
        return 1;
    case OG_OBJ_FURNITURE:
        out[0] = box(x - .6, y, z - .35, x + .6, y + .8, z + .35);
        return 1;
    case OG_OBJ_HOUSE: {
        double a = o->x - 3, b = o->x + 4;
        double c = o->z - 3, d = o->z + 4;
        out[0] = box(a, y, d - .25, b, y + 3, d);
        out[1] = box(a, y, c, a + .25, y + 3, d);
        out[2] = box(b - .25, y, c, b, y + 3, d);
        out[3] = box(a, y, c, o->x, y + 3, c + .25);
        out[4] = box(o->x + 1.5, y, c, b, y + 3, c + .25);
        out[5] = box(a - .3, y + 3, c - .3, b + .3, y + 3.4, d + .3);
        out[6] = box(o->x, y + 2.3, c, o->x + 1.5, y + 3, c + .25);
        return 7;
    }
    default:
        return 0;
    }
}

bool og_find_object(const OgWorld *w, int32_t x, int32_t z, OgObject *out) {
    if (!og_coord_valid(x, z)) return false;
    const OgTerrain *t = cached_terrain(w->seed, og_floor_div(x, 16), og_floor_div(z, 16));
    for (int i = 0; i < t->object_count; i++) {
        if (t->objects[i].x == x && t->objects[i].z == z) {
            if (og_world_edit(w, OG_EDIT_OBJECT, x, 0, z)) return false;
            *out = t->objects[i];
            return true;
        }
    }
    return false;
}

bool og_aabb_intersect(OgAABB a, OgAABB b) {
    return a.min.x < b.max.x && a.max.x > b.min.x &&
           a.min.y < b.max.y && a.max.y > b.min.y &&
           a.min.z < b.max.z && a.max.z > b.min.z;
}

/* Visit solid boxes overlapping a query box. */
typedef bool (*BoxVisitor)(void *user, OgAABB b, const OgObject *object, int32_t x, int32_t y, int32_t z);

typedef struct { BoxVisitor visit; void *user; bool stopped; } CityVisit;

static bool city_visit(void *user, OgAABB b) {
    CityVisit *c = (CityVisit *)user;
    if (!c->visit(c->user, b, NULL, (int32_t)floor(b.min.x), 0, (int32_t)floor(b.min.z))) {
        c->stopped = true;
        return false;
    }
    return true;
}

static void visit_boxes(const OgWorld *w, OgAABB q, BoxVisitor visit, void *user) {
    CityVisit cv = {visit, user, false};
    /* City collisions are derived directly from the deterministic layout. */
    og_city_visit(w, q, city_visit, &cv);
    if (cv.stopped) return;
    int32_t x0 = (int32_t)floor(q.min.x), x1 = (int32_t)floor(q.max.x);
    int32_t y0 = (int32_t)floor(q.min.y), y1 = (int32_t)floor(q.max.y);
    int32_t z0 = (int32_t)floor(q.min.z), z1 = (int32_t)floor(q.max.z);
    for (int32_t x = x0; w->edit_count && x <= x1; x++)
        for (int32_t z = z0; z <= z1; z++)
            for (int32_t y = y0; y <= y1; y++)
                if (og_world_solid(w, x, y, z))
                    if (!visit(user, box(x, y, z, x + 1, y + 1, z + 1), NULL, x, y, z)) return;

    int32_t cx0 = og_floor_div(x0 - 5, 16), cx1 = og_floor_div(x1 + 5, 16);
    int32_t cz0 = og_floor_div(z0 - 5, 16), cz1 = og_floor_div(z1 + 5, 16);
    for (int32_t cx = cx0; cx <= cx1; cx++) {
        for (int32_t cz = cz0; cz <= cz1; cz++) {
            const OgTerrain *t = cached_terrain(w->seed, cx, cz);
            for (int i = 0; i < t->object_count; i++) {
                const OgObject *o = &t->objects[i];
                if (o->x < x0 - 5 || o->x > x1 + 5 || o->z < z0 - 5 || o->z > z1 + 5) continue;
                if (w->edit_count && og_world_edit(w, OG_EDIT_OBJECT, o->x, 0, o->z)) continue;
                OgAABB boxes[8];
                int n = og_object_boxes(o, boxes);
                for (int k = 0; k < n; k++) {
                    if (boxes[k].max.x < q.min.x || boxes[k].min.x > q.max.x ||
                        boxes[k].max.y < q.min.y || boxes[k].min.y > q.max.y ||
                        boxes[k].max.z < q.min.z || boxes[k].min.z > q.max.z) continue;
                    if (!visit(user, boxes[k], o, o->x, 0, o->z)) return;
                }
            }
        }
    }
}

typedef struct { OgAABB body; bool blocked; } BlockQuery;
static bool block_visit(void *user, OgAABB b, const OgObject *o, int32_t x, int32_t y, int32_t z) {
    (void)o; (void)x; (void)y; (void)z;
    BlockQuery *q = (BlockQuery *)user;
    if (og_aabb_intersect(q->body, b)) { q->blocked = true; return false; }
    return true;
}

bool og_body_blocked(const OgWorld *w, OgVec3 p, double radius, double height) {
    if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) ||
        fabs(p.x) > OG_WORLD_LIMIT - 2 || fabs(p.z) > OG_WORLD_LIMIT - 2 ||
        p.y < -512 || p.y > 2048) return true;
    BlockQuery q = {box(p.x - radius, p.y + .001, p.z - radius,
                        p.x + radius, p.y + height, p.z + radius), false};
    visit_boxes(w, q.body, block_visit, &q);
    return q.blocked;
}

typedef struct { double feet, ground; } GroundQuery;
static bool ground_visit(void *user, OgAABB b, const OgObject *o, int32_t x, int32_t y, int32_t z) {
    (void)o; (void)x; (void)y; (void)z;
    GroundQuery *q = (GroundQuery *)user;
    if (b.max.y <= q->feet + .05 && b.max.y > q->ground) q->ground = b.max.y;
    return true;
}

double og_ground_height(const OgWorld *w, OgVec3 p, double radius) {
    GroundQuery q = {p.y, og_world_height(w, p.x, p.z)};
    OgAABB area = box(p.x - radius + .02, p.y - 2, p.z - radius + .02,
                      p.x + radius - .02, p.y + .05, p.z + radius - .02);
    visit_boxes(w, area, ground_visit, &q);
    return q.ground;
}

void og_body_init(OgBody *b, OgVec3 position) {
    memset(b, 0, sizeof(*b));
    b->position = position;
    b->radius = .3;
    b->height = 1.75;
}

static void horizontal(const OgWorld *w, OgBody *b, double dx, double dz) {
    OgVec3 p = b->position;
    p.x += dx; p.z += dz;
    if (!isfinite(p.x) || !isfinite(p.z) || fabs(p.x) >= OG_WORLD_LIMIT - 2 ||
        fabs(p.z) >= OG_WORLD_LIMIT - 2) return;
    double terrain = og_world_height(w, p.x, p.z);
    if (terrain > p.y) {
        if (terrain - p.y <= .65 && b->velocity.y <= 0) p.y = terrain;
        else return;
    }
    if (og_body_blocked(w, p, b->radius, b->height)) {
        if (b->grounded) {
            OgVec3 up = p;
            up.y = floor(p.y) + 1.001;
            if (up.y - p.y <= 1.05 && !og_body_blocked(w, up, b->radius, b->height)) {
                /* Only auto-step if the raised position is supported. */
                double g = og_ground_height(w, up, b->radius);
                if (fabs(g - up.y) < .02) { b->position = up; return; }
            }
        }
        return;
    }
    b->position = p;
}

void og_body_step(const OgWorld *w, OgBody *b, double move_x, double move_z, bool jump, double dt) {
    if (!(dt > 0)) return;
    if (dt > .25) dt = .25;
    int steps = (int)ceil(dt / (1.0 / 120.0));
    double h = dt / steps;
    for (int i = 0; i < steps; i++) {
        if (jump && b->grounded) {
            b->velocity.y = 7.2;
            b->grounded = false;
            jump = false;
        }
        horizontal(w, b, move_x * h, 0);
        horizontal(w, b, 0, move_z * h);
        b->velocity.x = move_x;
        b->velocity.z = move_z;
        b->velocity.y -= 20.0 * h;
        if (b->velocity.y < -50) b->velocity.y = -50;
        OgVec3 p = b->position;
        p.y += b->velocity.y * h;
        double ground = og_ground_height(w, b->position.y > p.y ? b->position : p, b->radius);
        if (b->velocity.y <= 0 && p.y <= ground) {
            p.y = ground;
            b->velocity.y = 0;
            b->grounded = true;
        } else if (b->velocity.y > 0 && og_body_blocked(w, p, b->radius, b->height)) {
            p.y = b->position.y;
            b->velocity.y = 0;
            b->grounded = false;
        } else {
            b->grounded = false;
        }
        if (p.y < -500) {
            p = og_world_spawn(w);
            b->velocity.y = 0;
        }
        b->position = p;
    }
}

bool og_ray_aabb(OgVec3 origin, OgVec3 direction, OgAABB b, double max_distance, double *distance, int normal[3]) {
    double o[3] = {origin.x, origin.y, origin.z};
    double d[3] = {direction.x, direction.y, direction.z};
    double lo[3] = {b.min.x, b.min.y, b.min.z};
    double hi[3] = {b.max.x, b.max.y, b.max.z};
    double enter = 0, leave = max_distance;
    int n[3] = {0, 0, 0};
    for (int i = 0; i < 3; i++) {
        if (fabs(d[i]) < 1e-12) {
            if (o[i] < lo[i] || o[i] > hi[i]) return false;
        } else {
            double t1 = (lo[i] - o[i]) / d[i];
            double t2 = (hi[i] - o[i]) / d[i];
            int sign = -1;
            if (t1 > t2) { double t = t1; t1 = t2; t2 = t; sign = 1; }
            if (t1 >= enter) {
                enter = t1;
                n[0] = n[1] = n[2] = 0;
                n[i] = sign;
            }
            if (t2 < leave) leave = t2;
            if (enter > leave) return false;
        }
    }
    *distance = enter;
    normal[0] = n[0]; normal[1] = n[1]; normal[2] = n[2];
    return true;
}

typedef struct {
    OgVec3 origin, direction;
    double max_distance;
    OgHit *hit;
} RayQuery;

static bool ray_visit(void *user, OgAABB b, const OgObject *o, int32_t x, int32_t y, int32_t z) {
    RayQuery *q = (RayQuery *)user;
    double d;
    int n[3];
    if (og_ray_aabb(q->origin, q->direction, b, q->max_distance, &d, n)) {
        if (!q->hit->hit || d < q->hit->distance) {
            OgHit *h = q->hit;
            memset(h, 0, sizeof(*h));
            h->hit = true;
            h->distance = d;
            h->x = x; h->y = y; h->z = z;
            h->nx = n[0]; h->ny = n[1]; h->nz = n[2];
            h->point = (OgVec3){q->origin.x + q->direction.x * d,
                                q->origin.y + q->direction.y * d,
                                q->origin.z + q->direction.z * d};
            if (o) {
                h->kind = OG_EDIT_OBJECT;
                h->object = *o;
                h->material = o->type == OG_OBJ_TREE ? OG_MAT_WOOD :
                              o->type == OG_OBJ_ROCK ? OG_MAT_STONE : OG_MAT_BRICK;
            } else {
                h->kind = OG_EDIT_BLOCK;
                h->material = OG_MAT_STONE;
            }
        }
    }
    return true;
}

OgHit og_world_raycast(const OgWorld *w, OgVec3 origin, OgVec3 direction, double max_distance) {
    OgHit hit;
    memset(&hit, 0, sizeof(hit));
    double len = sqrt(direction.x * direction.x + direction.y * direction.y + direction.z * direction.z);
    if (!(len > 0) || !isfinite(len) || !(max_distance > 0) ||
        !isfinite(origin.x) || !isfinite(origin.y) || !isfinite(origin.z) ||
        fabs(origin.x) > OG_WORLD_LIMIT - 64 || fabs(origin.z) > OG_WORLD_LIMIT - 64 ||
        fabs(origin.y) > 2048) return hit;
    direction.x /= len; direction.y /= len; direction.z /= len;
    if (max_distance > 32) max_distance = 32;

    /* March in short segments to keep the broad-phase query bounded. */
    double step = .5;
    for (double t = 0; t <= max_distance; t += step) {
        double end = OG_MIN(max_distance, t + step);
        OgVec3 a = {origin.x + direction.x * t, origin.y + direction.y * t, origin.z + direction.z * t};
        OgVec3 b = {origin.x + direction.x * end, origin.y + direction.y * end, origin.z + direction.z * end};
        OgAABB q = box(OG_MIN(a.x, b.x) - .001, OG_MIN(a.y, b.y) - .001, OG_MIN(a.z, b.z) - .001,
                       OG_MAX(a.x, b.x) + .001, OG_MAX(a.y, b.y) + .001, OG_MAX(a.z, b.z) + .001);
        RayQuery rq = {origin, direction, max_distance, &hit};
        visit_boxes(w, q, ray_visit, &rq);

        double terrain = og_world_height(w, b.x, b.z);
        if (b.y <= terrain) {
            double lo = t, hi = end;
            for (int k = 0; k < 12; k++) {
                double mid = (lo + hi) * .5;
                double mx = origin.x + direction.x * mid;
                double my = origin.y + direction.y * mid;
                double mz = origin.z + direction.z * mid;
                if (my <= og_world_height(w, mx, mz)) hi = mid;
                else lo = mid;
            }
            if (!hit.hit || hi < hit.distance) {
                memset(&hit, 0, sizeof(hit));
                hit.hit = true;
                hit.distance = hi;
                hit.point = (OgVec3){origin.x + direction.x * hi, origin.y + direction.y * hi,
                                     origin.z + direction.z * hi};
                hit.x = (int32_t)floor(hit.point.x + .5);
                hit.z = (int32_t)floor(hit.point.z + .5);
                hit.y = (int32_t)floor(hit.point.y);
                hit.ny = 1;
                hit.kind = OG_EDIT_TERRAIN;
                hit.material = OG_MAT_SOIL;
            }
        }
        if (hit.hit && hit.distance <= end) break;
        if (end >= max_distance) break;
    }
    if (hit.hit && hit.kind == OG_EDIT_BLOCK) {
        const OgEdit *b = og_world_edit(w, OG_EDIT_BUILD, hit.x, hit.y, hit.z);
        if (b && b->value != OG_BLK_AIR) {
            hit.kind = OG_EDIT_BUILD;
            hit.material = og_build_block_material(b->value);
        } else {
            const OgEdit *e = og_world_edit(w, OG_EDIT_BLOCK, hit.x, hit.y, hit.z);
            if (e) hit.material = e->value;
        }
    }
    return hit;
}
