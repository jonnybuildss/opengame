#include "internal.h"
#include "../updates/internal.h"

enum { U_NONE = 0, U_WAITING, U_READY, U_DECLINED, U_SENT };

void compat_put_info(OgWriter *w, const OgReleaseInfo *i) {
    og_put_str(w, i->version);
    og_put_u16(w, i->protocol_min);
    og_put_u16(w, i->protocol_max);
    og_put_u32(w, i->content_min);
    og_put_u32(w, i->content_max);
    og_put_u32(w, i->security_level);
    og_put_u32(w, i->min_security_level);
    og_put(w, i->release_hash, 32);
}

void compat_get_info(OgReader *r, OgReleaseInfo *i) {
    memset(i, 0, sizeof(*i));
    og_get_str(r, i->version, sizeof(i->version));
    i->protocol_min = og_get_u16(r);
    i->protocol_max = og_get_u16(r);
    i->content_min = og_get_u32(r);
    i->content_max = og_get_u32(r);
    i->security_level = og_get_u32(r);
    i->min_security_level = og_get_u32(r);
    og_get(r, i->release_hash, 32);
    if (r->ok && !up_version_valid(i->version)) r->ok = false;
}

static bool same_info(const OgReleaseInfo *a, const OgReleaseInfo *b) {
    return !strcmp(a->version, b->version) && a->protocol_min == b->protocol_min &&
           a->protocol_max == b->protocol_max && a->content_min == b->content_min &&
           a->content_max == b->content_max && a->security_level == b->security_level &&
           a->min_security_level == b->min_security_level &&
           og_equal(a->release_hash, b->release_hash, 32);
}

static bool copy_manifest(OgSession *s, const uint8_t *data, size_t len) {
    if (!data || !len || len > OG_UPDATE_MANIFEST_MAX) return false;
    s->manifest = og_alloc(len);
    if (!s->manifest) return false;
    memcpy(s->manifest, data, len);
    s->manifest_len = len;
    return true;
}

bool compat_session_init(OgSession *s) {
    const OgSessionCompat *cfg = s->config.compat;
    s->config.compat = NULL;
    if (cfg) {
        OgNetwork check;
        if (!og_network_init(&check, cfg->network.name,
                             cfg->network.signed_releases ? cfg->network.release_key : NULL) ||
            !og_network_equal(&check, &cfg->network)) return false;
        s->network = check;
        s->release = cfg->release;
        if (!memchr(s->release.version, 0, sizeof(s->release.version)) ||
            !up_version_valid(s->release.version) ||
            s->release.protocol_min < OG_PROTOCOL_MIN || s->release.protocol_max > OG_PROTOCOL_MAX ||
            s->release.protocol_min > s->release.protocol_max ||
            !s->release.content_min || s->release.content_min > s->release.content_max ||
            s->release.content_max > 0xffffu) return false;
        if (cfg->manifest_len && !copy_manifest(s, cfg->manifest, cfg->manifest_len)) return false;
        if (cfg->policy_len && og_policy_accept(&s->policy, &s->network, cfg->policy, cfg->policy_len)) {
            memcpy(s->policy_raw, cfg->policy, cfg->policy_len);
            s->policy_len = cfg->policy_len;
        }
    } else {
        if (!og_network_default(&s->network)) return false;
        og_release_local(&s->release);
        if (s->network.signed_releases) {
            OgLocalRelease *local = og_alloc(sizeof(*local));
            if (!local) return false;
            if (og_local_release_load(local, &s->network, NULL, NULL)) {
                s->release = local->info;
                if (!copy_manifest(s, local->manifest, local->manifest_len)) {
                    og_local_release_free(local);
                    og_free(local);
                    return false;
                }
            }
            og_local_release_free(local);
            og_free(local);
        }
    }
    OgCompatResult r = og_compat_verify_release(&s->network, &s->release, &s->release,
                                                s->manifest, s->manifest_len, &s->policy);
    s->multiplayer_allowed = r == OG_COMPAT_OK;
    s->compat_result = r;
    s->content = s->release.content_max;
    return true;
}

void compat_session_free(OgSession *s) {
    og_free(s->manifest);
    s->manifest = NULL;
    s->manifest_len = 0;
}

bool compat_bind_world(OgSession *s, const char *dir) {
    if (!dir || !dir[0]) return true;
    OgWorldBinding b;
    int st = og_binding_read(dir, &b);
    if (st == 0) {
        memcpy(b.network, s->network.id, 32);
        b.content_version = s->content;
        if (!og_binding_write(dir, &b)) {
            session_status(s, "Could not record the world's network");
            return false;
        }
        return true;
    }
    OgCompatResult r = st < 0 ? OG_COMPAT_MISMATCH :
                       !og_equal(b.network, s->network.id, 32) ? OG_COMPAT_NETWORK :
                       (b.content_version < s->release.content_min ||
                        b.content_version > s->release.content_max) ? OG_COMPAT_CONTENT : OG_COMPAT_OK;
    if (r != OG_COMPAT_OK) {
        s->compat_result = r;
        session_status(s, "%s", og_compat_message(r));
        return false;
    }
    s->content = b.content_version;
    return true;
}

uint16_t compat_protocol_min(const OgSession *s) {
    uint16_t min = s->release.protocol_min;
    if (s->network.signed_releases || strcmp(s->network.name, "opengame") ||
        s->release.min_security_level > 1)
        min = OG_MAX(min, (uint16_t)OG_PROTOCOL_NETWORK);
    /* Both sides must understand all replicated world records. */
    if (s->release.protocol_max >= OG_PROTOCOL_BUILDING) min = OG_MAX(min, (uint16_t)OG_PROTOCOL_BUILDING);
    else if (s->release.protocol_max >= OG_PROTOCOL_CIV) min = OG_MAX(min, (uint16_t)OG_PROTOCOL_CIV);
    if (s->policy.min_protocol) min = OG_MAX(min, s->policy.min_protocol);
    return min;
}

OgCompatResult compat_check_peer(OgSession *s, const OgReleaseInfo *remote, uint8_t purpose) {
    OgCompatResult r = og_compat_check(&s->network, &s->release, remote, &s->policy);
    if (r == OG_COMPAT_CONTENT && purpose == PURPOSE_UPDATE) {
        OgReleaseInfo relaxed = *remote;
        relaxed.content_min = s->release.content_min;
        relaxed.content_max = s->release.content_max;
        r = og_compat_check(&s->network, &s->release, &relaxed, &s->policy);
    }
    return r;
}

static void send_policy(OgSession *s, Conn *c) {
    if (!s->policy_len || c->version < OG_PROTOCOL_UPGRADE) return;
    OgWriter w;
    msg_init(&w, M_POLICY);
    og_put(&w, s->policy_raw, s->policy_len);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

void compat_connected(OgSession *s, Conn *c) {
    if (c->version < OG_PROTOCOL_NETWORK) {
        if (c->initiator) {
            og_copy(c->release.version, sizeof(c->release.version), "0.1.0");
            c->release.protocol_min = c->release.protocol_max = OG_PROTOCOL_LEGACY;
            c->release.content_min = c->release.content_max = c->content;
            c->release.security_level = c->release.min_security_level = 1;
        }
        c->release_verified = true;
        session_connected(s, c);
        return;
    }
    OgWriter w;
    msg_init(&w, M_RELEASE);
    og_put(&w, s->network.id, 32);
    compat_put_info(&w, &s->release);
    og_put_u32(&w, (uint32_t)s->manifest_len);
    og_put(&w, s->manifest, s->manifest_len);
    og_put_u16(&w, (uint16_t)s->policy_len);
    og_put(&w, s->policy_raw, s->policy_len);
    if (!net_send(s, c, &w, true)) net_drop(s, c, true);
    og_writer_free(&w);
}

static void reject_release(OgSession *s, Conn *c, OgCompatResult r) {
    s->stats.packets_rejected++;
    if (c->initiator && c->local_id == s->server_conn) {
        if (!session_was_host(s)) {
            s->incompatible = true;
            s->compat_result = r;
        }
        session_status(s, "%s", og_compat_message(r));
        net_drop(s, c, false);
        return;
    }
    OgWriter w;
    msg_init(&w, M_RELEASE_REJECT);
    og_put_u8(&w, (uint8_t)r);
    compat_put_info(&w, &s->release);
    net_send(s, c, &w, true);
    og_writer_free(&w);
    c->close_after_flush = true;
}

static void enforce_policy(OgSession *s) {
    OgCompatResult self = og_compat_check(&s->network, &s->release, &s->release, &s->policy);
    if (self != OG_COMPAT_OK) {
        s->multiplayer_allowed = false;
        s->compat_result = self;
        s->incompatible = true;
        session_status(s, "%s", og_compat_message(self));
        session_event(s, "Multiplayer disabled: %s", og_compat_message(self));
        for (int i = 0; i < MAX_CONNS; i++)
            if (s->conns[i] && s->conns[i]->state != C_CLOSED) net_drop(s, s->conns[i], true);
        return;
    }
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state != C_ESTABLISHED || !c->release_verified) continue;
        OgCompatResult r = compat_check_peer(s, &c->release, c->purpose);
        if (r == OG_COMPAT_OK && c->version < compat_protocol_min(s)) r = OG_COMPAT_PROTOCOL;
        if (r != OG_COMPAT_OK) {
            reject_release(s, c, r);
            c->admitted = false;
            c->release_verified = false;
        }
    }
}

static bool accept_policy(OgSession *s, const uint8_t *data, size_t len, Conn *from) {
    if (!og_policy_accept(&s->policy, &s->network, data, len)) return false;
    memcpy(s->policy_raw, data, len);
    s->policy_len = len;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && c != from && c->state == C_ESTABLISHED && c->release_verified && c->admitted)
            send_policy(s, c);
    }
    enforce_policy(s);
    return true;
}

static void receive_release(OgSession *s, Conn *c, OgReader *r) {
    uint8_t network[32];
    OgReleaseInfo info;
    og_get(r, network, 32);
    compat_get_info(r, &info);
    uint32_t mlen = og_get_u32(r);
    if (!r->ok || mlen > OG_UPDATE_MANIFEST_MAX || mlen > r->len - r->pos) {
        net_drop(s, c, true);
        return;
    }
    const uint8_t *manifest = r->data + r->pos;
    r->pos += mlen;
    uint16_t plen = og_get_u16(r);
    if (!r->ok || plen > OG_POLICY_MAX_BYTES || plen != r->len - r->pos) {
        net_drop(s, c, true);
        return;
    }
    const uint8_t *policy = r->data + r->pos;
    if (!og_equal(network, s->network.id, 32)) { reject_release(s, c, OG_COMPAT_NETWORK); return; }
    if (!c->initiator && !same_info(&info, &c->release)) { reject_release(s, c, OG_COMPAT_MISMATCH); return; }
    if (c->initiator && c->local_id == s->server_conn) {
        s->remote_release = info;
        s->have_remote_release = true;
    }
    OgCompatResult res = og_compat_verify_release(&s->network, &s->release, &info,
                                                  mlen ? manifest : NULL, mlen, &s->policy);
    if (res == OG_COMPAT_CONTENT && c->purpose == PURPOSE_UPDATE)
        res = compat_check_peer(s, &info, c->purpose);
    if (res == OG_COMPAT_OK && (c->version < info.protocol_min || c->version > info.protocol_max))
        res = OG_COMPAT_PROTOCOL;
    if (res == OG_COMPAT_OK && c->purpose != PURPOSE_UPDATE &&
        (c->content < info.content_min || c->content > info.content_max))
        res = OG_COMPAT_CONTENT;
    if (res != OG_COMPAT_OK) { reject_release(s, c, res); return; }

    c->release = info;
    c->release_verified = true;
    if (plen && accept_policy(s, policy, plen, c) &&
        (c->state != C_ESTABLISHED || !c->release_verified)) return;
    if (!s->ready && c->initiator && c->purpose == PURPOSE_JOIN) s->content = c->content;
    session_connected(s, c);
}

/* ---------- Coordinated upgrades ---------- */

static void upgrade_send(OgSession *s, Conn *c, uint8_t type) {
    OgWriter w;
    msg_init(&w, type);
    og_put_u64(&w, s->upgrade_id);
    og_put_str(&w, s->upgrade.target);
    net_send(s, c, &w, true);
    og_writer_free(&w);
}

static void upgrade_broadcast(OgSession *s, uint8_t type) {
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (c && c->state == C_ESTABLISHED && c->admitted && c->version >= OG_PROTOCOL_UPGRADE)
            upgrade_send(s, c, type);
    }
}

static void upgrade_count(OgSession *s) {
    unsigned ready = s->upgrade.local_ready ? 1 : 0, total = 1;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state != C_ESTABLISHED || !c->admitted || c->upgrade_state == U_NONE) continue;
        total++;
        if (c->upgrade_state == U_READY || c->upgrade_state == U_SENT) ready++;
    }
    s->upgrade.ready = ready;
    s->upgrade.total = total;
}

bool og_session_upgrade_propose(OgSession *s, const char *version) {
    if (!s || !s->coordinator || !s->ready || !up_version_valid(version)) return false;
    if (s->upgrade.phase == OG_UPGRADE_PREPARING || s->upgrade.phase == OG_UPGRADE_ROLLING ||
        s->upgrade.phase == OG_UPGRADE_RESTART) return false;
    if (up_version_cmp(version, s->release.version) <= 0) return false;
    if (!og_random(&s->upgrade_id, sizeof(s->upgrade_id)) || !s->upgrade_id) return false;
    memset(&s->upgrade, 0, sizeof(s->upgrade));
    s->upgrade.phase = OG_UPGRADE_PREPARING;
    og_copy(s->upgrade.target, sizeof(s->upgrade.target), version);
    s->upgrade_deadline = og_time() + 60.0;
    s->upgrade_current = 0;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c) continue;
        c->upgrade_state = U_NONE;
        if (c->state == C_ESTABLISHED && c->admitted && c->version >= OG_PROTOCOL_UPGRADE &&
            up_version_cmp(c->release.version, version) < 0) {
            c->upgrade_state = U_WAITING;
            upgrade_send(s, c, M_UPGRADE_PROPOSE);
        }
    }
    upgrade_count(s);
    session_event(s, "Preparing coordinated upgrade to %s", version);
    return true;
}

bool og_session_upgrade_ready(OgSession *s, bool ready) {
    if (!s || s->upgrade.phase != OG_UPGRADE_PREPARING) return false;
    s->upgrade.local_ready = ready;
    if (s->coordinator) {
        if (!ready) { og_session_upgrade_abort(s); return true; }
        upgrade_count(s);
        return true;
    }
    Conn *c = server_connection(s);
    if (!c) return false;
    OgWriter w;
    msg_init(&w, M_UPGRADE_READY);
    og_put_u64(&w, s->upgrade_id);
    og_put_u8(&w, ready ? 1 : 0);
    bool ok = net_send(s, c, &w, true);
    og_writer_free(&w);
    return ok;
}

void og_session_upgrade_abort(OgSession *s) {
    if (!s || !s->coordinator) return;
    if (s->upgrade.phase != OG_UPGRADE_PREPARING && s->upgrade.phase != OG_UPGRADE_ROLLING) return;
    upgrade_broadcast(s, M_UPGRADE_ABORT);
    s->upgrade.phase = OG_UPGRADE_ABORTED;
    s->upgrade_current = 0;
    for (int i = 0; i < MAX_CONNS; i++) if (s->conns[i]) s->conns[i]->upgrade_state = U_NONE;
    session_event(s, "Coordinated upgrade cancelled");
}

void og_session_upgrade_status(const OgSession *s, OgUpgradeStatus *out) {
    if (!out) return;
    if (s) *out = s->upgrade;
    else memset(out, 0, sizeof(*out));
}

static void receive_upgrade(OgSession *s, Conn *c, uint8_t type, OgReader *r) {
    uint64_t id = og_get_u64(r);
    bool from_server = !s->coordinator && c->local_id == s->server_conn;
    if (type == M_UPGRADE_READY) {
        bool ready = og_get_bool(r);
        if (!og_reader_done(r) || !s->coordinator || !c->admitted || id != s->upgrade_id ||
            s->upgrade.phase != OG_UPGRADE_PREPARING || c->upgrade_state != U_WAITING) return;
        c->upgrade_state = ready ? U_READY : U_DECLINED;
        upgrade_count(s);
        return;
    }
    char target[32];
    og_get_str(r, target, sizeof(target));
    if (!og_reader_done(r) || !from_server || !id || !up_version_valid(target)) return;
    if (type == M_UPGRADE_PROPOSE) {
        if (up_version_cmp(target, s->release.version) <= 0) return;
        memset(&s->upgrade, 0, sizeof(s->upgrade));
        s->upgrade_id = id;
        s->upgrade.phase = OG_UPGRADE_PREPARING;
        og_copy(s->upgrade.target, sizeof(s->upgrade.target), target);
        s->upgrade_deadline = og_time() + 300.0;
        session_event(s, "The host proposed an upgrade to %s", target);
        return;
    }
    if (id != s->upgrade_id || strcmp(target, s->upgrade.target)) return;
    if (type == M_UPGRADE_GO && s->upgrade.phase == OG_UPGRADE_PREPARING && s->upgrade.local_ready) {
        s->upgrade.phase = OG_UPGRADE_RESTART;
    } else if (type == M_UPGRADE_ABORT) {
        s->upgrade.phase = OG_UPGRADE_ABORTED;
    }
}

void compat_update(OgSession *s) {
    double now = og_time();
    if (!s->coordinator) {
        if (s->upgrade.phase == OG_UPGRADE_PREPARING && now > s->upgrade_deadline)
            s->upgrade.phase = OG_UPGRADE_ABORTED;
        return;
    }
    if (s->upgrade.phase == OG_UPGRADE_PREPARING) {
        bool waiting = !s->upgrade.local_ready;
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *c = s->conns[i];
            if (c && c->state == C_ESTABLISHED && c->admitted && c->upgrade_state == U_WAITING)
                waiting = true;
        }
        if (waiting) {
            if (now > s->upgrade_deadline) og_session_upgrade_abort(s);
            return;
        }
        if (s->persistence && !og_session_save(s)) { og_session_upgrade_abort(s); return; }
        s->upgrade.phase = OG_UPGRADE_ROLLING;
    }
    if (s->upgrade.phase != OG_UPGRADE_ROLLING) return;

    if (s->upgrade_current) {
        /* Wait until the restarting peer returns on the target release. */
        Conn *back = conn_by_key(s, s->upgrade_current_key);
        bool returned = back && back->state == C_ESTABLISHED && back->admitted &&
                        back->local_id != s->upgrade_current &&
                        up_version_cmp(back->release.version, s->upgrade.target) >= 0;
        if (!returned && now < s->upgrade_deadline) return;
        Conn *old = conn_by_id(s, s->upgrade_current);
        if (old) old->upgrade_state = U_NONE;
        s->upgrade_current = 0;
    }
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state != C_ESTABLISHED || !c->admitted || c->upgrade_state != U_READY) continue;
        c->upgrade_state = U_SENT;
        s->upgrade_current = c->local_id;
        memcpy(s->upgrade_current_key, c->key, 32);
        s->upgrade_deadline = now + 45.0;
        upgrade_send(s, c, M_UPGRADE_GO);
        return;
    }
    if (s->persistence && !og_session_save(s)) { og_session_upgrade_abort(s); return; }
    s->upgrade.phase = OG_UPGRADE_RESTART;
}

void compat_disconnected(OgSession *s, Conn *c) {
    if (!s->coordinator && c->local_id == s->server_conn && s->upgrade.phase == OG_UPGRADE_PREPARING)
        s->upgrade.phase = OG_UPGRADE_ABORTED;
}

bool compat_receive(OgSession *s, Conn *c, uint8_t type, OgReader *r, bool reliable) {
    if (type == M_RELEASE_REJECT && reliable && c->version >= OG_PROTOCOL_NETWORK) {
        uint8_t code = og_get_u8(r);
        OgReleaseInfo info;
        compat_get_info(r, &info);
        if (og_reader_done(r) && code > OG_COMPAT_OK && code <= OG_COMPAT_MISMATCH &&
            c->initiator && c->local_id == s->server_conn) {
            if (!session_was_host(s)) {
                s->incompatible = true;
                s->compat_result = (OgCompatResult)code;
                s->remote_release = info;
                s->have_remote_release = true;
            }
            session_status(s, "%s", og_compat_message((OgCompatResult)code));
            net_drop(s, c, false);
        }
        return true;
    }
    if (!c->release_verified) {
        if (type == M_RELEASE && reliable && !c->close_after_flush) receive_release(s, c, r);
        else s->stats.packets_rejected++;
        return true;
    }
    if (type == M_RELEASE) {
        s->stats.packets_rejected++;
        return true;
    }
    if (type == M_POLICY) {
        if (reliable && c->version >= OG_PROTOCOL_UPGRADE && c->admitted)
            accept_policy(s, r->data, r->len, c);
        else s->stats.packets_rejected++;
        return true;
    }
    if (type >= M_UPGRADE_PROPOSE && type <= M_UPGRADE_ABORT) {
        if (reliable && c->version >= OG_PROTOCOL_UPGRADE && c->admitted) receive_upgrade(s, c, type, r);
        else s->stats.packets_rejected++;
        return true;
    }
    return false;
}

/* ---------- Public accessors ---------- */

const OgNetwork *og_session_network(const OgSession *s) { return s ? &s->network : NULL; }
const OgReleaseInfo *og_session_release(const OgSession *s) { return s ? &s->release : NULL; }
OgCompatResult og_session_compat_result(const OgSession *s) { return s ? s->compat_result : OG_COMPAT_MISMATCH; }
uint32_t og_session_content(const OgSession *s) { return s ? s->content : 0; }
const OgSecurityPolicy *og_session_policy(const OgSession *s) { return s ? &s->policy : NULL; }

bool og_session_remote_release(const OgSession *s, OgReleaseInfo *out) {
    if (!s || !out || !s->have_remote_release) return false;
    *out = s->remote_release;
    return true;
}

uint16_t og_session_peer_protocol(OgSession *s, const uint8_t key[32]) {
    if (!s || !key) return 0;
    Conn *c = conn_by_key(s, key);
    return c && c->state == C_ESTABLISHED && c->release_verified ? c->version : 0;
}

bool og_session_set_policy(OgSession *s, const void *data, size_t len) {
    return s && data && len <= OG_POLICY_MAX_BYTES && accept_policy(s, data, len, NULL);
}

size_t og_session_policy_bytes(const OgSession *s, uint8_t *out, size_t cap) {
    if (!s || !out || !s->policy_len || cap < s->policy_len) return 0;
    memcpy(out, s->policy_raw, s->policy_len);
    return s->policy_len;
}

bool og_session_prepare_restart(OgSession *s, OgResume *resume) {
    if (!s || !resume || !s->ready) return false;
    memset(resume, 0, sizeof(*resume));
    memcpy(resume->world_id, s->world->id, 16);
    resume->port = s->socket ? og_udp_port(s->socket) : s->config.port;
    resume->lan = s->config.discovery;
    resume->expires = og_unix_time() + 300;
    if (s->coordinator) {
        if (s->persistence && !og_session_save(s)) return false;
        resume->hosting = s->hosting;
        if (s->hosting && s->socket) {
            memset(s->successor, 0, 32);
            authority_handoff(s);
            net_flush(s);
            if (!og_is_zero(s->successor, 32)) {
                resume->hosting = false;
                og_addr_format(s->successor_addr, resume->invitation, sizeof(resume->invitation));
                memcpy(resume->host_key, s->successor, 32);
                s->coordinator = false;
                s->hosting = false;
                s->rejected = true; /* suppress a second handoff during destruction */
            }
        }
        return true;
    }
    Conn *c = server_connection(s);
    if (!c) return false;
    if (s->contribution.contribute_storage) authority_save_replica(s, true);
    og_addr_format(c->addr, resume->invitation, sizeof(resume->invitation));
    memcpy(resume->host_key, c->key, 32);
    return true;
}
