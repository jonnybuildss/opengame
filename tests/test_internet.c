/* A friend joins from another home. The test plays the routers in between. */
#include "../src/networking/internal.h"
#include "../src/networking/router.h"

static int failures;
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define HOME 0x7f000001u

/* ---------- The way from the internet to the host ---------- */

typedef struct {
    bool open;
    OgSocket *outside, *inside; /* one friend at a time is enough */
    OgAddr friend_addr;
    uint16_t game;
    unsigned knocks;
} Way;

static Way way;
static OgSession *sessions[3];

static void carry(void) {
    uint8_t p[2048];
    OgAddr from;
    int n;
    while (way.outside && (n = og_udp_recv(way.outside, &from, p, sizeof(p))) > 0) {
        way.friend_addr = from;
        if (way.open) og_udp_send(way.inside, (OgAddr){HOME, way.game}, p, (size_t)n);
        way.knocks++;
    }
    while (way.inside && (n = og_udp_recv(way.inside, &from, p, sizeof(p))) > 0)
        if (way.open) og_udp_send(way.outside, way.friend_addr, p, (size_t)n);
}

static void pump(double seconds) {
    static double last;
    double end = og_time() + seconds;
    if (last <= 0) last = og_time();
    do {
        double now = og_time();
        for (size_t i = 0; i < OG_ARRAY_LEN(sessions); i++) if (sessions[i]) og_session_update(sessions[i], now - last);
        last = now;
        carry();
        og_sleep_ms(1);
    } while (og_time() < end);
}

static bool playing(OgSession *s) {
    OgSessionStats st;
    og_session_stats(s, &st);
    return st.ready && st.writable;
}

static bool wait_until_playing(OgSession *s) {
    double end = og_time() + 30;
    while (s && !playing(s) && og_time() < end) pump(0.005);
    return s && playing(s);
}

/* The first attempt to connect already tries the address on the internet. */
static bool knocks_at_once(OgSession *s) {
    uint64_t attempt = s ? s->server_conn : 0;
    double end = og_time() + 30;
    way.knocks = 0;
    while (attempt && s->server_conn == attempt && !way.knocks && og_time() < end) pump(0.005);
    return attempt && s->server_conn == attempt && way.knocks;
}

static bool connected_to(OgSession *s, OgAddr addr) {
    const Conn *c = server_connection(s);
    return c && og_addr_equal(c->addr, addr);
}

/* ---------- Players ---------- */

static OgSessionConfig config(void) {
    static OgSessionCompat dev;
    if (!dev.network.name[0]) {
        og_network_init(&dev.network, "opengame", NULL);
        og_release_local(&dev.release);
    }
    OgSessionConfig c;
    og_session_config_defaults(&c);
    c.port = 0;
    c.loopback_only = true;
    c.discovery = false;
    c.compat = &dev;
    return c;
}

static OgIdentity identity(uint8_t n, const char *name) {
    OgIdentity id;
    uint8_t seed[32] = {n, 77};
    og_identity_from_seed(&id, seed, name);
    return id;
}

static OgSession *open_host(uint8_t n, const char *name, uint8_t access) {
    OgIdentity id = identity(n, name);
    OgWorld *w = og_alloc(sizeof(*w));
    if (!w || !og_world_init(w, "Home", 4711 + n, &id)) exit(1);
    w->access = access;
    OgSessionConfig c = config();
    OgSession *s = og_session_create(w, NULL, &id, &c);
    og_world_free(w);
    og_free(w);
    if (!s || !og_session_host(s, 0)) exit(1);
    return s;
}

static void open_way(OgSession *host) {
    way.outside = og_udp_open(0, true, false);
    way.inside = og_udp_open(0, true, false);
    if (!way.outside || !way.inside) exit(1);
    way.game = og_udp_port(host->socket);
    way.open = true;
    host->config.outside = (OgAddr){HOME, og_udp_port(way.outside)};
}

/* From the other home, the address of the host at home leads to nobody, or to somebody else. */
static void write_home_address(OgSession *host, OgSocket *other, char *invitation, size_t cap) {
    OgSocket *own = host->socket;
    host->world->members[0].port = host->replicated->members[0].port = og_udp_port(other);
    host->socket = other;
    CHECK(og_session_invite(host, OG_ROLE_VISITOR, 300, invitation, cap));
    host->socket = own;
}

static OgSession *join(const char *invitation) {
    OgIdentity id = identity(9, "Friend");
    OgSessionConfig c = config();
    return og_session_join(invitation, &id, NULL, &c);
}

static unsigned connections(const OgSession *s) {
    unsigned n = 0;
    for (int i = 0; i < MAX_CONNS; i++) n += s->conns[i] && s->conns[i]->state != C_CLOSED;
    return n;
}

/* A computer under load loses packets even at home, so another attempt may be on its way out. */
static bool one_connection(const OgSession *host, const OgSession *guest) {
    double end = og_time() + 30;
    while ((connections(host) != 1 || connections(guest) != 1) && og_time() < end) pump(0.01);
    return connections(host) == 1 && connections(guest) == 1;
}

static void close_all(void) {
    for (size_t i = OG_ARRAY_LEN(sessions); i--;) {
        og_session_destroy(sessions[i]);
        sessions[i] = NULL;
    }
    og_udp_close(way.outside);
    og_udp_close(way.inside);
    memset(&way, 0, sizeof(way));
}

/* ---------- Tests ---------- */

static void test_from_another_home(void) {
    char invitation[1024];
    OgSocket *nobody = og_udp_open(0, true, false);
    OgSession *host = sessions[0] = open_host(1, "Host", OG_ACCESS_INVITE);
    open_way(host);
    write_home_address(host, nobody, invitation, sizeof(invitation));

    OgSession *guest = sessions[1] = join(invitation);
    CHECK(knocks_at_once(guest) && wait_until_playing(guest));
    if (!guest || !playing(guest)) { close_all(); og_udp_close(nobody); return; }
    CHECK(connected_to(guest, host->config.outside));
    CHECK(one_connection(host, guest));
    OgAction chat = {.type = OG_ACT_CHAT, .text = "Hello from my home"};
    CHECK(og_session_action(guest, &chat));

    /* The provider gives the host another address, as many do every night. */
    og_udp_close(way.outside);
    way.outside = og_udp_open(0, true, false);
    if (!way.outside) exit(1);
    OgAddr moved = {HOME, og_udp_port(way.outside)};
    for (double end = og_time() + 30; !connected_to(guest, moved) && og_time() < end;) pump(0.01);
    CHECK(playing(guest) && connected_to(guest, moved));

    /* The connection fails for longer than either side waits. A visitor cannot take over. */
    way.open = false;
    pump(PEER_TIMEOUT + 1.5);
    CHECK(!playing(guest));
    way.open = true;
    CHECK(wait_until_playing(guest));
    CHECK(connected_to(guest, moved));
    CHECK(host->coordinator && !guest->coordinator && host->world->member_count == 2);
    close_all();
    og_udp_close(nobody);
}

static void test_at_home(void) {
    char invitation[1024];
    OgSession *host = sessions[0] = open_host(1, "Host", OG_ACCESS_INVITE);
    open_way(host);

    /* Both ways work, but only one connection remains. */
    CHECK(og_session_invite(host, OG_ROLE_MEMBER, 300, invitation, sizeof(invitation)));
    sessions[1] = join(invitation);
    CHECK(wait_until_playing(sessions[1]));
    pump(0.7);
    CHECK(sessions[1] && one_connection(host, sessions[1]));
    CHECK(host->world->member_count == 2);
    og_session_destroy(sessions[1]);
    sessions[1] = NULL;
    pump(0.1);

    /* The router lets nobody in, and most routers do not lead from home to home. */
    way.open = false;
    CHECK(og_session_address(host, invitation, sizeof(invitation)));
    sessions[1] = join(invitation);
    CHECK(wait_until_playing(sessions[1]) && connected_to(sessions[1], (OgAddr){HOME, way.game}));
    close_all();
}

/* In the other home, another game has the same address as the host in the first one. */
static void test_same_address(void) {
    char invitation[1024];
    OgSession *host = sessions[0] = open_host(1, "Host", OG_ACCESS_INVITE);
    OgSession *other = sessions[2] = open_host(2, "Neighbor", OG_ACCESS_PUBLIC);
    open_way(host);
    write_home_address(host, other->socket, invitation, sizeof(invitation));
    sessions[1] = join(invitation);
    if (!sessions[1]) exit(1);

    /* The challenge temporarily selects the neighbor. Its reply on the
     * next tick must release that address. A timed batch can process both
     * packets before we see the intermediate state, so take one tick at a time. */
    bool held_neighbor = false;
    OgAddr neighbor = {HOME, og_udp_port(other->socket)};
    for (double end = og_time() + 30; !way.knocks && og_time() < end;) {
        pump(0);
        const Conn *c = server_connection(sessions[1]);
        if (c && c->addr_hold > 0 && og_addr_equal(c->addr, neighbor)) held_neighbor = true;
    }
    const Conn *c = server_connection(sessions[1]);
    CHECK(held_neighbor && way.knocks && c && c->addr_hold <= 0);
    CHECK(wait_until_playing(sessions[1]));
    CHECK(connected_to(sessions[1], host->config.outside));
    CHECK(sessions[1] && !memcmp(sessions[1]->world_id, host->world_id, 16));
    CHECK(host->world->member_count == 2 && other->world->member_count == 1);
    close_all();
}

static bool hears(OgSession *s, OgSocket *from, const void *data, size_t len) {
    uint64_t before = s->stats.packets_received;
    for (int i = 0; i < 2000 && s->stats.packets_received == before; i++) {
        if (i % 100 == 0) og_udp_send(from, (OgAddr){HOME, og_udp_port(s->socket)}, data, len);
        og_session_update(s, 0.001);
        og_sleep_ms(1);
    }
    return s->stats.packets_received != before;
}

/* A stranger cannot lead a connection elsewhere, not even with the right number. */
static void test_stranger(void) {
    char invitation[1024];
    OgSession *host = sessions[0] = open_host(1, "Host", OG_ACCESS_INVITE);
    OgSocket *home = og_udp_open(0, true, false), *stranger = og_udp_open(0, true, false);
    write_home_address(host, home, invitation, sizeof(invitation));
    OgSession *guest = sessions[1] = join(invitation);
    Conn *c = guest ? server_connection(guest) : NULL;
    if (!c || !home || !stranger) exit(1);
    uint8_t before[NET_PACKET], challenge[3 + 8 + 16] = {'O', 'G', 2};
    memcpy(before, c->hello, sizeof(before));
    for (int i = 0; i < 8; i++) challenge[3 + i] = (uint8_t)(c->local_id >> (8 * i));
    memset(challenge + 11, 7, 16);
    CHECK(hears(guest, stranger, challenge, sizeof(challenge)));
    CHECK(c->state == C_HELLO && c->addr_hold <= 0 && !memcmp(before, c->hello, sizeof(before)));
    CHECK(hears(guest, home, challenge, sizeof(challenge)));
    CHECK(c->state == C_HELLO && c->addr_hold > 0 && memcmp(before, c->hello, sizeof(before)));
    close_all();
    og_udp_close(home);
    og_udp_close(stranger);
}

static void test_text(void) {
    char text[1024];
    OgSession *host = sessions[0] = open_host(1, "Host", OG_ACCESS_INVITE);
    /* Without a way from the internet, older versions of the game can read the text. */
    CHECK(og_session_internet(host, NULL) == OG_ROUTER_OFF);
    CHECK(og_session_address(host, text, sizeof(text)) && !strncmp(text, "og1a:007f000001", 7));
    CHECK(strlen(text) == 5 + 2 * (1 + 6 + 32 + 16 + 64));
    size_t len = strlen(text);

    /* The router's address */
    RouterPlace place = {.local = 0x08080404u};
    host->router = router_open_at(4660, 0, &place);
    og_router_poll(host->router);
    OgAddr outside;
    CHECK(og_session_internet(host, &outside) == OG_ROUTER_OPEN && outside.ip == place.local && outside.port == 4660);
    CHECK(og_session_address(host, text, sizeof(text)) && !strncmp(text, "og1a:04", 7));
    CHECK(strlen(text) == len + 12 && !strncmp(text + 5 + 2 * (1 + 6 + 32 + 16), "040408083412", 12));

    /* An address that the player knows comes first. */
    host->config.outside = (OgAddr){0x01020304u, 5};
    CHECK(og_session_internet(host, &outside) == OG_ROUTER_OPEN && outside.port == 5);

    /* Nobody can change the address without the key of the host. */
    CHECK(og_session_address(host, text, sizeof(text)));
    text[5 + 2 * (1 + 6 + 32 + 16)] ^= 1;
    CHECK(!join(text));

    /* A later version may add something that this one cannot understand. */
    uint8_t data[1 + 6 + 32 + 16 + 6 + 64];
    CHECK(og_session_address(host, text, sizeof(text)) && strlen(text) == 5 + 2 * sizeof(data));
    CHECK(og_hex_decode(text + 5, data, sizeof(data)));
    data[0] |= 8;
    og_sign(&host->identity, "world-invitation", data, sizeof(data) - 64, data + sizeof(data) - 64);
    og_hex_encode(data, sizeof(data), text + 5);
    CHECK(!join(text));
    close_all();
}

static void test_search_stays_at_home(void) {
    static const uint8_t query[11] = {'O', 'D', 1};
    OgSession *host = sessions[0] = open_host(1, "Host", OG_ACCESS_PUBLIC);
    host->config.discovery = true;
    OgSocket *asker = og_udp_open(0, true, false);
    OgAddr from = {HOME, og_udp_port(asker)};
    /* This socket cannot send to the internet, but every attempt would cost bandwidth. */
    host->upload.rate = 0;
    host->upload.tokens = 100000;
    CHECK(discovery_receive(host, from, query, sizeof(query)));
    double left = host->upload.tokens;
    CHECK(left < 100000);
    discovery_receive(host, (OgAddr){0x08080808u, 53}, query, sizeof(query));
    CHECK(host->upload.tokens >= left);
    host->world->members[0].ip = 0x08080101u; /* a network at a university */
    discovery_receive(host, (OgAddr){0x08090808u, 53}, query, sizeof(query));
    CHECK(host->upload.tokens >= left);
    discovery_receive(host, (OgAddr){0x08080808u, 53}, query, sizeof(query));
    CHECK(host->upload.tokens < left);
    og_udp_close(asker);
    close_all();
}

int main(void) {
    test_from_another_home();
    test_at_home();
    test_same_address();
    test_stranger();
    test_text();
    test_search_stays_at_home();
    CHECK(!og_mem_stats().current);
    if (failures) fprintf(stderr, "%d failures\n", failures);
    return failures != 0;
}
