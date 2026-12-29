/* The host leaves, and players in several homes go on together. Each home has a router
 * that lets in only answers. The clock, the sockets, and chance are simulated, so that a
 * minute takes a moment and every run is the same. platform.cmake builds the network
 * code for this test with the functions below in place of those of the system. */
#include "../src/networking/internal.h"
#include "og/session_ext.h"

static int failures;
static char scene[128];
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s (%s)\n", __FILE__, __LINE__, #c, scene); failures++; } } while (0)

/* ---------- The internet ---------- */

#define STEP 0.01
#define AT_HOME 0.001      /* how long a packet travels */
#define OVER_THE_STREET 0.03
#define REMEMBERED 30.0    /* how long a router waits for an answer */

#define HOMES 3
#define EVERYBODY 0xffffffffu
#define HOME_NET 0xc0a80100u /* 192.168.1.x in every home, as in reality */
#define ROUTER (HOME_NET | 1u)
#define FIRST_HOME 0x0b000001u /* on the internet; the other homes follow */

typedef struct {
    OgAddr inside, remote;
    uint16_t outside;
    double used;
} Entry;

typedef struct {
    bool opens;     /* opens a port on request */
    bool scrambles; /* uses another port for everybody that a player speaks to */
    Entry entries[64];
    struct {
        OgAddr inside;
        uint16_t outside;
    } ports[8];
} Home;

typedef struct Packet {
    struct Packet *next;
    double at;
    OgAddr from, to;
    unsigned home;
    bool from_street;
    size_t len;
    uint8_t data[1500];
} Packet;

struct OgSocket {
    bool used;
    unsigned home;
    OgAddr addr;
    Packet *first;
};

typedef struct {
    const char *name;
    unsigned home;
    uint32_t ip;
    OgSession *session;
    OgIdentity id;
} Player;

static double now = 1000;
static uint64_t chance;
static unsigned lost; /* of 100 packets on the street */
static struct {
    unsigned homes;
    double until;
} broken; /* nothing gets to these homes or from them */
static struct {
    const Player *player;
    double until;
} deaf; /* this computer hears nothing */
static Home homes[HOMES];
static OgSocket sockets[32];
static Packet *flying;
static bool crashing; /* a program that crashes sends nothing any more */
static Player *here;  /* the computer whose program runs */

static void add_packet(Packet **list, const Packet *p) {
    Packet *copy = (Packet *)malloc(sizeof(*copy));
    if (!copy) exit(1);
    *copy = *p;
    while (*list && (*list)->at <= p->at) list = &(*list)->next;
    copy->next = *list;
    *list = copy;
}

static void send_packet(unsigned home, bool street, OgAddr from, OgAddr to, const void *data, size_t len) {
    Packet p;
    memset(&p, 0, sizeof(p));
    p.at = now + (street ? OVER_THE_STREET : AT_HOME);
    p.from = from;
    p.to = to;
    p.home = home;
    p.from_street = street;
    p.len = len;
    if (len > sizeof(p.data)) exit(1);
    memcpy(p.data, data, len);
    uint16_t dice;
    og_random(&dice, sizeof(dice));
    unsigned homes_involved = 1u << home | 1u << (from.ip - FIRST_HOME) % HOMES;
    if (!street || (dice % 100u >= lost && (now >= broken.until || !(broken.homes & homes_involved))))
        add_packet(&flying, &p);
}

/* Two players with the same port at home would need another one outside. This does not
 * happen here, or one day it would by chance. */
static uint16_t new_port(void) {
    static unsigned opened;
    return (uint16_t)(30000 + opened++ % 30000);
}

/* From which port of the router does a packet leave? The router expects answers there. */
static uint16_t way_out(Home *h, OgAddr inside, OgAddr remote) {
    Entry *oldest = h->entries;
    for (Entry *e = h->entries; e < h->entries + OG_ARRAY_LEN(h->entries); e++) {
        if (now - e->used < REMEMBERED && og_addr_equal(e->inside, inside) && og_addr_equal(e->remote, remote)) {
            e->used = now;
            return e->outside;
        }
        if (e->used < oldest->used) oldest = e;
    }
    uint16_t port = h->scrambles ? new_port() : inside.port;
    for (size_t i = 0; i < OG_ARRAY_LEN(h->ports); i++)
        if (h->ports[i].outside && og_addr_equal(h->ports[i].inside, inside)) port = h->ports[i].outside;
    *oldest = (Entry){inside, remote, port, now};
    return port;
}

static bool let_in(Home *h, OgAddr from, OgAddr *to) {
    for (Entry *e = h->entries; e < h->entries + OG_ARRAY_LEN(h->entries); e++)
        if (now - e->used < REMEMBERED && e->outside == to->port && og_addr_equal(e->remote, from)) {
            e->used = now;
            *to = e->inside;
            return true;
        }
    for (size_t i = 0; i < OG_ARRAY_LEN(h->ports); i++)
        if (h->ports[i].outside && h->ports[i].outside == to->port) {
            *to = h->ports[i].inside;
            way_out(h, *to, from);
            return true;
        }
    return false;
}

static void deliver(void) {
    while (flying && flying->at <= now) {
        Packet *p = flying;
        flying = p->next;
        if (!p->from_street || let_in(&homes[p->home], p->from, &p->to))
            for (OgSocket *s = sockets; s < sockets + OG_ARRAY_LEN(sockets); s++) {
                if (now < deaf.until && s->home == deaf.player->home && s->addr.ip == deaf.player->ip) continue;
                if (s->used && s->home == p->home && s->addr.port == p->to.port &&
                    (p->to.ip == s->addr.ip || p->to.ip == EVERYBODY)) add_packet(&s->first, p);
            }
        free(p);
    }
}

/* NAT-PMP: tell the address on the internet, or open a port. */
static void ask_router(const OgSocket *s, const uint8_t *q, size_t len) {
    Home *h = &homes[s->home];
    if (!h->opens || (len != 2 && len != 12)) return;
    uint32_t outside = FIRST_HOME + s->home, seconds = (uint32_t)now;
    uint8_t answer[16] = {0, (uint8_t)(q[1] | 128)};
    for (int i = 0; i < 4; i++) {
        answer[4 + i] = (uint8_t)(seconds >> (24 - 8 * i));
        answer[8 + i] = (uint8_t)(outside >> (24 - 8 * i));
    }
    if (len == 12) {
        OgAddr inside = {s->addr.ip, (uint16_t)(q[4] << 8 | q[5])};
        bool keep = q[8] || q[9] || q[10] || q[11];
        size_t slot = OG_ARRAY_LEN(h->ports);
        for (size_t i = OG_ARRAY_LEN(h->ports); i--;)
            if (!h->ports[i].outside || og_addr_equal(h->ports[i].inside, inside)) slot = i;
        if (slot == OG_ARRAY_LEN(h->ports)) exit(1);
        h->ports[slot].inside = inside;
        h->ports[slot].outside = keep ? (uint16_t)(q[6] << 8 | q[7]) : 0;
        memcpy(answer + 8, q + 4, 8);
    }
    send_packet(s->home, false, (OgAddr){ROUTER, 5351}, s->addr, answer, len == 12 ? 16 : 12);
}

/* ---------- In place of the system ---------- */

double og_time(void) { return now; }
uint64_t og_unix_time(void) { return 1800000000u + (uint64_t)now; }
uint32_t og_local_ip(void) { return here->ip; }
uint32_t og_gateway_ip(void) { return ROUTER; }

void og_sleep_ms(unsigned ms) {
    now += ms / 1000.0;
    deliver();
}

bool og_random(void *buf, size_t len) {
    uint8_t *out = (uint8_t *)buf;
    for (size_t i = 0; i < len; i++) {
        uint64_t x = chance += 0x9e3779b97f4a7c15u;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9u;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebu;
        out[i] = (uint8_t)((x ^ (x >> 31)) & 0xff);
    }
    return true;
}

OgSocket *og_udp_open(uint16_t port, bool loopback_only, bool shared) {
    (void)loopback_only; (void)shared;
    for (OgSocket *s = sockets; s < sockets + OG_ARRAY_LEN(sockets); s++) {
        if (s->used) continue;
        *s = (OgSocket){true, here->home, {here->ip, port ? port : new_port()}, NULL};
        return s;
    }
    return NULL;
}

void og_udp_close(OgSocket *s) {
    if (!s) return;
    while (s->first) {
        Packet *p = s->first;
        s->first = p->next;
        free(p);
    }
    s->used = false;
}

uint16_t og_udp_port(const OgSocket *s) { return s ? s->addr.port : 0; }

bool og_udp_send(OgSocket *s, OgAddr to, const void *data, size_t len) {
    if (crashing) return true;
    if (to.ip == ROUTER && to.port == 5351) ask_router(s, (const uint8_t *)data, len);
    else if (to.ip == EVERYBODY || (to.ip & 0xffffff00u) == HOME_NET)
        send_packet(s->home, false, s->addr, to, data, len);
    else if (to.ip - FIRST_HOME < HOMES && to.ip - FIRST_HOME != s->home) {
        /* Few routers lead back into the same home. */
        OgAddr from = {FIRST_HOME + s->home, way_out(&homes[s->home], s->addr, to)};
        send_packet(to.ip - FIRST_HOME, true, from, to, data, len);
    }
    return true;
}

int og_udp_recv(OgSocket *s, OgAddr *from, void *data, size_t cap) {
    Packet *p = s->first;
    if (!p) return 0;
    s->first = p->next;
    int len = p->len <= cap ? (int)p->len : -1;
    if (len > 0) memcpy(data, p->data, p->len);
    *from = p->from;
    free(p);
    return len;
}

OgTcp *og_tcp_open(OgAddr to) {
    (void)to;
    return NULL;
}

/* ---------- Players ---------- */

enum { HOST = 1, BROTHER = 2, SISTER = 4, FRIEND = 8, PARTNER = 16, THIRD = 32, PLAYERS = 6, KEYS = 8 };

static Player players[PLAYERS] = {
    {.name = "Host", .home = 0, .ip = HOME_NET | 10}, {.name = "Brother", .home = 0, .ip = HOME_NET | 11},
    {.name = "Sister", .home = 0, .ip = HOME_NET | 12}, {.name = "Friend", .home = 1, .ip = HOME_NET | 10},
    {.name = "Partner", .home = 1, .ip = HOME_NET | 11}, {.name = "Third", .home = 2, .ip = HOME_NET | 10}
};
static OgIdentity order[KEYS]; /* of equals, the one with the lowest key takes over */
static unsigned joined;

static Player *player(unsigned who) {
    for (unsigned i = 0; i < PLAYERS; i++) if (who == 1u << i) return &players[i];
    exit(1);
}

static void run(double seconds) {
    for (double end = now + seconds; now < end;) {
        now += STEP;
        deliver();
        for (here = players; here < players + PLAYERS; here++)
            if (here->session) og_session_update(here->session, STEP);
        here = NULL;
    }
}

static OgSessionConfig config(void) {
    static OgSessionCompat dev;
    if (!dev.network.name[0]) {
        og_network_init(&dev.network, "opengame", NULL);
        og_release_local(&dev.release);
    }
    OgSessionConfig c;
    og_session_config_defaults(&c);
    c.port = 0;
    c.discovery = false;
    c.internet = true;
    c.compat = &dev;
    return c;
}

static void host(const OgWorld *world) {
    OgSessionConfig c = config();
    here = player(HOST);
    here->session = og_session_create(world, NULL, &here->id, &c);
    if (!here->session || !og_session_host(here->session, OG_DEFAULT_PORT)) exit(1);
    run(1);
}

static void invite(uint8_t role, char *text, size_t cap) {
    here = player(HOST);
    CHECK(og_session_internet(here->session, NULL) == OG_ROUTER_OPEN);
    CHECK(og_session_invite_ex(here->session, role, 3000, NULL, 9, text, cap));
}

static void join(unsigned who, const char *invitation) {
    OgSessionConfig c = config();
    here = player(who);
    here->id = order[joined++];
    og_copy(here->id.name, sizeof(here->id.name), here->name);
    here->session = og_session_join(invitation, &here->id, NULL, &c);
    if (!here->session) exit(1);
    run(1);
}

static void break_line(unsigned which, double seconds) {
    broken.homes = which;
    broken.until = now + seconds;
}

static void leave(unsigned who, bool crash) {
    here = player(who);
    crashing = crash;
    og_session_destroy(here->session);
    here->session = NULL;
    crashing = false;
}

static void begin(const char *name, bool crash) {
    for (unsigned i = 0; i < PLAYERS; i++) if (players[i].session) leave(1u << i, true);
    while (flying) {
        Packet *p = flying;
        flying = p->next;
        free(p);
    }
    memset(homes, 0, sizeof(homes));
    homes[0].opens = true;
    joined = 0;
    now += 1000;
    snprintf(scene, sizeof(scene), "%s, the host %s%s", name, crash ? "crashes" : "leaves",
             lost ? ", a bad line" : "");

    here = player(HOST);
    here->id = order[KEYS - 1];
    og_copy(here->id.name, sizeof(here->id.name), here->name);
    OgWorld *w = (OgWorld *)og_alloc(sizeof(*w));
    if (!w || !og_world_init(w, "Homes", 4711, &here->id)) exit(1);
    w->access = OG_ACCESS_INVITE;
    host(w);
    og_world_free(w);
    og_free(w);
}

/* All of them play in one world and see each other, and one of them hosts it. */
static bool together(unsigned who) {
    unsigned hosts = 0, count = 0;
    uint64_t epoch = 0;
    for (unsigned i = 0; i < PLAYERS; i++) count += who >> i & 1;
    for (unsigned i = 0; i < PLAYERS; i++) {
        if (!(who >> i & 1)) continue;
        OgSessionStats st;
        OgPlayerView views[OG_MAX_MEMBERS];
        og_session_stats(players[i].session, &st);
        unsigned online = 0;
        for (size_t n = og_session_players(players[i].session, views, OG_ARRAY_LEN(views)); n--;)
            online += views[n].online;
        if (!st.ready || !st.writable || online != count || (epoch && st.epoch != epoch)) return false;
        epoch = st.epoch;
        hosts += st.coordinator;
    }
    return hosts == 1;
}

/* The others notice a crash only after four seconds, and perhaps two of them host at first. */
static double time_for(bool crash) { return crash ? 10 : 1; }

/* Are they together within this time, and do they stay so? On a bad line, some need longer. */
static bool wait_for(unsigned who, double limit) {
    double start = now;
    if (lost) limit = 30;
    while (now - start < limit) {
        if (!together(who)) {
            run(STEP);
            continue;
        }
        printf("%s: %.2f s\n", scene, now - start);
        run(12);
        if (together(who)) return true;
    }
    printf("%s: not together\n", scene);
    for (unsigned i = 0; i < PLAYERS; i++) {
        if (!players[i].session) continue;
        OgSessionStats st;
        OgPlayerView views[OG_MAX_MEMBERS];
        og_session_stats(players[i].session, &st);
        printf("  %s %s in epoch %u with", players[i].name, st.coordinator ? "hosts" : "is", (unsigned)st.epoch);
        for (size_t n = og_session_players(players[i].session, views, OG_ARRAY_LEN(views)); n--;)
            if (views[n].online) printf(" %s", views[n].name);
        printf(": %s\n", og_session_status(players[i].session));
    }
    return false;
}

/* ---------- Scenes ---------- */

typedef struct {
    const char *name;
    unsigned guests[4]; /* the first one takes over */
    unsigned visitors;
    unsigned opens, scrambles; /* homes */
    bool apart; /* only a relay can help */
} Scene;

static void play_scene(const Scene *x, bool crash) {
    unsigned guests = 0;
    begin(x->name, crash);
    for (unsigned h = 1; h < HOMES; h++) {
        homes[h].opens = x->opens >> h & 1;
        homes[h].scrambles = x->scrambles >> h & 1;
    }
    for (int i = 0; i < 4 && x->guests[i]; i++) {
        char text[1024];
        invite(x->visitors & x->guests[i] ? OG_ROLE_VISITOR : OG_ROLE_MEMBER, text, sizeof(text));
        join(x->guests[i], text);
        guests |= x->guests[i];
    }
    CHECK(wait_for(HOST | guests, 2));
    if (!crash) break_line(1 | 2 | 4, 0.02); /* the first goodbye gets lost */
    leave(HOST, crash);
    CHECK(wait_for(guests, time_for(crash)) != x->apart);
}

static void join_as_member(unsigned who) {
    char text[1024];
    invite(OG_ROLE_MEMBER, text, sizeof(text));
    join(who, text);
}

static void test_one_after_the_other(bool crash) {
    static const unsigned hosts[] = {HOST, FRIEND, BROTHER, SISTER};
    unsigned left = HOST | FRIEND | BROTHER | SISTER | THIRD;
    begin("one after the other", crash);
    for (size_t i = 1; i < OG_ARRAY_LEN(hosts); i++) join_as_member(hosts[i]);
    join_as_member(THIRD);
    CHECK(wait_for(left, 2));
    for (size_t i = 0; i < OG_ARRAY_LEN(hosts) - 1; i++) {
        leave(hosts[i], crash);
        left &= ~hosts[i];
        CHECK(wait_for(left, time_for(crash)));
    }
}

/* The next host does not hear the goodbye and sends the others back. Perhaps it then
 * disappears as well. */
static void test_unheard_goodbye(bool stays) {
    begin(stays ? "an unheard goodbye" : "an unheard goodbye and two crashes", false);
    join_as_member(FRIEND);
    join_as_member(BROTHER);
    join_as_member(THIRD);
    CHECK(wait_for(HOST | FRIEND | BROTHER | THIRD, 2));
    break_line(2, 0.5);
    leave(HOST, false);
    run(3);
    if (!stays) leave(FRIEND, true);
    CHECK(wait_for((stays ? FRIEND : 0) | BROTHER | THIRD, 10));
}

/* One of two players in another home loses the connection while the host leaves. Then both
 * of them host, and their router does not lead from one to the other. */
static void test_two_hosts_in_one_home(void) {
    begin("two hosts in one home", false);
    join_as_member(FRIEND);
    join_as_member(PARTNER);
    CHECK(wait_for(HOST | FRIEND | PARTNER, 2));
    deaf.player = player(PARTNER);
    deaf.until = now + 10;
    leave(HOST, false);
    run(10);
    CHECK(lost || (together(FRIEND) && together(PARTNER)));
    CHECK(wait_for(FRIEND | PARTNER, 10));
}

/* The host leaves while its home is cut off. Afterwards, there are two hosts, and their
 * routers have forgotten each other. */
static void test_broken_line(void) {
    begin("a broken line", false);
    join_as_member(FRIEND);
    join_as_member(BROTHER);
    join_as_member(THIRD);
    CHECK(wait_for(HOST | FRIEND | BROTHER | THIRD, 2));
    break_line(1, 60);
    leave(HOST, false);
    run(60);
    CHECK(together(FRIEND | THIRD) && together(BROTHER));
    CHECK(wait_for(FRIEND | BROTHER | THIRD, 10));
}

/* Everybody has already voted for somebody who then did not take over. */
static void test_wasted_votes(void) {
    begin("wasted votes", true);
    join_as_member(FRIEND);
    join_as_member(BROTHER);
    join_as_member(THIRD);
    CHECK(wait_for(HOST | FRIEND | BROTHER | THIRD, 2));
    leave(HOST, true);
    for (unsigned i = 1; i < PLAYERS; i++) {
        OgSession *s = players[i].session;
        if (!s) continue;
        s->voted_epoch = s->world->epoch + 1;
        memcpy(s->voted_for, order[KEYS - 1].public_key, 32);
    }
    CHECK(wait_for(FRIEND | BROTHER | THIRD, 10));
}

static bool turned_away(unsigned who, const char *invitation, const char *reason) {
    bool right = false;
    join(who, invitation);
    for (int i = 0; i < 10 && !right; i++) {
        right = !strcmp(og_session_status(player(who)->session), reason);
        run(1);
    }
    leave(who, true);
    return right;
}

/* The host returns to the others. Then an old invitation leads through this host to the
 * new one, but only those who have it. */
static void test_return(unsigned next, unsigned others, bool open, bool crash) {
    unsigned all = next | THIRD;
    begin(others > 1 ? "return after two hosts" : next == BROTHER ? "return to the brother" : "return", crash);
    homes[1].opens = homes[2].opens = open;
    char invitation[1024], address[1024];
    invite(OG_ROLE_MEMBER, invitation, sizeof(invitation));
    CHECK(og_session_address(player(HOST)->session, address, sizeof(address)));
    join(next, invitation);
    join(THIRD, invitation);
    CHECK(wait_for(HOST | all, 2));
    OgWorld *w = og_world_new();
    if (!w || !og_world_copy(w, og_session_world(player(HOST)->session))) exit(1);
    leave(HOST, crash);
    CHECK(wait_for(all, time_for(crash)));
    if (others > 1) {
        leave(next, crash);
        all = THIRD;
        CHECK(wait_for(all, time_for(crash)));
    }
    run(100);
    host(w);
    og_world_delete(w);
    CHECK(wait_for(HOST | all, 2));
    if (!open) return;
    join(SISTER, invitation);
    CHECK(wait_for(HOST | all | SISTER, 2));
    CHECK(turned_away(PARTNER, address, "This node is not the world coordinator"));
    OgInvite *v = &og_session_world(player(HOST)->session)->invites[0];
    v->revoked = true;
    CHECK(turned_away(PARTNER, invitation, "Connection rejected by host"));
    v->revoked = false;
    join(PARTNER, invitation);
    CHECK(wait_for(HOST | all | SISTER | PARTNER, 2));
}

/* The argument starts another chain of chance. */
int main(int argc, char **argv) {
    static const Scene scenes[] = {
        {"two other homes", {FRIEND, THIRD}, 0, 0, 0, false},
        {"one at home, one elsewhere", {BROTHER, FRIEND}, 0, 0, 0, false},
        {"one elsewhere, one at home", {FRIEND, BROTHER}, 0, 0, 0, false},
        {"three homes", {BROTHER, FRIEND, THIRD}, 0, 0, 0, false},
        {"two in another home", {FRIEND, PARTNER}, 0, 0, 0, false},
        {"visitors elsewhere", {FRIEND, THIRD}, THIRD, 0, 0, false},
        {"visitors at home and elsewhere", {BROTHER, FRIEND, THIRD}, FRIEND | THIRD, 0, 0, false},
        {"visitors in the home of the next host", {FRIEND, PARTNER, THIRD}, PARTNER | THIRD, 0, 0, false},
        {"one router scrambles ports", {FRIEND, THIRD}, 0, 0, 4, true},
        {"one router scrambles ports, but the next host opens one", {FRIEND, THIRD}, 0, 2, 4, false},
        {"both routers scramble ports", {FRIEND, THIRD}, 0, 0, 6, true},
        {"both routers scramble ports, but open them", {FRIEND, THIRD}, 0, 6, 6, false}
    };
    if (argc > 1) chance = strtoull(argv[1], NULL, 10) << 32;
    for (unsigned i = 0; i < KEYS; i++) {
        uint8_t seed[32] = {(uint8_t)i, 78};
        og_identity_from_seed(&order[i], seed, "Player");
        for (unsigned j = i; j && memcmp(order[j].public_key, order[j - 1].public_key, 32) < 0; j--) {
            OgIdentity x = order[j];
            order[j] = order[j - 1];
            order[j - 1] = x;
        }
    }
    for (int round = 0; round < 4; round++) {
        bool crash = round & 1;
        lost = round < 2 ? 0 : 5;
        for (size_t i = 0; i < OG_ARRAY_LEN(scenes); i++) {
            /* On a bad line, another one may take over, whose router lets nobody in. */
            if (!lost || !scenes[i].scrambles) play_scene(&scenes[i], crash);
        }
        test_one_after_the_other(crash);
        for (int open = 0; open < 2; open++) {
            test_return(FRIEND, 1, open, crash);
            test_return(FRIEND, 2, open, crash);
            test_return(BROTHER, 1, open, crash);
        }
        if (crash) test_wasted_votes();
        else {
            test_unheard_goodbye(true);
            test_unheard_goodbye(false);
            test_two_hosts_in_one_home();
            test_broken_line();
        }
    }
    begin("the end", true);
    leave(HOST, true);
    if (failures) fprintf(stderr, "%d failures\n", failures);
    return failures ? 1 : 0;
}
