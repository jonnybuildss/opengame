#ifndef OG_TEST_HOSTILE_H
#define OG_TEST_HOSTILE_H
/* Damages valid data the way a broken disk, a bad connection, or an attacker
 * could. Every run repeats the same cases. To search for new ones:
 *
 *     test_hostile_data [seconds for each part] [seed] [part]
 */
#include "og/city.h"
#include "og/physics.h"
#include "og/platform.h"

static int failures, checks;
static const char *part_name = "";
static uint64_t part_case;

#define CHECK(x) do { checks++; if (!(x)) { \
    if (failures++ < 20) fprintf(stderr, "FAIL %s:%d: %s (part %s, case %llu)\n", __FILE__, \
        __LINE__, #x, part_name, (unsigned long long)part_case); } } while (0)

static uint64_t chance = 1;

static uint64_t next_random(void) { return chance = og_mix64(chance); }
static uint32_t pick(size_t n) { return (uint32_t)((next_random() >> 16) % n); }

/* Numbers on which length and range checks tend to fail. */
static uint64_t odd_number(void) {
    static const uint64_t odd[] = {
        0, 1, 2, 16, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x10000, 0x7fffffff,
        0x80000000u, 0xffffffffu, 0x100000000u, INT64_MAX, (uint64_t)INT64_MAX + 1, UINT64_MAX};
    return odd[pick(OG_ARRAY_LEN(odd))] + (pick(3) ? 0 : (uint64_t)pick(5) - 2);
}

static void damage_once(OgWriter *w) {
    size_t len = w->len;
    if (!len) {
        og_put_u8(w, (uint8_t)next_random());
        return;
    }
    size_t at = pick(len), n = 1 + pick(OG_MIN(len - at, (size_t)64));
    uint8_t *p = w->data + at;
    switch (pick(9)) {
    case 0:
        *p ^= (uint8_t)(1u << pick(8));
        break;
    case 1:
        *p = (uint8_t)next_random();
        break;
    case 2: case 3: {
        size_t size = (size_t)1 << pick(4);
        uint64_t v = odd_number();
        size = OG_MIN(size, len - at);
        for (size_t i = 0; i < size; i++) p[i] = (uint8_t)(v >> (8 * i));
        break;
    }
    case 4: /* cut off */
        w->len = at;
        break;
    case 5: /* too long */
        while (n-- && w->ok) og_put_u8(w, (uint8_t)next_random());
        break;
    case 6: /* missing */
        memmove(p, p + n, len - at - n);
        w->len -= n;
        break;
    case 7: { /* twice */
        uint8_t copy[64];
        memcpy(copy, p, n);
        og_put(w, copy, n);
        if (!w->ok) break;
        memmove(w->data + at + n, w->data + at, len - at);
        memcpy(w->data + at, copy, n);
        break;
    }
    default: /* in the wrong place */
        memmove(w->data + pick(len - n + 1), p, n);
        break;
    }
}

static void damage(OgWriter *w) {
    for (uint32_t n = 1 + pick(3); n; n--) damage_once(w);
    w->ok = true;
}

/* A copy in a block of its own, so that the sanitizers notice a single byte
 * read beyond its end. */
static uint8_t *exact(const void *data, size_t len) {
    uint8_t *copy = (uint8_t *)malloc(len ? len : 1);
    if (!copy) exit(1);
    if (len) memcpy(copy, data, len);
    return copy;
}

static void put_hash(OgWriter *w) {
    uint8_t hash[32];
    og_hash(hash, w->data, w->len);
    og_put(w, hash, 32);
}

/* ---------- A world that holds a bit of everything ---------- */

enum { P_OWNER, P_ADMIN, P_MODERATOR, P_MEMBER, P_VISITOR, P_BANNED, P_COUNT };
static OgIdentity people[P_COUNT + 1]; /* the last one is a stranger */

static void sample_world(OgWorld *w) {
    static const char *const names[] = {"Olga", "Ada", "Mo", "Mia", "Vic", "Bo", "Sam"};
    static const uint8_t roles[] = {OG_ROLE_OWNER, OG_ROLE_ADMIN, OG_ROLE_MODERATOR, OG_ROLE_MEMBER,
                                    OG_ROLE_VISITOR, OG_ROLE_MEMBER};
    for (int i = 0; i <= P_COUNT; i++) {
        uint8_t seed[32] = {(uint8_t)(i + 1), 0x5a};
        if (!og_identity_from_seed(&people[i], seed, names[i])) exit(1);
    }
    if (!og_world_init(w, "Hostile test", 77, &people[P_OWNER])) exit(1);
    for (int i = 1; i < P_COUNT; i++)
        if (og_world_add_member(w, people[i].public_key, names[i], roles[i]) != i) exit(1);
    w->members[P_BANNED].banned = true;
    w->members[P_MODERATOR].friend_ = true;

    /* Two people own cars, one of them drives; one carries a delivery. */
    int cars = 0;
    for (int bz = OG_CITY_MIN; bz <= OG_CITY_MAX && cars < 2; bz++)
        for (int bx = OG_CITY_MIN; bx <= OG_CITY_MAX && cars < 2; bx++) {
            OgCar car;
            if (!og_city_parked_car(w->seed, bx, bz, 0, &car)) continue;
            OgMember *m = &w->members[cars ? P_MEMBER : P_ADMIN];
            m->life.has_car = 1;
            m->life.car_x = bx; m->life.car_z = bz; m->life.car_slot = 0;
            m->life.park_x = car.position.x; m->life.park_y = car.position.y;
            m->life.park_z = car.position.z; m->life.park_yaw = car.yaw;
            m->life.driving = cars == 0;
            m->x = car.position.x + (cars ? 2 : 0); m->y = car.position.y; m->z = car.position.z;
            cars++;
        }
    w->members[P_VISITOR].life.delivery = 1;
    w->members[P_VISITOR].life.dest_x = 1;
    w->members[P_VISITOR].life.dest_z = -2;
    w->members[P_VISITOR].life.reward = 40;

    for (int i = 0; i < 48; i++) {
        OgEdit e = {i % 8 - 4, 0, i / 8 - 3, 0, OG_EDIT_BLOCK, 0, (uint8_t)(i % P_COUNT)};
        if (i % 3 == 0) { e.y = 8 + i % 5; e.value = (uint8_t)(i % OG_MAT_COUNT); }
        else if (i % 3 == 1) { e.kind = OG_EDIT_TERRAIN; e.height = (int16_t)(7 - i % 4); }
        else e.kind = OG_EDIT_OBJECT;
        if (!og_world_set_edit(w, &e)) exit(1);
    }
    w->invite_count = 2;
    for (int i = 0; i < 2; i++) {
        OgInvite *v = &w->invites[i];
        memset(v->token_hash, 0x31 + i, 32);
        if (i) memcpy(v->bound_key, people[P_VISITOR].public_key, 32);
        v->expires = og_unix_time() + 3600;
        v->role = OG_ROLE_MEMBER;
        v->max_uses = 3;
    }
    w->region_count = 2;
    for (int i = 0; i < 2; i++) {
        w->regions[i] = (OgRegion){i, -i, {0}, 1, 600};
        memcpy(w->regions[i].coordinator, people[i ? P_MEMBER : P_OWNER].public_key, 32);
    }
    w->sequence = 12;
    w->tick = 3000;
    memset(w->head, 0x77, 32);
    if (!og_world_validate(w)) exit(1);
}

static bool all_edits_found(const OgWorld *w) {
    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        if (og_world_edit(w, e->kind, e->x, e->y, e->z) != e) return false;
    }
    return true;
}

static void world_hash(uint8_t out[32], const OgWorld *w) {
    OgWriter o;
    og_writer_init(&o, 1 << 20);
    CHECK(og_world_encode_format(w, &o, OG_SAVE_EXTENDED));
    og_hash(out, o.data, o.len);
    og_writer_free(&o);
}

/* The game has to cope with every world that it accepts. */
static void play(const OgWorld *w) {
    CHECK(og_world_validate(w));
    CHECK(all_edits_found(w));
    for (int i = 0; i < w->member_count; i++) {
        const OgMember *m = &w->members[i];
        OgVec3 p = {m->x, m->y, m->z}, out;
        CHECK(isfinite(og_world_height(w, p.x, p.z)));
        CHECK(isfinite(og_ground_height(w, p, 0.3)));
        OgBody b;
        og_body_init(&b, p);
        og_body_step(w, &b, 1, 0.5, true, 0.05);
        CHECK(isfinite(b.position.x) && isfinite(b.position.y) && isfinite(b.position.z));
        (void)og_world_raycast(w, p, (OgVec3){0.6, -0.5, 0.6}, 6);
        OgCar car;
        (void)og_city_nearest_car(w, p, 5, i, &car);
        out = og_city_safe_position(w, p);
        CHECK(isfinite(out.x) && isfinite(out.y) && isfinite(out.z));
        if (m->life.has_car) {
            OgDrive d = {{m->life.park_x, m->life.park_y, m->life.park_z}, m->life.park_yaw, 0, false};
            (void)og_car_blocked(w, d.position, d.yaw, i);
            og_car_step(w, &d, 1, 0.5, false, 0.05, i);
            CHECK(isfinite(d.position.x) && isfinite(d.position.y) && isfinite(d.position.z));
            (void)og_car_exit(w, d.position, d.yaw, &out);
        }
    }
    OgVec3 spawn = og_world_spawn(w);
    CHECK(isfinite(spawn.x) && isfinite(spawn.y) && isfinite(spawn.z));
}

/* ---------- Running ---------- */

typedef struct {
    const char *name;
    unsigned cases;
    void (*once)(void);
} Part;

static int run_parts(const Part *parts, size_t count, int argc, char **argv) {
    double seconds = argc > 1 ? atof(argv[1]) : 0;
    uint64_t seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 1;
    for (size_t i = 0; i < count; i++) {
        if (argc > 3 && strcmp(argv[3], parts[i].name)) continue;
        part_name = parts[i].name;
        double start = og_time();
        for (part_case = 0; part_case < parts[i].cases || og_time() - start < seconds; part_case++) {
            chance = og_mix64(seed * 1000003 + i) ^ part_case;
            parts[i].once();
        }
        printf("%-12s %8llu cases in %.1f s\n", part_name, (unsigned long long)part_case,
               og_time() - start);
        fflush(stdout);
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}

#endif
