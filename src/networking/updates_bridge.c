#include "internal.h"

#define UPDATE_REQUESTS 16

enum { U_FREE, U_QUEUED, U_SENT, U_DONE, U_FAILED };

typedef struct {
    int state;
    uint64_t id;
    uint8_t hash[32];
    size_t length;
    uint8_t *data;
    double deadline;
    uint64_t peer;
    uint64_t tried[MAX_CONNS];
    unsigned tried_count;
} UpdateRequest;

struct OgSessionUpdates {
    OgMutex *mutex;
    OgSession *session;
    OgSessionUpdateServe serve;
    void *user;
    unsigned timeout_ms;
    uint64_t next_id;
    UpdateRequest requests[UPDATE_REQUESTS];
};

OgSessionUpdates *og_session_updates_attach(OgSession *s, unsigned timeout_ms) {
    if (!s || s->updates) return NULL;
    OgSessionUpdates *u = (OgSessionUpdates *)og_calloc(1, sizeof(*u));
    if (!u) return NULL;
    u->mutex = og_mutex_create();
    if (!u->mutex) { og_free(u); return NULL; }
    u->session = s;
    u->timeout_ms = timeout_ms ? timeout_ms : 5000;
    u->next_id = 1;
    s->updates = u;
    return u;
}

void og_session_updates_serve(OgSessionUpdates *u, OgSessionUpdateServe serve, void *user) {
    if (!u) return;
    og_mutex_lock(u->mutex);
    u->serve = serve;
    u->user = user;
    og_mutex_unlock(u->mutex);
}

uint64_t og_session_updates_request(OgSessionUpdates *u, const uint8_t hash[32], size_t length) {
    if (!u || !hash || !length || length > OG_UPDATE_CHUNK) return 0;
    og_mutex_lock(u->mutex);
    uint64_t id = 0;
    if (u->session && u->session->contribution.peer_updates) {
        for (int i = 0; i < UPDATE_REQUESTS; i++) {
            UpdateRequest *r = &u->requests[i];
            if (r->state == U_FREE) {
                memset(r, 0, sizeof(*r));
                r->state = U_QUEUED;
                r->id = id = u->next_id++;
                memcpy(r->hash, hash, 32);
                r->length = length;
                r->deadline = og_time() + u->timeout_ms / 1000.0;
                break;
            }
        }
    }
    og_mutex_unlock(u->mutex);
    return id;
}

int og_session_updates_result(OgSessionUpdates *u, uint64_t request,
                              uint8_t *out, size_t capacity, size_t *length) {
    if (!u || !request) return -1;
    int result = -1;
    og_mutex_lock(u->mutex);
    for (int i = 0; i < UPDATE_REQUESTS; i++) {
        UpdateRequest *r = &u->requests[i];
        if (r->state == U_FREE || r->id != request) continue;
        if (r->state == U_DONE) {
            if (out && capacity >= r->length) {
                memcpy(out, r->data, r->length);
                if (length) *length = r->length;
                result = 1;
            }
        } else if (r->state != U_FAILED) {
            result = 0;
            break;
        }
        og_free(r->data);
        memset(r, 0, sizeof(*r));
        break;
    }
    og_mutex_unlock(u->mutex);
    return result;
}

void og_session_updates_cancel(OgSessionUpdates *u, uint64_t request) {
    if (!u || !request) return;
    og_mutex_lock(u->mutex);
    for (int i = 0; i < UPDATE_REQUESTS; i++) {
        UpdateRequest *r = &u->requests[i];
        if (r->state != U_FREE && r->id == request) {
            og_free(r->data);
            memset(r, 0, sizeof(*r));
        }
    }
    og_mutex_unlock(u->mutex);
}

static bool fetch(void *user, const uint8_t hash[32], uint8_t *out, size_t len) {
    OgSessionUpdates *u = (OgSessionUpdates *)user;
    uint64_t id = og_session_updates_request(u, hash, len);
    if (!id) return false;
    for (;;) {
        int result = og_session_updates_result(u, id, out, len, NULL);
        if (result == 1) return true;
        if (result < 0) return false;
        og_sleep_ms(2);
    }
}

OgUpdatePeers og_session_updates_peers(OgSessionUpdates *u) {
    OgUpdatePeers p;
    memset(&p, 0, sizeof(p));
    if (u) {
        p.user = u;
        p.fetch = fetch;
    }
    return p;
}

static Conn *next_peer(OgSession *s, UpdateRequest *r) {
    Conn *best = NULL;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = s->conns[i];
        if (!c || c->state != C_ESTABLISHED || !c->release_verified) continue;
        if (!c->admitted && c->purpose != PURPOSE_UPDATE) continue;
        if (!c->contribution.peer_updates && c->purpose != PURPOSE_UPDATE) continue;
        bool tried = false;
        for (unsigned j = 0; j < r->tried_count; j++)
            if (r->tried[j] == c->local_id) tried = true;
        if (tried) continue;
        if (!best || c->srtt < best->srtt) best = c;
    }
    return best;
}

void updates_poll(OgSession *s) {
    OgSessionUpdates *u = s->updates;
    if (!u) return;
    double now = og_time();
    og_mutex_lock(u->mutex);
    for (int i = 0; i < UPDATE_REQUESTS; i++) {
        UpdateRequest *r = &u->requests[i];
        if (r->state != U_QUEUED && r->state != U_SENT) continue;
        if (!s->contribution.peer_updates || now >= r->deadline) {
            r->state = U_FAILED;
            continue;
        }
        if (r->state == U_SENT) {
            Conn *c = conn_by_id(s, r->peer);
            if (c && c->state == C_ESTABLISHED) continue;
            r->state = U_QUEUED;
        }
        Conn *c = next_peer(s, r);
        if (!c) {
            r->state = U_FAILED;
            continue;
        }
        OgWriter w;
        msg_init(&w, M_UPDATE_REQUEST);
        og_put_u64(&w, r->id);
        og_put(&w, r->hash, 32);
        og_put_u32(&w, (uint32_t)r->length);
        bool ok = net_send(s, c, &w, true);
        og_writer_free(&w);
        if (r->tried_count < MAX_CONNS) r->tried[r->tried_count++] = c->local_id;
        r->peer = c->local_id;
        r->state = ok ? U_SENT : U_QUEUED;
    }
    og_mutex_unlock(u->mutex);
}

void updates_receive(OgSession *s, Conn *c, uint8_t type, OgReader *reader) {
    OgSessionUpdates *u = s->updates;
    uint64_t id = og_get_u64(reader);
    uint8_t hash[32];
    og_get(reader, hash, 32);

    if (type == M_UPDATE_REQUEST) {
        uint32_t length = og_get_u32(reader);
        if (!og_reader_done(reader) || !length || length > OG_UPDATE_CHUNK) {
            s->stats.packets_rejected++;
            return;
        }
        OgSessionUpdateServe serve = NULL;
        void *user = NULL;
        if (u && s->contribution.peer_updates) {
            og_mutex_lock(u->mutex);
            serve = u->serve;
            user = u->user;
            og_mutex_unlock(u->mutex);
        }
        uint8_t *data = NULL;
        size_t len = 0;
        bool ok = false;
        if (serve) {
            data = (uint8_t *)og_alloc(OG_UPDATE_CHUNK);
            if (data) {
                ok = serve(user, hash, data, OG_UPDATE_CHUNK, &len);
                if (ok && len == length) {
                    uint8_t actual[32];
                    og_hash(actual, data, len);
                    ok = og_equal(actual, hash, 32);
                } else ok = false;
            }
        }
        OgWriter w;
        msg_init(&w, M_UPDATE_RESPONSE);
        og_put_u64(&w, id);
        og_put(&w, hash, 32);
        og_put_u8(&w, ok ? 1 : 0);
        og_put_u32(&w, ok ? (uint32_t)len : 0);
        if (ok) og_put(&w, data, len);
        net_send(s, c, &w, true);
        og_writer_free(&w);
        og_free(data);
        return;
    }

    bool ok = og_get_bool(reader);
    uint32_t length = og_get_u32(reader);
    if (!reader->ok || length > OG_UPDATE_CHUNK || reader->len - reader->pos != length) {
        s->stats.packets_rejected++;
        return;
    }
    if (!u) return;

    og_mutex_lock(u->mutex);
    for (int i = 0; i < UPDATE_REQUESTS; i++) {
        UpdateRequest *r = &u->requests[i];
        if (r->state != U_SENT || r->id != id || r->peer != c->local_id) continue;
        bool valid = ok && length == r->length && !memcmp(hash, r->hash, 32);
        if (valid) {
            uint8_t actual[32];
            og_hash(actual, reader->data + reader->pos, length);
            valid = og_equal(actual, hash, 32);
        }
        if (valid) {
            r->data = (uint8_t *)og_alloc(length);
            if (r->data) {
                memcpy(r->data, reader->data + reader->pos, length);
                r->state = U_DONE;
            } else r->state = U_FAILED;
        } else {
            if (ok) s->stats.packets_rejected++;
            r->state = U_QUEUED;
        }
        break;
    }
    og_mutex_unlock(u->mutex);
}

void updates_detach_session(OgSession *s) {
    OgSessionUpdates *u = s->updates;
    if (!u) return;
    og_mutex_lock(u->mutex);
    u->session = NULL;
    u->serve = NULL;
    u->user = NULL;
    for (int i = 0; i < UPDATE_REQUESTS; i++) {
        UpdateRequest *r = &u->requests[i];
        if (r->state == U_QUEUED || r->state == U_SENT) r->state = U_FAILED;
    }
    og_mutex_unlock(u->mutex);
    s->updates = NULL;
}

void og_session_updates_release(OgSessionUpdates *u) {
    if (!u) return;
    if (u->session) updates_detach_session(u->session);
    for (int i = 0; i < UPDATE_REQUESTS; i++) og_free(u->requests[i].data);
    og_mutex_destroy(u->mutex);
    og_free(u);
}
