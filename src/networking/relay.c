#include "internal.h"

enum {
    R_REGISTER = 1,
    R_CHALLENGE,
    R_REGISTERED,
    R_SEND,
    R_DELIVER,
    R_UNREGISTER
};

#define RELAY_CLIENTS 256

typedef struct {
    bool used;
    uint8_t key[32];
    OgAddr addr;
    double seen;
    Bucket rate;
} RelayClient;

struct OgRelay {
    OgSocket *socket;
    OgRelayConfig config;
    RelayClient clients[RELAY_CLIENTS];
    unsigned used_count;
    uint8_t secret[32];
    Bucket bandwidth;
    OgRelayStats stats;
};

void net_receive_relayed(OgSession *s, OgAddr relay, const uint8_t source[32],
                         const uint8_t *data, size_t len);

static void relay_cookie(OgRelay *r, OgAddr a, const uint8_t key[32], uint64_t period, uint8_t out[16]) {
    uint8_t b[64] = {0};
    memcpy(b, key, 32);
    for (int i = 0; i < 4; i++) b[32 + i] = (uint8_t)(a.ip >> (8 * i));
    b[36] = (uint8_t)a.port; b[37] = (uint8_t)(a.port >> 8);
    for (int i = 0; i < 8; i++) b[40 + i] = (uint8_t)(period >> (8 * i));
    crypto_blake2b_keyed(out, 16, r->secret, 32, b, sizeof(b));
}

OgRelay *og_relay_open(const OgRelayConfig *config) {
    OgRelay *r = (OgRelay *)og_calloc(1, sizeof(*r));
    if (!r) return NULL;
    if (config) r->config = *config;
    if (!r->config.max_clients) r->config.max_clients = RELAY_CLIENTS;
    if (r->config.max_clients > RELAY_CLIENTS || !og_random(r->secret, 32)) {
        og_free(r); return NULL;
    }
    double rate = kbps_bytes(r->config.bandwidth_kbps ? r->config.bandwidth_kbps : 16384);
    bucket_init(&r->bandwidth, rate, OG_MAX(rate / 4, 4800));
    r->socket = og_udp_open(r->config.port, r->config.loopback_only, false);
    if (!r->socket) { og_free(r); return NULL; }
    return r;
}

static RelayClient *by_addr(OgRelay *r, OgAddr a) {
    unsigned seen = 0;
    for (int i = 0; i < RELAY_CLIENTS && seen < r->used_count; i++) {
        if (!r->clients[i].used) continue;
        seen++;
        if (og_addr_equal(r->clients[i].addr, a)) return &r->clients[i];
    }
    return NULL;
}
static RelayClient *by_key(OgRelay *r, const uint8_t key[32]) {
    unsigned seen = 0;
    for (int i = 0; i < RELAY_CLIENTS && seen < r->used_count; i++) {
        if (!r->clients[i].used) continue;
        seen++;
        if (same_key(r->clients[i].key, key)) return &r->clients[i];
    }
    return NULL;
}

static void handle_register(OgRelay *relay, OgAddr from, OgReader *r, bool unregister) {
    uint8_t key[32], nonce[16], cookie[16], sig[64];
    og_get(r, key, 32);
    uint64_t time = og_get_u64(r);
    og_get(r, nonce, 16);
    og_get(r, cookie, 16);
    size_t signed_len = r->pos;
    og_get(r, sig, 64);
    uint64_t now = og_unix_time();
    if (!og_reader_done(r) || og_is_zero(key, 32) ||
        (time > now ? time - now : now - time) > 120) {
        relay->stats.rejected_packets++;
        return;
    }
    uint64_t period = (uint64_t)(og_time() / 10.0);
    uint8_t a[16], b[16];
    relay_cookie(relay, from, key, period, a);
    relay_cookie(relay, from, key, period ? period - 1 : 0, b);
    if (!og_equal(cookie, a, 16) && !og_equal(cookie, b, 16)) {
        uint8_t out[19] = {'O', 'R', R_CHALLENGE};
        memcpy(out + 3, a, 16);
        if (!unregister) og_udp_send(relay->socket, from, out, sizeof(out));
        return;
    }
    if (!og_verify(key, "relay-registration", r->data, signed_len, sig)) {
        relay->stats.rejected_packets++;
        return;
    }
    RelayClient *c = by_key(relay, key);
    if (unregister) {
        if (c && og_addr_equal(c->addr, from)) {
            memset(c, 0, sizeof(*c));
            relay->used_count--;
        }
        return;
    }
    RelayClient *other = by_addr(relay, from);
    if (other && other != c) {
        memset(other, 0, sizeof(*other));
        relay->used_count--;
    }
    if (!c) {
        if (relay->used_count >= relay->config.max_clients) {
            relay->stats.rejected_packets++;
            return;
        }
        for (int i = 0; i < RELAY_CLIENTS; i++)
            if (!relay->clients[i].used) { c = &relay->clients[i]; break; }
        if (!c) return;
        memset(c, 0, sizeof(*c));
        bucket_init(&c->rate, 1000, 2000);
        relay->used_count++;
    }
    c->used = true;
    memcpy(c->key, key, 32);
    c->addr = from;
    c->seen = og_time();
    uint8_t out[3] = {'O', 'R', R_REGISTERED};
    og_udp_send(relay->socket, from, out, sizeof(out));
}

void og_relay_poll(OgRelay *relay) {
    if (!relay) return;
    double now = og_time();
    unsigned seen = 0;
    for (int i = 0; i < RELAY_CLIENTS && seen < relay->used_count; i++) {
        if (!relay->clients[i].used) continue;
        if (now - relay->clients[i].seen > 60) {
            memset(&relay->clients[i], 0, sizeof(relay->clients[i]));
            relay->used_count--;
        } else {
            seen++;
        }
    }

    for (int i = 0; i < 512; i++) {
        uint8_t data[NET_PACKET + 1];
        OgAddr from;
        int n = og_udp_recv(relay->socket, &from, data, sizeof(data));
        if (n <= 0) break;
        if (n < 3 || n > NET_PACKET || data[0] != 'O' || data[1] != 'R') {
            relay->stats.rejected_packets++;
            continue;
        }
        OgReader r = og_reader(data, (size_t)n);
        r.pos = 3;
        if (data[2] == R_REGISTER || data[2] == R_UNREGISTER) {
            handle_register(relay, from, &r, data[2] == R_UNREGISTER);
        } else if (data[2] == R_SEND && n > 35) {
            RelayClient *src = by_addr(relay, from);
            RelayClient *dst = by_key(relay, data + 3);
            if (!src || !dst || src == dst ||
                !bucket_take(&src->rate, 1) || !bucket_take(&relay->bandwidth, (double)n)) {
                relay->stats.rejected_packets++;
                continue;
            }
            uint8_t out[NET_PACKET];
            out[0] = 'O'; out[1] = 'R'; out[2] = R_DELIVER;
            memcpy(out + 3, src->key, 32);
            memcpy(out + 35, data + 35, (size_t)n - 35);
            if (og_udp_send(relay->socket, dst->addr, out, (size_t)n)) {
                src->seen = now;
                relay->stats.forwarded_packets++;
                relay->stats.forwarded_bytes += (uint64_t)n;
            }
        } else {
            relay->stats.rejected_packets++;
        }
    }
}

uint16_t og_relay_port(const OgRelay *r) { return r ? og_udp_port(r->socket) : 0; }

void og_relay_stats(const OgRelay *r, OgRelayStats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!r) return;
    *out = r->stats;
    out->clients = r->used_count;
}

void og_relay_close(OgRelay *r) {
    if (!r) return;
    og_udp_close(r->socket);
    og_wipe(r, sizeof(*r));
    og_free(r);
}

static void register_message(OgSession *s, bool unregister) {
    if (!s->socket || !s->config.use_relay) return;
    OgWriter w;
    og_writer_init(&w, 256);
    og_put(&w, "OR", 2);
    og_put_u8(&w, unregister ? R_UNREGISTER : R_REGISTER);
    og_put(&w, s->identity.public_key, 32);
    og_put_u64(&w, og_unix_time());
    uint8_t nonce[16], sig[64];
    if (!og_random(nonce, sizeof(nonce))) { og_writer_free(&w); return; }
    og_put(&w, nonce, 16);
    og_put(&w, s->relay_cookie, 16);
    og_sign(&s->identity, "relay-registration", w.data, w.len, sig);
    og_put(&w, sig, 64);
    if (w.ok) net_raw_send(s, s->config.relay, w.data, w.len);
    og_writer_free(&w);
}

void net_relay_register(OgSession *s, bool force) {
    if (!s->config.use_relay || !s->socket) return;
    double now = og_time();
    double interval = s->relay_registered ? 10.0 : 0.5;
    if (!force && now - s->last_relay < interval) return;
    s->last_relay = now;
    register_message(s, false);
}

bool relay_wrap_send(OgSession *s, const uint8_t destination[32], const void *data, size_t len) {
    if (!s->config.use_relay || (!data && len) || len > NET_PACKET - 35) return false;
    uint8_t out[NET_PACKET];
    out[0] = 'O'; out[1] = 'R'; out[2] = R_SEND;
    memcpy(out + 3, destination, 32);
    memcpy(out + 35, data, len);
    return net_raw_send(s, s->config.relay, out, len + 35);
}

bool relay_receive(OgSession *s, OgAddr from, const uint8_t *data, size_t len) {
    if (!s->config.use_relay || !og_addr_equal(from, s->config.relay) || len < 3) {
        s->stats.packets_rejected++;
        return false;
    }
    if (data[2] == R_CHALLENGE && len == 19) {
        memcpy(s->relay_cookie, data + 3, 16);
        register_message(s, false);
        return true;
    }
    if (data[2] == R_REGISTERED && len == 3) {
        s->relay_registered = true;
        return true;
    }
    if (data[2] == R_DELIVER && len > 35) {
        net_receive_relayed(s, from, data + 3, data + 35, len - 35);
        return true;
    }
    s->stats.packets_rejected++;
    return false;
}
