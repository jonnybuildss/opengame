#ifndef OG_WORLD_H
#define OG_WORLD_H
#include "og/security.h"

#define OG_CHUNK_SIZE 16
#define OG_REGION_CHUNKS 8
#define OG_WORLD_LIMIT 100000000
#define OG_MAX_EDITS 24576
#define OG_MAX_MEMBERS 32
#define OG_MAX_INVITES 32
#define OG_MAX_REGIONS 32
#define OG_EDIT_HASH 32768

typedef enum {
    OG_ACCESS_PUBLIC = 0,
    OG_ACCESS_PRIVATE = 1,
    OG_ACCESS_FRIENDS = 2,
    OG_ACCESS_INVITE = 3
} OgAccess;

typedef enum {
    OG_ROLE_NONE = 0,
    OG_ROLE_VISITOR = 1,
    OG_ROLE_MEMBER = 2,
    OG_ROLE_MODERATOR = 3,
    OG_ROLE_ADMIN = 4,
    OG_ROLE_OWNER = 5
} OgRole;

enum {
    OG_PERM_BUILD = 1,
    OG_PERM_COLLECT = 2,
    OG_PERM_TRADE = 4
};

typedef enum {
    OG_MAT_AIR = 0,
    OG_MAT_GRASS,
    OG_MAT_SOIL,
    OG_MAT_STONE,
    OG_MAT_SAND,
    OG_MAT_WOOD,
    OG_MAT_LEAVES,
    OG_MAT_SNOW,
    OG_MAT_WATER,
    OG_MAT_BRICK,
    OG_MAT_ROOF,
    OG_MAT_ROAD,
    OG_MAT_FLOWER,
    OG_MAT_CLOTH,
    OG_MAT_CRYSTAL,
    OG_MAT_COUNT
} OgMaterial;

typedef enum {
    OG_EDIT_BLOCK = 1,   /* value = material placed at x,y,z; air removes it */
    OG_EDIT_TERRAIN = 2, /* x,z column; y = 0; terrain height stored in height */
    OG_EDIT_OBJECT = 3,  /* removed procedural object; x,z identify its anchor */
    OG_EDIT_BUILD = 4    /* value = OgBuildBlock; height = orientation/state metadata */
} OgEditKind;

typedef struct {
    int32_t x, y, z;
    int16_t height;
    uint8_t kind;
    uint8_t value;
    uint8_t owner; /* index into OgWorld.members */
} OgEdit;

#define OG_LIFE_ITEMS 4
#define OG_START_CASH 150

/* Persistent everyday-life state for one player. */
typedef struct {
    uint32_t cash;
    uint16_t items[OG_LIFE_ITEMS];
    uint8_t energy;
    uint8_t delivery;
    int32_t dest_x, dest_z;
    uint8_t dest_slot;
    uint16_t reward;
    uint32_t deliveries;
    uint8_t driving, has_car;
    int32_t car_x, car_z; /* original parking block */
    uint8_t car_slot;
    double park_x, park_y, park_z;
    float park_yaw;
} OgLife;

typedef struct {
    uint8_t key[32];
    char name[32];
    uint8_t role;
    bool banned;
    bool friend_;
    uint32_t inventory[OG_MAT_COUNT];
    OgLife life;
    double x, y, z;
    float yaw, pitch;
    /* Last advertised direct endpoint, numeric IPv4. */
    uint32_t ip;
    uint16_t port;
} OgMember;

typedef struct {
    uint8_t token_hash[32];
    uint8_t bound_key[32]; /* zero means any identity may redeem */
    uint64_t expires;
    uint8_t role;
    bool revoked;
    uint8_t uses;
    uint8_t max_uses;
} OgInvite;

typedef struct {
    int32_t rx, rz;
    uint8_t coordinator[32];
    uint64_t epoch;
    uint64_t lease_tick;
} OgRegion;

typedef struct OgBuild OgBuild;
typedef struct OgCiv OgCiv;

/* Persistent, canonical world state. Runtime chunk caches are separate. */
typedef struct {
    uint8_t id[16];
    char name[48];
    uint64_t seed;
    uint8_t owner[32];
    uint8_t coordinator[32];
    uint64_t epoch;
    uint64_t sequence;
    uint8_t head[32];
    uint64_t tick;
    uint8_t access;
    uint8_t default_permissions;
    uint8_t replication; /* desired number of replica nodes, including coordinator */
    bool quorum;         /* require majority acknowledgements for committed changes */

    uint16_t member_count;
    OgMember members[OG_MAX_MEMBERS];
    uint16_t invite_count;
    OgInvite invites[OG_MAX_INVITES];
    uint16_t region_count;
    OgRegion regions[OG_MAX_REGIONS];

    uint32_t edit_count;
    OgEdit *edits; /* allocated capacity OG_MAX_EDITS */
    uint16_t *index; /* OG_EDIT_HASH entries; edit index + 1, zero = empty */
    uint64_t revision; /* local runtime counter, not serialized */
    /* Format 4 metadata. Zero content_version means OG_CONTENT_VERSION. */
    uint32_t content_version;
    uint16_t extension_len;
    uint8_t extensions[1024]; /* preserved optional tagged records */
    OgBuild *build; /* allocated with the world; hand building state */
    OgCiv *civ; /* allocated with the world */
} OgWorld;

typedef struct {
    double x, y, z;
} OgVec3;

typedef struct {
    OgVec3 min, max;
} OgAABB;

enum {
    OG_OBJ_TREE = 1,
    OG_OBJ_GRASS,
    OG_OBJ_ROCK,
    OG_OBJ_HOUSE,
    OG_OBJ_FLOWER,
    OG_OBJ_FURNITURE
};

typedef struct {
    int32_t x, z;
    int16_t y;
    uint8_t type;
    uint8_t variant;
} OgObject;

#define OG_CHUNK_OBJECTS 96

/* Deterministic generated chunk. Heights are integer meters at grid vertices. */
typedef struct {
    int32_t cx, cz;
    uint64_t seed;
    int16_t heights[(OG_CHUNK_SIZE + 1) * (OG_CHUNK_SIZE + 1)];
    uint8_t materials[OG_CHUNK_SIZE * OG_CHUNK_SIZE];
    uint16_t object_count;
    OgObject objects[OG_CHUNK_OBJECTS];
} OgTerrain;

bool og_world_init(OgWorld *w, const char *name, uint64_t seed, const OgIdentity *owner);
bool og_world_alloc(OgWorld *w);
void og_world_free(OgWorld *w);
bool og_world_copy(OgWorld *dst, const OgWorld *src); /* dst must be allocated */
int og_world_member(const OgWorld *w, const uint8_t key[32]);
int og_world_add_member(OgWorld *w, const uint8_t key[32], const char *name, uint8_t role);
const OgEdit *og_world_edit(const OgWorld *w, uint8_t kind, int32_t x, int32_t y, int32_t z);
bool og_world_set_edit(OgWorld *w, const OgEdit *edit);
bool og_world_rebuild_index(OgWorld *w);
bool og_world_validate(const OgWorld *w);
bool og_coord_valid(int32_t x, int32_t z);
int32_t og_chunk_of(double coordinate);
int32_t og_region_of_chunk(int32_t chunk);

/* Pure deterministic generation; safe to call from worker threads. */
int og_base_height(uint64_t seed, int32_t x, int32_t z);
/* What the ground consists of there, before anybody has changed it. */
uint8_t og_base_material(uint64_t seed, double x, double z, int height);
void og_generate_terrain(OgTerrain *out, uint64_t seed, int32_t cx, int32_t cz);
bool og_terrain_encode(const OgTerrain *t, OgWriter *w);
bool og_terrain_decode(OgTerrain *t, OgReader *r);
void og_terrain_hash(const OgTerrain *t, uint8_t out[32]);

double og_world_height(const OgWorld *w, double x, double z);
OgVec3 og_world_spawn(const OgWorld *w);
bool og_world_solid(const OgWorld *w, int32_t x, int32_t y, int32_t z);

/* Minimum writable format that preserves all current world state. */
uint16_t og_world_save_format(const OgWorld *w);
/* Canonical serialization of persistent state. */
bool og_world_encode(const OgWorld *w, OgWriter *out);
/* Encode in a specific writable format (OG_SAVE_VERSION or OG_SAVE_EXTENDED). */
bool og_world_encode_format(const OgWorld *w, OgWriter *out, uint16_t format);
/* True when the data is a well-formed save this build cannot interpret. */
bool og_world_is_future(const uint8_t *data, size_t len);
bool og_world_decode(OgWorld *w, const uint8_t *data, size_t len); /* w allocated */
void og_edit_encode(OgWriter *w, const OgEdit *e);
void og_edit_decode(OgReader *r, OgEdit *e);

#endif
