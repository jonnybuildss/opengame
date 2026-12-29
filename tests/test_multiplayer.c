#include "../src/networking/internal.h"
#include "og/session_ext.h"

static int failures, checks;
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static OgSession *sessions[8];
static OgRelay *relay;
static double last_pump;

static void pump(double seconds) {
    double end = og_time() + seconds;
    do {
        double now = og_time();
        double dt = now - last_pump;
        last_pump = now;
        for (int i = 0; i < 8; i++)
            if (sessions[i]) og_session_update(sessions[i], dt);
        if (relay) og_relay_poll(relay);
        og_sleep_ms(2);
    } while (og_time() < end);
}

typedef bool (*Condition)(void *arg);
static bool wait_for(Condition fn, void *arg, double timeout) {
    double end = og_time() + timeout;
    while (og_time() < end) {
        if (fn(arg)) return true;
        pump(0.005);
    }
    return fn(arg);
}

static bool is_ready(void *arg) {
    OgSessionStats st;
    og_session_stats((OgSession *)arg, &st);
    return st.ready;
}
static OgSessionStats stats(OgSession *s) {
    OgSessionStats st;
    og_session_stats(s, &st);
    return st;
}

static OgSessionConfig config(void) {
    OgSessionConfig c;
    og_session_config_defaults(&c);
    c.port = 0;
    c.loopback_only = true;
    c.discovery = false;
    static OgSessionCompat dev;
    if (!dev.network.name[0]) {
        og_network_init(&dev.network, "opengame", NULL);
        og_release_local(&dev.release);
    }
    c.compat = &dev;
    return c;
}

static OgIdentity identity(unsigned n, const char *name) {
    OgIdentity id;
    uint8_t seed[32] = {0};
    seed[0] = (uint8_t)n;
    seed[1] = 42;
    og_identity_from_seed(&id, seed, name);
    return id;
}

static OgWorld *new_world(OgIdentity *owner, uint8_t access) {
    OgWorld *w = (OgWorld *)og_alloc(sizeof(OgWorld));
    if (!og_world_init(w, "Test world", 98765, owner)) exit(1);
    w->access = access;
    return w;
}
static void delete_world(OgWorld *w) {
    og_world_free(w);
    og_free(w);
}

static void destroy(int i) {
    og_session_destroy(sessions[i]);
    sessions[i] = NULL;
}

static void crash(int i) {
    /* Close the socket without sending a graceful departure. */
    net_close(sessions[i]);
    destroy(i);
}

static int member(OgSession *s, const OgIdentity *id) {
    return og_world_member(og_session_world(s), id->public_key);
}

static OgAction action(uint8_t type, int x, int y, int z) {
    OgAction a;
    memset(&a, 0, sizeof(a));
    a.type = type;
    a.x = x; a.y = y; a.z = z;
    return a;
}

static bool block_is(OgSession *s, int x, int y, int z, uint8_t value) {
    const OgEdit *e = og_world_edit(og_session_world(s), OG_EDIT_BLOCK, x, y, z);
    return e && e->value == value;
}

typedef struct { OgSession *s; int x, y, z; uint8_t value; } BlockWait;
static bool wait_block(void *arg) {
    BlockWait *b = (BlockWait *)arg;
    return block_is(b->s, b->x, b->y, b->z, b->value);
}

static void test_basic(void) {
    OgIdentity a = identity(1, "Alice"), b = identity(2, "Bob"), c = identity(3, "Carol");
    OgWorld *w = new_world(&a, OG_ACCESS_INVITE);
    OgSessionConfig cfg = config();

    sessions[0] = og_session_create(w, NULL, &a, &cfg);
    CHECK(sessions[0] != NULL);
    OgSession *h = sessions[0];

    /* Local actions use the same simulation before hosting starts. */
    OgAction place = action(OG_ACT_PLACE, 14, 8, 18);
    place.material = OG_MAT_WOOD;
    CHECK(og_session_action(h, &place));
    CHECK(h->world->members[0].inventory[OG_MAT_WOOD] == 31);

    CHECK(og_session_host(h, 0));
    char address[512], invite_b[512], invite_c[512];
    CHECK(og_session_address(h, address, sizeof(address)));
    CHECK(og_session_invite(h, OG_ROLE_MEMBER, 300, invite_b, sizeof(invite_b)));
    CHECK(og_session_invite(h, OG_ROLE_VISITOR, 300, invite_c, sizeof(invite_c)));

    sessions[1] = og_session_join(address, &b, NULL, &cfg);
    CHECK(sessions[1] != NULL);
    pump(0.5);
    CHECK(!stats(sessions[1]).ready);
    destroy(1);

    /* A modified invitation is rejected before connecting. */
    char bad[512];
    og_copy(bad, sizeof(bad), invite_b);
    bad[20] = bad[20] == '0' ? '1' : '0';
    CHECK(og_session_join(bad, &b, NULL, &cfg) == NULL);

    sessions[1] = og_session_join(invite_b, &b, NULL, &cfg);
    sessions[2] = og_session_join(invite_c, &c, NULL, &cfg);
    CHECK(sessions[1] && sessions[2]);
    CHECK(wait_for(is_ready, sessions[1], 5));
    CHECK(wait_for(is_ready, sessions[2], 5));
    OgSession *p = sessions[1], *q = sessions[2];
    if (!stats(p).ready || !stats(q).ready) return;
    pump(0.2);

    int bi = member(h, &b), ci = member(h, &c);
    CHECK(bi >= 0 && ci >= 0);
    CHECK(block_is(p, 14, 8, 18, OG_MAT_WOOD));

    /* Movement and rejection of teleporting and collisions. */
    OgVec3 start = {p->world->members[bi].x, p->world->members[bi].y, p->world->members[bi].z};
    for (int i = 1; i <= 5; i++) {
        OgVec3 pos = {start.x, start.y, start.z + 0.1 * i};
        og_session_move(p, pos, 0.2f, 0);
        pump(0.04);
    }
    pump(0.3);
    CHECK(fabs(h->world->members[bi].z - (start.z + 0.5)) < 0.02);

    OgVec3 teleport = {start.x + 50, start.y, start.z};
    og_session_move(p, teleport, 0, 0);
    pump(0.2);
    CHECK(fabs(h->world->members[bi].x - start.x) < 0.02);

    OgVec3 inside = {14.5, 8, 18.5};
    og_session_move(p, inside, 0, 0);
    pump(0.2);
    CHECK(!og_body_blocked(h->world, (OgVec3){h->world->members[bi].x,
          h->world->members[bi].y, h->world->members[bi].z}, .3, 1.75));

    /* Client placement, ownership, transfer, digging, and collecting. */
    OgAction bp = action(OG_ACT_PLACE, 12, 8, 20);
    bp.material = OG_MAT_STONE;
    CHECK(og_session_action(p, &bp));
    BlockWait bw = {q, 12, 8, 20, OG_MAT_STONE};
    CHECK(wait_for(wait_block, &bw, 3));

    OgAction visitor = action(OG_ACT_PLACE, 11, 8, 18);
    visitor.material = OG_MAT_WOOD;
    CHECK(!og_session_action(q, &visitor));

    OgAction remove = action(OG_ACT_REMOVE, 12, 8, 20);
    /* Alice is owner and may remove Bob's block; Bob cannot remove Alice's. */
    OgAction steal = action(OG_ACT_REMOVE, 14, 8, 18);
    CHECK(!og_session_action(p, &steal));

    OgAction own = action(OG_ACT_GIVE_OWNERSHIP, 12, 8, 20);
    memcpy(own.target, a.public_key, 32);
    CHECK(og_session_action(p, &own));
    pump(0.2);
    const OgEdit *e = og_world_edit(h->world, OG_EDIT_BLOCK, 12, 8, 20);
    CHECK(e && e->owner == 0);

    CHECK(og_session_action(h, &remove));
    pump(0.2);
    CHECK(block_is(p, 12, 8, 20, OG_MAT_AIR));

    OgAction dig = action(OG_ACT_DIG, 11, 0, 19);
    CHECK(og_session_action(p, &dig));
    pump(0.2);
    e = og_world_edit(h->world, OG_EDIT_TERRAIN, 11, 0, 19);
    CHECK(e && e->height == 7);

    /* Find a collectible procedural object in the surrounding countryside. */
    OgTerrain terrain;
    bool collected = false;
    for (int cx = 22; cx <= 24 && !collected; cx++) {
        for (int cz = -1; cz <= 1 && !collected; cz++) {
            og_generate_terrain(&terrain, h->world->seed, cx, cz);
            for (int i = 0; i < terrain.object_count && !collected; i++) {
                OgObject *o = &terrain.objects[i];
                if (o->type == OG_OBJ_HOUSE) continue;
                /* Set up the host near the countryside object for this collection test. */
                OgMember *host = &h->world->members[0];
                host->x = o->x + .5; host->z = o->z + 2.5;
                host->y = og_world_height(h->world, host->x, host->z);
                h->replicated->members[0].x = host->x;
                h->replicated->members[0].y = host->y;
                h->replicated->members[0].z = host->z;
                /* Move the host toward the object in validated steps. */
                OgMember *m = &h->world->members[0];
                for (int step = 0; step < 200; step++) {
                    double tx = o->x + 0.5, tz = o->z + 1.5;
                    double dx = tx - m->x, dz = tz - m->z;
                    double d = sqrt(dx * dx + dz * dz);
                    if (d < 1.0) break;
                    double step_len = OG_MIN(0.3, d);
                    OgVec3 pos = {m->x + dx / d * step_len, 0, m->z + dz / d * step_len};
                    pos.y = og_world_height(h->world, pos.x, pos.z);
                    double oldx = m->x, oldz = m->z;
                    og_session_move(h, pos, 0, 0);
                    pump(0.03);
                    if (m->x == oldx && m->z == oldz) break;
                }
                OgAction collect = action(OG_ACT_COLLECT, o->x, 0, o->z);
                if (og_session_action(h, &collect)) {
                    collected = true;
                    pump(0.2);
                    CHECK(og_world_edit(p->world, OG_EDIT_OBJECT, o->x, 0, o->z) != NULL);
                    CHECK(!og_session_action(h, &collect));
                }
            }
        }
    }
    CHECK(collected);

    OgAction transfer = action(OG_ACT_TRANSFER, 12, 0, 18);
    transfer.material = OG_MAT_BRICK;
    transfer.amount = 3;
    memcpy(transfer.target, c.public_key, 32);
    uint32_t before = h->world->members[ci].inventory[OG_MAT_BRICK];
    CHECK(og_session_action(p, &transfer));
    pump(0.2);
    CHECK(h->world->members[ci].inventory[OG_MAT_BRICK] == before + 3);

    OgAction chat = action(OG_ACT_CHAT, 12, 0, 18);
    og_copy(chat.text, sizeof(chat.text), "Hello everyone");
    CHECK(og_session_action(p, &chat));
    pump(0.2);
    bool saw_chat = false;
    char message[192];
    while (og_session_message(q, message, sizeof(message)))
        if (strstr(message, "Hello everyone")) saw_chat = true;
    CHECK(saw_chat);

    /* Distributed terrain generation. */
    OgContribution contribution = *og_session_contribution(p);
    CHECK(!contribution.contribute_compute && !contribution.contribute_storage);
    contribution.contribute_compute = true;
    contribution.cpu_percent = 100;
    og_session_set_contribution(p, &contribution);
    og_session_set_contribution(q, &contribution);
    pump(0.2);

    bool terrain_ready = false;
    double end = og_time() + 5;
    while (og_time() < end && !terrain_ready) {
        terrain_ready = og_session_terrain(h, 4, 4, &terrain);
        pump(0.01);
    }
    CHECK(terrain_ready);
    OgTerrain expected;
    og_generate_terrain(&expected, h->world->seed, 4, 4);
    uint8_t h1[32], h2[32];
    og_terrain_hash(&terrain, h1);
    og_terrain_hash(&expected, h2);
    CHECK(!memcmp(h1, h2, 32));
    CHECK(stats(h).tasks_remote > 0);

    og_session_terrain(h, 5, 5, &terrain);
    og_session_cancel_terrain(h, 5, 5);

    /* Rotate Bob's identity. */
    OgIdentity b2 = identity(22, "Bob");
    CHECK(og_session_rotate_identity(p, &b2));
    pump(0.3);
    CHECK(member(h, &b2) >= 0);
    CHECK(member(h, &b) < 0);
    CHECK(!memcmp(og_session_identity(p)->public_key, b2.public_key, 32));

    /* Ban Carol. */
    OgAction ban = action(OG_ACT_BAN, 12, 0, 18);
    memcpy(ban.target, c.public_key, 32);
    CHECK(og_session_action(h, &ban));
    pump(0.3);
    CHECK(h->world->members[ci].banned);
    destroy(2);
    sessions[2] = og_session_join(address, &c, NULL, &cfg);
    pump(0.5);
    CHECK(!stats(sessions[2]).ready);

    destroy(2);
    destroy(1);
    destroy(0);
    delete_world(w);
}

static void test_migration(bool graceful) {
    OgIdentity a = identity(11, "Host"), b = identity(12, "Second"), c = identity(13, "Third");
    OgWorld *w = new_world(&a, OG_ACCESS_PUBLIC);
    OgSessionConfig cfg = config();
    sessions[0] = og_session_create(w, NULL, &a, &cfg);
    CHECK(og_session_host(sessions[0], 0));
    char address[512];
    CHECK(og_session_address(sessions[0], address, sizeof(address)));

    char root[512], dir[768];
    const char *tmp = getenv("TEMP");
    if (!tmp) tmp = "/tmp";
    uint8_t random[8]; char hex[17];
    og_random(random, sizeof(random));
    og_hex_encode(random, sizeof(random), hex);
    snprintf(root, sizeof(root), "%s/og-migration-%s", tmp, hex);
    snprintf(dir, sizeof(dir), "%s/replica", root);

    sessions[1] = og_session_join(address, &b, dir, &cfg);
    sessions[2] = og_session_join(address, &c, NULL, &cfg);
    CHECK(wait_for(is_ready, sessions[1], 5));
    CHECK(wait_for(is_ready, sessions[2], 5));

    OgContribution contribution = *og_session_contribution(sessions[1]);
    CHECK(sessions[1]->persistence == NULL);
    contribution.contribute_storage = true;
    og_session_set_contribution(sessions[1], &contribution);
    CHECK(sessions[1]->persistence != NULL);

    OgAction place = action(OG_ACT_PLACE, 13, 8, 19);
    place.material = OG_MAT_BRICK;
    CHECK(og_session_action(sessions[0], &place));
    BlockWait bw = {sessions[2], 13, 8, 19, OG_MAT_BRICK};
    CHECK(wait_for(wait_block, &bw, 3));
    pump(0.2);

    if (graceful) destroy(0);
    else crash(0);

    double end = og_time() + 12;
    bool recovered = false;
    while (og_time() < end) {
        pump(0.02);
        OgSessionStats x = stats(sessions[1]), y = stats(sessions[2]);
        if ((x.coordinator || y.coordinator) && x.ready && y.ready &&
            x.epoch == y.epoch && x.epoch > 1) {
            OgSession *follower = x.coordinator ? sessions[2] : sessions[1];
            Conn *conn = server_connection(follower);
            if (conn && conn->state == C_ESTABLISHED && conn->admitted) {
                recovered = true;
                break;
            }
        }
    }
    CHECK(recovered);
    if (!recovered) {
        fprintf(stderr, "migration %s: %s | %s\n", graceful ? "graceful" : "crash",
                og_session_status(sessions[1]), og_session_status(sessions[2]));
    } else {
        OgSession *host = stats(sessions[1]).coordinator ? sessions[1] : sessions[2];
        OgSession *client = host == sessions[1] ? sessions[2] : sessions[1];
        CHECK(block_is(host, 13, 8, 19, OG_MAT_BRICK));
        OgAction next = action(OG_ACT_PLACE, 11, 8, 19);
        next.material = OG_MAT_WOOD;
        CHECK(og_session_action(client, &next));
        BlockWait next_wait = {host, 11, 8, 19, OG_MAT_WOOD};
        CHECK(wait_for(wait_block, &next_wait, 3));
    }

    destroy(1);
    destroy(2);
    og_persistence_delete(dir);
    delete_world(w);
}

/* UDP proxy used to alter, replay, and drop encrypted datagrams. */
typedef struct {
    OgSocket *socket;
    OgAddr host, client;
    bool have_client;
    int tamper, replay, dropped;
    uint8_t saved[NET_PACKET];
    int saved_len;
} Proxy;

static void proxy_pump(Proxy *p, double seconds) {
    double end = og_time() + seconds;
    while (og_time() < end) {
        pump(0.002);
        for (int i = 0; i < 128; i++) {
            uint8_t data[NET_PACKET];
            OgAddr from;
            int n = og_udp_recv(p->socket, &from, data, sizeof(data));
            if (n <= 0) break;
            bool from_host = og_addr_equal(from, p->host);
            if (!from_host) {
                p->client = from;
                p->have_client = true;
            }
            bool encrypted = n > 3 && data[0] == 'O' && data[1] == 'G' && data[2] == 5;
            if (encrypted && p->tamper > 0) {
                p->tamper--;
                data[n - 1] ^= 0x80;
            }
            if (encrypted && p->dropped > 0) {
                p->dropped--;
                continue;
            }
            OgAddr to = from_host ? p->client : p->host;
            if (from_host && !p->have_client) continue;
            og_udp_send(p->socket, to, data, (size_t)n);
            if (encrypted) {
                memcpy(p->saved, data, (size_t)n);
                p->saved_len = n;
                if (p->replay > 0) {
                    p->replay--;
                    og_udp_send(p->socket, to, data, (size_t)n);
                }
            }
        }
    }
}

static void test_transport(void) {
    OgIdentity a = identity(31, "Host"), b = identity(32, "Client");
    OgWorld *w = new_world(&a, OG_ACCESS_PUBLIC);
    OgSessionConfig cfg = config();
    sessions[0] = og_session_create(w, NULL, &a, &cfg);
    CHECK(og_session_host(sessions[0], 0));

    Proxy p;
    memset(&p, 0, sizeof(p));
    p.socket = og_udp_open(0, true, false);
    p.host.ip = 0x7f000001u;
    p.host.port = og_udp_port(sessions[0]->socket);
    char address[64];
    OgAddr proxy = {0x7f000001u, og_udp_port(p.socket)};
    og_addr_format(proxy, address, sizeof(address));

    sessions[1] = og_session_join(address, &b, NULL, &cfg);
    CHECK(sessions[1] != NULL);
    double end = og_time() + 5;
    while (og_time() < end && !stats(sessions[1]).ready) proxy_pump(&p, 0.01);
    CHECK(stats(sessions[1]).ready);

    uint64_t rejected = stats(sessions[0]).packets_rejected + stats(sessions[1]).packets_rejected;
    p.tamper = 4;
    p.dropped = 0;

    OgAction place = action(OG_ACT_PLACE, 13, 8, 18);
    place.material = OG_MAT_WOOD;
    CHECK(og_session_action(sessions[0], &place));
    proxy_pump(&p, 1.5);
    CHECK(stats(sessions[0]).packets_rejected + stats(sessions[1]).packets_rejected > rejected);
    CHECK(block_is(sessions[1], 13, 8, 18, OG_MAT_WOOD));

    p.replay = 3;
    p.dropped = 2;
    place.x = 11;
    CHECK(og_session_action(sessions[0], &place));
    proxy_pump(&p, 1.5);
    CHECK(block_is(sessions[1], 11, 8, 18, OG_MAT_WOOD));

    CHECK(net_negotiate(1, 3, 2, 4) == 3);
    CHECK(net_negotiate(1, 1, 2, 3) == 0);

    destroy(1);
    destroy(0);
    og_udp_close(p.socket);
    delete_world(w);
}

static uint8_t update_data[5000];

static bool serve_update(void *user, const uint8_t hash[32], uint8_t *out, size_t cap, size_t *len) {
    (void)user;
    uint8_t actual[32];
    og_hash(actual, update_data, sizeof(update_data));
    if (memcmp(hash, actual, 32) || cap < sizeof(update_data)) return false;
    memcpy(out, update_data, sizeof(update_data));
    *len = sizeof(update_data);
    return true;
}

typedef struct {
    OgUpdatePeers peers;
    uint8_t hash[32];
    uint8_t out[5000];
    bool ok;
} Fetch;

static void fetch_thread(void *arg) {
    Fetch *f = (Fetch *)arg;
    f->ok = f->peers.fetch(f->peers.user, f->hash, f->out, sizeof(f->out));
}

static void test_updates_and_relay(void) {
    OgIdentity a = identity(41, "Host"), b = identity(42, "Client");
    OgWorld *w = new_world(&a, OG_ACCESS_INVITE);
    OgRelayConfig rc = {0};
    rc.loopback_only = true;
    relay = og_relay_open(&rc);
    CHECK(relay != NULL);

    OgSessionConfig cfg = config();
    cfg.use_relay = true;
    cfg.relay.ip = 0x7f000001u;
    cfg.relay.port = og_relay_port(relay);

    sessions[0] = og_session_create(w, NULL, &a, &cfg);
    CHECK(og_session_host(sessions[0], 0));
    pump(0.2);
    char invite[512];
    CHECK(og_session_invite(sessions[0], OG_ROLE_MEMBER, 60, invite, sizeof(invite)));

    OgSessionConfig direct = config();
    sessions[1] = og_session_join(invite, &b, NULL, &direct);
    CHECK(wait_for(is_ready, sessions[1], 5));
    OgRelayStats rs;
    og_relay_stats(relay, &rs);
    CHECK(rs.forwarded_packets > 0);

    if (stats(sessions[1]).ready) {
        for (size_t i = 0; i < sizeof(update_data); i++) update_data[i] = (uint8_t)(i * 7);
        OgSessionUpdates *host_updates = og_session_updates_attach(sessions[0], 3000);
        OgSessionUpdates *client_updates = og_session_updates_attach(sessions[1], 3000);
        CHECK(host_updates && client_updates);
        og_session_updates_serve(host_updates, serve_update, NULL);

        Fetch f;
        memset(&f, 0, sizeof(f));
        f.peers = og_session_updates_peers(client_updates);
        og_hash(f.hash, update_data, sizeof(update_data));
        CHECK(og_session_updates_request(client_updates, f.hash, sizeof(f.out)) == 0);

        OgContribution c = *og_session_contribution(sessions[0]);
        c.peer_updates = true;
        og_session_set_contribution(sessions[0], &c);
        og_session_set_contribution(sessions[1], &c);
        pump(0.2);

        OgThread *t = og_thread_start(fetch_thread, &f);
        CHECK(t != NULL);
        pump(1.0);
        if (t) og_thread_join(t);
        CHECK(f.ok);
        CHECK(!memcmp(f.out, update_data, sizeof(update_data)));

        og_session_updates_release(host_updates);
        og_session_updates_release(client_updates);
    }

    destroy(1);
    destroy(0);
    og_relay_close(relay);
    relay = NULL;
    delete_world(w);
}

static void test_discovery(void) {
    OgIdentity a = identity(51, "Host");
    OgWorld *w = new_world(&a, OG_ACCESS_PRIVATE);
    OgSessionConfig cfg = config();
    cfg.discovery = true;
    sessions[0] = og_session_create(w, NULL, &a, &cfg);
    CHECK(og_session_host(sessions[0], 0));

    OgNetwork dev_net;
    og_network_init(&dev_net, "opengame", NULL);
    OgDiscovery *d = og_discovery_open_network(&dev_net);
    CHECK(d != NULL);
    OgDiscovered list[OG_MAX_DISCOVERED];
    size_t n = 0;
    for (int i = 0; i < 30; i++) {
        pump(0.01);
        if (d) og_discovery_poll(d);
    }
    if (d) n = og_discovery_list(d, list, OG_MAX_DISCOVERED);
    CHECK(n == 0);

    OgAction access = action(OG_ACT_SET_ACCESS, 12, 0, 18);
    access.amount = OG_ACCESS_PUBLIC;
    CHECK(og_session_action(sessions[0], &access));
    sessions[0]->last_announce = 0;
    for (int i = 0; i < 50; i++) {
        pump(0.01);
        if (d) og_discovery_poll(d);
    }
    if (d) n = og_discovery_list(d, list, OG_MAX_DISCOVERED);
    CHECK(n == 1);
    if (n == 1) CHECK(!memcmp(list[0].world_id, w->id, 16));

    og_discovery_close(d);
    destroy(0);
    delete_world(w);
}

static void test_quorum(void) {
    OgIdentity a = identity(61, "Host"), b = identity(62, "Second"), c = identity(63, "Third");
    OgWorld *w = new_world(&a, OG_ACCESS_PUBLIC);
    OgSessionConfig cfg = config();
    sessions[0] = og_session_create(w, NULL, &a, &cfg);
    CHECK(og_session_host(sessions[0], 0));
    char address[512];
    CHECK(og_session_address(sessions[0], address, sizeof(address)));
    sessions[1] = og_session_join(address, &b, NULL, &cfg);
    sessions[2] = og_session_join(address, &c, NULL, &cfg);
    CHECK(wait_for(is_ready, sessions[1], 5));
    CHECK(wait_for(is_ready, sessions[2], 5));
    pump(0.2);

    CHECK(og_session_set_quorum(sessions[0], true));
    pump(0.3);

    OgAction place = action(OG_ACT_PLACE, 13, 8, 18);
    place.material = OG_MAT_WOOD;
    CHECK(og_session_action(sessions[0], &place));
    place.x = 11;
    CHECK(og_session_action(sessions[0], &place));
    BlockWait bw = {sessions[2], 11, 8, 18, OG_MAT_WOOD};
    CHECK(wait_for(wait_block, &bw, 3));

    /* Isolate the coordinator from both other members. */
    OgSession *h = sessions[0];
    for (int i = 0; i < MAX_CONNS; i++) {
        if (h->conns[i] && h->conns[i]->state != C_CLOSED)
            net_drop(h, h->conns[i], true);
    }
    pump(0.1);
    CHECK(!stats(h).writable);
    place.x = 13; place.z = 19;
    CHECK(!og_session_action(h, &place));

    destroy(1);
    destroy(2);
    destroy(0);
    delete_world(w);
}

typedef struct { OgSession *s; int player; float yaw; } YawWait;
static bool looks(void *arg) {
    const YawWait *y = (const YawWait *)arg;
    OgPlayerView v[OG_MAX_MEMBERS];
    size_t n = og_session_players(y->s, v, OG_MAX_MEMBERS);
    return (size_t)y->player < n && fabsf(v[y->player].yaw) < 6.3f &&
           fabsf(wrap_angle(v[y->player].yaw - wrap_angle(y->yaw))) < 0.01f;
}

/* A player who turns to a huge angle must not stop the games of the others. */
static void test_huge_angles(void) {
    OgIdentity a = identity(71, "Host"), b = identity(72, "Dizzy"), c = identity(73, "Guest");
    OgWorld *w = new_world(&a, OG_ACCESS_PUBLIC);
    OgSessionConfig cfg = config();
    sessions[0] = og_session_create(w, NULL, &a, &cfg);
    CHECK(og_session_host(sessions[0], 0));
    char address[512];
    CHECK(og_session_address(sessions[0], address, sizeof(address)));
    sessions[1] = og_session_join(address, &b, NULL, &cfg);
    sessions[2] = og_session_join(address, &c, NULL, &cfg);
    CHECK(wait_for(is_ready, sessions[1], 5));
    CHECK(wait_for(is_ready, sessions[2], 5));
    pump(0.2);
    OgSession *host = sessions[0], *guest = sessions[2];
    int dizzy = member(host, &b);
    CHECK(dizzy >= 0);

    static const float huge[] = {1e9f, -1e30f, 3e38f, -3e38f};
    for (size_t i = 0; i < 2 * OG_ARRAY_LEN(huge); i++) {
        OgMember *m = &host->world->members[dizzy];
        YawWait far = {guest, dizzy, huge[i / 2]}, near = {guest, dizzy, 1};
        if (i % 2) m->yaw = far.yaw; /* hosts up to version 0.2.1 passed on every number */
        else {
            CHECK(game_move(host, dizzy, (OgVec3){m->x, m->y, m->z}, far.yaw, 0));
            CHECK(fabsf(m->yaw) < 3.15f);
        }
        CHECK(wait_for(looks, &far, 3));
        CHECK(game_move(host, dizzy, (OgVec3){m->x, m->y, m->z}, near.yaw, 0));
        CHECK(wait_for(looks, &near, 3));
    }

    /* The world of the host contains such an angle when a guest joins. */
    OgMember *m = &host->world->members[dizzy];
    m->yaw = -1e30f;
    destroy(2);
    guest = sessions[2] = og_session_join(address, &c, NULL, &cfg);
    CHECK(wait_for(is_ready, guest, 5));
    YawWait near = {guest, dizzy, 1};
    CHECK(game_move(host, dizzy, (OgVec3){m->x, m->y, m->z}, near.yaw, 0));
    CHECK(wait_for(looks, &near, 3));

    /* From 3 to -3, the way past pi is shorter than the way past 0. */
    PlayerRuntime *p = &guest->players[dizzy];
    p->from_yaw = 3;
    p->to_yaw = -3;
    p->start = og_time() - 50;
    p->duration = 100;
    OgPlayerView v[OG_MAX_MEMBERS];
    CHECK(og_session_players(guest, v, OG_MAX_MEMBERS) == 3);
    CHECK(fabsf(v[dizzy].yaw) > 3);

    destroy(1);
    destroy(2);
    destroy(0);
    delete_world(w);
}

int main(void) {
    last_pump = og_time();
    test_basic();
    for (int i = 0; i < 8; i++) destroy(i);
    test_migration(true);
    test_migration(false);
    test_quorum();
    test_huge_angles();
    test_transport();
    test_updates_and_relay();
    test_discovery();
    for (int i = 0; i < 8; i++) destroy(i);
    printf("multiplayer: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
