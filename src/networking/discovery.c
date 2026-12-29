#include "internal.h"

enum { D_QUERY = 1, D_ANNOUNCE = 2, D_WITHDRAW = 3 };

struct OgDiscovery {
    OgSocket *socket;
    OgDiscovered entries[OG_MAX_DISCOVERED];
    size_t count;
    double last_query;
    OgNetwork network;
    uint16_t port;
};

static void send_discovery(OgSocket *sock, const OgWriter *w, bool loopback, uint16_t port) {
    OgAddr local = {0x7f000001u, port};
    og_udp_send(sock, local, w->data, w->len);
    if (!loopback) {
        OgAddr all = {0xffffffffu, port};
        og_udp_send(sock, all, w->data, w->len);
    }
}

static bool announce_message(OgSession *s, OgWriter *w) {
    og_writer_init(w, 256);
    if (!s->hosting || !s->coordinator || !s->ready || !s->socket ||
        !s->config.discovery || s->world->access != OG_ACCESS_PUBLIC) return false;
    unsigned players = 1;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && c->state == C_ESTABLISHED && c->admitted) players++;
    }
    og_put(w, "OD", 2);
    og_put_u8(w, D_ANNOUNCE);
    og_put_u16(w, s->release.protocol_max);
    og_put(w, s->world->id, 16);
    og_put_str(w, s->world->name);
    og_put_u16(w, og_udp_port(s->socket));
    if (players > OG_MAX_MEMBERS) players = OG_MAX_MEMBERS;
    og_put_u8(w, (uint8_t)players);
    og_put_u8(w, OG_ACCESS_PUBLIC);
    if (s->release.protocol_max >= OG_PROTOCOL_NETWORK) {
        og_put(w, s->network.id, 32);
        og_put_u16(w, compat_protocol_min(s));
    }
    return w->ok;
}

void discovery_announce(OgSession *s) {
    double now = og_time();
    if (now - s->last_announce < 2.0) return;
    s->last_announce = now;
    OgWriter w;
    if (announce_message(s, &w))
        send_discovery(s->socket, &w, s->config.loopback_only,
                       og_network_discovery_port(&s->network, OG_DISCOVERY_PORT));
    og_writer_free(&w);
}

bool discovery_receive(OgSession *s, OgAddr from, const uint8_t *data, size_t len) {
    if (len != 11 || data[2] != D_QUERY) return false;
    /* The answer is longer than the question. Strangers on the internet could use it
     * against others by forging their address, so it stays in the local network. */
    int me = local_index(s);
    if (og_ip_public(from.ip) && (me < 0 || (s->world->members[me].ip ^ from.ip) >> 16)) return false;
    OgWriter w;
    bool ok = announce_message(s, &w);
    if (ok) ok = net_raw_send(s, from, w.data, w.len);
    og_writer_free(&w);
    return ok;
}

OgDiscovery *og_discovery_open(void) {
    OgNetwork n;
    if (!og_network_default(&n)) return NULL;
    return og_discovery_open_network(&n);
}

OgDiscovery *og_discovery_open_network(const OgNetwork *n) {
    if (!n) return NULL;
    OgDiscovery *d = (OgDiscovery *)og_calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->network = *n;
    d->port = og_network_discovery_port(n, OG_DISCOVERY_PORT);
    d->socket = og_udp_open(d->port, false, true);
    if (!d->socket) { og_free(d); return NULL; }
    return d;
}

void og_discovery_poll(OgDiscovery *d) {
    if (!d) return;
    double now = og_time();
    if (now - d->last_query >= 2.0) {
        d->last_query = now;
        uint8_t query[11] = {'O', 'D', D_QUERY};
        og_random(query + 3, 8);
        OgAddr local = {0x7f000001u, d->port};
        og_udp_send(d->socket, local, query, sizeof(query));
        OgAddr all = {0xffffffffu, d->port};
        og_udp_send(d->socket, all, query, sizeof(query));
        /* Queries are also sent directly to the default game port. */
        OgAddr game = {0x7f000001u, OG_DEFAULT_PORT};
        og_udp_send(d->socket, game, query, sizeof(query));
        game.ip = 0xffffffffu;
        og_udp_send(d->socket, game, query, sizeof(query));
    }

    for (int i = 0; i < 128; i++) {
        uint8_t data[512];
        OgAddr from;
        int n = og_udp_recv(d->socket, &from, data, sizeof(data));
        if (n <= 0) break;
        if (n < 3 || data[0] != 'O' || data[1] != 'D') continue;
        OgReader r = og_reader(data, (size_t)n);
        r.pos = 2;
        uint8_t type = og_get_u8(&r);
        if (type != D_ANNOUNCE) continue;
        uint16_t protocol = og_get_u16(&r);
        OgDiscovered e;
        memset(&e, 0, sizeof(e));
        og_get(&r, e.world_id, 16);
        og_get_str(&r, e.name, sizeof(e.name));
        e.address.ip = from.ip;
        e.address.port = og_get_u16(&r);
        e.players = og_get_u8(&r);
        e.access = og_get_u8(&r);
        e.seen = now;
        uint16_t protocol_min = protocol;
        if (protocol >= OG_PROTOCOL_NETWORK) {
            uint8_t id[32];
            og_get(&r, id, 32);
            protocol_min = og_get_u16(&r);
            if (!r.ok || !og_equal(id, d->network.id, 32)) continue;
        } else if (d->network.signed_releases || strcmp(d->network.name, "opengame")) continue;
        if (!og_reader_done(&r) || !net_negotiate(protocol_min, protocol, OG_PROTOCOL_MIN, OG_PROTOCOL_MAX) ||
            e.access != OG_ACCESS_PUBLIC || !e.address.port || e.players > OG_MAX_MEMBERS ||
            !og_text_valid(e.name, sizeof(e.name), false) || og_is_zero(e.world_id, 16)) continue;

        size_t slot = d->count;
        for (size_t j = 0; j < d->count; j++)
            if (!memcmp(d->entries[j].world_id, e.world_id, 16)) { slot = j; break; }
        if (slot == d->count) {
            if (d->count < OG_MAX_DISCOVERED) d->count++;
            else {
                slot = 0;
                for (size_t j = 1; j < d->count; j++)
                    if (d->entries[j].seen < d->entries[slot].seen) slot = j;
            }
        }
        d->entries[slot] = e;
    }

    size_t out = 0;
    for (size_t i = 0; i < d->count; i++)
        if (now - d->entries[i].seen <= 8.0) d->entries[out++] = d->entries[i];
    d->count = out;
}

size_t og_discovery_list(OgDiscovery *d, OgDiscovered *out, size_t cap) {
    if (!d || !out) return 0;
    size_t n = OG_MIN(cap, d->count);
    if (n) memcpy(out, d->entries, n * sizeof(*out));
    return n;
}

void og_discovery_close(OgDiscovery *d) {
    if (!d) return;
    og_udp_close(d->socket);
    og_free(d);
}
