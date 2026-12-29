#ifndef OG_BUILDING_H
#define OG_BUILDING_H

#include "og/session.h"

/* Hand building and crafting. All persistent state lives in OgBuild, which is
 * owned by OgWorld and serialized as an optional extension record so older
 * saves remain readable. */

#define OG_BUILD_MAX_CHESTS 64
#define OG_BUILD_CHEST_SLOTS 8
#define OG_BUILD_MAX_CLAIMS 32
#define OG_BUILD_BLUEPRINTS 8
#define OG_BLUEPRINT_BLOCKS 256
#define OG_BUILD_MODE_SURVIVAL 0
#define OG_BUILD_MODE_CREATIVE 1

typedef enum {
    OG_BLK_AIR = 0,
    OG_BLK_FLOOR = 1,
    OG_BLK_WALL,
    OG_BLK_STAIRS,
    OG_BLK_ROOF,
    OG_BLK_DOOR,
    OG_BLK_WINDOW,
    OG_BLK_FURNITURE,
    OG_BLK_TABLE,
    OG_BLK_CHAIR,
    OG_BLK_CHEST,
    OG_BLK_WORKBENCH,
    OG_BLK_LIGHT,
    OG_BLK_FENCE,
    OG_BLK_PATH,
    OG_BLK_SWITCH,
    OG_BLK_LIFT,
    OG_BLK_MACHINE,
    OG_BLK_CHASSIS,
    OG_BLK_WHEEL,
    OG_BLK_MOTOR,
    OG_BLK_SEAT,
    OG_BLK_BED,
    OG_BLK_TRAPDOOR,
    OG_BLK_COUNT
} OgBuildBlock;

typedef enum {
    OG_BITEM_NONE = 0,
    OG_BITEM_ORE = 1,
    OG_BITEM_PLANT,
    OG_BITEM_GLASS,
    OG_BITEM_IRON,
    OG_BITEM_LAMP,
    OG_BITEM_SWITCH,
    OG_BITEM_GEAR,
    OG_BITEM_AXE,
    OG_BITEM_PICK,
    OG_BITEM_SHOVEL,
    OG_BITEM_COUNT
} OgBuildItem;

#define OG_BLK_META_ROT_MASK 3u
#define OG_BLK_META_CONN_SHIFT 2
#define OG_BLK_META_CONN_MASK (15u << OG_BLK_META_CONN_SHIFT)
#define OG_BLK_META_OPEN (1u << 8)
#define OG_BLK_META_ACTIVE (1u << 9)
#define OG_BLK_META_ASSEMBLED (1u << 10)
#define OG_BLK_META_MAX 0x0FFFu

typedef struct {
    uint8_t kind;      /* 0 = material (OgMaterial), 1 = crafted item (OgBuildItem) */
    uint8_t id;
    uint16_t count;
} OgBuildStack;

typedef struct {
    uint8_t kind;      /* 0 material, 1 item */
    uint8_t id;
    uint8_t result_kind;
    uint8_t result_id;
    uint16_t result_count;
    uint8_t need_workbench;
    uint8_t input_count;
    OgBuildStack input[3];
} OgBuildRecipe;

typedef struct {
    uint8_t mat;       /* material consumed when placing; 0 = none */
    uint8_t mat_count;
    uint8_t item;      /* crafted item consumed when placing; 0 = none */
    uint8_t item_count;
} OgBuildCost;

typedef struct {
    uint8_t used;
    char name[32];
    uint16_t count;
    struct {
        int16_t dx, dy, dz;
        uint8_t kind;
        uint16_t meta;
    } blocks[OG_BLUEPRINT_BLOCKS];
} OgBuildBlueprint;

typedef struct {
    uint8_t slot_type[OG_BUILD_CHEST_SLOTS]; /* 0 empty, 1 material, 2 item */
    uint8_t slot_id[OG_BUILD_CHEST_SLOTS];
    uint32_t slot_count[OG_BUILD_CHEST_SLOTS];
} OgBuildChestData;

typedef struct {
    int32_t x, y, z;
    uint8_t used;
    uint8_t owner;
    OgBuildChestData chest;
} OgBuildChest;

typedef struct {
    int32_t x0, y0, z0;
    int32_t x1, y1, z1;
    uint8_t used;
    uint8_t owner;
} OgBuildClaim;

typedef struct {
    uint32_t items[OG_BITEM_COUNT];
    uint8_t mode;
    uint8_t selected_block;
    uint8_t protection;   /* player preference: keep own builds protected */
    uint8_t reserved;
} OgBuildMember;

typedef struct OgBuild {
    uint32_t magic;       /* OG_BUILD_MAGIC when initialized */
    uint32_t rng;
    uint8_t initialized;
    uint8_t protection;   /* world default protection enabled */
    uint8_t reserved[2];
    uint16_t chest_count;
    uint16_t claim_count;
    OgBuildMember members[OG_MAX_MEMBERS];
    OgBuildChest chests[OG_BUILD_MAX_CHESTS];
    OgBuildClaim claims[OG_BUILD_MAX_CLAIMS];
    OgBuildBlueprint blueprints[OG_BUILD_BLUEPRINTS];
} OgBuild;

#define OG_BUILD_MAGIC 0x4F47424Cu

/* Lifecycle and validation. */
void og_build_init(OgBuild *b, uint64_t seed);
void og_build_reset_member(OgBuild *b, int index);
bool og_build_validate(const OgBuild *b, int member_count);
bool og_build_is_default(const OgBuild *b);
bool og_build_encode(const OgBuild *b, OgWriter *w);
bool og_build_decode(OgBuild *b, OgReader *r);

/* Catalog and recipes. */
const char *og_build_block_name(int kind);
const char *og_build_item_name(int item);
const char *og_build_recipe_name(int recipe);
int og_build_block_count(void);
int og_build_recipe_count(void);
const OgBuildRecipe *og_build_recipe(int index);
bool og_build_block_cost(int kind, OgBuildCost *cost);
uint8_t og_build_block_material(int kind);
bool og_build_block_solid(const OgEdit *edit);
bool og_build_block_connects(int kind);
bool og_build_meta_open(uint16_t meta);
uint16_t og_build_meta_set_open(uint16_t meta, bool open);

/* Member helpers. */
OgBuildMember *og_build_member(OgWorld *w, const OgMember *member);
const OgBuildMember *og_build_member_const(const OgWorld *w, const OgMember *member);
uint32_t og_build_item_count(const OgWorld *w, int actor, int item);
bool og_build_add_item(OgWorld *w, int actor, int item, uint32_t amount);
bool og_build_take_item(OgWorld *w, int actor, int item, uint32_t amount);
bool og_build_add_stock(OgWorld *w, int actor, int kind, int id, uint32_t amount);
bool og_build_take_stock(OgWorld *w, int actor, int kind, int id, uint32_t amount);
uint32_t og_build_stock_count(const OgWorld *w, int actor, int kind, int id);
int og_build_member_index(const OgWorld *w, const OgMember *m);
int og_build_mode(const OgWorld *w, int actor);

/* Crafting. Creative mode needs no ingredients and skips consumption. */
bool og_build_workbench_near(const OgWorld *w, const OgMember *m);
bool og_build_craft(OgWorld *w, int actor, int recipe, uint32_t times,
                    bool near_workbench, const char **reason);

/* Gathering extensions: ore from rock, plant fiber from plants, and tool
 * bonuses. Returns false when the object yields nothing extra. */
bool og_build_gather_reward(const OgWorld *w, int actor, uint8_t object_type,
                            uint8_t *material, uint32_t *amount,
                            uint8_t *item, uint32_t *item_amount);

/* Building blocks. */
bool og_build_meta_for(const OgWorld *w, const OgMember *m, int kind,
                       double yaw, int32_t x, int32_t y, int32_t z,
                       uint16_t *meta);
bool og_build_preview(const OgWorld *w, const OgMember *m, int kind,
                      int32_t x, int32_t y, int32_t z, uint16_t meta,
                      const char **reason);
bool og_build_place_block(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                          int kind, uint16_t meta, const char **reason);
bool og_build_remove_block(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                           const char **reason);
bool og_build_use_block(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                        const char **reason);
bool og_build_can_modify(const OgWorld *w, int actor, int32_t x, int32_t y, int32_t z);

/* Chests. */
bool og_build_chest_deposit(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                            int stock_kind, int stock_id, uint32_t amount,
                            const char **reason);
bool og_build_chest_withdraw(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                             int stock_kind, int stock_id, uint32_t amount,
                             const char **reason);

/* Claims. */
bool og_build_claim_add(OgWorld *w, int actor, int32_t cx, int32_t cy, int32_t cz,
                        int radius, const char **reason);
bool og_build_claim_remove(OgWorld *w, int actor, int32_t x, int32_t y, int32_t z,
                           const char **reason);
bool og_build_claimed_by_other(const OgWorld *w, int actor, int32_t x, int32_t y, int32_t z);
int og_build_claim_at(const OgWorld *w, int32_t x, int32_t y, int32_t z);

/* Blueprints stored in the world, exportable as files. */
int og_build_blueprint_capture(OgWorld *w, const char *name,
                               int32_t x0, int32_t y0, int32_t z0,
                               int32_t x1, int32_t y1, int32_t z1,
                               const char **reason);
bool og_build_blueprint_place(OgWorld *w, int actor, int index,
                              int32_t x, int32_t y, int32_t z, int rotation,
                              const char **reason);
bool og_build_blueprint_export(const OgWorld *w, int index, const char *path);
int og_build_blueprint_import(OgWorld *w, const char *path, const char **reason);

/* Authority hooks used by the networking layer. */
bool og_build_validate_action(OgWorld *w, int actor, const OgAction *a, const char **reason);
bool og_build_execute_action(OgWorld *w, int actor, const OgAction *a);

#endif
