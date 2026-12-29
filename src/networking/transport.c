#include "internal.h"

enum {
    P_HELLO = 1, P_CHALLENGE, P_RESPONSE, P_FINISH, P_DATA, P_ERROR
};
enum {
    F_RELIABLE = 1, F_ACK, F_UNRELIABLE, F_PING, F_PONG
};

#define DATA_HEADER 19
#define HELLO_SIZE 600
#define COOKIE_OFFSET 98
#define EXT_OFFSET (COOKIE_OFFSET + 16)

typedef struct {
    OgAddr addr;
    bool relayed;
    uint8_t peer[32];
} Route;

static void prefix(OgWriter *w, uint8_t type) {
    og_put(w, "OG", 2);
    og_put_u8(w, type);
}

void msg_init(OgWriter *w, uint8_t type) {
    og_writer_init(w, NET_MAX_MESSAGE);
    og_put_u8(w, type);
}

uint16_t net_negotiate(uint16_t amin, uint16_t amax, uint16_t bmin, uint16_t bmax) {
    if (!amin || !bmin || amin > amax || bmin > bmax) return 0;
    uint16_t hi = OG_MIN(amax, bmax);
    uint16_t lo = OG_MAX(amin, bmin);
    return hi >= lo ? hi : 0;
}

static uint64_t random_id(void) {
    uint64_t id = 0;
    if (!og_random(&id, sizeof(id))) return 0;
    return id;
}

Conn *conn_by_id(OgSession *s, uint64_t id) {
    if (!s || !id) return NULL;
    for (int i = 0; i < MAX_CONNS; i++)
        if (s->conns[i] && s->conns[i]->local_id == id && s->conns[i]->state != C_CLOSED)
            return s->conns[i];
    return NULL;
}

Conn *conn_by_key(OgSession *s, const uint8_t key[32]) {
    Conn *fallback = NULL;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state == C_CLOSED || c->state == C_FREE) continue;
        const uint8_t *k = c->state == C_ESTABLISHED || !c->initiator ? c->key : c->pinned;
        if (!same_key(k, key)) continue;
        if (c->state == C_ESTABLISHED && (c->admitted || c->purpose == PURPOSE_PEER)) {
            if (c->admitted) return c;
            fallback = c;
        } else if (!fallback) fallback = c;
    }
    return fallback;
}

Conn *server_connection(OgSession *s) {
    return conn_by_id(s, s->server_conn);
}

bool net_raw_send(OgSession *s, OgAddr to, const void *data, size_t len) {
    if (!s->socket || !len || len > NET_PACKET) return false;
    if (!bucket_take(&s->upload, (double)len)) return false;
    if (!og_udp_send(s->socket, to, data, len)) return false;
    s->stats.bytes_sent += len;
    s->stats.packets_sent++;
    return true;
}

static bool route_send(OgSession *s, const Route *r, const void *data, size_t len) {
    if (r->relayed) return relay_wrap_send(s, r->peer, data, len);
    return net_raw_send(s, r->addr, data, len);
}

static Route conn_route(const Conn *c) {
    Route r;
    memset(&r, 0, sizeof(r));
    r.addr = c->addr;
    r.relayed = c->relayed;
    memcpy(r.peer, c->relayed ? c->relay_peer : c->key, 32);
    return r;
}

static bool conn_send_raw(OgSession *s, Conn *c, const void *data, size_t len) {
    Route r = conn_route(c);
    return route_send(s, &r, data, len);
}

static void make_nonce(uint8_t nonce[24], uint8_t domain, uint64_t counter) {
    memset(nonce, 0, 24);
    nonce[0] = domain;
    for (int i = 0; i < 8; i++) nonce[16 + i] = (uint8_t)(counter >> (8 * i));
}

static bool derive_keys(Conn *c, const uint8_t remote_eph[32]) {
    uint8_t shared[32], keys[64];
    crypto_x25519(shared, c->eph_secret, remote_eph);
    if (og_is_zero(shared, 32)) {
        og_wipe(shared, sizeof(shared));
        return false;
    }
    crypto_blake2b_ctx h;
    crypto_blake2b_keyed_init(&h, sizeof(keys), shared, sizeof(shared));
    static const char label[] = "opengame transport v1";
    crypto_blake2b_update(&h, (const uint8_t *)label, sizeof(label) - 1);
    crypto_blake2b_update(&h, c->transcript, 32);
    crypto_blake2b_final(&h, keys);
    if (c->initiator) {
        memcpy(c->tx_key, keys, 32);
        memcpy(c->rx_key, keys + 32, 32);
    } else {
        memcpy(c->rx_key, keys, 32);
        memcpy(c->tx_key, keys + 32, 32);
    }
    og_wipe(shared, sizeof(shared));
    og_wipe(keys, sizeof(keys));
    og_wipe(c->eph_secret, sizeof(c->eph_secret));
    c->tx_counter = 1;
    return true;
}

static void transcript(uint8_t out[32], const uint8_t *hello, size_t hello_len,
                       const uint8_t *response, size_t response_len) {
    crypto_blake2b_ctx h;
    crypto_blake2b_init(&h, 32);
    static const char label[] = "opengame handshake v1";
    crypto_blake2b_update(&h, (const uint8_t *)label, sizeof(label) - 1);
    crypto_blake2b_update(&h, hello, hello_len);
    crypto_blake2b_update(&h, response, response_len);
    crypto_blake2b_final(&h, out);
}

static void signature_data(uint8_t out[33], const uint8_t tr[32], uint8_t role) {
    memcpy(out, tr, 32);
    out[32] = role;
}

static Conn *alloc_conn(OgSession *s) {
    for (int i = 0; i < MAX_CONNS; i++) {
        if (!s->conns[i]) {
            Conn *c = (Conn *)og_calloc(1, sizeof(Conn));
            if (!c) return NULL;
            c->local_id = random_id();
            if (!c->local_id || conn_by_id(s, c->local_id)) {
                og_free(c);
                return NULL;
            }
            c->created = c->last_recv = og_time();
            c->cwnd = 8;
            c->ssthresh = 64;
            c->srtt = 0.1;
            c->rttvar = 0.05;
            c->rto = 0.4;
            c->next_message = 1;
            c->next_unreliable = 1;
            bucket_init(&c->actions, 30, 60);
            s->conns[i] = c;
            return c;
        }
    }
    return NULL;
}

static void free_conn(Conn *c) {
    if (!c) return;
    for (size_t i = 0; i < c->send_count; i++) {
        Fragment *f = &c->sendq[(c->send_head + i) % c->send_cap];
        og_free(f->data);
    }
    og_free(c->sendq);
    for (int i = 0; i < NET_WINDOW; i++) og_free(c->recvq[i].data);
    og_free(c->message);
    for (int i = 0; i < 2; i++) {
        og_free(c->unreliable[i].data);
        og_free(c->unreliable[i].bits);
    }
    og_wipe(c, sizeof(*c));
    og_free(c);
}

bool net_open(OgSession *s, uint16_t port) {
    if (s->socket) {
        if (port == 0 || og_udp_port(s->socket) == port) return true;
        return false;
    }
    if (!s->multiplayer_allowed) {
        session_status(s, "Multiplayer is unavailable: %s",
                       og_compat_message(s->compat_result ? s->compat_result : OG_COMPAT_UNSIGNED));
        return false;
    }
    s->socket = og_udp_open(port, s->config.loopback_only, false);
    if (!s->socket) return false;
    if (s->config.use_relay) net_relay_register(s, true);
    return true;
}

void net_drop(OgSession *s, Conn *c, bool notify) {
    if (!c || c->state == C_CLOSED) return;
    bool established = c->state == C_ESTABLISHED;
    c->state = C_CLOSED;
    if (notify || established) session_disconnected(s, c);
}

void net_reap(OgSession *s) {
    for (int i = 0; i < MAX_CONNS; i++) {
        if (s->conns[i] && s->conns[i]->state == C_CLOSED) {
            free_conn(s->conns[i]);
            s->conns[i] = NULL;
        }
    }
}

void net_close(OgSession *s) {
    for (int i = 0; i < MAX_CONNS; i++) {
        free_conn(s->conns[i]);
        s->conns[i] = NULL;
    }
    if (s->socket) og_udp_close(s->socket);
    s->socket = NULL;
    s->server_conn = 0;
}

#define EVERYBODY 0xffffffffu

/* A player may have one address at home and another one on the internet. Each packet
 * that starts a connection goes to the next address until one of them answers. */
static void add_address(Conn *c, OgAddr a) {
    for (int i = 0; i < c->addr_count; i++) if (og_addr_equal(c->addrs[i], a)) return;
    if (a.ip && a.port && c->addr_count < OG_ARRAY_LEN(c->addrs)) c->addrs[c->addr_count++] = a;
}

static void add_addresses(const OgSession *s, Conn *c, OgAddr first) {
    int me = local_index(s);
    uint32_t host = session_host_ip(s);
    /* Whoever has the same address on the internet is in this home, but few routers
     * lead back into it. A player whom another one sent here does not know yet. */
    bool at_home = me < 0 ? s->reached.port != 0 :
                   first.ip == s->world->members[me].ip || first.ip == s->outside_ip;
    if (c->has_pin && same_key(c->pinned, s->reached_key)) add_address(c, s->reached);
    else if (host && !og_ip_public(first.ip)) add_address(c, (OgAddr){host, first.port});
    add_address(c, first);
    /* Only the right player can answer a call to everybody at home. */
    if (at_home && c->has_pin && og_ip_public(first.ip)) add_address(c, (OgAddr){EVERYBODY, first.port});
    if (c->has_pin && s->initial_pinned && same_key(c->pinned, s->initial_key)) {
        add_address(c, s->initial_addr);
        add_address(c, s->initial_outside);
    }
    if (c->addr_count) c->addr = c->addrs[0];
}

/* At the first address, somebody else may answer. The next one must not wait for that. */
static bool expected_key(Conn *c, const uint8_t key[32]) {
    if (!c->has_pin || same_key(c->pinned, key)) return true;
    c->addr_hold = 0;
    return false;
}

static bool address_known(const Conn *c, const Route *route) {
    if (route->relayed != c->relayed) return false;
    if (route->relayed) return same_key(route->peer, c->relay_peer);
    if (og_addr_equal(route->addr, c->addr)) return true;
    for (int i = 0; i < c->addr_count; i++) {
        OgAddr a = c->addrs[i];
        if (a.ip == EVERYBODY && !og_ip_public(route->addr.ip)) a.ip = route->addr.ip;
        if (og_addr_equal(route->addr, a)) return true;
    }
    return false;
}

Conn *net_connect(OgSession *s, OgAddr addr, const uint8_t *pin, uint8_t purpose, bool relayed) {
    if (!s->socket && !net_open(s, s->config.port)) return NULL;
    if (relayed && !pin) return NULL;
    Conn *c = alloc_conn(s);
    if (!c) return NULL;
    c->state = C_HELLO;
    c->initiator = true;
    c->addr = addr;
    c->purpose = purpose;
    c->relayed = relayed;
    if (pin) {
        memcpy(c->pinned, pin, 32);
        memcpy(c->key, pin, 32);
        c->has_pin = true;
        if (relayed) memcpy(c->relay_peer, pin, 32);
    }
    if (!relayed) add_addresses(s, c, addr);
    if (!og_random(c->eph_secret, 32)) {
        c->state = C_CLOSED;
        return NULL;
    }
    crypto_x25519_public_key(c->eph_public, c->eph_secret);

    OgWriter w;
    og_writer_init(&w, HELLO_SIZE);
    prefix(&w, P_HELLO);
    og_put_u64(&w, c->local_id);
    og_put_u16(&w, compat_protocol_min(s));
    og_put_u16(&w, s->release.protocol_max);
    og_put_u16(&w, (uint16_t)OG_MIN(s->release.content_max, 0xffffu));
    og_put(&w, s->identity.public_key, 32);
    og_put(&w, c->eph_public, 32);
    og_put(&w, s->world_id, 16);
    og_put_u8(&w, purpose);
    uint8_t zero[16] = {0};
    og_put(&w, zero, 16);
    if (s->release.protocol_max >= OG_PROTOCOL_NETWORK) {
        og_put(&w, "OGN1", 4);
        og_put(&w, s->network.id, 32);
        compat_put_info(&w, &s->release);
    }
    while (w.ok && w.len < HELLO_SIZE) og_put_u8(&w, 0);
    if (!w.ok) {
        og_writer_free(&w);
        c->state = C_CLOSED;
        return NULL;
    }
    memcpy(c->hello, w.data, w.len);
    c->hello_len = w.len;
    memcpy(c->handshake, w.data, w.len);
    c->handshake_len = w.len;
    og_writer_free(&w);
    c->last_handshake = og_time();
    conn_send_raw(s, c, c->handshake, c->handshake_len);
    return c;
}

static void cookie_for(OgSession *s, const Route *r, const uint8_t *hello, uint64_t bucket, uint8_t out[16]) {
    crypto_blake2b_ctx h;
    crypto_blake2b_keyed_init(&h, 16, s->cookie_secret, 32);
    uint8_t b[32] = {0};
    for (int i = 0; i < 4; i++) b[i] = (uint8_t)(r->addr.ip >> (8 * i));
    b[4] = (uint8_t)r->addr.port; b[5] = (uint8_t)(r->addr.port >> 8);
    b[6] = r->relayed ? 1 : 0;
    for (int i = 0; i < 8; i++) b[8 + i] = (uint8_t)(bucket >> (8 * i));
    crypto_blake2b_update(&h, b, sizeof(b));
    if (r->relayed) crypto_blake2b_update(&h, r->peer, 32);
    crypto_blake2b_update(&h, hello, COOKIE_OFFSET);
    crypto_blake2b_update(&h, hello + EXT_OFFSET, HELLO_SIZE - EXT_OFFSET);
    crypto_blake2b_final(&h, out);
}

static void send_error(OgSession *s, const Route *r, uint64_t client_id,
                       const uint8_t client_eph[32], uint8_t code) {
    OgWriter w;
    og_writer_init(&w, 256);
    prefix(&w, P_ERROR);
    og_put_u64(&w, client_id);
    og_put_u8(&w, code);
    og_put(&w, s->identity.public_key, 32);
    og_put_u16(&w, compat_protocol_min(s));
    og_put_u16(&w, s->release.protocol_max);
    og_put_u16(&w, (uint16_t)OG_MIN(s->content, 0xffffu));
    uint8_t h[32], sig[64];
    hash_parts(h, w.data, w.len, client_eph, 32);
    og_sign(&s->identity, "handshake-error", h, 32, sig);
    og_put(&w, sig, 64);
    if (w.ok) route_send(s, r, w.data, w.len);
    og_writer_free(&w);
}

static void receive_hello(OgSession *s, const Route *route, const uint8_t *data, size_t len) {
    if (len != HELLO_SIZE) { s->stats.packets_rejected++; return; }
    OgReader r = og_reader(data, len);
    r.pos = 3;
    uint64_t cid = og_get_u64(&r);
    uint16_t min = og_get_u16(&r), max = og_get_u16(&r);
    uint16_t content = og_get_u16(&r);
    uint8_t key[32], eph[32], world[16], cookie[16];
    og_get(&r, key, 32); og_get(&r, eph, 32); og_get(&r, world, 16);
    uint8_t purpose = og_get_u8(&r);
    og_get(&r, cookie, 16);
    if (!r.ok || !cid || purpose < PURPOSE_JOIN || purpose > PURPOSE_UPDATE ||
        og_is_zero(key, 32) || same_key(key, s->identity.public_key)) {
        s->stats.packets_rejected++;
        return;
    }

    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && !c->initiator && c->state != C_CLOSED && c->remote_id == cid &&
            c->hello_len == len && !memcmp(c->hello, data, len)) {
            if (c->state == C_WAIT_FINISH)
                conn_send_raw(s, c, c->handshake, c->handshake_len);
            return;
        }
    }

    uint64_t bucket = (uint64_t)(og_time() / 10.0);
    uint8_t expected[16], previous[16];
    cookie_for(s, route, data, bucket, expected);
    cookie_for(s, route, data, bucket ? bucket - 1 : 0, previous);
    if (!og_equal(cookie, expected, 16) && !og_equal(cookie, previous, 16)) {
        OgWriter w;
        og_writer_init(&w, 64);
        prefix(&w, P_CHALLENGE);
        og_put_u64(&w, cid);
        og_put(&w, expected, 16);
        if (w.ok) route_send(s, route, w.data, w.len);
        og_writer_free(&w);
        return;
    }

    if (!bucket_take(&s->handshake_rate, 1)) {
        s->stats.packets_rejected++;
        return;
    }

    OgReleaseInfo remote;
    memset(&remote, 0, sizeof(remote));
    bool extended = !memcmp(data + EXT_OFFSET, "OGN1", 4);
    if (extended) {
        uint8_t network[32];
        r.pos = EXT_OFFSET + 4;
        og_get(&r, network, 32);
        compat_get_info(&r, &remote);
        if (!r.ok || remote.protocol_max != max || remote.protocol_min > min ||
            !og_is_zero(data + r.pos, len - r.pos)) {
            s->stats.packets_rejected++;
            return;
        }
        if (!og_equal(network, s->network.id, 32)) {
            send_error(s, route, cid, eph, 4);
            return;
        }
        OgCompatResult cr = compat_check_peer(s, &remote, purpose);
        if (cr != OG_COMPAT_OK) {
            send_error(s, route, cid, eph, cr == OG_COMPAT_SECURITY || cr == OG_COMPAT_REVOKED ? 5 : 1);
            return;
        }
    } else {
        if (!og_is_zero(data + EXT_OFFSET, len - EXT_OFFSET)) {
            s->stats.packets_rejected++;
            return;
        }
        /* Legacy peers exist only on the unsigned development network. */
        if (s->network.signed_releases || strcmp(s->network.name, "opengame") ||
            max != OG_PROTOCOL_LEGACY || s->release.min_security_level > 1 ||
            (purpose != PURPOSE_UPDATE && content != s->content)) {
            send_error(s, route, cid, eph, 1);
            return;
        }
        og_copy(remote.version, sizeof(remote.version), "0.1.0");
        remote.protocol_min = remote.protocol_max = OG_PROTOCOL_LEGACY;
        remote.content_min = remote.content_max = content;
        remote.security_level = remote.min_security_level = 1;
    }
    uint16_t version = net_negotiate(min, max, compat_protocol_min(s), s->release.protocol_max);
    if (!version) {
        send_error(s, route, cid, eph, 1);
        return;
    }
    uint32_t chosen = purpose == PURPOSE_UPDATE ? og_compat_content(&s->release, &remote) : s->content;
    if (purpose != PURPOSE_UPDATE && (chosen < remote.content_min || chosen > remote.content_max)) {
        send_error(s, route, cid, eph, 1);
        return;
    }
    if (s->known_world && !og_is_zero(world, 16) && memcmp(world, s->world_id, 16)) {
        send_error(s, route, cid, eph, 2);
        return;
    }

    int member = s->ready ? og_world_member(s->world, key) : -1;
    if (member >= 0 && s->world->members[member].banned) {
        send_error(s, route, cid, eph, 3);
        return;
    }
    if (purpose == PURPOSE_PEER && (member < 0 || s->world->members[member].role == OG_ROLE_NONE)) {
        send_error(s, route, cid, eph, 3);
        return;
    }
    if (purpose == PURPOSE_JOIN && !s->hosting && !s->coordinator) {
        /* A client that is not hosting does not accept new world members. It only
         * tells those with an invitation who hosts now. */
        if (member < 0 && !game_expects_guests(s)) {
            send_error(s, route, cid, eph, 3);
            return;
        }
    }
    if (purpose == PURPOSE_UPDATE && !s->contribution.peer_updates) {
        send_error(s, route, cid, eph, 3);
        return;
    }

    unsigned half = 0;
    for (int i = 0; i < MAX_CONNS; i++)
        if (s->conns[i] && s->conns[i]->state == C_WAIT_FINISH) half++;
    if (half >= 16) { s->stats.packets_rejected++; return; }

    Conn *c = alloc_conn(s);
    if (!c) return;
    c->state = C_WAIT_FINISH;
    c->remote_id = cid;
    c->addr = route->addr;
    c->relayed = route->relayed;
    memcpy(c->relay_peer, route->peer, 32);
    memcpy(c->key, key, 32);
    c->purpose = purpose;
    c->version = version;
    c->release = remote;
    c->content = chosen;
    memcpy(c->hello, data, len);
    c->hello_len = len;

    if (!og_random(c->eph_secret, 32)) { c->state = C_CLOSED; return; }
    crypto_x25519_public_key(c->eph_public, c->eph_secret);

    OgWriter w;
    og_writer_init(&w, 512);
    prefix(&w, P_RESPONSE);
    og_put_u64(&w, cid);
    og_put_u64(&w, c->local_id);
    og_put_u16(&w, version);
    og_put_u16(&w, (uint16_t)OG_MIN(chosen, 0xffffu));
    og_put(&w, s->identity.public_key, 32);
    og_put(&w, c->eph_public, 32);
    transcript(c->transcript, data, len, w.data, w.len);
    uint8_t sd[33], sig[64];
    signature_data(sd, c->transcript, 1);
    og_sign(&s->identity, "handshake", sd, sizeof(sd), sig);
    og_put(&w, sig, 64);

    if (!w.ok || !derive_keys(c, eph)) {
        og_writer_free(&w);
        c->state = C_CLOSED;
        return;
    }
    memcpy(c->handshake, w.data, w.len);
    c->handshake_len = w.len;
    og_writer_free(&w);
    conn_send_raw(s, c, c->handshake, c->handshake_len);
}

static void receive_challenge(OgSession *s, const Route *route, OgReader *r) {
    uint64_t id = og_get_u64(r);
    uint8_t cookie[16];
    og_get(r, cookie, 16);
    Conn *c = conn_by_id(s, id);
    if (!og_reader_done(r) || !c || !c->initiator || c->state != C_HELLO) return;
    if (!address_known(c, route)) return;
    if (!route->relayed && !og_addr_equal(route->addr, c->addr)) {
        if (og_time() < c->addr_hold) return; /* another address answered first */
        c->addr = route->addr;
    }
    c->addr_hold = og_time() + 1.5;
    /* Accept only the first challenge; later challenges may refresh an expired cookie. */
    memcpy(c->hello + COOKIE_OFFSET, cookie, 16);
    memcpy(c->handshake, c->hello, c->hello_len);
    c->handshake_len = c->hello_len;
    c->last_handshake = og_time();
    conn_send_raw(s, c, c->handshake, c->handshake_len);
}

static void receive_response(OgSession *s, const Route *route, const uint8_t *data, size_t len) {
    OgReader r = og_reader(data, len);
    r.pos = 3;
    uint64_t cid = og_get_u64(&r), sid = og_get_u64(&r);
    uint16_t version = og_get_u16(&r), content = og_get_u16(&r);
    uint8_t key[32], eph[32], sig[64];
    og_get(&r, key, 32); og_get(&r, eph, 32); og_get(&r, sig, 64);
    Conn *c = conn_by_id(s, cid);
    if (!og_reader_done(&r) || !c || !c->initiator || c->state != C_HELLO || !sid) {
        s->stats.packets_rejected++;
        return;
    }
    if (!address_known(c, route)) {
        s->stats.packets_rejected++;
        return;
    }
    uint8_t tr[32], sd[33];
    transcript(tr, c->hello, c->hello_len, data, len - 64);
    signature_data(sd, tr, 1);
    if (!expected_key(c, key) ||
        version < compat_protocol_min(s) || version > s->release.protocol_max ||
        (c->purpose != PURPOSE_UPDATE &&
         (content < s->release.content_min || content > s->release.content_max ||
          (s->ready && content != s->content))) ||
        !og_verify(key, "handshake", sd, sizeof(sd), sig)) {
        s->stats.packets_rejected++;
        return;
    }
    memcpy(c->transcript, tr, 32);
    if (!derive_keys(c, eph)) {
        s->stats.packets_rejected++;
        net_drop(s, c, true);
        return;
    }
    memcpy(c->key, key, 32);
    c->remote_id = sid;
    c->version = version;
    c->content = content;
    if (!route->relayed) c->addr = route->addr;

    signature_data(sd, tr, 2);
    og_sign(&s->identity, "handshake", sd, sizeof(sd), sig);

    OgWriter w;
    og_writer_init(&w, 256);
    prefix(&w, P_FINISH);
    og_put_u64(&w, sid);
    og_put_u64(&w, cid);
    uint8_t nonce[24], mac[16], cipher[64];
    make_nonce(nonce, 0, 0);
    crypto_aead_lock(cipher, mac, c->tx_key, nonce, w.data, w.len, sig, 64);
    og_put(&w, mac, 16);
    og_put(&w, cipher, 64);
    if (w.ok) {
        memcpy(c->handshake, w.data, w.len);
        c->handshake_len = w.len;
        c->state = C_ESTABLISHED;
        c->established = c->last_recv = og_time();
        c->last_handshake = og_time();
        conn_send_raw(s, c, c->handshake, c->handshake_len);
        compat_connected(s, c);
    }
    og_writer_free(&w);
}

static void receive_finish(OgSession *s, const Route *route, const uint8_t *data, size_t len) {
    OgReader r = og_reader(data, len);
    r.pos = 3;
    uint64_t sid = og_get_u64(&r), cid = og_get_u64(&r);
    size_t header = r.pos;
    uint8_t mac[16], cipher[64], sig[64], nonce[24];
    og_get(&r, mac, 16); og_get(&r, cipher, 64);
    Conn *c = conn_by_id(s, sid);
    if (!og_reader_done(&r) || !c || c->initiator || c->remote_id != cid) {
        s->stats.packets_rejected++;
        return;
    }
    if (c->state == C_ESTABLISHED) return;
    if (c->state != C_WAIT_FINISH) return;
    make_nonce(nonce, 0, 0);
    if (crypto_aead_unlock(sig, mac, c->rx_key, nonce, data, header, cipher, 64) != 0) {
        s->stats.packets_rejected++;
        return;
    }
    uint8_t sd[33];
    signature_data(sd, c->transcript, 2);
    if (!og_verify(c->key, "handshake", sd, sizeof(sd), sig)) {
        s->stats.packets_rejected++;
        net_drop(s, c, false);
        return;
    }
    c->addr = route->addr;
    c->relayed = route->relayed;
    if (route->relayed) memcpy(c->relay_peer, route->peer, 32);
    c->state = C_ESTABLISHED;
    c->established = c->last_recv = og_time();
    c->handshake_len = 0;
    compat_connected(s, c);
}

static void receive_error(OgSession *s, const Route *route, const uint8_t *data, size_t len) {
    if (len < 3 + 8 + 1 + 32 + 6 + 64) return;
    OgReader r = og_reader(data, len);
    r.pos = 3;
    uint64_t id = og_get_u64(&r);
    uint8_t code = og_get_u8(&r);
    uint8_t key[32], sig[64], h[32];
    og_get(&r, key, 32);
    uint16_t emin = og_get_u16(&r), emax = og_get_u16(&r), econtent = og_get_u16(&r);
    size_t signed_len = r.pos;
    og_get(&r, sig, 64);
    Conn *c = conn_by_id(s, id);
    if (!og_reader_done(&r) || !c || !c->initiator || c->state != C_HELLO) return;
    if (!address_known(c, route)) return;
    hash_parts(h, data, signed_len, c->eph_public, 32);
    if (!expected_key(c, key) || !og_verify(key, "handshake-error", h, 32, sig)) {
        s->stats.packets_rejected++;
        return;
    }
    if (id == s->server_conn && !session_was_host(s)) {
        if (code == 1 || code == 4 || code == 5) {
            s->incompatible = true;
            s->compat_result = code == 4 ? OG_COMPAT_NETWORK : code == 5 ? OG_COMPAT_SECURITY :
                               net_negotiate(emin, emax, s->release.protocol_min, s->release.protocol_max) ?
                               OG_COMPAT_CONTENT : OG_COMPAT_PROTOCOL;
            memset(&s->remote_release, 0, sizeof(s->remote_release));
            og_copy(s->remote_release.version, sizeof(s->remote_release.version), "0.0.0");
            s->remote_release.protocol_min = emin;
            s->remote_release.protocol_max = emax;
            s->remote_release.content_min = s->remote_release.content_max = econtent;
            s->remote_release.security_level = UINT32_MAX;
            s->remote_release.min_security_level = 1;
            s->remote_release.release_hash[0] = 1;
            s->have_remote_release = code != 4 && emin && emin <= emax && econtent;
            if (code == 1) session_status(s, "Incompatible game protocol or content version");
            else session_status(s, "%s", og_compat_message(s->compat_result));
        } else if (code == 2) {
            s->rejected = true;
            session_status(s, "The host is running a different world");
        } else {
            s->rejected = true;
            session_status(s, "Connection rejected by host");
        }
    }
    net_drop(s, c, true);
}

static bool replay_check(const Conn *c, uint64_t counter) {
    if (!counter) return false;
    if (!c->rx_any || counter > c->rx_highest) return true;
    uint64_t d = c->rx_highest - counter;
    if (d >= 256) return false;
    return (c->replay[d / 64] & (1ull << (d % 64))) == 0;
}

static void replay_mark(Conn *c, uint64_t counter) {
    if (!c->rx_any) {
        c->rx_any = true;
        c->rx_highest = counter;
        memset(c->replay, 0, sizeof(c->replay));
        c->replay[0] = 1;
        return;
    }
    if (counter > c->rx_highest) {
        uint64_t d = counter - c->rx_highest;
        uint64_t next[4] = {0};
        if (d < 256) {
            for (unsigned i = 0; i < 256; i++) {
                if (c->replay[i / 64] & (1ull << (i % 64))) {
                    unsigned j = i + (unsigned)d;
                    if (j < 256) next[j / 64] |= 1ull << (j % 64);
                }
            }
        }
        next[0] |= 1;
        memcpy(c->replay, next, sizeof(next));
        c->rx_highest = counter;
    } else {
        uint64_t d = c->rx_highest - counter;
        c->replay[d / 64] |= 1ull << (d % 64);
    }
}

static bool encrypted_send(OgSession *s, Conn *c, const uint8_t *plain, size_t len) {
    if (!c || c->state != C_ESTABLISHED || (!plain && len) || len > NET_INNER - DATA_HEADER - 16) return false;
    if (c->download_kbps) {
        double rate = kbps_bytes(c->download_kbps);
        if (c->peer_download.rate != rate)
            bucket_init(&c->peer_download, rate, OG_MAX(rate / 4, 4800));
        if (!bucket_take(&c->peer_download, (double)(len + DATA_HEADER + 16))) return false;
    }
    if (c->tx_counter == UINT64_MAX) {
        net_drop(s, c, true);
        return false;
    }
    uint8_t packet[NET_INNER], nonce[24];
    packet[0] = 'O'; packet[1] = 'G'; packet[2] = P_DATA;
    uint64_t counter = c->tx_counter;
    for (int i = 0; i < 8; i++) {
        packet[3 + i] = (uint8_t)(c->remote_id >> (8 * i));
        packet[11 + i] = (uint8_t)(counter >> (8 * i));
    }
    make_nonce(nonce, 1, counter);
    crypto_aead_lock(packet + DATA_HEADER + 16, packet + DATA_HEADER,
                     c->tx_key, nonce, packet, DATA_HEADER, plain, len);
    /* Consume a counter even if sending fails locally, so a nonce is never reused. */
    c->tx_counter++;
    return conn_send_raw(s, c, packet, DATA_HEADER + 16 + len);
}

static bool bandwidth_available(OgSession *s, size_t len) {
    Bucket *b = &s->upload;
    double now = og_time();
    if (now > b->last) {
        b->tokens = OG_MIN(b->burst, b->tokens + (now - b->last) * b->rate);
        b->last = now;
    }
    return b->tokens >= (double)len;
}

static Fragment *send_at(Conn *c, size_t i) {
    return &c->sendq[(c->send_head + i) % c->send_cap];
}

static bool queue_fragment(Conn *c, const uint8_t *data, size_t len) {
    if (c->send_count == c->send_cap) {
        if (c->send_cap > SIZE_MAX / 2) return false;
        size_t cap = c->send_cap ? c->send_cap * 2 : 32;
        Fragment *q = (Fragment *)og_calloc(cap, sizeof(Fragment));
        if (!q) return false;
        for (size_t i = 0; i < c->send_count; i++) q[i] = *send_at(c, i);
        og_free(c->sendq);
        c->sendq = q;
        c->send_head = 0;
        c->send_cap = cap;
    }
    uint8_t *copy = (uint8_t *)og_alloc(len);
    if (!copy) return false;
    memcpy(copy, data, len);
    Fragment *f = &c->sendq[(c->send_head + c->send_count) % c->send_cap];
    memset(f, 0, sizeof(*f));
    f->data = copy;
    f->len = (uint16_t)len;
    f->seq = c->send_seq++;
    c->send_count++;
    c->send_bytes += len;
    return true;
}

static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

bool net_send(OgSession *s, Conn *c, const OgWriter *w, bool reliable) {
    if (!s || !c || c->state != C_ESTABLISHED || !w || !w->ok || !w->len ||
        w->len > NET_MAX_MESSAGE) return false;
    if (!c->release_verified && w->data[0] != M_RELEASE && w->data[0] != M_RELEASE_REJECT)
        return false;
    size_t count = (w->len + NET_FRAGMENT - 1) / NET_FRAGMENT;
    uint8_t frame[NET_INNER];

    if (reliable) {
        size_t overhead = count <= NET_QUEUE_BYTES / 17 ? count * 17 : NET_QUEUE_BYTES + 1;
        if (overhead > NET_QUEUE_BYTES || w->len > NET_QUEUE_BYTES - overhead ||
            c->send_bytes > NET_QUEUE_BYTES - overhead - w->len) {
            session_status(s, "Peer send queue exceeded its limit");
            net_drop(s, c, true);
            return false;
        }
        uint32_t id = c->next_message++;
        for (size_t i = 0; i < count; i++) {
            size_t off = i * NET_FRAGMENT;
            size_t n = OG_MIN((size_t)NET_FRAGMENT, w->len - off);
            frame[0] = F_RELIABLE;
            wr32(frame + 1, c->send_seq);
            wr32(frame + 5, id);
            wr32(frame + 9, (uint32_t)w->len);
            wr32(frame + 13, (uint32_t)off);
            memcpy(frame + 17, w->data + off, n);
            if (!queue_fragment(c, frame, n + 17)) {
                net_drop(s, c, true);
                return false;
            }
        }
        return true;
    }

    if (w->len > 8192) return false;
    uint32_t id = c->next_unreliable++;
    for (size_t i = 0; i < count; i++) {
        size_t off = i * NET_FRAGMENT;
        size_t n = OG_MIN((size_t)NET_FRAGMENT, w->len - off);
        frame[0] = F_UNRELIABLE;
        wr32(frame + 1, id);
        wr32(frame + 5, (uint32_t)w->len);
        frame[9] = (uint8_t)i;
        frame[10] = (uint8_t)(i >> 8);
        frame[11] = (uint8_t)count;
        frame[12] = (uint8_t)(count >> 8);
        memcpy(frame + 13, w->data + off, n);
        if (!encrypted_send(s, c, frame, n + 13)) return false;
    }
    return true;
}

static void update_rtt(Conn *c, double sample) {
    if (sample < 0) sample = 0;
    double delta = fabs(c->srtt - sample);
    c->rttvar = 0.75 * c->rttvar + 0.25 * delta;
    c->srtt = 0.875 * c->srtt + 0.125 * sample;
    c->rto = OG_CLAMP(c->srtt + 4.0 * c->rttvar, 0.08, 2.0);
}

static void congestion_loss(OgSession *s, Conn *c, double now) {
    s->stats.packets_lost++;
    if (now - c->last_cut >= OG_MAX(c->srtt, 0.05)) {
        c->ssthresh = OG_MAX(2.0, c->cwnd / 2.0);
        c->cwnd = c->ssthresh;
        c->last_cut = now;
    }
}

static void receive_ack(OgSession *s, Conn *c, OgReader *r) {
    uint32_t cumulative = og_get_u32(r);
    uint64_t bits[2];
    bits[0] = og_get_u64(r);
    bits[1] = og_get_u64(r);
    if (!og_reader_done(r)) { net_drop(s, c, true); return; }

    /* Cumulative acknowledgement cannot acknowledge unsent fragments. */
    uint32_t first = c->send_count ? send_at(c, 0)->seq : c->send_seq;
    if ((uint32_t)(cumulative - first) > c->send_count) {
        s->stats.packets_rejected++;
        return;
    }
    double now = og_time();
    for (size_t i = 0; i < c->send_count; i++) {
        Fragment *f = send_at(c, i);
        uint32_t before = (uint32_t)(f->seq - first);
        uint32_t upto = (uint32_t)(cumulative - first);
        bool ack = before < upto;
        uint32_t d = (uint32_t)(f->seq - cumulative);
        if (!ack && d < 128) ack = (bits[d / 64] & (1ull << (d % 64))) != 0;
        if (ack && !f->acked) {
            if (!f->tries) {
                s->stats.packets_rejected++;
                continue;
            }
            f->acked = true;
            if (f->tries == 1) update_rtt(c, now - f->sent);
            if (c->cwnd < c->ssthresh) c->cwnd += 1.0;
            else c->cwnd += 1.0 / c->cwnd;
            if (c->cwnd > NET_WINDOW) c->cwnd = NET_WINDOW;
        }
    }
    while (c->send_count) {
        Fragment *f = send_at(c, 0);
        if (!f->acked) break;
        c->send_bytes -= f->len;
        og_free(f->data);
        memset(f, 0, sizeof(*f));
        c->send_head = (c->send_head + 1) % c->send_cap;
        c->send_count--;
    }
}

static void deliver_reliable(OgSession *s, Conn *c) {
    while (c->state == C_ESTABLISHED) {
        Fragment *f = &c->recvq[c->recv_seq % NET_WINDOW];
        if (!f->data) break;
        OgReader r = og_reader(f->data, f->len);
        r.pos = 5;
        uint32_t id = og_get_u32(&r);
        uint32_t total = og_get_u32(&r);
        uint32_t offset = og_get_u32(&r);
        size_t n = f->len - 17;
        bool ok = total > 0 && total <= NET_MAX_MESSAGE && offset <= total && n <= total - offset;

        if (ok && offset == 0) {
            if (c->message) ok = false;
            else {
                c->message = (uint8_t *)og_alloc(total);
                c->message_len = 0;
                c->message_total = total;
                c->message_id = id;
                if (!c->message) ok = false;
            }
        }
        if (ok && (!c->message || c->message_id != id || c->message_total != total ||
                   c->message_len != offset)) ok = false;

        uint8_t *data = f->data;
        f->data = NULL;
        c->recv_seq++;
        if (!ok) {
            og_free(data);
            s->stats.packets_rejected++;
            net_drop(s, c, true);
            return;
        }
        memcpy(c->message + offset, data + 17, n);
        c->message_len += n;
        og_free(data);

        if (c->message_len == c->message_total) {
            uint8_t *message = c->message;
            size_t len = c->message_len;
            c->message = NULL;
            c->message_len = c->message_total = 0;
            session_receive(s, c, message, len, true);
            og_free(message);
        }
    }
}

static void receive_reliable(OgSession *s, Conn *c, const uint8_t *data, size_t len) {
    if (len <= 17) { net_drop(s, c, true); return; }
    OgReader r = og_reader(data, len);
    r.pos = 1;
    uint32_t seq = og_get_u32(&r);
    uint32_t d = seq - c->recv_seq;
    c->ack_pending = true;
    if (d >= NET_WINDOW) {
        if (d > UINT32_MAX / 2) s->stats.duplicates++;
        else s->stats.packets_rejected++;
        return;
    }
    Fragment *f = &c->recvq[seq % NET_WINDOW];
    if (f->data) {
        s->stats.duplicates++;
        return;
    }
    f->data = (uint8_t *)og_alloc(len);
    if (!f->data) { net_drop(s, c, true); return; }
    memcpy(f->data, data, len);
    f->len = (uint16_t)len;
    deliver_reliable(s, c);
}

static bool unreliable_seen(Conn *c, uint32_t id) {
    for (int i = 0; i < 32; i++)
        if (c->unreliable_seen[i] == id) return true;
    return false;
}

static void remember_unreliable(Conn *c, uint32_t id) {
    c->unreliable_seen[c->unreliable_pos++ % 32] = id;
}

static void receive_unreliable(OgSession *s, Conn *c, const uint8_t *data, size_t len) {
    if (len <= 13) { s->stats.packets_rejected++; return; }
    OgReader r = og_reader(data, len);
    r.pos = 1;
    uint32_t id = og_get_u32(&r), total = og_get_u32(&r);
    uint16_t index = og_get_u16(&r), count = og_get_u16(&r);
    if (!id || !total || total > 8192 || count != (total + NET_FRAGMENT - 1) / NET_FRAGMENT ||
        index >= count) {
        s->stats.packets_rejected++;
        return;
    }
    size_t off = (size_t)index * NET_FRAGMENT;
    size_t expected = OG_MIN((size_t)NET_FRAGMENT, (size_t)total - off);
    if (len - 13 != expected) { s->stats.packets_rejected++; return; }
    if (unreliable_seen(c, id)) { s->stats.duplicates++; return; }
    if (count == 1) {
        remember_unreliable(c, id);
        session_receive(s, c, data + 13, len - 13, false);
        return;
    }

    double now = og_time();
    Assembly *a = NULL;
    for (int i = 0; i < 2; i++) {
        Assembly *x = &c->unreliable[i];
        if (x->used && now - x->started > 1.0) {
            og_free(x->data); og_free(x->bits);
            memset(x, 0, sizeof(*x));
        }
        if (x->used && x->id == id) a = x;
    }
    if (!a) {
        for (int i = 0; i < 2; i++) if (!c->unreliable[i].used) { a = &c->unreliable[i]; break; }
        if (!a) {
            a = &c->unreliable[0];
            og_free(a->data); og_free(a->bits);
            memset(a, 0, sizeof(*a));
        }
        a->data = (uint8_t *)og_alloc(total);
        a->bits = (uint8_t *)og_calloc(count, 1);
        if (!a->data || !a->bits) {
            og_free(a->data); og_free(a->bits);
            memset(a, 0, sizeof(*a));
            return;
        }
        a->used = true; a->id = id; a->total = total; a->count = count; a->started = now;
    }
    if (a->total != total || a->count != count) {
        s->stats.packets_rejected++;
        return;
    }
    if (a->bits[index]) { s->stats.duplicates++; return; }
    memcpy(a->data + off, data + 13, expected);
    a->bits[index] = 1;
    a->received++;
    if (a->received == a->count) {
        uint8_t *message = a->data;
        og_free(a->bits);
        memset(a, 0, sizeof(*a));
        remember_unreliable(c, id);
        session_receive(s, c, message, total, false);
        og_free(message);
    }
}

static void receive_data(OgSession *s, const Route *route, const uint8_t *data, size_t len) {
    if (len < DATA_HEADER + 16 + 1 || len > NET_INNER) {
        s->stats.packets_rejected++;
        return;
    }
    OgReader r = og_reader(data, len);
    r.pos = 3;
    uint64_t id = og_get_u64(&r), counter = og_get_u64(&r);
    Conn *c = conn_by_id(s, id);
    if (!c || c->state != C_ESTABLISHED) {
        s->stats.packets_rejected++;
        return;
    }
    if (!replay_check(c, counter)) {
        s->stats.duplicates++;
        s->stats.packets_rejected++;
        return;
    }
    uint8_t plain[NET_INNER], nonce[24];
    make_nonce(nonce, 1, counter);
    size_t n = len - DATA_HEADER - 16;
    if (crypto_aead_unlock(plain, data + DATA_HEADER, c->rx_key, nonce,
                           data, DATA_HEADER, data + DATA_HEADER + 16, n) != 0) {
        s->stats.packets_rejected++;
        return;
    }
    replay_mark(c, counter);
    c->last_recv = og_time();

    /* Authenticated traffic may update the path after a NAT rebinding. */
    c->addr = route->addr;
    c->relayed = route->relayed;
    if (route->relayed) memcpy(c->relay_peer, route->peer, 32);

    OgReader p = og_reader(plain, n);
    uint8_t type = og_get_u8(&p);
    switch (type) {
    case F_RELIABLE:
        receive_reliable(s, c, plain, n);
        break;
    case F_ACK:
        receive_ack(s, c, &p);
        break;
    case F_UNRELIABLE:
        receive_unreliable(s, c, plain, n);
        break;
    case F_PING: {
        uint64_t ping = og_get_u64(&p);
        if (!og_reader_done(&p)) break;
        uint8_t out[9];
        out[0] = F_PONG;
        for (int i = 0; i < 8; i++) out[1 + i] = (uint8_t)(ping >> (8 * i));
        encrypted_send(s, c, out, sizeof(out));
        break;
    }
    case F_PONG: {
        uint64_t ping = og_get_u64(&p);
        if (og_reader_done(&p) && ping == c->ping_id && c->ping_sent > 0) {
            update_rtt(c, og_time() - c->ping_sent);
            c->ping_sent = 0;
        }
        break;
    }
    default:
        s->stats.packets_rejected++;
        net_drop(s, c, true);
        break;
    }
}

/* Called by the relay decoder after validating the outer envelope. */
void net_receive_relayed(OgSession *s, OgAddr relay, const uint8_t source[32],
                         const uint8_t *data, size_t len);

static void receive_packet(OgSession *s, const Route *route, const uint8_t *data, size_t len) {
    if (len < 3 || data[0] != 'O' || data[1] != 'G') {
        s->stats.packets_rejected++;
        return;
    }
    OgReader r = og_reader(data, len);
    r.pos = 3;
    switch (data[2]) {
    case P_HELLO: receive_hello(s, route, data, len); break;
    case P_CHALLENGE: receive_challenge(s, route, &r); break;
    case P_RESPONSE: receive_response(s, route, data, len); break;
    case P_FINISH: receive_finish(s, route, data, len); break;
    case P_DATA: receive_data(s, route, data, len); break;
    case P_ERROR: receive_error(s, route, data, len); break;
    default: s->stats.packets_rejected++; break;
    }
}

void net_receive_relayed(OgSession *s, OgAddr relay, const uint8_t source[32],
                         const uint8_t *data, size_t len) {
    Route r;
    memset(&r, 0, sizeof(r));
    r.addr = relay;
    r.relayed = true;
    memcpy(r.peer, source, 32);
    receive_packet(s, &r, data, len);
}

void net_poll(OgSession *s) {
    if (!s->socket) return;
    for (int i = 0; i < 256; i++) {
        uint8_t data[NET_PACKET + 1];
        OgAddr from;
        int n = og_udp_recv(s->socket, &from, data, sizeof(data));
        if (n == 0) break;
        if (n < 0) break;
        s->stats.bytes_received += (uint64_t)n;
        s->stats.packets_received++;
        if (n > NET_PACKET || !bucket_take(&s->incoming, 1) ||
            !bucket_take(&s->download, (double)n)) {
            s->stats.packets_rejected++;
            continue;
        }
        if (n >= 2 && data[0] == 'O' && data[1] == 'D') {
            discovery_receive(s, from, data, (size_t)n);
            continue;
        }
        if (n >= 2 && data[0] == 'O' && data[1] == 'R') {
            relay_receive(s, from, data, (size_t)n);
            continue;
        }
        Route route;
        memset(&route, 0, sizeof(route));
        route.addr = from;
        receive_packet(s, &route, data, (size_t)n);
    }
}

static void send_ack(OgSession *s, Conn *c) {
    uint8_t out[21] = {0};
    out[0] = F_ACK;
    wr32(out + 1, c->recv_seq);
    uint64_t bits[2] = {0};
    for (unsigned i = 0; i < 128; i++) {
        uint32_t seq = c->recv_seq + i;
        if (c->recvq[seq % NET_WINDOW].data) bits[i / 64] |= 1ull << (i % 64);
    }
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 8; i++) out[5 + j * 8 + i] = (uint8_t)(bits[j] >> (8 * i));
    if (encrypted_send(s, c, out, sizeof(out))) c->ack_pending = false;
}

void net_flush(OgSession *s) {
    if (!s->socket) return;
    double now = og_time();
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state == C_CLOSED) continue;

        if (c->state == C_HELLO || c->state == C_WAIT_FINISH) {
            if (now - c->created > 8.0) {
                net_drop(s, c, true);
                continue;
            }
            if (c->state == C_HELLO && now - c->last_handshake >= 0.3) {
                c->last_handshake = now;
                if (c->addr_count > 1 && now >= c->addr_hold) c->addr = c->addrs[++c->addr_next % c->addr_count];
                conn_send_raw(s, c, c->handshake, c->handshake_len);
            }
            continue;
        }
        if (c->state != C_ESTABLISHED) continue;

        if (now - c->last_recv > PEER_TIMEOUT) {
            net_drop(s, c, true);
            continue;
        }
        if (!c->release_verified && now - c->established > 10.0) {
            net_drop(s, c, true);
            continue;
        }
        if (c->initiator && c->handshake_len) {
            if (c->rx_any) c->handshake_len = 0;
            else if (now - c->last_handshake >= 0.3) {
                c->last_handshake = now;
                conn_send_raw(s, c, c->handshake, c->handshake_len);
            }
        }

        if (c->ack_pending && bandwidth_available(s, 128)) send_ack(s, c);

        if (now - c->last_ping >= 1.0) {
            uint8_t out[9] = {F_PING};
            c->ping_id++;
            for (int j = 0; j < 8; j++) out[1 + j] = (uint8_t)(c->ping_id >> (8 * j));
            if (encrypted_send(s, c, out, sizeof(out))) {
                c->last_ping = now;
                c->ping_sent = now;
            }
        }

        size_t limit = (size_t)OG_MAX(1.0, c->cwnd);
        if (limit > NET_WINDOW) limit = NET_WINDOW;
        for (size_t j = 0; j < c->send_count && j < limit; j++) {
            Fragment *f = send_at(c, j);
            if (f->acked) continue;
            bool retransmit = f->tries > 0;
            if (retransmit && now - f->sent < c->rto * (double)OG_MIN(f->tries, 4u)) continue;
            if (!bandwidth_available(s, (size_t)f->len + DATA_HEADER + 16 + 80)) break;
            if (retransmit) congestion_loss(s, c, now);
            if (encrypted_send(s, c, f->data, f->len)) {
                f->sent = now;
                f->tries++;
            } else {
                break;
            }
            if (c->state != C_ESTABLISHED) break;
        }

        if (c->state == C_ESTABLISHED && c->close_after_flush && c->send_count == 0)
            net_drop(s, c, true);
    }
    net_reap(s);
}

/* Afterwards, nobody is left who could repeat what gets lost. */
void net_goodbye(OgSession *s) {
    net_flush(s);
    for (int again = 0; again < 2; again++) {
        bool waited = false;
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *c = s->conns[i];
            if (!c || c->state != C_ESTABLISHED || !c->send_count || c->send_count > 8) continue;
            if (!waited) og_sleep_ms(30);
            waited = true;
            for (size_t j = 0; j < c->send_count; j++) encrypted_send(s, c, send_at(c, j)->data, send_at(c, j)->len);
        }
    }
}
