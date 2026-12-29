/* A modified game has valid keys, so encryption does not stop what it sends. This
 * test sends valid and damaged messages to a host and to a guest, and expects that
 *
 * - nothing crashes, and every world stays valid,
 * - nobody changes more than their role allows,
 * - a player can join in spite of a bad connection.
 *
 *     test_hostile_net [seconds for each part] [seed] [part]
 */
#include "hostile.h"
#include "../src/networking/internal.h"
#include "og/relay.h"
#include "og/session_ext.h"
#include "og/session_updates.h"

void net_receive_relayed(OgSession *s, OgAddr relay, const uint8_t source[32],
                         const uint8_t *data, size_t len);

#define LOOPBACK 0x7f000001u
enum { P_STRANGER = P_COUNT };
/* A player in the game, one who asks to join, and one who looks for the host. */
enum { PLAYING, KNOCKING, SEARCHING };

static OgWorld start_world, *start = &start_world; /* the same for all cases */
static OgWorld *before;                            /* the world before a message */

/* Invitations: for everybody, for the visitor only, withdrawn, expired, and used up. */
enum { OPEN, BOUND, WITHDRAWN, EXPIRED, USED_UP, INVITES };
static uint8_t tokens[INVITES][32];

static void prepare(void) {
    sample_world(start);
    before = og_world_new();
    if (!before) exit(1);
    start->invite_count = INVITES;
    for (int i = 0; i < INVITES; i++) {
        OgInvite *v = &start->invites[i];
        memset(v, 0, sizeof(*v));
        memset(tokens[i], 0x31 + i, 32);
        og_hash(v->token_hash, tokens[i], 32);
        v->expires = og_unix_time() + 3600;
        v->role = OG_ROLE_VISITOR;
        v->max_uses = 2;
    }
    memcpy(start->invites[BOUND].bound_key, people[P_VISITOR].public_key, 32);
    start->invites[WITHDRAWN].revoked = true;
    start->invites[EXPIRED].expires = og_unix_time() - 10;
    start->invites[USED_UP].uses = start->invites[USED_UP].max_uses;

    for (int i = 0; i < start->member_count; i++) {
        start->members[i].life.energy = 40;
        for (int k = 0; k < OG_LIFE_ITEMS; k++) start->members[i].life.items[k] = (uint16_t)k;
    }
    start->members[P_MEMBER].life.cash = 0;

    /* The member looks after the region where many of the actions take place. */
    start->regions[1].rx = -1;
    start->regions[1].rz = 0;
    if (!og_world_validate(start)) exit(1);
}

static const OgSessionConfig *config(void) {
    static OgSessionCompat dev;
    static OgSessionConfig c;
    if (!c.compat) {
        if (!og_network_init(&dev.network, "opengame", NULL)) exit(1);
        og_release_local(&dev.release);
        og_session_config_defaults(&c);
        c.port = 0;
        c.loopback_only = true;
        c.discovery = false;
        c.compat = &dev;
    }
    return &c;
}

/* ---------- Connections without a network ---------- */

/* The messages contain addresses that the attacker chose. Nothing may go there. */
static void silence(OgSession *s) { bucket_init(&s->upload, 0, 0); }

static bool plays_as(const Conn *c, const uint8_t key[32]) {
    return c && c->admitted && !memcmp(c->key, key, 32);
}

static Conn *connection(OgSession *s, int person, int kind) {
    static uint64_t next_id = 1;
    uint64_t tag = (uint64_t)(kind * 100 + person + 1);
    int slot = -1;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c) slot = i;
        else if (c->state != C_ESTABLISHED) continue;
        else if (c->remote_id == tag || (kind == PLAYING && plays_as(c, people[person].public_key))) return c;
    }
    if (slot < 0) {
        for (int i = 0; i < MAX_CONNS; i++) s->conns[i]->state = C_CLOSED;
        net_reap(s);
        slot = 0;
    }
    Conn *c = (Conn *)og_calloc(1, sizeof(*c));
    if (!c) exit(1);
    s->conns[slot] = c;
    c->state = C_ESTABLISHED;
    c->local_id = next_id++;
    c->remote_id = tag;
    c->purpose = kind == SEARCHING ? PURPOSE_PEER : PURPOSE_JOIN;
    c->admitted = c->synced = kind == PLAYING;
    c->addr = (OgAddr){LOOPBACK, (uint16_t)(20000 + person)};
    memcpy(c->key, people[person].public_key, 32);
    c->version = s->release.protocol_max;
    c->content = s->content;
    c->release = s->release;
    c->release_verified = pick(16) != 0;
    c->created = c->established = c->last_recv = og_time();
    c->cwnd = 8;
    c->ssthresh = 64;
    c->srtt = 0.1;
    c->rttvar = 0.05;
    c->rto = 0.4;
    c->next_message = c->next_unreliable = 1;
    for (int i = 0; i < 32; i++) c->rx_key[i] = (uint8_t)(i * 7 + person);
    c->contribution.contribute_compute = pick(4) == 0;
    c->contribution.peer_updates = pick(4) != 0;
    c->contribution.memory_mb = 64;
    bucket_init(&c->actions, 1e9, 1e9);
    return c;
}

/* Forget what the session wanted to send. */
static void drain(OgSession *s) {
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        for (; c && c->send_count; c->send_count--) {
            og_free(c->sendq[c->send_head].data);
            c->sendq[c->send_head].data = NULL;
            c->send_head = (c->send_head + 1) % c->send_cap;
        }
        if (c) c->send_bytes = 0;
    }
    net_reap(s);
}

/* A piece of an update, which players pass on to each other. */
static uint8_t piece[600], piece_hash[32];
static OgSessionUpdates *updates;
static uint64_t wanted; /* the request for this piece */

static bool serve(void *user, const uint8_t hash[32], uint8_t *out, size_t cap, size_t *len) {
    (void)user;
    if (memcmp(hash, piece_hash, 32) || cap < sizeof(piece)) return false;
    memcpy(out, piece, sizeof(piece));
    *len = sizeof(piece);
    return true;
}

static void share(OgSession *s) {
    OgContribution c = *og_session_contribution(s);
    c.contribute_compute = pick(8) == 0;
    c.peer_updates = pick(4) != 0;
    og_session_set_contribution(s, &c);
    silence(s);
    updates = og_session_updates_attach(s, 0);
    if (!updates) exit(1);
    og_session_updates_serve(updates, serve, NULL);
    wanted = og_session_updates_request(updates, piece_hash, sizeof(piece));
}

/* Whoever sends it, only the right piece is accepted. */
static void check_piece(void) {
    uint8_t got[sizeof(piece)];
    size_t len = 0;
    int result = og_session_updates_result(updates, wanted, got, sizeof(got), &len);
    if (result > 0) CHECK(len == sizeof(piece) && !memcmp(got, piece, len));
    if (result) wanted = og_session_updates_request(updates, piece_hash, sizeof(piece));
}

static void put_down(OgSession *s) {
    net_close(s); /* do not wait for anybody */
    og_session_destroy(s);
    og_session_updates_release(updates);
    updates = NULL;
}

/* ---------- Messages ---------- */

static const char *text(void) {
    static char endless[200];
    static const char *const words[] = {"", "Ann", "9.9.9", "caf\xc3\xa9", "\x1b[31mred", "two\nlines",
                                        "\xff\xfe", "%s%n%x", endless};
    memset(endless, 'o', sizeof(endless) - 1);
    return words[pick(OG_ARRAY_LEN(words))];
}

static uint32_t small_or_odd(uint32_t limit) {
    return pick(3) ? pick(limit) : (uint32_t)odd_number();
}

static uint64_t about(uint64_t number) {
    return number + (pick(4) ? 0 : pick(3) ? pick(3) - 1u : odd_number());
}

static void put_key(OgWriter *w) {
    uint8_t key[32] = {0};
    if (!pick(6)) memset(key, (int)pick(256), 32);
    og_put(w, pick(6) ? people[pick(P_COUNT + 1)].public_key : key, 32);
}

/* The player goes somewhere, as if there had been enough time for it. */
static void walk(OgSession *s, int member, double x, double y, double z) {
    OgMember *both[] = {&s->world->members[member], &s->replicated->members[member]};
    for (int i = 0; i < 2; i++) {
        both[i]->x = x;
        both[i]->y = y;
        both[i]->z = z;
    }
}

static bool some_building(const OgWorld *w, OgAction *a, OgBuilding *b) {
    a->x = (int32_t)pick(OG_CITY_MAX - OG_CITY_MIN + 1) + OG_CITY_MIN;
    a->z = (int32_t)pick(OG_CITY_MAX - OG_CITY_MIN + 1) + OG_CITY_MIN;
    a->y = (int32_t)pick(4);
    return og_city_building(w->seed, a->x, a->z, a->y, b);
}

/* An action that makes sense, at a place where the player can do it. */
static OgAction sensible_action(OgSession *s, int member) {
    static const uint8_t ruling[] = {OG_ACT_SET_ROLE, OG_ACT_KICK, OG_ACT_BAN, OG_ACT_UNBAN};
    const OgWorld *w = s->world;
    const OgMember *m = &w->members[member];
    OgAction a;
    OgBuilding b;
    OgCar car;
    OgVec3 at;
    if (!pick(3)) {
        a = civ_deed(w);
        at = civ_place(w, member, &a);
        walk(s, member, at.x, at.y, at.z);
        return a;
    }
    if (!pick(3)) {
        a = build_deed(w);
        walk(s, member, a.x + 2.5, a.y, a.z + .5);
        return a;
    }
    memset(&a, 0, sizeof(a));
    a.type = (uint8_t)(pick(4) ? 1 + pick(OG_ACT_RETURN_HOME) : ruling[pick(sizeof(ruling))]);
    a.material = (uint8_t)(1 + pick(OG_MAT_COUNT - 1));
    a.amount = pick(6);
    memcpy(a.target, people[pick(P_COUNT + 1)].public_key, 32);
    if (a.type == OG_ACT_CHAT || !pick(8)) og_copy(a.text, sizeof(a.text), "Hello");

    if (a.type <= OG_ACT_DIG || a.type == OG_ACT_GIVE_OWNERSHIP) {
        const OgEdit *e = &w->edits[pick(w->edit_count)];
        for (int i = 0; i < 20 && (e->kind != OG_EDIT_BLOCK || !e->value); i++) e = &w->edits[pick(w->edit_count)];
        a.x = e->x;
        a.z = e->z;
        a.y = e->y + (a.type == OG_ACT_PLACE);
        if (a.type != OG_ACT_GIVE_OWNERSHIP && a.type != OG_ACT_REMOVE && pick(2)) {
            a.x = (int32_t)pick(200) - 120;
            a.z = (int32_t)pick(200) - 80;
            a.y = (int32_t)ceil(og_world_height(w, a.x + .5, a.z + .5));
        }
        walk(s, member, a.x + 2.5, a.y, a.z + .5);
    } else if (a.type == OG_ACT_COLLECT) {
        OgTerrain t;
        og_generate_terrain(&t, w->seed, (int32_t)pick(60) - 30, (int32_t)pick(60) - 30);
        if (!t.object_count) return a;
        const OgObject *o = &t.objects[pick(t.object_count)];
        a.x = o->x;
        a.z = o->z;
        walk(s, member, o->x + 2, o->y, o->z);
    } else if (a.type == OG_ACT_ENTER_CAR) {
        a.x = (int32_t)pick(OG_CITY_MAX - OG_CITY_MIN + 1) + OG_CITY_MIN;
        a.z = (int32_t)pick(OG_CITY_MAX - OG_CITY_MIN + 1) + OG_CITY_MIN;
        if (og_city_car(w, a.x, a.z, a.y = (int32_t)pick(2), &car))
            walk(s, member, car.position.x, car.position.y, car.position.z + 2);
    } else if (a.type == OG_ACT_BUY || a.type == OG_ACT_REST) {
        bool rest = a.type == OG_ACT_REST;
        for (int i = 0; i < 60; i++) {
            if (!some_building(w, &a, &b)) continue;
            if (rest ? b.type != OG_BLD_APARTMENT || !b.enterable : !og_city_business(&b)) continue;
            at = rest ? og_city_point(&b, 0, 3) : og_city_shopkeeper(&b);
            walk(s, member, at.x, at.y, at.z);
            break;
        }
        a.amount = pick(2);
    } else if (a.type == OG_ACT_COMPLETE_DELIVERY && m->life.delivery) {
        if (og_city_building(w->seed, m->life.dest_x, m->life.dest_z, m->life.dest_slot, &b)) {
            at = og_city_point(&b, 0, -1);
            walk(s, member, at.x, at.y, at.z);
        }
    }
    return a;
}

static void put_action(OgWriter *w, OgSession *s, int member) {
    OgAction a = sensible_action(s, OG_MAX(member, 0));
    if (!pick(4)) switch (pick(6)) {
        case 0: a.type = (uint8_t)next_random(); break;
        case 1: a.x = (int32_t)odd_number(); break;
        case 2: a.y = (int32_t)odd_number(); break;
        case 3: a.z = (int32_t)odd_number(); break;
        case 4: a.amount = (uint32_t)odd_number(); break;
        default: a.material = (uint8_t)next_random(); break;
    }
    if (!pick(4)) og_copy(a.text, sizeof(a.text), text());
    action_encode(w, &a);
}

/* Changes that only a dishonest host can make. The world may become invalid. */
static void rewrite(OgWorld *w) {
    for (uint32_t n = 1 + pick(3); n; n--) {
        OgMember *m = &w->members[pick(w->member_count)];
        switch (pick(15)) {
        case 12: case 13: case 14: odd_numbers(w); break;
        case 0: m->role = (uint8_t)pick(8); break;
        case 1: m->banned = !m->banned; break;
        case 2: memcpy(m->key, people[pick(P_COUNT + 1)].public_key, 32); break;
        case 3: m->inventory[pick(OG_MAT_COUNT)] = (uint32_t)odd_number(); break;
        case 4: m->x = pick(2) ? (double)pick(500) : (double)odd_number(); break;
        case 5: m->life.cash = (uint32_t)odd_number(); break;
        case 6: m->life.driving = (uint8_t)pick(3); m->life.has_car = (uint8_t)pick(3); break;
        case 7: memcpy(pick(2) ? w->owner : w->coordinator, people[pick(P_COUNT + 1)].public_key, 32); break;
        case 8: w->epoch = about(w->epoch); w->tick = odd_number(); break;
        case 9: w->region_count = (uint8_t)pick(OG_MAX_REGIONS + 1); break;
        case 10: {
            OgEdit e = {(int32_t)pick(20) - 10, (int32_t)pick(12), (int32_t)pick(20) - 10, (int16_t)pick(20),
                        (uint8_t)pick(4), (uint8_t)pick(OG_MAT_COUNT + 1), (uint8_t)pick(P_COUNT + 1)};
            (void)og_world_set_edit(w, &e);
            break;
        }
        default: w->access = (uint8_t)pick(5); w->quorum = pick(2); break;
        }
    }
}

static void put_world(OgWriter *w, const OgSession *s, const OgIdentity *from, bool honest) {
    OgWorld *next = og_world_new();
    OgWriter raw;
    og_writer_init(&raw, OG_WORLD_BYTES);
    if (!next || !og_world_copy(next, s->world)) exit(1);
    if (pick(4)) memcpy(next->coordinator, from->public_key, 32);
    if (!honest && pick(2)) rewrite(next);
    (void)og_world_encode(next, &raw);
    if (!honest && !pick(3)) damage(&raw);
    uint8_t hash[32], sig[64];
    og_hash(hash, raw.data, raw.len);
    og_sign(from, "world-snapshot", hash, 32, sig);
    og_put_u8(w, 0);
    og_put_u32(w, (uint32_t)raw.len);
    og_put_u32(w, (uint32_t)raw.len);
    og_put(w, raw.data, raw.len);
    og_put(w, sig, 64);
    og_writer_free(&raw);
    og_world_delete(next);
}

static void put_delta(OgWriter *w, const OgSession *s) {
    OgWorld *next = og_world_new();
    OgWriter d;
    og_writer_init(&d, 1 << 20);
    if (!next || !og_world_copy(next, s->world)) exit(1);
    rewrite(next);
    if (pick(8)) next->epoch = s->world->epoch;
    next->sequence = s->world->sequence + (pick(8) ? 1 : pick(3));
    memset(next->head, (int)pick(256), 32);
    (void)og_delta_encode(s->world, next, &d, NULL);
    if (!pick(3)) damage(&d);
    og_put_u64(w, s->world->epoch);
    og_put_u64(w, s->world->sequence);
    og_put(w, s->world->head, 32);
    og_put_u32(w, (uint32_t)d.len);
    og_put(w, d.data, d.len);
    og_writer_free(&d);
    og_world_delete(next);
}

static void put_number(OgWriter *w, bool small) {
    static const float huge[] = {1e9f, -1e30f, 3.4e38f};
    if (small) og_put_f32(w, (float)pick(7) - 3);
    else if (pick(2)) og_put_f32(w, huge[pick(OG_ARRAY_LEN(huge))]);
    else og_put_u32(w, (uint32_t)(pick(2) ? 0x7fc00000u : odd_number())); /* not a number */
}

static void put_position(OgWriter *w, const OgSession *s, int member) {
    const OgMember *m = &s->world->members[OG_MAX(member, 0)];
    double p[3] = {m->x, m->y, m->z};
    for (int i = 0; i < 3; i++) {
        if (pick(8)) og_put_f64(w, p[i] + ((double)pick(5) - 2) / 10);
        else if (pick(2)) og_put_f64(w, pick(2) ? 1e300 : -1e7);
        else og_put_u64(w, pick(2) ? 0x7ff8000000000000ull : odd_number());
    }
}

/* The positions of all players, as the host sends them ten times a second. */
static void put_players(OgWriter *w, const OgSession *s, const Conn *c) {
    og_put_u32(w, c->received_snapshot + 1 + pick(3));
    uint32_t count = pick(8);
    og_put_u8(w, (uint8_t)count);
    for (uint32_t i = 0; i < count; i++) {
        int member = (int)pick(s->world->member_count);
        uint8_t mask = (uint8_t)pick(32);
        if (pick(8) && (mask & 3) == 3) mask &= 0xfd;
        og_put_u8(w, (uint8_t)(pick(16) ? member : 200));
        og_put_u8(w, mask);
        if (mask & 1) put_position(w, s, member);
        if (mask & 2) for (int k = 0; k < 3; k++) og_put_u16(w, (uint16_t)next_random());
        if (mask & 4) for (int k = 0; k < 2; k++) put_number(w, pick(8) != 0);
        if (mask & 8) og_put_u8(w, (uint8_t)pick(2));
    }
}

static void put_new_key(OgWriter *w, const OgSession *s, const OgIdentity *old) {
    uint8_t seed[32] = {(uint8_t)pick(256), (uint8_t)pick(256), 0x99}, data[80], a[64], b[64];
    OgIdentity fresh;
    if (!og_identity_from_seed(&fresh, seed, "Fresh")) exit(1);
    if (!pick(4)) fresh = people[pick(P_COUNT + 1)]; /* the key of somebody else */
    memcpy(data, s->world->id, 16);
    memcpy(data + 16, old->public_key, 32);
    memcpy(data + 48, fresh.public_key, 32);
    og_sign(old, "identity-rotation", data, sizeof(data), a);
    og_sign(&fresh, "identity-rotation", data, sizeof(data), b);
    og_put(w, fresh.public_key, 32);
    og_put(w, a, 64);
    og_put(w, b, 64);
}

/* What the host asked this player to compute. */
static const Task *task_of(const OgSession *s, const Conn *c) {
    const Task *t = NULL;
    for (int i = 0; i < MAX_TASKS; i++)
        for (unsigned k = 0; k < s->tasks[i].worker_count; k++)
            if (s->tasks[i].worker[k] == c->local_id && (!t || pick(2))) t = &s->tasks[i];
    return t;
}

static void put_task(OgWriter *w, const OgSession *s, const Conn *c, int person, char what) {
    const Task *t = task_of(s, c);
    for (int i = 0; i < MAX_TASKS && !t && pick(8); i++) if (s->tasks[i].state) t = &s->tasks[i];
    og_put_u64(w, t ? t->id : 1 + pick(4));
    og_put_u32(w, t ? t->attempt : pick(3));
    int32_t cx = t ? t->cx : (int32_t)pick(5) - 2, cz = t ? t->cz : (int32_t)pick(5) - 2;
    if (what == 'T') {
        og_put_u8(w, pick(8) ? 1 : 0);
        og_put_u64(w, pick(8) ? s->world->seed : odd_number());
        og_put_i32(w, pick(8) ? cx : (int32_t)odd_number());
        og_put_i32(w, cz);
        og_put_u16(w, (uint16_t)(pick(8) ? 2000 : odd_number()));
    } else if (what == 'R') {
        OgTerrain terrain;
        og_generate_terrain(&terrain, s->world->seed, pick(4) ? cx : cx + 1, cz); /* another place */
        if (!pick(3)) terrain.heights[person]++; /* everybody lies differently */
        (void)og_terrain_encode(&terrain, w);
    }
}

static void alter_release(OgReleaseInfo *r) {
    switch (pick(7)) {
    case 0: r->protocol_min = (uint16_t)small_or_odd(8); break;
    case 1: r->protocol_max = (uint16_t)small_or_odd(8); break;
    case 2: r->content_min = small_or_odd(4); break;
    case 3: r->content_max = small_or_odd(4); break;
    case 4: r->security_level = small_or_odd(4); break;
    case 5: r->min_security_level = small_or_odd(4); break;
    default:
        memset(r->version, (int)pick(256), sizeof(r->version));
        r->version[pick(sizeof(r->version))] = 0;
        r->version[sizeof(r->version) - 1] = 0;
        break;
    }
}

static void put_field(OgWriter *w, char field, OgSession *s, const Conn *c, int person) {
    int member = og_world_member(s->world, c->key);
    switch (field) {
    case 'b': og_put_u8(w, (uint8_t)pick(2)); break;
    case '1': og_put_u8(w, (uint8_t)small_or_odd(8)); break;
    case '2': og_put_u16(w, (uint16_t)odd_number()); break;
    case '4': og_put_u32(w, small_or_odd(100)); break;
    case '8': og_put_u64(w, pick(2) ? pick(8) : odd_number()); break;
    case 'n': og_put_u32(w, pick(8) ? OG_MAX(c->last_action, c->last_move_seq) + 1 : (uint32_t)odd_number()); break;
    case 'e': og_put_u64(w, about(s->world->epoch)); break;
    case 'q': og_put_u64(w, about(s->world->sequence)); break;
    case 'h': og_put(w, s->world->head, 32); break;
    case 'k': put_key(w); break;
    case 's': og_put_str(w, text()); break;
    case 'f': put_number(w, pick(8) != 0); break;
    case 'v': put_position(w, s, member); break;
    case 'A': put_action(w, s, member); break;
    case 'D': put_delta(w, s); break;
    case 'W': put_world(w, s, &people[person], false); break;
    case 'P': put_players(w, s, c); break;
    case 'K': put_new_key(w, s, &people[person]); break;
    case 'T': case 'R': case 't': put_task(w, s, c, person, field); break;
    case 'I': {
        OgReleaseInfo r = s->release;
        if (!pick(3)) alter_release(&r);
        compat_put_info(w, &r);
        break;
    }
    case 'N': og_put(w, s->network.id, 32); break;
    case 'a': og_put_u32(w, LOOPBACK); og_put_u16(w, (uint16_t)odd_number()); break;
    case 'V': og_put_str(w, pick(4) ? "9.9.9" : text()); break;
    case 'j': og_put_u64(w, pick(4) ? s->upgrade_id : odd_number()); break;
    case 'i':
        if (pick(4)) og_put(w, tokens[pick(INVITES)], 32);
        else put_key(w);
        break;
    case 'm': /* signed files of the release, which this network does not use */
        og_put_u32(w, pick(4) ? 0 : (uint32_t)odd_number());
        og_put_u16(w, pick(4) ? 0 : (uint16_t)odd_number());
        break;
    case 'g': {
        uint64_t id = odd_number();
        for (int i = 0; i < 64; i++) if (s->pending[i].used && pick(8)) id = s->pending[i].id;
        og_put_u64(w, id);
        break;
    }
    case 'G': {
        int actor = (int)pick(s->world->member_count);
        og_put_u64(w, next_random());
        og_put_u64(w, about(s->world->epoch));
        og_put_u64(w, about(s->world->regions[1].epoch));
        og_put_u8(w, (uint8_t)(pick(8) ? 1 : small_or_odd(8)));
        og_put_u8(w, (uint8_t)actor);
        put_action(w, s, actor);
        break;
    }
    case 'u': case 'U': {
        uint8_t data[sizeof(piece)];
        memcpy(data, piece, sizeof(data));
        if (!pick(2)) data[pick(sizeof(data))]++; /* not the right piece */
        uint32_t len = pick(8) ? sizeof(data) : pick(sizeof(data));
        uint8_t hash[32];
        og_hash(hash, data, len);
        og_put_u64(w, pick(8) ? wanted : odd_number());
        og_put(w, pick(4) ? piece_hash : hash, 32);
        if (field == 'U') og_put_u8(w, pick(8) != 0);
        og_put_u32(w, len);
        if (field == 'U') og_put(w, data, len);
        break;
    }
    case 'C': {
        uint8_t on[4] = {(uint8_t)pick(2), (uint8_t)pick(2), (uint8_t)pick(2), (uint8_t)pick(2)};
        og_put(w, on, 4);
        og_put_u8(w, (uint8_t)(1 + pick(100)));
        og_put_u8(w, (uint8_t)(1 + pick(MAX_WORKERS)));
        og_put_u32(w, 1 + pick(1024));
        for (int i = 0; i < 3; i++) og_put_u32(w, (uint32_t)odd_number());
        break;
    }
    default: exit(1);
    }
}

typedef struct { uint8_t type; const char *fields; } Shape;
static const Shape shapes[] = {
    {M_JOIN, "sbiC"}, {M_WELCOME, "W"}, {M_READY, ""}, {M_REJECT, "s"}, {M_DELTA, "D"}, {M_SNAPSHOT, "W"},
    {M_RESYNC, ""}, {M_ACK_STATE, "eqhb"}, {M_MOVE, "nevff"}, {M_PLAYERS, "P"}, {M_CORRECTION, "vff"},
    {M_ACTION, "neA"}, {M_ACTION_RESULT, "4bs"}, {M_CHAT, "ks"}, {M_PRESENCE, "4"}, {M_CAPABILITY, "Cb2"},
    {M_HEARTBEAT, "eq"}, {M_LEAVE, ""}, {M_HANDOFF, "kaeqh"}, {M_PEER_STATUS, "eqhbb"},
    {M_VOTE_REQUEST, "eeq"}, {M_VOTE, "eb"}, {M_TASK, "T"}, {M_TASK_RESULT, "R"}, {M_TASK_CANCEL, "t"},
    {M_TASK_REFUSE, "t"}, {M_REGION_CHECK, "G"}, {M_REGION_RESULT, "gbs"}, {M_ROTATE, "K"},
    {M_ROTATED, "k"}, {M_UPDATE_REQUEST, "u"}, {M_UPDATE_RESPONSE, "U"}, {M_REDIRECT, "kae"},
    {M_PLAYERS_ACK, "4"}, {M_RELAY_INFO, "a"}, {M_RELEASE, "NIm"}, {M_RELEASE_REJECT, "1I"},
    {M_POLICY, "kk"}, {M_UPGRADE_PROPOSE, "8V"}, {M_UPGRADE_READY, "jb"}, {M_UPGRADE_GO, "jV"},
    {M_UPGRADE_ABORT, "jV"}, {M_COMMIT, "4"}, {M_PREPARE, "4"},
};

/* One message from this player. Many of them are damaged. */
static void put_message(OgWriter *w, OgSession *s, const Conn *c, int person, uint8_t type) {
    const Shape *shape = &shapes[pick(OG_ARRAY_LEN(shapes))];
    for (size_t i = 0; type && i < OG_ARRAY_LEN(shapes); i++)
        if (shapes[i].type == type) shape = &shapes[i];
    og_writer_init(w, NET_MAX_MESSAGE);
    og_put_u8(w, shape->type);
    for (const char *f = shape->fields; *f; f++) put_field(w, *f, s, c, person);
    w->ok = true;
    if (!pick(shape->type == M_ACTION ? 4 : 2)) damage(w);
}

static void deliver(OgSession *s, Conn *c, const OgWriter *w) {
    if (!w->len) return;
    uint8_t *data = exact(w->data, w->len);
    bool unreliable = data[0] == M_PLAYERS || (data[0] == M_MOVE && pick(2));
    session_receive(s, c, data, w->len, unreliable == (pick(16) == 0));
    free(data);
}

/* What the game does with a session in every frame. */
static void frame(OgSession *s) {
    OgPlayerView views[OG_MAX_MEMBERS];
    size_t n = og_session_players(s, views, OG_ARRAY_LEN(views));
    for (size_t i = 0; i < n; i++) {
        const OgPlayerView *v = &views[i];
        CHECK(isfinite(v->position.x) && isfinite(v->position.y) && isfinite(v->position.z));
        CHECK(isfinite(v->yaw) && isfinite(v->pitch) && og_text_valid(v->name, sizeof(v->name), false));
    }
    OgSessionStats stats;
    og_session_stats(s, &stats);
    char line[192];
    CHECK(og_text_valid(og_session_status(s), sizeof(line), true));
    while (og_session_message(s, line, sizeof(line))) CHECK(og_text_valid(line, sizeof(line), true));
    int me = local_index(s);
    if (me >= 0) {
        OgAction a = sensible_action(s, me);
        const OgMember *m = &s->world->members[me];
        if (a.type != OG_ACT_ROTATE_KEY) (void)og_session_action(s, &a); /* would need a new identity */
        og_session_move(s, (OgVec3){m->x + 0.1, m->y, m->z}, m->yaw, m->pitch);
        if (!pick(4)) (void)og_session_upgrade_ready(s, pick(4) != 0);
    }
    og_session_update(s, 0.05);
    drain(s);
}

/* ---------- What a player may change ---------- */

static bool used_invitation(const OgWorld *a, const OgWorld *b) {
    for (int i = 0; i < a->invite_count; i++) if (b->invites[i].uses != a->invites[i].uses) return true;
    return false;
}

/* Was it this kind of action? Nobody knows which one a damaged packet contained. */
static bool did(const OgAction *a, uint8_t type) { return !a || a->type == type; }

/* What a player owns in the economy never becomes less by what somebody else does. */
static void check_wealth(const CivPlayer *x, const CivPlayer *y) {
    for (int i = 0; i < OG_COUNTRIES; i++) CHECK(y->wallet[i] >= x->wallet[i]);
    for (int i = 0; i < CIV_GOODS; i++) CHECK(y->goods[i] >= x->goods[i]);
    CHECK(y->savings >= x->savings && y->pension_fund >= x->pension_fund && y->loan <= x->loan);
    CHECK(y->home == x->home && y->home_level == x->home_level && y->car_model == x->car_model);
    CHECK(!memcmp(x->property_country, y->property_country, sizeof(x->property_country)));
    CHECK(!memcmp(x->property_kind, y->property_kind, sizeof(x->property_kind)));
    CHECK(!memcmp(x->bond_value, y->bond_value, sizeof(x->bond_value)));
    CHECK(!memcmp(x->collection, y->collection, sizeof(x->collection)));
    CHECK(!memcmp(x->skills, y->skills, sizeof(x->skills)));
}

/* May this player change what is built here? Not if it belongs to somebody else. */
static bool may_change(const OgWorld *w, int player, uint8_t role, int32_t x, int32_t y, int32_t z) {
    if (role >= OG_ROLE_ADMIN) return true;
    for (int i = 0; i < w->build->claim_count; i++) {
        const OgBuildClaim *c = &w->build->claims[i];
        if (c->owner != player && x >= c->x0 && x <= c->x1 && y >= c->y0 && y <= c->y1 && z >= c->z0 && z <= c->z1)
            return false;
    }
    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        if ((e->kind == OG_EDIT_BLOCK || e->kind == OG_EDIT_BUILD) && e->value && e->owner != player &&
            e->x == x && e->y == y && e->z == z) return false;
    }
    return true;
}

/* Outside of the economy's own menu, there is only the tax on what somebody buys. */
static bool same_economy(const OgCiv *a, const OgCiv *b, bool taxed) {
    for (int i = 0; i < OG_COUNTRIES; i++) {
        CivCountry n;
        memcpy(&n, &b->countries[i], sizeof(n));
        if (taxed && n.treasury > a->countries[i].treasury) n.treasury = a->countries[i].treasury;
        if (memcmp(&n, &a->countries[i], sizeof(n))) return false;
    }
    size_t rest = offsetof(OgCiv, companies), orders = offsetof(OgCiv, orders);
    return !memcmp(a, b, offsetof(OgCiv, countries)) &&
           !memcmp(&a->companies, &b->companies, offsetof(OgCiv, players) - rest) &&
           !memcmp(&a->orders, &b->orders, sizeof(OgCiv) - orders);
}

/* Buildings and the economy, from world a to world b. */
static void check_society(const OgWorld *a, const OgWorld *b, int player, uint8_t role, const OgAction *act) {
    bool civ = did(act, OG_ACT_CIV) && role >= OG_ROLE_MEMBER, admin = role >= OG_ROLE_ADMIN;
    CHECK(civ || same_economy(a->civ, b->civ, did(act, OG_ACT_BUY)));
    for (int i = 0; i < a->member_count; i++) {
        const CivPlayer *x = &a->civ->players[i], *y = &b->civ->players[i];
        if (i == player) continue;
        CHECK(civ || !memcmp(x, y, sizeof(*x)));
        check_wealth(x, y);
        CHECK(!memcmp(&a->build->members[i], &b->build->members[i], sizeof(OgBuildMember)));
    }

    int claims = 0;
    for (int i = 0; i < b->build->claim_count; i++) claims += b->build->claims[i].used;
    for (int i = 0; i < a->build->claim_count; i++) {
        const OgBuildClaim *x = &a->build->claims[i];
        if (!x->used) continue;
        int k = og_build_claim_at(b, x->x0, x->y0, x->z0);
        CHECK(k >= 0 ? b->build->claims[k].owner == x->owner : did(act, OG_ACT_BUILD_UNCLAIM));
        CHECK(k >= 0 || x->owner == player || admin);
        claims -= k >= 0;
    }
    CHECK(!claims || (claims == 1 && did(act, OG_ACT_BUILD_CLAIM) && role >= OG_ROLE_MEMBER));
    CHECK(role >= OG_ROLE_MEMBER || !memcmp(a->build->blueprints, b->build->blueprints, sizeof(a->build->blueprints)));
    for (int i = 0; i < a->build->chest_count; i++) {
        const OgBuildChest *x = &a->build->chests[i], *y = NULL;
        for (int k = 0; k < b->build->chest_count; k++) {
            const OgBuildChest *c = &b->build->chests[k];
            if (c->used && c->x == x->x && c->y == x->y && c->z == x->z) y = c;
        }
        if (x->used && (!y || memcmp(&x->chest, &y->chest, sizeof(x->chest))))
            CHECK(may_change(a, player, role, x->x, x->y, x->z));
    }
}

/* What this action may do to a building block that was there before. */
static void check_block(const OgWorld *a, const OgEdit *x, const OgEdit *y, int player, uint8_t role,
                        const OgAction *act) {
    bool here = !act || (act->x == x->x && act->y == x->y && act->z == x->z);
    bool open = x->value == OG_BLK_DOOR || x->value == OG_BLK_TRAPDOOR;
    if (x->value != y->value || x->owner != y->owner) {
        CHECK(role >= OG_ROLE_MEMBER);
        CHECK(x->value == OG_BLK_AIR || (here && did(act, OG_ACT_REMOVE) && y->value == OG_BLK_AIR));
        CHECK(may_change(a, player, role, x->x, x->y, x->z));
    } else if (x->height != y->height && did(act, OG_ACT_BUILD_USE)) {
        const OgEdit *used = here ? x : og_world_edit(a, OG_EDIT_BUILD, act->x, act->y, act->z);
        CHECK(used && (here ? open || may_change(a, player, role, x->x, x->y, x->z)
                            : used->value == OG_BLK_SWITCH));
    } else CHECK(x->height == y->height || role >= OG_ROLE_MEMBER); /* it connects to a new neighbor */
}

/* From world a to world b, this player did something with this role, or joined. The
 * player is -1 without being a member. */
static void check_rights(const OgWorld *a, const OgWorld *b, int player, uint8_t role, bool joined,
                         const OgAction *act) {
    uint8_t given = used_invitation(a, b) ? OG_ROLE_VISITOR : OG_ROLE_MEMBER;
    int added = joined && player < 0;
    bool admin = role >= OG_ROLE_ADMIN, moderator = role >= OG_ROLE_MODERATOR, member = role >= OG_ROLE_MEMBER;
    CHECK(!memcmp(a->id, b->id, 16) && !strcmp(a->name, b->name) && a->seed == b->seed);
    CHECK(!memcmp(a->owner, b->owner, 32) && !memcmp(a->coordinator, b->coordinator, 32));
    CHECK(a->quorum == b->quorum && a->replication == b->replication);
    CHECK(admin || (a->access == b->access && a->default_permissions == b->default_permissions));

    CHECK(a->invite_count == b->invite_count);
    for (int i = 0; i < a->invite_count; i++) {
        OgInvite x = a->invites[i], y = b->invites[i];
        bool valid = i == OPEN || (i == BOUND && player >= 0 && !memcmp(x.bound_key, a->members[player].key, 32));
        CHECK(x.uses == y.uses || (joined && valid && y.uses == x.uses + 1 && y.uses <= y.max_uses));
        CHECK(x.revoked == y.revoked || admin);
        CHECK(!memcmp(x.token_hash, y.token_hash, 32));
        CHECK(!memcmp(x.bound_key, y.bound_key, 32) || /* a new key of this player */
              (player >= 0 && !memcmp(x.bound_key, a->members[player].key, 32) &&
               !memcmp(y.bound_key, b->members[player].key, 32)));
        CHECK(x.expires == y.expires && x.role == y.role && x.max_uses == y.max_uses);
    }

    CHECK(b->member_count == a->member_count + added || (admin && b->member_count == a->member_count + 1));
    CHECK(!added || b->members[a->member_count].role == given);
    for (int i = 0; i < a->member_count; i++) {
        const OgMember *x = &a->members[i], *y = &b->members[i];
        bool mine = i == player, below = !mine && x->role < role;
        CHECK(mine || !memcmp(x->key, y->key, 32));
        CHECK(x->role == y->role || (admin && below && y->role < role) ||
              (joined && mine && x->role == OG_ROLE_NONE && y->role == given));
        CHECK(x->banned == y->banned || (moderator && below));
        CHECK(x->friend_ == y->friend_ || admin);
        CHECK(mine || (x->x == y->x && x->y == y->y && x->z == y->z));
        CHECK(mine || (x->life.cash == y->life.cash && x->life.energy == y->life.energy));
        bool chest = mine && (did(act, OG_ACT_BUILD_DEPOSIT) || did(act, OG_ACT_BUILD_WITHDRAW));
        CHECK(member || chest || !memcmp(x->inventory, y->inventory, sizeof(x->inventory)));
        for (int m = 0; m < OG_MAT_COUNT; m++) CHECK(mine || y->inventory[m] >= x->inventory[m]);
    }

    uint32_t blocks = did(act, OG_ACT_BLUEPRINT_PLACE) ? OG_BLUEPRINT_BLOCKS : 1;
    CHECK(b->edit_count == a->edit_count || (member && b->edit_count - a->edit_count <= blocks));
    check_society(a, b, player, role, act);
    for (uint32_t i = 0; i < a->edit_count; i++) {
        const OgEdit *x = &a->edits[i], *y = og_world_edit(b, x->kind, x->x, x->y, x->z);
        CHECK(y);
        if (!y) return;
        if (x->kind == OG_EDIT_BUILD) check_block(a, x, y, player, role, act);
        else CHECK(member || (x->value == y->value && x->height == y->height));
        if (x->kind == OG_EDIT_BLOCK && x->value && x->owner != player)
            CHECK(admin || (x->value == y->value && x->owner == y->owner));
    }
}

/* Who was not let in learns nothing about the world, its players, or their chat. A
 * player who has left may still hear that a computation is no longer needed. */
static void check_secrets(const Conn *c) {
    static const uint8_t open_types[] = {M_REJECT, M_REDIRECT, M_PEER_STATUS, M_VOTE, M_RELEASE,
                                         M_RELEASE_REJECT, M_UPDATE_RESPONSE, M_TASK_CANCEL};
    for (size_t i = 0; i < c->send_count; i++) {
        const Fragment *f = &c->sendq[(c->send_head + i) % c->send_cap];
        if (f->data[13] | f->data[14] | f->data[15] | f->data[16]) continue; /* not the first part */
        CHECK(memchr(open_types, f->data[17], sizeof(open_types)) != NULL);
    }
}

/* ---------- Everybody against the host ---------- */

static OgSession *open_host(void) {
    start->access = (uint8_t)pick(4);
    start->quorum = pick(4) == 0;
    OgSession *s = og_session_create(start, NULL, &people[P_OWNER], config());
    if (!s) exit(1);
    silence(s);
    if (!og_session_host(s, 0)) exit(1);
    share(s);
    return s;
}

/* Other players compute parts of the landscape, but they cannot change it. */
static void landscape(OgSession *s) {
    int32_t x = (int32_t)pick(3) - 1, z = (int32_t)pick(3) - 1;
    OgTerrain got, right;
    uint8_t a[32], b[32];
    if (!og_session_terrain(s, x, z, &got)) return;
    og_generate_terrain(&right, s->world->seed, x, z);
    og_terrain_hash(&got, a);
    og_terrain_hash(&right, b);
    CHECK(!memcmp(a, b, 32));
}

/* A player looks after a region. The host asks that player about actions of others,
 * and the answer starts such an action. */
static int whose_action(const OgSession *s, const bool waiting[64], int sender) {
    for (int i = 0; i < 64; i++)
        if (waiting[i] && !s->pending[i].used) return s->pending[i].actor;
    return sender;
}

/* The action that a message has carried out, or an earlier one that waited for an answer. */
static OgAction carried_out(const OgSession *s, const bool waiting[64], const OgWriter *w) {
    OgAction a;
    memset(&a, 0, sizeof(a));
    for (int i = 0; i < 64; i++) if (waiting[i] && !s->pending[i].used) return s->pending[i].action;
    if (w->len < 13 || w->data[0] != M_ACTION) return a;
    OgReader r = og_reader(w->data + 13, w->len - 13); /* after the number and the epoch */
    action_decode(&r, &a);
    return a;
}

static void to_host(void) {
    size_t memory = og_mem_stats().current;
    OgSession *s = open_host();
    for (int i = P_ADMIN; i <= P_VISITOR; i++) connection(s, i, PLAYING);
    for (int n = 0; n < 40 && s->coordinator; n++) {
        int person = P_ADMIN + (int)pick(P_COUNT);
        int kind = person < P_BANNED && pick(4) ? PLAYING : pick(2) ? KNOCKING : SEARCHING;
        Conn *c = connection(s, person, kind);
        int player = og_world_member(s->world, c->key);
        bool playing = c->admitted; /* perhaps since an earlier message */
        if (playing && (player < 0 || s->world->members[player].banned)) {
            net_drop(s, c, false); /* a new key or a ban */
            net_reap(s);
            continue;
        }
        if (!pick(4)) landscape(s);
        if (!pick(32)) (void)og_session_upgrade_propose(s, "9.9.9");

        OgWriter w;
        bool waiting[64];
        uint8_t type = !c->release_verified ? M_RELEASE : !playing ? M_JOIN : task_of(s, c) ? M_TASK_RESULT : M_ACTION;
        put_message(&w, s, c, person, pick(2) ? type : 0);
        for (int i = 0; i < 64; i++) waiting[i] = s->pending[i].used;
        if (!og_world_copy(before, s->world)) exit(1);
        deliver(s, c, &w);

        CHECK(og_world_validate(s->world) && og_world_validate(s->replicated));
        CHECK(!memcmp(s->world->head, s->replicated->head, 32));
        bool joined = !playing && c->admitted;
        int actor = whose_action(s, waiting, player);
        uint8_t role = playing ? before->members[actor].role : OG_ROLE_NONE;
        OgAction act = carried_out(s, waiting, &w);
        if (act.type == OG_ACT_CIV && before->civ->rng != s->world->civ->rng) {
            /* The player has tried it out beforehand, but it turns out differently. */
            int target = og_world_member(before, act.target);
            CivAction deed = {act.material, act.x, act.y, act.z, act.amount, act.text, target};
            const char *why;
            CHECK(og_world_copy(life, before) && og_civ_apply(life, actor, &deed, &why));
            CHECK(life->civ->rng != s->world->civ->rng);
        }
        check_rights(before, s->world, playing || joined ? actor : -1, role, joined, &act);
        if (joined) {
            CHECK(kind != SEARCHING && w.data[0] == M_JOIN);
            for (int i = 0; i < MAX_CONNS; i++) CHECK(s->conns[i] == c || !plays_as(s->conns[i], c->key));
            bool invited = used_invitation(before, s->world);
            bool known = player >= 0 && before->members[player].role != OG_ROLE_NONE;
            CHECK(player < 0 || !before->members[player].banned);
            CHECK(known || before->access == OG_ACCESS_PUBLIC || (before->access == OG_ACCESS_INVITE && invited));
            bool trusted = known && before->members[player].role >= OG_ROLE_ADMIN;
            CHECK(trusted || before->access != OG_ACCESS_PRIVATE);
            CHECK(trusted || before->access != OG_ACCESS_FRIENDS || before->members[player].friend_);
        }
        if (!playing && !joined) check_secrets(c);
        check_piece();
        og_writer_free(&w);
        drain(s);
    }
    for (int i = 0; i < 3; i++) frame(s);
    if (!pick(8)) play(s->world);
    put_down(s);
    CHECK(og_mem_stats().current == memory);
}

/* ---------- Dishonest helpers ---------- */

/* Others compute the landscape for the host. Results that differ are computed again. */
static void to_requester(void) {
    size_t memory = og_mem_stats().current;
    OgSession *s = open_host();
    OgWriter w;
    for (int n = 0; n < 60; n++) {
        int person = P_ADMIN + (int)pick(P_VISITOR);
        Conn *c = connection(s, person, PLAYING);
        c->release_verified = c->contribution.contribute_compute = true;
        landscape(s);
        put_message(&w, s, c, person, pick(16) ? M_TASK_RESULT : M_TASK_REFUSE);
        deliver(s, c, &w);
        og_writer_free(&w);
        if (!pick(4)) og_session_update(s, 0.05);
        drain(s);
    }

    /* In the end, everybody is honest and the work gets done. */
    OgTerrain terrain;
    bool done = false;
    for (double end = og_time() + 10; !done && og_time() < end;) {
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *c = s->conns[i];
            const Task *t = c ? task_of(s, c) : NULL;
            if (!t) continue;
            msg_init(&w, M_TASK_RESULT);
            og_put_u64(&w, t->id);
            og_put_u32(&w, t->attempt);
            og_generate_terrain(&terrain, s->world->seed, t->cx, t->cz);
            (void)og_terrain_encode(&terrain, &w);
            session_receive(s, c, w.data, w.len, true);
            og_writer_free(&w);
        }
        og_session_update(s, 0.05);
        drain(s);
        done = true;
        for (int32_t i = 0; i < 9; i++) done &= og_session_terrain(s, i % 3 - 1, i / 3 - 1, &terrain);
        landscape(s);
    }
    CHECK(done);
    put_down(s);
    CHECK(og_mem_stats().current == memory);
}

/* ---------- A dishonest host and others against a guest ---------- */

static OgSocket *nobody; /* receives the packets of the first attempt to join */

static Conn *host_of(OgSession *s) {
    Conn *c = connection(s, P_OWNER, PLAYING);
    c->release_verified = true;
    s->server_conn = c->local_id;
    s->coordinator = s->election = s->rejected = s->incompatible = false;
    s->last_coordinator_seen = og_time();
    return c;
}

static void to_guest(void) {
    if (!nobody) nobody = og_udp_open(0, true, false);
    if (!nobody) exit(1);
    size_t memory = og_mem_stats().current;
    char address[64];
    og_addr_format((OgAddr){LOOPBACK, og_udp_port(nobody)}, address, sizeof(address));
    OgSession *s = og_session_join(address, &people[P_MEMBER], NULL, config());
    if (!s) exit(1);
    silence(s);
    for (int i = 0; i < MAX_CONNS; i++) if (s->conns[i]) s->conns[i]->state = C_CLOSED;
    net_reap(s);
    share(s);

    /* The guest has not seen a world yet. Send the first one through the same way. */
    og_world_copy(s->world, start);
    OgWriter w;
    msg_init(&w, M_WELCOME);
    put_world(&w, s, &people[P_OWNER], true);
    session_receive(s, host_of(s), w.data, w.len, true);
    og_writer_free(&w);
    CHECK(s->ready && !s->coordinator);

    static const uint8_t usual[] = {M_PLAYERS, M_PLAYERS, M_DELTA, M_UPDATE_RESPONSE};
    for (int n = 0; n < 40 && s->ready; n++) {
        Conn *host = host_of(s);
        bool from_host = pick(4) != 0;
        int person = from_host ? P_OWNER : P_ADMIN + (int)pick(P_COUNT);
        Conn *c = from_host ? host : connection(s, person, pick(2) ? SEARCHING : KNOCKING);
        uint8_t was[32], is[32];
        put_message(&w, s, c, person, pick(3) ? 0 : usual[pick(sizeof(usual))]);
        world_hash(was, s->world);
        deliver(s, c, &w);
        CHECK(og_world_validate(s->world) && og_world_validate(s->replicated));
        if (!from_host) {
            world_hash(is, s->world);
            CHECK(!memcmp(was, is, 32));
            CHECK(s->server_conn == host->local_id && host->state == C_ESTABLISHED);
            CHECK(!s->rejected && !s->incompatible && !s->coordinator);
        }
        check_piece();
        og_writer_free(&w);
        drain(s);
        if (!pick(8)) frame(s);
    }
    if (!pick(4)) play(s->world);
    put_down(s);
    CHECK(og_mem_stats().current == memory);
}

/* ---------- Damage below the messages ---------- */

static void send_frame(OgSession *s, Conn *c, const OgWriter *plain) {
    static uint64_t counter;
    enum { HEADER = 19, TAG = 16 };
    uint8_t packet[HEADER + TAG + NET_INNER], nonce[24] = {1};
    if (!plain->len || plain->len > NET_INNER - HEADER - TAG) return;
    counter++;
    memcpy(packet, "OG\5", 3);
    for (int i = 0; i < 8; i++) {
        packet[3 + i] = (uint8_t)(c->local_id >> (8 * i));
        packet[11 + i] = nonce[16 + i] = (uint8_t)(counter >> (8 * i));
    }
    crypto_aead_lock(packet + HEADER + TAG, packet + HEADER, c->rx_key, nonce, packet, HEADER,
                     plain->data, plain->len);
    uint8_t *data = exact(packet, HEADER + TAG + plain->len);
    net_receive_relayed(s, (OgAddr){LOOPBACK, 9}, c->key, data, HEADER + TAG + plain->len);
    if (!pick(4)) { /* somebody repeats the packet */
        uint64_t rejected = s->stats.packets_rejected;
        net_receive_relayed(s, (OgAddr){LOOPBACK, 9}, c->key, data, HEADER + TAG + plain->len);
        CHECK(s->stats.packets_rejected == rejected + 1);
    }
    free(data);
}

/* Parts of one message that contradict each other. */
static void send_odd_parts(OgSession *s, Conn *c) {
    static const uint8_t zero[NET_FRAGMENT] = {0};
    bool reliable = pick(2) != 0;
    uint32_t id = (uint32_t)next_random() | 1, size = 1 + pick(3 * NET_FRAGMENT), offset = 0;
    for (uint32_t n = 2 + pick(5); n && c->state == C_ESTABLISHED; n--) {
        uint32_t claimed = pick(3) ? size : size + pick(NET_FRAGMENT);
        uint32_t count = (claimed + NET_FRAGMENT - 1) / NET_FRAGMENT, part = pick(count + !pick(4));
        uint32_t rest = NET_FRAGMENT;
        if (reliable) rest = claimed > offset ? claimed - offset : 0;
        else if (part < count) rest = claimed - part * NET_FRAGMENT;
        uint32_t len = rest && pick(8) ? OG_MIN((uint32_t)NET_FRAGMENT, rest) : 1 + pick(NET_FRAGMENT);
        OgWriter f;
        og_writer_init(&f, 4096);
        og_put_u8(&f, reliable ? 1 : 3);
        if (reliable) og_put_u32(&f, c->recv_seq);
        og_put_u32(&f, id);
        og_put_u32(&f, claimed);
        if (reliable) og_put_u32(&f, pick(8) ? offset : pick(claimed + 2));
        else {
            og_put_u16(&f, (uint16_t)part);
            og_put_u16(&f, (uint16_t)count);
        }
        og_put(&f, zero, len);
        offset += len;
        send_frame(s, c, &f);
        og_writer_free(&f);
    }
}

static void to_transport(void) {
    size_t memory = og_mem_stats().current;
    OgSession *s = open_host();
    s->world->quorum = false;
    for (int n = 0; n < 30 && s->coordinator; n++) {
        Conn *c = connection(s, P_VISITOR, PLAYING);
        int member = og_world_member(s->world, c->key);
        if (member < 0) break; /* a new key */
        c->release_verified = true;

        OgWriter message, f;
        put_message(&message, s, c, P_VISITOR, pick(2) ? M_ACTION : 0);
        if (!og_world_copy(before, s->world)) exit(1);
        size_t part = NET_FRAGMENT, count = (message.len + part - 1) / part;
        bool reliable = pick(3) != 0;
        uint32_t id = 1 + pick(1000);
        for (size_t i = 0; i < count && i < 40 && c->state == C_ESTABLISHED; i++) {
            size_t offset = i * part;
            og_writer_init(&f, 4096);
            og_put_u8(&f, reliable ? 1 : 3);
            if (reliable) og_put_u32(&f, c->recv_seq + (pick(8) ? 0 : pick(4)));
            og_put_u32(&f, id);
            og_put_u32(&f, (uint32_t)message.len + (pick(16) ? 0 : pick(40)));
            if (reliable) og_put_u32(&f, (uint32_t)offset);
            else {
                og_put_u16(&f, (uint16_t)i);
                og_put_u16(&f, (uint16_t)count);
            }
            og_put(&f, message.data + offset, OG_MIN(part, message.len - offset));
            if (!pick(4)) damage(&f);
            send_frame(s, c, &f);
            og_writer_free(&f);
        }
        og_writer_free(&message);
        if (!pick(4)) send_odd_parts(s, c);

        /* Confirm what the host has sent, and more than that. */
        for (size_t i = 0; i < c->send_count; i++)
            c->sendq[(c->send_head + i) % c->send_cap].tries = pick(4) ? 1 : 0;
        for (uint32_t i = pick(3); i && c->state == C_ESTABLISHED; i--) {
            og_writer_init(&f, 256);
            uint8_t type = (uint8_t)(pick(8) ? 2 + pick(4) : next_random());
            og_put_u8(&f, type);
            if (type == 2) {
                uint32_t first = c->send_count ? c->sendq[c->send_head].seq : c->send_seq;
                og_put_u32(&f, first + (pick(4) ? pick((uint32_t)c->send_count + 2) : (uint32_t)odd_number()));
                og_put_u64(&f, next_random());
            }
            og_put_u64(&f, next_random());
            if (!pick(3)) damage(&f);
            send_frame(s, c, &f);
            og_writer_free(&f);
        }
        CHECK(og_world_validate(s->world));
        check_rights(before, s->world, member, OG_ROLE_VISITOR, false, NULL);
        if (!pick(4)) drain(s);
        else net_reap(s);
    }
    put_down(s);
    CHECK(og_mem_stats().current == memory);
}

/* ---------- Dishonest handshakes ---------- */

enum { HELLO = 600, COOKIE = 98 };

/* What a stranger has sent to the host, and what came back. */
static uint64_t knocks, answers;

/* Packets take a moment, even on the same computer. Wait until this many arrived in
 * total. */
static void arrive(OgSession *s, uint64_t total) {
    for (double end = og_time() + 2; s->stats.packets_received < total && og_time() < end;) net_poll(s);
}

/* Every changed packet needs its own cookie, so ask the host for one first. */
static void knock(OgSession *host, const OgSession *guest, OgSocket *stranger, uint8_t hello[HELLO]) {
    uint8_t answer[NET_PACKET];
    OgAddr source;
    arrive(host, guest->stats.packets_sent + knocks);
    for (int i = 0; i < 2; i++) {
        uint64_t sent = host->stats.packets_sent;
        og_udp_send(stranger, (OgAddr){LOOPBACK, og_udp_port(host->socket)}, hello, HELLO);
        arrive(host, guest->stats.packets_sent + ++knocks);
        if (host->stats.packets_sent == sent) return;
        int n = 0;
        for (double end = og_time() + 2; n <= 0 && og_time() < end;)
            n = og_udp_recv(stranger, &source, answer, sizeof(answer));
        answers++;
        if (n != 27) return;
        memcpy(hello + COOKIE, answer + 11, 16);
    }
}

/* Both sides handle everything that the other side has sent. */
static void talk(OgSession *guest, OgSession *host) {
    for (int i = 0; i < 40 && !guest->ready && !guest->rejected && !guest->incompatible; i++) {
        og_session_update(guest, 0.05);
        arrive(host, guest->stats.packets_sent + knocks);
        og_session_update(host, 0.05);
        arrive(guest, host->stats.packets_sent - answers);
    }
}

/* The engine signs whatever it believes about itself. */
static void modify(OgSession *s) {
    for (uint32_t n = 1 + pick(2); n; n--) {
        if (pick(4)) alter_release(&s->release);
        else if (pick(2)) s->network.id[pick(32)] ^= 1;
        else s->content = small_or_odd(4);
    }
}

static void to_handshake(void) {
    size_t memory = og_mem_stats().current;
    OgSession *host = open_host();
    Bucket *limits[] = {&host->upload, &host->download, &host->incoming, &host->handshake_rate};
    for (size_t i = 0; i < OG_ARRAY_LEN(limits); i++) bucket_init(limits[i], 1e9, 1e9);
    OgAddr door = {LOOPBACK, og_udp_port(host->socket)};
    char address[512];
    bool pinned = pick(2);
    if (pinned && !og_session_address(host, address, sizeof(address))) exit(1);
    if (!pinned) og_addr_format(door, address, sizeof(address));
    int person = pick(8) ? P_ADMIN + (int)pick(P_COUNT) : P_OWNER;
    OgSession *guest = og_session_join(address, &people[person], NULL, config());
    OgSocket *stranger = og_udp_open(0, true, false);
    if (!guest || !stranger) exit(1);

    uint8_t honest_hello[HELLO], hello[HELLO];
    for (int i = 0; i < MAX_CONNS; i++) if (guest->conns[i]) memcpy(honest_hello, guest->conns[i]->hello, HELLO);
    bool flood = !pick(4);
    knocks = answers = 0;
    for (int n = 0; n < 30; n++) {
        memcpy(hello, honest_hello, HELLO);
        if (flood) hello[3] = (uint8_t)(n + 1); /* another connection */
        for (uint32_t i = flood ? 0 : pick(4); i; i--) {
            uint8_t *byte = &hello[pick(4) ? 3 + pick(200) : pick(HELLO)];
            *byte = (uint8_t)(pick(2) ? *byte + 1u : next_random());
        }
        knock(host, guest, stranger, hello);
    }
    unsigned half_open = 0;
    for (int i = 0; i < MAX_CONNS; i++) {
        CHECK(!host->conns[i] || host->conns[i]->state != C_ESTABLISHED);
        if (host->conns[i]) half_open++;
        if (host->conns[i]) host->conns[i]->state = C_CLOSED;
    }
    bool refused = person == P_BANNED || person == P_OWNER;
    CHECK(half_open <= 16 && (!flood || half_open == (refused ? 0u : 16u)));
    net_reap(host);

    bool forged_host = pick(2) != 0, forged = pick(4) != 0;
    OgSession *honest = forged_host ? guest : host, *other = forged_host ? host : guest;
    if (forged) modify(other);
    if (!forged_host) { /* begin again with the new data */
        for (int i = 0; i < MAX_CONNS; i++) if (guest->conns[i]) guest->conns[i]->state = C_CLOSED;
        net_reap(guest);
        Conn *c = net_connect(guest, door, pinned ? host->identity.public_key : NULL, (uint8_t)(1 + pick(3)), false);
        if (c) guest->server_conn = c->local_id;
    }
    talk(guest, host);
    bool inside = guest->ready;
    for (int i = 0; i < MAX_CONNS && !forged_host; i++)
        if (host->conns[i] && host->conns[i]->admitted) inside = true;
    if (!forged && person == P_ADMIN && forged_host) CHECK(inside);
    if (inside) {
        CHECK(!refused);
        if (other->release.protocol_max > OG_PROTOCOL_LEGACY)
            CHECK(compat_check_peer(honest, &other->release, PURPOSE_JOIN) == OG_COMPAT_OK &&
                  !memcmp(honest->network.id, other->network.id, 32));
    }
    CHECK(og_world_validate(host->world) && (!guest->ready || og_world_validate(guest->world)));
    og_udp_close(stranger);
    put_down(guest);
    put_down(host);
    CHECK(og_mem_stats().current == memory);
}

/* ---------- A bad connection ---------- */

typedef struct { uint8_t data[NET_PACKET]; int len; } Packet;

/* Packets between two players are lost, damaged, repeated, and overtake each other. */
static void carry(OgSocket *in, OgSocket *out, OgAddr *from, OgAddr to, Packet late[8]) {
    uint8_t data[NET_PACKET];
    OgAddr source;
    int n;
    while ((n = og_udp_recv(in, &source, data, sizeof(data))) > 0) {
        *from = source;
        Packet *p = &late[pick(8)];
        if (p->len && to.port) og_udp_send(out, to, p->data, (size_t)p->len);
        memcpy(p->data, data, (size_t)n);
        p->len = n;
        if (!to.port) continue;
        for (uint32_t i = pick(3); i; i--) {
            OgWriter w;
            og_writer_init(&w, 4096);
            og_put(&w, data, (size_t)n);
            damage(&w);
            if (w.len && w.len <= NET_PACKET) og_udp_send(out, to, w.data, w.len);
            og_writer_free(&w);
        }
        if (pick(8)) og_udp_send(out, to, data, (size_t)n);
    }
}

/* In every other case, both players use a relay, and the line to it is bad. */
static void bad_connection(void) {
    size_t memory = og_mem_stats().current;
    start->access = OG_ACCESS_PUBLIC;
    start->quorum = false;
    OgRelayConfig loopback = {.loopback_only = true};
    OgRelay *relay = part_case % 2 ? og_relay_open(&loopback) : NULL;
    OgSessionConfig c = *config();
    c.use_relay = relay != NULL;
    c.relay = (OgAddr){LOOPBACK, og_relay_port(relay)};
    OgSession *host = og_session_create(start, NULL, &people[P_OWNER], &c);
    if (!host || !og_session_host(host, 0)) exit(1);
    OgAddr door = relay ? c.relay : (OgAddr){LOOPBACK, og_udp_port(host->socket)};

    OgSocket *front = og_udp_open(0, true, false), *back = og_udp_open(0, true, false);
    if (!front || !back) exit(1);
    OgAddr entry = {LOOPBACK, og_udp_port(front)};
    char address[512];
    if (relay) {
        c.relay = entry;
        if (!og_session_address(host, address, sizeof(address))) exit(1);
    } else og_addr_format(entry, address, sizeof(address));
    OgSession *guest = og_session_join(address, &people[P_STRANGER], NULL, &c);
    if (!guest) exit(1);
    guest->config.relay = c.relay;

    OgAddr player = {0, 0}, unused = {0, 0};
    Packet late[2][8];
    memset(late, 0, sizeof(late));
    bool together = false, given = false;
    double last = og_time();
    for (double end = last + 25; og_time() < end && !together;) {
        double now = og_time();
        og_session_update(host, now - last);
        og_session_update(guest, now - last);
        og_relay_poll(relay);
        last = now;
        carry(front, back, &player, door, late[0]);
        carry(back, front, &unused, player, late[1]);
        if (guest->ready && !given) {
            OgAction a;
            memset(&a, 0, sizeof(a));
            a.type = OG_ACT_TRANSFER;
            a.material = OG_MAT_WOOD;
            a.amount = 1;
            memcpy(a.target, people[P_MEMBER].public_key, 32);
            given = og_session_action(guest, &a);
        }
        const OgMember *m = &guest->world->members[P_MEMBER];
        together = given && m->inventory[OG_MAT_WOOD] == start->members[P_MEMBER].inventory[OG_MAT_WOOD] + 1 &&
                   !memcmp(guest->world->head, host->world->head, 32);
        og_sleep_ms(1);
    }
    CHECK(together);
    CHECK(host->world->member_count == P_COUNT + 1);
    CHECK(host->stats.packets_rejected + guest->stats.packets_rejected > 0);
    if (relay) {
        OgRelayStats stats;
        og_relay_stats(relay, &stats);
        CHECK(stats.clients == 2 && stats.forwarded_packets > 0 && stats.rejected_packets > 0);
    }
    put_down(guest);
    put_down(host);
    og_relay_close(relay);
    og_udp_close(front);
    og_udp_close(back);
    CHECK(og_mem_stats().current == memory);
}

int main(int argc, char **argv) {
    static const Part parts[] = {
        {"host", 1200, to_host},
        {"helpers", 200, to_requester},
        {"guest", 400, to_guest},
        {"transport", 400, to_transport},
        {"handshake", 200, to_handshake},
        {"connection", 6, bad_connection},
    };
    prepare();
    memset(piece, 0x42, sizeof(piece));
    og_hash(piece_hash, piece, sizeof(piece));
    return run_parts(parts, OG_ARRAY_LEN(parts), argc, argv);
}
