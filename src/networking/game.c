#include "internal.h"
#include "og/building.h"
#include "og/city.h"
#include "og/civ.h"

void put_vec(OgWriter *w, OgVec3 v) {
    og_put_f64(w, v.x); og_put_f64(w, v.y); og_put_f64(w, v.z);
}
OgVec3 get_vec(OgReader *r) {
    OgVec3 v;
    v.x = og_get_f64(r); v.y = og_get_f64(r); v.z = og_get_f64(r);
    return v;
}

void action_encode(OgWriter *w, const OgAction *a) {
    og_put_u8(w, a->type);
    og_put_i32(w, a->x); og_put_i32(w, a->y); og_put_i32(w, a->z);
    og_put_u8(w, a->material);
    og_put(w, a->target, 32);
    og_put_u32(w, a->amount);
    og_put_str(w, a->text);
}

void action_decode(OgReader *r, OgAction *a) {
    memset(a, 0, sizeof(*a));
    a->type = og_get_u8(r);
    a->x = og_get_i32(r); a->y = og_get_i32(r); a->z = og_get_i32(r);
    a->material = og_get_u8(r);
    og_get(r, a->target, 32);
    a->amount = og_get_u32(r);
    og_get_str(r, a->text, sizeof(a->text));
}

static bool kicked(OgSession *s, const uint8_t key[32]) {
    double now = og_time();
    for (int i = 0; i < OG_MAX_MEMBERS; i++)
        if (s->kicks[i].until > now && same_key(s->kicks[i].key, key)) return true;
    return false;
}

static bool invite_open(const OgInvite *v) {
    return !v->revoked && v->expires > og_unix_time() && v->uses < v->max_uses;
}

bool game_expects_guests(const OgSession *s) {
    for (int i = 0; s->ready && i < s->world->invite_count; i++)
        if (invite_open(&s->world->invites[i])) return true;
    return false;
}

bool game_access(OgSession *s, const uint8_t key[32], const uint8_t *token, uint8_t *role, int *invite) {
    OgWorld *w = s->world;
    *invite = -1;
    int m = og_world_member(w, key);
    if (m >= 0 && w->members[m].banned) return false;

    int valid_invite = -1;
    if (token && !og_is_zero(token, 32)) {
        uint8_t h[32];
        og_hash(h, token, 32);
        for (int i = 0; i < w->invite_count; i++) {
            OgInvite *v = &w->invites[i];
            if (og_equal(v->token_hash, h, 32) && invite_open(v) &&
                (og_is_zero(v->bound_key, 32) || same_key(v->bound_key, key))) {
                valid_invite = i;
                break;
            }
        }
    }

    if (same_key(key, w->owner)) {
        *role = OG_ROLE_OWNER;
        return true;
    }

    bool was_kicked = kicked(s, key);
    if (was_kicked && valid_invite < 0) return false;

    if (m >= 0 && w->members[m].role != OG_ROLE_NONE) {
        const OgMember *p = &w->members[m];
        switch (w->access) {
        case OG_ACCESS_PUBLIC:
        case OG_ACCESS_INVITE:
            *role = p->role;
            return true;
        case OG_ACCESS_FRIENDS:
            if (p->friend_ || p->role >= OG_ROLE_ADMIN) { *role = p->role; return true; }
            return false;
        case OG_ACCESS_PRIVATE:
            if (p->role >= OG_ROLE_ADMIN) { *role = p->role; return true; }
            return false;
        default:
            return false;
        }
    }

    if (w->access == OG_ACCESS_PUBLIC) {
        *role = OG_ROLE_MEMBER;
        if (valid_invite >= 0) {
            *role = w->invites[valid_invite].role;
            *invite = valid_invite;
        }
        return true;
    }
    if (w->access == OG_ACCESS_INVITE && valid_invite >= 0) {
        *role = w->invites[valid_invite].role;
        *invite = valid_invite;
        return true;
    }
    return false;
}

static bool permission(const OgWorld *w, int actor, unsigned perm) {
    const OgMember *m = &w->members[actor];
    if (m->banned || m->role == OG_ROLE_NONE) return false;
    if (m->role >= OG_ROLE_MODERATOR) return true;
    if (m->role == OG_ROLE_MEMBER) return (w->default_permissions & perm) != 0;
    return false;
}

static double distance3(OgVec3 a, OgVec3 b) {
    double x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return sqrt(x * x + y * y + z * z);
}

static bool in_reach(const OgMember *m, double x, double y, double z) {
    OgVec3 eye = {m->x, m->y + 1.6, m->z};
    OgVec3 p = {x, y, z};
    return distance3(eye, p) <= 8.0;
}

static bool can_add(const OgMember *m, unsigned material, uint32_t amount) {
    return material < OG_MAT_COUNT && amount <= 1000000 &&
           m->inventory[material] <= 1000000 - amount;
}

static uint8_t terrain_material(const OgWorld *w, int32_t x, int32_t z, int height) {
    (void)w; (void)x; (void)z;
    if (height <= 0) return OG_MAT_SAND;
    if (height >= 21) return OG_MAT_STONE;
    return OG_MAT_SOIL;
}

#define FAIL(msg) do { *reason = (msg); return false; } while (0)

static bool delivery_reachable(const OgBuilding *b, OgVec3 p) {
    if (og_city_inside(b, p)) return true;
    OgVec3 door = og_city_point(b, 0, -1.0);
    return hypot(p.x - door.x, p.z - door.z) <= 4.0 && fabs(p.y - door.y) < 2.5;
}

static bool choose_delivery(const OgWorld *w, int actor, OgBuilding *out, uint16_t *reward) {
    const OgMember *m = &w->members[actor];
    double best = 1e30;
    bool found = false;
    uint64_t salt = og_mix64((uint64_t)m->life.deliveries * 7919u + (uint64_t)actor * 131u + 17u);
    double ccx, ccz;
    og_country_center(og_country_at(m->x, m->z), &ccx, &ccz);
    int32_t ox = (int32_t)(ccx / OG_CITY_BLOCK), oz = (int32_t)(ccz / OG_CITY_BLOCK);
    for (int32_t bx = ox + OG_CITY_MIN; bx <= ox + OG_CITY_MAX; bx++) {
        for (int32_t bz = oz + OG_CITY_MIN; bz <= oz + OG_CITY_MAX; bz++) {
            for (int slot = 0; slot < 4; slot++) {
                OgBuilding b;
                if (!og_city_building(w->seed, bx, bz, slot, &b) || !og_city_business(&b)) continue;
                double d = hypot(b.x - m->x, b.z - m->z);
                if (d < 65) continue;
                uint64_t h = og_city_hash(w->seed ^ salt, bx * 4 + slot, bz, 991);
                double score = (double)(h % 10000) / 10000.0;
                if (d > 280) score += 2.0 + d / 1000.0;
                if (score < best) {
                    best = score; *out = b; found = true;
                    *reward = (uint16_t)OG_MIN(200, 30 + (int)(d / 4));
                }
            }
        }
    }
    return found;
}

static bool validate_life(OgSession *s, int actor, const OgAction *a, const char **reason) {
    OgWorld *w = s->world;
    OgMember *m = &w->members[actor];
    OgLife *l = &m->life;
    OgVec3 p = {m->x, m->y, m->z};
    switch (a->type) {
    case OG_ACT_ENTER_CAR: {
        OgCar c;
        if (l->driving) FAIL("You are already driving");
        if (!og_city_car(w, a->x, a->z, a->y, &c)) FAIL("That car is not available");
        if (c.driving) FAIL("Someone else is driving that car");
        if (hypot(c.position.x - p.x, c.position.z - p.z) > 3.8 ||
            fabs(c.position.y - p.y) > 2.5) FAIL("Move closer to the car");
        OgVec3 from = {p.x, p.y + 1, p.z};
        OgVec3 dir = {c.position.x - p.x, 0, c.position.z - p.z};
        double len = hypot(dir.x, dir.z);
        if (len > .1) {
            OgHit hit = og_world_raycast(w, from, dir, len);
            if (hit.hit && hit.distance < len - .1) FAIL("The car is behind an obstacle");
        }
        return true;
    }
    case OG_ACT_EXIT_CAR: {
        OgVec3 out;
        if (!l->driving) FAIL("You are not driving");
        if (!og_car_exit(w, p, m->yaw, &out)) FAIL("There is no safe place to exit here");
        return true;
    }
    case OG_ACT_BUY: {
        OgBuilding b;
        if (l->driving) FAIL("Exit the car first");
        if (!og_city_building(w->seed, a->x, a->z, a->y, &b) || !og_city_business(&b))
            FAIL("There is no shop here");
        if (a->amount > 1) FAIL("Unknown item");
        OgVec3 k = og_city_shopkeeper(&b);
        if (!og_city_inside(&b, p) || hypot(k.x - p.x, k.z - p.z) > 4.5)
            FAIL("Move closer to the shopkeeper");
        int item = og_city_business_item(&b, (int)a->amount);
        if (item < 0) FAIL("Unknown item");
        if (l->cash < (uint32_t)og_civ_shop_price(w, actor, item)) FAIL("Not enough cash");
        if (l->items[item] >= 99) FAIL("You cannot carry any more of this item");
        return true;
    }
    case OG_ACT_USE_ITEM:
        if (a->amount >= OG_LIFE_ITEMS || !l->items[a->amount]) FAIL("You do not have that item");
        if (a->amount != OG_ITEM_FLOWERS && l->energy >= 100) FAIL("You are already full of energy");
        return true;
    case OG_ACT_START_DELIVERY: {
        OgBuilding b; uint16_t reward;
        if (l->delivery) FAIL("Finish or cancel your current delivery first");
        if (!choose_delivery(w, actor, &b, &reward)) FAIL("No delivery is available");
        return true;
    }
    case OG_ACT_COMPLETE_DELIVERY: {
        OgBuilding b;
        if (!l->delivery) FAIL("You have no active delivery");
        if (l->driving) FAIL("Exit the car to hand over the delivery");
        if (!og_city_building(w->seed, l->dest_x, l->dest_z, l->dest_slot, &b))
            FAIL("Invalid delivery destination");
        if (!delivery_reachable(&b, p)) FAIL("Go to the delivery destination first");
        if (l->cash > 10000000u || l->reward > 10000000u - l->cash) FAIL("Cash limit reached");
        return true;
    }
    case OG_ACT_CANCEL_DELIVERY:
        if (!l->delivery) FAIL("You have no active delivery");
        return true;
    case OG_ACT_RETURN_HOME:
        if (l->driving) FAIL("Exit the car first");
        return true;
    case OG_ACT_REST: {
        if (l->driving) FAIL("Exit the car first");
        int32_t bx = (int32_t)floor(p.x / OG_CITY_BLOCK), bz = (int32_t)floor(p.z / OG_CITY_BLOCK);
        for (int slot = 0; slot < 4; slot++) {
            OgBuilding b;
            if (og_city_building(w->seed, bx, bz, slot, &b) && b.type == OG_BLD_APARTMENT &&
                b.enterable && og_city_inside(&b, p)) return true;
        }
        FAIL("Rest in an apartment lobby");
    }
    default:
        FAIL("Unknown action");
    }
}

static void execute_life(OgSession *s, int actor, const OgAction *a) {
    OgWorld *w = s->world;
    OgMember *m = &w->members[actor];
    OgLife *l = &m->life;
    switch (a->type) {
    case OG_ACT_ENTER_CAR: {
        OgCar c;
        og_city_car(w, a->x, a->z, a->y, &c);
        if (c.owner >= 0 && c.owner != actor) {
            OgLife *o = &w->members[c.owner].life;
            o->has_car = 0; o->driving = 0;
        }
        l->has_car = 1;
        l->driving = 1;
        l->car_x = c.bx; l->car_z = c.bz; l->car_slot = (uint8_t)c.slot;
        l->park_x = c.position.x; l->park_y = c.position.y; l->park_z = c.position.z;
        l->park_yaw = c.yaw;
        m->x = c.position.x; m->y = c.position.y; m->z = c.position.z;
        m->yaw = c.yaw;
        break;
    }
    case OG_ACT_EXIT_CAR: {
        OgVec3 p = {m->x, m->y, m->z}, out = p;
        og_car_exit(w, p, m->yaw, &out);
        l->driving = 0;
        l->park_x = p.x; l->park_y = p.y; l->park_z = p.z;
        l->park_yaw = m->yaw;
        m->x = out.x; m->y = out.y; m->z = out.z;
        break;
    }
    case OG_ACT_BUY: {
        OgBuilding b;
        og_city_building(w->seed, a->x, a->z, a->y, &b);
        int item = og_city_business_item(&b, (int)a->amount);
        uint32_t price = (uint32_t)og_civ_shop_price(w, actor, item);
        l->cash -= price;
        l->items[item]++;
        if (w->civ && w->civ->rng) {
            CivCountry *n = &w->civ->countries[og_civ_player_country(w, actor)];
            n->treasury = OG_MIN(n->treasury + price * n->tax / 100, 2000000000u);
        }
        break;
    }
    case OG_ACT_USE_ITEM: {
        static const int restore[OG_LIFE_ITEMS] = {25, 60, 40, 0};
        l->items[a->amount]--;
        l->energy = (uint8_t)OG_MIN(100, l->energy + restore[a->amount]);
        if (w->civ && w->civ->rng && w->civ->players[actor].active) {
            CivPlayer *cp = &w->civ->players[actor];
            if (a->amount == OG_ITEM_FLOWERS) {
                if (cp->friends < 200) cp->friends++;
                cp->happiness = (uint8_t)OG_MIN(100, cp->happiness + 3);
            } else cp->hunger = (uint8_t)OG_MIN(100, cp->hunger + restore[a->amount]);
        }
        break;
    }
    case OG_ACT_START_DELIVERY: {
        OgBuilding b; uint16_t reward = 0;
        choose_delivery(w, actor, &b, &reward);
        l->delivery = 1;
        l->dest_x = b.bx; l->dest_z = b.bz; l->dest_slot = (uint8_t)b.slot;
        l->reward = reward;
        break;
    }
    case OG_ACT_COMPLETE_DELIVERY:
        l->cash += l->reward;
        l->delivery = 0;
        l->reward = 0;
        if (l->deliveries < 10000000) l->deliveries++;
        l->energy = (uint8_t)(l->energy > 8 ? l->energy - 8 : 0);
        if (w->civ && w->civ->rng && w->civ->players[actor].active) {
            CivPlayer *cp = &w->civ->players[actor];
            cp->reputation = (uint8_t)OG_MIN(100, cp->reputation + 1);
            cp->skills[CIV_SKILL_TRADE] = (uint8_t)OG_MIN(100, cp->skills[CIV_SKILL_TRADE] + 1);
        }
        break;
    case OG_ACT_CANCEL_DELIVERY:
        l->delivery = 0;
        l->reward = 0;
        break;
    case OG_ACT_REST:
        if (l->energy < 50 && w->civ && w->civ->rng && w->civ->players[actor].active) {
            CivPlayer *cp = &w->civ->players[actor];
            cp->stress = (uint8_t)OG_MAX(0, cp->stress - 5);
        }
        l->energy = 100;
        break;
    case OG_ACT_RETURN_HOME: {
        OgVec3 p = og_city_safe_position(w, og_world_spawn(w));
        m->x = p.x; m->y = p.y; m->z = p.z;
        break;
    }
    default: break;
    }
}

static CivAction civ_action(const OgWorld *w, const OgAction *a) {
    CivAction c = {a->material, a->x, a->y, a->z, a->amount, a->text, og_world_member(w, a->target)};
    return c;
}

bool game_validate(OgSession *s, int actor, const OgAction *a, const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!s || !a || !s->ready) FAIL("Session is not ready");
    OgWorld *w = s->world;
    if (actor < 0 || actor >= w->member_count) FAIL("Unknown player");
    OgMember *m = &w->members[actor];
    if (m->banned || m->role == OG_ROLE_NONE) FAIL("Player has no access");
    if (a->type < OG_ACT_PLACE || a->type > OG_ACT_BLUEPRINT_DELETE) FAIL("Unknown action");
    if (!og_text_valid(a->text, sizeof(a->text), true)) FAIL("Invalid text");
    if (a->type >= OG_ACT_BUILD_PLACE && a->type <= OG_ACT_BLUEPRINT_DELETE)
        return og_build_validate_action(w, actor, a, reason);
    if (a->type >= OG_ACT_ENTER_CAR && a->type <= OG_ACT_RETURN_HOME) return validate_life(s, actor, a, reason);
    if (a->type == OG_ACT_CIV) {
        if (m->role < OG_ROLE_MEMBER) FAIL("Visitors cannot take part in the economy");
        if (a->material < CIV_OP_JOIN || a->material >= CIV_OP_COUNT) FAIL("Unknown action");
        OgWorld *trial = og_world_new();
        if (!trial) FAIL("Out of memory");
        og_world_copy(trial, w);
        CivAction ca = civ_action(trial, a);
        bool ok = og_civ_apply(trial, actor, &ca, reason);
        if (ok && !og_civ_validate(trial->civ, trial->member_count)) {
            ok = false;
            *reason = "That action is not possible right now";
        }
        og_world_delete(trial);
        return ok;
    }

    int target = og_world_member(w, a->target);
    OgMember *t = target >= 0 ? &w->members[target] : NULL;

    switch (a->type) {
    case OG_ACT_PLACE: {
        if (!permission(w, actor, OG_PERM_BUILD)) FAIL("Building is not permitted");
        if (!og_coord_valid(a->x, a->z) || a->y < -512 || a->y > 1024) FAIL("Invalid block coordinates");
        if (a->material == OG_MAT_AIR || a->material >= OG_MAT_COUNT) FAIL("Invalid material");
        if (!in_reach(m, a->x + .5, a->y + .5, a->z + .5)) FAIL("Block is out of reach");
        const OgEdit *e = og_world_edit(w, OG_EDIT_BLOCK, a->x, a->y, a->z);
        if (e && e->value != OG_MAT_AIR) FAIL("Block position is occupied");
        if (!e && w->edit_count >= OG_MAX_EDITS) FAIL("World modification limit reached");
        if (og_build_claimed_by_other(w, actor, a->x, a->y, a->z) && m->role < OG_ROLE_ADMIN)
            FAIL("This area is protected");
        if (!m->inventory[a->material]) FAIL("Not enough material");
        double ground = og_world_height(w, a->x + .5, a->z + .5);
        if (a->y + 1 <= ground) FAIL("Block is below the terrain");
        OgAABB b = {{a->x, a->y, a->z}, {a->x + 1.0, a->y + 1.0, a->z + 1.0}};
        if (a->material != OG_MAT_WATER) {
            for (int i = 0; i < w->member_count; i++) {
                if (!s->players[i].online) continue;
                OgMember *p = &w->members[i];
                OgAABB body = {{p->x - .3, p->y, p->z - .3}, {p->x + .3, p->y + 1.75, p->z + .3}};
                if (og_aabb_intersect(b, body)) FAIL("Block would intersect a player");
            }
        }
        return true;
    }
    case OG_ACT_REMOVE: {
        if (!permission(w, actor, OG_PERM_BUILD)) FAIL("Building is not permitted");
        if (!og_coord_valid(a->x, a->z) || a->y < -512 || a->y > 1024) FAIL("Invalid block coordinates");
        if (!in_reach(m, a->x + .5, a->y + .5, a->z + .5)) FAIL("Block is out of reach");
        const OgEdit *be = og_world_edit(w, OG_EDIT_BUILD, a->x, a->y, a->z);
        if (be && be->value != OG_BLK_AIR) {
            if (be->value >= OG_BLK_COUNT) FAIL("Invalid building block");
            if (!og_build_can_modify(w, actor, a->x, a->y, a->z))
                FAIL("Block belongs to another player");
            return true;
        }
        const OgEdit *e = og_world_edit(w, OG_EDIT_BLOCK, a->x, a->y, a->z);
        if (!e || e->value == OG_MAT_AIR) FAIL("There is no block to remove");
        if (e->owner != actor && m->role < OG_ROLE_ADMIN) FAIL("Block belongs to another player");
        if (og_build_claimed_by_other(w, actor, a->x, a->y, a->z) && m->role < OG_ROLE_ADMIN)
            FAIL("This area is protected");
        if (!can_add(&w->members[e->owner], e->value, 1)) FAIL("Inventory is full");
        return true;
    }
    case OG_ACT_DIG: {
        if (!permission(w, actor, OG_PERM_BUILD)) FAIL("Digging is not permitted");
        if (!og_coord_valid(a->x, a->z)) FAIL("Invalid terrain coordinates");
        const OgEdit *e = og_world_edit(w, OG_EDIT_TERRAIN, a->x, 0, a->z);
        int h = e ? e->height : og_base_height(w->seed, a->x, a->z);
        if (!in_reach(m, a->x, h, a->z)) FAIL("Terrain is out of reach");
        if (h <= -256) FAIL("Terrain cannot be dug deeper");
        if (!e && w->edit_count >= OG_MAX_EDITS) FAIL("World modification limit reached");
        uint8_t mat = terrain_material(w, a->x, a->z, h);
        if (!can_add(m, mat, 1)) FAIL("Inventory is full");
        return true;
    }
    case OG_ACT_COLLECT: {
        if (!permission(w, actor, OG_PERM_COLLECT)) FAIL("Collecting is not permitted");
        OgObject o;
        if (!og_coord_valid(a->x, a->z) || !og_find_object(w, a->x, a->z, &o))
            FAIL("Object is not available");
        if (!in_reach(m, o.x + .5, o.y + .5, o.z + .5)) FAIL("Object is out of reach");
        uint8_t mat, extra = 0; uint32_t amount, extra_amount = 0;
        if (!og_build_gather_reward(w, actor, o.type, &mat, &amount, &extra, &extra_amount))
            FAIL("This object cannot be collected");
        if (!can_add(m, mat, amount)) FAIL("Inventory is full");
        if (extra && extra_amount &&
            w->build && w->build->members[actor].items[extra] > 1000000u - extra_amount)
            FAIL("Inventory is full");
        if (w->edit_count >= OG_MAX_EDITS) FAIL("World modification limit reached");
        return true;
    }
    case OG_ACT_TRANSFER:
        if (!permission(w, actor, OG_PERM_TRADE)) FAIL("Transfers are not permitted");
        if (!t || target == actor || t->banned || t->role == OG_ROLE_NONE) FAIL("Invalid transfer recipient");
        if (a->material == OG_MAT_AIR || a->material >= OG_MAT_COUNT || !a->amount)
            FAIL("Invalid transfer amount");
        if (m->inventory[a->material] < a->amount) FAIL("Not enough material");
        if (!can_add(t, a->material, a->amount)) FAIL("Recipient inventory is full");
        return true;
    case OG_ACT_GIVE_OWNERSHIP: {
        if (!og_coord_valid(a->x, a->z) || a->y < -512 || a->y > 1024) FAIL("Invalid block coordinates");
        const OgEdit *e = og_world_edit(w, OG_EDIT_BLOCK, a->x, a->y, a->z);
        if (!e || e->value == OG_MAT_AIR) FAIL("There is no block at this position");
        if (e->owner != actor && m->role != OG_ROLE_OWNER) FAIL("Only the block owner can transfer ownership");
        if (!t || t->banned || t->role < OG_ROLE_MEMBER) FAIL("Invalid new block owner");
        return true;
    }
    case OG_ACT_SET_ROLE:
        if (!t || target == actor) FAIL("Invalid role target");
        if (a->amount > OG_ROLE_OWNER) FAIL("Invalid role");
        if (t->role == OG_ROLE_OWNER) FAIL("World owner role cannot be changed");
        if (m->role == OG_ROLE_OWNER) {
            if (a->amount == OG_ROLE_OWNER && t->banned) FAIL("Cannot give ownership to a banned player");
            return true;
        }
        if (m->role != OG_ROLE_ADMIN || t->role >= OG_ROLE_ADMIN || a->amount >= OG_ROLE_ADMIN)
            FAIL("Insufficient permission to change role");
        return true;
    case OG_ACT_KICK:
    case OG_ACT_BAN:
    case OG_ACT_UNBAN:
        if (!t || target == actor) FAIL("Invalid moderation target");
        if (m->role < OG_ROLE_MODERATOR || t->role >= m->role)
            FAIL("Insufficient moderation permission");
        if (a->type == OG_ACT_UNBAN && !t->banned) FAIL("Player is not banned");
        return true;
    case OG_ACT_SET_ACCESS:
        if (m->role < OG_ROLE_ADMIN) FAIL("Only administrators can change world access");
        if (a->amount > OG_ACCESS_INVITE) FAIL("Invalid access mode");
        return true;
    case OG_ACT_SET_PERMISSIONS:
        if (m->role < OG_ROLE_ADMIN) FAIL("Only administrators can change permissions");
        if (a->amount & ~7u) FAIL("Invalid permissions");
        return true;
    case OG_ACT_FRIEND:
        if (m->role < OG_ROLE_ADMIN) FAIL("Only administrators can manage friends");
        if (a->amount > 1 || og_is_zero(a->target, 32)) FAIL("Invalid friend");
        if (!t && (!a->amount || w->member_count >= OG_MAX_MEMBERS)) FAIL("Cannot add friend");
        return true;
    case OG_ACT_CHAT:
        if (!og_text_valid(a->text, sizeof(a->text), false)) FAIL("Chat message is empty");
        return true;
    case OG_ACT_REVOKE_INVITES:
        if (m->role < OG_ROLE_ADMIN) FAIL("Only administrators can revoke invitations");
        return true;
    case OG_ACT_ROTATE_KEY:
        FAIL("Key rotation requires proof from both identities");
    default:
        FAIL("Unknown action");
    }
}

static void disconnect_member(OgSession *s, int member, const char *reason) {
    if (member < 0) return;
    if (member == local_index(s)) return;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && c->state == C_ESTABLISHED && same_key(c->key, s->world->members[member].key)) {
            OgWriter w;
            msg_init(&w, M_REJECT);
            og_put_str(&w, reason);
            net_send(s, c, &w, true);
            og_writer_free(&w);
            c->close_after_flush = true;
            c->admitted = false;
            c->synced = false;
        }
    }
    s->players[member].online = false;
}

void session_enforce_access(OgSession *s) {
    if (!s->coordinator) return;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state != C_ESTABLISHED || (!c->admitted && c->purpose != PURPOSE_PEER)) continue;
        int m = og_world_member(s->world, c->key);
        uint8_t role; int inv;
        if (m < 0 || !game_access(s, c->key, NULL, &role, &inv)) {
            if (m >= 0) disconnect_member(s, m, "Access to this world was revoked");
            else net_drop(s, c, true);
        }
    }
}

bool commit_world(OgSession *s, const uint8_t *event, size_t event_len) {
    OgWorld *w = s->world;
    w->sequence = s->replicated->sequence + 1;
    crypto_blake2b_ctx h;
    crypto_blake2b_init(&h, 32);
    crypto_blake2b_update(&h, s->replicated->head, 32);
    uint8_t seq[16];
    for (int i = 0; i < 8; i++) {
        seq[i] = (uint8_t)(w->sequence >> (8 * i));
        seq[8 + i] = (uint8_t)(w->epoch >> (8 * i));
    }
    crypto_blake2b_update(&h, seq, 16);
    if (event && event_len) crypto_blake2b_update(&h, event, event_len);
    crypto_blake2b_final(&h, w->head);

    bool ok = true;
    if (s->persistence) ok = og_persistence_record(s->persistence, w);

    OgWriter delta, msg;
    og_writer_init(&delta, OG_DELTA_BYTES);
    msg_init(&msg, M_DELTA);
    bool changed = false;
    if (ok) ok = og_delta_encode(s->replicated, w, &delta, &changed);
    if (!ok) {
        uint64_t rev = w->revision;
        og_world_copy(w, s->replicated);
        w->revision = rev + 1;
        og_writer_free(&delta); og_writer_free(&msg);
        session_status(s, "World change could not be saved");
        return false;
    }

    og_put_u64(&msg, w->epoch);
    og_put_u64(&msg, s->replicated->sequence);
    og_put(&msg, s->replicated->head, 32);
    og_put_u32(&msg, (uint32_t)delta.len);
    og_put(&msg, delta.data, delta.len);
    og_world_copy(s->replicated, w);
    session_broadcast(s, &msg, true, false);
    og_writer_free(&delta);
    og_writer_free(&msg);
    return true;
}

/* The state of the random numbers belongs to the world, so every guest has it, and a
 * modified game could work out which bet is going to win. The host adds something new. */
void game_shuffle(OgWorld *w) {
    uint64_t fresh = 0;
    if (og_random(&fresh, sizeof(fresh))) w->civ->rng = og_mix64(w->civ->rng ^ fresh);
    if (!w->civ->rng) w->civ->rng = 1;
}

bool game_execute(OgSession *s, int actor, const OgAction *a) {
    const char *reason = "";
    if (!s->coordinator || !authority_can_write(s)) {
        session_status(s, "World is temporarily read-only");
        return false;
    }
    if (!game_validate(s, actor, a, &reason)) {
        session_status(s, "%s", reason);
        return false;
    }
    OgWorld *w = s->world;
    OgMember *m = &w->members[actor];
    int target = og_world_member(w, a->target);
    OgEdit e;
    memset(&e, 0, sizeof(e));
    bool ok = true;

    if (a->type == OG_ACT_CHAT) {
        char line[192];
        snprintf(line, sizeof(line), "%s: %s", m->name, a->text);
        session_event(s, "%s", line);
        OgWriter msg;
        msg_init(&msg, M_CHAT);
        og_put(&msg, m->key, 32);
        og_put_str(&msg, a->text);
        session_broadcast(s, &msg, true, false);
        og_writer_free(&msg);
        return true;
    }

    if (a->type >= OG_ACT_ENTER_CAR && a->type <= OG_ACT_RETURN_HOME) {
        execute_life(s, actor, a);
        if (a->type == OG_ACT_ENTER_CAR || a->type == OG_ACT_EXIT_CAR) {
            PlayerRuntime *p = &s->players[actor];
            p->move_budget = OG_MIN(p->move_budget, 2.0);
            p->from = p->to = (OgVec3){m->x, m->y, m->z};
        }
    }

    switch (a->type) {
    case OG_ACT_CIV: {
        CivAction ca = civ_action(w, a);
        const char *why = "";
        game_shuffle(w);
        ok = og_civ_apply(w, actor, &ca, &why) && og_civ_validate(w->civ, w->member_count);
        if (ok && (ca.op == CIV_OP_TRAVEL || ca.op == CIV_OP_GO_HOME || ca.op == CIV_OP_TAXI || ca.op == CIV_OP_SITE_TRIP)) {
            PlayerRuntime *p = &s->players[actor];
            p->from = p->to = (OgVec3){m->x, m->y, m->z};
        }
        break;
    }
    case OG_ACT_PLACE:
        e.x = a->x; e.y = a->y; e.z = a->z;
        e.kind = OG_EDIT_BLOCK; e.value = a->material; e.owner = (uint8_t)actor;
        ok = og_world_set_edit(w, &e);
        if (ok) m->inventory[a->material]--;
        break;
    case OG_ACT_REMOVE: {
        const OgEdit *be = og_world_edit(w, OG_EDIT_BUILD, a->x, a->y, a->z);
        if (be && be->value != OG_BLK_AIR) {
            const char *why = "";
            ok = og_build_remove_block(w, actor, a->x, a->y, a->z, &why);
            break;
        }
        e = *og_world_edit(w, OG_EDIT_BLOCK, a->x, a->y, a->z);
        uint8_t material = e.value;
        e.value = OG_MAT_AIR;
        ok = og_world_set_edit(w, &e);
        if (ok) w->members[e.owner].inventory[material]++;
        break;
    }
    case OG_ACT_DIG: {
        const OgEdit *old = og_world_edit(w, OG_EDIT_TERRAIN, a->x, 0, a->z);
        int h = old ? old->height : og_base_height(w->seed, a->x, a->z);
        e.x = a->x; e.z = a->z; e.kind = OG_EDIT_TERRAIN;
        e.height = (int16_t)(h - 1); e.owner = (uint8_t)actor;
        ok = og_world_set_edit(w, &e);
        if (ok) m->inventory[terrain_material(w, a->x, a->z, h)]++;
        break;
    }
    case OG_ACT_COLLECT: {
        OgObject o;
        uint8_t mat = 0, extra = 0; uint32_t amount = 0, extra_amount = 0;
        ok = og_find_object(w, a->x, a->z, &o) &&
             og_build_gather_reward(w, actor, o.type, &mat, &amount, &extra, &extra_amount);
        if (ok) {
            e.x = a->x; e.z = a->z; e.kind = OG_EDIT_OBJECT; e.owner = (uint8_t)actor;
            ok = og_world_set_edit(w, &e);
        }
        if (ok) {
            m->inventory[mat] += amount;
            if (extra && extra_amount && !og_build_add_item(w, actor, extra, extra_amount)) ok = false;
        }
        break;
    }
    case OG_ACT_TRANSFER:
        m->inventory[a->material] -= a->amount;
        w->members[target].inventory[a->material] += a->amount;
        break;
    case OG_ACT_GIVE_OWNERSHIP:
        e = *og_world_edit(w, OG_EDIT_BLOCK, a->x, a->y, a->z);
        e.owner = (uint8_t)target;
        ok = og_world_set_edit(w, &e);
        break;
    case OG_ACT_SET_ROLE:
        if (a->amount == OG_ROLE_OWNER) {
            m->role = OG_ROLE_ADMIN;
            w->members[target].role = OG_ROLE_OWNER;
            memcpy(w->owner, w->members[target].key, 32);
        } else {
            w->members[target].role = (uint8_t)a->amount;
        }
        break;
    case OG_ACT_KICK: {
        int slot = 0;
        for (int i = 0; i < OG_MAX_MEMBERS; i++) {
            if (s->kicks[i].until < og_time()) { slot = i; break; }
            if (s->kicks[i].until < s->kicks[slot].until) slot = i;
        }
        memcpy(s->kicks[slot].key, w->members[target].key, 32);
        s->kicks[slot].until = og_time() + 60.0;
        break;
    }
    case OG_ACT_BAN:
        w->members[target].banned = true;
        break;
    case OG_ACT_UNBAN:
        w->members[target].banned = false;
        break;
    case OG_ACT_SET_ACCESS:
        w->access = (uint8_t)a->amount;
        break;
    case OG_ACT_SET_PERMISSIONS:
        w->default_permissions = (uint8_t)a->amount;
        break;
    case OG_ACT_FRIEND:
        if (target < 0) {
            const char *name = a->text[0] && strlen(a->text) < 32 ? a->text : "Friend";
            target = og_world_add_member(w, a->target, name, OG_ROLE_MEMBER);
            if (target < 0) ok = false;
        }
        if (ok) w->members[target].friend_ = a->amount != 0;
        break;
    case OG_ACT_REVOKE_INVITES:
        for (int i = 0; i < w->invite_count; i++) w->invites[i].revoked = true;
        break;
    case OG_ACT_BUILD_PLACE:
    case OG_ACT_BUILD_USE:
    case OG_ACT_BUILD_CRAFT:
    case OG_ACT_BUILD_MODE:
    case OG_ACT_BUILD_CLAIM:
    case OG_ACT_BUILD_UNCLAIM:
    case OG_ACT_BUILD_DEPOSIT:
    case OG_ACT_BUILD_WITHDRAW:
    case OG_ACT_BLUEPRINT_PLACE:
    case OG_ACT_BLUEPRINT_SAVE:
    case OG_ACT_BLUEPRINT_DELETE:
        ok = og_build_execute_action(w, actor, a);
        if (ok && a->type == OG_ACT_BUILD_USE) {
            PlayerRuntime *pr = &s->players[actor];
            pr->from = pr->to = (OgVec3){m->x, m->y, m->z};
        }
        break;
    default:
        ok = a->type >= OG_ACT_ENTER_CAR && a->type <= OG_ACT_RETURN_HOME;
        break;
    }

    if (!ok) {
        og_world_copy(w, s->replicated);
        return false;
    }

    OgWriter event;
    og_writer_init(&event, 512);
    og_put(&event, m->key, 32);
    action_encode(&event, a);
    ok = event.ok && commit_world(s, event.data, event.len);
    og_writer_free(&event);
    if (!ok) return false;

    if (a->type == OG_ACT_KICK)
        disconnect_member(s, target, "You were kicked from the world");
    else if (a->type == OG_ACT_BAN)
        disconnect_member(s, target, "You were banned from the world");

    if (a->type == OG_ACT_SET_ACCESS || a->type == OG_ACT_SET_ROLE ||
        a->type == OG_ACT_FRIEND || a->type == OG_ACT_BAN)
        session_enforce_access(s);
    return true;
}

float wrap_angle(float a) {
    return isfinite(a) ? remainderf(a, 6.28318530718f) : 0;
}

bool game_move(OgSession *s, int actor, OgVec3 pos, float yaw, float pitch) {
    OgWorld *w = s->world;
    if (actor < 0 || actor >= w->member_count) return false;
    OgMember *m = &w->members[actor];
    PlayerRuntime *p = &s->players[actor];
    if (m->banned || m->role == OG_ROLE_NONE) return false;
    if (!isfinite(pos.x) || !isfinite(pos.y) || !isfinite(pos.z) ||
        !isfinite(yaw) || !isfinite(pitch)) return false;
    if (fabs(pos.x) >= OG_WORLD_LIMIT - 2 || fabs(pos.z) >= OG_WORLD_LIMIT - 2 ||
        pos.y < -500 || pos.y > 2048 || fabs(pitch) > 3.2f) return false;
    /* Guests up to version 0.2.1 never finish turning towards a huge angle. */
    yaw = wrap_angle(yaw);

    double now = og_time();
    double elapsed = p->last_move > 0 ? now - p->last_move : 0.1;
    if (elapsed < 0) elapsed = 0;
    p->last_move = now;
    bool driving = m->life.driving != 0;
    double rate = driving ? 36.0 : 12.0;
    if (driving && w->civ && w->civ->rng) rate *= 1.0 + .12 * w->civ->players[actor].car_model;
    double capacity = driving ? 30.0 : 12.0;
    p->move_budget = OG_MIN(capacity, p->move_budget + elapsed * rate);

    OgVec3 old = {m->x, m->y, m->z};
    double dx = pos.x - old.x, dz = pos.z - old.z, dy = pos.y - old.y;
    double horizontal = sqrt(dx * dx + dz * dz);
    double cost = horizontal + (dy > 0 ? dy * 0.5 : 0);
    if (cost > p->move_budget + 0.05) return false;
    if (dy < 0 && -dy > 4.0 + elapsed * 60.0) return false;

    double dist = distance3(old, pos);
    int steps = (int)ceil(dist / (driving ? 0.5 : 0.2));
    if (steps > 200) return false;
    if (driving) {
        float turn = wrap_angle(yaw - m->yaw);
        /* Bound turning as well as translation, allowing for packet loss. */
        if (fabsf(turn) > 1.2f + (float)OG_MIN(elapsed, 2.0) * 3.0f) return false;
        for (int i = 1; i <= steps; i++) {
            double t = (double)i / steps;
            OgVec3 q = {old.x + dx * t, old.y + dy * t, old.z + dz * t};
            double ground = og_world_height(w, q.x, q.z);
            if (fabs(q.y - ground) > 1.0) return false;
            if (og_car_blocked(w, q, m->yaw + turn * (float)t, actor)) return false;
        }
        if (steps == 0 && yaw != m->yaw && og_car_blocked(w, pos, yaw, actor)) return false;
    } else {
        for (int i = 1; i <= steps; i++) {
            double t = (double)i / steps;
            OgVec3 q = {old.x + dx * t, old.y + dy * t, old.z + dz * t};
            if (og_body_blocked(w, q, .3, 1.75)) return false;
            if (q.y + 0.35 < og_world_height(w, q.x, q.z)) return false;
        }
    }

    p->move_budget -= cost;
    if (p->move_budget < 0) p->move_budget = 0;
    m->x = pos.x; m->y = pos.y; m->z = pos.z;
    m->yaw = yaw; m->pitch = pitch;

    /* Movement is streamed separately and persisted periodically. Keep the
     * replication baseline consistent so later world deltas remain applicable. */
    OgMember *base = &s->replicated->members[actor];
    base->x = pos.x; base->y = pos.y; base->z = pos.z;
    base->yaw = yaw; base->pitch = pitch;
    s->movement_dirty = true;
    return true;
}
