#include "../networking/internal.h"
#include "og/session_ext.h"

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
        og_path(manifest0, sizeof(manifest0), s->directory, "og-manifest-0");
        og_path(manifest1, sizeof(manifest1), s->directory, "og-manifest-1");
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

static void preserve_conflict(OgSession *s, const OgWorld *incoming) {
    if (!s->ready) return;
    if (s->world->sequence == incoming->sequence &&
        !memcmp(s->world->head, incoming->head, 32)) return;
    og_world_copy(s->conflict, s->world);
    s->has_conflict = true;

    /* Keep a durable copy only where the local player already stores this world. */
    if (s->directory[0] && (s->coordinator || s->contribution.contribute_storage)) {
        char path[1024];
        if (og_path(path, sizeof(path), s->directory, "og-conflict.export"))
            og_world_export(s->world, path);
    }
    session_event(s, "World histories diverged; previous local state was preserved");
}

bool authority_receive_world(OgSession *s, Conn *c, OgWorld *w) {
    (void)c;
    if (!s->ready) return true;
    bool same = s->world->epoch == w->epoch && s->world->sequence == w->sequence &&
                !memcmp(s->world->head, w->head, 32);
    if (same) return true;

    /* A normal update from the current coordinator extends the local history.
     * If this node was itself coordinating, or the epoch changed, retain the
     * previous state when it cannot be shown to be an ancestor. */
    if (s->coordinator || (w->epoch == s->world->epoch &&
                           w->sequence == s->world->sequence)) {
        preserve_conflict(s, w);
    } else if (w->epoch > s->world->epoch && w->sequence < s->world->sequence) {
        preserve_conflict(s, w);
    }
    return true;
}

void authority_send_status(OgSession *s, Conn *c) {
    if (!s->ready || !c || c->state != C_ESTABLISHED) return;
    OgWriter w;
    msg_init(&w, M_PEER_STATUS);
    og_put_u64(&w, s->world->epoch);
    og_put_u64(&w, s->world->sequence);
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
    c->epoch = s->world->epoch;
    c->sequence = s->world->sequence;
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
    w->members[me].ip = s->config.loopback_only ? 0x7f000001u : og_local_ip();
    w->members[me].port = og_udp_port(s->socket);

    for (int i = 0; i < w->member_count; i++) s->players[i].online = i == me;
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

static void follow(OgSession *s, const Candidate *c) {
    int m = og_world_member(s->world, c->key);
    if (m < 0) return;

    if (s->coordinator) {
        /* Preserve divergent local history before following another coordinator. */
        if (s->world->epoch != c->epoch || s->world->sequence != c->sequence ||
            memcmp(s->world->head, c->head, 32)) {
            og_world_copy(s->conflict, s->world);
            s->has_conflict = true;
        }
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

void authority_probe(OgSession *s) {
    if (!s->ready || !s->socket) return;
    unsigned others = 0;
    for (int i = 0; i < s->world->member_count; i++) {
        if (i == local_index(s)) continue;
        OgMember *m = &s->world->members[i];
        if (!m->banned && m->role != OG_ROLE_NONE &&
            ((m->ip && m->port) || s->config.use_relay)) others++;
    }
    if (!others) return;
    s->probing = true;
    s->probe_until = og_time() + 2.0;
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
        if (!eligible(s->world, successor) || epoch <= s->world->epoch) {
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

        if (x.coordinator && !eligible(s->world, member)) return;
        Candidate *dst = candidate(s, c->key, true);
        if (dst) *dst = x;

        if (x.epoch > s->highest_epoch) {
            /* Remember higher epochs, but do not let an untrusted status alone
             * change the committed world. */
        }

        if (s->coordinator && !s->election && x.coordinator) {
            Candidate me;
            self_candidate(s, &me);

            /* A resumed host yields to an already running coordinator when the
             * running coordinator has a newer or equivalent history. */
            bool yield = better(&x, &me);
            if (s->probing && x.epoch >= s->resume_epoch && s->resumed) {
                if (x.sequence >= s->world->sequence || x.epoch > s->resume_epoch)
                    yield = true;
            }
            if (yield) {
                follow(s, &x);
            }
        }
        return;
    }

    if (type == M_VOTE_REQUEST) {
        uint64_t proposed = og_get_u64(r);
        uint64_t epoch = og_get_u64(r);
        uint64_t sequence = og_get_u64(r);
        if (!og_reader_done(r)) return;

        bool grant = eligible(s->world, member) &&
                     proposed > s->world->epoch &&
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

    if (s->probing && now >= s->probe_until) {
        s->probing = false;
        s->resumed = false;
        if (s->coordinator) {
            for (int i = 0; i < MAX_CONNS; i++) {
                Conn *c = s->conns[i];
                if (c && c->state != C_CLOSED && c->purpose == PURPOSE_PEER) {
                    c->state = C_CLOSED;
                }
            }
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

        /* Periodically contact absent members to detect a healed partition.
         * This is limited to members that previously advertised endpoints. */
        if (s->hosting && now - s->last_partition_probe >= 5.0) {
            s->last_partition_probe = now;
            bool missing = false;
            for (int i = 0; i < s->world->member_count; i++) {
                if (i != local_index(s) && eligible(s->world, i) && !s->players[i].online &&
                    s->world->members[i].port) {
                    missing = true;
                    break;
                }
            }
            if (missing && !s->probing) {
                /* Probe only when another side may still be running. */
                for (int i = 0; i < s->world->member_count; i++) {
                    if (i != local_index(s) && eligible(s->world, i) &&
                        !s->players[i].online && s->world->members[i].port)
                        connect_member(s, i, PURPOSE_PEER, NULL);
                }
                s->probing = true;
                s->probe_until = now + 2.0;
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

    Candidate best, me;
    self_candidate(s, &me);
    best = me;
    bool best_valid = eligible(s->world, local_index(s));
    unsigned reachable = 1;

    for (unsigned i = 0; i < s->candidate_count; i++) {
        Candidate *c = &s->candidates[i];
        if (!c->reachable || now - c->seen > 2.0) continue;
        int m = og_world_member(s->world, c->key);
        if (!eligible(s->world, m)) continue;
        reachable++;
        if (!best_valid || better(c, &best)) {
            best = *c;
            best_valid = true;
        }
    }
    if (!best_valid) return;

    if (best.coordinator) {
        follow(s, &best);
        return;
    }

    if (same_key(best.key, s->identity.public_key)) {
        if (!s->vote_requested) {
            s->vote_mask = 0;
            send_vote_request(s);
        }
        unsigned needed = s->world->quorum ? authority_quorum(s) : reachable / 2 + 1;
        if (s->vote_count >= needed) {
            promote(s, s->proposed_epoch);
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
