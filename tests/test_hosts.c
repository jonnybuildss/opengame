/* Who keeps a world when two players say that they run it? Connections break and
 * laptops sleep, so two honest versions can meet. A modified game can also claim
 * to run a world at any time.
 *
 * Each scene has its own players and runs in its own thread, because the scenes
 * mostly wait for real timeouts. To run a single one: test_hosts NAME
 */
#include "../src/networking/internal.h"
#include "og/relay.h"
#include "og/session_ext.h"

static _Thread_local int failures, checks;
static _Thread_local const char *scene_name;

#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s (%s)\n", __FILE__, __LINE__, #x, scene_name); } } while (0)

#define LOOPBACK 0x7f000001u
enum { OWNER, ANN, BEN, CAT, PLAYERS };
static const char *const names[] = {"Owner", "Ann", "Ben", "Cat"};

typedef struct {
    OgIdentity id[PLAYERS];
    OgSession *s[PLAYERS];
    OgWorld *start;
    char folder[128];
    /* The players reach each other only through these ports, so a player can be
     * cut off, and keeps the same address after a restart. */
    OgSocket *port[PLAYERS];
    /* With a relay, each player has an own line to it instead. */
    OgRelay *relay;
    OgSocket *line[PLAYERS];
    int entry[PLAYERS];
    int side[PLAYERS];
    bool hidden[PLAYERS]; /* the owner cannot reach this player */
    bool asleep[PLAYERS], walks[PLAYERS];
    bool server;          /* nobody plays at the owner's computer */
    double updated[PLAYERS], walked;
    int steps;
} Town;

/* ---------- Players and their network ---------- */

static OgAddr home(const Town *t, int i) {
    return (OgAddr){LOOPBACK, og_udp_port(t->s[i]->socket)};
}

static void carry_packets(Town *t) {
    for (int to = 0; to < PLAYERS; to++) {
        uint8_t data[NET_PACKET];
        OgAddr source;
        int n;
        while (t->port[to] && (n = og_udp_recv(t->port[to], &source, data, sizeof(data))) > 0) {
            int from = -1;
            for (int i = 0; i < PLAYERS; i++)
                if (t->s[i] && t->s[i]->socket && og_udp_port(t->s[i]->socket) == source.port) from = i;
            if (from >= 0 && t->relay) {
                t->entry[from] = to;
                if (!t->side[from])
                    og_udp_send(t->line[from], (OgAddr){LOOPBACK, og_relay_port(t->relay)}, data, (size_t)n);
                continue;
            }
            if (from < 0 || !t->s[to] || !t->s[to]->socket || t->side[from] != t->side[to]) continue;
            if (t->hidden[to] && from == OWNER) continue;
            og_udp_send(t->port[from], home(t, to), data, (size_t)n);
        }
        while (t->line[to] && (n = og_udp_recv(t->line[to], &source, data, sizeof(data))) > 0)
            if (t->s[to] && t->s[to]->socket && !t->side[to])
                og_udp_send(t->port[t->entry[to]], home(t, to), data, (size_t)n);
    }
    if (t->relay) og_relay_poll(t->relay);
}

/* A host tells the others its own port. Replace it with the one they can reach. */
static void publish_address(Town *t, int i) {
    OgSession *s = t->s[i];
    if (!s->coordinator || !s->hosting || !s->socket || t->relay) return;
    int me = local_index(s);
    uint16_t port = og_udp_port(t->port[i]);
    if (me < 0 || s->world->members[me].port == port) return;
    s->world->members[me].port = port;
    commit_world(s, (const uint8_t *)"address", 7);
}

static void walk(Town *t, int i) {
    OgSession *s = t->s[i];
    int me = s->ready ? local_index(s) : -1;
    if (me < 0) return;
    OgMember *m = &s->world->members[me];
    OgVec3 p = {m->x, m->y, m->z + (t->steps % 8 < 4 ? 0.2 : -0.2)};
    og_session_move(s, p, m->yaw, m->pitch);
}

static void pump(Town *t, double seconds) {
    double end = og_time() + seconds;
    do {
        double now = og_time();
        bool step = now - t->walked >= 0.1;
        if (step) { t->walked = now; t->steps++; }
        for (int i = 0; i < PLAYERS; i++) {
            if (!t->s[i] || t->asleep[i]) continue;
            if (step && t->walks[i]) walk(t, i);
            og_session_update(t->s[i], now - t->updated[i]);
            t->updated[i] = now;
            publish_address(t, i);
        }
        carry_packets(t);
        og_sleep_ms(2);
    } while (og_time() < end);
}

static OgSessionConfig config(const Town *t, int i) {
    static _Thread_local OgSessionCompat dev;
    og_network_init(&dev.network, "opengame", NULL);
    og_release_local(&dev.release);
    OgSessionConfig c;
    og_session_config_defaults(&c);
    c.port = 0;
    c.loopback_only = true;
    c.discovery = false;
    c.compat = &dev;
    c.unattended = t->server && i == OWNER;
    c.use_relay = t->relay != NULL;
    c.relay = (OgAddr){LOOPBACK, og_udp_port(t->port[i])};
    return c;
}

static void folder_of(const Town *t, int i, char out[160]) {
    if (!og_path(out, 160, t->folder, names[i])) exit(1);
}

/* Open a world alone, as after choosing it in the menu, and host it. */
static void host(Town *t, int i, const OgWorld *w, bool saved) {
    char dir[160];
    folder_of(t, i, dir);
    OgPersistence *p = NULL;
    OgWorld *copy = og_world_new();
    if (saved) {
        p = w ? og_persistence_create(dir, w, 0) : og_persistence_open(dir, copy, 0);
        CHECK(p != NULL);
        if (!p) exit(1);
    }
    OgSessionConfig c = config(t, i);
    t->s[i] = og_session_create(w ? w : copy, p, &t->id[i], &c);
    og_world_delete(copy);
    CHECK(t->s[i] != NULL);
    if (!t->s[i]) exit(1);
    t->updated[i] = og_time();
    CHECK(og_session_host(t->s[i], 0));
    publish_address(t, i);
}

static bool ready(const Town *t, int i) {
    return t->s[i] && t->s[i]->ready && !t->s[i]->election;
}

static bool plays_with(const Town *t, int i, int runs) {
    const Conn *c = ready(t, i) && !t->s[i]->coordinator ? server_connection(t->s[i]) : NULL;
    return c && c->state == C_ESTABLISHED && c->admitted && same_key(c->key, t->id[runs].public_key);
}

static void join(Town *t, int i, int via, bool store) {
    char address[512], dir[160];
    if (t->relay) CHECK(og_session_invite(t->s[via], OG_ROLE_MEMBER, 60, address, sizeof(address)));
    else og_addr_format((OgAddr){LOOPBACK, og_udp_port(t->port[via])}, address, sizeof(address));
    folder_of(t, i, dir);
    OgSessionConfig c = config(t, i);
    t->s[i] = og_session_join(address, &t->id[i], store ? dir : NULL, &c);
    CHECK(t->s[i] != NULL);
    if (!t->s[i]) exit(1);
    t->updated[i] = og_time();
    if (store) {
        OgContribution share = *og_session_contribution(t->s[i]);
        share.contribute_storage = true;
        og_session_set_contribution(t->s[i], &share);
    }
    for (double end = og_time() + 5; og_time() < end && !ready(t, i);) pump(t, 0.01);
    CHECK(ready(t, i));
}

static void leave(Town *t, int i) {
    og_session_destroy(t->s[i]);
    t->s[i] = NULL;
}

static void crash(Town *t, int i) {
    net_close(t->s[i]);
    leave(t, i);
}

static void open_town(Town *t, int guests, bool saved) {
    snprintf(t->folder, sizeof(t->folder), "hosts-%s", scene_name);
    for (int i = 0; i < PLAYERS; i++) {
        uint8_t seed[32] = {(uint8_t)(i + 1), 77};
        if (!og_identity_from_seed(&t->id[i], seed, names[i])) exit(1);
        t->port[i] = og_udp_open(0, true, false);
        CHECK(t->port[i] != NULL);
        if (!t->port[i]) exit(1);
        if (t->relay) t->line[i] = og_udp_open(0, true, false);
        char dir[160];
        folder_of(t, i, dir);
        og_persistence_delete(dir);
    }
    t->start = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    if (!t->start || !og_world_init(t->start, "Test world", 98765, &t->id[OWNER])) exit(1);
    t->start->access = OG_ACCESS_PUBLIC;
    host(t, OWNER, t->start, saved);
    for (int i = 1; i <= guests; i++) join(t, i, OWNER, false);
    pump(t, 2.5); /* the owner has stopped looking for another host */
}

static void close_town(Town *t) {
    for (int i = 0; i < PLAYERS; i++) {
        char dir[160];
        if (t->s[i]) leave(t, i);
        og_udp_close(t->port[i]);
        if (t->line[i]) og_udp_close(t->line[i]);
        folder_of(t, i, dir);
        og_persistence_delete(dir);
    }
    og_world_delete(t->start);
    if (t->relay) og_relay_close(t->relay);
}

/* ---------- What the players do and see ---------- */

/* Something worth keeping: block number n. */
static const int spots[][3] = {{13, 8, 18}, {11, 8, 18}, {13, 8, 19}, {11, 8, 19}};

static bool sees(const Town *t, int i, int n) {
    const OgEdit *e = og_world_edit(t->s[i]->world, OG_EDIT_BLOCK, spots[n][0], spots[n][1], spots[n][2]);
    return e && e->value == OG_MAT_WOOD;
}

static void build(Town *t, int i, int n) {
    OgAction a;
    memset(&a, 0, sizeof(a));
    a.type = OG_ACT_PLACE;
    a.x = spots[n][0]; a.y = spots[n][1]; a.z = spots[n][2];
    a.material = OG_MAT_WOOD;
    CHECK(og_session_action(t->s[i], &a));
    for (double end = og_time() + 3; og_time() < end && !sees(t, i, n);) pump(t, 0.01);
    CHECK(sees(t, i, n));
    pump(t, 0.3); /* the others learn about it */
}

/* Wait until one player runs the world and everybody else plays in it. */
static int settle(Town *t, double patience) {
    int runs = -1;
    for (double end = og_time() + patience; og_time() < end; pump(t, 0.05)) {
        int hosts = 0;
        for (int i = 0; i < PLAYERS; i++)
            if (t->s[i] && !t->asleep[i] && t->s[i]->coordinator && !t->s[i]->election) { hosts++; runs = i; }
        if (hosts != 1) continue;
        const OgWorld *w = t->s[runs]->world;
        bool together = true;
        for (int i = 0; i < PLAYERS; i++) {
            if (!t->s[i] || t->asleep[i] || i == runs) continue;
            if (!plays_with(t, i, runs) ||
                t->s[i]->world->epoch != w->epoch || t->s[i]->world->sequence != w->sequence ||
                memcmp(t->s[i]->world->head, w->head, 32)) together = false;
        }
        if (together) return runs;
    }
    for (int i = 0; i < PLAYERS; i++)
        if (t->s[i]) fprintf(stderr, "  %s: %s, %s runs the world, epoch %llu, change %llu, \"%s\"\n",
                             scene_name, names[i], t->s[i]->coordinator ? "also" : "not",
                             (unsigned long long)t->s[i]->world->epoch,
                             (unsigned long long)t->s[i]->world->sequence, og_session_status(t->s[i]));
    return -1;
}

static bool all_see(const Town *t, int n) {
    for (int i = 0; i < PLAYERS; i++)
        if (t->s[i] && !sees(t, i, n)) return false;
    return true;
}

/* Can player i still restore a version with block n and with the owner's money? */
typedef struct { const char *dir; int n; bool found; } Copies;

static bool look_at_copy(void *user, const char *name, bool is_dir) {
    Copies *c = (Copies *)user;
    char path[300];
    if (is_dir || strncmp(name, "og-conflict-", 12) || !og_path(path, sizeof(path), c->dir, name)) return true;
    OgWorld *w = og_world_new();
    if (w && og_world_import(w, path) && og_world_validate(w)) {
        const OgEdit *e = og_world_edit(w, OG_EDIT_BLOCK, spots[c->n][0], spots[c->n][1], spots[c->n][2]);
        if (e && e->value == OG_MAT_WOOD && w->members[0].life.cash > 0) c->found = true;
    }
    og_world_delete(w);
    return true;
}

static bool kept(const Town *t, int i, int n) {
    char dir[160];
    folder_of(t, i, dir);
    Copies c = {dir, n, false};
    og_list_dir(dir, look_at_copy, &c);
    return c.found;
}

/* Do not wait for real minutes. */
static void minutes_pass(Town *t, int i) {
    t->s[i]->alone_since -= 120;
    t->s[i]->alone_until -= 120;
    for (int j = 0; j < OG_MAX_MEMBERS; j++) t->s[i]->players[j].answered -= 120;
}

/* What a player says about their version, as if it had just arrived. */
static void say(Town *t, int to, int from, bool runs, uint64_t epoch, uint64_t sequence) {
    Conn c;
    memset(&c, 0, sizeof(c));
    memcpy(c.key, t->id[from].public_key, 32);
    OgWriter w;
    og_writer_init(&w, 64);
    og_put_u64(&w, epoch);
    og_put_u64(&w, sequence);
    og_put(&w, t->s[to]->world->head, 32);
    og_put_u8(&w, runs);
    og_put_u8(&w, 1);
    OgReader r = og_reader(w.data, w.len);
    authority_receive(t->s[to], &c, M_PEER_STATUS, &r);
    og_writer_free(&w);
}

/* An owner who lost all guests at once and judges claims only in decide(). */
static OgSession *lonely_owner(Town *t, int guests) {
    open_town(t, guests, false);
    OgSession *s = t->s[OWNER];
    t->walks[OWNER] = true;
    for (int i = 1; i <= guests; i++) crash(t, i);
    for (double end = og_time() + 10; og_time() < end && (!s->alone || s->probing);) pump(t, 0.05);
    CHECK(s->alone && !s->probing);
    s->last_partition_probe = og_time() + 1000;
    return s;
}

static void stand_still(Town *t, int i) {
    OgSession *s = t->s[i];
    const OgMember *m = &s->world->members[local_index(s)];
    t->walks[i] = false;
    s->alone_position = (OgVec3){m->x, m->y, m->z};
    s->alone_played = false;
}

static void decide(Town *t) {
    t->s[OWNER]->probing = true;
    t->s[OWNER]->probe_until = 0;
    pump(t, 0.02);
}

/* ---------- Honest players ---------- */

/* A guest wakes up before the computer is online again and goes on alone. This
 * outdated copy must not replace the world that the others kept playing in. */
static void guest_slept(Town *t) {
    open_town(t, 2, false);
    t->asleep[ANN] = true;
    pump(t, 6);
    build(t, OWNER, 0);
    build(t, BEN, 1);
    t->side[ANN] = 1;
    t->asleep[ANN] = false;
    t->walks[ANN] = true;
    pump(t, 8);
    CHECK(t->s[ANN]->coordinator);
    t->side[ANN] = 0;
    CHECK(settle(t, 20) == OWNER);
    CHECK(all_see(t, 0) && all_see(t, 1));
}

/* The same happens to the owner while one of the guests runs the world. */
static void owner_slept_as_a_guest(Town *t) {
    open_town(t, 2, false);
    leave(t, OWNER);
    int runs = settle(t, 15);
    CHECK(runs > OWNER);
    join(t, OWNER, runs, false);
    pump(t, 1);
    t->asleep[OWNER] = true;
    pump(t, 6);
    build(t, ANN, 0);
    build(t, BEN, 1);
    t->side[OWNER] = 1;
    t->asleep[OWNER] = false;
    t->walks[OWNER] = true;
    pump(t, 8);
    CHECK(t->s[OWNER]->coordinator);
    t->side[OWNER] = 0;
    CHECK(settle(t, 20) == runs);
    CHECK(all_see(t, 0) && all_see(t, 1));
}

/* The others went on while the owner's computer slept. */
static void host_slept(Town *t) {
    open_town(t, 2, true);
    t->asleep[OWNER] = true;
    int runs = settle(t, 15);
    CHECK(runs > OWNER);
    build(t, ANN, 0);
    build(t, BEN, 1);
    t->asleep[OWNER] = false;
    t->walks[OWNER] = true;
    pump(t, 1);
    CHECK(settle(t, 20) == runs);
    CHECK(all_see(t, 0) && all_see(t, 1));
}

static void host_slept_with_one_guest(Town *t) {
    open_town(t, 1, true);
    t->asleep[OWNER] = true;
    CHECK(settle(t, 15) == ANN);
    build(t, ANN, 0);
    t->asleep[OWNER] = false;
    t->walks[OWNER] = true;
    pump(t, 1);
    CHECK(settle(t, 20) >= 0);
    CHECK(all_see(t, 0));
}

/* The owner's game crashed. Now the owner opens the saved world again. */
static void host_restarted(Town *t) {
    open_town(t, 2, true);
    build(t, OWNER, 0);
    crash(t, OWNER);
    int runs = settle(t, 15);
    CHECK(runs > OWNER);
    build(t, BEN, 1);
    host(t, OWNER, NULL, true);
    t->walks[OWNER] = true;
    CHECK(settle(t, 20) == runs);
    CHECK(all_see(t, 0) && all_see(t, 1));
}

/* The owner's copy was last saved while Ann ran the world, and she still does. */
static void owner_opened_a_copy(Town *t) {
    open_town(t, 2, false);
    leave(t, OWNER);
    int runs = settle(t, 15);
    CHECK(runs > OWNER);
    join(t, OWNER, runs, true);
    build(t, OWNER, 0);
    leave(t, OWNER);
    build(t, runs, 1);
    host(t, OWNER, NULL, true);
    CHECK(settle(t, 20) == runs);
    CHECK(all_see(t, 0) && all_see(t, 1));
}

/* The same with nobody else in Ann's version. Opening the copy counts up its number,
 * but that does not make it newer. */
static void owner_opened_a_copy_and_meets_one_player(Town *t) {
    open_town(t, 1, false);
    leave(t, OWNER);
    CHECK(settle(t, 15) == ANN);
    join(t, OWNER, ANN, true);
    pump(t, 1);
    leave(t, OWNER);
    t->walks[ANN] = true;
    build(t, ANN, 1);
    host(t, OWNER, NULL, true);
    CHECK(settle(t, 30) == ANN);
    CHECK(all_see(t, 1));
}

/* The owner played alone, without a network, for longer than a host looks for
 * others. Only the players themselves can say that they went on together. */
static void owner_meets_a_group(Town *t) {
    open_town(t, 2, true);
    leave(t, OWNER);
    int runs = settle(t, 15);
    CHECK(runs > OWNER);
    build(t, ANN, 0);
    build(t, BEN, 1);
    t->side[OWNER] = 1;
    host(t, OWNER, NULL, true);
    t->walks[OWNER] = true;
    pump(t, 1);
    build(t, OWNER, 2);
    minutes_pass(t, OWNER);
    t->side[OWNER] = 0;
    CHECK(settle(t, 30) == runs);
    CHECK(all_see(t, 0) && all_see(t, 1));
    CHECK(kept(t, OWNER, 2));
}

/* The same, but the owner cannot reach one of them. Both sides count two players
 * against one. They must not insist forever. */
static void owner_meets_half_a_group(Town *t) {
    open_town(t, 2, true);
    leave(t, OWNER);
    int runs = settle(t, 15), other = runs == ANN ? BEN : ANN;
    CHECK(runs > OWNER);
    build(t, ANN, 0);
    t->side[OWNER] = 1;
    t->hidden[other] = true;
    host(t, OWNER, NULL, true);
    t->walks[OWNER] = true;
    pump(t, 1);
    minutes_pass(t, OWNER);
    t->side[OWNER] = 0;
    const OgSession *a = t->s[OWNER], *b = t->s[runs];
    for (double end = og_time() + 30; og_time() < end && !(a->players[runs].claims && b->players[0].claims);)
        pump(t, 0.05);
    CHECK(a->coordinator && b->coordinator);
    minutes_pass(t, OWNER);
    minutes_pass(t, runs);
    for (double end = og_time() + 30; og_time() < end && b->coordinator;) pump(t, 0.05);
    t->hidden[other] = false;
    CHECK(settle(t, 20) == OWNER);
}

/* Two groups went on without each other. The larger one keeps its version. */
static void owner_was_cut_off(Town *t) {
    open_town(t, 2, false);
    t->walks[OWNER] = true;
    t->side[OWNER] = 1;
    pump(t, 9);
    build(t, OWNER, 0);
    build(t, ANN, 1);
    t->side[OWNER] = 0;
    CHECK(settle(t, 30) > OWNER);
    CHECK(all_see(t, 1));
    CHECK(t->s[OWNER]->has_conflict);
}

/* Not everybody can be reached, but both connections broke at the same time. */
static void owner_was_cut_off_from_hidden_players(Town *t) {
    open_town(t, 2, false);
    t->walks[OWNER] = true;
    t->side[OWNER] = 1;
    pump(t, 9);
    build(t, OWNER, 0);
    build(t, ANN, 1);
    int runs = t->s[ANN]->coordinator ? ANN : BEN;
    t->hidden[runs == ANN ? BEN : ANN] = true;
    t->side[OWNER] = 0;
    CHECK(settle(t, 30) == runs);
    CHECK(all_see(t, 1));
}

static void guest_was_cut_off(Town *t) {
    open_town(t, 2, false);
    t->walks[OWNER] = t->walks[ANN] = true;
    t->side[ANN] = 1;
    pump(t, 9);
    build(t, OWNER, 0);
    build(t, ANN, 1);
    t->side[ANN] = 0;
    CHECK(settle(t, 30) == OWNER);
    CHECK(all_see(t, 0));
}

/* One against one: the owner's version goes on if the owner went on playing. */
static void two_players_were_split(Town *t) {
    open_town(t, 1, false);
    t->walks[OWNER] = t->walks[ANN] = true;
    t->side[ANN] = 1;
    pump(t, 9);
    build(t, OWNER, 0);
    build(t, ANN, 1);
    t->side[ANN] = 0;
    CHECK(settle(t, 30) == OWNER);
    CHECK(all_see(t, 0));
}

static void two_players_were_split_and_the_owner_was_away(Town *t) {
    open_town(t, 1, false);
    t->walks[ANN] = true;
    t->side[ANN] = 1;
    pump(t, 9);
    build(t, ANN, 1);
    minutes_pass(t, OWNER);
    t->side[ANN] = 0;
    CHECK(settle(t, 30) >= 0);
    CHECK(all_see(t, 1));
}

/* Two of each. Ben has to find the owner after Ann has given way. */
static void two_groups_were_split(Town *t) {
    open_town(t, 3, true);
    t->walks[OWNER] = true;
    t->side[ANN] = t->side[BEN] = 1;
    pump(t, 9);
    build(t, OWNER, 0);
    build(t, ANN, 1);
    t->side[ANN] = t->side[BEN] = 0;
    CHECK(settle(t, 40) == OWNER);
    CHECK(all_see(t, 0));
}

/* Ben and Cat play with Ann, who has just raised the number of their version. What
 * they said before that must not count as if they had left her. */
static void group_with_a_new_number(Town *t) {
    OgSession *s = lonely_owner(t, 3);
    uint64_t epoch = s->world->epoch;
    for (double end = og_time() + 8; og_time() < end; pump(t, 0.2))
        for (int i = ANN; i <= CAT; i++) say(t, OWNER, i, i == ANN, epoch + 1, 0);
    say(t, OWNER, ANN, true, epoch + 3, 0);
    decide(t);
    CHECK(s->coordinator && s->world->epoch == epoch);
    for (double end = og_time() + 8; og_time() < end; pump(t, 0.2))
        for (int i = ANN; i <= CAT; i++) say(t, OWNER, i, i == ANN, epoch + 3, 0);
    decide(t);
    CHECK(!s->coordinator);
}

/* Ann lost the owner and went on alone. Ben lost the owner only for a moment. Until
 * he is back, his version has the same number as Ann's, but he is not with her. */
static void player_between_two_versions(Town *t) {
    OgSession *s = lonely_owner(t, 2);
    for (double end = og_time() + 8; og_time() < end; pump(t, 0.2))
        say(t, OWNER, ANN, true, s->alone_epoch, s->alone_sequence + 3);
    say(t, OWNER, BEN, false, s->alone_epoch, s->alone_sequence);
    decide(t);
    CHECK(s->coordinator);
}

/* The same player stays there. The host must wait until this counts, or it goes on
 * alone although the others play together. */
static void player_changed_over(Town *t) {
    OgSession *s = lonely_owner(t, 2);
    for (double end = og_time() + 8; og_time() < end; pump(t, 0.2))
        say(t, OWNER, ANN, true, s->alone_epoch, s->alone_sequence + 3);
    say(t, OWNER, BEN, false, s->alone_epoch, s->alone_sequence);
    decide(t);
    CHECK(s->coordinator);
    for (double end = og_time() + 5; og_time() < end; pump(t, 0.2)) {
        say(t, OWNER, ANN, true, s->alone_epoch, s->alone_sequence + 3);
        say(t, OWNER, BEN, false, s->alone_epoch, s->alone_sequence);
    }
    decide(t);
    CHECK(!s->coordinator);
}

/* Somebody who changes over again and again must not delay the decision forever. */
static void player_keeps_changing_over(Town *t) {
    OgSession *s = lonely_owner(t, 2);
    int turn = 0;
    for (double end = og_time() + 15; og_time() < end; pump(t, 0.2)) {
        say(t, OWNER, ANN, true, s->alone_epoch, s->alone_sequence + 3);
        say(t, OWNER, BEN, false, s->alone_epoch + (turn++ / 5) % 2, s->alone_sequence);
    }
    say(t, OWNER, BEN, false, s->alone_epoch + 1, s->alone_sequence);
    say(t, OWNER, BEN, false, s->alone_epoch, s->alone_sequence);
    decide(t);
    CHECK(s->coordinator && s->players[og_world_member(s->world, t->id[ANN].public_key)].claims == 1);
}

/* The owner says goodbye and names the next host, but only the other guest hears it and
 * calls the next host in vain. Both go on alone until they meet. Nobody claimed anything
 * wrong, so none of them must ignore the other one. */
static void unheard_goodbye(Town *t) {
    open_town(t, 2, false);
    int next = memcmp(t->id[ANN].public_key, t->id[BEN].public_key, 32) < 0 ? ANN : BEN;
    int guest = ANN + BEN - next;
    OgSession *s = t->s[guest];
    const OgMember *m = &s->world->members[og_world_member(s->world, t->id[next].public_key)];
    t->side[next] = 1;
    crash(t, OWNER);
    OgWriter w;
    og_writer_init(&w, 128);
    og_put(&w, m->key, 32);
    og_put_u32(&w, m->ip);
    og_put_u16(&w, m->port);
    og_put_u64(&w, s->world->epoch + 1);
    og_put_u64(&w, s->world->sequence);
    og_put(&w, s->world->head, 32);
    OgReader r = og_reader(w.data, w.len);
    authority_receive(s, server_connection(s), M_HANDOFF, &r);
    og_writer_free(&w);
    CHECK(server_connection(s) && same_key(server_connection(s)->key, t->id[next].public_key));
    for (double end = og_time() + 20; og_time() < end &&
         !(s->coordinator && t->s[next]->coordinator);) pump(t, 0.05);
    CHECK(s->coordinator && t->s[next]->coordinator);
    t->side[next] = 0;
    CHECK(settle(t, 20) >= 0);
}

/* A guest lost the host for a moment and hears of another version with a higher
 * number. The guest leaves the decision to the two hosts. */
static void guest_between_two_hosts(Town *t) {
    open_town(t, 2, false);
    leave(t, OWNER);
    int runs = settle(t, 15), guest = runs == ANN ? BEN : ANN;
    CHECK(runs > OWNER);
    OgSession *s = t->s[guest];
    uint64_t epoch = s->world->epoch;
    CHECK(og_session_reconnect(s) && s->election);
    for (double end = og_time() + 5; og_time() < end && s->election; pump(t, 0.05))
        say(t, guest, OWNER, true, epoch + 5, 0);
    const Conn *c = server_connection(s);
    CHECK(c && same_key(c->key, t->id[runs].public_key));
    CHECK(settle(t, 10) == runs);
}

/* Players behind routers meet at a relay and do not know each other's address. Two
 * guests who went on without each other after the owner left must find together. */
static void guests_were_split_over_a_relay(Town *t) {
    OgRelayConfig rc;
    memset(&rc, 0, sizeof(rc));
    rc.loopback_only = true;
    t->relay = og_relay_open(&rc);
    CHECK(t->relay != NULL);
    if (!t->relay) exit(1);
    open_town(t, 2, false);
    CHECK(server_connection(t->s[ANN])->relayed && !t->s[ANN]->world->members[1].port);
    t->side[BEN] = 1;
    leave(t, OWNER);
    for (double end = og_time() + 20; og_time() < end &&
         !(t->s[ANN]->coordinator && t->s[BEN]->coordinator);) pump(t, 0.05);
    CHECK(t->s[ANN]->coordinator && t->s[BEN]->coordinator);
    t->side[BEN] = 0;
    CHECK(settle(t, 30) >= 0);
}

/* With this setting only the side with most members may go on. */
static void majority_went_on(Town *t) {
    open_town(t, 2, false);
    CHECK(og_session_set_quorum(t->s[OWNER], true));
    pump(t, 1);
    t->walks[OWNER] = true;
    t->side[OWNER] = 1;
    pump(t, 10);
    CHECK(!t->s[OWNER]->writable);
    build(t, BEN, 1);
    t->side[OWNER] = 0;
    CHECK(settle(t, 25) > OWNER);
    CHECK(all_see(t, 1));
}

static void majority_stayed(Town *t) {
    open_town(t, 2, false);
    CHECK(og_session_set_quorum(t->s[OWNER], true));
    pump(t, 1);
    t->side[ANN] = 1;
    pump(t, 9);
    build(t, OWNER, 0);
    CHECK(!t->s[ANN]->coordinator);
    t->side[ANN] = 0;
    CHECK(settle(t, 25) == OWNER);
    CHECK(all_see(t, 0));
}

/* The majority went on with one of them, and then most went home. A group without a
 * majority must not throw them back, even if it is larger at the moment. */
static void majority_went_on_and_left(Town *t) {
    open_town(t, 3, true);
    CHECK(og_session_set_quorum(t->s[OWNER], true));
    pump(t, 1);
    crash(t, OWNER);
    int runs = settle(t, 15), guest = runs == CAT ? BEN : CAT;
    CHECK(runs > OWNER);
    build(t, runs, 1);
    for (int i = ANN; i <= CAT; i++)
        if (i != runs) leave(t, i);
    t->side[OWNER] = t->side[guest] = 1;
    host(t, OWNER, NULL, true);
    join(t, guest, OWNER, false);
    minutes_pass(t, OWNER);
    t->side[OWNER] = t->side[guest] = 0;
    CHECK(settle(t, 25) == runs);
    CHECK(all_see(t, 1));
}

/* Not even the owner can take the world from the majority. */
static void majority_against_the_owner(Town *t) {
    open_town(t, 2, true);
    CHECK(og_session_set_quorum(t->s[OWNER], true));
    pump(t, 1);
    leave(t, OWNER);
    int runs = settle(t, 15);
    CHECK(runs > OWNER);
    build(t, BEN, 1);
    host(t, OWNER, NULL, true);
    t->s[OWNER]->alone = false;
    t->s[OWNER]->world->epoch += 5;
    CHECK(settle(t, 25) == runs);
    CHECK(all_see(t, 1));
}

static void owner_gives_the_world_away(Town *t) {
    open_town(t, 2, false);
    leave(t, OWNER);
    int runs = settle(t, 15);
    CHECK(runs > OWNER);
    join(t, OWNER, runs, false);
    OgAction a;
    memset(&a, 0, sizeof(a));
    a.type = OG_ACT_SET_ROLE;
    a.amount = OG_ROLE_OWNER;
    memcpy(a.target, t->id[BEN].public_key, 32);
    CHECK(og_session_action(t->s[OWNER], &a));
    pump(t, 1);
    CHECK(settle(t, 10) == runs);
    CHECK(same_key(t->s[OWNER]->world->owner, t->id[BEN].public_key));
}

/* ---------- Dishonest players ---------- */

static void claim(OgSession *s, Conn *c, uint64_t epoch) {
    OgWriter w;
    msg_init(&w, M_PEER_STATUS);
    og_put_u64(&w, epoch);
    og_put_u64(&w, s->world->sequence + 100);
    og_put(&w, s->world->head, 32);
    og_put_u8(&w, 1);
    og_put_u8(&w, 1);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

/* A modified game goes on with a version in which the owner has no money. If the
 * player is greedy, the world belongs to them, too. */
static void forge(Town *t, int i, uint64_t epoch, bool greedy) {
    OgSession *s = t->s[i];
    OgWorld *w = s->world;
    int me = local_index(s), owner = og_world_member(w, w->owner);
    for (int j = 0; j < MAX_CONNS; j++)
        if (s->conns[j]) s->conns[j]->state = C_CLOSED;
    s->server_conn = 0;
    s->coordinator = s->hosting = s->writable = true;
    s->alone = s->election = false; /* do not admit that nobody else knows this version */
    w->members[owner].life.cash = 0;
    if (greedy) {
        w->members[owner].role = OG_ROLE_MEMBER;
        w->members[me].role = OG_ROLE_OWNER;
        memcpy(w->owner, s->identity.public_key, 32);
    }
    memcpy(w->coordinator, s->identity.public_key, 32);
    w->epoch = epoch;
    CHECK(commit_world(s, (const uint8_t *)"forged", 6));
    publish_address(t, i);
}

static bool untouched(const Town *t, int i) {
    const OgWorld *w = t->s[i]->world;
    return same_key(w->owner, t->id[OWNER].public_key) && w->members[0].role == OG_ROLE_OWNER &&
           w->members[0].life.cash > 0;
}

/* Ann claims to run the world in which she is playing. The owner looks for Cat, who
 * is absent, and judges all claims after each attempt. */
static void ann_claims_the_world(Town *t) {
    uint64_t epoch = t->s[OWNER]->world->epoch;
    for (int i = 0; i < 80 && server_connection(t->s[ANN]); i++) {
        claim(t->s[ANN], server_connection(t->s[ANN]), epoch + 1);
        pump(t, 0.2);
        CHECK(t->s[OWNER]->coordinator && !t->s[OWNER]->election);
        if (failures) break;
    }
    CHECK(t->s[OWNER]->world->epoch == epoch);
    CHECK(settle(t, 5) == OWNER);
}

static void guest_claims_the_world(Town *t) {
    open_town(t, 3, true);
    leave(t, CAT);
    ann_claims_the_world(t);
}

/* The same after the host's clock jumped, which looks like a computer that slept. */
static void guest_claims_the_world_after_a_jump(Town *t) {
    open_town(t, 3, true);
    leave(t, CAT);
    t->s[OWNER]->unix_time -= 100;
    pump(t, 0.1);
    CHECK(t->s[OWNER]->alone);
    pump(t, 3);
    ann_claims_the_world(t);
}

/* A guest drops out and comes back with a forged world. */
static void forged_world(Town *t) {
    open_town(t, 2, true);
    t->walks[OWNER] = true;
    forge(t, ANN, t->s[ANN]->world->epoch + 5, true);
    for (int i = 0; i < 200; i++) {
        pump(t, 0.1);
        CHECK(t->s[OWNER]->coordinator && untouched(t, OWNER) && untouched(t, BEN));
        if (failures) break;
    }
    leave(t, ANN);
    CHECK(settle(t, 10) == OWNER);
}

/* The same with an owner who is alone, but playing. */
static void forged_world_for_a_lonely_owner(Town *t) {
    open_town(t, 1, true);
    t->walks[OWNER] = true;
    forge(t, ANN, t->s[ANN]->world->epoch + 5, false);
    for (int i = 0; i < 200; i++) {
        pump(t, 0.1);
        CHECK(t->s[OWNER]->coordinator && untouched(t, OWNER));
        if (failures) break;
    }
}

/* An owner who stands still for a moment has not left. */
static void forged_world_while_the_owner_stands_still(Town *t) {
    open_town(t, 1, true);
    forge(t, ANN, t->s[ANN]->world->epoch + 5, false);
    for (int i = 0; i < 250; i++) {
        pump(t, 0.1);
        CHECK(t->s[OWNER]->coordinator && untouched(t, OWNER));
        if (failures) break;
    }
}

/* Nobody plays at a server, but it is never abandoned. */
static void forged_world_for_an_empty_server(Town *t) {
    t->server = true;
    open_town(t, 1, true);
    forge(t, ANN, t->s[ANN]->world->epoch + 5, false);
    pump(t, 6);
    minutes_pass(t, OWNER);
    for (int i = 0; i < 160; i++) {
        pump(t, 0.1);
        CHECK(t->s[OWNER]->coordinator && untouched(t, OWNER));
        if (failures) break;
    }
}

/* Everybody lost the owner at the same moment. Cat uses that and says that the
 * others came along, but they play in Ann's or Ben's version. */
static void forged_world_after_a_broken_connection(Town *t) {
    open_town(t, 3, true);
    t->walks[OWNER] = true;
    t->side[OWNER] = 1;
    t->side[CAT] = 2;
    pump(t, 9);
    build(t, ANN, 0);
    forge(t, CAT, t->s[CAT]->world->epoch + 5, false);
    t->side[OWNER] = t->side[CAT] = 0;
    for (int i = 0; i < 250; i++) {
        pump(t, 0.1);
        for (int j = OWNER; j <= BEN; j++) CHECK(untouched(t, j));
        if (failures) break;
    }
    leave(t, CAT);
    CHECK(settle(t, 20) > OWNER);
    CHECK(all_see(t, 0));
}

/* Ben runs the world, and the owner plays there. Ann became a member before Ben,
 * but that does not count against the owner, however often she claims the world. */
static void forged_world_while_the_owner_is_a_guest(Town *t) {
    open_town(t, 2, true);
    t->asleep[ANN] = true;
    pump(t, 6);
    leave(t, OWNER);
    CHECK(settle(t, 15) == BEN);
    join(t, OWNER, BEN, false);
    t->asleep[ANN] = false;
    forge(t, ANN, t->s[BEN]->world->epoch + 5, false);
    unsigned claims = 0;
    for (int i = 0; i < 360; i++) {
        pump(t, 0.1);
        CHECK(t->s[BEN]->coordinator && untouched(t, OWNER) && untouched(t, BEN));
        if (failures) break;
        if (i % 180 == 179) {
            forge(t, ANN, t->s[BEN]->world->epoch + 5, false);
            t->s[BEN]->players[1].insisted = true;
            minutes_pass(t, BEN);
        }
        claims = OG_MAX(claims, t->s[BEN]->players[1].claims);
    }
    CHECK(claims >= 2);
}

/* The owner opens the world, and Ann replaces it again and again. That cannot be
 * told from a guest who went on, but the owner's version must survive. */
static void forged_again_and_again(Town *t) {
    open_town(t, 1, true);
    build(t, OWNER, 0);
    leave(t, OWNER);
    CHECK(settle(t, 15) == ANN);
    forge(t, ANN, t->s[ANN]->world->epoch + 5, false);
    host(t, OWNER, NULL, true);
    for (int i = 0; i < 3; i++) {
        for (double end = og_time() + 15; og_time() < end && !plays_with(t, OWNER, ANN);) pump(t, 0.05);
        CHECK(plays_with(t, OWNER, ANN) && !untouched(t, OWNER));
        t->side[ANN] = 1;
        for (double end = og_time() + 10; og_time() < end && !t->s[OWNER]->coordinator;) pump(t, 0.05);
        forge(t, ANN, t->s[OWNER]->world->epoch + 5, false);
        t->side[ANN] = 0;
    }
    CHECK(kept(t, OWNER, 0));
}

/* The owner has done nothing for minutes. Ann claims to run the world, but does not
 * send it. That may interrupt the owner's game, but not again and again. */
enum { SILENCE, NO_HANDSHAKE, REJECTION, REDIRECTION };

static void empty_claims(Town *t, int answer) {
    open_town(t, 1, true);
    build(t, OWNER, 0);
    OgSession *s = t->s[ANN];
    if (answer == SILENCE) crash(t, ANN);
    else {
        for (int j = 0; j < MAX_CONNS; j++)
            if (s->conns[j]) s->conns[j]->state = C_CLOSED;
        s->server_conn = 0;
        s->rejected = true; /* keeps this session from looking for a host */
        s->ready = answer != NO_HANDSHAKE;
        if (answer == REJECTION) {
            s->hosting = true;
            s->world->members[0].key[0] ^= 1; /* a version without the owner */
        }
    }
    pump(t, 6);
    CHECK(t->s[OWNER]->alone);
    minutes_pass(t, OWNER);
    if (answer != SILENCE) t->s[OWNER]->alone_until = og_time() + 60;
    uint64_t epoch = t->s[OWNER]->world->epoch + 3;
    double hosted = 0, away = 0, longest = 0, start = og_time(), last = start;
    while (last - start < 45) {
        say(t, OWNER, ANN, true, epoch, 0);
        pump(t, 0.05);
        double now = og_time();
        if (t->s[OWNER]->coordinator) {
            hosted += now - last;
            away = 0;
        } else away += now - last;
        longest = OG_MAX(longest, away);
        last = now;
    }
    CHECK(longest > 0 && longest < (answer == SILENCE ? 20 : 6));
    CHECK(hosted > 25);
    CHECK(t->s[OWNER]->coordinator && untouched(t, OWNER) && sees(t, OWNER, 0));
}

static void empty_claims_and_silence(Town *t) { empty_claims(t, SILENCE); }
static void empty_claims_and_no_handshake(Town *t) { empty_claims(t, NO_HANDSHAKE); }
static void empty_claims_and_a_rejection(Town *t) { empty_claims(t, REJECTION); }
static void empty_claims_and_a_redirection(Town *t) { empty_claims(t, REDIRECTION); }

/* The same with an answer that only a different version of the game would give. */
static void empty_claims_and_another_version(Town *t) {
    OgSession *s = lonely_owner(t, 1);
    for (int i = 0; i < 2; i++) {
        minutes_pass(t, OWNER);
        for (double end = og_time() + 8; og_time() < end; pump(t, 0.2))
            say(t, OWNER, ANN, true, s->world->epoch + 5, 0);
        stand_still(t, OWNER);
        decide(t);
        Conn *c = server_connection(s);
        CHECK(!s->coordinator && c);
        if (!c) return;
        c->state = C_ESTABLISHED;
        c->version = s->release.protocol_max;
        OgReleaseInfo other = s->release;
        other.content_min = other.content_max = s->release.content_max + 1;
        OgWriter w;
        if (i) {
            msg_init(&w, M_RELEASE_REJECT);
            og_put_u8(&w, OG_COMPAT_CONTENT);
            compat_put_info(&w, &other);
        } else {
            msg_init(&w, M_RELEASE);
            og_put(&w, s->network.id, 32);
            compat_put_info(&w, &other);
            og_put_u32(&w, 0);
            og_put_u16(&w, 0);
        }
        session_receive(s, c, w.data, w.len, true);
        og_writer_free(&w);
        CHECK(!s->incompatible && !s->rejected && s->election);
        for (double end = og_time() + 5; og_time() < end && !s->coordinator;) pump(t, 0.05);
        CHECK(s->coordinator && untouched(t, OWNER));
        for (double end = og_time() + 3; og_time() < end && s->probing;) pump(t, 0.05);
        s->last_partition_probe = og_time() + 1000;
    }
}

/* The owner's game crashed, and Ann claims to run the world. Ben waits for her in
 * vain, but not forever. */
static void empty_claims_during_an_election(Town *t) {
    open_town(t, 2, false);
    build(t, OWNER, 0);
    crash(t, ANN);
    crash(t, OWNER);
    uint64_t epoch = t->s[BEN]->world->epoch + 3;
    for (double end = og_time() + 30; og_time() < end && !t->s[BEN]->coordinator; pump(t, 0.05))
        say(t, BEN, ANN, true, epoch, 0);
    CHECK(t->s[BEN]->coordinator && sees(t, BEN, 0));
}

/* Numbers that would leave no room for another host, and claims without end. */
static void absurd_claims(Town *t) {
    open_town(t, 2, false);
    t->walks[OWNER] = true;
    uint64_t epoch = t->s[OWNER]->world->epoch;
    OgSession *s = t->s[ANN];
    for (int j = 0; j < MAX_CONNS; j++)
        if (s->conns[j]) s->conns[j]->state = C_CLOSED;
    s->server_conn = 0;
    s->rejected = true; /* keeps this session from looking for a host */
    pump(t, 5);
    Conn *c = net_connect(s, (OgAddr){LOOPBACK, og_udp_port(t->port[OWNER])},
                          t->id[OWNER].public_key, PURPOSE_PEER, false);
    CHECK(c != NULL);
    pump(t, 1);
    CHECK(c && c->state == C_ESTABLISHED);
    if (!c || c->state != C_ESTABLISHED) return;
    static const uint64_t odd[] = {UINT64_MAX, UINT64_MAX - 1, (uint64_t)INT64_MAX, 1ull << 40, 50000};
    for (int i = 0; i < 5; i++) {
        claim(s, c, odd[i]);
        pump(t, 0.2);
        CHECK(t->s[OWNER]->coordinator && t->s[OWNER]->world->epoch == epoch);
    }
    for (int i = 0; i < 15 && c->state == C_ESTABLISHED; i++) {
        claim(s, c, t->s[OWNER]->world->epoch + 1);
        pump(t, 0.1);
    }
    CHECK(t->s[OWNER]->coordinator && t->s[OWNER]->world->epoch <= epoch + 2);
    leave(t, ANN);
    CHECK(settle(t, 10) == OWNER);

    /* A number that others would accept once. The owner must not adopt it, or a few
     * such claims would lock out everybody who was not there. */
    minutes_pass(t, OWNER);
    epoch = t->s[OWNER]->world->epoch;
    for (double end = og_time() + 16; og_time() < end; pump(t, 0.1))
        say(t, OWNER, ANN, true, epoch + 50000, 0);
    CHECK(t->s[OWNER]->coordinator && t->s[OWNER]->world->epoch == epoch);
}

/* The owner's game crashed, and Cat asks for votes with a number that would leave
 * none for the election of another host. */
static void absurd_votes(Town *t) {
    open_town(t, 3, false);
    OgSession *s = t->s[CAT];
    for (int j = 0; j < MAX_CONNS; j++)
        if (s->conns[j]) s->conns[j]->state = C_CLOSED;
    s->server_conn = 0;
    s->rejected = true;
    s->world->sequence = 0; /* do not become the best candidate */
    Conn *peers[2] = {NULL, NULL};
    crash(t, OWNER);
    int runs = -1;
    for (double end = og_time() + 20; og_time() < end && runs < 0; pump(t, 0.05)) {
        for (int i = 0; i < 2; i++) {
            Conn *c = peers[i];
            if (!c || c->state == C_CLOSED)
                peers[i] = c = net_connect(s, (OgAddr){LOOPBACK, og_udp_port(t->port[ANN + i])},
                                           t->id[ANN + i].public_key, PURPOSE_PEER, false);
            if (!c || c->state != C_ESTABLISHED) continue;
            OgWriter w;
            msg_init(&w, M_VOTE_REQUEST);
            og_put_u64(&w, UINT64_MAX);
            og_put_u64(&w, t->s[ANN]->world->epoch);
            og_put_u64(&w, t->s[ANN]->world->sequence + 1);
            net_send(s, c, &w, true);
            og_writer_free(&w);
        }
        for (int i = ANN; i <= BEN; i++)
            if (t->s[i]->coordinator && !t->s[i]->election) runs = i;
    }
    CHECK(runs >= 0);
    CHECK(t->s[ANN]->voted_epoch < 100 && t->s[BEN]->voted_epoch < 100);
    leave(t, CAT);
    CHECK(settle(t, 20) >= 0);
}

/* The owner comes home and finds that a guest who went on alone took the world. */
static void owner_comes_home_to_a_forged_world(Town *t) {
    open_town(t, 1, true);
    build(t, OWNER, 0);
    leave(t, OWNER);
    CHECK(settle(t, 15) == ANN);
    forge(t, ANN, t->s[ANN]->world->epoch + 1, true);
    host(t, OWNER, NULL, true);
    OgContribution share = *og_session_contribution(t->s[OWNER]);
    share.contribute_storage = true;
    og_session_set_contribution(t->s[OWNER], &share);
    pump(t, 12);
    CHECK(untouched(t, OWNER) && sees(t, OWNER, 0));
    CHECK(t->s[OWNER]->coordinator);
    CHECK(kept(t, OWNER, 0));

    /* Nobody believes Ann a second time, even if the owner is not at the computer. */
    leave(t, ANN);
    pump(t, 1);
    minutes_pass(t, OWNER);
    uint64_t epoch = t->s[OWNER]->world->epoch;
    for (double end = og_time() + 16; og_time() < end; pump(t, 0.1)) {
        say(t, OWNER, ANN, true, epoch + 5, 0);
        CHECK(t->s[OWNER]->coordinator);
        if (failures) break;
    }
    leave(t, OWNER);
    host(t, OWNER, NULL, true);
    CHECK(untouched(t, OWNER) && sees(t, OWNER, 0));
}

/* The guest who runs the world takes it while the owner is playing there. */
static void host_takes_the_ownership(Town *t) {
    open_town(t, 1, true);
    leave(t, OWNER);
    CHECK(settle(t, 15) == ANN);
    join(t, OWNER, ANN, true);
    build(t, OWNER, 0);
    OgSession *s = t->s[ANN];
    s->world->members[0].role = OG_ROLE_MEMBER;
    s->world->members[1].role = OG_ROLE_OWNER;
    memcpy(s->world->owner, t->id[ANN].public_key, 32);
    CHECK(commit_world(s, (const uint8_t *)"forged", 6));
    pump(t, 8);
    CHECK(untouched(t, OWNER) && sees(t, OWNER, 0));
    CHECK(t->s[OWNER]->coordinator);
}

/* The same in the moment in which the owner changes their key, so that the owner's
 * game no longer finds its old key anywhere. */
static void host_takes_the_ownership_during_a_new_key(Town *t) {
    open_town(t, 1, true);
    leave(t, OWNER);
    CHECK(settle(t, 15) == ANN);
    join(t, OWNER, ANN, true);
    build(t, OWNER, 0);
    uint8_t seed[32] = {200, 77};
    OgIdentity fresh;
    CHECK(og_identity_from_seed(&fresh, seed, names[OWNER]));
    OgSession *s = t->s[ANN];
    s->last_regions = og_time() + 60; /* send both changes at once */
    s->world->members[0].role = OG_ROLE_MEMBER;
    s->world->members[1].role = OG_ROLE_OWNER;
    memcpy(s->world->owner, t->id[ANN].public_key, 32);
    CHECK(og_session_rotate_identity(t->s[OWNER], &fresh));
    pump(t, 8);
    CHECK(og_world_member(s->world, fresh.public_key) == 0);
    CHECK(untouched(t, OWNER) && sees(t, OWNER, 0));
    CHECK(t->s[OWNER]->coordinator && !t->s[OWNER]->rotating);
}

/* ---------- Running ---------- */

typedef struct {
    const char *name;
    void (*play)(Town *t);
    int failures, checks;
    double took;
    OgThread *thread;
} Scene;

#define SCENE(name) {#name, name, 0, 0, 0, NULL}
static Scene scenes[] = {
    SCENE(guest_slept),
    SCENE(owner_slept_as_a_guest),
    SCENE(host_slept),
    SCENE(host_slept_with_one_guest),
    SCENE(host_restarted),
    SCENE(owner_opened_a_copy),
    SCENE(owner_opened_a_copy_and_meets_one_player),
    SCENE(owner_meets_a_group),
    SCENE(owner_meets_half_a_group),
    SCENE(owner_was_cut_off),
    SCENE(owner_was_cut_off_from_hidden_players),
    SCENE(guest_was_cut_off),
    SCENE(two_players_were_split),
    SCENE(two_players_were_split_and_the_owner_was_away),
    SCENE(two_groups_were_split),
    SCENE(group_with_a_new_number),
    SCENE(player_between_two_versions),
    SCENE(player_changed_over),
    SCENE(player_keeps_changing_over),
    SCENE(unheard_goodbye),
    SCENE(guest_between_two_hosts),
    SCENE(guests_were_split_over_a_relay),
    SCENE(majority_went_on),
    SCENE(majority_stayed),
    SCENE(majority_went_on_and_left),
    SCENE(majority_against_the_owner),
    SCENE(owner_gives_the_world_away),
    SCENE(guest_claims_the_world),
    SCENE(guest_claims_the_world_after_a_jump),
    SCENE(forged_world),
    SCENE(forged_world_for_a_lonely_owner),
    SCENE(forged_world_while_the_owner_stands_still),
    SCENE(forged_world_for_an_empty_server),
    SCENE(forged_world_after_a_broken_connection),
    SCENE(forged_world_while_the_owner_is_a_guest),
    SCENE(forged_again_and_again),
    SCENE(empty_claims_and_silence),
    SCENE(empty_claims_and_no_handshake),
    SCENE(empty_claims_and_a_rejection),
    SCENE(empty_claims_and_a_redirection),
    SCENE(empty_claims_and_another_version),
    SCENE(empty_claims_during_an_election),
    SCENE(absurd_claims),
    SCENE(absurd_votes),
    SCENE(owner_comes_home_to_a_forged_world),
    SCENE(host_takes_the_ownership),
    SCENE(host_takes_the_ownership_during_a_new_key),
};

static void run(void *arg) {
    Scene *scene = (Scene *)arg;
    Town *t = (Town *)og_calloc(1, sizeof(*t));
    if (!t) exit(1);
    scene_name = scene->name;
    double start = og_time();
    scene->play(t);
    close_town(t);
    og_free(t);
    scene->took = og_time() - start;
    scene->failures = failures;
    scene->checks = checks;
}

int main(int argc, char **argv) {
    int failed = 0, total = 0;
    size_t memory = og_mem_stats().current;
    for (size_t i = 0; i < OG_ARRAY_LEN(scenes); i++) {
        if (argc > 1 && strcmp(argv[1], scenes[i].name)) continue;
        scenes[i].thread = og_thread_start(run, &scenes[i]);
        if (!scenes[i].thread) return 1;
    }
    for (size_t i = 0; i < OG_ARRAY_LEN(scenes); i++) {
        if (!scenes[i].thread) continue;
        og_thread_join(scenes[i].thread);
        printf("%-50s %s in %.1f s\n", scenes[i].name, scenes[i].failures ? "FAILED" : "passed",
               scenes[i].took);
        failed += scenes[i].failures;
        total += scenes[i].checks;
    }
    size_t left = og_mem_stats().current - memory;
    if (left) {
        printf("%zu bytes were not returned\n", left);
        failed++;
    }
    printf("hosts: %d checks, %d failures\n", total, failed);
    return failed || !total;
}
