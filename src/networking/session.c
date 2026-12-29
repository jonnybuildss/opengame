#include "internal.h"
#include "og/city.h"
#include "og/civ.h"
#include "og/session_ext.h"

bool same_key(const uint8_t *a, const uint8_t *b) {
    return a && b && memcmp(a, b, 32) == 0;
}

void hash_parts(uint8_t out[32], const void *a, size_t an, const void *b, size_t bn) {
    crypto_blake2b_ctx h;
    crypto_blake2b_init(&h, 32);
    if (an) crypto_blake2b_update(&h, (const uint8_t *)a, an);
    if (bn) crypto_blake2b_update(&h, (const uint8_t *)b, bn);
    crypto_blake2b_final(&h, out);
}

void bucket_init(Bucket *b, double rate, double burst) {
    b->rate = rate; b->burst = burst; b->tokens = burst; b->last = og_time();
}

void bucket_rate(Bucket *b, double rate, double burst) {
    bucket_take(b, 0);
    b->rate = rate;
    b->burst = burst;
    if (b->tokens > burst) b->tokens = burst;
}

bool bucket_take(Bucket *b, double amount) {
    double now = og_time();
    if (now > b->last) {
        b->tokens = OG_MIN(b->burst, b->tokens + (now - b->last) * b->rate);
        b->last = now;
    }
    if (b->tokens < amount) return false;
    b->tokens -= amount;
    return true;
}

double kbps_bytes(uint32_t kbps) {
    return (double)kbps * 1000.0 / 8.0;
}

void session_status(OgSession *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s->status, sizeof(s->status), fmt, ap);
    va_end(ap);
}

void session_event(OgSession *s, const char *fmt, ...) {
    if (s->message_count == 32) {
        s->message_head = (s->message_head + 1) % 32;
        s->message_count--;
    }
    unsigned slot = (s->message_head + s->message_count) % 32;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s->messages[slot], sizeof(s->messages[slot]), fmt, ap);
    va_end(ap);
    s->message_count++;
}

int local_index(const OgSession *s) {
    return s && s->world ? og_world_member(s->world, s->identity.public_key) : -1;
}

void og_contribution_defaults(OgContribution *c) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->cpu_percent = 25;
    c->memory_mb = 32;
    c->storage_mb = 64;
    c->upload_kbps = 8192;
    c->download_kbps = 16384;
    c->worker_threads = 2;
}

void og_session_config_defaults(OgSessionConfig *c) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->port = OG_DEFAULT_PORT;
    c->discovery = true;
    c->disk_limit = 256ull * 1024 * 1024;
    c->tick_rate = 30;
}

static OgContribution sanitize(const OgContribution *in) {
    OgContribution c;
    if (in) c = *in;
    else og_contribution_defaults(&c);
    c.cpu_percent = OG_CLAMP(c.cpu_percent, 1u, 100u);
    c.worker_threads = OG_CLAMP(c.worker_threads, 1u, (unsigned)MAX_WORKERS);
    c.memory_mb = OG_CLAMP(c.memory_mb, 1u, 1024u);
    c.storage_mb = OG_MIN(c.storage_mb, 1024u * 1024u);
    if (!c.upload_kbps) c.upload_kbps = 64;
    if (!c.download_kbps) c.download_kbps = 64;
    c.upload_kbps = OG_MIN(c.upload_kbps, 1000000u);
    c.download_kbps = OG_MIN(c.download_kbps, 1000000u);
    return c;
}

static OgSession *allocate_session(const OgIdentity *identity, const OgSessionConfig *config) {
    if (!identity || !og_text_valid(identity->name, sizeof(identity->name), false)) return NULL;
    OgSession *s = (OgSession *)og_calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->world = og_world_new();
    s->replicated = og_world_new();
    s->conflict = og_world_new();
    if (!s->world || !s->replicated || !s->conflict || !og_random(s->cookie_secret, 32)) {
        og_world_delete(s->world); og_world_delete(s->replicated); og_world_delete(s->conflict);
        og_free(s);
        return NULL;
    }
    s->identity = *identity;
    if (config) s->config = *config;
    else og_session_config_defaults(&s->config);
    if (!s->config.tick_rate) s->config.tick_rate = 30;
    s->config.tick_rate = OG_CLAMP(s->config.tick_rate, 1u, 120u);
    if (!s->config.disk_limit) s->config.disk_limit = 256ull * 1024 * 1024;
    if (!compat_session_init(s)) {
        compat_session_free(s);
        og_world_delete(s->world); og_world_delete(s->replicated); og_world_delete(s->conflict);
        og_wipe(s, sizeof(*s));
        og_free(s);
        return NULL;
    }
    og_contribution_defaults(&s->contribution);
    bucket_init(&s->incoming, 4000, 8000);
    bucket_init(&s->handshake_rate, 20, 40);
    double up = kbps_bytes(s->contribution.upload_kbps);
    double down = kbps_bytes(s->contribution.download_kbps);
    bucket_init(&s->upload, up, OG_MAX(up / 4, 4800));
    bucket_init(&s->download, down, OG_MAX(down / 4, 4800));
    s->now = og_time();
    s->last_save = s->last_checkpoint = s->rate_time = s->now;
    s->next_task = 1;
    s->next_pending = 1;
    s->action_seq = 1;
    s->move_seq = 1;
    return s;
}

static void init_players(OgSession *s) {
    for (int i = 0; i < OG_MAX_MEMBERS; i++) {
        PlayerRuntime *p = &s->players[i];
        if (i < s->world->member_count) {
            OgMember *m = &s->world->members[i];
            p->from = p->to = (OgVec3){m->x, m->y, m->z};
            p->from_yaw = p->to_yaw = m->yaw;
            p->from_pitch = p->to_pitch = m->pitch;
        }
        p->move_budget = 2.0;
        p->region = -1;
    }
    int me = local_index(s);
    if (me >= 0) s->players[me].online = true;
}

OgSession *og_session_create(const OgWorld *world, OgPersistence *persistence,
                             const OgIdentity *identity, const OgSessionConfig *config) {
    if (!world || !identity || !og_world_validate(world)) return NULL;
    int me = og_world_member(world, identity->public_key);
    if (me < 0 || world->members[me].banned || world->members[me].role < OG_ROLE_MEMBER) return NULL;
    OgSession *s = allocate_session(identity, config);
    if (!s) return NULL;
    og_world_copy(s->world, world);
    og_world_copy(s->replicated, world);
    for (int i = 0; i < s->world->member_count; i++) {
        OgMember *m = &s->world->members[i];
        OgVec3 p = {m->x, m->y, m->z};
        OgVec3 safe = og_city_safe_position(s->world, p);
        if (m->life.driving && og_car_blocked(s->world, p, m->yaw, i)) {
            OgVec3 out;
            if (!og_car_exit(s->world, p, m->yaw, &out)) out = safe;
            m->life.driving = 0;
            m->life.has_car = 0; /* return an obstructed car to its original parking space */
            safe = out;
        }
        if (safe.x != p.x || safe.y != p.y || safe.z != p.z ||
            m->life.driving != s->replicated->members[i].life.driving) {
            m->x = safe.x; m->y = safe.y; m->z = safe.z;
            s->replicated->members[i] = *m;
            s->movement_dirty = true;
        }
    }
    if (world->content_version >= s->release.content_min && world->content_version <= s->release.content_max)
        s->content = world->content_version;
    if (persistence) {
        OgWorldBinding binding;
        int bound = og_binding_read(og_persistence_directory(persistence), &binding);
        if (bound < 0 || (bound > 0 && (!og_equal(binding.network, s->network.id, 32) ||
                                        binding.content_version < s->release.content_min ||
                                        binding.content_version > s->release.content_max))) {
            compat_session_free(s);
            og_world_delete(s->world); og_world_delete(s->replicated); og_world_delete(s->conflict);
            og_wipe(s, sizeof(*s));
            og_free(s);
            return NULL;
        }
        if (bound > 0) s->content = binding.content_version;
    }
    s->persistence = persistence;
    s->coordinator = true;
    s->ready = true;
    s->writable = true;
    memcpy(s->world_id, world->id, 16);
    memcpy(s->owner_key, world->owner, 32);
    s->known_world = s->known_owner = true;
    s->highest_epoch = world->epoch;

    authority_alone(s, world->epoch, world->sequence);

    if (!same_key(world->coordinator, identity->public_key)) {
        /* Resuming a saved replica: the local player becomes coordinator only
         * after checking for surviving peers when hosting starts. */
        s->world->epoch++;
        memcpy(s->world->coordinator, identity->public_key, 32);
        s->highest_epoch = s->world->epoch;
    }
    init_players(s);
    if (s->world->epoch != s->replicated->epoch) {
        if (!commit_world(s, (const uint8_t *)"resume", 6)) {
            compat_session_free(s);
            og_world_delete(s->world); og_world_delete(s->replicated); og_world_delete(s->conflict);
            og_wipe(s, sizeof(*s));
            og_free(s);
            return NULL;
        }
    }
    session_status(s, "Local world ready");
    return s;
}

OgRouterState og_session_internet(const OgSession *s, OgAddr *outside) {
    if (s && s->hosting && s->config.outside.ip && s->config.outside.port) {
        if (outside) *outside = s->config.outside;
        return OG_ROUTER_OPEN;
    }
    return og_router_state(s ? s->router : NULL, outside);
}

/* Address and invitation text encoding. */
enum { ADDR_INVITE = 1, ADDR_RELAY = 2, ADDR_OUTSIDE = 4 };

typedef struct {
    OgAddr addr, relay, outside;
    uint8_t host[32];
    uint8_t world[16];
    uint8_t token[32];
    bool pinned, invited, relayed;
    uint64_t expires;
    uint8_t role;
} JoinInfo;

static bool encode_join(OgSession *s, const uint8_t *token, uint64_t expires, uint8_t role,
                        char *out, size_t cap) {
    if (!s || !out || !s->socket) return false;
    OgWriter w;
    og_writer_init(&w, 256);
    uint8_t flags = (uint8_t)((token ? ADDR_INVITE : 0) | (s->config.use_relay ? ADDR_RELAY : 0));
    uint32_t ip = s->config.loopback_only ? 0x7f000001u : og_local_ip();
    if (!ip) ip = 0x7f000001u;
    /* Game versions up to 0.2.1 cannot read an invitation with two addresses. */
    OgAddr outside;
    if (og_session_internet(s, &outside) == OG_ROUTER_OPEN &&
        !og_addr_equal(outside, (OgAddr){ip, og_udp_port(s->socket)})) flags |= ADDR_OUTSIDE;
    og_put_u8(&w, flags);
    og_put_u32(&w, ip);
    og_put_u16(&w, og_udp_port(s->socket));
    og_put(&w, s->identity.public_key, 32);
    og_put(&w, s->world_id, 16);
    if (flags & ADDR_RELAY) {
        og_put_u32(&w, s->config.relay.ip);
        og_put_u16(&w, s->config.relay.port);
    }
    if (flags & ADDR_OUTSIDE) {
        og_put_u32(&w, outside.ip);
        og_put_u16(&w, outside.port);
    }
    if (token) {
        og_put(&w, token, 32);
        og_put_u64(&w, expires);
        og_put_u8(&w, role);
    }
    uint8_t sig[64];
    if (w.ok) og_sign(&s->identity, "world-invitation", w.data, w.len, sig);
    og_put(&w, sig, 64);
    bool ok = w.ok && cap >= 5 + w.len * 2 + 1;
    if (ok) {
        memcpy(out, token ? "og1i:" : "og1a:", 5);
        og_hex_encode(w.data, w.len, out + 5);
    } else if (cap) out[0] = 0;
    if (w.data) og_wipe(w.data, w.cap);
    og_writer_free(&w);
    return ok;
}

static bool decode_join(const char *text, JoinInfo *j) {
    memset(j, 0, sizeof(*j));
    if (!text) return false;
    size_t n = strlen(text);
    if (n > 1024) return false;
    if (strncmp(text, "og1i:", 5) && strncmp(text, "og1a:", 5)) {
        return og_addr_parse(text, OG_DEFAULT_PORT, &j->addr) && j->addr.port != 0;
    }
    if ((n - 5) % 2) return false;
    size_t len = (n - 5) / 2;
    uint8_t data[512];
    if (len > sizeof(data) || !og_hex_decode(text + 5, data, len)) return false;
    OgReader r = og_reader(data, len);
    uint8_t flags = og_get_u8(&r);
    j->addr.ip = og_get_u32(&r);
    j->addr.port = og_get_u16(&r);
    og_get(&r, j->host, 32);
    og_get(&r, j->world, 16);
    if (flags & ~7u) goto fail;
    if (flags & ADDR_RELAY) {
        j->relay.ip = og_get_u32(&r);
        j->relay.port = og_get_u16(&r);
        j->relayed = true;
    }
    if (flags & ADDR_OUTSIDE) {
        j->outside.ip = og_get_u32(&r);
        j->outside.port = og_get_u16(&r);
    }
    j->invited = (flags & ADDR_INVITE) != 0;
    if (j->invited != (text[3] == 'i')) goto fail;
    if (j->invited) {
        og_get(&r, j->token, 32);
        j->expires = og_get_u64(&r);
        j->role = og_get_u8(&r);
    }
    size_t signed_len = r.pos;
    uint8_t sig[64];
    og_get(&r, sig, 64);
    if (!og_reader_done(&r) || !j->addr.port || og_is_zero(j->host, 32) ||
        og_is_zero(j->world, 16)) goto fail;
    if (!og_verify(j->host, "world-invitation", data, signed_len, sig)) goto fail;
    if (j->invited && (j->expires <= og_unix_time() ||
        j->role < OG_ROLE_VISITOR || j->role > OG_ROLE_MEMBER)) goto fail;
    j->pinned = true;
    og_wipe(data, sizeof(data));
    return true;
fail:
    og_wipe(data, sizeof(data));
    og_wipe(j, sizeof(*j));
    return false;
}

static OgSession *join_info(JoinInfo *info, const OgIdentity *identity,
                            const char *replica_directory, const OgSessionConfig *config) {
    JoinInfo j = *info;
    og_wipe(info, sizeof(*info));
    OgSession *s = allocate_session(identity, config);
    if (!s) { og_wipe(&j, sizeof(j)); return NULL; }
    if (replica_directory && replica_directory[0] &&
        !og_copy(s->directory, sizeof(s->directory), replica_directory)) {
        compat_session_free(s);
        og_world_delete(s->world); og_world_delete(s->replicated); og_world_delete(s->conflict);
        og_wipe(s, sizeof(*s));
        og_free(s);
        og_wipe(&j, sizeof(j));
        return NULL;
    }
    s->initial_addr = j.addr;
    s->initial_outside = j.outside;
    s->initial_pinned = j.pinned;
    memcpy(s->initial_key, j.host, 32);
    memcpy(s->world_id, j.world, 16);
    s->known_world = !og_is_zero(j.world, 16);
    if (j.invited) {
        memcpy(s->token, j.token, 32);
        s->has_token = true;
    }
    if (j.relayed) {
        s->config.use_relay = true;
        s->config.relay = j.relay;
    }
    og_wipe(&j, sizeof(j));

    /* Joining players use an ephemeral port unless they selected a custom port. */
    uint16_t port = s->config.port == OG_DEFAULT_PORT ? 0 : s->config.port;
    bool ok = net_open(s, port);
    Conn *c = NULL;
    if (ok) c = net_connect(s, s->initial_addr, s->initial_pinned ? s->initial_key : NULL,
                            PURPOSE_JOIN, s->config.use_relay && s->initial_pinned);
    if (!c) {
        og_session_destroy(s);
        return NULL;
    }
    s->server_conn = c->local_id;
    s->last_coordinator_seen = og_time();
    session_status(s, "Connecting to world");
    return s;
}

OgSession *og_session_join(const char *invitation, const OgIdentity *identity,
                           const char *replica_directory, const OgSessionConfig *config) {
    JoinInfo j;
    if (!decode_join(invitation, &j)) return NULL;
    return join_info(&j, identity, replica_directory, config);
}

OgSession *og_session_resume(const OgResume *resume, const OgIdentity *identity,
                             const char *replica_directory, const OgSessionConfig *config) {
    JoinInfo j;
    memset(&j, 0, sizeof(j));
    if (!resume || resume->hosting || og_is_zero(resume->host_key, 32) ||
        og_is_zero(resume->world_id, 16) ||
        !og_addr_parse(resume->invitation, OG_DEFAULT_PORT, &j.addr) || !j.addr.port) return NULL;
    memcpy(j.host, resume->host_key, 32);
    memcpy(j.world, resume->world_id, 16);
    j.pinned = true;
    OgSessionConfig cfg;
    if (config) cfg = *config;
    else og_session_config_defaults(&cfg);
    if (resume->port) cfg.port = resume->port;
    cfg.discovery = resume->lan;
    return join_info(&j, identity, replica_directory, &cfg);
}

OgSession *og_session_join_public(const char *address, const OgIdentity *identity,
                                  const char *replica_directory, const OgSessionConfig *config) {
    OgAddr a;
    if (!og_addr_parse(address, OG_DEFAULT_PORT, &a)) return NULL;
    return og_session_join(address, identity, replica_directory, config);
}

bool og_discovered_address(const OgDiscovered *world, char *out, size_t cap) {
    if (!world || !out || cap < 32) return false;
    og_addr_format(world->address, out, cap);
    return true;
}

bool og_session_host(OgSession *s, uint16_t port) {
    if (!s || !s->coordinator || !s->ready) return false;
    if (!s->multiplayer_allowed) {
        session_status(s, "Multiplayer is unavailable: %s", og_compat_message(s->compat_result));
        return false;
    }
    if (s->persistence && !compat_bind_world(s, og_persistence_directory(s->persistence))) return false;
    if (s->socket) {
        if (port && og_udp_port(s->socket) != port) {
            session_status(s, "Session already uses another network port");
            return false;
        }
    } else if (!net_open(s, port)) {
        session_status(s, "Could not open UDP port");
        return false;
    }
    s->hosting = true;
    if (local_index(s) >= 0) {
        session_list_self(s);
        if (!commit_world(s, (const uint8_t *)"host", 4)) {
            s->hosting = false;
            return false;
        }
    }
    session_open_router(s, 0);
    authority_probe(s);
    session_status(s, "Hosting world");
    return true;
}

uint32_t session_host_ip(const OgSession *s) {
    bool author = !s->ready || same_key(s->reached_key, s->world->coordinator);
    return author && og_ip_public(s->reached.ip) ? s->reached.ip : 0;
}

void session_list_self(OgSession *s) {
    OgMember *m = &s->world->members[local_index(s)];
    if (og_ip_public(m->ip)) s->outside_ip = m->ip;
    m->ip = s->config.loopback_only ? 0x7f000001u : og_local_ip();
    m->port = og_udp_port(s->socket);
}

void session_open_router(OgSession *s, uint16_t known) {
    if (s->config.internet && !s->config.loopback_only && !s->config.outside.port && !s->router)
        s->router = og_router_open(og_udp_port(s->socket), known);
}

void session_broadcast(OgSession *s, const OgWriter *w, bool reliable, bool replicas_only) {
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state != C_ESTABLISHED || !c->admitted) continue;
        if (replicas_only && !c->contribution.contribute_storage) continue;
        net_send(s, c, w, reliable);
    }
}

bool send_world(OgSession *s, Conn *c, uint8_t type) {
    OgWriter raw, w;
    og_writer_init(&raw, OG_WORLD_BYTES);
    msg_init(&w, type);
    bool ok = og_world_encode_format(s->world, &raw,
                                     c->version >= OG_PROTOCOL_CIV ? OG_SAVE_EXTENDED : OG_SAVE_VERSION);
    uint8_t *compressed = NULL;
    size_t clen = 0;
    if (ok) ok = og_compress(raw.data, raw.len, &compressed, &clen);
    if (ok) {
        bool use = clen < raw.len;
        uint8_t hash[32], sig[64];
        og_hash(hash, raw.data, raw.len);
        og_sign(&s->identity, "world-snapshot", hash, 32, sig);
        og_put_u8(&w, use ? 1 : 0);
        og_put_u32(&w, (uint32_t)raw.len);
        og_put_u32(&w, (uint32_t)(use ? clen : raw.len));
        og_put(&w, use ? compressed : raw.data, use ? clen : raw.len);
        og_put(&w, sig, 64);
        ok = net_send(s, c, &w, true);
    }
    og_free(compressed);
    og_writer_free(&raw);
    og_writer_free(&w);
    return ok;
}

static OgWorld *decode_world_message(OgSession *s, Conn *c, OgReader *r) {
    uint8_t codec = og_get_u8(r);
    uint32_t raw_len = og_get_u32(r), stored = og_get_u32(r);
    if (!r->ok || codec > 1 || !raw_len || raw_len > OG_WORLD_BYTES ||
        r->len - r->pos != (size_t)stored + 64) return NULL;
    const uint8_t *stored_data = r->data + r->pos;
    r->pos += stored;
    uint8_t sig[64], hash[32];
    og_get(r, sig, 64);
    uint8_t *decoded = NULL;
    const uint8_t *raw = stored_data;
    if (codec) {
        if (!og_decompress(stored_data, stored, raw_len, &decoded)) return NULL;
        raw = decoded;
    } else if (stored != raw_len) return NULL;

    og_hash(hash, raw, raw_len);
    OgWorld *w = NULL;
    if (og_verify(c->key, "world-snapshot", hash, 32, sig)) {
        w = og_world_new();
        if (w && !og_world_decode(w, raw, raw_len)) {
            og_world_delete(w);
            w = NULL;
        }
    }
    og_free(decoded);
    (void)s;
    return w;
}

static void put_contribution(OgWriter *w, const OgContribution *c) {
    og_put_u8(w, c->contribute_compute ? 1 : 0);
    og_put_u8(w, c->contribute_storage ? 1 : 0);
    og_put_u8(w, c->relay ? 1 : 0);
    og_put_u8(w, c->peer_updates ? 1 : 0);
    og_put_u8(w, (uint8_t)c->cpu_percent);
    og_put_u8(w, (uint8_t)c->worker_threads);
    og_put_u32(w, c->memory_mb);
    og_put_u32(w, c->storage_mb);
    og_put_u32(w, c->upload_kbps);
    og_put_u32(w, c->download_kbps);
}

static void get_contribution(OgReader *r, OgContribution *c) {
    memset(c, 0, sizeof(*c));
    c->contribute_compute = og_get_bool(r);
    c->contribute_storage = og_get_bool(r);
    c->relay = og_get_bool(r);
    c->peer_updates = og_get_bool(r);
    c->cpu_percent = og_get_u8(r);
    c->worker_threads = og_get_u8(r);
    c->memory_mb = og_get_u32(r);
    c->storage_mb = og_get_u32(r);
    c->upload_kbps = og_get_u32(r);
    c->download_kbps = og_get_u32(r);
    if (c->cpu_percent < 1 || c->cpu_percent > 100 ||
        c->worker_threads < 1 || c->worker_threads > MAX_WORKERS ||
        c->memory_mb < 1 || c->memory_mb > 1024) r->ok = false;
}

void session_send_capability(OgSession *s, Conn *c);

void session_send_capability(OgSession *s, Conn *c) {
    OgWriter w;
    msg_init(&w, M_CAPABILITY);
    put_contribution(&w, &s->contribution);
    bool forwarding = false;
    if (s->coordinator) {
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *o = s->conns[i];
            if (o && o != c && o->state == C_ESTABLISHED && o->admitted &&
                o->contribution.contribute_compute) forwarding = true;
        }
    }
    og_put_u8(&w, forwarding ? 1 : 0);
    og_put_u16(&w, s->member_relay ? og_relay_port(s->member_relay) : 0);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static void broadcast_presence(OgSession *s) {
    if (!s->coordinator) return;
    OgWriter w;
    msg_init(&w, M_PRESENCE);
    uint32_t mask = 0;
    for (int i = 0; i < s->world->member_count; i++)
        if (s->players[i].online) mask |= 1u << i;
    og_put_u32(&w, mask);
    session_broadcast(s, &w, true, false);
    og_writer_free(&w);
}

static void reject_conn(OgSession *s, Conn *c, const char *reason) {
    OgWriter w;
    msg_init(&w, M_REJECT);
    og_put_str(&w, reason);
    net_send(s, c, &w, true);
    og_writer_free(&w);
    c->close_after_flush = true;
}

void session_connected(OgSession *s, Conn *c) {
    if (c->purpose == PURPOSE_UPDATE) return;
    if (c->purpose == PURPOSE_PEER) {
        authority_send_status(s, c);
        return;
    }
    if (c->initiator) {
        OgWriter w;
        msg_init(&w, M_JOIN);
        og_put_str(&w, s->identity.name);
        og_put_u8(&w, s->has_token ? 1 : 0);
        og_put(&w, s->token, 32);
        put_contribution(&w, &s->contribution);
        net_send(s, c, &w, true);
        if (w.data) og_wipe(w.data, w.cap);
        og_writer_free(&w);
    }
}

static void refresh_online(OgSession *s, int member) {
    if (member < 0) return;
    bool online = member == local_index(s);
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && c->state == C_ESTABLISHED && c->admitted &&
            same_key(c->key, s->world->members[member].key)) online = true;
    }
    s->players[member].online = online;
}

bool session_was_host(const OgSession *s) {
    return s->ready && !s->coordinator && same_key(s->world->coordinator, s->identity.public_key);
}

void session_disconnected(OgSession *s, Conn *c) {
    if (s->destroying) return;
    tasks_disconnect(s, c);
    compat_disconnected(s, c);
    bool was_admitted = c->admitted;
    c->admitted = false;

    if (s->coordinator) {
        int m = og_world_member(s->world, c->key);
        if (was_admitted && m >= 0) {
            refresh_online(s, m);
            if (!s->players[m].online) {
                authority_lost(s, m);
                session_event(s, "%s disconnected", s->world->members[m].name);
                broadcast_presence(s);
                s->last_regions = 0;
            }
        }
        if (s->world->quorum && !authority_can_write(s))
            session_status(s, "World paused: majority of members is unavailable");
    } else if (c->local_id == s->server_conn) {
        s->server_conn = 0;
        if (s->ready && !s->rejected) {
            authority_start_election(s, "Connection to coordinator lost");
        } else if (!s->ready && !s->rejected && !s->incompatible) {
            session_status(s, "Could not connect to world");
            s->reconnect_initial = true;
        }
    }
}

static void send_state_ack(OgSession *s, Conn *c) {
    OgWriter w;
    msg_init(&w, M_ACK_STATE);
    og_put_u64(&w, s->world->epoch);
    og_put_u64(&w, s->world->sequence);
    og_put(&w, s->world->head, 32);
    og_put_u8(&w, s->persistence ? 1 : 0);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static void receive_join(OgSession *s, Conn *c, OgReader *r) {
    char name[32];
    uint8_t token[32];
    OgContribution contribution;
    og_get_str(r, name, sizeof(name));
    bool has_token = og_get_bool(r);
    og_get(r, token, 32);
    get_contribution(r, &contribution);
    if (!og_reader_done(r) || !og_text_valid(name, sizeof(name), false) ||
        c->admitted || c->initiator || c->purpose != PURPOSE_JOIN) {
        og_wipe(token, sizeof(token));
        net_drop(s, c, true);
        return;
    }

    uint8_t role = 0;
    int invite = -1;
    if (!s->coordinator || s->election) {
        bool welcome = s->ready && game_access(s, c->key, has_token ? token : NULL, &role, &invite);
        og_wipe(token, sizeof(token));
        if (welcome) {
            int coord = og_world_member(s->world, s->world->coordinator);
            if (coord >= 0) {
                /* The host itself knows only its address at home. */
                OgAddr a = {s->world->members[coord].ip, s->world->members[coord].port};
                if (s->reached.port && same_key(s->reached_key, s->world->coordinator)) a = s->reached;
                OgWriter w;
                msg_init(&w, M_REDIRECT);
                og_put(&w, s->world->coordinator, 32);
                og_put_u32(&w, a.ip);
                og_put_u16(&w, a.port);
                og_put_u64(&w, s->world->epoch);
                net_send(s, c, &w, true);
                og_writer_free(&w);
                c->close_after_flush = true;
                return;
            }
        }
        reject_conn(s, c, "This node is not the world coordinator");
        return;
    }

    if (!game_access(s, c->key, has_token ? token : NULL, &role, &invite)) {
        og_wipe(token, sizeof(token));
        reject_conn(s, c, "You are not authorized to join this world");
        return;
    }
    og_wipe(token, sizeof(token));

    if (s->world->quorum && !authority_can_write(s)) {
        /* Existing members may reconnect so that a lost quorum can be restored. */
        if (og_world_member(s->world, c->key) < 0) {
            reject_conn(s, c, "World is waiting for a majority of members");
            return;
        }
    }

    OgWorld *w = s->world;
    int m = og_world_member(w, c->key);
    bool added = false;
    if (m < 0) {
        m = og_world_add_member(w, c->key, name, role);
        if (m < 0) {
            reject_conn(s, c, "World is full");
            return;
        }
        added = true;
    } else if (w->members[m].role == OG_ROLE_NONE) {
        w->members[m].role = role;
    }
    OgMember *member = &w->members[m];
    og_copy(member->name, sizeof(member->name), name);
    if (c->relayed) {
        member->ip = 0;
        member->port = 0;
    } else {
        member->ip = c->addr.ip;
        member->port = c->addr.port;
    }
    if (invite >= 0) w->invites[invite].uses++;

    if (!commit_world(s, c->key, 32)) {
        reject_conn(s, c, "Host could not save membership");
        return;
    }

    /* Replace an earlier connection from the same identity. */
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *o = s->conns[i];
        if (o && o != c && o->state == C_ESTABLISHED && o->admitted && same_key(o->key, c->key)) {
            o->admitted = false;
            net_drop(s, o, false);
        }
    }

    c->admitted = true;
    c->contribution = contribution;
    c->advertised = true;
    c->download_kbps = contribution.download_kbps;
    s->players[m].online = true;
    s->players[m].from = s->players[m].to = (OgVec3){member->x, member->y, member->z};
    s->players[m].move_budget = 2.0;
    s->players[m].last_move = og_time();
    s->players[m].lost = 0;
    s->players[m].claims = 0;
    s->players[m].insisted = false;

    for (int i = 0; i < OG_MAX_MEMBERS; i++)
        if (same_key(s->kicks[i].key, c->key)) s->kicks[i].until = 0;

    if (!send_world(s, c, M_WELCOME)) {
        net_drop(s, c, true);
        return;
    }
    session_send_capability(s, c);
    session_event(s, "%s %s", name, added ? "joined the world" : "reconnected");
    broadcast_presence(s);
    s->last_regions = 0;
}

static void sync_runtime_positions(OgSession *s) {
    for (int i = 0; i < s->world->member_count; i++) {
        OgMember *m = &s->world->members[i];
        PlayerRuntime *p = &s->players[i];
        if (!p->duration) {
            p->from = p->to = (OgVec3){m->x, m->y, m->z};
        }
    }
}

/* Only the owner can give a world away. The others cannot know whether that has
 * happened, but the owner can. */
static bool dispossessed(const OgSession *s, const OgWorld *before, const OgWorld *after) {
    return same_key(before->owner, s->identity.public_key) &&
           !same_key(after->owner, s->identity.public_key) && !same_key(after->owner, s->heir) &&
           !(s->rotating && same_key(after->owner, s->pending_identity.public_key));
}

static void receive_full_world(OgSession *s, Conn *c, uint8_t type, OgReader *r) {
    OgWorld *w = decode_world_message(s, c, r);
    if (!w) {
        s->stats.packets_rejected++;
        net_drop(s, c, true);
        return;
    }
    bool valid = true;
    if (s->known_world && memcmp(w->id, s->world_id, 16)) valid = false;
    if (!same_key(w->coordinator, c->key)) valid = false;
    if (og_world_member(w, s->identity.public_key) < 0) valid = false;
    if (s->known_owner && !same_key(w->owner, s->owner_key)) {
        /* Ownership may change through a committed owner action. Accept the
         * coordinator's authenticated state, while retaining the new owner. */
    }
    if (s->ready && (w->epoch < s->highest_epoch || !authority_plausible(s, w->epoch))) valid = false;

    if (type == M_WELCOME && c->refreshing && valid) {
        Conn *old = server_connection(s);
        if (old && old != c) {
            old->admitted = false;
            old->state = C_CLOSED;
        }
        s->server_conn = c->local_id;
        c->refreshing = false;
    }
    if (c->local_id != s->server_conn) valid = false;

    if (!valid) {
        og_world_delete(w);
        s->stats.packets_rejected++;
        net_drop(s, c, true);
        return;
    }

    if (s->ready && dispossessed(s, s->world, w)) {
        og_world_delete(w);
        authority_reclaim(s, c->key);
        return;
    }
    if (s->ready && !authority_receive_world(s, c, w)) {
        og_world_delete(w);
        return;
    }

    bool first = !s->ready;
    uint64_t revision = s->world->revision + 1;
    og_world_copy(s->world, w);
    og_world_copy(s->replicated, w);
    s->world->revision = revision;
    og_world_delete(w);

    memcpy(s->world_id, s->world->id, 16);
    memcpy(s->owner_key, s->world->owner, 32);
    s->known_world = s->known_owner = true;
    s->highest_epoch = s->world->epoch;
    s->ready = true;
    s->coordinator = false;
    s->election = false;
    s->writable = true;
    s->last_coordinator_seen = og_time();
    s->reconnect_initial = false;
    c->admitted = true;
    c->synced = true;

    if (first) init_players(s);
    else {
        for (int i = 0; i < s->world->member_count; i++) {
            OgMember *m = &s->world->members[i];
            PlayerRuntime *p = &s->players[i];
            p->from = p->to = (OgVec3){m->x, m->y, m->z};
            p->from_yaw = p->to_yaw = m->yaw;
            p->from_pitch = p->to_pitch = m->pitch;
        }
    }
    int coord = og_world_member(s->world, c->key);
    if (coord >= 0) {
        s->players[coord].online = true;
        s->players[coord].claims = 0;
        s->players[coord].insisted = false;
    }
    s->players[local_index(s)].online = true;

    /* The invitation has been consumed; reconnection uses existing membership. */
    og_wipe(s->token, sizeof(s->token));
    s->has_token = false;

    authority_save_replica(s, true);
    OgWriter ready;
    msg_init(&ready, M_READY);
    net_send(s, c, &ready, true);
    og_writer_free(&ready);
    send_state_ack(s, c);
    session_status(s, "Connected to %s", s->world->name);
    if (first) session_event(s, "Joined %s", s->world->name);
}

static void request_resync(OgSession *s, Conn *c) {
    OgWriter w;
    msg_init(&w, M_RESYNC);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static void receive_delta(OgSession *s, Conn *c, OgReader *r) {
    uint64_t epoch = og_get_u64(r);
    uint64_t base = og_get_u64(r);
    uint8_t previous[32];
    og_get(r, previous, 32);
    uint32_t len = og_get_u32(r);
    if (!r->ok || len != r->len - r->pos) {
        net_drop(s, c, true);
        return;
    }
    if (epoch < s->world->epoch ||
        (epoch == s->world->epoch && (base < s->world->sequence || base == UINT64_MAX))) {
        s->stats.duplicates++;
        return;
    }
    if (epoch != s->world->epoch || base != s->world->sequence ||
        memcmp(previous, s->world->head, 32)) {
        request_resync(s, c);
        return;
    }

    int old_me = local_index(s);
    if (!og_delta_apply(s->world, r->data + r->pos, len)) {
        s->stats.packets_rejected++;
        request_resync(s, c);
        return;
    }
    if (s->world->sequence != base + 1 || s->world->epoch != epoch ||
        memcmp(s->world->id, s->world_id, 16) ||
        !same_key(s->world->coordinator, c->key)) {
        /* Restore the previous replicated state and request a full snapshot. */
        og_world_copy(s->world, s->replicated);
        s->stats.packets_rejected++;
        request_resync(s, c);
        return;
    }

    if (dispossessed(s, s->replicated, s->world)) {
        og_world_copy(s->world, s->replicated);
        authority_reclaim(s, c->key);
        return;
    }
    if (s->rotating && old_me >= 0 &&
        same_key(s->world->members[old_me].key, s->pending_identity.public_key)) {
        og_wipe(&s->identity, sizeof(s->identity));
        s->identity = s->pending_identity;
        og_wipe(&s->pending_identity, sizeof(s->pending_identity));
        s->rotating = false;
        session_event(s, "Identity key rotated");
    }

    og_world_copy(s->replicated, s->world);
    sync_runtime_positions(s);
    authority_save_replica(s, false);
    send_state_ack(s, c);
}

static void send_action_result(OgSession *s, Conn *c, uint32_t id, bool ok, const char *reason) {
    OgWriter w;
    msg_init(&w, M_ACTION_RESULT);
    og_put_u32(&w, id);
    og_put_u8(&w, ok ? 1 : 0);
    og_put_str(&w, reason ? reason : "");
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static bool spatial_action(const OgAction *a) {
    return a->type == OG_ACT_PLACE || a->type == OG_ACT_REMOVE ||
           a->type == OG_ACT_DIG || a->type == OG_ACT_COLLECT ||
           a->type == OG_ACT_GIVE_OWNERSHIP;
}

static int find_region(OgWorld *w, int32_t x, int32_t z) {
    int32_t rx = og_region_of_chunk(og_floor_div(x, OG_CHUNK_SIZE));
    int32_t rz = og_region_of_chunk(og_floor_div(z, OG_CHUNK_SIZE));
    for (int i = 0; i < w->region_count; i++)
        if (w->regions[i].rx == rx && w->regions[i].rz == rz) return i;
    return -1;
}

/* Delegate validation to the regional coordinator when another node owns
 * the region. The global coordinator still serializes and revalidates commits. */
static bool quorum_confirmed(OgSession *s) {
    if (!s->world->quorum) return true;
    unsigned count = 1;
    for (int i = 0; i < s->world->member_count; i++) {
        if (i == local_index(s)) continue;
        OgMember *m = &s->world->members[i];
        if (m->banned || m->role < OG_ROLE_MEMBER) continue;
        for (int j = 0; j < MAX_CONNS; j++) {
            Conn *c = s->conns[j];
            if (c && c->state == C_ESTABLISHED && c->admitted &&
                same_key(c->key, m->key) && c->ack_sequence == s->world->sequence &&
                !memcmp(c->ack_head, s->world->head, 32)) {
                count++;
                break;
            }
        }
    }
    return count >= authority_quorum(s);
}

static bool execute(OgSession *s, int actor, const OgAction *a) {
    if (!game_execute(s, actor, a)) return false;
    if (s->alone && a->type != OG_ACT_CHAT) {
        s->alone_played = true;
        s->alone_sequence++;
    }
    return true;
}

static bool dispatch_action(OgSession *s, Conn *requester, uint32_t request, int actor, const OgAction *a) {
    if (s->world->quorum && !authority_can_write(s)) {
        session_status(s, "World is temporarily read-only");
        if (requester) send_action_result(s, requester, request, false, s->status);
        return false;
    }
    if (s->world->quorum && a->type != OG_ACT_CHAT && !quorum_confirmed(s)) {
        if (s->deferred_count >= 32) {
            session_status(s, "Waiting for replication acknowledgements");
            if (requester) send_action_result(s, requester, request, false, s->status);
            return false;
        }
        unsigned i = s->deferred_count++;
        s->deferred[i].requester = requester ? requester->local_id : 0;
        s->deferred[i].request = request;
        s->deferred[i].actor = actor;
        s->deferred[i].action = *a;
        return true;
    }
    if (spatial_action(a) && og_coord_valid(a->x, a->z)) {
        int ri = find_region(s->world, a->x, a->z);
        if (ri >= 0) {
            OgRegion *g = &s->world->regions[ri];
            if (!same_key(g->coordinator, s->identity.public_key)) {
                Conn *regional = conn_by_key(s, g->coordinator);
                if (regional && regional->state == C_ESTABLISHED && regional->admitted) {
                    for (int i = 0; i < 64; i++) {
                        PendingAction *p = &s->pending[i];
                        if (p->used) continue;
                        memset(p, 0, sizeof(*p));
                        p->used = true;
                        p->id = s->next_pending++;
                        p->requester = requester ? requester->local_id : 0;
                        p->request = request;
                        p->actor = actor;
                        p->action = *a;
                        p->regional_conn = regional->local_id;
                        p->region = ri;
                        p->region_epoch = g->epoch;
                        p->deadline = og_time() + 1.0;
                        OgWriter w;
                        msg_init(&w, M_REGION_CHECK);
                        og_put_u64(&w, p->id);
                        og_put_u64(&w, s->world->epoch);
                        og_put_u64(&w, g->epoch);
                        og_put_u8(&w, (uint8_t)ri);
                        og_put_u8(&w, (uint8_t)actor);
                        action_encode(&w, a);
                        bool sent = net_send(s, regional, &w, true);
                        og_writer_free(&w);
                        if (sent) return true;
                        p->used = false;
                    }
                }
            }
        }
    }
    bool ok = execute(s, actor, a);
    if (requester) send_action_result(s, requester, request, ok, ok ? "" : s->status);
    return ok;
}

void session_finish_pending(OgSession *s, PendingAction *p, bool approved, const char *reason) {
    PendingAction copy = *p;
    p->used = false;
    Conn *requester = copy.requester ? conn_by_id(s, copy.requester) : NULL;
    if (copy.requester && (!requester || !requester->admitted)) return;
    bool ok = false;
    if (approved) ok = execute(s, copy.actor, &copy.action);
    else session_status(s, "%s", reason && reason[0] ? reason : "Regional coordinator rejected action");
    if (requester) send_action_result(s, requester, copy.request, ok, ok ? "" : s->status);
}

void session_pending_update(OgSession *s) {
    double now = og_time();
    if (s->deferred_count) {
        if (!s->coordinator) {
            s->deferred_count = 0;
        } else if (quorum_confirmed(s)) {
            uint64_t requester = s->deferred[0].requester;
            uint32_t request = s->deferred[0].request;
            int actor = s->deferred[0].actor;
            OgAction a = s->deferred[0].action;
            memmove(&s->deferred[0], &s->deferred[1],
                    (s->deferred_count - 1) * sizeof(s->deferred[0]));
            s->deferred_count--;
            Conn *c = requester ? conn_by_id(s, requester) : NULL;
            if (!requester || (c && c->admitted))
                dispatch_action(s, c, request, actor, &a);
        }
    }
    for (int i = 0; i < 64; i++) {
        PendingAction *p = &s->pending[i];
        if (!p->used) continue;
        Conn *c = conn_by_id(s, p->regional_conn);
        if (!s->coordinator) {
            p->used = false;
            continue;
        }
        if (!c || now > p->deadline) {
            /* The global coordinator takes over validation if the regional
             * coordinator fails to answer before the deadline. */
            session_finish_pending(s, p, true, "");
        }
    }
}

static void send_correction(OgSession *s, Conn *c, int actor) {
    OgMember *m = &s->world->members[actor];
    OgWriter w;
    msg_init(&w, M_CORRECTION);
    put_vec(&w, (OgVec3){m->x, m->y, m->z});
    og_put_f32(&w, m->yaw);
    og_put_f32(&w, m->pitch);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static void rotation_data(OgSession *s, const uint8_t old_key[32], const uint8_t new_key[32],
                          uint8_t out[80]) {
    memcpy(out, s->world_id, 16);
    memcpy(out + 16, old_key, 32);
    memcpy(out + 48, new_key, 32);
}

static bool apply_rotation(OgSession *s, const uint8_t old_key[32], const uint8_t new_key[32]) {
    OgWorld *w = s->world;
    int m = og_world_member(w, old_key);
    if (m < 0 || og_world_member(w, new_key) >= 0 || og_is_zero(new_key, 32)) return false;
    if (!authority_can_write(s)) return false;

    memcpy(w->members[m].key, new_key, 32);
    if (same_key(w->owner, old_key)) memcpy(w->owner, new_key, 32);
    if (same_key(w->coordinator, old_key)) memcpy(w->coordinator, new_key, 32);
    for (int i = 0; i < w->region_count; i++)
        if (same_key(w->regions[i].coordinator, old_key))
            memcpy(w->regions[i].coordinator, new_key, 32);
    for (int i = 0; i < w->invite_count; i++)
        if (same_key(w->invites[i].bound_key, old_key))
            memcpy(w->invites[i].bound_key, new_key, 32);

    uint8_t event[64];
    memcpy(event, old_key, 32);
    memcpy(event + 32, new_key, 32);
    if (!commit_world(s, event, sizeof(event))) return false;

    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && c->state != C_CLOSED && same_key(c->key, old_key)) {
            memcpy(c->key, new_key, 32);
            if (c->has_pin) memcpy(c->pinned, new_key, 32);
        }
    }
    memcpy(s->owner_key, w->owner, 32);
    return true;
}

static void receive_rotation(OgSession *s, Conn *c, OgReader *r) {
    uint8_t next[32], old_sig[64], new_sig[64], data[80];
    og_get(r, next, 32);
    og_get(r, old_sig, 64);
    og_get(r, new_sig, 64);
    if (!og_reader_done(r)) { net_drop(s, c, true); return; }
    rotation_data(s, c->key, next, data);
    bool ok = og_verify(c->key, "identity-rotation", data, sizeof(data), old_sig) &&
              og_verify(next, "identity-rotation", data, sizeof(data), new_sig) &&
              apply_rotation(s, c->key, next);
    if (!ok) {
        send_action_result(s, c, 0, false, "Identity rotation rejected");
        return;
    }
    OgWriter w;
    msg_init(&w, M_ROTATED);
    og_put(&w, next, 32);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static OgVec3 interpolated(const PlayerRuntime *p, double now, float *yaw, float *pitch) {
    double t = p->duration > 0 ? (now - p->start) / p->duration : 1.0;
    t = OG_CLAMP(t, 0.0, 1.0);
    OgVec3 v = {
        p->from.x + (p->to.x - p->from.x) * t,
        p->from.y + (p->to.y - p->from.y) * t,
        p->from.z + (p->to.z - p->from.z) * t
    };
    /* The shorter way round, whatever size the numbers have. */
    float from = wrap_angle(p->from_yaw), turn = wrap_angle(wrap_angle(p->to_yaw) - from);
    if (yaw) *yaw = from + turn * (float)t;
    if (pitch) *pitch = p->from_pitch + (p->to_pitch - p->from_pitch) * (float)t;
    return v;
}

enum {
    PS_ABS = 1,
    PS_DELTA = 2,
    PS_LOOK = 4,
    PS_ONLINE = 8,
    PS_HIDE = 16
};

static void receive_players(OgSession *s, Conn *c, OgReader *r) {
    uint32_t seq = og_get_u32(r);
    uint8_t count = og_get_u8(r);
    if (!r->ok || count > OG_MAX_MEMBERS) { s->stats.packets_rejected++; return; }
    if (c->received_snapshot && (int32_t)(seq - c->received_snapshot) <= 0) {
        s->stats.duplicates++;
        return;
    }

    typedef struct {
        uint8_t index, mask;
        OgVec3 pos;
        int16_t d[3];
        float yaw, pitch;
        bool online;
    } Entry;
    Entry entries[OG_MAX_MEMBERS];
    memset(entries, 0, sizeof(entries));

    for (int i = 0; i < count; i++) {
        Entry *e = &entries[i];
        e->index = og_get_u8(r);
        e->mask = og_get_u8(r);
        if (e->index >= s->world->member_count || (e->mask & ~31u)) { r->ok = false; break; }
        if ((e->mask & PS_ABS) && (e->mask & PS_DELTA)) { r->ok = false; break; }
        if (e->mask & PS_ABS) e->pos = get_vec(r);
        if (e->mask & PS_DELTA) {
            for (int k = 0; k < 3; k++) {
                uint16_t v = og_get_u16(r);
                memcpy(&e->d[k], &v, 2);
            }
        }
        if (e->mask & PS_LOOK) {
            e->yaw = og_get_f32(r);
            e->pitch = og_get_f32(r);
        }
        if (e->mask & PS_ONLINE) e->online = og_get_bool(r);
    }
    if (!og_reader_done(r)) { s->stats.packets_rejected++; return; }
    c->received_snapshot = seq;

    double now = og_time();
    int me = local_index(s);
    for (int i = 0; i < count; i++) {
        Entry *e = &entries[i];
        int idx = e->index;
        OgMember *m = &s->world->members[idx];
        PlayerRuntime *p = &s->players[idx];

        if (e->mask & PS_HIDE) {
            p->online = false;
            continue;
        }
        if (e->mask & PS_ONLINE) p->online = e->online;

        OgVec3 pos = p->to;
        bool changed = false;
        if (e->mask & PS_ABS) {
            pos = e->pos;
            changed = true;
        } else if (e->mask & PS_DELTA) {
            /* Delta snapshots are relative to the sender's previous transmission.
             * The coordinator sends absolute positions whenever the previous
             * transmission could not be confirmed; see send_players(). */
            pos.x += e->d[0] / 100.0;
            pos.y += e->d[1] / 100.0;
            pos.z += e->d[2] / 100.0;
            changed = true;
        }
        if (!isfinite(pos.x) || !isfinite(pos.y) || !isfinite(pos.z) ||
            fabs(pos.x) > OG_WORLD_LIMIT || fabs(pos.z) > OG_WORLD_LIMIT ||
            pos.y < -1024 || pos.y > 4096) {
            s->stats.packets_rejected++;
            continue;
        }

        if (idx == me) {
            /* Keep local prediction unless the authoritative position differs
             * substantially or prediction has expired. */
            double dx = m->x - pos.x, dy = m->y - pos.y, dz = m->z - pos.z;
            (void)dx; (void)dy; (void)dz;
            if (s->prediction_pending && now - s->prediction_time < 0.5) continue;
            m->x = pos.x; m->y = pos.y; m->z = pos.z;
            s->prediction_pending = false;
            continue;
        }

        float yaw = p->to_yaw, pitch = p->to_pitch;
        OgVec3 current = interpolated(p, now, &yaw, &pitch);
        if (changed) {
            p->from = current;
            p->to = pos;
            p->start = now;
            p->duration = 0.1;
            m->x = pos.x; m->y = pos.y; m->z = pos.z;
        }
        if (e->mask & PS_LOOK) {
            p->from_yaw = yaw; p->from_pitch = pitch;
            p->to_yaw = e->yaw; p->to_pitch = e->pitch;
            p->start = now;
            p->duration = 0.1;
            m->yaw = e->yaw; m->pitch = e->pitch;
        }
    }
}

static void send_players(OgSession *s) {
    if (!s->coordinator) return;
    double now = og_time();
    OgWorld *w = s->world;

    for (int ci = 0; ci < MAX_CONNS; ci++) {
        Conn *c = s->conns[ci];
        if (!c || c->state != C_ESTABLISHED || !c->admitted || !c->synced) continue;
        int viewer = og_world_member(w, c->key);
        if (viewer < 0) continue;
        OgMember *v = &w->members[viewer];
        bool full = now - c->last_full_snapshot >= 1.0;

        /* Delta entries refer to the last packet sent. If that packet was lost,
         * use an acknowledged baseline: send absolute values until the receiver
         * confirms receipt through transport... */
        OgWriter msg;
        msg_init(&msg, M_PLAYERS);
        uint32_t seq = c->snapshot_seq + 1;
        og_put_u32(&msg, seq);
        size_t count_pos = msg.len;
        og_put_u8(&msg, 0);
        uint8_t count = 0;
        SentPlayer next[OG_MAX_MEMBERS];
        memcpy(next, c->sent_players, sizeof(next));

        for (int i = 0; i < w->member_count; i++) {
            OgMember *m = &w->members[i];
            SentPlayer *old = &c->sent_players[i];
            double dx = m->x - v->x, dy = m->y - v->y, dz = m->z - v->z;
            bool visible = s->players[i].online &&
                (i == viewer || dx * dx + dy * dy + dz * dz <= INTEREST_RADIUS * INTEREST_RADIUS);
            if (!visible) {
                if (old->valid) {
                    og_put_u8(&msg, (uint8_t)i);
                    og_put_u8(&msg, PS_HIDE);
                    count++;
                    memset(&next[i], 0, sizeof(next[i]));
                }
                continue;
            }

            uint8_t mask = 0;
            bool moved = !old->valid || old->position.x != m->x ||
                         old->position.y != m->y || old->position.z != m->z;
            bool looked = !old->valid || old->yaw != m->yaw || old->pitch != m->pitch;
            if (moved) {
                double ax = (m->x - old->position.x) * 100.0;
                double ay = (m->y - old->position.y) * 100.0;
                double az = (m->z - old->position.z) * 100.0;
                if (!full && old->valid && c->snapshot_confirmed &&
                    fabs(ax) <= 32767 && fabs(ay) <= 32767 && fabs(az) <= 32767)
                    mask |= PS_DELTA;
                else
                    mask |= PS_ABS;
            }
            if (looked || full) mask |= PS_LOOK;
            if (!old->valid || full) mask |= PS_ONLINE;
            if (!mask) continue;

            og_put_u8(&msg, (uint8_t)i);
            og_put_u8(&msg, mask);
            SentPlayer *n = &next[i];
            if (mask & PS_ABS) {
                put_vec(&msg, (OgVec3){m->x, m->y, m->z});
                n->position = (OgVec3){m->x, m->y, m->z};
            } else if (mask & PS_DELTA) {
                int16_t d[3] = {
                    (int16_t)llround((m->x - old->position.x) * 100.0),
                    (int16_t)llround((m->y - old->position.y) * 100.0),
                    (int16_t)llround((m->z - old->position.z) * 100.0)
                };
                for (int k = 0; k < 3; k++) og_put_u16(&msg, (uint16_t)d[k]);
                n->position.x = old->position.x + d[0] / 100.0;
                n->position.y = old->position.y + d[1] / 100.0;
                n->position.z = old->position.z + d[2] / 100.0;
            }
            if (mask & PS_LOOK) {
                og_put_f32(&msg, m->yaw);
                og_put_f32(&msg, m->pitch);
                n->yaw = m->yaw;
                n->pitch = m->pitch;
            }
            if (mask & PS_ONLINE) og_put_u8(&msg, 1);
            n->valid = true;
            n->online = true;
            count++;
        }

        if (count) {
            msg.data[count_pos] = count;
            c->snapshot_seq = seq;
            if (net_send(s, c, &msg, false)) {
                memcpy(c->sent_players, next, sizeof(next));
                c->snapshot_confirmed = false;
                if (full) c->last_full_snapshot = now;
            } else {
                /* Force absolute positions after a dropped snapshot. */
                c->last_full_snapshot = 0;
                c->snapshot_confirmed = false;
            }
        } else if (full) {
            c->last_full_snapshot = now;
        }
        og_writer_free(&msg);
    }
}

static void remember_host(OgSession *s, const Conn *c) {
    s->reached = c->relayed ? (OgAddr){0, 0} : c->addr;
    memcpy(s->reached_key, c->key, 32);
}

void session_receive(OgSession *s, Conn *c, const uint8_t *data, size_t len, bool reliable) {
    if (!len || c->state != C_ESTABLISHED) return;
    uint8_t type = data[0];
    OgReader r = og_reader(data + 1, len - 1);

    if (!bucket_take(&c->actions, type == M_MOVE || type == M_PLAYERS ? 0.25 : 1.0)) {
        s->stats.packets_rejected++;
        return;
    }

    if (compat_receive(s, c, type, &r, reliable)) return;

    if (type == M_UPDATE_REQUEST || type == M_UPDATE_RESPONSE) {
        if (reliable && (c->admitted || c->purpose == PURPOSE_UPDATE))
            updates_receive(s, c, type, &r);
        else s->stats.packets_rejected++;
        return;
    }
    if (c->purpose == PURPOSE_UPDATE) {
        s->stats.packets_rejected++;
        return;
    }

    if (type == M_PEER_STATUS || type == M_VOTE_REQUEST || type == M_VOTE) {
        if (reliable) authority_receive(s, c, type, &r);
        else s->stats.packets_rejected++;
        return;
    }

    if (type == M_JOIN) {
        if (reliable) receive_join(s, c, &r);
        else s->stats.packets_rejected++;
        return;
    }

    bool from_server = !s->coordinator && c->local_id == s->server_conn;

    if (type == M_REJECT) {
        char reason[160];
        og_get_str(&r, reason, sizeof(reason));
        if (og_reader_done(&r) && from_server) {
            session_status(s, "%s", reason);
            session_event(s, "%s", reason);
            if (!session_was_host(s)) {
                s->rejected = true;
                s->writable = false;
                s->election = false;
            }
            net_drop(s, c, false);
        }
        return;
    }

    if (type == M_REDIRECT && from_server) {
        uint8_t key[32];
        OgAddr addr;
        og_get(&r, key, 32);
        addr.ip = og_get_u32(&r);
        addr.port = og_get_u16(&r);
        uint64_t epoch = og_get_u64(&r);
        if (!og_reader_done(&r) || og_is_zero(key, 32)) return;
        if (same_key(key, s->identity.public_key)) {
            net_drop(s, c, true); /* the other player does not run the world */
            return;
        }

        /* A redirect is trusted only from the pinned host. If this client has
         * already joined, the target must be a known eligible member. */
        if (s->ready) {
            int m = og_world_member(s->world, key);
            if (m < 0 || s->world->members[m].banned ||
                s->world->members[m].role < OG_ROLE_MEMBER) return;
        }
        if (epoch < s->highest_epoch) return;
        bool relayed = s->config.use_relay && (!addr.port || c->relayed);
        if (!addr.port && !relayed) return;
        if (!s->ready) remember_host(s, c); /* the new one may be in the same home */
        s->server_conn = 0;
        net_drop(s, c, false);
        Conn *n = net_connect(s, addr, key, PURPOSE_JOIN, relayed);
        if (n) s->server_conn = n->local_id;
        return;
    }

    if (type == M_WELCOME || type == M_SNAPSHOT) {
        if (!reliable || !from_server) { s->stats.packets_rejected++; return; }
        receive_full_world(s, c, type, &r);
        return;
    }

    if (!c->admitted) {
        s->stats.packets_rejected++;
        return;
    }

    if (type >= M_TASK && type <= M_TASK_REFUSE) {
        if (reliable) tasks_receive(s, c, type, &r);
        else s->stats.packets_rejected++;
        return;
    }

    if (from_server) {
        s->last_coordinator_seen = og_time();
        remember_host(s, c);
    }

    switch (type) {
    case M_READY:
        if (s->coordinator && og_reader_done(&r)) {
            c->synced = true;
            if (s->config.use_relay) {
                OgWriter w;
                msg_init(&w, M_RELAY_INFO);
                og_put_u32(&w, s->config.relay.ip);
                og_put_u16(&w, s->config.relay.port);
                net_send(s, c, &w, true);
                og_writer_free(&w);
            }
            broadcast_presence(s);
        }
        break;

    case M_RELAY_INFO: {
        OgAddr a;
        a.ip = og_get_u32(&r);
        a.port = og_get_u16(&r);
        if (from_server && og_reader_done(&r) && a.ip && a.port) {
            if (!s->config.use_relay || !og_addr_equal(a, s->config.relay)) {
                s->config.use_relay = true;
                s->config.relay = a;
                s->relay_registered = false;
                memset(s->relay_cookie, 0, sizeof(s->relay_cookie));
                net_relay_register(s, true);
            }
        }
        break;
    }

    case M_DELTA:
        if (from_server && reliable) receive_delta(s, c, &r);
        else s->stats.packets_rejected++;
        break;

    case M_RESYNC:
        if (s->coordinator && reliable) send_world(s, c, M_SNAPSHOT);
        break;

    case M_ACK_STATE: {
        uint64_t epoch = og_get_u64(&r), seq = og_get_u64(&r);
        uint8_t head[32];
        og_get(&r, head, 32);
        bool durable = og_get_bool(&r);
        if (!s->coordinator || !og_reader_done(&r)) break;
        if (epoch == s->world->epoch && seq <= s->world->sequence) {
            c->ack_sequence = seq;
            memcpy(c->ack_head, head, 32);
            c->durable_replica = durable;
        }
        break;
    }

    case M_MOVE: {
        uint32_t seq = og_get_u32(&r);
        uint64_t epoch = og_get_u64(&r);
        OgVec3 pos = get_vec(&r);
        float yaw = og_get_f32(&r), pitch = og_get_f32(&r);
        if (!s->coordinator || !og_reader_done(&r)) { s->stats.packets_rejected++; break; }
        if (epoch != s->world->epoch) break;
        if (c->last_move_seq && (int32_t)(seq - c->last_move_seq) <= 0) {
            s->stats.duplicates++;
            break;
        }
        c->last_move_seq = seq;
        int actor = og_world_member(s->world, c->key);
        if (actor < 0) break;
        if (!authority_can_write(s) || !game_move(s, actor, pos, yaw, pitch))
            send_correction(s, c, actor);
        break;
    }

    case M_PLAYERS:
        if (from_server && !reliable) {
            receive_players(s, c, &r);
            OgWriter w;
            msg_init(&w, M_PLAYERS_ACK);
            og_put_u32(&w, c->received_snapshot);
            net_send(s, c, &w, false);
            og_writer_free(&w);
        }
        break;

    case M_PLAYERS_ACK: {
        uint32_t seq = og_get_u32(&r);
        if (s->coordinator && og_reader_done(&r) && seq == c->snapshot_seq)
            c->snapshot_confirmed = true;
        break;
    }

    case M_CORRECTION: {
        OgVec3 pos = get_vec(&r);
        float yaw = og_get_f32(&r), pitch = og_get_f32(&r);
        if (!from_server || !og_reader_done(&r)) break;
        int me = local_index(s);
        if (me < 0) break;
        if (fabs(pos.x) > OG_WORLD_LIMIT || fabs(pos.z) > OG_WORLD_LIMIT ||
            pos.y < -1024 || pos.y > 4096) break;
        OgMember *m = &s->world->members[me];
        m->x = pos.x; m->y = pos.y; m->z = pos.z;
        m->yaw = yaw; m->pitch = pitch;
        s->prediction_pending = false;
        break;
    }

    case M_ACTION: {
        uint32_t id = og_get_u32(&r);
        uint64_t epoch = og_get_u64(&r);
        OgAction a;
        action_decode(&r, &a);
        if (!s->coordinator || !reliable || !og_reader_done(&r)) {
            s->stats.packets_rejected++;
            break;
        }
        if (id <= c->last_action) {
            s->stats.duplicates++;
            break;
        }
        c->last_action = id;
        int actor = og_world_member(s->world, c->key);
        if (actor < 0) break;
        if (epoch != s->world->epoch) {
            send_action_result(s, c, id, false, "Action refers to an outdated authority epoch");
            break;
        }
        dispatch_action(s, c, id, actor, &a);
        break;
    }

    case M_ACTION_RESULT: {
        og_get_u32(&r);
        bool ok = og_get_bool(&r);
        char reason[160];
        og_get_str(&r, reason, sizeof(reason));
        if (from_server && og_reader_done(&r) && !ok) {
            session_status(s, "%s", reason);
            session_event(s, "Action rejected: %s", reason);
        }
        break;
    }

    case M_CHAT: {
        uint8_t key[32];
        char text[96];
        og_get(&r, key, 32);
        og_get_str(&r, text, sizeof(text));
        if (from_server && og_reader_done(&r)) {
            int m = og_world_member(s->world, key);
            if (m >= 0) session_event(s, "%s: %s", s->world->members[m].name, text);
        }
        break;
    }

    case M_PRESENCE: {
        uint32_t mask = og_get_u32(&r);
        if (from_server && og_reader_done(&r)) {
            for (int i = 0; i < s->world->member_count; i++) {
                bool online = (mask & (1u << i)) != 0;
                if (i == local_index(s)) online = true;
                /* Visibility is also controlled by interest management. Presence
                 * marks offline players; nearby online players arrive in snapshots. */
                if (!online) s->players[i].online = false;
                else if (i == local_index(s) || same_key(s->world->members[i].key, c->key))
                    s->players[i].online = true;
                s->players[i].present = online;
            }
        }
        break;
    }

    case M_CAPABILITY: {
        OgContribution contribution;
        get_contribution(&r, &contribution);
        bool forwarding = og_get_bool(&r);
        uint16_t relay_port = og_get_u16(&r);
        if (!og_reader_done(&r)) { net_drop(s, c, true); break; }
        c->forwarding_tasks = forwarding;
        c->relay_port = relay_port;
        c->contribution = contribution;
        c->advertised = true;
        c->advertised_at = og_time();
        c->download_kbps = contribution.download_kbps;
        if (!contribution.contribute_storage) c->durable_replica = false;
        break;
    }

    case M_HEARTBEAT: {
        uint64_t epoch = og_get_u64(&r), seq = og_get_u64(&r);
        if (!from_server || !og_reader_done(&r)) break;
        if (epoch != s->world->epoch ||
            (seq > s->world->sequence && seq - s->world->sequence > 64))
            request_resync(s, c);
        break;
    }

    case M_LEAVE: {
        int m = og_world_member(s->world, c->key);
        net_drop(s, c, true);
        if (m >= 0) s->players[m].lost = 0;
        break;
    }

    case M_HANDOFF:
        if (from_server && reliable) authority_receive(s, c, type, &r);
        break;

    case M_REGION_CHECK: {
        uint64_t id = og_get_u64(&r), epoch = og_get_u64(&r), region_epoch = og_get_u64(&r);
        uint8_t region = og_get_u8(&r), actor = og_get_u8(&r);
        OgAction a;
        action_decode(&r, &a);
        if (!from_server || !reliable || !og_reader_done(&r)) break;
        const char *reason = "";
        bool ok = epoch == s->world->epoch && region < s->world->region_count &&
                  s->world->regions[region].epoch == region_epoch &&
                  same_key(s->world->regions[region].coordinator, s->identity.public_key) &&
                  find_region(s->world, a.x, a.z) == region;
        if (!ok) reason = "Regional authority is outdated";
        else ok = game_validate(s, actor, &a, &reason);
        OgWriter w;
        msg_init(&w, M_REGION_RESULT);
        og_put_u64(&w, id);
        og_put_u8(&w, ok ? 1 : 0);
        og_put_str(&w, reason);
        net_send(s, c, &w, true);
        og_writer_free(&w);
        break;
    }

    case M_REGION_RESULT: {
        uint64_t id = og_get_u64(&r);
        bool ok = og_get_bool(&r);
        char reason[160];
        og_get_str(&r, reason, sizeof(reason));
        if (!s->coordinator || !og_reader_done(&r)) break;
        for (int i = 0; i < 64; i++) {
            PendingAction *p = &s->pending[i];
            if (p->used && p->id == id && p->regional_conn == c->local_id) {
                if (p->region >= s->world->region_count ||
                    s->world->regions[p->region].epoch != p->region_epoch) {
                    /* Authority changed; the global coordinator revalidates. */
                    ok = true;
                }
                session_finish_pending(s, p, ok, reason);
                break;
            }
        }
        break;
    }

    case M_ROTATE:
        if (s->coordinator && reliable) receive_rotation(s, c, &r);
        break;

    case M_ROTATED: {
        uint8_t key[32];
        og_get(&r, key, 32);
        if (from_server && og_reader_done(&r) && s->rotating &&
            same_key(key, s->pending_identity.public_key)) {
            og_wipe(&s->identity, sizeof(s->identity));
            s->identity = s->pending_identity;
            og_wipe(&s->pending_identity, sizeof(s->pending_identity));
            s->rotating = false;
            session_event(s, "Identity key rotated");
        }
        break;
    }

    default:
        s->stats.packets_rejected++;
        break;
    }
}

static void send_local_movement(OgSession *s) {
    Conn *c = server_connection(s);
    int me = local_index(s);
    if (!c || me < 0) return;
    OgMember *m = &s->world->members[me];
    OgWriter w;
    msg_init(&w, M_MOVE);
    og_put_u32(&w, s->move_seq++);
    og_put_u64(&w, s->world->epoch);
    put_vec(&w, (OgVec3){m->x, m->y, m->z});
    og_put_f32(&w, m->yaw);
    og_put_f32(&w, m->pitch);
    net_send(s, c, &w, false);
    og_writer_free(&w);
}

void og_session_move(OgSession *s, OgVec3 position, float yaw, float pitch) {
    if (!s || !s->ready) return;
    int me = local_index(s);
    if (me < 0) return;
    if (s->coordinator) {
        if (!authority_can_write(s)) return;
        if (!game_move(s, me, position, yaw, pitch))
            session_status(s, "Movement rejected");
        return;
    }
    if (s->election) return;

    /* Predict locally using the same validation, then send to the authority. */
    OgMember *m = &s->world->members[me];
    if (!game_move(s, me, position, yaw, pitch)) {
        session_status(s, "Movement rejected");
        return;
    }
    (void)m;
    s->prediction_pending = true;
    s->prediction_time = og_time();
    s->move_pending = true;
}

void og_session_update(OgSession *s, double dt) {
    if (!s) return;
    double now = og_time();
    s->now = now;
    if (!isfinite(dt) || dt < 0) dt = 0;
    if (dt > 1.0) dt = 1.0;

    net_poll(s);
    net_reap(s);

    double step = 1.0 / s->config.tick_rate;
    s->accumulator += dt;
    unsigned ticks = 0;
    while (s->accumulator + 1e-9 >= step && ticks < 8) {
        s->accumulator -= step;
        ticks++;
        if (s->ready && s->coordinator) s->world->tick++;
    }
    if (ticks == 8 && s->accumulator > step) s->accumulator = 0;

    if (!s->coordinator && s->move_pending && now - s->last_move_send >= step) {
        send_local_movement(s);
        s->move_pending = false;
        s->last_move_send = now;
    } else if (!s->coordinator && s->prediction_pending &&
               now - s->last_move_send >= 0.5) {
        /* Repeat the final predicted position because movement is unreliable. */
        send_local_movement(s);
        s->last_move_send = now;
        if (now - s->prediction_time > 2.0) s->prediction_pending = false;
    }

    if (s->reconnect_initial && !s->rejected && !s->incompatible &&
        now - s->initial_retry >= 1.0) {
        s->initial_retry = now;
        if (s->initial_attempts++ < 5) {
            Conn *c = net_connect(s, s->initial_addr,
                                  s->initial_pinned ? s->initial_key : NULL,
                                  PURPOSE_JOIN, s->config.use_relay && s->initial_pinned);
            if (c) {
                s->server_conn = c->local_id;
                s->reconnect_initial = false;
            }
        } else {
            s->reconnect_initial = false;
            s->rejected = true;
        }
    }

    /* Periodically establish fresh ephemeral transport keys. */
    if (!s->coordinator && s->ready && !s->election && !s->rotating) {
        Conn *current = server_connection(s);
        if (current && current->state == C_ESTABLISHED &&
            (now - current->established > 1800.0 || current->tx_counter > 1000000) &&
            current->send_count == 0) {
            bool exists = false;
            for (int i = 0; i < MAX_CONNS; i++)
                if (s->conns[i] && s->conns[i]->state != C_CLOSED && s->conns[i]->refreshing)
                    exists = true;
            if (!exists) {
                Conn *fresh = net_connect(s, current->addr, current->key, PURPOSE_JOIN, current->relayed);
                if (fresh) fresh->refreshing = true;
            }
        }
    }

    authority_update(s);
    session_pending_update(s);
    tasks_update(s);
    updates_poll(s);
    compat_update(s);

    if (s->coordinator && s->socket) {
        if (now - s->last_heartbeat >= 0.5) {
            s->last_heartbeat = now;
            OgWriter w;
            msg_init(&w, M_HEARTBEAT);
            og_put_u64(&w, s->world->epoch);
            og_put_u64(&w, s->world->sequence);
            session_broadcast(s, &w, false, false);
            og_writer_free(&w);
            broadcast_presence(s);
            for (int i = 0; i < MAX_CONNS; i++) {
                Conn *c = s->conns[i];
                if (c && c->state == C_ESTABLISHED && c->admitted &&
                    now - c->advertised_at >= 2.0) {
                    c->advertised_at = now;
                    session_send_capability(s, c);
                }
            }
        }
        if (now - s->last_snapshot >= 0.05) {
            s->last_snapshot = now;
            send_players(s);
        }
        if (now - s->last_regions >= 1.0) {
            s->last_regions = now;
            authority_regions(s);
        }
        discovery_announce(s);
    }

    if (s->coordinator && s->ready && !s->election && s->world->civ && s->world->civ->rng) {
        if (s->last_civ_day == 0) s->last_civ_day = now;
        /* One simulated day of the world economy passes every 30 seconds. */
        if (now - s->last_civ_day >= 30.0 && authority_can_write(s)) {
            s->last_civ_day = now;
            game_shuffle(s->world);
            og_civ_day(s->world);
            if (og_civ_validate(s->world->civ, s->world->member_count))
                commit_world(s, (const uint8_t *)"civ-day", 7);
            else og_world_copy(s->world, s->replicated);
        }
    }

    if (s->coordinator && s->movement_dirty && now - s->last_save >= 5.0) {
        s->last_save = now;
        if (s->persistence) {
            if (og_persistence_record(s->persistence, s->world)) s->movement_dirty = false;
            else session_status(s, "Failed to save player movement");
        } else s->movement_dirty = false;
    }
    if (s->persistence && now - s->last_checkpoint >= 60.0) {
        s->last_checkpoint = now;
        OgPersistenceStats ps;
        og_persistence_stats(s->persistence, &ps);
        if (ps.journal_records) og_persistence_checkpoint(s->persistence, s->world);
    }

    net_relay_register(s, false);
    og_router_poll(s->router);
    if (s->member_relay) og_relay_poll(s->member_relay);
    net_flush(s);

    if (now - s->rate_time >= 1.0) {
        double elapsed = now - s->rate_time;
        s->stats.upload_rate = (double)(s->stats.bytes_sent - s->rate_sent) / elapsed;
        s->stats.download_rate = (double)(s->stats.bytes_received - s->rate_received) / elapsed;
        s->rate_sent = s->stats.bytes_sent;
        s->rate_received = s->stats.bytes_received;
        s->rate_time = now;
    }
}

OgWorld *og_session_world(OgSession *s) {
    return s ? s->world : NULL;
}

const OgIdentity *og_session_identity(OgSession *s) {
    return s ? &s->identity : NULL;
}

bool og_session_action(OgSession *s, const OgAction *action) {
    if (!s || !action || !s->ready) return false;
    if (action->type == OG_ACT_ROTATE_KEY) {
        if (!og_is_zero(action->target, 32)) {
            session_status(s, "Use og_session_rotate_identity to supply a replacement identity");
            return false;
        }
        OgIdentity next;
        if (!og_identity_generate(&next, s->identity.name)) return false;
        bool ok = og_session_rotate_identity(s, &next);
        og_wipe(&next, sizeof(next));
        return ok;
    }
    if (!og_text_valid(action->text, sizeof(action->text), true)) {
        session_status(s, "Invalid action text");
        return false;
    }
    int me = local_index(s);
    if (me < 0) return false;
    if (s->coordinator) return dispatch_action(s, NULL, 0, me, action);

    Conn *c = server_connection(s);
    if (!c || s->election) {
        session_status(s, "Waiting for world coordinator");
        return false;
    }
    const char *reason = "";
    if (!game_validate(s, me, action, &reason)) {
        session_status(s, "%s", reason);
        return false;
    }
    OgWriter w;
    msg_init(&w, M_ACTION);
    og_put_u32(&w, s->action_seq++);
    og_put_u64(&w, s->world->epoch);
    action_encode(&w, action);
    bool ok = net_send(s, c, &w, true);
    og_writer_free(&w);
    if (ok && action->type == OG_ACT_SET_ROLE && action->amount == OG_ROLE_OWNER)
        memcpy(s->heir, action->target, 32);
    return ok;
}

bool og_session_rotate_identity(OgSession *s, const OgIdentity *replacement) {
    if (!s || !replacement || !s->ready || s->rotating) return false;
    OgIdentity check;
    if (!og_identity_from_seed(&check, replacement->seed, replacement->name)) return false;
    bool valid = same_key(check.public_key, replacement->public_key);
    og_wipe(&check, sizeof(check));
    if (!valid || og_world_member(s->world, replacement->public_key) >= 0) return false;

    if (s->coordinator) {
        uint8_t old[32];
        memcpy(old, s->identity.public_key, 32);
        if (!apply_rotation(s, old, replacement->public_key)) return false;
        og_wipe(&s->identity, sizeof(s->identity));
        s->identity = *replacement;
        if (s->config.use_relay) {
            s->relay_registered = false;
            net_relay_register(s, true);
        }
        session_event(s, "Identity key rotated");
        return true;
    }

    Conn *c = server_connection(s);
    if (!c) return false;
    uint8_t data[80], old_sig[64], new_sig[64];
    rotation_data(s, s->identity.public_key, replacement->public_key, data);
    og_sign(&s->identity, "identity-rotation", data, sizeof(data), old_sig);
    og_sign(replacement, "identity-rotation", data, sizeof(data), new_sig);
    OgWriter w;
    msg_init(&w, M_ROTATE);
    og_put(&w, replacement->public_key, 32);
    og_put(&w, old_sig, 64);
    og_put(&w, new_sig, 64);
    bool ok = net_send(s, c, &w, true);
    og_writer_free(&w);
    if (ok) {
        s->pending_identity = *replacement;
        s->rotating = true;
    }
    return ok;
}

bool og_session_save(OgSession *s) {
    if (!s || !s->ready) return false;
    if (!s->coordinator) {
        if (!s->contribution.contribute_storage) {
            session_status(s, "Storage contribution is disabled");
            return false;
        }
        authority_save_replica(s, true);
        return s->persistence != NULL;
    }
    if (!s->persistence) {
        session_status(s, "Session has no persistent storage");
        return false;
    }
    bool ok = og_persistence_record(s->persistence, s->world) &&
              og_persistence_checkpoint(s->persistence, s->world);
    if (ok) s->movement_dirty = false;
    else session_status(s, "Failed to save world");
    return ok;
}

bool og_session_invite_ex(OgSession *s, uint8_t role, unsigned valid_seconds,
                          const uint8_t *bound_key, uint8_t uses, char *out, size_t cap) {
    if (!s || !out || !cap) return false;
    out[0] = 0;
    if (!s->coordinator || !s->socket || !s->hosting || !authority_can_write(s)) {
        session_status(s, "Only an active host can create invitations");
        return false;
    }
    int me = local_index(s);
    if (me < 0 || s->world->members[me].role < OG_ROLE_ADMIN) return false;
    if (role < OG_ROLE_VISITOR || role > OG_ROLE_MEMBER || !valid_seconds || !uses) return false;
    if (s->world->access == OG_ACCESS_PRIVATE) {
        session_status(s, "Private worlds do not accept invitations");
        return false;
    }

    OgWorld *w = s->world;
    int slot = -1;
    uint64_t now = og_unix_time();
    for (int i = 0; i < w->invite_count; i++) {
        OgInvite *v = &w->invites[i];
        if (v->revoked || v->expires <= now || v->uses >= v->max_uses) { slot = i; break; }
    }
    if (slot < 0) {
        if (w->invite_count >= OG_MAX_INVITES) return false;
        slot = w->invite_count++;
    }
    uint8_t token[32];
    if (!og_random(token, sizeof(token))) return false;
    OgInvite *v = &w->invites[slot];
    memset(v, 0, sizeof(*v));
    og_hash(v->token_hash, token, 32);
    if (bound_key) memcpy(v->bound_key, bound_key, 32);
    v->expires = now + valid_seconds;
    v->role = role;
    v->max_uses = uses;

    bool ok = encode_join(s, token, v->expires, role, out, cap);
    if (ok) ok = commit_world(s, v->token_hash, 32);
    else og_world_copy(w, s->replicated);
    og_wipe(token, sizeof(token));
    if (!ok) out[0] = 0;
    return ok;
}

bool og_session_invite(OgSession *s, uint8_t role, unsigned valid_seconds, char *out, size_t cap) {
    return og_session_invite_ex(s, role, valid_seconds, NULL, 1, out, cap);
}

bool og_session_address(OgSession *s, char *out, size_t cap) {
    if (!s || !s->coordinator || !s->hosting) return false;
    return encode_join(s, NULL, 0, 0, out, cap);
}

size_t og_session_players(OgSession *s, OgPlayerView *out, size_t cap) {
    if (!s || !out || !s->ready) return 0;
    size_t count = 0;
    double now = og_time();
    int me = local_index(s);
    for (int i = 0; i < s->world->member_count && count < cap; i++) {
        OgMember *m = &s->world->members[i];
        PlayerRuntime *p = &s->players[i];
        OgPlayerView *v = &out[count++];
        memset(v, 0, sizeof(*v));
        memcpy(v->key, m->key, 32);
        og_copy(v->name, sizeof(v->name), m->name);
        v->local = i == me;
        v->online = p->online;
        if (v->local || s->coordinator) {
            v->position = (OgVec3){m->x, m->y, m->z};
            v->yaw = m->yaw;
            v->pitch = m->pitch;
        } else {
            v->position = interpolated(p, now, &v->yaw, &v->pitch);
        }
    }
    return count;
}

void og_session_stats(const OgSession *s, OgSessionStats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s) return;
    *out = s->stats;
    double latency = 0;
    unsigned latency_count = 0;
    for (int i = 0; i < MAX_CONNS; i++) {
        const Conn *c = s->conns[i];
        if (!c || c->state != C_ESTABLISHED || !c->admitted) continue;
        out->connected_peers++;
        latency += c->srtt * 1000.0;
        latency_count++;
        if (c->durable_replica) out->replicas++;
    }
    if (s->persistence) out->replicas++;
    out->latency_ms = latency_count ? latency / latency_count : 0;
    out->loss_percent = out->packets_sent ?
        100.0 * (double)out->packets_lost / (double)out->packets_sent : 0;
    out->ready = s->ready;
    out->coordinator = s->coordinator;
    out->writable = s->ready && !s->election && !s->rejected &&
                    (s->coordinator ? authority_can_write((OgSession *)s) : s->writable);
    if (s->ready) {
        out->epoch = s->world->epoch;
        out->sequence = s->world->sequence;
    }
}

const char *og_session_status(const OgSession *s) {
    return s ? s->status : "No session";
}

bool og_session_message(OgSession *s, char *out, size_t cap) {
    if (!s || !out || !cap || !s->message_count) return false;
    og_copy(out, cap, s->messages[s->message_head]);
    s->message_head = (s->message_head + 1) % 32;
    s->message_count--;
    return true;
}

void og_session_set_contribution(OgSession *s, const OgContribution *c) {
    if (!s || !c) return;
    bool had_storage = s->contribution.contribute_storage;
    s->contribution = sanitize(c);
    double up = kbps_bytes(s->contribution.upload_kbps);
    double down = kbps_bytes(s->contribution.download_kbps);
    bucket_rate(&s->upload, up, OG_MAX(up / 4, 4800));
    bucket_rate(&s->download, down, OG_MAX(down / 4, 4800));
    tasks_contribution(s);

    if (s->contribution.relay && !s->member_relay) {
        OgRelayConfig rc;
        memset(&rc, 0, sizeof(rc));
        rc.loopback_only = s->config.loopback_only;
        rc.max_clients = OG_MAX_MEMBERS;
        rc.bandwidth_kbps = s->contribution.upload_kbps;
        s->member_relay = og_relay_open(&rc);
        if (!s->member_relay) session_status(s, "Could not start voluntary relay");
    } else if (!s->contribution.relay && s->member_relay) {
        og_relay_close(s->member_relay);
        s->member_relay = NULL;
    }

    if (!s->coordinator && s->ready) {
        if (s->contribution.contribute_storage) authority_save_replica(s, true);
        else if (had_storage && s->persistence) {
            og_persistence_close(s->persistence);
            s->persistence = NULL;
            if (s->directory[0]) og_persistence_delete(s->directory);
        }
    }

    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c2 = s->conns[i];
        if (c2 && c2->state == C_ESTABLISHED && c2->admitted)
            session_send_capability(s, c2);
    }
}

const OgContribution *og_session_contribution(const OgSession *s) {
    return s ? &s->contribution : NULL;
}

bool og_session_incompatible(const OgSession *s) {
    return s && s->incompatible;
}

bool og_session_set_quorum(OgSession *s, bool enabled) {
    if (!s || !s->coordinator || !s->ready) return false;
    if (!same_key(s->identity.public_key, s->world->owner)) return false;
    if (s->world->quorum == enabled) return true;
    if (!authority_can_write(s)) return false;
    s->world->quorum = enabled;
    return commit_world(s, (const uint8_t *)"quorum", 6);
}

bool og_session_export_conflict(OgSession *s, const char *path) {
    if (!s || !s->has_conflict) return false;
    return og_world_export(s->conflict, path);
}

void og_session_destroy(OgSession *s) {
    if (!s) return;
    if (s->socket) {
        if (s->coordinator && s->ready) {
            authority_handoff(s);
        } else {
            Conn *c = server_connection(s);
            if (c && c->state == C_ESTABLISHED) {
                OgWriter w;
                msg_init(&w, M_LEAVE);
                net_send(s, c, &w, true);
                og_writer_free(&w);
            }
        }
        net_goodbye(s);
    }

    if (s->ready && s->persistence) {
        if (s->coordinator || s->contribution.contribute_storage) {
            if (!og_persistence_record(s->persistence, s->world)) {
                /* The previous durable journal remains available for recovery. */
            }
        }
    }

    s->destroying = true;
    updates_detach_session(s);
    compat_session_free(s);
    tasks_destroy(s);
    net_close(s);
    og_router_close(s->router);
    og_relay_close(s->member_relay);
    og_persistence_close(s->persistence);
    og_world_delete(s->world);
    og_world_delete(s->replicated);
    og_world_delete(s->conflict);
    og_wipe(s, sizeof(*s));
    og_free(s);
}

bool og_session_use_member_relay(OgSession *s, const uint8_t member[32]) {
    if (!s || !member || !s->coordinator || !s->socket) return false;
    Conn *c = conn_by_key(s, member);
    if (!c || c->state != C_ESTABLISHED || !c->admitted || !c->relay_port) return false;
    if (c->relayed) return false;
    s->config.use_relay = true;
    s->config.relay.ip = c->addr.ip;
    s->config.relay.port = c->relay_port;
    s->relay_registered = false;
    memset(s->relay_cookie, 0, sizeof(s->relay_cookie));
    net_relay_register(s, true);
    return true;
}
