#ifndef OG_NET_INTERNAL_H
#define OG_NET_INTERNAL_H

#include "og/session.h"
#include "og/physics.h"
#include "og/relay.h"
#include "og/router.h"
#include "og/session_updates.h"
#include "../persistence/delta.h"
#include "monocypher.h"
#include "monocypher-ed25519.h"
#include <stdarg.h>

#define NET_PACKET 1200
#define NET_INNER 1080
#define NET_FRAGMENT 960
#define NET_MAX_MESSAGE (1024u * 1024u)
#define NET_QUEUE_BYTES (3u * 1024u * 1024u)
#define NET_WINDOW 128
#define MAX_CONNS 48
#define PEER_TIMEOUT 4.0
#define MAX_TASKS 128
#define INTEREST_RADIUS 160.0

typedef struct {
    double tokens, rate, burst, last;
} Bucket;

typedef struct {
    uint8_t *data;
    uint16_t len;
    uint32_t seq;
    double sent;
    unsigned tries;
    bool acked;
} Fragment;

typedef struct {
    bool used;
    uint32_t id;
    uint32_t total;
    uint16_t count, received;
    uint8_t *data;
    uint8_t *bits;
    double started;
} Assembly;

enum {
    C_FREE = 0,
    C_HELLO,
    C_WAIT_FINISH,
    C_ESTABLISHED,
    C_CLOSED
};

enum {
    PURPOSE_JOIN = 1,
    PURPOSE_PEER = 2,
    PURPOSE_UPDATE = 3
};

typedef struct {
    bool valid;
    OgVec3 position;
    float yaw, pitch;
    bool online;
} SentPlayer;

typedef struct Conn {
    int state;
    bool initiator;
    bool admitted;
    bool synced;
    bool close_after_flush;
    bool refreshing;
    uint8_t purpose;
    uint64_t local_id, remote_id;
    OgAddr addr;
    OgAddr addrs[4];   /* where the other side may be, until it answers */
    uint8_t addr_count, addr_next;
    double addr_hold;
    bool relayed;
    uint8_t relay_peer[32];

    uint8_t key[32];
    uint8_t pinned[32];
    bool has_pin;
    uint8_t eph_secret[32], eph_public[32];
    uint8_t tx_key[32], rx_key[32];
    uint64_t tx_counter, rx_highest;
    uint64_t replay[4];
    bool rx_any;
    uint16_t version;

    uint8_t hello[NET_PACKET];
    size_t hello_len;
    uint8_t handshake[NET_PACKET];
    size_t handshake_len;
    uint8_t transcript[32];
    double created, last_recv, last_handshake, established;

    Fragment *sendq;
    size_t send_head, send_count, send_cap;
    size_t send_bytes;
    uint32_t send_seq;

    Fragment recvq[NET_WINDOW];
    uint32_t recv_seq;
    uint8_t *message;
    size_t message_len, message_total;
    uint32_t message_id;

    uint32_t next_message, next_unreliable;
    Assembly unreliable[2];
    uint32_t unreliable_seen[32];
    unsigned unreliable_pos;

    bool ack_pending;
    double cwnd, ssthresh;
    double srtt, rttvar, rto;
    double last_cut;
    double ping_sent;
    uint64_t ping_id;
    double last_ping;

    Bucket actions;
    Bucket peer_download;
    uint32_t download_kbps;

    OgContribution contribution;
    bool advertised;
    bool forwarding_tasks;
    uint16_t relay_port;
    double advertised_at;
    uint64_t ack_sequence;
    uint8_t ack_head[32];
    bool durable_replica;

    SentPlayer sent_players[OG_MAX_MEMBERS];
    uint32_t snapshot_seq, received_snapshot;
    bool snapshot_confirmed;
    double last_full_snapshot;

    uint32_t last_move_seq;
    uint32_t last_action;
    unsigned failures;

    OgReleaseInfo release;
    bool release_verified;
    uint32_t content;
    uint8_t upgrade_state;
} Conn;

typedef struct {
    OgVec3 from, to;
    float from_yaw, to_yaw, from_pitch, to_pitch;
    double start, duration;
    bool online;
    bool present;
    double move_budget, last_move;
    uint32_t move_seq;
    bool kicked;
    double kicked_until;
    int region;
    double lost;       /* when the connection broke; 0 after a goodbye */
    double answered;   /* when this player last claimed to run the world */
    unsigned claims;   /* how many such claims led to nothing */
    bool insisted;     /* this host kept its version in spite of a claim */
    bool distrusted;   /* tried to take the world from its owner */
} PlayerRuntime;

typedef struct {
    uint8_t key[32];
    OgAddr addr;
    bool relayed;
    uint64_t epoch, sequence;
    uint8_t head[32];
    uint8_t role;
    bool coordinator;
    bool storage;
    bool reachable;
    double seen;
    double since; /* when this player began to say that they run this version */
    uint64_t vote_epoch;
} Candidate;

enum {
    T_FREE = 0,
    T_QUEUED,
    T_LOCAL,
    T_REMOTE,
    T_VERIFY,
    T_READY
};

typedef struct {
    int state;
    uint64_t id;
    uint32_t attempt;
    int32_t cx, cz;
    uint64_t seed;
    double started, deadline, used;
    uint64_t worker[2];
    unsigned worker_count;
    uint8_t results[2][32];
    bool have[2];
    OgTerrain terrain;
    uint64_t excluded[4];
    unsigned excluded_count;
    bool verifying_remote;
    unsigned attempts;
    /* Forwarded request from another peer. */
    uint64_t requester;
    uint64_t request_id;
    uint32_t request_attempt;
} Task;

typedef struct WorkerJob {
    uint64_t id;
    uint32_t attempt;
    int32_t cx, cz;
    uint64_t seed;
    bool remote;
    bool verify;
    bool done;
    bool running;
    bool cancelled;
    OgTerrain terrain;
    OgTerrain expected;
    bool valid;
    double elapsed;
    uint64_t requester;
    uint64_t request_id;
} WorkerJob;

#define WORKER_JOBS 64
#define MAX_WORKERS 4

typedef struct {
    OgMutex *mutex;
    OgThread *threads[MAX_WORKERS];
    unsigned count;
    bool stop;
    WorkerJob jobs[WORKER_JOBS];
    unsigned cpu_percent;
} Workers;

typedef struct {
    bool used;
    uint64_t id;
    uint64_t requester;
    uint32_t request;
    int actor;
    OgAction action;
    uint64_t regional_conn;
    int region;
    uint64_t region_epoch;
    double deadline;
} PendingAction;

typedef struct {
    uint8_t key[32];
    double until;
} KickEntry;

struct OgSession {
    OgWorld *world;
    OgWorld *replicated;
    OgPersistence *persistence;
    OgIdentity identity;
    OgIdentity pending_identity;
    bool rotating;
    OgSessionConfig config;
    OgContribution contribution;
    OgSocket *socket;
    bool hosting;
    bool coordinator;
    bool ready;
    bool writable;
    bool incompatible;
    bool rejected;
    bool election;
    bool destroying;
    bool suspended;

    Conn *conns[MAX_CONNS];
    uint64_t server_conn;
    OgAddr initial_addr, initial_outside;
    OgAddr reached;    /* where the host is, which may have changed since the invitation */
    uint8_t reached_key[32];
    uint32_t outside_ip; /* where the last host saw this home, or 0 */
    OgRouter *router;
    uint8_t initial_key[32];
    bool initial_pinned;
    uint8_t world_id[16];
    bool known_world;
    uint8_t owner_key[32];
    bool known_owner;
    uint8_t token[32];
    bool has_token;

    uint8_t cookie_secret[32];
    Bucket incoming, handshake_rate, upload, download;

    PlayerRuntime players[OG_MAX_MEMBERS];
    KickEntry kicks[OG_MAX_MEMBERS];

    double now, accumulator;
    double last_heartbeat, last_snapshot, last_save, last_checkpoint;
    double last_announce, last_regions, last_relay;
    double election_start, election_retry;
    double last_coordinator_seen;
    uint64_t voted_epoch;
    uint8_t voted_for[32];
    uint64_t highest_epoch;

    Candidate candidates[OG_MAX_MEMBERS];
    unsigned candidate_count;

    char directory[768];
    bool movement_dirty;
    bool world_dirty;

    uint32_t action_seq;
    uint32_t move_seq;
    OgVec3 predicted;
    bool prediction_pending;
    double prediction_time;
    bool move_pending;
    double last_move_send;

    PendingAction pending[64];
    uint64_t next_pending;

    /* Quorum commit state. */
    bool committing;
    uint64_t commit_sequence;
    double commit_started;
    struct {
        uint64_t requester;
        uint32_t request;
        int actor;
        OgAction action;
    } deferred[32];
    unsigned deferred_count;

    Task tasks[MAX_TASKS];
    Workers workers;
    uint64_t next_task;
    double remote_work_budget, remote_work_time;

    char status[192];
    char messages[32][192];
    unsigned message_head, message_count;

    OgSessionStats stats;
    uint64_t rate_sent, rate_received;
    double rate_time;

    OgRelay *member_relay;
    bool relay_registered;
    uint8_t relay_cookie[16];

    OgSessionUpdates *updates;

    /* Previous coordinator probing after loading a saved multiplayer world. */
    bool probing;
    double probe_until;
    OgWorld *conflict;
    bool has_conflict;
    bool reconnect_initial;
    unsigned vote_count;
    uint32_t vote_mask;
    bool vote_requested;
    uint64_t proposed_epoch;
    double last_partition_probe;

    /* A host without other players. It remembers the version that the others
     * know, because they may have gone on from there. */
    bool alone, alone_played;
    double alone_since, alone_until;
    uint64_t alone_epoch, alone_sequence;
    OgVec3 alone_position;
    uint64_t unix_time; /* at the last update */
    uint8_t heir[32];   /* whom this player gave the world to */
    double initial_retry;
    unsigned initial_attempts;

    OgNetwork network;
    OgReleaseInfo release;
    uint8_t *manifest;
    size_t manifest_len;
    bool multiplayer_allowed;
    OgCompatResult compat_result;
    OgReleaseInfo remote_release;
    bool have_remote_release;
    uint32_t content;
    OgSecurityPolicy policy;
    uint8_t policy_raw[OG_POLICY_MAX_BYTES];
    size_t policy_len;

    OgUpgradeStatus upgrade;
    uint64_t upgrade_id;
    double upgrade_deadline;
    uint64_t upgrade_current;
    uint8_t upgrade_current_key[32];
    bool upgrade_local_done;
    uint8_t successor[32];
    OgAddr successor_addr;
    double last_civ_day;
};

/* Common utilities */
bool same_key(const uint8_t *a, const uint8_t *b);
void hash_parts(uint8_t out[32], const void *a, size_t an, const void *b, size_t bn);
void bucket_init(Bucket *b, double rate, double burst);
bool bucket_take(Bucket *b, double amount);
void bucket_rate(Bucket *b, double rate, double burst);
double kbps_bytes(uint32_t kbps);
void session_status(OgSession *s, const char *fmt, ...);
/* The last host listed players in its own home with their addresses there. From
 * outside, they share the address of that home's router. Returns 0 inside that home,
 * or if this player does not know the address. */
uint32_t session_host_ip(const OgSession *s);
/* Enter this computer's address at home in the list of members, as hosts do. */
void session_list_self(OgSession *s);
/* Whoever hosts asks the router. known is the port at which the others look for this
 * player from outside, or 0. */
void session_open_router(OgSession *s, uint16_t known);
void session_event(OgSession *s, const char *fmt, ...);
int local_index(const OgSession *s);
Conn *conn_by_id(OgSession *s, uint64_t id);
Conn *conn_by_key(OgSession *s, const uint8_t key[32]);
Conn *server_connection(OgSession *s);

/* Transport */
bool net_open(OgSession *s, uint16_t port);
void net_close(OgSession *s);
Conn *net_connect(OgSession *s, OgAddr addr, const uint8_t *pin, uint8_t purpose, bool relayed);
bool net_send(OgSession *s, Conn *c, const OgWriter *w, bool reliable);
void net_poll(OgSession *s);
void net_flush(OgSession *s);
void net_goodbye(OgSession *s);
void net_drop(OgSession *s, Conn *c, bool notify);
void net_reap(OgSession *s);
bool net_raw_send(OgSession *s, OgAddr to, const void *data, size_t len);
void net_relay_register(OgSession *s, bool force);
uint16_t net_negotiate(uint16_t amin, uint16_t amax, uint16_t bmin, uint16_t bmax);

/* Session messages */
enum {
    M_JOIN = 1,
    M_WELCOME,
    M_READY,
    M_REJECT,
    M_DELTA,
    M_SNAPSHOT,
    M_RESYNC,
    M_ACK_STATE,
    M_MOVE,
    M_PLAYERS,
    M_CORRECTION,
    M_ACTION,
    M_ACTION_RESULT,
    M_CHAT,
    M_PRESENCE,
    M_CAPABILITY,
    M_HEARTBEAT,
    M_LEAVE,
    M_HANDOFF,
    M_PEER_STATUS,
    M_VOTE_REQUEST,
    M_VOTE,
    M_TASK,
    M_TASK_RESULT,
    M_TASK_CANCEL,
    M_TASK_REFUSE,
    M_REGION_CHECK,
    M_REGION_RESULT,
    M_ROTATE,
    M_ROTATED,
    M_UPDATE_REQUEST,
    M_UPDATE_RESPONSE,
    M_REDIRECT,
    M_COMMIT,
    M_PREPARE,
    M_PLAYERS_ACK,
    M_RELAY_INFO,
    M_RELEASE,
    M_RELEASE_REJECT,
    M_POLICY,
    M_UPGRADE_PROPOSE,
    M_UPGRADE_READY,
    M_UPGRADE_GO,
    M_UPGRADE_ABORT
};

bool compat_session_init(OgSession *s);
void compat_session_free(OgSession *s);
bool compat_bind_world(OgSession *s, const char *dir);
void compat_put_info(OgWriter *w, const OgReleaseInfo *i);
void compat_get_info(OgReader *r, OgReleaseInfo *i);
uint16_t compat_protocol_min(const OgSession *s);
OgCompatResult compat_check_peer(OgSession *s, const OgReleaseInfo *remote, uint8_t purpose);
void compat_connected(OgSession *s, Conn *c);
/* Returns true if the message was consumed by the compatibility layer. */
bool compat_receive(OgSession *s, Conn *c, uint8_t type, OgReader *r, bool reliable);
void compat_update(OgSession *s);
void compat_disconnected(OgSession *s, Conn *c);

void msg_init(OgWriter *w, uint8_t type);
void session_connected(OgSession *s, Conn *c);
void session_disconnected(OgSession *s, Conn *c);
/* This player ran the world, follows another host, and has not received that host's
 * version yet. If the other host refuses, the game goes on with the own version. */
bool session_was_host(const OgSession *s);
void session_receive(OgSession *s, Conn *c, const uint8_t *data, size_t len, bool reliable);

/* Game simulation */
void action_encode(OgWriter *w, const OgAction *a);
void action_decode(OgReader *r, OgAction *a);
bool game_validate(OgSession *s, int actor, const OgAction *a, const char **reason);
bool game_execute(OgSession *s, int actor, const OgAction *a);
void game_shuffle(OgWorld *w);
bool game_move(OgSession *s, int actor, OgVec3 pos, float yaw, float pitch);
/* The same direction between -pi and pi. Other players choose these numbers. */
float wrap_angle(float a);
bool game_access(OgSession *s, const uint8_t key[32], const uint8_t *token, uint8_t *role, int *invite);
/* Can somebody still use an invitation to this world? */
bool game_expects_guests(const OgSession *s);
bool commit_world(OgSession *s, const uint8_t *event, size_t event_len);
void session_broadcast(OgSession *s, const OgWriter *w, bool reliable, bool replicas_only);
bool send_world(OgSession *s, Conn *c, uint8_t type);
void session_enforce_access(OgSession *s);
void put_vec(OgWriter *w, OgVec3 v);
OgVec3 get_vec(OgReader *r);

/* Distributed authority */
void authority_send_status(OgSession *s, Conn *c);
void session_send_capability(OgSession *s, Conn *c);
void authority_start_election(OgSession *s, const char *reason);
void authority_update(OgSession *s);
void authority_receive(OgSession *s, Conn *c, uint8_t type, OgReader *r);
void authority_handoff(OgSession *s);
void authority_regions(OgSession *s);
bool authority_can_write(OgSession *s);
unsigned authority_quorum(OgSession *s);
void authority_probe(OgSession *s);
void authority_alone(OgSession *s, uint64_t epoch, uint64_t sequence);
void authority_lost(OgSession *s, int member);
void authority_reclaim(OgSession *s, const uint8_t key[32]);
bool authority_plausible(const OgSession *s, uint64_t epoch);
bool authority_receive_world(OgSession *s, Conn *c, OgWorld *w);
void authority_save_replica(OgSession *s, bool force);

/* Tasks */
void tasks_update(OgSession *s);
void tasks_receive(OgSession *s, Conn *c, uint8_t type, OgReader *r);
void tasks_disconnect(OgSession *s, Conn *c);
void tasks_destroy(OgSession *s);
void tasks_contribution(OgSession *s);
void tasks_send_capability(OgSession *s, Conn *c);

/* Discovery and relay */
void discovery_announce(OgSession *s);
bool discovery_receive(OgSession *s, OgAddr from, const uint8_t *data, size_t len);
bool relay_receive(OgSession *s, OgAddr from, const uint8_t *data, size_t len);
bool relay_wrap_send(OgSession *s, const uint8_t destination[32], const void *data, size_t len);

/* Updates */
void updates_poll(OgSession *s);
void updates_receive(OgSession *s, Conn *c, uint8_t type, OgReader *r);
void updates_detach_session(OgSession *s);

#endif
