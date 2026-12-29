#ifndef OG_SESSION_H
#define OG_SESSION_H
#include "og/persistence.h"
#include "og/platform.h"
#include "og/compat.h"
#include "og/router.h"

#define OG_DEFAULT_PORT 27840
#define OG_DISCOVERY_PORT 27841
#define OG_MAX_DISCOVERED 16

typedef enum {
    OG_ACT_PLACE = 1,     /* place material at x,y,z, consuming inventory */
    OG_ACT_REMOVE,        /* remove a placed block at x,y,z */
    OG_ACT_DIG,           /* lower terrain column x,z by one meter */
    OG_ACT_COLLECT,       /* collect procedural object anchored at x,z */
    OG_ACT_TRANSFER,      /* transfer amount of material to target */
    OG_ACT_GIVE_OWNERSHIP,/* transfer ownership of block at x,y,z to target */
    OG_ACT_SET_ROLE,      /* target, amount = role */
    OG_ACT_KICK,
    OG_ACT_BAN,
    OG_ACT_UNBAN,
    OG_ACT_SET_ACCESS,    /* amount = access mode */
    OG_ACT_SET_PERMISSIONS,
    OG_ACT_FRIEND,        /* target, amount = 0/1 */
    OG_ACT_CHAT,
    OG_ACT_REVOKE_INVITES,
    OG_ACT_ROTATE_KEY,    /* target = new public key; session supplies proof */
    OG_ACT_ENTER_CAR,     /* x,z = parking block; y = parking slot */
    OG_ACT_EXIT_CAR,
    OG_ACT_BUY,           /* x,z = building block; y = slot; amount = choice */
    OG_ACT_USE_ITEM,      /* amount = everyday item */
    OG_ACT_START_DELIVERY,
    OG_ACT_COMPLETE_DELIVERY,
    OG_ACT_CANCEL_DELIVERY,
    OG_ACT_REST,          /* rest inside an apartment lobby */
    OG_ACT_RETURN_HOME,   /* return to the starting sidewalk */
    OG_ACT_CIV,           /* material = CivOp; x, y, z, amount and text are arguments */
    OG_ACT_BUILD_PLACE,   /* x,y,z; material = block kind; amount = metadata */
    OG_ACT_BUILD_USE,     /* x,y,z building block interaction */
    OG_ACT_BUILD_CRAFT,   /* material = recipe index; amount = times */
    OG_ACT_BUILD_MODE,    /* amount = 0 survival, 1 creative */
    OG_ACT_BUILD_CLAIM,   /* x,y,z centre; amount = radius */
    OG_ACT_BUILD_UNCLAIM, /* x,y,z inside a claim */
    OG_ACT_BUILD_DEPOSIT, /* x,y,z chest; material = stock id; amount = count */
    OG_ACT_BUILD_WITHDRAW,/* x,y,z chest; material = stock id; amount = count */
    OG_ACT_BLUEPRINT_PLACE, /* x,y,z anchor; material = slot; amount = rotation */
    OG_ACT_BLUEPRINT_SAVE,  /* x,y,z min corner; amount = packed dims; text = name */
    OG_ACT_BLUEPRINT_DELETE /* material = slot */
} OgActionType;

typedef struct {
    uint8_t type;
    int32_t x, y, z;
    uint8_t material;
    uint8_t target[32];
    uint32_t amount;
    char text[96];
} OgAction;

typedef struct {
    bool contribute_compute;
    bool contribute_storage;
    bool relay;             /* allow this node to relay for other world members */
    unsigned cpu_percent;   /* maximum contribution, 1..100 */
    uint32_t memory_mb;
    uint32_t storage_mb;
    uint32_t upload_kbps;
    uint32_t download_kbps;
    unsigned worker_threads;
    bool peer_updates;
} OgContribution;

typedef struct {
    uint16_t port;          /* 0 = ephemeral */
    bool loopback_only;
    bool discovery;         /* LAN discovery */
    bool unattended;        /* a server on which nobody plays */
    uint64_t disk_limit;
    unsigned tick_rate;
    OgAddr relay;           /* optional community relay */
    bool use_relay;
    bool internet;          /* a host asks the router to let players in from the internet */
    OgAddr outside;         /* the address of a host on the internet, if the player knows it */
    /* Optional network and release configuration, copied when the session is
     * created. NULL uses the build's default network. */
    const struct OgSessionCompat *compat;
} OgSessionConfig;

typedef struct OgSessionCompat {
    OgNetwork network;
    OgReleaseInfo release;
    const uint8_t *manifest;
    size_t manifest_len;
    const uint8_t *policy;
    size_t policy_len;
} OgSessionCompat;

typedef struct {
    uint8_t key[32];
    char name[32];
    OgVec3 position;
    float yaw, pitch;
    bool online;
    bool local;
} OgPlayerView;

typedef struct {
    char name[48];
    uint8_t world_id[16];
    OgAddr address;
    uint8_t access;
    uint8_t players;
    double seen;
} OgDiscovered;

typedef struct {
    uint64_t bytes_sent, bytes_received;
    uint64_t packets_sent, packets_received;
    uint64_t packets_lost, packets_rejected, duplicates;
    double upload_rate, download_rate;
    double latency_ms, loss_percent;
    unsigned connected_peers;
    uint64_t tasks_local, tasks_remote, tasks_failed, tasks_rejected;
    double task_ms;
    unsigned replicas;
    bool writable;
    bool ready;
    bool coordinator;
    uint64_t epoch, sequence;
} OgSessionStats;

typedef struct OgSession OgSession;

void og_contribution_defaults(OgContribution *c);
void og_session_config_defaults(OgSessionConfig *c);

/* Single-player and multiplayer share this session. The session takes ownership
 * of persistence and copies identity. world remains owned by caller; session
 * copies its contents. */
OgSession *og_session_create(const OgWorld *world, OgPersistence *persistence,
                             const OgIdentity *identity, const OgSessionConfig *config);
/* Join using an invitation or a direct address. For direct public worlds,
 * address is required. expected_host may be NULL for trust-on-first-use only
 * when explicitly allowed; otherwise the host key is pinned. */
OgSession *og_session_join(const char *invitation, const OgIdentity *identity,
                           const char *replica_directory, const OgSessionConfig *config);
void og_session_destroy(OgSession *s); /* graceful departure and final save */

bool og_session_host(OgSession *s, uint16_t port);
/* Whether players on the internet can reach this host, and at which address. */
OgRouterState og_session_internet(const OgSession *s, OgAddr *outside);
void og_session_update(OgSession *s, double dt);
OgWorld *og_session_world(OgSession *s);
const OgIdentity *og_session_identity(OgSession *s);

/* Submit local movement. The authority validates speed and collisions. */
void og_session_move(OgSession *s, OgVec3 position, float yaw, float pitch);
bool og_session_action(OgSession *s, const OgAction *action);
bool og_session_save(OgSession *s);

/* Creates a textual invitation containing endpoint, pinned host key, world id,
 * and a secret token. out capacity should be at least 512. */
bool og_session_invite(OgSession *s, uint8_t role, unsigned valid_seconds, char *out, size_t cap);
/* Direct connection string pinned to a host key, without an invitation token. */
bool og_session_address(OgSession *s, char *out, size_t cap);

size_t og_session_players(OgSession *s, OgPlayerView *out, size_t cap);
void og_session_stats(const OgSession *s, OgSessionStats *out);
const char *og_session_status(const OgSession *s);
/* Pop one user-visible event/chat message. */
bool og_session_message(OgSession *s, char *out, size_t cap);

void og_session_set_contribution(OgSession *s, const OgContribution *c);
const OgContribution *og_session_contribution(const OgSession *s);

/* Distributed procedural generation. Returns true when a verified result is
 * available; otherwise schedules work. Caller may generate locally if needed. */
bool og_session_terrain(OgSession *s, int32_t cx, int32_t cz, OgTerrain *out);
void og_session_cancel_terrain(OgSession *s, int32_t cx, int32_t cz);

/* LAN discovery is independent of an active session. */
typedef struct OgDiscovery OgDiscovery;
OgDiscovery *og_discovery_open(void);
void og_discovery_poll(OgDiscovery *d);
size_t og_discovery_list(OgDiscovery *d, OgDiscovered *out, size_t cap);
void og_discovery_close(OgDiscovery *d);

/* Optional peer-to-peer update exchange. Only chunks named by a verified
 * release manifest may be requested or served. */
bool og_session_incompatible(const OgSession *s);

/* Release compatibility and coordinated upgrades. */
typedef enum {
    OG_UPGRADE_IDLE = 0,
    OG_UPGRADE_PREPARING,
    OG_UPGRADE_ROLLING,
    OG_UPGRADE_RESTART, /* this node should restart into the target release */
    OG_UPGRADE_ABORTED
} OgUpgradePhase;

typedef struct {
    OgUpgradePhase phase;
    char target[32];
    unsigned ready, total;
    bool local_ready;
} OgUpgradeStatus;

const OgNetwork *og_session_network(const OgSession *s);
const OgReleaseInfo *og_session_release(const OgSession *s);
OgCompatResult og_session_compat_result(const OgSession *s);
/* Release information of the host that rejected this session, if known. */
bool og_session_remote_release(const OgSession *s, OgReleaseInfo *out);
/* Negotiated protocol with a connected peer, or 0. */
uint16_t og_session_peer_protocol(OgSession *s, const uint8_t key[32]);
uint32_t og_session_content(const OgSession *s);
bool og_session_set_policy(OgSession *s, const void *data, size_t len);
const OgSecurityPolicy *og_session_policy(const OgSession *s);
size_t og_session_policy_bytes(const OgSession *s, uint8_t *out, size_t cap);

/* Coordinator proposes a target release. Peers report whether they have it. */
bool og_session_upgrade_propose(OgSession *s, const char *version);
bool og_session_upgrade_ready(OgSession *s, bool ready);
void og_session_upgrade_abort(OgSession *s);
void og_session_upgrade_status(const OgSession *s, OgUpgradeStatus *out);
/* Save and hand off coordination before restarting. Fills a resume ticket. */
bool og_session_prepare_restart(OgSession *s, OgResume *resume);
/* Rejoin after a restart using a resume ticket. */
OgSession *og_session_resume(const OgResume *resume, const OgIdentity *identity,
                             const char *replica_directory, const OgSessionConfig *config);

OgDiscovery *og_discovery_open_network(const OgNetwork *n);

#endif
