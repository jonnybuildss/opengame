#include "og/world.h"
#include "og/civ.h"
#include "og/building.h"
#include "og/security.h"
#include "og/platform.h"
#include "../src/persistence/delta.h"
#include "../src/rendering/building_render.h"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); } } while (0)

static OgWorld *make_world(uint64_t seed, OgIdentity *owner, int *out_actor1) {
    memset(owner, 0, sizeof(*owner));
    uint8_t s[32] = {0};
    s[0] = 7; s[1] = 9;
    if (!og_identity_from_seed(owner, s, "Builder")) return NULL;
    OgWorld *w = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    if (!w) return NULL;
    if (!og_world_init(w, "Build Test", seed, owner)) {
        og_world_free(w); og_free(w); return NULL;
    }
    uint8_t key[32] = {0};
    key[0] = 3; key[1] = 4; key[2] = 5;
    *out_actor1 = og_world_add_member(w, key, "Friend", OG_ROLE_MEMBER);
    return w;
}

static void free_world(OgWorld *w) {
    if (!w) return;
    og_world_free(w);
    og_free(w);
}

static void at(OgWorld *w, int actor, double x, double y, double z) {
    if (actor < 0 || actor >= w->member_count) return;
    w->members[actor].x = x;
    w->members[actor].y = y;
    w->members[actor].z = z;
}

static bool run_action(OgWorld *w, int actor, OgAction *a, const char **why) {
    const char *reason = "";
    if (!og_build_validate_action(w, actor, a, &reason)) {
        if (why) *why = reason;
        return false;
    }
    bool ok = og_build_execute_action(w, actor, a);
    if (!ok && why) *why = "execute failed";
    return ok;
}

static bool set_block(OgWorld *w, int32_t x, int32_t y, int32_t z, int kind,
                      uint16_t meta, int owner) {
    OgEdit e;
    memset(&e, 0, sizeof(e));
    e.x = x; e.y = y; e.z = z;
    e.kind = OG_EDIT_BUILD;
    e.value = (uint8_t)kind;
    e.height = (int16_t)meta;
    e.owner = (uint8_t)owner;
    return og_world_set_edit(w, &e);
}

static bool place(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                  int kind, uint16_t meta) {
    OgAction a;
    memset(&a, 0, sizeof(a));
    a.type = OG_ACT_BUILD_PLACE;
    a.x = x; a.y = y; a.z = z;
    a.material = (uint8_t)kind;
    a.amount = meta;
    return run_action(w, actor, &a, NULL);
}

static void test_blocks(OgWorld *w, int actor) {
    at(w, actor, .5, 90, .5);
    OgAction mode;
    memset(&mode, 0, sizeof(mode));
    mode.type = OG_ACT_BUILD_MODE;
    mode.amount = OG_BUILD_MODE_CREATIVE;
    CHECK(run_action(w, actor, &mode, NULL));
    CHECK(og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE);

    /* Structural walls place and connect to neighbours. */
    CHECK(place(w, actor, 3, 90, 0, OG_BLK_WALL, 0));
    CHECK(place(w, actor, 4, 90, 0, OG_BLK_WALL, 0));
    const OgEdit *w1 = og_world_edit(w, OG_EDIT_BUILD, 3, 90, 0);
    const OgEdit *w2 = og_world_edit(w, OG_EDIT_BUILD, 4, 90, 0);
    CHECK(w1 && w1->value == OG_BLK_WALL && w1->owner == actor);
    CHECK(w2 && w2->value == OG_BLK_WALL);
    CHECK(w1 && ((w1->height & OG_BLK_META_CONN_MASK) ==
                 (uint16_t)(1u << OG_BLK_META_CONN_SHIFT)));
    CHECK(og_world_solid(w, 3, 90, 0));
    CHECK(og_build_block_material(OG_BLK_WALL) == OG_MAT_BRICK);

    /* Occupied cells and players block placement. */
    CHECK(!place(w, actor, 3, 90, 0, OG_BLK_WALL, 0));
    CHECK(!place(w, actor, 0, 90, 0, OG_BLK_WALL, 0));
    const char *why = "";
    CHECK(!og_build_preview(w, &w->members[actor], OG_BLK_WALL, 3, 90, 0, 0, &why));
    CHECK(why && *why);

    /* Doors open and close, changing collision. */
    CHECK(place(w, actor, 5, 90, 0, OG_BLK_DOOR, 0));
    const char *reason = "";
    CHECK(og_build_use_block(w, actor, 5, 90, 0, &reason));
    const OgEdit *door = og_world_edit(w, OG_EDIT_BUILD, 5, 90, 0);
    CHECK(door && og_build_meta_open((uint16_t)door->height));
    CHECK(!og_world_solid(w, 5, 90, 0));
    CHECK(og_build_use_block(w, actor, 5, 90, 0, &reason));
    door = og_world_edit(w, OG_EDIT_BUILD, 5, 90, 0);
    CHECK(door && !og_build_meta_open((uint16_t)door->height));
    CHECK(og_world_solid(w, 5, 90, 0));

    /* Trapdoors open like doors, beds restore energy and lights toggle. */
    at(w, actor, 4.5, 90, .5);
    CHECK(place(w, actor, 4, 92, 0, OG_BLK_TRAPDOOR, 0));
    CHECK(og_world_solid(w, 4, 92, 0));
    CHECK(og_build_use_block(w, actor, 4, 92, 0, &reason));
    const OgEdit *trap = og_world_edit(w, OG_EDIT_BUILD, 4, 92, 0);
    CHECK(trap && og_build_meta_open((uint16_t)trap->height));
    CHECK(!og_world_solid(w, 4, 92, 0));
    CHECK(og_build_use_block(w, actor, 4, 92, 0, &reason));
    CHECK(og_world_solid(w, 4, 92, 0));
    CHECK(place(w, actor, 5, 92, 0, OG_BLK_BED, 0));
    w->members[actor].life.energy = 15;
    CHECK(og_build_use_block(w, actor, 5, 92, 0, &reason));
    CHECK(w->members[actor].life.energy == 100);
    CHECK(place(w, actor, 6, 92, 0, OG_BLK_LIGHT, 0));
    CHECK(og_build_use_block(w, actor, 6, 92, 0, &reason));
    const OgEdit *lamp = og_world_edit(w, OG_EDIT_BUILD, 6, 92, 0);
    CHECK(lamp && ((uint16_t)lamp->height & OG_BLK_META_ACTIVE));
    uint16_t auto_meta = 0;
    CHECK(og_build_meta_for(w, &w->members[actor], OG_BLK_LIGHT, 0, 0, 0, 0, &auto_meta));
    CHECK(auto_meta & OG_BLK_META_ACTIVE);
    CHECK(OG_BLK_COUNT == 24 && og_build_block_name(OG_BLK_TRAPDOOR)[0] == 'T');

    /* Switch toggles nearby doors and machines. */
    at(w, actor, 5.5, 90, .5);
    CHECK(place(w, actor, 7, 90, 0, OG_BLK_SWITCH, 0));
    CHECK(place(w, actor, 8, 90, 0, OG_BLK_DOOR, 0));
    CHECK(og_build_use_block(w, actor, 7, 90, 0, &reason));
    const OgEdit *sdoor = og_world_edit(w, OG_EDIT_BUILD, 8, 90, 0);
    CHECK(sdoor && og_build_meta_open((uint16_t)sdoor->height));

    /* Lifts move the player between aligned platforms. */
    CHECK(place(w, actor, 3, 92, 0, OG_BLK_LIFT, 0));
    CHECK(place(w, actor, 3, 95, 0, OG_BLK_LIFT, 0));
    at(w, actor, 5.5, 90, .5);
    CHECK(og_build_use_block(w, actor, 3, 92, 0, &reason));
    CHECK(w->members[actor].y > 95 || !strcmp(reason, "No other lift is aligned with this one"));
    CHECK(w->members[actor].y > 95.5);

    /* Machine converts 2 ore into 1 iron in survival. */
    at(w, actor, 3.5, 93, .5);
    memset(&mode, 0, sizeof(mode));
    mode.type = OG_ACT_BUILD_MODE;
    mode.amount = OG_BUILD_MODE_SURVIVAL;
    CHECK(run_action(w, actor, &mode, NULL));
    CHECK(set_block(w, 3, 94, 0, OG_BLK_MACHINE, 0, actor));
    CHECK(og_build_add_item(w, actor, OG_BITEM_ORE, 2));
    CHECK(og_build_use_block(w, actor, 3, 94, 0, &reason));
    CHECK(og_build_item_count(w, actor, OG_BITEM_ORE) == 0);
    CHECK(og_build_item_count(w, actor, OG_BITEM_IRON) == 1);
    CHECK(!og_build_use_block(w, actor, 3, 94, 0, &reason));

    /* Buildable vehicle: chassis assembles with wheels, motor and seat nearby. */
    at(w, actor, 10.5, 90, 30.5);
    CHECK(set_block(w, 10, 90, 30, OG_BLK_CHASSIS, 0, actor));
    CHECK(set_block(w, 11, 90, 30, OG_BLK_WHEEL, 0, actor));
    CHECK(set_block(w, 9, 90, 30, OG_BLK_WHEEL, 0, actor));
    CHECK(set_block(w, 10, 90, 31, OG_BLK_MOTOR, 0, actor));
    CHECK(set_block(w, 10, 90, 29, OG_BLK_SEAT, 0, actor));
    CHECK(og_build_use_block(w, actor, 10, 90, 30, &reason));
    const OgEdit *chassis = og_world_edit(w, OG_EDIT_BUILD, 10, 90, 30);
    CHECK(chassis && ((uint16_t)chassis->height & OG_BLK_META_ASSEMBLED));
    CHECK(((uint16_t)chassis->height & OG_BLK_META_ACTIVE));
    CHECK(og_build_use_block(w, actor, 10, 90, 30, &reason));
    chassis = og_world_edit(w, OG_EDIT_BUILD, 10, 90, 30);
    CHECK(chassis && !((uint16_t)chassis->height & OG_BLK_META_ACTIVE));
}

static void test_survival_and_crafting(OgWorld *w, int actor) {
    at(w, actor, 12.5, 90, 32.5);
    OgAction mode;
    memset(&mode, 0, sizeof(mode));
    mode.type = OG_ACT_BUILD_MODE;
    mode.amount = OG_BUILD_MODE_SURVIVAL;
    CHECK(run_action(w, actor, &mode, NULL));

    /* Placing consumes and removing refunds material blocks. */
    uint32_t brick = w->members[actor].inventory[OG_MAT_BRICK];
    CHECK(og_build_add_stock(w, actor, 0, OG_MAT_BRICK, 1));
    CHECK(place(w, actor, 12, 90, 30, OG_BLK_WALL, 0));
    CHECK(w->members[actor].inventory[OG_MAT_BRICK] == brick);
    const char *why = "";
    CHECK(og_build_remove_block(w, actor, 12, 90, 30, &why));
    CHECK(w->members[actor].inventory[OG_MAT_BRICK] == brick + 1);
    CHECK(!og_build_remove_block(w, actor, 12, 90, 30, &why));

    /* Gather rewards improve with tools. */
    CHECK(og_build_add_item(w, actor, OG_BITEM_AXE, 1));
    CHECK(og_build_add_item(w, actor, OG_BITEM_PICK, 1));
    uint8_t mat = 0, item = 0;
    uint32_t amount = 0, iamount = 0;
    CHECK(og_build_gather_reward(w, actor, OG_OBJ_TREE, &mat, &amount, &item, &iamount));
    CHECK(mat == OG_MAT_WOOD && amount == 8 && item == OG_BITEM_PLANT && iamount == 1);
    CHECK(og_build_gather_reward(w, actor, OG_OBJ_ROCK, &mat, &amount, &item, &iamount));
    CHECK(mat == OG_MAT_STONE && amount == 5 && item == OG_BITEM_ORE && iamount == 2);

    /* Hand crafting: cloth from plants. */
    memset(&w->members[actor].inventory[0], 0, sizeof(w->members[actor].inventory));
    for (int i = 0; i < OG_BITEM_COUNT; i++) w->build->members[actor].items[i] = 0;
    CHECK(og_build_add_item(w, actor, OG_BITEM_PLANT, 2));
    const char *reason = "";
    CHECK(og_build_craft(w, actor, 1, 1, false, &reason));
    CHECK(w->members[actor].inventory[OG_MAT_CLOTH] == 1);
    CHECK(og_build_item_count(w, actor, OG_BITEM_PLANT) == 0);

    /* Glass needs a workbench and consumes sand. */
    CHECK(og_build_add_stock(w, actor, 0, OG_MAT_SAND, 2));
    CHECK(!og_build_craft(w, actor, 0, 1, false, &reason));
    CHECK(set_block(w, 13, 90, 30, OG_BLK_WORKBENCH, 0, actor));
    CHECK(og_build_workbench_near(w, &w->members[actor]));
    CHECK(og_build_craft(w, actor, 0, 1, true, &reason));
    CHECK(w->members[actor].inventory[OG_MAT_SAND] == 0);
    CHECK(og_build_item_count(w, actor, OG_BITEM_GLASS) == 1);

    /* Action level crafting also works. */
    OgAction craft;
    memset(&craft, 0, sizeof(craft));
    craft.type = OG_ACT_BUILD_CRAFT;
    craft.material = 2; /* iron */
    craft.amount = 1;
    CHECK(!run_action(w, actor, &craft, &why)); /* no ore yet */
    CHECK(og_build_add_item(w, actor, OG_BITEM_ORE, 2));
    CHECK(run_action(w, actor, &craft, &why));
    CHECK(og_build_item_count(w, actor, OG_BITEM_IRON) == 1);
}

/* What a player owns: nothing, or exactly what this kind of block costs. */
static void own(OgWorld *w, int actor, const OgBuildCost *cost) {
    memset(w->members[actor].inventory, 0, sizeof(w->members[actor].inventory));
    memset(w->build->members[actor].items, 0, sizeof(w->build->members[actor].items));
    for (int i = 0; cost && i < 2; i++)
        if (cost->need[i].count)
            CHECK(og_build_add_stock(w, actor, cost->need[i].kind, cost->need[i].id, cost->need[i].count));
}

static uint32_t owned(const OgWorld *w, int actor) {
    uint32_t n = 0;
    for (int i = 0; i < OG_MAT_COUNT; i++) n += w->members[actor].inventory[i];
    for (int i = 0; i < OG_BITEM_COUNT; i++) n += w->build->members[actor].items[i];
    return n;
}

/* In survival, every block can be paid for, and it costs the same in a blueprint. */
static void test_costs(OgWorld *w, int actor) {
    OgAction mode;
    memset(&mode, 0, sizeof(mode));
    mode.type = OG_ACT_BUILD_MODE;
    mode.amount = OG_BUILD_MODE_SURVIVAL;
    CHECK(run_action(w, actor, &mode, NULL));
    at(w, actor, 62.5, 90, 60.5);
    const char *why = "";
    for (int kind = 1; kind < OG_BLK_COUNT; kind++) {
        OgBuildCost cost;
        CHECK(og_build_block_cost(kind, &cost) && cost.need[0].count);
        uint32_t price = cost.need[0].count + cost.need[1].count;
        own(w, actor, NULL);
        CHECK(!place(w, actor, 60, 92, 60, kind, 0));
        own(w, actor, &cost);
        CHECK(owned(w, actor) == price);
        CHECK(place(w, actor, 60, 92, 60, kind, 0));
        CHECK(owned(w, actor) == 0);

        CHECK(og_build_blueprint_capture(w, "One", 60, 92, 60, 60, 92, 60, &why) == 0);
        OgAction bp;
        memset(&bp, 0, sizeof(bp));
        bp.type = OG_ACT_BLUEPRINT_PLACE;
        bp.x = 60; bp.y = 92; bp.z = 58;
        CHECK(!run_action(w, actor, &bp, &why));
        own(w, actor, &cost);
        CHECK(run_action(w, actor, &bp, &why));
        CHECK(owned(w, actor) == 0);

        CHECK(og_build_remove_block(w, actor, 60, 92, 60, &why));
        CHECK(owned(w, actor) == price);
        CHECK(og_build_remove_block(w, actor, 60, 92, 58, &why));
        CHECK(owned(w, actor) == 2 * price);
        bp.type = OG_ACT_BLUEPRINT_DELETE;
        CHECK(run_action(w, actor, &bp, &why));
    }
    own(w, actor, NULL);
}

static void test_chests_claims_blueprints(OgWorld *w, int actor, int actor1) {
    /* Chest deposit and withdraw through actions. */
    at(w, actor, 14.5, 90, 30.5);
    CHECK(set_block(w, 15, 90, 30, OG_BLK_CHEST, 0, actor));
    CHECK(og_build_add_stock(w, actor, 0, OG_MAT_WOOD, 3));
    uint32_t wood = w->members[actor].inventory[OG_MAT_WOOD];
    OgAction dep;
    memset(&dep, 0, sizeof(dep));
    dep.type = OG_ACT_BUILD_DEPOSIT;
    dep.x = 15; dep.y = 90; dep.z = 30;
    dep.material = OG_MAT_WOOD;
    dep.amount = 2;
    const char *why = "";
    CHECK(run_action(w, actor, &dep, &why));
    CHECK(w->members[actor].inventory[OG_MAT_WOOD] == wood - 2);
    CHECK(w->build->chest_count == 1);
    OgAction wd = dep;
    wd.type = OG_ACT_BUILD_WITHDRAW;
    wd.amount = 1;
    CHECK(run_action(w, actor, &wd, &why));
    CHECK(w->members[actor].inventory[OG_MAT_WOOD] == wood - 1);

    /* Claims protect builds from other players; the owner can still edit. */
    at(w, actor1, 12.5, 90, 30.5);
    CHECK(set_block(w, 12, 90, 30, OG_BLK_WALL, 0, actor));
    CHECK(og_build_claim_add(w, actor, 12, 90, 30, 3, &why));
    CHECK(og_build_claim_at(w, 12, 90, 30) >= 0);
    CHECK(og_build_claimed_by_other(w, actor1, 12, 90, 30));
    CHECK(!og_build_can_modify(w, actor1, 12, 90, 30));
    CHECK(!og_build_remove_block(w, actor1, 12, 90, 30, &why));
    CHECK(og_build_can_modify(w, actor, 12, 90, 30));
    CHECK(og_build_remove_block(w, actor, 12, 90, 30, &why));
    CHECK(!og_build_claim_remove(w, actor1, 12, 90, 30, &why));
    CHECK(og_build_claim_remove(w, actor, 12, 90, 30, &why));
    CHECK(og_build_claim_at(w, 12, 90, 30) < 0);
    OgAction far_claim;
    memset(&far_claim, 0, sizeof(far_claim));
    far_claim.type = OG_ACT_BUILD_CLAIM;
    far_claim.x = 200; far_claim.y = 90; far_claim.z = 200;
    far_claim.amount = 4;
    CHECK(!run_action(w, actor, &far_claim, &why));

    /* Blueprint ghost mesh, capture, rotated placement, export and import. */
    OgAction mode;
    memset(&mode, 0, sizeof(mode));
    mode.type = OG_ACT_BUILD_MODE;
    mode.amount = OG_BUILD_MODE_CREATIVE;
    CHECK(run_action(w, actor, &mode, &why));
    CHECK(set_block(w, 20, 90, 40, OG_BLK_WALL, 0, actor));
    CHECK(set_block(w, 21, 90, 41, OG_BLK_WALL, 1, actor));
    CHECK(set_block(w, 20, 91, 40, OG_BLK_ROOF, 0, actor));
    int slot = og_build_blueprint_capture(w, "Hut", 20, 90, 40, 21, 91, 41, &why);
    CHECK(slot == 0);
    CHECK(w->build->blueprints[0].used && w->build->blueprints[0].count == 3);
    ClMesh bp_mesh = {0};
    og_build_blueprint_mesh(&bp_mesh, &w->build->blueprints[0], 1);
    CHECK(bp_mesh.tri_count > 0);
    bool ghost_flagged = bp_mesh.tri_count > 0;
    for (uint32_t i = 0; i < bp_mesh.tri_count; i++)
        if (!(bp_mesh.tris[i].flags & CL_TRI_WATER)) ghost_flagged = false;
    CHECK(ghost_flagged);
    cl_mesh_free(&bp_mesh);
    at(w, actor, 30.5, 90, 40.5);
    OgAction bp;
    memset(&bp, 0, sizeof(bp));
    bp.type = OG_ACT_BLUEPRINT_PLACE;
    bp.x = 30; bp.y = 90; bp.z = 40;
    bp.material = 0;
    bp.amount = 1; /* quarter turn */
    CHECK(!run_action(w, actor, &bp, &why)); /* would overlap the player */
    at(w, actor, 33.5, 90, 40.5);
    CHECK(run_action(w, actor, &bp, &why));
    const OgEdit *b0 = og_world_edit(w, OG_EDIT_BUILD, 30, 90, 40);
    const OgEdit *b1 = og_world_edit(w, OG_EDIT_BUILD, 31, 90, 39);
    const OgEdit *b2 = og_world_edit(w, OG_EDIT_BUILD, 30, 91, 40);
    CHECK(b0 && b0->value == OG_BLK_WALL && b0->owner == actor);
    CHECK(b1 && b1->value == OG_BLK_WALL && b1->owner == actor);
    CHECK(b2 && b2->value == OG_BLK_ROOF);

    char path[64];
    snprintf(path, sizeof(path), "building_test_%llu.ogbp",
             (unsigned long long)og_unix_time());
    CHECK(og_build_blueprint_export(w, 0, path));
    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(og_file_read(path, &data, &len, 16384) && len > 40);
    CHECK(data && !memcmp(data, "OGBP", 4));
    if (data && len > 40) {
        data[len - 1] ^= 0x5a;
        CHECK(og_file_write_atomic(path, data, len, false));
        CHECK(og_build_blueprint_import(w, path, &why) < 0);
    }
    og_free(data);
    CHECK(og_build_blueprint_export(w, 0, path));
    OgAction del;
    memset(&del, 0, sizeof(del));
    del.type = OG_ACT_BLUEPRINT_DELETE;
    del.material = 0;
    CHECK(run_action(w, actor, &del, &why));
    CHECK(!w->build->blueprints[0].used);
    int imported = og_build_blueprint_import(w, path, &why);
    CHECK(imported == 0);
    CHECK(w->build->blueprints[0].used && w->build->blueprints[0].count == 3);
    og_file_remove(path);
    (void)del;
}

static void test_serialization_delta(uint64_t seed, const OgIdentity *owner) {
    int a1 = -1;
    OgIdentity o2;
    OgWorld *w = make_world(seed, &o2, &a1);
    (void)owner;
    CHECK(w != NULL);
    if (!w) return;
    int actor = 0;
    at(w, actor, .5, 90, .5);
    OgAction mode;
    memset(&mode, 0, sizeof(mode));
    mode.type = OG_ACT_BUILD_MODE;
    mode.amount = OG_BUILD_MODE_CREATIVE;
    CHECK(run_action(w, actor, &mode, NULL));
    CHECK(place(w, actor, 3, 90, 0, OG_BLK_WALL, 0));
    CHECK(place(w, actor, 4, 90, 0, OG_BLK_DOOR, 1));
    CHECK(og_build_add_item(w, actor, OG_BITEM_GEAR, 4));
    CHECK(set_block(w, 5, 90, 0, OG_BLK_CHEST, 0, actor));
    CHECK(og_build_chest_deposit(w, actor, 5, 90, 0, 1, OG_BITEM_GEAR, 2,
                                 NULL) || w->build->chest_count == 0);
    const char *why = "";
    CHECK(og_build_claim_add(w, actor, 3, 90, 0, 4, &why));
    CHECK(!og_build_is_default(w->build));

    /* Extended save format carries OgBuild; format 3 drops it for old builds. */
    OgWriter out;
    og_writer_init(&out, OG_WORLD_BYTES);
    CHECK(og_world_encode_format(w, &out, OG_SAVE_EXTENDED));
    CHECK(out.ok && out.len > 0);
    OgWorld *decoded = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    CHECK(decoded && og_world_alloc(decoded));
    if (decoded) {
        CHECK(og_world_decode(decoded, out.data, out.len));
        CHECK(decoded->edit_count == w->edit_count);
        CHECK(!og_build_is_default(decoded->build));
        CHECK(decoded->build->members[actor].mode == OG_BUILD_MODE_CREATIVE);
        CHECK(decoded->build->members[actor].items[OG_BITEM_GEAR] ==
              w->build->members[actor].items[OG_BITEM_GEAR]);
        CHECK(decoded->build->chest_count == w->build->chest_count);
        CHECK(decoded->build->claim_count == w->build->claim_count);
        OgWriter b1, b2;
        og_writer_init(&b1, 30000);
        og_writer_init(&b2, 30000);
        CHECK(og_build_encode(w->build, &b1) && og_build_encode(decoded->build, &b2));
        CHECK(b1.len == b2.len && !memcmp(b1.data, b2.data, b1.len));
        og_writer_free(&b1);
        og_writer_free(&b2);
        og_world_free(decoded);
        og_free(decoded);
    }
    og_writer_free(&out);

    OgWriter old;
    og_writer_init(&old, OG_WORLD_BYTES);
    CHECK(og_world_encode_format(w, &old, OG_SAVE_VERSION));
    OgWorld *oldw = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    CHECK(oldw && og_world_alloc(oldw));
    if (oldw) {
        CHECK(og_world_decode(oldw, old.data, old.len));
        CHECK(oldw->edit_count == w->edit_count);
        CHECK(og_build_is_default(oldw->build));
        og_world_free(oldw);
        og_free(oldw);
    }
    og_writer_free(&old);

    /* Delta carries changed build state and applies transactionally. */
    OgWorld *copy = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    CHECK(copy && og_world_alloc(copy) && og_world_copy(copy, w));
    if (copy) {
        CHECK(place(w, actor, 6, 90, 0, OG_BLK_LIGHT, 0));
        CHECK(og_build_add_item(w, actor, OG_BITEM_LAMP, 3));
        uint32_t previous = w->civ->players[actor].wallet[0];
        w->civ->players[actor].wallet[0] += 17;
        OgWriter delta;
        og_writer_init(&delta, OG_DELTA_BYTES);
        bool changed = false;
        CHECK(og_delta_encode(copy, w, &delta, &changed));
        CHECK(changed && delta.ok && delta.len > 0);
        CHECK(!og_delta_apply(copy, delta.data, delta.len - 1));
        CHECK(copy->civ->players[actor].wallet[0] == previous);
        CHECK(copy->build->members[actor].items[OG_BITEM_LAMP] == 0);
        CHECK(og_world_edit(copy, OG_EDIT_BUILD, 6, 90, 0) == NULL);
        CHECK(og_delta_apply(copy, delta.data, delta.len));
        CHECK(copy->civ->players[actor].wallet[0] == previous + 17);
        CHECK(copy->edit_count == w->edit_count);
        CHECK(copy->build->members[actor].items[OG_BITEM_LAMP] == 3);
        CHECK(og_world_edit(copy, OG_EDIT_BUILD, 6, 90, 0) != NULL);
        OgWriter b1, b2;
        og_writer_init(&b1, 30000);
        og_writer_init(&b2, 30000);
        CHECK(og_build_encode(w->build, &b1) && og_build_encode(copy->build, &b2));
        CHECK(b1.len == b2.len && !memcmp(b1.data, b2.data, b1.len));
        og_writer_free(&b1);
        og_writer_free(&b2);
        og_writer_free(&delta);
        og_world_free(copy);
        og_free(copy);
    }
    free_world(w);
}

static void test_edit_limit(uint64_t seed, const OgIdentity *owner) {
    (void)seed;
    (void)owner;
    int a1 = -1;
    OgIdentity o;
    OgWorld *w = make_world(99, &o, &a1);
    CHECK(w != NULL);
    if (!w) return;
    CHECK(OG_MAX_EDITS >= 16384);
    int total = OG_MAX_EDITS;
    for (int i = 0; i < total; i++) {
        int32_t x = (i % 256) * 3;
        int32_t y = 60 + (i / 256) * 3;
        if (!set_block(w, x, y, 500, OG_BLK_WALL, 0, 0)) {
            CHECK(0);
            break;
        }
    }
    CHECK(w->edit_count == (uint32_t)total);
    CHECK(og_world_validate(w));
    OgWriter out;
    og_writer_init(&out, OG_WORLD_BYTES);
    CHECK(og_world_encode_format(w, &out, OG_SAVE_EXTENDED));
    CHECK(out.ok && out.len <= OG_WORLD_BYTES);
    OgWorld *d = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    CHECK(d && og_world_alloc(d));
    if (d) {
        CHECK(og_world_decode(d, out.data, out.len));
        CHECK(d->edit_count == (uint32_t)total);
        og_world_free(d);
        og_free(d);
    }
    og_writer_free(&out);
    free_world(w);
}

int main(void) {
    OgIdentity owner;
    int actor1 = -1;
    OgWorld *w = make_world(42, &owner, &actor1);
    if (!w) { fprintf(stderr, "world setup failed\n"); return 1; }
    CHECK(actor1 == 1);
    CHECK(w->build && og_build_is_default(w->build));
    CHECK(og_world_validate(w));
    test_blocks(w, 0);
    test_survival_and_crafting(w, 0);
    test_costs(w, 0);
    test_chests_claims_blueprints(w, 0, actor1);
    free_world(w);
    test_serialization_delta(43, &owner);
    test_edit_limit(44, &owner);
    CHECK(og_mem_stats().current == 0);
    printf("building: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
