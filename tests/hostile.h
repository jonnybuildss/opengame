#ifndef OG_TEST_HOSTILE_H
#define OG_TEST_HOSTILE_H
/* Damages valid data the way a broken disk, a bad connection, or an attacker
 * could. Every run repeats the same cases. To search for new ones:
 *
 *     test_hostile_data [seconds for each part] [seed] [part]
 */
#include "og/building.h"
#include "og/city.h"
#include "og/civ.h"
#include "og/physics.h"
#include "og/platform.h"
#include "../src/persistence/delta.h"

static int failures, checks;
static const char *part_name = "";
static uint64_t part_case;
static unsigned played; /* worlds that were accepted */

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

enum { P_OWNER, P_ADMIN, P_MODERATOR, P_MEMBER, P_VISITOR, P_BANNED, P_COUNT };
static OgIdentity people[P_COUNT + 1]; /* the last one is a stranger */

/* ---------- What builders and citizens do ---------- */

/* Something to do with a building block. The player has to stand next to it. */
static OgAction build_deed(const OgWorld *w) {
    OgAction a;
    memset(&a, 0, sizeof(a));
    a.type = (uint8_t)(OG_ACT_BUILD_PLACE + pick(OG_ACT_BLUEPRINT_DELETE - OG_ACT_BUILD_PLACE + 1));
    bool chest = a.type == OG_ACT_BUILD_DEPOSIT || a.type == OG_ACT_BUILD_WITHDRAW;
    for (int i = 0; i < 300 && w->edit_count; i++) {
        const OgEdit *e = &w->edits[pick(w->edit_count)];
        if (e->kind != OG_EDIT_BUILD || !e->value || (chest && e->value != OG_BLK_CHEST)) continue;
        a.x = e->x; a.y = e->y; a.z = e->z;
        break;
    }
    a.material = (uint8_t)pick(OG_BUILD_BLUEPRINTS); /* also a recipe */
    a.amount = pick(4);
    og_copy(a.text, sizeof(a.text), "House");
    switch (a.type) {
    case OG_ACT_BUILD_PLACE: {
        int32_t *axis[] = {&a.x, &a.y, &a.z};
        *axis[pick(3)] += pick(2) ? 1 : -1;
        a.material = (uint8_t)(1 + pick(OG_BLK_COUNT - 1));
        break;
    }
    case OG_ACT_BUILD_CRAFT: case OG_ACT_BUILD_CLAIM: a.amount++; break;
    case OG_ACT_BUILD_DEPOSIT: case OG_ACT_BUILD_WITHDRAW:
        a.material = (uint8_t)(1 + pick(OG_MAT_COUNT + OG_BITEM_COUNT));
        a.amount = 1 + pick(5);
        break;
    case OG_ACT_BLUEPRINT_SAVE: a.amount = 1 + pick(9) + ((1 + pick(4)) << 8) + ((1 + pick(9)) << 16); break;
    default: break;
    }
    return a;
}

/* Any operation of the economy and society, mostly with numbers that make sense. */
static OgAction civ_deed(const OgWorld *w) {
    OgAction a;
    memset(&a, 0, sizeof(a));
    a.type = OG_ACT_CIV;
    a.material = (uint8_t)(1 + pick(CIV_OP_COUNT - 1));
    int32_t *numbers[] = {&a.x, &a.y, &a.z};
    for (int i = 0; i < 3; i++)
        *numbers[i] = pick(12) ? (int32_t)pick(pick(3) ? 12 : CIV_COMPANIES + 2) : (int32_t)odd_number();
    for (int i = 0; i < 300 && (a.x == 1 || a.y == 1); i++) { /* companies that belong to somebody */
        int k = (int)pick(CIV_COMPANIES);
        if (w->civ->companies[k].active && w->civ->companies[k].owner != CIV_NONE) *numbers[a.x != 1] = k;
    }
    a.amount = pick(12) ? pick(pick(2) ? 12 : 4000) : (uint32_t)odd_number();
    memcpy(a.target, people[pick(P_COUNT + 1)].public_key, 32);
    if (pick(2)) og_copy(a.text, sizeof(a.text), "Acme");
    return a;
}

/* Where to do it: next to the other player, at a building, in the countryside, at a lake
 * or where the player is. */
static OgVec3 civ_place(const OgWorld *w, int actor, const OgAction *a) {
    const OgMember *m = &w->members[actor];
    const CivBuild *b = &w->civ->builds[0];
    for (int i = 0; i < 100 && (!b->active || b->owner != actor); i++) b = &w->civ->builds[pick(CIV_BUILDS)];
    OgVec3 p = {m->x, m->y, m->z};
    int target = og_world_member(w, a->target);
    if (target >= 0 && !pick(3)) {
        const OgMember *t = &w->members[target];
        p = (OgVec3){t->x + 2, t->y, t->z};
    } else if (b->active && pick(2)) {
        p = (OgVec3){b->x + 3, og_world_height(w, b->x + 3, b->z), b->z};
    } else if (!pick(3) || (a->material == CIV_OP_BUILD && pick(4)) || a->material == CIV_OP_FISH) {
        double range = a->material == CIV_OP_FISH ? 2000 : 600;
        for (int i = 0; i < 400; i++) {
            p.x = pick((uint32_t)range * 2) - range;
            p.z = pick((uint32_t)range * 2) - range;
            p.y = og_world_height(w, p.x, p.z);
            if (a->material != CIV_OP_FISH || og_world_height(w, p.x + 6, p.z) < 0) break;
        }
    }
    return p;
}

/* The host does the same, on a copy: an action that fails may leave half of itself behind.
 * Luck decides what comes out of it, but not whether it is possible. */
static bool civ_do(OgWorld *w, OgWorld *trial, int actor, const OgAction *a) {
    const char *why = NULL;
    CivAction c = {a->material, a->x, a->y, a->z, a->amount, a->text, og_world_member(w, a->target)};
    CHECK(og_world_copy(trial, w));
    trial->civ->rng = next_random() | 1;
    bool possible = og_civ_apply(trial, actor, &c, &why);
    CHECK(og_world_copy(trial, w));
    if (og_civ_apply(trial, actor, &c, &why) != possible) {
        if (failures++ < 40) fprintf(stderr, "FAIL luck decides about operation %d: %s\n", a->material, why);
        possible = false;
    }
    if (!possible) {
        CHECK(why && og_text_valid(why, 200, false));
        return false;
    }
    return og_civ_validate(trial->civ, trial->member_count) && og_world_copy(w, trial);
}

/* ---------- A world that holds a bit of everything ---------- */


/* Enough for everything that somebody could want to do, including their own country. */
static void enrich(OgWorld *w, int actor) {
    CivPlayer *p = &w->civ->players[actor];
    CivCountry *home = &w->civ->countries[p->citizenship];
    if (!p->active) return;
    for (int i = 0; i < CIV_SKILLS; i++) p->skills[i] = OG_MAX(p->skills[i], 60);
    p->education = OG_MAX(p->education, pick(2) ? 100 : 60);
    p->reputation = OG_MAX(p->reputation, 70);
    p->wanted = (uint8_t)pick(4);
    if (p->partner == CIV_NONE) p->partner = (uint8_t)pick(OG_COUNTRIES);
    if (pick(2)) home->ruler = (uint8_t)actor;
    for (int i = 0, owned = 0; i < CIV_COMPANIES && owned < 2; i++) {
        CivCompany *k = &w->civ->companies[i];
        if (!k->active || (k->owner != actor && (k->owner != CIV_NONE || pick(20)))) continue;
        owned++;
        k->owner = (uint8_t)actor;
        k->listed = (uint8_t)pick(2);
        k->level = OG_MAX(k->level, 2);
    }
    for (int i = 0; i < CIV_GUILDS && !pick(4); i++) {
        if (!w->civ->guilds[i].active) continue;
        p->guild = (uint8_t)i;
        w->civ->guilds[i].leader = (uint8_t)actor;
        break;
    }
    home->treasury = OG_MAX(home->treasury, 2000000u);
    home->army = OG_MAX(home->army, 20000u);
    for (int i = 0; i < OG_COUNTRIES; i++) p->wallet[i] = OG_MAX(p->wallet[i], 100000u);
    for (int i = 0; i < CIV_GOODS; i++) p->goods[i] = OG_MAX(p->goods[i], 200);
    w->members[actor].life.cash = 100;
    w->members[actor].life.energy = (uint8_t)(60 + pick(41));
    p->cooldown = 0;
    p->jail = 0;
}

/* Is there at least one of everything that comes and goes? */
static bool complete(const OgCiv *c) {
    int companies = 0, orders = 0, guilds = 0, builds = 0, treaties = 0, media = 0, routes = 0, auctions = 0;
    for (int i = 0; i < CIV_COMPANIES; i++) companies += c->companies[i].active && c->companies[i].owner < P_COUNT;
    for (int i = 0; i < CIV_ORDERS; i++) orders += c->orders[i].active;
    for (int i = 0; i < CIV_GUILDS; i++) guilds += c->guilds[i].active;
    for (int i = 0; i < CIV_BUILDS; i++) builds += c->builds[i].active;
    for (int i = 0; i < CIV_TREATIES; i++) treaties += c->treaties[i].active;
    for (int i = 0; i < CIV_MEDIA; i++) media += c->media[i].owner < P_COUNT;
    for (int i = 0; i < CIV_ROUTES; i++) routes += c->routes[i].active;
    for (int i = 0; i < CIV_AUCTIONS; i++) auctions += c->auctions[i].active;
    return companies && orders && guilds && builds && treaties && media && routes && auctions && c->news_count;
}

/* A settlement with everything that can be built, and a civilization with a past. */
static void settle(OgWorld *w) {
    uint64_t before = chance;
    OgWorld *trial = og_world_new();
    if (!trial) exit(1);
    chance = 4;
    const char *why = "";
    int built = 0;
    for (int i = 0; i < P_BANNED; i++) {
        w->build->members[i].mode = OG_BUILD_MODE_CREATIVE;
        for (int item = 1; item < OG_BITEM_COUNT; item++) w->build->members[i].items[item] = 9;
    }
    for (int kind = 1; kind < OG_BLK_COUNT; kind++) {
        int actor = kind % P_VISITOR; /* owner to member */
        OgMember *m = &w->members[actor];
        OgAction a;
        memset(&a, 0, sizeof(a));
        a.type = OG_ACT_BUILD_PLACE;
        a.material = (uint8_t)kind;
        a.x = 400 + 2 * (kind % 5);
        a.z = 400 + 2 * (kind / 5);
        for (a.y = (int32_t)og_world_height(w, a.x, a.z) - 1; a.y < 200; a.y++) {
            m->x = a.x + 2.5; m->y = a.y; m->z = a.z + .5;
            if (!og_build_validate_action(w, actor, &a, &why)) continue;
            built += og_build_execute_action(w, actor, &a);
            break;
        }
        if (kind != OG_BLK_CHEST) continue;
        a.type = OG_ACT_BUILD_DEPOSIT;
        a.amount = 5;
        for (int stock = 1; stock < OG_MAT_COUNT + OG_BITEM_COUNT; stock += 4) {
            a.material = (uint8_t)stock;
            if (og_build_validate_action(w, actor, &a, &why)) (void)og_build_execute_action(w, actor, &a);
        }
    }
    for (int i = 0; i < 300; i++) {
        int actor = (int)pick(P_VISITOR);
        OgMember *m = &w->members[actor];
        OgAction a = build_deed(w);
        if (a.type == OG_ACT_BUILD_UNCLAIM || a.type == OG_ACT_BLUEPRINT_DELETE) continue;
        m->x = a.x + 2.5; m->y = a.y; m->z = a.z + .5;
        if (og_build_validate_action(w, actor, &a, &why)) (void)og_build_execute_action(w, actor, &a);
    }
    if (built != OG_BLK_COUNT - 1 || !w->build->chest_count || !w->build->claim_count || !w->build->blueprints[0].used)
        exit(1);

    og_civ_ensure_players(w);
    for (int i = 0; i < 1500 || !complete(w->civ); i++) {
        if (i > 30000) exit(1);
        int actor = (int)pick(P_VISITOR);
        OgAction a = civ_deed(w);
        OgVec3 at = civ_place(w, actor, &a);
        w->members[actor].x = at.x; w->members[actor].y = at.y; w->members[actor].z = at.z;
        enrich(w, actor);
        (void)civ_do(w, trial, actor, &a);
        if (i % 25 == 0) og_civ_day(w);
    }
    for (int i = 0; i < w->member_count; i++) enrich(w, i);
    og_world_delete(trial);
    chance = before;
}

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
    settle(w);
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

/* Put odd numbers anywhere into the players, the economy, or the buildings. */
static void odd_numbers(OgWorld *w) {
    const struct { void *data; size_t size; } parts[] = {
        {w->civ, offsetof(OgCiv, countries)}, {w->civ->countries, sizeof(w->civ->countries)},
        {w->civ->companies, sizeof(w->civ->companies)}, {w->civ->teams, sizeof(w->civ->teams)},
        {w->civ->players, sizeof(CivPlayer) * P_COUNT}, {w->civ->orders, sizeof(w->civ->orders)},
        {w->civ->news, sizeof(w->civ->news)}, {w->civ->guilds, sizeof(w->civ->guilds)},
        {w->civ->builds, sizeof(w->civ->builds)}, {w->civ->treaties, sizeof(w->civ->treaties)},
        {w->civ->media, sizeof(w->civ->media)}, {w->civ->routes, sizeof(w->civ->routes)},
        {w->civ->auctions, sizeof(OgCiv) - offsetof(OgCiv, auctions)}, {w->build, offsetof(OgBuild, chests)},
        {w->build->chests, sizeof(OgBuildChest) * 4}, {w->build->claims, sizeof(w->build->claims)},
        {w->build->blueprints, sizeof(w->build->blueprints)}, {w->members, sizeof(OgMember) * P_COUNT}
    };
    size_t p = pick(OG_ARRAY_LEN(parts));
    for (uint32_t n = 1 + pick(3); n; n--) {
        size_t size = (size_t)1 << pick(3), at = pick(parts[p].size / size) * size;
        uint64_t v = pick(3) ? odd_number() : pick(120);
        for (size_t i = 0; i < size; i++) ((uint8_t *)parts[p].data)[at + i] = (uint8_t)(v >> (8 * i));
    }

    /* No message can produce the following, so it would prove nothing. */
    for (int i = 0; i < P_COUNT; i++) {
        OgMember *m = &w->members[i];
        bool *flags[] = {&m->banned, &m->friend_};
        for (int k = 0; k < 2; k++) {
            uint8_t flag;
            memcpy(&flag, flags[k], 1);
            flag &= 1;
            memcpy(flags[k], &flag, 1);
        }
        m->name[sizeof(m->name) - 1] = 0;
    }
    w->build->chest_count = OG_MIN(w->build->chest_count, OG_BUILD_MAX_CHESTS);
    w->build->claim_count = OG_MIN(w->build->claim_count, OG_BUILD_MAX_CLAIMS);
}

/* Whatever an accepted world refers to has to exist, because the game uses these numbers
 * to look something up. Players may still refer to a company or an organization that is
 * gone. Nothing may be left of it then, not even a country. */
static void check_references(const OgWorld *w) {
    const OgCiv *c = w->civ;
    const OgBuild *b = w->build;
    const unsigned members = (unsigned)w->member_count;
#define BELOW(value, limit) CHECK((unsigned)(value) < (unsigned)(limit))
#define NONE_OR(value, limit) CHECK((value) == CIV_NONE || (unsigned)(value) < (unsigned)(limit))
    NONE_OR(c->champion, CIV_TEAMS);
    BELOW(c->holiday, 6);
    for (int i = 0; i < OG_COUNTRIES; i++) {
        const CivCountry *n = &c->countries[i];
        BELOW(n->government, CIV_GOV_COUNT); BELOW(n->controller, OG_COUNTRIES);
        BELOW(n->religion, 6); BELOW(n->weather, 6); BELOW(n->ruling_party, 4);
        BELOW(n->wonder, CIV_WONDERS + 1);
        NONE_OR(n->ruler, members); NONE_OR(n->candidate, members);
        for (int k = 0; k < CIV_PROVINCES; k++) BELOW(n->provinces[k], OG_COUNTRIES);
        for (int k = 0; k < OG_COUNTRIES; k++) BELOW(n->relation[k], CIV_REL_WAR + 1);
    }
    for (int i = 0; i < CIV_COMPANIES; i++) {
        const CivCompany *k = &c->companies[i];
        BELOW(k->country, OG_COUNTRIES); BELOW(k->industry, CIV_IND_COUNT);
        if (!k->active) continue;
        NONE_OR(k->owner, members);
        BELOW(k->export_to, OG_COUNTRIES + 1);
    }
    for (int i = 0; i < CIV_TEAMS; i++) {
        BELOW(c->teams[i].country, OG_COUNTRIES);
        NONE_OR(c->teams[i].owner, members); NONE_OR(c->teams[i].last_opponent, CIV_TEAMS);
    }
    for (int i = 0; i < w->member_count; i++) {
        const CivPlayer *p = &c->players[i];
        BELOW(p->citizenship, OG_COUNTRIES); BELOW(p->citizenship2, OG_COUNTRIES + 1);
        BELOW(p->job, CIV_JOB_COUNT); BELOW(p->quest, 8);
        NONE_OR(p->employer, CIV_COMPANIES); NONE_OR(p->home, OG_COUNTRIES);
        NONE_OR(p->team, CIV_TEAMS); NONE_OR(p->partner, OG_COUNTRIES); NONE_OR(p->guild, CIV_GUILDS);
        BELOW(p->spouse_player, members + 1); BELOW(p->proposal, members + 1);
        BELOW(p->car_model, 5); BELOW(p->pet, 4); BELOW(p->outfit, 5); BELOW(p->degree, 5);
        BELOW(p->party, 4); BELOW(p->office, 5); BELOW(p->title, 5); BELOW(p->home_style, 6);
        if (p->quest == 1) BELOW(p->quest_target, CIV_GOODS);
        if (p->quest == 2 || p->quest == 6) BELOW(p->quest_target, OG_COUNTRIES);
        for (int k = 0; k < CIV_HOLDINGS && p->active; k++) NONE_OR(p->holding_company[k], CIV_COMPANIES);
        for (int k = 0; k < CIV_BONDS; k++) BELOW(p->bond_country[k], OG_COUNTRIES + 1);
        for (int k = 0; k < CIV_PROPERTIES; k++) {
            BELOW(p->property_country[k], OG_COUNTRIES + 1);
            BELOW(p->property_kind[k], 6);
        }
    }
    for (int i = 0; i < CIV_ORDERS; i++) {
        const CivOrder *o = &c->orders[i];
        if (!o->active) continue;
        BELOW(o->seller, members); BELOW(o->country, OG_COUNTRIES); BELOW(o->good, CIV_GOODS);
    }
    for (int i = 0; i < CIV_GUILDS; i++) {
        BELOW(c->guilds[i].leader, members); BELOW(c->guilds[i].country, OG_COUNTRIES); BELOW(c->guilds[i].kind, 6);
    }
    for (int i = 0; i < CIV_BUILDS; i++) {
        if (!c->builds[i].active) continue;
        BELOW(c->builds[i].owner, members); BELOW(c->builds[i].kind, CIV_BUILD_KINDS); BELOW(c->builds[i].turn, 4);
    }
    for (int i = 0; i < CIV_TREATIES; i++) {
        if (!c->treaties[i].active) continue;
        BELOW(c->treaties[i].kind, 5); BELOW(c->treaties[i].proposer, OG_COUNTRIES);
        BELOW(c->treaties[i].members, 1 << OG_COUNTRIES);
    }
    for (int i = 0; i < CIV_MEDIA; i++) {
        NONE_OR(c->media[i].owner, members); BELOW(c->media[i].country, OG_COUNTRIES); BELOW(c->media[i].stance, 4);
    }
    for (int i = 0; i < CIV_ROUTES; i++) {
        const CivRoute *r = &c->routes[i];
        if (!r->active) continue;
        BELOW(r->owner, members); BELOW(r->from, OG_COUNTRIES); BELOW(r->to, OG_COUNTRIES); BELOW(r->good, CIV_GOODS);
    }
    for (int i = 0; i < CIV_AUCTIONS; i++) {
        if (!c->auctions[i].active) continue;
        BELOW(c->auctions[i].item, CIV_COLLECTIBLES); NONE_OR(c->auctions[i].bidder, members);
    }

    BELOW(b->chest_count, OG_BUILD_MAX_CHESTS + 1); BELOW(b->claim_count, OG_BUILD_MAX_CLAIMS + 1);
    for (int i = 0; i < b->chest_count; i++) {
        BELOW(b->chests[i].owner, members);
        for (int k = 0; k < OG_BUILD_CHEST_SLOTS; k++) {
            uint8_t type = b->chests[i].chest.slot_type[k];
            BELOW(type, 3);
            if (type) BELOW(b->chests[i].chest.slot_id[k], type == 1 ? (int)OG_MAT_COUNT : (int)OG_BITEM_COUNT);
        }
    }
    for (int i = 0; i < b->claim_count; i++) BELOW(b->claims[i].owner, members);
    for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++) {
        const OgBuildBlueprint *p = &b->blueprints[i];
        BELOW(p->count, OG_BLUEPRINT_BLOCKS + 1);
        for (int k = 0; p->used && k < p->count; k++) BELOW(p->blocks[k].kind, OG_BLK_COUNT);
    }
#undef BELOW
#undef NONE_OR
}

/* The civilization and the builders go on in this world, and it stays valid. */
static OgWorld *life, *next_life;

static void live(const OgWorld *from) {
    OgWorld *w = life, *trial = next_life;
    char text[200];
    const char *why = "";
    CHECK(og_world_copy(w, from));
    for (int i = 0; i < 6; i++) {
        int actor = (int)pick(w->member_count);
        OgMember *m = &w->members[actor];
        OgAction a = i == 0 ? build_deed(w) : civ_deed(w);
        if (a.type == OG_ACT_CIV) {
            if (pick(2)) enrich(w, actor);
            OgVec3 at = civ_place(w, actor, &a);
            m->x = at.x; m->y = at.y; m->z = at.z;
            (void)civ_do(w, trial, actor, &a);
        } else {
            m->x = a.x + 2.5; m->y = a.y; m->z = a.z + .5;
            if (og_build_validate_action(w, actor, &a, &why)) (void)og_build_execute_action(w, actor, &a);
        }
        CHECK(og_world_validate(w));
    }
    if (!w->civ || !w->civ->rng) return;
    og_civ_day(w);
    CHECK(og_world_validate(w));
    int actor = (int)pick(w->member_count), country = og_civ_player_country(w, actor);
    CHECK(country >= 0 && country < OG_COUNTRIES);
    (void)og_civ_net_worth(w, actor);
    (void)og_civ_shop_price(w, actor, (int)pick(OG_LIFE_ITEMS));
    (void)og_civ_price(w->civ, country, (int)pick(CIV_GOODS));
    (void)og_civ_convert(w->civ, country, (int)pick(OG_COUNTRIES), (uint32_t)odd_number());
    og_civ_phrase(w, country, (int)pick(20), text, sizeof(text));
    CHECK(og_text_valid(text, sizeof(text), true));
}

/* The game has to cope with every world that it accepts. */
static void play(const OgWorld *w) {
    played++;
    CHECK(og_world_validate(w));
    CHECK(all_edits_found(w));
    if (w->civ->rng) check_references(w);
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
    live(w);
}

/* ---------- Running ---------- */

typedef struct {
    const char *name;
    unsigned cases;
    void (*once)(void);
} Part;

static int run_parts(const Part *parts, size_t count, int argc, char **argv) {
    life = og_world_new();
    next_life = og_world_new();
    if (!life || !next_life) return 1;
    double seconds = argc > 1 ? atof(argv[1]) : 0;
    uint64_t seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 1;
    for (size_t i = 0; i < count; i++) {
        if (argc > 3 && strcmp(argv[3], parts[i].name)) continue;
        part_name = parts[i].name;
        double start = og_time();
        played = 0;
        for (part_case = 0; part_case < parts[i].cases || og_time() - start < seconds; part_case++) {
            chance = og_mix64(seed * 1000003 + i) ^ part_case;
            parts[i].once();
        }
        printf("%-12s %8llu cases in %.1f s", part_name, (unsigned long long)part_case, og_time() - start);
        printf(played ? ", %u worlds played\n" : "\n", played);
        fflush(stdout);
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}

#endif
