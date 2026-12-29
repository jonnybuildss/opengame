#include "../networking/internal.h"
#include "og/session_ext.h"

/* How often a host looks for absent members, and for how long. */
#define PROBE_INTERVAL 5.0
#define PROBE_TIME 2.0

/* How long a host that was away looks for others who went on without it, counted
 * from when its computer is online. */
#define RETURN_TIME 120.0
/* A host whose player has done nothing for this long after losing the others is
 * only running, but nobody is playing there. */
#define IDLE_TIME 60.0
/* Two such rounds. What players said since then counts, and a host does not react
 * to another one until everybody could be heard. */
#define LISTEN_TIME 7.0
/* How long to ignore a player after a claim. The time doubles with each claim that
 * leads to nothing. */
#define ANSWER_TIME 60.0
/* Numbers further ahead are made up, because nobody can have missed so many changes
 * of the host. A running host has missed fewer than one that returns. Without these
 * limits, one claim could leave no higher numbers for later hosts. */
#define EPOCH_JUMP 100000u
#define INSIST_JUMP 1000u

static bool eligible(const OgWorld *w, int i) {
    return i >= 0 && i < w->member_count && !w->members[i].banned &&
           w->members[i].role >= OG_ROLE_MEMBER;
}

unsigned authority_quorum(OgSession *s) {
    unsigned n = 0;
    for (int i = 0; i < s->world->member_count; i++)
        if (eligible(s->world, i)) n++;
    return n / 2 + 1;
}

bool authority_can_write(OgSession *s) {
    if (!s || !s->coordinator || !s->ready || s->election) return false;
    if (!s->world->quorum) return true;

    /* A single-player world that has never hosted remains writable. */
    if (!s->hosting && !s->socket) return true;

    unsigned count = 1;
    for (int i = 0; i < s->world->member_count; i++) {
        if (i == local_index(s) || !eligible(s->world, i)) continue;
        for (int j = 0; j < MAX_CONNS; j++) {
            Conn *c = s->conns[j];
            if (c && c->state == C_ESTABLISHED && c->admitted &&
                same_key(c->key, s->world->members[i].key)) {
                count++;
                break;
            }
        }
    }
    return count >= authority_quorum(s);
}

void authority_save_replica(OgSession *s, bool force) {
    if (!s->ready) return;
    if (s->coordinator) return;
    if (!s->contribution.contribute_storage || !s->directory[0]) return;

    uint64_t limit = (uint64_t)s->contribution.storage_mb * 1024 * 1024;
    if (s->config.disk_limit && s->config.disk_limit < limit) limit = s->config.disk_limit;
    if (!limit) return;

    if (!s->persistence) {
        /* Open an existing replica only after the player has consented. */
        char manifest0[1024], manifest1[1024];
        if (!og_path(manifest0, sizeof(manifest0), s->directory, "og-manifest-0") ||
            !og_path(manifest1, sizeof(manifest1), s->directory, "og-manifest-1")) {
            session_status(s, "Replica directory path is too long");
            return;
        }
        OgWorldBinding binding;
        int bound = og_binding_read(s->directory, &binding);
        if (bound < 0 || (bound > 0 && !og_equal(binding.network, s->network.id, 32))) {
            session_status(s, "Replica directory belongs to another network");
            return;
        }
        if (og_file_exists(manifest0) || og_file_exists(manifest1)) {
            OgWorld *old = og_world_new();
            if (!old) return;
            s->persistence = og_persistence_open(s->directory, old, limit);
            if (s->persistence && memcmp(old->id, s->world->id, 16)) {
                og_persistence_close(s->persistence);
                s->persistence = NULL;
                session_status(s, "Replica directory belongs to another world");
                og_world_delete(old);
                return;
            }
            og_world_delete(old);
        } else {
            s->persistence = og_persistence_create(s->directory, s->world, limit);
        }
        if (s->persistence && !bound) compat_bind_world(s, s->directory);
        if (!s->persistence) {
            session_status(s, "Could not create persistent world replica");
            return;
        }
    }

    if (!og_persistence_record(s->persistence, s->world)) {
        session_status(s, "Could not save world replica");
        return;
    }
    if (force) {
        OgPersistenceStats st;
        og_persistence_stats(s->persistence, &st);
        if (st.journal_records >= 64)
            og_persistence_checkpoint(s->persistence, s->world);
    }
}

/* Keep this version, because the game goes on with another one. */
static void preserve_version(OgSession *s, bool diverged) {
    if (!s->has_conflict || memcmp(s->conflict->head, s->world->head, 32)) {
        og_world_copy(s->conflict, s->world);
        s->has_conflict = true;
        /* Keep a durable copy only where the local player already stores this world. */
        if (s->persistence) og_persistence_set_aside(s->persistence, s->world);
        if (diverged) session_event(s, "World histories diverged; previous local state was preserved");
    }
}

bool authority_receive_world(OgSession *s, Conn *c, OgWorld *w) {
    (void)c;
    if (!s->ready) return true;
    s->alone = false;
    if (!memcmp(s->world->head, w->head, 32)) return true;

    /* A normal update from the current coordinator extends the local history.
     * If the epoch changed, retain the previous state when it cannot be shown to
     * be an ancestor. A former host has already done so. */
    if (w->sequence == s->world->sequence ||
        (w->epoch > s->world->epoch && w->sequence < s->world->sequence)) preserve_version(s, true);
    return true;
}

/* ---------- One player runs the world ---------- */

bool authority_plausible(const OgSession *s, uint64_t epoch) {
    return epoch <= s->highest_epoch || epoch - s->highest_epoch <= EPOCH_JUMP;
}

/* A host without other players speaks of the version that the others know and of
 * the changes made since. Its own housekeeping does not count, or an outdated copy
 * would look newer than the version that the others kept playing in. */
static void own_version(const OgSession *s, uint64_t *epoch, uint64_t *sequence) {
    bool alone = s->coordinator && s->alone;
    *epoch = alone ? s->alone_epoch : s->world->epoch;
    *sequence = alone ? s->alone_sequence : s->world->sequence;
}

void authority_alone(OgSession *s, uint64_t epoch, uint64_t sequence) {
    int me = local_index(s);
    s->alone = true;
    s->alone_played = false;
    s->alone_since = og_time();
    s->alone_until = 0;
    s->alone_epoch = epoch;
    s->alone_sequence = sequence;
    if (me >= 0) {
        const OgMember *m = &s->world->members[me];
        s->alone_position = (OgVec3){m->x, m->y, m->z};
    }
}

/* This host was away, so the others may have gone on without it. */
static void came_back(OgSession *s) {
    if (!s->alone) authority_alone(s, s->world->epoch, s->world->sequence);
    s->alone_until = og_time() + RETURN_TIME;
}

void authority_lost(OgSession *s, int member) {
    s->players[member].lost = og_time();
    if (s->alone) return;
    for (int i = 0; i < s->world->member_count; i++)
        if (i != local_index(s) && s->players[i].online) return;
    authority_alone(s, s->world->epoch, s->world->sequence);
}

static void watch_while_alone(OgSession *s, double now) {
    int me = local_index(s);
    if (me >= 0) {
        const OgMember *m = &s->world->members[me];
        if (fabs(m->x - s->alone_position.x) + fabs(m->z - s->alone_position.z) > 0.25)
            s->alone_played = true;
    }
    if (s->hosting && now < s->alone_until && now - s->last_partition_probe >= PROBE_INTERVAL &&
        !s->config.loopback_only && og_local_ip() == 0x7f000001u)
        s->alone_until = now + RETURN_TIME; /* not online yet */

    /* A player who still sends something has not gone on elsewhere. Wait for what
     * arrived before this host noticed that it was away. */
    for (int i = 0; i < MAX_CONNS; i++) {
        const Conn *c = s->conns[i];
        if (c && c->state == C_ESTABLISHED && c->admitted && c->last_recv > s->alone_since + 1)
            s->alone = false;
    }
}

void authority_send_status(OgSession *s, Conn *c) {
    if (!s->ready || !c || c->state != C_ESTABLISHED) return;
    uint64_t epoch, sequence;
    own_version(s, &epoch, &sequence);
    OgWriter w;
    msg_init(&w, M_PEER_STATUS);
    og_put_u64(&w, epoch);
    og_put_u64(&w, sequence);
    og_put(&w, s->world->head, 32);
    og_put_u8(&w, s->coordinator && !s->election ? 1 : 0);
    og_put_u8(&w, s->contribution.contribute_storage ? 1 : 0);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static Candidate *candidate(OgSession *s, const uint8_t key[32], bool create) {
    for (unsigned i = 0; i < s->candidate_count; i++)
        if (same_key(s->candidates[i].key, key)) return &s->candidates[i];
    if (!create || s->candidate_count >= OG_MAX_MEMBERS) return NULL;
    Candidate *c = &s->candidates[s->candidate_count++];
    memset(c, 0, sizeof(*c));
    memcpy(c->key, key, 32);
    return c;
}

static void self_candidate(OgSession *s, Candidate *c) {
    memset(c, 0, sizeof(*c));
    memcpy(c->key, s->identity.public_key, 32);
    own_version(s, &c->epoch, &c->sequence);
    memcpy(c->head, s->world->head, 32);
    int me = local_index(s);
    c->role = me >= 0 ? s->world->members[me].role : OG_ROLE_NONE;
    c->coordinator = s->coordinator && !s->election;
    c->storage = s->persistence != NULL;
    c->reachable = true;
    c->seen = og_time();
}

/* Prefer a surviving active coordinator, then the newest state, then role. */
static bool better(const Candidate *a, const Candidate *b) {
    if (a->coordinator != b->coordinator) {
        /* An active coordinator wins unless another active coordinator is newer.
         * A noncoordinator with a higher epoch cannot displace an active one
         * without an election. */
        if (a->coordinator && a->epoch >= b->epoch) return true;
        if (b->coordinator && b->epoch >= a->epoch) return false;
    }
    if (a->epoch != b->epoch) return a->epoch > b->epoch;
    if (a->sequence != b->sequence) return a->sequence > b->sequence;
    if (a->role != b->role) return a->role > b->role;
    if (a->storage != b->storage) return a->storage > b->storage;
    return memcmp(a->key, b->key, 32) < 0;
}

static bool connect_member(OgSession *s, int i, uint8_t purpose, Conn **out) {
    OgMember *m = &s->world->members[i];
    if (out) *out = NULL;
    if (i == local_index(s) || m->banned || m->role == OG_ROLE_NONE) return false;

    for (int j = 0; j < MAX_CONNS; j++) {
        Conn *c = s->conns[j];
        if (c && c->state != C_CLOSED && c->purpose == purpose && same_key(c->key, m->key)) {
            if (out) *out = c;
            return true;
        }
    }
    OgAddr a = {m->ip, m->port};
    bool relayed = s->config.use_relay;
    if (!relayed && (!a.ip || !a.port)) return false;
    Conn *c = net_connect(s, a, m->key, purpose, relayed);
    if (out) *out = c;
    return c != NULL;
}

static void connect_all_members(OgSession *s) {
    if (!s->socket && !net_open(s, 0)) return;
    for (int i = 0; i < s->world->member_count; i++) {
        if (i == local_index(s)) continue;
        if (s->world->members[i].role == OG_ROLE_NONE) continue;
        connect_member(s, i, PURPOSE_PEER, NULL);
    }
}

void authority_start_election(OgSession *s, const char *reason) {
    if (s->destroying || s->rejected || !s->ready) return;
    if (s->election) return;
    s->election = true;
    s->coordinator = false;
    s->writable = false;
    s->election_start = og_time();
    s->election_retry = og_time();
    s->candidate_count = 0;
    s->vote_count = 0;
    s->vote_requested = false;
    s->server_conn = 0;
    session_status(s, "%s; selecting a new coordinator", reason);
    session_event(s, "%s", reason);
    connect_all_members(s);
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && c->state == C_ESTABLISHED && c->purpose == PURPOSE_PEER)
            authority_send_status(s, c);
    }
}

static void close_other_connections(OgSession *s, uint64_t keep) {
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state == C_CLOSED || c->local_id == keep) continue;
        c->admitted = false;
        c->state = C_CLOSED;
    }
}

static void promote(OgSession *s, uint64_t epoch) {
    if (!s->socket && !net_open(s, 0)) return;
    OgWorld *w = s->world;
    int me = local_index(s);
    if (!eligible(w, me)) return;

    close_other_connections(s, 0);
    s->election = false;
    s->coordinator = true;
    s->hosting = true;
    s->writable = true;
    s->probing = false;
    s->server_conn = 0;
    session_open_router(s, w->members[me].port);
    /* From now on, this player lists the others. */
    uint32_t home = session_host_ip(s);
    for (int i = 0; home && i < w->member_count; i++)
        if (w->members[i].port && !og_ip_public(w->members[i].ip)) w->members[i].ip = home;
    authority_probe(s); /* a router lets in only those who have been sent something */

    uint64_t base = OG_MAX(w->epoch, s->highest_epoch);
    w->epoch = epoch > base ? epoch : base + 1;
    s->highest_epoch = w->epoch;
    memcpy(w->coordinator, s->identity.public_key, 32);
    session_list_self(s);

    s->alone = false;
    for (int i = 0; i < w->member_count; i++) {
        s->players[i].online = i == me;
        s->players[i].lost = 0;
    }
    for (int i = 0; i < w->region_count; i++) {
        memcpy(w->regions[i].coordinator, s->identity.public_key, 32);
        w->regions[i].epoch++;
        w->regions[i].lease_tick = w->tick + (uint64_t)s->config.tick_rate * 30;
    }

    /* The new coordinator must persist its authority epoch if it stores data. */
    if (!commit_world(s, (const uint8_t *)"authority", 9)) {
        session_status(s, "Could not save new coordinator state");
    }
    s->last_regions = 0;
    session_status(s, "Became world coordinator");
    session_event(s, "You are now the world coordinator");
}

/* A player said that they run the world, but this host kept its version or has not
 * received the other one yet. Each time, it takes longer to believe them again. */
static void doubt(OgSession *s, int member) {
    s->players[member].claims++;
    s->players[member].answered = og_time();
}

static bool doubted(const OgSession *s, int member, unsigned chances) {
    const PlayerRuntime *p = &s->players[member];
    return p->claims >= chances &&
           og_time() - p->answered < ANSWER_TIME * (double)(1u << OG_MIN(p->claims - 1, 6u));
}

static void follow(OgSession *s, const Candidate *c) {
    int m = og_world_member(s->world, c->key);
    if (m < 0) return;
    doubt(s, m);

    if (s->coordinator) {
        /* Preserve the local history before following another coordinator. Do so even
         * if nothing happened here, because the other version may be a forgery. */
        preserve_version(s, !s->alone || s->alone_played);
        session_event(s, "%s runs this world; joining their game", s->world->members[m].name);
        /* Alone, this host may have counted further than the version it follows. */
        s->highest_epoch = OG_MIN(s->highest_epoch, c->epoch);
    }

    close_other_connections(s, 0);
    s->coordinator = false;
    s->hosting = false;
    s->election = false;
    s->probing = false;
    s->writable = false;

    OgAddr addr = c->addr;
    if (!addr.port) {
        addr.ip = s->world->members[m].ip;
        addr.port = s->world->members[m].port;
    }
    bool relayed = s->config.use_relay;
    Conn *n = net_connect(s, addr, c->key, PURPOSE_JOIN, relayed);
    s->server_conn = n ? n->local_id : 0;
    s->last_coordinator_seen = og_time();
    if (!n) authority_start_election(s, "Could not connect to new coordinator");
    else session_status(s, "Connecting to new coordinator");
}

void authority_handoff(OgSession *s) {
    if (!s->coordinator || !s->ready) return;
    Candidate best;
    bool found = false;
    memset(&best, 0, sizeof(best));

    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state != C_ESTABLISHED || !c->admitted || !c->synced) continue;
        int m = og_world_member(s->world, c->key);
        if (!eligible(s->world, m)) continue;
        Candidate x;
        memset(&x, 0, sizeof(x));
        memcpy(x.key, c->key, 32);
        x.epoch = s->world->epoch;
        x.sequence = c->ack_sequence;
        x.role = s->world->members[m].role;
        x.storage = c->contribution.contribute_storage;
        x.addr = c->addr;
        if (!found || better(&x, &best)) {
            best = x;
            found = true;
        }
    }

    if (!found) {
        OgWriter w;
        msg_init(&w, M_LEAVE);
        session_broadcast(s, &w, true, false);
        og_writer_free(&w);
        return;
    }

    OgMember *m = &s->world->members[og_world_member(s->world, best.key)];
    memcpy(s->successor, best.key, 32);
    s->successor_addr = (OgAddr){m->ip ? m->ip : best.addr.ip, m->port ? m->port : best.addr.port};
    OgWriter w;
    msg_init(&w, M_HANDOFF);
    og_put(&w, best.key, 32);
    og_put_u32(&w, m->ip);
    og_put_u16(&w, m->port);
    og_put_u64(&w, s->world->epoch + 1);
    og_put_u64(&w, s->world->sequence);
    og_put(&w, s->world->head, 32);
    session_broadcast(s, &w, true, false);
    og_writer_free(&w);
}

/* The owner's own copy goes on when somebody tries to take the world away. */
void authority_reclaim(OgSession *s, const uint8_t key[32]) {
    int m = og_world_member(s->world, key);
    s->stats.packets_rejected++;
    og_wipe(&s->pending_identity, sizeof(s->pending_identity));
    s->rotating = false;
    promote(s, 0);
    authority_alone(s, s->world->epoch, s->world->sequence);
    if (m < 0) return;
    s->players[m].distrusted = true;
    session_event(s, "%s tried to take this world from you; you run your own copy again",
                  s->world->members[m].name);
}

/* Those who are in one version of the world. */
typedef struct {
    int players;
    int first; /* the one with the highest role */
    bool changing; /* somebody joined it so recently that this does not count yet */
} Side;

static bool outranks(const OgWorld *w, int a, int b) {
    if (w->members[a].role != w->members[b].role) return w->members[a].role > w->members[b].role;
    return a < b;
}

static void add_player(const OgWorld *w, Side *side, int member) {
    if (!side->players++ || outranks(w, member, side->first)) side->first = member;
}

static bool stronger(const OgWorld *w, const Side *a, const Side *b) {
    return a->players != b->players ? a->players > b->players : outranks(w, a->first, b->first);
}

/* Who is in the version of another host? Everybody who can be reached says so, and
 * nobody can say it for somebody else. A player who only lost the connection to
 * this host comes back at once instead. Of players who cannot be reached only the
 * connection is known, and one that breaks separates a whole group. */
static Side side_of(OgSession *s, const Candidate *host, double patience) {
    const OgWorld *w = s->world;
    int rival = og_world_member(w, host->key);
    double now = og_time(), host_lost = s->players[rival].lost;
    Side side = {0, 0, false};
    add_player(w, &side, rival);
    for (int i = 0; i < w->member_count; i++) {
        const PlayerRuntime *p = &s->players[i];
        if (i == local_index(s) || i == rival || !eligible(w, i) || (s->coordinator && p->online)) continue;
        const Candidate *c = candidate(s, w->members[i].key, false);
        bool there;
        if (c && now - c->seen < LISTEN_TIME) {
            there = !c->coordinator && c->epoch == host->epoch;
            if (there && now - c->since < patience) {
                side.changing = true;
                there = false;
            }
        } else there = p->lost > 0 && host_lost > 0 && fabs(p->lost - host_lost) < 2 * PEER_TIMEOUT;
        if (there) add_player(w, &side, i);
    }
    return side;
}

/* Keep this version. The other host follows a higher epoch. */
static void insist(OgSession *s, int rival, uint64_t epoch) {
    doubt(s, rival);
    s->players[rival].insisted = true;
    if (epoch > s->world->epoch && epoch - s->world->epoch > INSIST_JUMP) {
        s->stats.packets_rejected++;
        return;
    }
    s->world->epoch = OG_MAX(epoch, s->world->epoch) + 1;
    if (!commit_world(s, (const uint8_t *)"authority", 9)) return;
    s->highest_epoch = s->alone_epoch = s->world->epoch;
    s->alone_sequence = s->world->sequence;
    session_event(s, "%s also ran this world; the game goes on with your version",
                  s->world->members[rival].name);
}

/* Other players may say that they run this world and that their version is newer.
 * That is normal after a connection broke or a computer slept. But a modified game
 * can say so at any time, and a guest whose connection failed for a few seconds
 * must not throw everybody else back. So the version with most players goes on, or
 * the one with the highest role if there are equally many.
 *
 * Only the host with the older version acts, so that two hosts never follow each
 * other. */
static void settle_claims(OgSession *s) {
    const OgWorld *w = s->world;
    int me = local_index(s), rival = -1;
    double now = og_time();
    bool away = s->alone && now < s->alone_until;
    Candidate mine, host = {0};
    self_candidate(s, &mine);
    Side here = {0, 0, false}, there = {0, 0, false};

    for (unsigned i = 0; i < s->candidate_count; i++) {
        const Candidate *c = &s->candidates[i];
        int m = og_world_member(w, c->key);
        if (!c->coordinator || now - c->seen > LISTEN_TIME || !eligible(w, m) || !better(c, &mine)) continue;
        /* Nobody plays here and runs the world elsewhere at the same time, unless
         * this host has not noticed yet that it was away. */
        if ((s->players[m].online && !s->alone) || doubted(s, m, 1)) continue;
        if (!away && now - c->since < LISTEN_TIME) continue;
        Side side = side_of(s, c, away ? 0 : PEER_TIMEOUT);
        /* Hear again those who have just changed over. Nobody can delay this forever
         * by changing over again and again. */
        if (side.changing && now - c->since < 2 * LISTEN_TIME) continue;
        if (rival >= 0 && !stronger(w, &side, &there)) continue;
        there = side;
        host = *c;
        rival = m;
    }
    if (rival < 0 || me < 0) return;

    add_player(w, &here, me);
    for (int i = 0; i < w->member_count; i++)
        if (i != me && eligible(w, i) && s->players[i].online) add_player(w, &here, i);

    bool leave;
    if (away) leave = true;
    else if (w->quorum) leave = !authority_can_write(s);
    else if (there.players > here.players) leave = true;
    else if (s->alone && !s->alone_played && !s->config.unattended) {
        if (now - s->alone_since < IDLE_TIME) return;
        leave = true;
    } else if (there.players < here.players && !s->players[rival].insisted) leave = false;
    /* If the other host insists, too, it counts differently, because it cannot
     * reach everybody. Then only the role leads both to the same result. */
    else leave = outranks(w, there.first, here.first);

    if (leave) follow(s, &host);
    else insist(s, rival, host.epoch);
}

void authority_probe(OgSession *s) {
    if (!s->ready || !s->socket) return;
    if (s->alone) came_back(s);
    unsigned others = 0;
    for (int i = 0; i < s->world->member_count; i++) {
        if (i == local_index(s)) continue;
        OgMember *m = &s->world->members[i];
        if (!m->banned && m->role != OG_ROLE_NONE &&
            ((m->ip && m->port) || s->config.use_relay)) others++;
    }
    if (!others) return;
    s->probing = true;
    s->probe_until = og_time() + PROBE_TIME;
    connect_all_members(s);
}

bool og_session_reconnect(OgSession *s) {
    if (!s || !s->ready) return false;
    if (!s->socket && !net_open(s, 0)) return false;
    if (s->coordinator) {
        authority_probe(s);
        return true;
    }
    Conn *c = server_connection(s);
    if (c) {
        s->server_conn = 0;
        c->admitted = false;
        c->state = C_CLOSED;
    }
    authority_start_election(s, "Reconnecting");
    return true;
}

static void send_vote_request(OgSession *s) {
    /* Nobody votes twice for one epoch, so another round needs another one. */
    uint64_t proposed = OG_MAX(OG_MAX(s->world->epoch, s->highest_epoch), s->voted_epoch) + 1;
    s->proposed_epoch = proposed;
    s->vote_requested = true;
    s->vote_count = 1;
    s->voted_epoch = proposed;
    memcpy(s->voted_for, s->identity.public_key, 32);

    OgWriter w;
    msg_init(&w, M_VOTE_REQUEST);
    og_put_u64(&w, proposed);
    og_put_u64(&w, s->world->epoch);
    og_put_u64(&w, s->world->sequence);
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && c->state == C_ESTABLISHED && c->purpose == PURPOSE_PEER)
            net_send(s, c, &w, true);
    }
    og_writer_free(&w);
}

void authority_receive(OgSession *s, Conn *c, uint8_t type, OgReader *r) {
    if (!s->ready) return;
    int member = og_world_member(s->world, c->key);
    if (member < 0 || s->world->members[member].banned ||
        s->world->members[member].role == OG_ROLE_NONE) {
        s->stats.packets_rejected++;
        return;
    }

    if (type == M_HANDOFF) {
        Candidate x;
        memset(&x, 0, sizeof(x));
        og_get(r, x.key, 32);
        x.addr.ip = og_get_u32(r);
        x.addr.port = og_get_u16(r);
        uint64_t epoch = og_get_u64(r);
        x.sequence = og_get_u64(r);
        og_get(r, x.head, 32);
        if (!og_reader_done(r)) return;
        int successor = og_world_member(s->world, x.key);
        if (!eligible(s->world, successor) || epoch <= s->world->epoch || !authority_plausible(s, epoch)) {
            s->stats.packets_rejected++;
            return;
        }
        s->server_conn = 0;
        c->admitted = false;
        c->state = C_CLOSED;

        if (same_key(x.key, s->identity.public_key)) {
            promote(s, epoch);
        } else {
            x.epoch = epoch;
            x.coordinator = true;
            follow(s, &x);
            /* The last host said this, and the new one may not know it yet. */
            s->players[successor].claims = 0;
        }
        session_event(s, "Coordinator handed over to %s", s->world->members[successor].name);
        return;
    }

    if (type == M_PEER_STATUS) {
        Candidate x;
        memset(&x, 0, sizeof(x));
        memcpy(x.key, c->key, 32);
        x.epoch = og_get_u64(r);
        x.sequence = og_get_u64(r);
        og_get(r, x.head, 32);
        x.coordinator = og_get_bool(r);
        x.storage = og_get_bool(r);
        if (!og_reader_done(r)) return;
        x.role = s->world->members[member].role;
        x.addr = c->addr;
        x.relayed = c->relayed;
        x.reachable = true;
        x.seen = og_time();

        if ((x.coordinator && !eligible(s->world, member)) || s->players[member].distrusted ||
            !authority_plausible(s, x.epoch)) {
            s->stats.packets_rejected++;
            return;
        }
        Candidate *dst = candidate(s, c->key, true);
        if (!dst) return;
        bool again = dst->coordinator == x.coordinator && dst->epoch == x.epoch &&
                     x.seen - dst->seen < 2 * LISTEN_TIME;
        x.since = again ? dst->since : x.seen;
        *dst = x;
        return;
    }

    if (type == M_VOTE_REQUEST) {
        uint64_t proposed = og_get_u64(r);
        uint64_t epoch = og_get_u64(r);
        uint64_t sequence = og_get_u64(r);
        if (!og_reader_done(r)) return;

        bool grant = eligible(s->world, member) &&
                     proposed > s->world->epoch && authority_plausible(s, proposed) &&
                     (epoch > s->world->epoch ||
                      (epoch == s->world->epoch && sequence >= s->world->sequence)) &&
                     (proposed > s->voted_epoch ||
                      (proposed == s->voted_epoch && same_key(s->voted_for, c->key)));

        /* Do not vote to replace a coordinator that is still reachable. */
        if (s->coordinator && !s->election) grant = false;
        if (!s->coordinator && !s->election) {
            Conn *server = server_connection(s);
            if (server && server->state == C_ESTABLISHED &&
                og_time() - s->last_coordinator_seen < PEER_TIMEOUT)
                grant = false;
        }

        if (grant) {
            s->voted_epoch = proposed;
            memcpy(s->voted_for, c->key, 32);
        }
        OgWriter w;
        msg_init(&w, M_VOTE);
        og_put_u64(&w, proposed);
        og_put_u8(&w, grant ? 1 : 0);
        net_send(s, c, &w, true);
        og_writer_free(&w);
        return;
    }

    if (type == M_VOTE) {
        uint64_t proposed = og_get_u64(r);
        bool grant = og_get_bool(r);
        if (!og_reader_done(r) || !s->election || !s->vote_requested ||
            proposed != s->proposed_epoch || !grant || !eligible(s->world, member)) return;
        if (!(s->vote_mask & (1u << member))) {
            s->vote_mask |= 1u << member;
            s->vote_count++;
        }
    }
}

void authority_update(OgSession *s) {
    if (!s->ready) return;
    double now = og_time();

    /* The others give up on a computer that slept longer than this. Use the clock
     * of the system, because og_time may stand still during sleep. */
    uint64_t clock_time = og_unix_time();
    if (s->unix_time && clock_time > s->unix_time + (uint64_t)PEER_TIMEOUT && s->coordinator && s->hosting) {
        came_back(s);
        s->candidate_count = 0;
    }
    s->unix_time = clock_time;
    if (s->coordinator && s->alone) watch_while_alone(s, now);

    if (s->probing && now >= s->probe_until) {
        s->probing = false;
        if (s->coordinator) {
            for (int i = 0; i < MAX_CONNS; i++) {
                Conn *c = s->conns[i];
                if (c && c->state != C_CLOSED && c->purpose == PURPOSE_PEER) {
                    c->state = C_CLOSED;
                }
            }
            settle_claims(s);
            if (!s->coordinator) return;
        }
    }

    if (s->coordinator) {
        if (s->world->quorum) {
            bool can = authority_can_write(s);
            if (can != s->writable) {
                session_status(s, can ? "World coordinator restored majority" :
                                        "World paused: majority of members is unavailable");
            }
            s->writable = can;
        }

        /* Periodically contact absent members to detect a healed partition. Only
         * those can be reached that advertised an endpoint or use the relay, but
         * the others may contact this host. */
        if (s->hosting && !s->probing && now - s->last_partition_probe >= PROBE_INTERVAL) {
            s->last_partition_probe = now;
            for (int i = 0; i < s->world->member_count; i++) {
                if (i == local_index(s) || !eligible(s->world, i) || s->players[i].online) continue;
                connect_member(s, i, PURPOSE_PEER, NULL);
                s->probing = true;
                s->probe_until = now + PROBE_TIME;
            }
        }
        return;
    }

    if (!s->election) {
        if (!s->rejected && now - s->last_coordinator_seen > PEER_TIMEOUT + 1.0) {
            Conn *c = server_connection(s);
            if (c) {
                s->server_conn = 0;
                c->admitted = false;
                c->state = C_CLOSED;
            }
            authority_start_election(s, "Coordinator timed out");
        }
        return;
    }

    /* Retry connections and exchange status while electing. */
    if (now - s->election_retry >= 0.5) {
        s->election_retry = now;
        connect_all_members(s);
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *c = s->conns[i];
            if (c && c->state == C_ESTABLISHED && c->purpose == PURPOSE_PEER)
                authority_send_status(s, c);
        }
    }

    if (now - s->election_start < 0.8) return;

    /* Follow a running host. If it is the one that this player came from, leave it to
     * the hosts whose version goes on. Do not wait forever for one that never lets
     * this player in. */
    const Candidate *host = NULL;
    Side strongest = {0, 0, false};
    for (unsigned i = 0; i < s->candidate_count; i++) {
        const Candidate *c = &s->candidates[i];
        int m = og_world_member(s->world, c->key);
        if (!c->coordinator || now - c->seen > 2.0 || c->epoch < s->world->epoch ||
            !eligible(s->world, m) || doubted(s, m, 2)) continue;
        Side side = side_of(s, c, 0);
        bool former = same_key(c->key, s->world->coordinator);
        if (!host || former || stronger(s->world, &side, &strongest)) {
            host = c;
            strongest = side;
        }
        if (former) break;
    }
    if (host) {
        Candidate copy = *host;
        follow(s, &copy);
        return;
    }

    Candidate best, me;
    self_candidate(s, &me);
    best = me;
    bool best_valid = eligible(s->world, local_index(s));
    unsigned reachable = 1;

    for (unsigned i = 0; i < s->candidate_count; i++) {
        Candidate *c = &s->candidates[i];
        if (!c->reachable || now - c->seen > 2.0) continue;
        int m = og_world_member(s->world, c->key);
        if (!eligible(s->world, m) || (c->coordinator && doubted(s, m, 2))) continue;
        reachable++;
        if (!best_valid || better(c, &best)) {
            best = *c;
            best_valid = true;
        }
    }
    if (!best_valid) return;

    if (same_key(best.key, s->identity.public_key)) {
        if (!s->vote_requested) {
            s->vote_mask = 0;
            send_vote_request(s);
        }
        unsigned needed = s->world->quorum ? authority_quorum(s) : reachable / 2 + 1;
        if (s->vote_count >= needed) {
            uint64_t epoch = s->world->epoch, sequence = s->world->sequence;
            promote(s, s->proposed_epoch);
            if (reachable == 1 && s->coordinator) {
                /* Perhaps only this player lost the connection. */
                authority_alone(s, epoch, sequence);
                came_back(s);
            }
            return;
        }
    }

    /* Restart a stalled election with a small identity-dependent delay. */
    if (now - s->election_start > 3.0) {
        s->election_start = now + (double)(s->identity.public_key[0] % 5) * 0.1;
        s->vote_requested = false;
        s->vote_count = 0;
        s->vote_mask = 0;
    }
}

void authority_regions(OgSession *s) {
    if (!s->coordinator || !s->ready || !authority_can_write(s)) return;
    OgWorld *w = s->world;
    bool changed = false;
    uint64_t lease = (uint64_t)s->config.tick_rate * 30;

    for (int p = 0; p < w->member_count; p++) {
        if (!s->players[p].online) continue;
        OgMember *m = &w->members[p];
        int32_t rx = og_region_of_chunk(og_chunk_of(m->x));
        int32_t rz = og_region_of_chunk(og_chunk_of(m->z));
        int found = -1;
        for (int i = 0; i < w->region_count; i++)
            if (w->regions[i].rx == rx && w->regions[i].rz == rz) { found = i; break; }

        if (found < 0) {
            if (w->region_count < OG_MAX_REGIONS) found = w->region_count++;
            else {
                /* Reuse the least recently renewed region that has no players. */
                for (int i = 0; i < w->region_count; i++) {
                    bool occupied = false;
                    for (int j = 0; j < w->member_count; j++) {
                        if (!s->players[j].online) continue;
                        OgMember *o = &w->members[j];
                        if (og_region_of_chunk(og_chunk_of(o->x)) == w->regions[i].rx &&
                            og_region_of_chunk(og_chunk_of(o->z)) == w->regions[i].rz) {
                            occupied = true;
                            break;
                        }
                    }
                    if (!occupied && (found < 0 || w->regions[i].lease_tick < w->regions[found].lease_tick))
                        found = i;
                }
            }
            if (found < 0) continue;
            OgRegion *g = &w->regions[found];
            memset(g, 0, sizeof(*g));
            g->rx = rx; g->rz = rz;
            memcpy(g->coordinator, s->identity.public_key, 32);
            g->epoch = 1;
            g->lease_tick = w->tick + lease;
            changed = true;
        }
    }

    for (int i = 0; i < w->region_count; i++) {
        OgRegion *g = &w->regions[i];
        uint8_t chosen[32];
        memcpy(chosen, s->identity.public_key, 32);
        double best_latency = 1e9;

        for (int j = 0; j < MAX_CONNS; j++) {
            Conn *c = s->conns[j];
            if (!c || c->state != C_ESTABLISHED || !c->admitted || !c->synced) continue;
            int m = og_world_member(w, c->key);
            if (!eligible(w, m) || !c->contribution.contribute_compute) continue;
            OgMember *p = &w->members[m];
            if (og_region_of_chunk(og_chunk_of(p->x)) != g->rx ||
                og_region_of_chunk(og_chunk_of(p->z)) != g->rz) continue;
            if (c->srtt < best_latency) {
                best_latency = c->srtt;
                memcpy(chosen, c->key, 32);
            }
        }

        if (memcmp(chosen, g->coordinator, 32) != 0) {
            memcpy(g->coordinator, chosen, 32);
            g->epoch++;
            g->lease_tick = w->tick + lease;
            changed = true;
        } else if (g->lease_tick < w->tick + lease / 2) {
            g->lease_tick = w->tick + lease;
            changed = true;
        }
    }

    if (changed) commit_world(s, (const uint8_t *)"regions", 7);
}
