#include "og/building.h"
#include "og/physics.h"
#include "og/client.h"

#define BUILD_PI 3.14159265358979323846

static const char *const block_names[OG_BLK_COUNT] = {
    "Air", "Floor", "Wall", "Stairs", "Roof", "Door", "Window",
    "Furniture", "Table", "Chair", "Chest", "Workbench", "Light",
    "Fence", "Path", "Switch", "Lift", "Machine", "Chassis", "Wheel",
    "Motor", "Seat", "Bed", "Trapdoor"
};

static const char *const item_names[OG_BITEM_COUNT] = {
    "None", "Ore", "Plant fiber", "Glass", "Iron", "Lamp", "Switch",
    "Gear", "Axe", "Pickaxe", "Shovel"
};

/* Render material and placement cost for each structural block. */
static const uint8_t block_materials[OG_BLK_COUNT] = {
    OG_MAT_AIR, OG_MAT_WOOD, OG_MAT_BRICK, OG_MAT_WOOD, OG_MAT_ROOF,
    OG_MAT_WOOD, OG_MAT_CLOTH, OG_MAT_WOOD, OG_MAT_WOOD, OG_MAT_WOOD,
    OG_MAT_WOOD, OG_MAT_WOOD, OG_MAT_CRYSTAL, OG_MAT_WOOD, OG_MAT_ROAD,
    OG_MAT_CRYSTAL, OG_MAT_STONE, OG_MAT_STONE, OG_MAT_WOOD, OG_MAT_WOOD,
    OG_MAT_STONE, OG_MAT_CLOTH, OG_MAT_CLOTH, OG_MAT_WOOD
};

static const OgBuildCost block_costs[OG_BLK_COUNT] = {
    {0, 0, 0, 0},
    {OG_MAT_WOOD, 1, 0, 0},              /* Floor */
    {OG_MAT_BRICK, 1, 0, 0},             /* Wall */
    {OG_MAT_WOOD, 1, 0, 0},              /* Stairs */
    {OG_MAT_ROOF, 1, 0, 0},              /* Roof */
    {OG_MAT_WOOD, 2, 0, 0},              /* Door */
    {OG_MAT_SAND, 1, OG_BITEM_GLASS, 1}, /* Window */
    {OG_MAT_WOOD, 2, 0, 0},              /* Furniture */
    {OG_MAT_WOOD, 2, 0, 0},              /* Table */
    {OG_MAT_WOOD, 1, 0, 0},              /* Chair */
    {OG_MAT_WOOD, 3, 0, 0},              /* Chest */
    {OG_MAT_WOOD, 4, 0, 0},              /* Workbench */
    {OG_MAT_CRYSTAL, 1, OG_BITEM_LAMP, 1}, /* Light */
    {OG_MAT_WOOD, 1, 0, 0},              /* Fence */
    {OG_MAT_STONE, 1, 0, 0},             /* Path */
    {OG_MAT_WOOD, 1, OG_BITEM_SWITCH, 1},/* Switch */
    {OG_MAT_WOOD, 2, OG_BITEM_GEAR, 1},  /* Lift */
    {OG_MAT_STONE, 4, OG_BITEM_GEAR, 2}, /* Machine */
    {OG_MAT_WOOD, 4, OG_BITEM_IRON, 2},  /* Chassis */
    {OG_MAT_WOOD, 1, OG_BITEM_IRON, 1},  /* Wheel */
    {OG_MAT_STONE, 2, OG_BITEM_GEAR, 2}, /* Motor */
    {OG_MAT_WOOD, 2, OG_MAT_CLOTH, 1},   /* Seat */
    {OG_MAT_WOOD, 3, OG_MAT_CLOTH, 2},   /* Bed */
    {OG_MAT_WOOD, 2, 0, 0}               /* Trapdoor */
};

static const uint8_t block_connects[OG_BLK_COUNT] = {
    0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

static const OgBuildRecipe recipes[] = {
    /* Glass: sand -> glass (workbench). */
    {.result_kind = 1, .result_id = OG_BITEM_GLASS, .result_count = 1,
     .need_workbench = 1, .input_count = 1, .input = {{0, OG_MAT_SAND, 2}}},
    /* Cloth: plant fiber -> cloth. */
    {.result_kind = 0, .result_id = OG_MAT_CLOTH, .result_count = 1,
     .need_workbench = 0, .input_count = 1, .input = {{1, OG_BITEM_PLANT, 2}}},
    /* Iron: ore -> iron (workbench). */
    {.result_kind = 1, .result_id = OG_BITEM_IRON, .result_count = 1,
     .need_workbench = 1, .input_count = 1, .input = {{1, OG_BITEM_ORE, 2}}},
    /* Lamp: iron + glass (workbench). */
    {.result_kind = 1, .result_id = OG_BITEM_LAMP, .result_count = 1,
     .need_workbench = 1, .input_count = 2,
     .input = {{1, OG_BITEM_IRON, 1}, {1, OG_BITEM_GLASS, 1}}},
    /* Switch: wood + iron (workbench). */
    {.result_kind = 1, .result_id = OG_BITEM_SWITCH, .result_count = 1,
     .need_workbench = 1, .input_count = 2,
     .input = {{0, OG_MAT_WOOD, 1}, {1, OG_BITEM_IRON, 1}}},
    /* Gear: two iron (workbench). */
    {.result_kind = 1, .result_id = OG_BITEM_GEAR, .result_count = 1,
     .need_workbench = 1, .input_count = 1, .input = {{1, OG_BITEM_IRON, 2}}},
    /* Axe: wood + stone (workbench). */
    {.result_kind = 1, .result_id = OG_BITEM_AXE, .result_count = 1,
     .need_workbench = 1, .input_count = 2,
     .input = {{0, OG_MAT_WOOD, 2}, {0, OG_MAT_STONE, 1}}},
    /* Pickaxe: wood + stone (workbench). */
    {.result_kind = 1, .result_id = OG_BITEM_PICK, .result_count = 1,
     .need_workbench = 1, .input_count = 2,
     .input = {{0, OG_MAT_WOOD, 2}, {0, OG_MAT_STONE, 2}}},
    /* Shovel: wood + stone. */
    {.result_kind = 1, .result_id = OG_BITEM_SHOVEL, .result_count = 1,
     .need_workbench = 0, .input_count = 2,
     .input = {{0, OG_MAT_WOOD, 2}, {0, OG_MAT_STONE, 1}}},
    /* Cut stone into bricks. */
    {.result_kind = 0, .result_id = OG_MAT_BRICK, .result_count = 2,
     .need_workbench = 0, .input_count = 1, .input = {{0, OG_MAT_STONE, 2}}},
    /* Cut bricks into roof tiles. */
    {.result_kind = 0, .result_id = OG_MAT_ROOF, .result_count = 2,
     .need_workbench = 0, .input_count = 1, .input = {{0, OG_MAT_BRICK, 1}}}
};

static const int recipe_count = (int)(sizeof(recipes) / sizeof(recipes[0]));

const char *og_build_block_name(int kind) {
    return kind > 0 && kind < OG_BLK_COUNT ? block_names[kind] : "Block";
}

const char *og_build_item_name(int item) {
    return item > 0 && item < OG_BITEM_COUNT ? item_names[item] : "Item";
}

const char *og_build_recipe_name(int recipe) {
    if (recipe < 0 || recipe >= recipe_count) return "Recipe";
    const OgBuildRecipe *r = &recipes[recipe];
    if (r->result_kind == 0) return cl_material_name(r->result_id);
    return og_build_item_name(r->result_id);
}

int og_build_block_count(void) { return OG_BLK_COUNT; }
int og_build_recipe_count(void) { return recipe_count; }
const OgBuildRecipe *og_build_recipe(int index) {
    return index >= 0 && index < recipe_count ? &recipes[index] : NULL;
}

bool og_build_block_cost(int kind, OgBuildCost *cost) {
    if (kind <= 0 || kind >= OG_BLK_COUNT || !cost) return false;
    *cost = block_costs[kind];
    return true;
}

uint8_t og_build_block_material(int kind) {
    return kind > 0 && kind < OG_BLK_COUNT ? block_materials[kind] : OG_MAT_STONE;
}

bool og_build_block_solid(const OgEdit *e) {
    if (!e || e->kind != OG_EDIT_BUILD || e->value == OG_BLK_AIR || e->value >= OG_BLK_COUNT)
        return false;
    if ((e->value == OG_BLK_DOOR || e->value == OG_BLK_TRAPDOOR) &&
        og_build_meta_open((uint16_t)e->height)) return false;
    return true;
}

bool og_build_block_connects(int kind) {
    return kind > 0 && kind < OG_BLK_COUNT && block_connects[kind] != 0;
}

bool og_build_meta_open(uint16_t meta) { return (meta & OG_BLK_META_OPEN) != 0; }
uint16_t og_build_meta_set_open(uint16_t meta, bool open) {
    if (open) meta |= OG_BLK_META_OPEN;
    else meta &= (uint16_t)~OG_BLK_META_OPEN;
    return meta & OG_BLK_META_MAX;
}

void og_build_reset_member(OgBuild *b, int index) {
    if (!b || index < 0 || index >= OG_MAX_MEMBERS) return;
    memset(&b->members[index], 0, sizeof(b->members[index]));
    b->members[index].selected_block = OG_BLK_WALL;
    b->members[index].protection = 1;
}

void og_build_init(OgBuild *b, uint64_t seed) {
    if (!b) return;
    memset(b, 0, sizeof(*b));
    b->magic = OG_BUILD_MAGIC;
    b->initialized = 1;
    b->protection = 1;
    b->rng = (uint32_t)(og_mix64(seed ^ 0x6275696c64ULL) | 1u);
    for (int i = 0; i < OG_MAX_MEMBERS; i++) og_build_reset_member(b, i);
}

static bool stock_id_valid(int kind, int id) {
    if (kind == 1) return id > 0 && id < OG_BITEM_COUNT;
    if (kind == 0) return id > 0 && id < OG_MAT_COUNT;
    return false;
}

bool og_build_validate(const OgBuild *b, int member_count) {
    if (!b || !b->initialized || b->magic != OG_BUILD_MAGIC) return false;
    if (member_count < 0 || member_count > OG_MAX_MEMBERS) return false;
    if (b->protection > 1 || b->chest_count > OG_BUILD_MAX_CHESTS ||
        b->claim_count > OG_BUILD_MAX_CLAIMS) return false;
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        const OgBuildMember *m = &b->members[i];
        if (m->mode > 1 || m->protection > 1 || m->selected_block >= OG_BLK_COUNT) return false;
        for (int k = 0; k < OG_BITEM_COUNT; k++)
            if (m->items[k] > 1000000u) return false;
    }
    for (int i = 0; i < b->chest_count; i++) {
        const OgBuildChest *c = &b->chests[i];
        if (!c->used || c->owner >= member_count) return false;
        if (!og_coord_valid(c->x, c->z) || c->y < -512 || c->y > 1024) return false;
        for (int k = 0; k < OG_BUILD_CHEST_SLOTS; k++) {
            if (c->chest.slot_type[k] == 0) {
                if (c->chest.slot_count[k]) return false;
                continue;
            }
            int kind = c->chest.slot_type[k] - 1;
            if (!stock_id_valid(kind, c->chest.slot_id[k])) return false;
            if (c->chest.slot_count[k] == 0 || c->chest.slot_count[k] > 1000000u) return false;
        }
    }
    for (int i = 0; i < b->claim_count; i++) {
        const OgBuildClaim *c = &b->claims[i];
        if (!c->used || c->owner >= member_count) return false;
        if (!og_coord_valid(c->x0, c->z0) || !og_coord_valid(c->x1, c->z1)) return false;
        if (c->x0 > c->x1 || c->y0 > c->y1 || c->z0 > c->z1) return false;
        if (c->y0 < -512 || c->y1 > 1024) return false;
        if ((int64_t)c->x1 - c->x0 > 256 || (int64_t)c->z1 - c->z0 > 256 ||
            (int64_t)c->y1 - c->y0 > 256) return false;
    }
    for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++) {
        const OgBuildBlueprint *bp = &b->blueprints[i];
        if (!bp->used) continue;
        if (!og_text_valid(bp->name, sizeof(bp->name), false)) return false;
        if (bp->count == 0 || bp->count > OG_BLUEPRINT_BLOCKS) return false;
        for (int k = 0; k < bp->count; k++) {
            if (bp->blocks[k].kind == OG_BLK_AIR || bp->blocks[k].kind >= OG_BLK_COUNT) return false;
            if (bp->blocks[k].meta > OG_BLK_META_MAX) return false;
        }
    }
    return true;
}

bool og_build_is_default(const OgBuild *b) {
    if (!b || !b->initialized) return true;
    if (b->protection != 1 || b->chest_count || b->claim_count) return false;
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        const OgBuildMember *m = &b->members[i];
        if (m->mode != OG_BUILD_MODE_SURVIVAL || m->selected_block != OG_BLK_WALL ||
            m->protection != 1 || m->reserved != 0) return false;
        for (int k = 0; k < OG_BITEM_COUNT; k++)
            if (m->items[k]) return false;
    }
    for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++) if (b->blueprints[i].used) return false;
    return true;
}

bool og_build_encode(const OgBuild *b, OgWriter *w) {
    if (!b || !w || !b->initialized) return false;
    og_put_u32(w, b->magic);
    og_put_u32(w, b->rng);
    og_put_u8(w, b->initialized);
    og_put_u8(w, b->protection);
    og_put_u16(w, b->chest_count);
    og_put_u16(w, b->claim_count);
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        for (int k = 0; k < OG_BITEM_COUNT; k++) og_put_u32(w, b->members[i].items[k]);
        og_put_u8(w, b->members[i].mode);
        og_put_u8(w, b->members[i].selected_block);
        og_put_u8(w, b->members[i].protection);
        og_put_u8(w, b->members[i].reserved);
    }
    for (int i = 0; i < b->chest_count; i++) {
        const OgBuildChest *c = &b->chests[i];
        og_put_i32(w, c->x); og_put_i32(w, c->y); og_put_i32(w, c->z);
        og_put_u8(w, c->used);
        og_put_u8(w, c->owner);
        for (int k = 0; k < OG_BUILD_CHEST_SLOTS; k++) {
            og_put_u8(w, c->chest.slot_type[k]);
            og_put_u8(w, c->chest.slot_id[k]);
            og_put_u32(w, c->chest.slot_count[k]);
        }
    }
    for (int i = 0; i < b->claim_count; i++) {
        const OgBuildClaim *c = &b->claims[i];
        og_put_i32(w, c->x0); og_put_i32(w, c->y0); og_put_i32(w, c->z0);
        og_put_i32(w, c->x1); og_put_i32(w, c->y1); og_put_i32(w, c->z1);
        og_put_u8(w, c->used);
        og_put_u8(w, c->owner);
    }
    for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++) {
        const OgBuildBlueprint *bp = &b->blueprints[i];
        og_put_u8(w, bp->used);
        og_put_str(w, bp->used ? bp->name : "");
        og_put_u16(w, bp->used ? bp->count : 0);
        if (!bp->used) continue;
        for (int k = 0; k < bp->count && k < OG_BLUEPRINT_BLOCKS; k++) {
            og_put_u16(w, (uint16_t)bp->blocks[k].dx);
            og_put_u16(w, (uint16_t)bp->blocks[k].dy);
            og_put_u16(w, (uint16_t)bp->blocks[k].dz);
            og_put_u8(w, bp->blocks[k].kind);
            og_put_u16(w, bp->blocks[k].meta);
        }
    }
    return w->ok;
}

bool og_build_decode(OgBuild *b, OgReader *r) {
    if (!b || !r) return false;
    OgBuild t;
    memset(&t, 0, sizeof(t));
    t.magic = og_get_u32(r);
    t.rng = og_get_u32(r);
    t.initialized = og_get_u8(r);
    t.protection = og_get_u8(r);
    t.chest_count = og_get_u16(r);
    t.claim_count = og_get_u16(r);
    if (!r->ok || t.magic != OG_BUILD_MAGIC || !t.initialized ||
        t.protection > 1 || t.chest_count > OG_BUILD_MAX_CHESTS ||
        t.claim_count > OG_BUILD_MAX_CLAIMS) return false;
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        for (int k = 0; k < OG_BITEM_COUNT; k++) t.members[i].items[k] = og_get_u32(r);
        t.members[i].mode = og_get_u8(r);
        t.members[i].selected_block = og_get_u8(r);
        t.members[i].protection = og_get_u8(r);
        t.members[i].reserved = og_get_u8(r);
    }
    for (int i = 0; i < t.chest_count; i++) {
        OgBuildChest *c = &t.chests[i];
        c->x = og_get_i32(r); c->y = og_get_i32(r); c->z = og_get_i32(r);
        c->used = og_get_u8(r);
        c->owner = og_get_u8(r);
        for (int k = 0; k < OG_BUILD_CHEST_SLOTS; k++) {
            c->chest.slot_type[k] = og_get_u8(r);
            c->chest.slot_id[k] = og_get_u8(r);
            c->chest.slot_count[k] = og_get_u32(r);
        }
    }
    for (int i = 0; i < t.claim_count; i++) {
        OgBuildClaim *c = &t.claims[i];
        c->x0 = og_get_i32(r); c->y0 = og_get_i32(r); c->z0 = og_get_i32(r);
        c->x1 = og_get_i32(r); c->y1 = og_get_i32(r); c->z1 = og_get_i32(r);
        c->used = og_get_u8(r);
        c->owner = og_get_u8(r);
    }
    for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++) {
        OgBuildBlueprint *bp = &t.blueprints[i];
        bp->used = og_get_u8(r);
        if (bp->used > 1) return false;
        og_get_str(r, bp->name, sizeof(bp->name));
        bp->count = og_get_u16(r);
        if (!bp->used) { bp->count = 0; continue; }
        if (!r->ok || bp->count == 0 || bp->count > OG_BLUEPRINT_BLOCKS ||
            !og_text_valid(bp->name, sizeof(bp->name), false)) return false;
        for (int k = 0; k < bp->count; k++) {
            bp->blocks[k].dx = (int16_t)og_get_u16(r);
            bp->blocks[k].dy = (int16_t)og_get_u16(r);
            bp->blocks[k].dz = (int16_t)og_get_u16(r);
            bp->blocks[k].kind = og_get_u8(r);
            bp->blocks[k].meta = og_get_u16(r);
        }
    }
    if (!r->ok) return false;
    *b = t;
    return true;
}

/* ---------- Members ---------- */

int og_build_member_index(const OgWorld *w, const OgMember *m) {
    if (!w || !m) return -1;
    int i = (int)(m - w->members);
    return i >= 0 && i < w->member_count ? i : -1;
}

static int member_index(const OgWorld *w, const OgMember *m) {
    return og_build_member_index(w, m);
}

OgBuildMember *og_build_member(OgWorld *w, const OgMember *member) {
    int i = member_index(w, member);
    if (i < 0 || !w->build) return NULL;
    return &w->build->members[i];
}

const OgBuildMember *og_build_member_const(const OgWorld *w, const OgMember *member) {
    int i = member_index(w, member);
    if (i < 0 || !w->build) return NULL;
    return &w->build->members[i];
}

uint32_t og_build_item_count(const OgWorld *w, int actor, int item) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count ||
        item <= 0 || item >= OG_BITEM_COUNT) return 0;
    return w->build->members[actor].items[item];
}

static uint32_t items_get(const OgWorld *w, int actor, int item) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count ||
        item <= 0 || item >= OG_BITEM_COUNT) return 0;
    return w->build->members[actor].items[item];
}

static uint32_t materials_get(const OgWorld *w, int actor, int mat) {
    if (!w || actor < 0 || actor >= w->member_count || mat <= 0 || mat >= OG_MAT_COUNT)
        return 0;
    return w->members[actor].inventory[mat];
}

bool og_build_add_item(OgWorld *w, int actor, int item, uint32_t amount) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count ||
        item <= 0 || item >= OG_BITEM_COUNT) return false;
    uint32_t *v = &w->build->members[actor].items[item];
    if (amount > 1000000u || *v > 1000000u - amount) return false;
    *v += amount;
    return true;
}

bool og_build_take_item(OgWorld *w, int actor, int item, uint32_t amount) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count ||
        item <= 0 || item >= OG_BITEM_COUNT) return false;
    uint32_t *v = &w->build->members[actor].items[item];
    if (*v < amount) return false;
    *v -= amount;
    return true;
}

static bool stock_add(OgMember *m, OgBuildMember *bm, int kind, int id, uint32_t amount) {
    if (!m || !bm || !stock_id_valid(kind, id) || !amount) return false;
    uint32_t *v = kind == 0 ? &m->inventory[id] : &bm->items[id];
    if (amount > 1000000u || *v > 1000000u - amount) return false;
    *v += amount;
    return true;
}

static bool stock_take(OgMember *m, OgBuildMember *bm, int kind, int id, uint32_t amount) {
    if (!m || !bm || !stock_id_valid(kind, id) || !amount) return false;
    uint32_t *v = kind == 0 ? &m->inventory[id] : &bm->items[id];
    if (*v < amount) return false;
    *v -= amount;
    return true;
}

uint32_t og_build_stock_count(const OgWorld *w, int actor, int kind, int id) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count ||
        !stock_id_valid(kind, id)) return 0;
    return kind == 0 ? w->members[actor].inventory[id] : w->build->members[actor].items[id];
}

bool og_build_add_stock(OgWorld *w, int actor, int kind, int id, uint32_t amount) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count) return false;
    return stock_add(&w->members[actor], &w->build->members[actor], kind, id, amount);
}

bool og_build_take_stock(OgWorld *w, int actor, int kind, int id, uint32_t amount) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count) return false;
    return stock_take(&w->members[actor], &w->build->members[actor], kind, id, amount);
}

int og_build_mode(const OgWorld *w, int actor) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count) return OG_BUILD_MODE_SURVIVAL;
    return w->build->members[actor].mode == OG_BUILD_MODE_CREATIVE ?
           OG_BUILD_MODE_CREATIVE : OG_BUILD_MODE_SURVIVAL;
}

static uint32_t stock_count_world(const OgWorld *w, int actor, int kind, int id) {
    if (!w || !w->build || actor < 0 || actor >= w->member_count ||
        !stock_id_valid(kind, id)) return 0;
    return kind == 0 ? w->members[actor].inventory[id] : w->build->members[actor].items[id];
}

/* ---------- Crafting ---------- */

bool og_build_workbench_near(const OgWorld *w, const OgMember *m) {
    if (!w || !m) return false;
    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        if (e->kind != OG_EDIT_BUILD || e->value != OG_BLK_WORKBENCH) continue;
        double dx = e->x + .5 - m->x, dy = e->y + .5 - (m->y + 1.0), dz = e->z + .5 - m->z;
        if (dx * dx + dy * dy + dz * dz <= 8.0 * 8.0) return true;
    }
    return false;
}

bool og_build_craft(OgWorld *w, int actor, int recipe, uint32_t times,
                    bool near_workbench, const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build) { *reason = "Building state is unavailable"; return false; }
    if (actor < 0 || actor >= w->member_count) { *reason = "Unknown player"; return false; }
    if (recipe < 0 || recipe >= recipe_count) { *reason = "Unknown recipe"; return false; }
    if (!times || times > 100) { *reason = "Invalid craft count"; return false; }
    const OgBuildRecipe *rc = &recipes[recipe];
    if (rc->need_workbench && !near_workbench) {
        *reason = "Stand near a workbench for this recipe";
        return false;
    }
    bool creative = og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE;
    if (!creative) {
        for (int i = 0; i < rc->input_count; i++) {
            const OgBuildStack *in = &rc->input[i];
            uint64_t need = (uint64_t)in->count * times;
            if (need > 1000000u) { *reason = "Recipe needs too many items"; return false; }
            if (stock_count_world(w, actor, in->kind, in->id) < need) {
                *reason = "Not enough ingredients";
                return false;
            }
        }
    }
    uint64_t result_count = (uint64_t)rc->result_count * times;
    if (result_count > 1000000u) { *reason = "Craft result is too large"; return false; }
    if (!creative) {
        for (int i = 0; i < rc->input_count; i++)
            stock_take(&w->members[actor], &w->build->members[actor],
                       rc->input[i].kind, rc->input[i].id,
                       (uint32_t)rc->input[i].count * times);
    }
    if (!stock_add(&w->members[actor], &w->build->members[actor],
                   rc->result_kind, rc->result_id, (uint32_t)result_count)) {
        /* Restore ingredients when the result does not fit. */
        if (!creative) {
            for (int i = 0; i < rc->input_count; i++)
                stock_add(&w->members[actor], &w->build->members[actor],
                          rc->input[i].kind, rc->input[i].id,
                          (uint32_t)rc->input[i].count * times);
        }
        *reason = "Inventory is full";
        return false;
    }
    return true;
}

bool og_build_gather_reward(const OgWorld *w, int actor, uint8_t object_type,
                            uint8_t *material, uint32_t *amount,
                            uint8_t *item, uint32_t *item_amount) {
    if (!w || actor < 0 || actor >= w->member_count) return false;
    const OgBuildMember *bm = w->build ? &w->build->members[actor] : NULL;
    uint8_t mat = 0, it = OG_BITEM_NONE;
    uint32_t amt = 0, iamt = 0;
    switch (object_type) {
    case OG_OBJ_TREE:
        mat = OG_MAT_WOOD; amt = 4 + (bm && bm->items[OG_BITEM_AXE] ? 4 : 0);
        it = OG_BITEM_PLANT; iamt = 1;
        break;
    case OG_OBJ_ROCK:
        mat = OG_MAT_STONE; amt = 3 + (bm && bm->items[OG_BITEM_PICK] ? 2 : 0);
        it = OG_BITEM_ORE; iamt = 1 + (bm && bm->items[OG_BITEM_PICK] ? 1 : 0);
        break;
    case OG_OBJ_GRASS: mat = OG_MAT_LEAVES; amt = 1; it = OG_BITEM_PLANT; iamt = 1; break;
    case OG_OBJ_FLOWER: mat = OG_MAT_FLOWER; amt = 1; it = OG_BITEM_PLANT; iamt = 1; break;
    case OG_OBJ_FURNITURE: mat = OG_MAT_WOOD; amt = 1; break;
    default: return false;
    }
    if (material) *material = mat;
    if (amount) *amount = amt;
    if (item) *item = it;
    if (item_amount) *item_amount = iamt;
    return true;
}

/* ---------- Building blocks ---------- */

static bool can_build_role(const OgWorld *w, int actor) {
    if (!w || actor < 0 || actor >= w->member_count) return false;
    const OgMember *m = &w->members[actor];
    if (m->banned || m->role == OG_ROLE_NONE) return false;
    if (m->role >= OG_ROLE_MODERATOR) return true;
    if (m->role == OG_ROLE_MEMBER) return (w->default_permissions & OG_PERM_BUILD) != 0;
    return false;
}

static bool is_admin_role(const OgWorld *w, int actor) {
    return actor >= 0 && actor < w->member_count &&
           w->members[actor].role >= OG_ROLE_ADMIN;
}

static const OgEdit *edit_at(const OgWorld *w, int32_t x, int32_t y, int32_t z) {
    const OgEdit *b = og_world_edit(w, OG_EDIT_BUILD, x, y, z);
    if (b && b->value != OG_BLK_AIR) return b;
    return NULL;
}

static bool inside_claim(const OgBuildClaim *c, int32_t x, int32_t y, int32_t z) {
    return c && c->used && x >= c->x0 && x <= c->x1 && y >= c->y0 && y <= c->y1 &&
           z >= c->z0 && z <= c->z1;
}

int og_build_claim_at(const OgWorld *w, int32_t x, int32_t y, int32_t z) {
    if (!w || !w->build) return -1;
    for (int i = 0; i < w->build->claim_count; i++)
        if (inside_claim(&w->build->claims[i], x, y, z)) return i;
    return -1;
}

bool og_build_claimed_by_other(const OgWorld *w, int actor, int32_t x, int32_t y, int32_t z) {
    int ci = og_build_claim_at(w, x, y, z);
    if (ci < 0) return false;
    return w->build->claims[ci].owner != actor;
}

bool og_build_can_modify(const OgWorld *w, int actor, int32_t x, int32_t y, int32_t z) {
    if (!w || actor < 0 || actor >= w->member_count) return false;
    if (is_admin_role(w, actor)) return true;
    if (og_build_claimed_by_other(w, actor, x, y, z)) return false;
    const OgEdit *b = og_world_edit(w, OG_EDIT_BUILD, x, y, z);
    if (b && b->value != OG_BLK_AIR && b->owner != actor) return false;
    const OgEdit *m = og_world_edit(w, OG_EDIT_BLOCK, x, y, z);
    if (m && m->value != OG_MAT_AIR && m->owner != actor) return false;
    return true;
}

static bool cost_available(const OgWorld *w, int actor, int kind) {
    if (og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE) return true;
    OgBuildCost cost;
    if (!og_build_block_cost(kind, &cost)) return false;
    if (cost.mat && materials_get(w, actor, cost.mat) < cost.mat_count) return false;
    if (cost.item && items_get(w, actor, cost.item) < cost.item_count) return false;
    return true;
}

static bool cost_consume(OgWorld *w, int actor, int kind) {
    if (og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE) return true;
    OgBuildCost cost;
    if (!og_build_block_cost(kind, &cost)) return false;
    if (cost.mat && !stock_take(&w->members[actor], &w->build->members[actor], 0, cost.mat, cost.mat_count))
        return false;
    if (cost.item && !stock_take(&w->members[actor], &w->build->members[actor], 1, cost.item, cost.item_count)) {
        if (cost.mat) stock_add(&w->members[actor], &w->build->members[actor], 0, cost.mat, cost.mat_count);
        return false;
    }
    return true;
}

static bool cost_refund(OgWorld *w, int actor, int kind) {
    if (og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE) return true;
    OgBuildCost cost;
    if (!og_build_block_cost(kind, &cost)) return false;
    if (cost.mat && !stock_add(&w->members[actor], &w->build->members[actor], 0, cost.mat, cost.mat_count))
        return false;
    if (cost.item && !stock_add(&w->members[actor], &w->build->members[actor], 1, cost.item, cost.item_count))
        return true; /* material refunded; item could not be returned */
    return true;
}

static int conn_neighbor(const OgWorld *w, int32_t x, int32_t y, int32_t z, int kind) {
    const OgEdit *e = edit_at(w, x, y, z);
    return e && e->value == kind ? 1 : 0;
}

bool og_build_meta_for(const OgWorld *w, const OgMember *m, int kind,
                       double yaw, int32_t x, int32_t y, int32_t z,
                       uint16_t *meta) {
    if (!meta || kind <= 0 || kind >= OG_BLK_COUNT) return false;
    int rot = (int)floor((yaw + BUILD_PI * 0.25) / (BUILD_PI * 0.5)) & 3;
    (void)m;
    uint16_t v = (uint16_t)rot;
    if (kind == OG_BLK_LIGHT) v |= OG_BLK_META_ACTIVE;
    if (og_build_block_connects(kind)) {
        uint16_t conn = 0;
        if (conn_neighbor(w, x + 1, y, z, kind)) conn |= 1u;
        if (conn_neighbor(w, x - 1, y, z, kind)) conn |= 2u;
        if (conn_neighbor(w, x, y, z + 1, kind)) conn |= 4u;
        if (conn_neighbor(w, x, y, z - 1, kind)) conn |= 8u;
        v |= (uint16_t)(conn << OG_BLK_META_CONN_SHIFT);
    }
    *meta = v & OG_BLK_META_MAX;
    return true;
}

static bool cell_blocked(const OgWorld *w, const OgMember *m, int32_t x, int32_t y, int32_t z) {
    (void)m;
    OgAABB b = {{x, y, z}, {x + 1.0, y + 1.0, z + 1.0}};
    for (int i = 0; i < w->member_count; i++) {
        const OgMember *p = &w->members[i];
        OgAABB body = {{p->x - .3, p->y, p->z - .3}, {p->x + .3, p->y + 1.75, p->z + .3}};
        if (og_aabb_intersect(b, body)) return true;
    }
    return false;
}

bool og_build_preview(const OgWorld *w, const OgMember *m, int kind,
                      int32_t x, int32_t y, int32_t z, uint16_t meta,
                      const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || !m) { *reason = "World is not ready"; return false; }
    if (kind <= 0 || kind >= OG_BLK_COUNT) { *reason = "Unknown building block"; return false; }
    if (!og_coord_valid(x, z) || y < -512 || y > 1024) { *reason = "Invalid position"; return false; }
    if (meta > OG_BLK_META_MAX) { *reason = "Invalid block orientation"; return false; }
    int actor = member_index(w, m);
    if (actor < 0 || !can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
    const OgEdit *eb = og_world_edit(w, OG_EDIT_BUILD, x, y, z);
    if (eb && eb->value != OG_BLK_AIR) { *reason = "Position is occupied"; return false; }
    const OgEdit *em = og_world_edit(w, OG_EDIT_BLOCK, x, y, z);
    if (em && em->value != OG_MAT_AIR) { *reason = "Position is occupied"; return false; }
    if (!eb && !em && w->edit_count >= OG_MAX_EDITS) { *reason = "World modification limit reached"; return false; }
    double ground = og_world_height(w, x + .5, z + .5);
    if (y + 1 <= ground) { *reason = "Block is below the terrain"; return false; }
    if (og_build_claimed_by_other(w, actor, x, y, z)) { *reason = "This area is protected"; return false; }
    if (!cost_available(w, actor, kind)) { *reason = "Not enough materials"; return false; }
    if (kind != OG_BLK_PATH && kind != OG_BLK_FLOOR && kind != OG_BLK_FENCE && cell_blocked(w, m, x, y, z)) {
        *reason = "Cannot place a block inside a player";
        return false;
    }
    return true;
}

static void update_conns(OgWorld *w, int32_t x, int32_t y, int32_t z) {
    const OgEdit *e = edit_at(w, x, y, z);
    if (!e || !og_build_block_connects(e->value)) return;
    int kind = e->value;
    uint16_t conn = 0;
    if (conn_neighbor(w, x + 1, y, z, kind)) conn |= 1u;
    if (conn_neighbor(w, x - 1, y, z, kind)) conn |= 2u;
    if (conn_neighbor(w, x, y, z + 1, kind)) conn |= 4u;
    if (conn_neighbor(w, x, y, z - 1, kind)) conn |= 8u;
    uint16_t meta = (uint16_t)((uint16_t)e->height & ~OG_BLK_META_CONN_MASK);
    meta |= (uint16_t)(conn << OG_BLK_META_CONN_SHIFT);
    const OgEdit *eb = og_world_edit(w, OG_EDIT_BUILD, x, y, z);
    if (eb) {
        OgEdit copy = *eb;
        copy.height = (int16_t)(meta & OG_BLK_META_MAX);
        if (copy.height != eb->height) og_world_set_edit(w, &copy);
    }
}

static void refresh_conn_around(OgWorld *w, int32_t x, int32_t y, int32_t z) {
    update_conns(w, x, y, z);
    update_conns(w, x + 1, y, z);
    update_conns(w, x - 1, y, z);
    update_conns(w, x, y, z + 1);
    update_conns(w, x, y, z - 1);
}

bool og_build_place_block(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                          int kind, uint16_t meta, const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    if (!og_build_preview(w, &w->members[actor], kind, x, y, z, meta, reason)) return false;
    if (!cost_consume(w, actor, kind)) { *reason = "Not enough materials"; return false; }
    OgEdit e;
    memset(&e, 0, sizeof(e));
    e.x = x; e.y = y; e.z = z;
    e.height = (int16_t)meta;
    e.kind = OG_EDIT_BUILD;
    e.value = (uint8_t)kind;
    e.owner = (uint8_t)actor;
    bool ok = og_world_set_edit(w, &e);
    if (!ok) {
        /* Give the materials back if the world could not store the edit. */
        if (og_build_mode(w, actor) != OG_BUILD_MODE_CREATIVE) cost_refund(w, actor, kind);
        *reason = "Could not store block";
        return false;
    }
    refresh_conn_around(w, x, y, z);
    if (kind == OG_BLK_WORKBENCH) {
        /* Existing edits above are unaffected; nothing else to prepare. */
    }
    return true;
}

static int chest_find(const OgWorld *w, int32_t x, int32_t y, int32_t z) {
    for (int i = 0; i < w->build->chest_count; i++) {
        const OgBuildChest *c = &w->build->chests[i];
        if (c->used && c->x == x && c->y == y && c->z == z) return i;
    }
    return -1;
}

static int chest_create(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z) {
    int found = chest_find(w, x, y, z);
    if (found >= 0) return found;
    if (w->build->chest_count >= OG_BUILD_MAX_CHESTS) return -1;
    int i = w->build->chest_count++;
    memset(&w->build->chests[i], 0, sizeof(w->build->chests[i]));
    w->build->chests[i].used = 1;
    w->build->chests[i].x = x;
    w->build->chests[i].y = y;
    w->build->chests[i].z = z;
    w->build->chests[i].owner = (uint8_t)actor;
    return i;
}

static void chest_compact(OgWorld *w) {
    int out = 0;
    for (int i = 0; i < w->build->chest_count; i++) {
        if (!w->build->chests[i].used) continue;
        if (out != i) w->build->chests[out] = w->build->chests[i];
        out++;
    }
    w->build->chest_count = (uint16_t)out;
}

static bool chest_to_member(OgWorld *w, int actor, OgBuildChest *c) {
    for (int k = 0; k < OG_BUILD_CHEST_SLOTS; k++) {
        if (!c->chest.slot_type[k]) continue;
        int kind = c->chest.slot_type[k] - 1;
        int id = c->chest.slot_id[k];
        uint32_t n = c->chest.slot_count[k];
        if (!stock_add(&w->members[actor], &w->build->members[actor], kind, id, n))
            return false;
        c->chest.slot_type[k] = 0;
        c->chest.slot_id[k] = 0;
        c->chest.slot_count[k] = 0;
    }
    return true;
}

bool og_build_remove_block(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                           const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    const OgEdit *e = edit_at(w, x, y, z);
    if (!e) { *reason = "There is no building block to remove"; return false; }
    if (!og_build_can_modify(w, actor, x, y, z)) {
        *reason = "That block belongs to another player";
        return false;
    }
    if (!can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
    int kind = e->value;
    if (kind == OG_BLK_CHEST) {
        int ci = chest_find(w, x, y, z);
        if (ci >= 0) {
            OgBuildChest temp = w->build->chests[ci];
            if (!chest_to_member(w, actor, &temp)) {
                *reason = "Inventory is full for the chest contents";
                return false;
            }
            w->build->chests[ci].chest = temp.chest;
        }
    }
    OgEdit copy = *e;
    copy.value = OG_BLK_AIR;
    copy.height = 0;
    if (!og_world_set_edit(w, &copy)) { *reason = "Could not update block"; return false; }
    if (kind == OG_BLK_CHEST) {
        int ci = chest_find(w, x, y, z);
        if (ci >= 0) w->build->chests[ci].used = 0;
        chest_compact(w);
    }
    cost_refund(w, actor, kind);
    refresh_conn_around(w, x, y, z);
    return true;
}

static int count_blocks_near(const OgWorld *w, int32_t x, int32_t y, int32_t z,
                             int kind, int range) {
    int n = 0;
    for (int dx = -range; dx <= range; dx++) {
        for (int dy = -range; dy <= range; dy++) {
            for (int dz = -range; dz <= range; dz++) {
                const OgEdit *e = edit_at(w, x + dx, y + dy, z + dz);
                if (e && e->value == kind) n++;
            }
        }
    }
    return n;
}

static bool vehicle_parts_ready(const OgWorld *w, int32_t x, int32_t y, int32_t z) {
    return count_blocks_near(w, x, y, z, OG_BLK_WHEEL, 2) >= 2 &&
           count_blocks_near(w, x, y, z, OG_BLK_MOTOR, 2) >= 1 &&
           count_blocks_near(w, x, y, z, OG_BLK_SEAT, 2) >= 1;
}

bool og_build_use_block(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                        const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    const OgEdit *e = edit_at(w, x, y, z);
    if (!e) { *reason = "There is nothing to use here"; return false; }
    const OgEdit *be = og_world_edit(w, OG_EDIT_BUILD, x, y, z);
    if (!be) { *reason = "There is nothing to use here"; return false; }
    uint16_t meta = (uint16_t)be->height;
    int kind = be->value;
    if (kind == OG_BLK_DOOR || kind == OG_BLK_TRAPDOOR) {
        OgEdit copy = *be;
        copy.height = (int16_t)og_build_meta_set_open(meta, !og_build_meta_open(meta));
        if (!og_world_set_edit(w, &copy)) { *reason = "Could not open door"; return false; }
        return true;
    }
    if (!og_build_can_modify(w, actor, x, y, z)) {
        *reason = "That block belongs to another player";
        return false;
    }
    switch (kind) {
    case OG_BLK_SWITCH: {
        bool on = !(meta & OG_BLK_META_ACTIVE);
        OgEdit copy = *be;
        copy.height = (int16_t)(og_build_meta_set_open(meta, on) |
                                (on ? OG_BLK_META_ACTIVE : 0));
        copy.height = (int16_t)((uint16_t)copy.height & OG_BLK_META_MAX);
        if (!og_world_set_edit(w, &copy)) { *reason = "Could not toggle switch"; return false; }
        for (int dx = -4; dx <= 4; dx++) {
            for (int dy = -4; dy <= 4; dy++) {
                for (int dz = -4; dz <= 4; dz++) {
                    if (!dx && !dy && !dz) continue;
                    const OgEdit *o = edit_at(w, x + dx, y + dy, z + dz);
                    if (!o || (o->value != OG_BLK_DOOR && o->value != OG_BLK_TRAPDOOR &&
                               o->value != OG_BLK_MACHINE && o->value != OG_BLK_LIGHT))
                        continue;
                    OgEdit c = *o;
                    uint16_t m = (uint16_t)o->height;
                    if (o->value == OG_BLK_DOOR || o->value == OG_BLK_TRAPDOOR)
                        m = og_build_meta_set_open(m, on);
                    else
                        m = on ? (uint16_t)(m | OG_BLK_META_ACTIVE) : (uint16_t)(m & ~OG_BLK_META_ACTIVE);
                    c.height = (int16_t)(m & OG_BLK_META_MAX);
                    og_world_set_edit(w, &c);
                }
            }
        }
        return true;
    }
    case OG_BLK_LIGHT:
        if (!og_build_can_modify(w, actor, x, y, z)) {
            *reason = "That block belongs to another player";
            return false;
        }
        {
            OgEdit copy = *be;
            copy.height = (int16_t)((meta ^ OG_BLK_META_ACTIVE) & OG_BLK_META_MAX);
            if (!og_world_set_edit(w, &copy)) { *reason = "Could not toggle light"; return false; }
        }
        return true;
    case OG_BLK_BED:
        if (!og_build_can_modify(w, actor, x, y, z)) {
            *reason = "That bed belongs to another player";
            return false;
        }
        w->members[actor].life.energy = 100;
        return true;
    case OG_BLK_CHEST:
    case OG_BLK_WORKBENCH:
    case OG_BLK_FURNITURE:
    case OG_BLK_TABLE:
    case OG_BLK_CHAIR:
    case OG_BLK_WINDOW:
    case OG_BLK_FENCE:
    case OG_BLK_PATH:
        return true;
    case OG_BLK_LIFT: {
        int32_t best_y = 0;
        int dir = 1;
        for (int pass = 0; pass < 2; pass++) {
            int32_t found = 0;
            if (pass == 0) {
                for (int32_t yy = y + 1; yy <= y + 16 && yy <= 1024; yy++) {
                    const OgEdit *o = edit_at(w, x, yy, z);
                    if (o && o->value == OG_BLK_LIFT) { found = yy; break; }
                }
            } else {
                for (int32_t yy = y - 1; yy >= y - 16 && yy >= -512; yy--) {
                    const OgEdit *o = edit_at(w, x, yy, z);
                    if (o && o->value == OG_BLK_LIFT) { found = yy; break; }
                }
            }
            if (found) { best_y = found; dir = pass == 0 ? 1 : -1; break; }
        }
        if (!best_y) { *reason = "No other lift is aligned with this one"; return false; }
        (void)dir;
        OgVec3 pos = {x + .5, best_y + 1.001, z + .5};
        if (og_body_blocked(w, pos, .3, 1.75)) { *reason = "The lift destination is blocked"; return false; }
        OgMember *m = &w->members[actor];
        m->x = pos.x; m->y = pos.y; m->z = pos.z;
        return true;
    }
    case OG_BLK_MACHINE: {
        bool creative = og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE;
        if (!creative) {
            if (items_get(w, actor, OG_BITEM_ORE) < 2) {
                *reason = "The machine needs 2 ore";
                return false;
            }
            if (items_get(w, actor, OG_BITEM_IRON) >= 1000000) {
                *reason = "Iron storage is full";
                return false;
            }
            og_build_take_item(w, actor, OG_BITEM_ORE, 2);
        }
        if (!og_build_add_item(w, actor, OG_BITEM_IRON, 1)) {
            if (!creative) og_build_add_item(w, actor, OG_BITEM_ORE, 2);
            *reason = "Iron storage is full";
            return false;
        }
        return true;
    }
    case OG_BLK_CHASSIS: {
        if (!(meta & OG_BLK_META_ASSEMBLED)) {
            if (!vehicle_parts_ready(w, x, y, z)) {
                *reason = "Chassis needs 2 wheels, 1 motor and 1 seat nearby";
                return false;
            }
            OgEdit copy = *be;
            copy.height = (int16_t)((meta | OG_BLK_META_ASSEMBLED | OG_BLK_META_ACTIVE) &
                                    OG_BLK_META_MAX);
            if (!og_world_set_edit(w, &copy)) { *reason = "Could not assemble vehicle"; return false; }
            return true;
        }
        OgEdit copy = *be;
        uint16_t m = (uint16_t)(meta ^ OG_BLK_META_ACTIVE);
        copy.height = (int16_t)(m & OG_BLK_META_MAX);
        if (!og_world_set_edit(w, &copy)) { *reason = "Could not toggle engine"; return false; }
        return true;
    }
    default:
        *reason = "There is nothing to use here";
        return false;
    }
}

/* ---------- Chests ---------- */

static bool chest_stock_slot(int kind, int id) { return stock_id_valid(kind, id); }

static int chest_free_slot(const OgBuildChestData *d) {
    for (int i = 0; i < OG_BUILD_CHEST_SLOTS; i++) if (!d->slot_type[i]) return i;
    return -1;
}

bool og_build_chest_deposit(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                            int stock_kind, int stock_id, uint32_t amount,
                            const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    const OgEdit *e = edit_at(w, x, y, z);
    if (!e || e->value != OG_BLK_CHEST) { *reason = "There is no chest here"; return false; }
    if (!og_build_can_modify(w, actor, x, y, z)) { *reason = "That chest belongs to another player"; return false; }
    if (!chest_stock_slot(stock_kind, stock_id) || !amount || amount > 1000000u) {
        *reason = "Invalid chest item";
        return false;
    }
    if (stock_count_world(w, actor, stock_kind, stock_id) < amount) {
        *reason = "Not enough items to store";
        return false;
    }
    int ci = chest_find(w, x, y, z);
    OgBuildChestData old;
    bool existed = ci >= 0;
    if (existed) old = w->build->chests[ci].chest;
    else {
        if (w->build->chest_count >= OG_BUILD_MAX_CHESTS) {
            *reason = "Chest storage limit reached";
            return false;
        }
        memset(&old, 0, sizeof(old));
    }
    OgBuildChestData d = old;
    int slot = -1;
    for (int i = 0; i < OG_BUILD_CHEST_SLOTS; i++) {
        if (d.slot_type[i] == stock_kind + 1 && d.slot_id[i] == stock_id) { slot = i; break; }
    }
    if (slot < 0) slot = chest_free_slot(&d);
    if (slot < 0) { *reason = "Chest is full"; return false; }
    uint32_t existing = slot >= 0 && d.slot_type[slot] ? d.slot_count[slot] : 0;
    if (existing > 1000000u - amount) { *reason = "Chest slot is full"; return false; }
    if (!chest_stock_slot(stock_kind, stock_id)) return false;
    stock_take(&w->members[actor], &w->build->members[actor], stock_kind, stock_id, amount);
    d.slot_type[slot] = (uint8_t)(stock_kind + 1);
    d.slot_id[slot] = (uint8_t)stock_id;
    d.slot_count[slot] = existing + amount;
    if (existed) w->build->chests[ci].chest = d;
    else {
        int ni = chest_create(w, actor, x, y, z);
        if (ni < 0) {
            stock_add(&w->members[actor], &w->build->members[actor], stock_kind, stock_id, amount);
            *reason = "Chest storage limit reached";
            return false;
        }
        w->build->chests[ni].chest = d;
    }
    return true;
}

bool og_build_chest_withdraw(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                             int stock_kind, int stock_id, uint32_t amount,
                             const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    const OgEdit *e = edit_at(w, x, y, z);
    if (!e || e->value != OG_BLK_CHEST) { *reason = "There is no chest here"; return false; }
    if (!og_build_can_modify(w, actor, x, y, z)) { *reason = "That chest belongs to another player"; return false; }
    if (!chest_stock_slot(stock_kind, stock_id) || !amount || amount > 1000000u) {
        *reason = "Invalid chest item";
        return false;
    }
    int ci = chest_find(w, x, y, z);
    if (ci < 0) { *reason = "There is nothing in this chest"; return false; }
    OgBuildChestData *d = &w->build->chests[ci].chest;
    int slot = -1;
    for (int i = 0; i < OG_BUILD_CHEST_SLOTS; i++) {
        if (d->slot_type[i] == stock_kind + 1 && d->slot_id[i] == stock_id) { slot = i; break; }
    }
    if (slot < 0 || d->slot_count[slot] < amount) { *reason = "Not enough items in the chest"; return false; }
    if (!stock_add(&w->members[actor], &w->build->members[actor], stock_kind, stock_id, amount)) {
        *reason = "Inventory is full";
        return false;
    }
    d->slot_count[slot] -= amount;
    if (!d->slot_count[slot]) {
        d->slot_type[slot] = 0;
        d->slot_id[slot] = 0;
    }
    return true;
}

/* ---------- Claims ---------- */

bool og_build_claim_add(OgWorld *w, int actor, int32_t cx, int32_t cy, int32_t cz,
                        int radius, const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    if (!can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
    if (radius < 1 || radius > 32) { *reason = "Claim radius must be 1 to 32"; return false; }
    if (!og_coord_valid(cx, cz) || cy < -512 || cy > 1024) { *reason = "Invalid claim position"; return false; }
    if (w->build->claim_count >= OG_BUILD_MAX_CLAIMS) { *reason = "Claim limit reached"; return false; }
    int32_t x0 = cx - radius, x1 = cx + radius;
    int32_t y0 = cy - 4, y1 = cy + 8;
    int32_t z0 = cz - radius, z1 = cz + radius;
    if (!og_coord_valid(x0, z0) || !og_coord_valid(x1, z1)) { *reason = "Invalid claim area"; return false; }
    if (y0 < -512) y0 = -512;
    if (y1 > 1024) y1 = 1024;
    for (int i = 0; i < w->build->claim_count; i++) {
        const OgBuildClaim *c = &w->build->claims[i];
        if (!c->used) continue;
        bool overlap = !(x1 < c->x0 || x0 > c->x1 || y1 < c->y0 || y0 > c->y1 ||
                         z1 < c->z0 || z0 > c->z1);
        if (overlap) { *reason = "This overlaps another claim"; return false; }
    }
    int slot = w->build->claim_count++;
    memset(&w->build->claims[slot], 0, sizeof(w->build->claims[slot]));
    OgBuildClaim *c = &w->build->claims[slot];
    c->used = 1; c->owner = (uint8_t)actor;
    c->x0 = x0; c->y0 = y0; c->z0 = z0;
    c->x1 = x1; c->y1 = y1; c->z1 = z1;
    return true;
}

bool og_build_claim_remove(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                           const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    int ci = og_build_claim_at(w, x, y, z);
    if (ci < 0) { *reason = "There is no claim here"; return false; }
    if (w->build->claims[ci].owner != actor && !is_admin_role(w, actor)) {
        *reason = "That claim belongs to another player";
        return false;
    }
    w->build->claims[ci].used = 0;
    int out = 0;
    for (int i = 0; i < w->build->claim_count; i++) {
        if (!w->build->claims[i].used) continue;
        if (out != i) w->build->claims[out] = w->build->claims[i];
        out++;
    }
    w->build->claim_count = (uint16_t)out;
    return true;
}

/* ---------- Blueprints ---------- */

static void rotate_meta(uint16_t *meta, int rotation) {
    rotation &= 3;
    if (!rotation) return;
    uint16_t v = *meta;
    uint16_t conn = (v & OG_BLK_META_CONN_MASK) >> OG_BLK_META_CONN_SHIFT;
    uint16_t rot = (v & OG_BLK_META_ROT_MASK);
    rot = (uint16_t)((rot + rotation) & 3);
    uint16_t nc = 0;
    for (int i = 0; i < 4; i++)
        if (conn & (1u << i)) nc |= (uint16_t)(1u << ((i + rotation) & 3));
    v = (uint16_t)((v & ~(OG_BLK_META_ROT_MASK | OG_BLK_META_CONN_MASK)) |
                   rot | (nc << OG_BLK_META_CONN_SHIFT));
    *meta = v & OG_BLK_META_MAX;
}

static bool capture_impl(OgWorld *w, const char *name,
                         int32_t x0, int32_t y0, int32_t z0,
                         int32_t x1, int32_t y1, int32_t z1,
                         bool store, int *slot_out, const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build) { *reason = "World is not ready"; return false; }
    if (x0 > x1) { int32_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }
    if (z0 > z1) { int32_t t = z0; z0 = z1; z1 = t; }
    if (!og_coord_valid(x0, z0) || !og_coord_valid(x1, z1)) { *reason = "Invalid blueprint area"; return false; }
    if (y0 < -512) y0 = -512;
    if (y1 > 1024) y1 = 1024;
    if ((int64_t)x1 - x0 > 255 || (int64_t)y1 - y0 > 255 || (int64_t)z1 - z0 > 255) {
        *reason = "Blueprint area is too large";
        return false;
    }
    const char *use_name = name && *name ? name : "Blueprint";
    if (!og_text_valid(use_name, 32, false)) { *reason = "Invalid blueprint name"; return false; }
    int count = 0;
    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        if (e->kind != OG_EDIT_BUILD || e->value == OG_BLK_AIR) continue;
        if (e->x < x0 || e->x > x1 || e->y < y0 || e->y > y1 || e->z < z0 || e->z > z1) continue;
        count++;
        if (count > OG_BLUEPRINT_BLOCKS) { *reason = "Blueprint holds more than 256 blocks"; return false; }
    }
    if (!count) { *reason = "No building blocks are inside that area"; return false; }
    int slot = -1;
    for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++) {
        if (w->build->blueprints[i].used && !strcmp(w->build->blueprints[i].name, use_name)) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++)
            if (!w->build->blueprints[i].used) { slot = i; break; }
    }
    if (slot < 0) { *reason = "Blueprint library is full"; return false; }
    if (!store) {
        if (slot_out) *slot_out = slot;
        return true;
    }
    OgBuildBlueprint bp;
    memset(&bp, 0, sizeof(bp));
    bp.used = 1;
    og_copy(bp.name, sizeof(bp.name), use_name);
    bp.count = (uint16_t)count;
    int k = 0;
    for (uint32_t i = 0; i < w->edit_count && k < count; i++) {
        const OgEdit *e = &w->edits[i];
        if (e->kind != OG_EDIT_BUILD || e->value == OG_BLK_AIR) continue;
        if (e->x < x0 || e->x > x1 || e->y < y0 || e->y > y1 || e->z < z0 || e->z > z1) continue;
        bp.blocks[k].dx = (int16_t)(e->x - x0);
        bp.blocks[k].dy = (int16_t)(e->y - y0);
        bp.blocks[k].dz = (int16_t)(e->z - z0);
        bp.blocks[k].kind = e->value;
        bp.blocks[k].meta = (uint16_t)e->height & OG_BLK_META_MAX;
        k++;
    }
    bp.count = (uint16_t)k;
    w->build->blueprints[slot] = bp;
    if (slot_out) *slot_out = slot;
    return true;
}

int og_build_blueprint_capture(OgWorld *w, const char *name,
                               int32_t x0, int32_t y0, int32_t z0,
                               int32_t x1, int32_t y1, int32_t z1,
                               const char **reason) {
    int slot = -1;
    if (!capture_impl(w, name, x0, y0, z0, x1, y1, z1, true, &slot, reason))
        return -1;
    return slot;
}

static bool blueprint_place_impl(OgWorld *w, int actor, int index,
                                 int32_t x, int32_t y, int32_t z, int rotation,
                                 bool execute, const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    if (!can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
    if (index < 0 || index >= OG_BUILD_BLUEPRINTS || !w->build->blueprints[index].used) {
        *reason = "Unknown blueprint";
        return false;
    }
    if (rotation < 0 || rotation > 3) rotation = 0;
    if (!og_coord_valid(x, z) || y < -512 || y > 1024) { *reason = "Invalid blueprint position"; return false; }
    const OgBuildBlueprint *bp = &w->build->blueprints[index];
    bool creative = og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE;
    uint32_t need_mat[OG_MAT_COUNT] = {0};
    uint32_t need_item[OG_BITEM_COUNT] = {0};
    uint32_t new_cells = 0;
    for (int i = 0; i < bp->count; i++) {
        int dx = bp->blocks[i].dx, dy = bp->blocks[i].dy, dz = bp->blocks[i].dz;
        int rx = dx, rz = dz;
        if (rotation == 1) { rx = dz; rz = -dx; }
        else if (rotation == 2) { rx = -dx; rz = -dz; }
        else if (rotation == 3) { rx = -dz; rz = dx; }
        int32_t tx = x + rx, ty = y + dy, tz = z + rz;
        int kind = bp->blocks[i].kind;
        if (kind <= 0 || kind >= OG_BLK_COUNT) { *reason = "Blueprint contains an invalid block"; return false; }
        if (!og_coord_valid(tx, tz) || ty < -512 || ty > 1024) { *reason = "Blueprint extends out of bounds"; return false; }
        const OgEdit *eb = og_world_edit(w, OG_EDIT_BUILD, tx, ty, tz);
        const OgEdit *em = og_world_edit(w, OG_EDIT_BLOCK, tx, ty, tz);
        if ((eb && eb->value != OG_BLK_AIR) || (em && em->value != OG_MAT_AIR)) {
            *reason = "Blueprint position is occupied";
            return false;
        }
        if (!eb && !em) {
            new_cells++;
            if (w->edit_count + new_cells > OG_MAX_EDITS) {
                *reason = "World modification limit reached";
                return false;
            }
        }
        if (og_build_claimed_by_other(w, actor, tx, ty, tz)) {
            *reason = "Blueprint overlaps a protected claim";
            return false;
        }
        if (kind != OG_BLK_PATH && kind != OG_BLK_FLOOR && kind != OG_BLK_FENCE &&
            cell_blocked(w, &w->members[actor], tx, ty, tz)) {
            *reason = "Blueprint would overlap a player";
            return false;
        }
        OgBuildCost cost;
        if (og_build_block_cost(kind, &cost)) {
            if (cost.mat) need_mat[cost.mat] += cost.mat_count;
            if (cost.item) need_item[cost.item] += cost.item_count;
        }
    }
    if (!creative) {
        for (int i = 1; i < OG_MAT_COUNT; i++)
            if (need_mat[i] > w->members[actor].inventory[i]) {
                *reason = "Not enough materials for this blueprint";
                return false;
            }
        for (int i = 1; i < OG_BITEM_COUNT; i++)
            if (need_item[i] > w->build->members[actor].items[i]) {
                *reason = "Not enough crafted items for this blueprint";
                return false;
            }
    }
    if (!execute) return true;
    if (!creative) {
        for (int i = 1; i < OG_MAT_COUNT; i++) w->members[actor].inventory[i] -= need_mat[i];
        for (int i = 1; i < OG_BITEM_COUNT; i++) w->build->members[actor].items[i] -= need_item[i];
    }
    for (int i = 0; i < bp->count; i++) {
        int dx = bp->blocks[i].dx, dy = bp->blocks[i].dy, dz = bp->blocks[i].dz;
        int rx = dx, rz = dz;
        if (rotation == 1) { rx = dz; rz = -dx; }
        else if (rotation == 2) { rx = -dx; rz = -dz; }
        else if (rotation == 3) { rx = -dz; rz = dx; }
        int32_t tx = x + rx, ty = y + dy, tz = z + rz;
        uint16_t meta = bp->blocks[i].meta;
        rotate_meta(&meta, rotation);
        OgEdit e;
        memset(&e, 0, sizeof(e));
        e.x = tx; e.y = ty; e.z = tz;
        e.height = (int16_t)meta;
        e.kind = OG_EDIT_BUILD;
        e.value = bp->blocks[i].kind;
        e.owner = (uint8_t)actor;
        if (!og_world_set_edit(w, &e)) {
            /* Roll back cells already placed and return the spent materials. */
            for (int j = 0; j < i; j++) {
                int bdx = bp->blocks[j].dx, bdy = bp->blocks[j].dy, bdz = bp->blocks[j].dz;
                int brx = bdx, brz = bdz;
                if (rotation == 1) { brx = bdz; brz = -bdx; }
                else if (rotation == 2) { brx = -bdx; brz = -bdz; }
                else if (rotation == 3) { brx = -bdz; brz = bdx; }
                OgEdit air;
                memset(&air, 0, sizeof(air));
                air.x = x + brx; air.y = y + bdy; air.z = z + brz;
                air.kind = OG_EDIT_BUILD; air.value = OG_BLK_AIR; air.owner = (uint8_t)actor;
                og_world_set_edit(w, &air);
            }
            if (!creative) {
                for (int m = 1; m < OG_MAT_COUNT; m++)
                    w->members[actor].inventory[m] += need_mat[m];
                for (int it = 1; it < OG_BITEM_COUNT; it++)
                    w->build->members[actor].items[it] += need_item[it];
            }
            *reason = "Could not place blueprint";
            return false;
        }
    }
    for (int i = 0; i < bp->count; i++) {
        int dx = bp->blocks[i].dx, dy = bp->blocks[i].dy, dz = bp->blocks[i].dz;
        int rx = dx, rz = dz;
        if (rotation == 1) { rx = dz; rz = -dx; }
        else if (rotation == 2) { rx = -dx; rz = -dz; }
        else if (rotation == 3) { rx = -dz; rz = dx; }
        refresh_conn_around(w, x + rx, y + dy, z + rz);
    }
    return true;
}

bool og_build_blueprint_place(OgWorld *w, int actor, int index,
                              int32_t x, int32_t y, int32_t z, int rotation,
                              const char **reason) {
    if (!blueprint_place_impl(w, actor, index, x, y, z, rotation, false, reason)) return false;
    return blueprint_place_impl(w, actor, index, x, y, z, rotation, true, reason);
}

static bool blueprint_file_encode(const OgBuildBlueprint *bp, OgWriter *w) {
    og_put(w, "OGBP", 4);
    og_put_u16(w, 1);
    og_put_str(w, bp->name);
    og_put_u16(w, bp->count);
    for (int i = 0; i < bp->count; i++) {
        og_put_u16(w, (uint16_t)bp->blocks[i].dx);
        og_put_u16(w, (uint16_t)bp->blocks[i].dy);
        og_put_u16(w, (uint16_t)bp->blocks[i].dz);
        og_put_u8(w, bp->blocks[i].kind);
        og_put_u16(w, bp->blocks[i].meta);
    }
    if (!w->ok) return false;
    uint8_t h[32];
    og_hash(h, w->data, w->len);
    og_put(w, h, 32);
    return w->ok;
}

static bool blueprint_file_decode(OgBuildBlueprint *bp, const uint8_t *data, size_t len) {
    if (!data || len < 6 || len > 16384) return false;
    OgReader r = og_reader(data, len);
    char magic[4];
    og_get(&r, magic, 4);
    uint16_t version = og_get_u16(&r);
    if (memcmp(magic, "OGBP", 4) || version != 1) return false;
    memset(bp, 0, sizeof(*bp));
    og_get_str(&r, bp->name, sizeof(bp->name));
    bp->count = og_get_u16(&r);
    if (!r.ok || !og_text_valid(bp->name, sizeof(bp->name), false) ||
        bp->count == 0 || bp->count > OG_BLUEPRINT_BLOCKS) return false;
    for (int i = 0; i < bp->count; i++) {
        bp->blocks[i].dx = (int16_t)og_get_u16(&r);
        bp->blocks[i].dy = (int16_t)og_get_u16(&r);
        bp->blocks[i].dz = (int16_t)og_get_u16(&r);
        bp->blocks[i].kind = og_get_u8(&r);
        bp->blocks[i].meta = og_get_u16(&r);
        if (!r.ok || bp->blocks[i].kind == OG_BLK_AIR || bp->blocks[i].kind >= OG_BLK_COUNT ||
            bp->blocks[i].meta > OG_BLK_META_MAX) return false;
    }
    if (!r.ok || r.len - r.pos != 32) return false;
    uint8_t h[32];
    og_hash(h, data, len - 32);
    if (memcmp(h, data + len - 32, 32) != 0) return false;
    bp->used = 1;
    return true;
}

bool og_build_blueprint_export(const OgWorld *w, int index, const char *path) {
    if (!w || !w->build || !path || !*path) return false;
    if (index < 0 || index >= OG_BUILD_BLUEPRINTS || !w->build->blueprints[index].used) return false;
    OgWriter out;
    og_writer_init(&out, 16384);
    bool ok = blueprint_file_encode(&w->build->blueprints[index], &out) &&
              og_file_write_atomic(path, out.data, out.len, false);
    og_writer_free(&out);
    return ok;
}

int og_build_blueprint_import(OgWorld *w, const char *path, const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || !path || !*path) { *reason = "No blueprint file given"; return -1; }
    uint8_t *data = NULL;
    size_t len = 0;
    if (!og_file_read(path, &data, &len, 16384)) { *reason = "Could not read blueprint file"; return -1; }
    OgBuildBlueprint bp;
    bool ok = blueprint_file_decode(&bp, data, len);
    og_free(data);
    if (!ok) { *reason = "Blueprint file is invalid or damaged"; return -1; }
    int slot = -1;
    for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++)
        if (!w->build->blueprints[i].used) { slot = i; break; }
    if (slot < 0) { *reason = "Blueprint library is full"; return -1; }
    w->build->blueprints[slot] = bp;
    return slot;
}

/* ---------- Action validation and execution ---------- */

static bool reach(const OgMember *m, double x, double y, double z, double limit) {
    double dx = x - m->x, dy = y - (m->y + 1.6), dz = z - m->z;
    return dx * dx + dy * dy + dz * dz <= limit * limit;
}

static bool block_reach(const OgMember *m, int32_t x, int32_t y, int32_t z) {
    return reach(m, x + .5, y + .5, z + .5, 8.0);
}

static bool stock_from_action(const OgWorld *w, int actor, uint8_t material,
                              int *kind, int *id, uint32_t *amount) {
    if (material < OG_MAT_COUNT) {
        if (material == OG_MAT_AIR) return false;
        *kind = 0; *id = material;
    } else if (material < OG_MAT_COUNT + OG_BITEM_COUNT) {
        *kind = 1; *id = material - OG_MAT_COUNT;
        if (*id <= 0 || *id >= OG_BITEM_COUNT) return false;
    } else return false;
    if (!*amount || *amount > 1000000u) return false;
    (void)w; (void)actor;
    return true;
}

static bool build_action_is(uint8_t type) {
    return type >= OG_ACT_BUILD_PLACE && type <= OG_ACT_BLUEPRINT_DELETE;
}

bool og_build_validate_action(OgWorld *w, int actor, const OgAction *a, const char **reason) {
    const char *dummy;
    if (!reason) reason = &dummy;
    *reason = "";
    if (!w || !w->build || !a || actor < 0 || actor >= w->member_count) {
        *reason = "Unknown player";
        return false;
    }
    const OgMember *m = &w->members[actor];
    if (m->banned || m->role == OG_ROLE_NONE) { *reason = "Player has no access"; return false; }
    switch (a->type) {
    case OG_ACT_BUILD_PLACE: {
        if (!can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
        if (a->material <= 0 || a->material >= OG_BLK_COUNT) { *reason = "Unknown building block"; return false; }
        if (!block_reach(m, a->x, a->y, a->z)) { *reason = "Block is out of reach"; return false; }
        if (a->amount > OG_BLK_META_MAX) { *reason = "Invalid block orientation"; return false; }
        return og_build_preview(w, m, a->material, a->x, a->y, a->z, (uint16_t)a->amount, reason);
    }
    case OG_ACT_BUILD_USE: {
        const OgEdit *e = edit_at(w, a->x, a->y, a->z);
        if (!e) { *reason = "There is nothing to use here"; return false; }
        if (!block_reach(m, a->x, a->y, a->z)) { *reason = "Block is out of reach"; return false; }
        int kind = e->value;
        if (kind == OG_BLK_DOOR || kind == OG_BLK_TRAPDOOR) return true;
        if (!og_build_can_modify(w, actor, a->x, a->y, a->z)) {
            *reason = "That block belongs to another player";
            return false;
        }
        if (kind == OG_BLK_CHASSIS && !((uint16_t)e->height & OG_BLK_META_ASSEMBLED)) {
            if (!vehicle_parts_ready(w, a->x, a->y, a->z)) {
                *reason = "Chassis needs 2 wheels, 1 motor and 1 seat nearby";
                return false;
            }
            return true;
        }
        if (kind == OG_BLK_MACHINE && og_build_mode(w, actor) != OG_BUILD_MODE_CREATIVE &&
            items_get(w, actor, OG_BITEM_ORE) < 2) {
            *reason = "The machine needs 2 ore";
            return false;
        }
        if (kind == OG_BLK_LIFT) {
            bool found = false;
            for (int32_t yy = a->y + 1; yy <= a->y + 16 && yy <= 1024 && !found; yy++) {
                const OgEdit *o = edit_at(w, a->x, yy, a->z);
                if (o && o->value == OG_BLK_LIFT) {
                    OgVec3 pos = {a->x + .5, yy + 1.001, a->z + .5};
                    found = !og_body_blocked(w, pos, .3, 1.75);
                }
            }
            if (!found) {
                for (int32_t yy = a->y - 1; yy >= a->y - 16 && yy >= -512 && !found; yy--) {
                    const OgEdit *o = edit_at(w, a->x, yy, a->z);
                    if (o && o->value == OG_BLK_LIFT) {
                        OgVec3 pos = {a->x + .5, yy + 1.001, a->z + .5};
                        found = !og_body_blocked(w, pos, .3, 1.75);
                    }
                }
            }
            if (!found) { *reason = "No clear lift destination is aligned"; return false; }
        }
        if (kind != OG_BLK_DOOR && kind != OG_BLK_TRAPDOOR && kind != OG_BLK_SWITCH &&
            kind != OG_BLK_CHEST && kind != OG_BLK_WORKBENCH && kind != OG_BLK_FURNITURE &&
            kind != OG_BLK_TABLE && kind != OG_BLK_CHAIR && kind != OG_BLK_LIGHT &&
            kind != OG_BLK_WINDOW && kind != OG_BLK_FENCE && kind != OG_BLK_PATH &&
            kind != OG_BLK_LIFT && kind != OG_BLK_MACHINE && kind != OG_BLK_CHASSIS &&
            kind != OG_BLK_BED) {
            *reason = "There is nothing to use here";
            return false;
        }
        return true;
    }
    case OG_ACT_BUILD_CRAFT: {
        if (!can_build_role(w, actor)) { *reason = "Crafting is not permitted"; return false; }
        if (a->material >= recipe_count) { *reason = "Unknown recipe"; return false; }
        if (!a->amount || a->amount > 100 || (int)a->amount > 100) { *reason = "Invalid craft count"; return false; }
        const OgBuildRecipe *rc = &recipes[a->material];
        if (rc->need_workbench && !og_build_workbench_near(w, m)) {
            *reason = "Stand near a workbench for this recipe";
            return false;
        }
        if (og_build_mode(w, actor) != OG_BUILD_MODE_CREATIVE) {
            for (int i = 0; i < rc->input_count; i++)
                if ((uint64_t)rc->input[i].count * a->amount >
                    stock_count_world(w, actor, rc->input[i].kind, rc->input[i].id)) {
                    *reason = "Not enough ingredients";
                    return false;
                }
        }
        if ((uint64_t)rc->result_count * a->amount > 1000000u ||
            stock_count_world(w, actor, rc->result_kind, rc->result_id) +
            (uint64_t)rc->result_count * a->amount > 1000000u) {
            *reason = "Inventory is full";
            return false;
        }
        return true;
    }
    case OG_ACT_BUILD_MODE:
        if (a->amount > 1) { *reason = "Unknown build mode"; return false; }
        return true;
    case OG_ACT_BUILD_CLAIM: {
        if (!can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
        if (a->amount < 1 || a->amount > 32) { *reason = "Claim radius must be 1 to 32"; return false; }
        if (!og_coord_valid(a->x, a->z) || a->y < -512 || a->y > 1024) { *reason = "Invalid claim position"; return false; }
        if (!reach(m, a->x + .5, a->y + .5, a->z + .5, 16.0)) {
            *reason = "Claims must be near your position";
            return false;
        }
        if (w->build->claim_count >= OG_BUILD_MAX_CLAIMS) { *reason = "Claim limit reached"; return false; }
        int32_t x0 = a->x - (int32_t)a->amount, x1 = a->x + (int32_t)a->amount;
        int32_t y0 = a->y - 4, y1 = a->y + 8;
        int32_t z0 = a->z - (int32_t)a->amount, z1 = a->z + (int32_t)a->amount;
        if (!og_coord_valid(x0, z0) || !og_coord_valid(x1, z1)) { *reason = "Invalid claim area"; return false; }
        for (int i = 0; i < w->build->claim_count; i++) {
            const OgBuildClaim *c = &w->build->claims[i];
            if (!c->used) continue;
            if (!(x1 < c->x0 || x0 > c->x1 || y1 < c->y0 || y0 > c->y1 ||
                  z1 < c->z0 || z0 > c->z1)) {
                *reason = "This overlaps another claim";
                return false;
            }
        }
        return true;
    }
    case OG_ACT_BUILD_UNCLAIM: {
        int ci = og_build_claim_at(w, a->x, a->y, a->z);
        if (ci < 0) { *reason = "There is no claim here"; return false; }
        if (w->build->claims[ci].owner != actor && !is_admin_role(w, actor)) {
            *reason = "That claim belongs to another player";
            return false;
        }
        return true;
    }
    case OG_ACT_BUILD_DEPOSIT:
    case OG_ACT_BUILD_WITHDRAW: {
        const OgEdit *e = edit_at(w, a->x, a->y, a->z);
        if (!e || e->value != OG_BLK_CHEST) { *reason = "There is no chest here"; return false; }
        if (!block_reach(m, a->x, a->y, a->z)) { *reason = "Chest is out of reach"; return false; }
        if (!og_build_can_modify(w, actor, a->x, a->y, a->z)) {
            *reason = "That chest belongs to another player";
            return false;
        }
        int kind, id;
        uint32_t amount = a->amount;
        if (!stock_from_action(w, actor, a->material, &kind, &id, &amount)) {
            *reason = "Invalid chest item";
            return false;
        }
        if (a->type == OG_ACT_BUILD_DEPOSIT) {
            if (stock_count_world(w, actor, kind, id) < amount) { *reason = "Not enough items to store"; return false; }
            int ci = chest_find(w, a->x, a->y, a->z);
            OgBuildChestData d;
            memset(&d, 0, sizeof(d));
            if (ci >= 0) d = w->build->chests[ci].chest;
            int slot = -1;
            for (int i = 0; i < OG_BUILD_CHEST_SLOTS; i++)
                if (d.slot_type[i] == kind + 1 && d.slot_id[i] == id) { slot = i; break; }
            if (slot < 0) slot = chest_free_slot(&d);
            if (slot < 0) { *reason = "Chest is full"; return false; }
            if (ci < 0 && w->build->chest_count >= OG_BUILD_MAX_CHESTS) {
                *reason = "Chest storage limit reached";
                return false;
            }
            uint32_t existing = d.slot_type[slot] ? d.slot_count[slot] : 0;
            if (existing > 1000000u - amount) { *reason = "Chest slot is full"; return false; }
        } else {
            int ci = chest_find(w, a->x, a->y, a->z);
            if (ci < 0) { *reason = "There is nothing in this chest"; return false; }
            const OgBuildChestData *d = &w->build->chests[ci].chest;
            int slot = -1;
            for (int i = 0; i < OG_BUILD_CHEST_SLOTS; i++)
                if (d->slot_type[i] == kind + 1 && d->slot_id[i] == id) { slot = i; break; }
            if (slot < 0 || d->slot_count[slot] < amount) { *reason = "Not enough items in the chest"; return false; }
            if (stock_count_world(w, actor, kind, id) > 1000000u - amount) {
                *reason = "Inventory is full";
                return false;
            }
        }
        return true;
    }
    case OG_ACT_BLUEPRINT_PLACE: {
        if (!can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
        if (a->material >= OG_BUILD_BLUEPRINTS) { *reason = "Unknown blueprint"; return false; }
        if (a->amount > 3) { *reason = "Invalid blueprint rotation"; return false; }
        if (!reach(m, a->x + .5, a->y + .5, a->z + .5, 12.0)) {
            *reason = "Blueprint is out of reach";
            return false;
        }
        return blueprint_place_impl(w, actor, a->material, a->x, a->y, a->z,
                                    (int)a->amount, false, reason);
    }
    case OG_ACT_BLUEPRINT_SAVE: {
        if (!can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
        int dx = (int)(a->amount & 255u);
        int dy = (int)((a->amount >> 8) & 255u);
        int dz = (int)((a->amount >> 16) & 255u);
        if (dx < 1 || dy < 1 || dz < 1 || dx > 32 || dy > 32 || dz > 32) {
            *reason = "Blueprint selection must be 1 to 32 blocks per side";
            return false;
        }
        if (!og_text_valid(a->text, sizeof(a->text), false)) { *reason = "Invalid blueprint name"; return false; }
        if (!reach(m, a->x + .5, a->y + .5, a->z + .5, 32.0)) {
            *reason = "Blueprint selection is out of reach";
            return false;
        }
        return capture_impl(w, a->text, a->x, a->y, a->z, a->x + dx - 1,
                            a->y + dy - 1, a->z + dz - 1, false, NULL, reason);
    }
    case OG_ACT_BLUEPRINT_DELETE: {
        if (!can_build_role(w, actor)) { *reason = "Building is not permitted"; return false; }
        if (a->material >= OG_BUILD_BLUEPRINTS || !w->build->blueprints[a->material].used) {
            *reason = "Unknown blueprint";
            return false;
        }
        return true;
    }
    default:
        *reason = "Unknown building action";
        return false;
    }
}

bool og_build_execute_action(OgWorld *w, int actor, const OgAction *a) {
    const char *reason = "";
    if (!w || !a) return false;
    switch (a->type) {
    case OG_ACT_BUILD_PLACE:
        return og_build_place_block(w, actor, a->x, a->y, a->z, a->material,
                                    (uint16_t)a->amount, &reason);
    case OG_ACT_BUILD_USE:
        return og_build_use_block(w, actor, a->x, a->y, a->z, &reason);
    case OG_ACT_BUILD_CRAFT:
        return og_build_craft(w, actor, a->material, a->amount,
                              og_build_workbench_near(w, &w->members[actor]), &reason);
    case OG_ACT_BUILD_MODE:
        if (a->amount > 1) return false;
        w->build->members[actor].mode = (uint8_t)a->amount;
        return true;
    case OG_ACT_BUILD_CLAIM:
        return og_build_claim_add(w, actor, a->x, a->y, a->z, (int)a->amount, &reason);
    case OG_ACT_BUILD_UNCLAIM:
        return og_build_claim_remove(w, actor, a->x, a->y, a->z, &reason);
    case OG_ACT_BUILD_DEPOSIT:
    case OG_ACT_BUILD_WITHDRAW: {
        int kind = 0, id = 0;
        uint32_t amount = a->amount;
        if (!stock_from_action(w, actor, a->material, &kind, &id, &amount)) return false;
        if (a->type == OG_ACT_BUILD_DEPOSIT)
            return og_build_chest_deposit(w, actor, a->x, a->y, a->z, kind, id, amount, &reason);
        return og_build_chest_withdraw(w, actor, a->x, a->y, a->z, kind, id, amount, &reason);
    }
    case OG_ACT_BLUEPRINT_PLACE:
        return blueprint_place_impl(w, actor, a->material, a->x, a->y, a->z,
                                    (int)a->amount, true, &reason);
    case OG_ACT_BLUEPRINT_SAVE: {
        int dx = (int)(a->amount & 255u);
        int dy = (int)((a->amount >> 8) & 255u);
        int dz = (int)((a->amount >> 16) & 255u);
        return capture_impl(w, a->text, a->x, a->y, a->z, a->x + dx - 1,
                            a->y + dy - 1, a->z + dz - 1, true, NULL, &reason);
    }
    case OG_ACT_BLUEPRINT_DELETE:
        if (a->material >= OG_BUILD_BLUEPRINTS) return false;
        memset(&w->build->blueprints[a->material], 0, sizeof(w->build->blueprints[a->material]));
        return true;
    default:
        (void)build_action_is;
        return false;
    }
}
