#include "discovery.h"

UpHttpGet up_test_http = NULL;

static bool http_get(const char *url, uint64_t offset, OgHttpCallback cb, void *user) {
    return up_test_http ? up_test_http(url, offset, cb, user) : og_http_get(url, offset, cb, user);
}

#define CACHE_MAX (OG_UPDATE_MANIFEST_MAX + 8192)
#define GITHUB_MAX (1024 * 1024)
#define OFFICIAL_DIRECT "https://github.com/jonnybuildss/opengame/releases/latest/download"

typedef enum { JOB_CHECK, JOB_DOWNLOAD } Job;

struct OgUpdater {
    OgMutex *lock;
    OgMutex *disk;
    OgMutex *peer_lock;
    OgThread *thread;
    bool busy;
    bool stopping;
    OgAtomic cancel;

    OgUpdateConfig config;
    uint8_t key[32];
    bool pinned;
    bool enabled;
    OgUpdateStatus status;
    OgUpdatePeers peers;

    UpRelease candidate;
    char candidate_base[UP_URL];
    bool staged;

    Job job;
    bool force;
    bool manual;
    bool started;
    double next_check;
    unsigned failures;
    uint64_t retry_after;

    char used[64][UP_ID];
    size_t used_count;
    bool used_overflow;

    double download_deadline;
    double upload_tokens;
    double upload_time;
};

static void lock(OgUpdater *u) { og_mutex_lock(u->lock); }
static void unlock(OgUpdater *u) { og_mutex_unlock(u->lock); }

static bool cancelled(OgUpdater *u) {
    return og_atomic_load(&u->cancel) != 0;
}

static void set_status(OgUpdater *u, OgUpdateState state, const char *message) {
    lock(u);
    u->status.state = state;
    og_copy(u->status.message, sizeof(u->status.message), message);
    unlock(u);
}

static OgUpdateConfig config_copy(OgUpdater *u) {
    OgUpdateConfig c;
    lock(u);
    c = u->config;
    unlock(u);
    return c;
}

static bool config_strings(const OgUpdateConfig *c) {
    return c && og_text_valid(c->install_dir, sizeof(c->install_dir), false) &&
           og_text_valid(c->source_url, sizeof(c->source_url), true) &&
           og_text_valid(c->mirror_url, sizeof(c->mirror_url), true);
}

static bool config_valid(const OgUpdateConfig *c) {
    return config_strings(c) &&
           (!c->source_url[0] || up_url_valid(c->source_url)) &&
           (!c->mirror_url[0] || up_url_valid(c->mirror_url));
}

const char *og_update_default_source(void) {
    const char *custom = OG_UPDATE_URL;
    if (custom[0]) return custom;
    /* Independent forks never fall back to the official update channel. */
    return strcmp(OG_NETWORK_NAME, "opengame") ? "" : OG_UPDATE_OFFICIAL_URL;
}

static const char *source_of(const OgUpdateConfig *c) {
    return c->source_url[0] ? c->source_url : og_update_default_source();
}

static unsigned poll_interval(const OgUpdateConfig *c) {
    return c->poll_seconds ? c->poll_seconds : 3600;
}

static double jitter(double seconds) {
    uint32_t r = 0;
    if (!og_random(&r, sizeof(r))) {
        r = (uint32_t)og_mix64(og_unix_time() ^ (uint64_t)(og_time() * 1000000.0));
    }
    return seconds * (0.9 + 0.2 * ((double)r / (double)UINT32_MAX));
}

void og_update_config_defaults(OgUpdateConfig *c, const char *install_dir) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    if (install_dir) og_copy(c->install_dir, sizeof(c->install_dir), install_dir);
    og_copy(c->source_url, sizeof(c->source_url), og_update_default_source());
    c->has_key = og_update_trusted_key(c->public_key);
    c->automatic = true;
    c->auto_download = true;
    c->peer_sharing = false;
    c->poll_seconds = 3600;
    c->download_kbps = 2048;
    c->upload_kbps = 128;
}

static bool suffix(const char *s, const char *end) {
    size_t a = strlen(s), b = strlen(end);
    return a >= b && !strcmp(s + a - b, end);
}

static bool is_api(const char *url) {
    return (strstr(url, "/releases/latest") != NULL && !suffix(url, ".manifest") &&
               !strstr(url, "/releases/latest/download")) ||
           strstr(url, "/releases/tags/") != NULL ||
           !strncmp(url, "https://api.github.com/", 23);
}

static bool url_join(char *out, size_t cap, const char *base, const char *name) {
    char tmp[UP_URL];
    if (!og_copy(tmp, sizeof(tmp), base)) return false;
    size_t n = strlen(tmp);
    while (n && tmp[n - 1] == '/') tmp[--n] = 0;
    return up_fmt(out, cap, "%s/%s", tmp, name) && up_url_valid(out);
}

static bool url_parent(char *out, size_t cap, const char *url) {
    char tmp[UP_URL];
    if (!og_copy(tmp, sizeof(tmp), url)) return false;
    char *q = strchr(tmp, '?');
    if (q) *q = 0;
    char *slash = strrchr(tmp, '/');
    const char *scheme = strstr(tmp, "://");
    if (!slash || !scheme || slash <= scheme + 2) return false;
    *slash = 0;
    return og_copy(out, cap, tmp) && up_url_valid(out);
}

static bool throttle_download(OgUpdater *u, size_t bytes) {
    if (cancelled(u)) return false;
    OgUpdateConfig c = config_copy(u);
    if (!c.download_kbps) return true;
    double rate = (double)c.download_kbps * 1024.0;
    double now = og_time();
    if (u->download_deadline < now) u->download_deadline = now;
    u->download_deadline += (double)bytes / rate;
    for (;;) {
        if (cancelled(u)) return false;
        now = og_time();
        if (now >= u->download_deadline) return true;
        OgUpdateConfig current = config_copy(u);
        if (current.download_kbps != c.download_kbps) {
            double remaining = u->download_deadline - now;
            if (!current.download_kbps) {
                u->download_deadline = now;
                return true;
            }
            u->download_deadline = now + remaining * (double)c.download_kbps /
                                         (double)current.download_kbps;
            c.download_kbps = current.download_kbps;
        }
        double ms = (u->download_deadline - now) * 1000.0;
        unsigned sleep = ms >= 20.0 ? 20u : (unsigned)ms + 1u;
        og_sleep_ms(sleep);
    }
}

typedef struct {
    OgUpdater *u;
    OgWriter data;
    bool failed;
} MemoryFetch;

static bool memory_cb(void *user, int status, const uint8_t *data, size_t len) {
    MemoryFetch *m = user;
    if (cancelled(m->u) || status != 200 || (len && !data)) {
        m->failed = true;
        return false;
    }
    og_put(&m->data, data, len);
    if (!m->data.ok) {
        m->failed = true;
        return false;
    }
    return true;
}

static bool fetch_memory(OgUpdater *u, const char *url, size_t max, OgWriter *out) {
    MemoryFetch m;
    m.u = u;
    m.failed = false;
    og_writer_init(&m.data, max);
    bool ok = up_url_valid(url) && !cancelled(u) && http_get(url, 0, memory_cb, &m);
    if (!ok || m.failed || !m.data.ok || !m.data.len) {
        og_writer_free(&m.data);
        og_writer_init(out, max);
        return false;
    }
    *out = m.data;
    return true;
}

typedef struct {
    UpState state;
    UpRelease current;
    UpRelease previous;
    OgReleaseManifest baseline;
    bool installed;
} Context;

static void context_free(Context *c) {
    if (!c) return;
    up_release_free(&c->current);
    up_release_free(&c->previous);
    og_free(c);
}

static Context *context_load(OgUpdater *u, bool previous) {
    Context *c = og_calloc(1, sizeof(*c));
    if (!c) return NULL;
    const char *root = u->config.install_dir; /* immutable after creation */
    int state = up_state_read(root, &c->state);
    if (state < 0) {
        context_free(c);
        return NULL;
    }
    if (state == 0 ||
        !up_load_installed(root, c->state.current, c->state.current_hash, u->key, &c->current) ||
        !up_program_present(root, &c->current)) {
        /* Without a version that can run, go on as if this program had never been
         * updated. The next update then repairs the installation. */
        up_release_free(&c->current);
        memset(&c->state, 0, sizeof(c->state));
        up_baseline(&c->baseline);
        return c;
    }
    c->installed = true;
    if (previous && c->state.previous[0]) {
        /* A damaged previous release must not prevent downloading a new update. */
        (void)up_load_installed(root, c->state.previous, c->state.previous_hash, u->key, &c->previous);
    }
    return c;
}

static const OgReleaseManifest *base_manifest(const Context *c) {
    return c->installed ? &c->current.m : &c->baseline;
}

typedef enum { CANDIDATE_OK, CANDIDATE_CURRENT, CANDIDATE_REJECTED } Eligibility;

static Eligibility eligible(const Context *c, const UpRelease *r, const char **reason) {
    const OgReleaseManifest *base = base_manifest(c);
    *reason = "Update rejected";
    if (strcmp(r->m.platform, og_platform_name())) {
        *reason = "Release is for a different platform";
        return CANDIDATE_REJECTED;
    }
    int cmp = up_version_cmp(r->m.version, base->version);
    if (cmp == 0) {
        if (c->installed && !og_equal(r->hash, c->current.hash, 32)) {
            *reason = "Release conflicts with the installed version";
            return CANDIDATE_REJECTED;
        }
        *reason = "The installed version is current";
        return CANDIDATE_CURRENT;
    }
    if (cmp < 0) {
        *reason = "Rejected an older release";
        return CANDIDATE_REJECTED;
    }
    if (c->installed && up_version_cmp(r->m.version, c->state.highest) <= 0) {
        *reason = "This release was previously rolled back; waiting for a newer release";
        return CANDIDATE_CURRENT;
    }
    if (r->m.expires && og_unix_time() >= r->m.expires) {
        *reason = "Release manifest has expired";
        return CANDIDATE_REJECTED;
    }
    if (!up_compatible(base, &r->m, false)) {
        *reason = "Release has incompatible save or protocol metadata";
        return CANDIDATE_REJECTED;
    }
    *reason = "Update available";
    return CANDIDATE_OK;
}

static const OgReleaseFile *find_file(const OgReleaseManifest *m, const char *path) {
    for (uint32_t i = 0; i < m->file_count; i++)
        if (!strcmp(m->files[i].path, path)) return &m->files[i];
    return NULL;
}

static bool runtime_changed(const Context *c, const OgReleaseManifest *next) {
    if (!c->installed) return true;
    const OgReleaseManifest *a = &c->current.m;
    if (strcmp(a->executable, next->executable) ||
        a->protocol_min != next->protocol_min || a->protocol_max != next->protocol_max ||
        a->content_version != next->content_version ||
        a->save_read_min != next->save_read_min || a->save_read_max != next->save_read_max ||
        a->save_write != next->save_write || next->migration != OG_MIGRATION_NONE)
        return true;
    for (uint32_t i = 0; i < a->file_count; i++) {
        const OgReleaseFile *f = &a->files[i];
        const OgReleaseFile *g = find_file(next, f->path);
        if (!g) {
            if (f->kind == OG_RELEASE_RUNTIME) return true;
        } else if (f->kind != g->kind) return true;
        else if (f->kind == OG_RELEASE_RUNTIME &&
                 (f->size != g->size || !og_equal(f->hash, g->hash, 32))) return true;
    }
    for (uint32_t i = 0; i < next->file_count; i++)
        if (next->files[i].kind == OG_RELEASE_RUNTIME && !find_file(a, next->files[i].path))
            return true;
    return false;
}

/* Caller holds u->lock. */
static void clear_candidate(OgUpdater *u) {
    up_release_free(&u->candidate);
    u->candidate_base[0] = 0;
    u->staged = false;
}

/* Move ownership of r into the updater. */
static void publish_candidate(OgUpdater *u, UpRelease *r, const char *base) {
    lock(u);
    bool same = u->candidate.raw && og_equal(u->candidate.hash, r->hash, 32);
    bool staged = same && u->staged;
    clear_candidate(u);
    u->candidate = *r;
    memset(r, 0, sizeof(*r));
    og_copy(u->candidate_base, sizeof(u->candidate_base), base);
    u->staged = staged;
    u->status.state = staged ? OG_UPDATE_STAGED : OG_UPDATE_AVAILABLE;
    og_copy(u->status.version, sizeof(u->status.version), u->candidate.m.version);
    og_copy(u->status.message, sizeof(u->status.message),
            staged ? "Update staged and verified" : "Update available");
    u->status.security_update = u->candidate.m.security_update;
    u->status.protocol_min = u->candidate.m.protocol_min;
    u->status.protocol_max = u->candidate.m.protocol_max;
    u->status.total = u->candidate.m.total_size;
    if (!same) u->status.downloaded = 0;
    unlock(u);
}

static bool clone_candidate(OgUpdater *u, UpRelease *out, char *base) {
    bool ok = false;
    lock(u);
    if (u->candidate.raw) {
        ok = up_release_decode(out, u->candidate.raw, u->candidate.len, u->key);
        if (ok) out->bundle = u->candidate.bundle;
        if (base) og_copy(base, UP_URL, u->candidate_base);
    } else memset(out, 0, sizeof(*out));
    unlock(u);
    return ok;
}

typedef struct {
    uint64_t time;
    uint64_t retry_after;
    unsigned failures;
    char base[UP_URL];
    UpRelease release;
} Cache;

static bool cache_path(OgUpdater *u, char *path) {
    return up_safe_tree(u->config.install_dir, "cache/check") &&
           up_join(path, UP_PATH, u->config.install_dir, "cache/check");
}

static bool cache_read(OgUpdater *u, const OgUpdateConfig *cfg, Cache *cache) {
    memset(cache, 0, sizeof(*cache));
    char path[UP_PATH];
    uint8_t *data = NULL;
    size_t len = 0;
    if (!cache_path(u, path) || !up_read(path, &data, &len, CACHE_MAX)) return false;
    bool ok = false;
    if (len < 40) goto done;
    uint8_t hash[32];
    og_hash(hash, data, len - 32);
    if (!og_equal(hash, data + len - 32, 32)) goto done;
    OgReader r = og_reader(data, len - 32);
    char magic[8], source[512], mirror[512];
    og_get(&r, magic, 8);
    og_get_str(&r, source, sizeof(source));
    og_get_str(&r, mirror, sizeof(mirror));
    cache->time = og_get_u64(&r);
    cache->retry_after = og_get_u64(&r);
    cache->failures = og_get_u32(&r);
    og_get_str(&r, cache->base, sizeof(cache->base));
    bool packed = !memcmp(magic, "OGCACH02", 8);
    UpBundle bundle = {0};
    if (packed) {
        bundle.size = og_get_u32(&r);
        for (size_t i = 0; i < OG_UPDATE_MAX_FILES; i++) bundle.offset[i] = og_get_u32(&r);
    }
    uint32_t n = og_get_u32(&r);
    if (!r.ok || (!packed && memcmp(magic, "OGCACH01", 8)) ||
        strcmp(source, source_of(cfg)) || strcmp(mirror, cfg->mirror_url) ||
        n != r.len - r.pos || cache->failures > 32) goto done;
    if (n) {
        if (!up_url_valid(cache->base) ||
            !up_release_decode(&cache->release, r.data + r.pos, n, u->key)) goto done;
        cache->release.bundle = bundle;
        if (packed && !up_bundle_valid(&cache->release)) goto done;
    }
    ok = true;
done:
    up_free(data);
    if (!ok) {
        up_release_free(&cache->release);
        memset(cache, 0, sizeof(*cache));
    }
    return ok;
}

static void cache_write(OgUpdater *u, const OgUpdateConfig *cfg, const Cache *cache) {
    char path[UP_PATH];
    if (!cache_path(u, path)) return;
    OgWriter w;
    og_writer_init(&w, CACHE_MAX);
    const UpBundle *bundle = &cache->release.bundle;
    og_put(&w, bundle->size ? "OGCACH02" : "OGCACH01", 8);
    og_put_str(&w, source_of(cfg));
    og_put_str(&w, cfg->mirror_url);
    og_put_u64(&w, cache->time);
    og_put_u64(&w, cache->retry_after);
    og_put_u32(&w, cache->failures);
    og_put_str(&w, cache->base);
    if (bundle->size) {
        og_put_u32(&w, bundle->size);
        for (size_t i = 0; i < OG_UPDATE_MAX_FILES; i++) og_put_u32(&w, bundle->offset[i]);
    }
    og_put_u32(&w, (uint32_t)cache->release.len);
    og_put(&w, cache->release.raw, cache->release.len);
    uint8_t hash[32];
    if (w.ok) {
        og_hash(hash, w.data, w.len);
        og_put(&w, hash, 32);
    }
    if (w.ok) (void)og_file_write_atomic(path, w.data, w.len, false);
    og_writer_free(&w);
}

/* Keep only the last 64 KiB even when a proxy ignores Range or the API
 * is unavailable and the size is unknown. */
typedef struct {
    OgUpdater *u;
    int status;
    uint32_t start, received;
    uint8_t bytes[UP_TAIL_MAX];
} Tail;

static bool tail_cb(void *user, int status, const uint8_t *data, size_t len) {
    Tail *t = user;
    if (cancelled(t->u) || (len && !data) || (status != 200 && status != 206) ||
        (t->status && t->status != status)) return false;
    if (!t->status) {
        t->status = status;
        if (status == 206) t->received = t->start;
    }
    if (len > UP_BUNDLE_MAX - t->received) return false;
    while (len) {
        size_t pos = t->received % UP_TAIL_MAX;
        size_t take = OG_MIN(len, UP_TAIL_MAX - pos);
        if (!throttle_download(t->u, take)) return false;
        memcpy(t->bytes + pos, data, take);
        data += take;
        len -= take;
        t->received += (uint32_t)take;
    }
    return true;
}

static bool fetch_bundle(OgUpdater *u, const char *url, uint32_t size, UpRelease *out) {
    Tail *t = og_calloc(1, sizeof(*t));
    if (!t) return false;
    t->u = u;
    t->start = size > UP_TAIL_MAX ? size - UP_TAIL_MAX : 0;
    bool ok = up_url_valid(url) && !cancelled(u) && http_get(url, t->start, tail_cb, t) &&
              t->received && (!size || t->received == size);
    if (ok) {
        size_t n = OG_MIN(t->received, UP_TAIL_MAX);
        size_t first = (t->received - n) % UP_TAIL_MAX;
        uint8_t *buf = og_alloc(n);
        if (buf) {
            memcpy(buf, t->bytes + first, n - first);
            if (first) memcpy(buf + n - first, t->bytes, first);
        }
        ok = buf && up_bundle_decode(out, buf, n, t->received, og_platform_name(), u->key);
        og_free(buf);
    }
    og_free(t);
    return ok;
}

static bool fetch_source(OgUpdater *u, const char *url, bool mirror, UpRelease *out,
                         char *base, const Context *ctx, Eligibility *eligibility,
                         const char **reason) {
    char manifest_url[UP_URL] = {0};
    bool packed = false;
    char expected_version[32] = {0};
    const char *platform = og_platform_name();
    OgWriter data;
    memset(&data, 0, sizeof(data));

    if (!mirror && is_api(url)) {
        if (!fetch_memory(u, url, GITHUB_MAX, &data)) {
            og_writer_free(&data);
            *reason = "Unable to query GitHub Releases";
            return false;
        }
        UpGithub *gh = og_alloc(sizeof(*gh));
        bool ok = gh && up_github_parse(data.data, data.len, platform, gh);
        og_writer_free(&data);
        if (ok) {
            const char *tag = gh->tag;
            if (*tag == 'v') tag++;
            ok = up_version_valid(tag) && og_copy(expected_version, sizeof(expected_version), tag);
            if (ok && gh->download[0] && og_copy(base, UP_URL, gh->download))
                packed = fetch_bundle(u, base, gh->size, out);
            if (ok && !packed)
                ok = gh->manifest[0] && og_copy(manifest_url, sizeof(manifest_url), gh->manifest);
        }
        up_free(gh);
        if (!ok) {
            *reason = "GitHub release does not contain a valid platform manifest";
            return false;
        }
    } else if (!strcmp(url, OFFICIAL_DIRECT) && up_download_name(platform) &&
               url_join(base, UP_URL, url, up_download_name(platform)) &&
               fetch_bundle(u, base, 0, out)) {
        packed = true;
    } else if (suffix(url, ".manifest")) {
        if (!og_copy(manifest_url, sizeof(manifest_url), url)) return false;
    } else {
        char name[80];
        if (!up_fmt(name, sizeof(name), "opengame-%s.manifest", platform) ||
            !url_join(manifest_url, sizeof(manifest_url), url, name)) return false;
    }

    if (!packed) {
        if (!url_parent(base, UP_URL, manifest_url)) return false;
        if (!fetch_memory(u, manifest_url, OG_UPDATE_MANIFEST_MAX, &data)) {
            og_writer_free(&data);
            *reason = "Unable to download release manifest";
            return false;
        }
        bool ok = up_release_decode(out, data.data, data.len, u->key);
        og_writer_free(&data);
        if (!ok) {
            *reason = "Release manifest signature or contents are invalid";
            return false;
        }
    }
    if (expected_version[0] && strcmp(expected_version, out->m.version)) {
        up_release_free(out);
        *reason = "Release tag does not match signed version";
        return false;
    }
    *eligibility = eligible(ctx, out, reason);
    if (*eligibility == CANDIDATE_REJECTED) {
        up_release_free(out);
        return false;
    }
    return true;
}

static void schedule(OgUpdater *u, bool failed) {
    lock(u);
    double delay;
    if (failed) {
        if (u->failures < 32) u->failures++;
        unsigned shift = OG_MIN(u->failures - 1, 10u);
        delay = 60.0 * (double)(1u << shift);
        double cap = (double)OG_MAX(poll_interval(&u->config), 60u);
        if (delay > cap) delay = cap;
        delay = jitter(delay);
        u->retry_after = og_unix_time() + (uint64_t)delay + 1;
    } else {
        u->failures = 0;
        u->retry_after = 0;
        delay = jitter((double)poll_interval(&u->config));
    }
    u->next_check = og_time() + delay;
    unlock(u);
}

static void remember_used(OgUpdater *u, const char *id) {
    if (!id || !id[0]) return;
    for (size_t i = 0; i < u->used_count; i++)
        if (!strcmp(u->used[i], id)) return;
    if (u->used_count < OG_ARRAY_LEN(u->used))
        og_copy(u->used[u->used_count++], UP_ID, id);
    else u->used_overflow = true;
}

static void check_job(OgUpdater *u) {
    OgUpdateConfig cfg = config_copy(u);
    const char *root = cfg.install_dir;
    Context *ctx = NULL;
    Cache *cache = og_calloc(1, sizeof(*cache));
    UpRelease *r = og_calloc(1, sizeof(*r));
    UpLock *plock = NULL;
    bool success = false;
    const char *reason = "Unable to check for updates";
    char base[UP_URL] = {0};
    Eligibility e = CANDIDATE_REJECTED;

    set_status(u, OG_UPDATE_CHECKING, "Checking for updates");
    if (!cache || !r) goto done;
    plock = up_lock(root);
    if (!plock) {
        reason = "Another update operation is using the installation";
        goto done;
    }
    ctx = context_load(u, false);
    if (!ctx) {
        reason = "Managed installation state is invalid";
        goto done;
    }
    (void)cache_read(u, &cfg, cache);
    uint64_t now = og_unix_time();

    bool use_cache = u->manual && !u->force && cache->release.raw &&
                     cache->time <= now && now - cache->time < poll_interval(&cfg);
    if (use_cache) {
        e = eligible(ctx, &cache->release, &reason);
        if (e != CANDIDATE_REJECTED &&
            up_release_decode(r, cache->release.raw, cache->release.len, u->key)) {
            r->bundle = cache->release.bundle;
            og_copy(base, sizeof(base), cache->base);
            success = true;
        }
    }

    if (!success && !u->force && cache->retry_after > now &&
        cache->retry_after - now <= (uint64_t)OG_MAX(poll_interval(&cfg), 60u) * 2) {
        reason = "Update checks are waiting for retry backoff";
        lock(u);
        u->failures = cache->failures;
        u->retry_after = cache->retry_after;
        u->next_check = og_time() + (double)(cache->retry_after - now);
        unlock(u);
        goto report_failure;
    }

    if (!success) {
        const char *source = source_of(&cfg);
        if (source[0]) success = fetch_source(u, source, false, r, base, ctx, &e, &reason);
        else reason = "No update source is configured for this network";
        if (!success && !cancelled(u) && cfg.mirror_url[0])
            success = fetch_source(u, cfg.mirror_url, true, r, base, ctx, &e, &reason);
        if (!success && !cancelled(u) && !strcmp(source, OG_UPDATE_OFFICIAL_URL))
            success = fetch_source(u, OFFICIAL_DIRECT, true, r, base, ctx, &e, &reason);
    }

    if (cancelled(u)) {
        reason = "Update check cancelled";
        success = false;
        lock(u);
        u->next_check = og_time() + jitter((double)poll_interval(&u->config));
        unlock(u);
        goto report_failure;
    }
    if (!success) {
        schedule(u, true);
        lock(u);
        cache->failures = u->failures;
        cache->retry_after = u->retry_after;
        unlock(u);
        cache_write(u, &cfg, cache);
        goto report_failure;
    }

    if (!use_cache) {
        up_release_free(&cache->release);
        if (up_release_decode(&cache->release, r->raw, r->len, u->key)) {
            cache->release.bundle = r->bundle;
            cache->time = og_unix_time();
            cache->failures = 0;
            cache->retry_after = 0;
            og_copy(cache->base, sizeof(cache->base), base);
            cache_write(u, &cfg, cache);
        }
    }
    schedule(u, false);

    if (e == CANDIDATE_CURRENT) {
        lock(u);
        clear_candidate(u);
        u->status.state = OG_UPDATE_CURRENT;
        og_copy(u->status.version, sizeof(u->status.version), base_manifest(ctx)->version);
        og_copy(u->status.message, sizeof(u->status.message), reason);
        u->status.downloaded = u->status.total = 0;
        u->status.security_update = false;
        u->status.protocol_min = base_manifest(ctx)->protocol_min;
        u->status.protocol_max = base_manifest(ctx)->protocol_max;
        unlock(u);
    } else {
        publish_candidate(u, r, base);
    }
    goto done;

report_failure:
    lock(u);
    if (u->staged) {
        u->status.state = OG_UPDATE_STAGED;
        og_copy(u->status.message, sizeof(u->status.message), reason);
    } else {
        u->status.state = OG_UPDATE_ERROR;
        og_copy(u->status.message, sizeof(u->status.message), reason);
    }
    unlock(u);
done:
    if (!success && !plock) {
        schedule(u, true);
        set_status(u, OG_UPDATE_ERROR, reason);
    } else if (!success && plock && !ctx) {
        schedule(u, true);
        set_status(u, OG_UPDATE_ERROR, reason);
    } else if (!success && (!cache || !r)) {
        set_status(u, OG_UPDATE_ERROR, "Out of memory");
    }
    context_free(ctx);
    if (cache) {
        up_release_free(&cache->release);
        og_free(cache);
    }
    if (r) {
        up_release_free(r);
        og_free(r);
    }
    up_unlock(plock);
}
/* ---------- Download and staging ---------- */

typedef struct {
    bool used;
    uint8_t hash[32];
    uint32_t release, file, chunk;
    uint32_t length;
} LocalEntry;

typedef struct {
    LocalEntry *entries;
    size_t cap;
} LocalIndex;

static size_t index_hash(const uint8_t h[32]) {
    uint32_t v;
    memcpy(&v, h, sizeof(v));
    return (size_t)v;
}

static bool index_add(LocalIndex *idx, const OgReleaseFile *f, uint32_t release,
                      uint32_t file, uint32_t chunk) {
    size_t p = index_hash(f->chunks[chunk]) & (idx->cap - 1);
    for (size_t n = 0; n < idx->cap; n++, p = (p + 1) & (idx->cap - 1)) {
        LocalEntry *e = &idx->entries[p];
        if (!e->used) {
            e->used = true;
            memcpy(e->hash, f->chunks[chunk], 32);
            e->release = release;
            e->file = file;
            e->chunk = chunk;
            e->length = (uint32_t)up_chunk_len(f, chunk);
            return true;
        }
        if (e->length == up_chunk_len(f, chunk) && og_equal(e->hash, f->chunks[chunk], 32))
            return true;
    }
    return false;
}

static bool index_build(LocalIndex *idx, const Context *c) {
    idx->cap = 16384;
    idx->entries = og_calloc(idx->cap, sizeof(*idx->entries));
    if (!idx->entries) return false;
    const UpRelease *releases[2] = {&c->current, &c->previous};
    for (uint32_t r = 0; r < 2; r++) {
        if (!releases[r]->raw) continue;
        const OgReleaseManifest *m = &releases[r]->m;
        for (uint32_t f = 0; f < m->file_count; f++)
            for (uint32_t k = 0; k < m->files[f].chunk_count; k++)
                if (!index_add(idx, &m->files[f], r, f, k)) return false;
    }
    return true;
}

static const LocalEntry *index_find(const LocalIndex *idx, const uint8_t hash[32], size_t len) {
    size_t p = index_hash(hash) & (idx->cap - 1);
    for (size_t n = 0; n < idx->cap; n++, p = (p + 1) & (idx->cap - 1)) {
        const LocalEntry *e = &idx->entries[p];
        if (!e->used) return NULL;
        if (e->length == len && og_equal(e->hash, hash, 32)) return e;
    }
    return NULL;
}

static bool staged_path(char *out, const char *root, const char *file) {
    char rel[UP_PATH];
    return og_update_path_safe(file) &&
           up_fmt(rel, sizeof(rel), "staging/files/%s", file) &&
           up_safe_tree(root, rel) && up_join(out, UP_PATH, root, rel);
}

static void progress(OgUpdater *u, size_t bytes) {
    lock(u);
    u->status.downloaded += bytes;
    unlock(u);
}

typedef struct {
    OgUpdater *u;
    OgFile *file;
    const OgReleaseFile *f;
    uint8_t *have;
    uint32_t first, end, chunk;
    uint64_t skip;
    uint32_t file_offset;
    bool packed;
    int status;
    uint8_t *buf;
    size_t used;
    bool complete;
    bool failed;
    bool stopped;
} Transfer;

static bool transfer_cb(void *user, int status, const uint8_t *data, size_t len) {
    Transfer *t = user;
    if (cancelled(t->u) || (len && !data)) {
        t->failed = true;
        return false;
    }
    uint64_t start = t->file_offset + (uint64_t)t->first * OG_UPDATE_CHUNK;
    if (!t->status) {
        t->status = status;
        if (status == 206) t->skip = 0;
        else if (status == 200) t->skip = start;
        else {
            t->failed = true;
            return false;
        }
    } else if (status != t->status) {
        t->failed = true;
        return false;
    }

    while (len) {
        if (t->complete) {
            /* Extra bytes are invalid when the requested range reaches EOF. */
            t->failed = true;
            return false;
        }
        size_t n = OG_MIN(len, (size_t)16384);
        if (!throttle_download(t->u, n)) {
            t->failed = true;
            return false;
        }
        if (t->skip) {
            size_t s = (size_t)OG_MIN(t->skip, (uint64_t)n);
            t->skip -= s;
            data += s;
            len -= s;
            continue;
        }
        size_t need = up_chunk_len(t->f, t->chunk) - t->used;
        if (n > need) n = need;
        memcpy(t->buf + t->used, data, n);
        t->used += n;
        data += n;
        len -= n;

        if (t->used == up_chunk_len(t->f, t->chunk)) {
            uint8_t hash[32];
            og_hash(hash, t->buf, t->used);
            uint64_t offset = (uint64_t)t->chunk * OG_UPDATE_CHUNK;
            if (!og_equal(hash, t->f->chunks[t->chunk], 32) ||
                !og_file_seek(t->file, offset) ||
                !og_file_fwrite(t->file, t->buf, t->used)) {
                t->failed = true;
                return false;
            }
            t->have[t->chunk] = 1;
            progress(t->u, t->used);
            t->used = 0;
            t->chunk++;
            if (t->chunk == t->end) {
                t->complete = true;
                uint64_t end = (uint64_t)t->end * OG_UPDATE_CHUNK;
                if (t->packed || end < t->f->size) {
                    /* The platform requests open-ended ranges. Stop before
                     * downloading chunks that are already available locally. */
                    t->stopped = true;
                    return false;
                }
            }
        }
    }
    return true;
}

static bool write_staged_chunk(OgFile *file, const OgReleaseFile *f, uint32_t k,
                               const uint8_t *buf) {
    size_t len = up_chunk_len(f, k);
    return og_file_seek(file, (uint64_t)k * OG_UPDATE_CHUNK) &&
           og_file_fwrite(file, buf, len);
}

typedef struct {
    OgUpdater *u;
    Context *ctx;
    UpRelease *release;
    LocalIndex index;
    char bases[3][UP_URL];
    size_t base_count;
    uint8_t *buf;
    unsigned peer_failures;
} Download;

static bool local_chunk(Download *d, const OgReleaseFile *f, uint32_t k) {
    size_t len = up_chunk_len(f, k);
    const LocalEntry *e = index_find(&d->index, f->chunks[k], len);
    if (!e) return false;
    const UpRelease *r = e->release == 0 ? &d->ctx->current : &d->ctx->previous;
    char path[UP_PATH];
    if (!up_release_path(path, d->u->config.install_dir, r->id, r->m.files[e->file].path))
        return false;
    if (!up_read_chunk(path, (uint64_t)e->chunk * OG_UPDATE_CHUNK, d->buf, len)) return false;
    uint8_t hash[32];
    og_hash(hash, d->buf, len);
    return og_equal(hash, f->chunks[k], 32);
}

static bool peer_chunk(Download *d, const OgReleaseFile *f, uint32_t k) {
    OgUpdater *u = d->u;
    if (d->peer_failures >= 3 || cancelled(u)) return false;
    size_t len = up_chunk_len(f, k);
    og_mutex_lock(u->peer_lock);
    OgUpdatePeers peers = u->peers;
    bool ok = peers.fetch && peers.fetch(u->peers.user, f->chunks[k], d->buf, len);
    og_mutex_unlock(u->peer_lock);
    if (!peers.fetch) return false;
    if (ok) {
        uint8_t hash[32];
        og_hash(hash, d->buf, len);
        ok = og_equal(hash, f->chunks[k], 32);
    }
    if (!ok) {
        d->peer_failures++;
        return false;
    }
    d->peer_failures = 0;
    return throttle_download(u, len);
}

static bool prepare_staging(OgUpdater *u, const UpRelease *r) {
    const char *root = u->config.install_dir;
    char dir[UP_PATH], manifest[UP_PATH], files[UP_PATH];
    if (!up_safe_tree(root, "staging/manifest.ogm") ||
        !up_safe_tree(root, "staging/files") ||
        !up_join(dir, sizeof(dir), root, "staging") ||
        !up_join(manifest, sizeof(manifest), dir, "manifest.ogm") ||
        !up_join(files, sizeof(files), dir, "files")) return false;

    bool same = false;
    uint8_t *data = NULL;
    size_t len = 0;
    if (up_read(manifest, &data, &len, OG_UPDATE_MANIFEST_MAX)) {
        same = len == r->len && !memcmp(data, r->raw, len);
        up_free(data);
    }
    if (!same) {
        if (up_exists(dir) && !up_remove_tree(dir)) return false;
        if (!og_mkdirs(files)) return false;
        if (!og_file_write_atomic(manifest, r->raw, r->len, false)) return false;
    }
    return og_mkdirs(files);
}

static bool download_file(Download *d, uint32_t fi) {
    OgUpdater *u = d->u;
    const char *root = u->config.install_dir;
    const OgReleaseFile *f = &d->release->m.files[fi];
    char path[UP_PATH];
    if (!staged_path(path, root, f->path) || !up_parent_mkdir(path)) return false;

    if (up_file_matches(path, f)) {
        progress(u, (size_t)f->size);
        return up_set_mode(path, f->kind == OG_RELEASE_RUNTIME);
    }

    /* Reuse an unchanged complete file from either retained release. */
    const UpRelease *retained[2] = {&d->ctx->current, &d->ctx->previous};
    for (size_t i = 0; i < 2; i++) {
        if (!retained[i]->raw) continue;
        for (uint32_t j = 0; j < retained[i]->m.file_count; j++) {
            const OgReleaseFile *old = &retained[i]->m.files[j];
            if (old->size == f->size && og_equal(old->hash, f->hash, 32)) {
                char from[UP_PATH];
                if (up_release_path(from, root, retained[i]->id, old->path) &&
                    up_file_matches(from, old) && up_copy_file(from, path, f)) {
                    progress(u, (size_t)f->size);
                    return true;
                }
            }
        }
    }
    if (cancelled(u)) return false;

    uint8_t *have = og_calloc(f->chunk_count ? f->chunk_count : 1, 1);
    if (!have) return false;
    OgFile *file = NULL;
    bool ok = false;

    uint64_t size = 0;
    if (up_exists(path)) {
        if (!og_file_size(path, &size)) goto done;
        if (size > f->size && !og_file_truncate(path, f->size)) goto done;
        file = og_file_open(path, "r+b");
    } else {
        file = og_file_open(path, "wb");
    }
    if (!file) goto done;

    for (uint32_t k = 0; k < f->chunk_count; k++) {
        if (cancelled(u)) goto done;
        size_t len = up_chunk_len(f, k);
        uint8_t hash[32];
        if (og_file_seek(file, (uint64_t)k * OG_UPDATE_CHUNK) &&
            og_file_fread(file, d->buf, len) == len) {
            og_hash(hash, d->buf, len);
            if (og_equal(hash, f->chunks[k], 32)) have[k] = 1;
        }
        if (!have[k] && local_chunk(d, f, k)) {
            if (!write_staged_chunk(file, f, k, d->buf)) goto done;
            have[k] = 1;
        }
        if (!have[k] && peer_chunk(d, f, k)) {
            if (!write_staged_chunk(file, f, k, d->buf)) goto done;
            have[k] = 1;
        }
        if (cancelled(u)) goto done;
        if (have[k]) progress(u, len);
    }

    for (size_t source = 0; source < d->base_count; source++) {
        uint32_t k = 0;
        bool source_ok = true;
        while (k < f->chunk_count && source_ok) {
            if (have[k]) {
                k++;
                continue;
            }
            uint32_t end = k + 1;
            while (end < f->chunk_count && !have[end]) end++;

            char name[80], url[UP_URL];
            bool packed = source == 0 && d->release->bundle.size;
            if (packed) {
                if (!og_copy(url, sizeof(url), d->bases[source])) goto done;
            } else if (!up_asset_name(name, sizeof(name), f->hash) ||
                       !url_join(url, sizeof(url), d->bases[source], name)) {
                source_ok = false;
                break;
            }
            Transfer t;
            memset(&t, 0, sizeof(t));
            t.u = u;
            t.file = file;
            t.f = f;
            t.have = have;
            t.first = t.chunk = k;
            t.end = end;
            t.buf = d->buf;
            t.packed = packed;
            t.file_offset = packed ? d->release->bundle.offset[fi] : 0;
            uint64_t offset = t.file_offset + (uint64_t)k * OG_UPDATE_CHUNK;
            bool fetched = http_get(url, offset, transfer_cb, &t);
            if (cancelled(u)) goto done;
            if (!t.complete || t.failed || (!fetched && !t.stopped)) source_ok = false;
            k = end;
        }
        bool all = true;
        for (uint32_t j = 0; j < f->chunk_count; j++)
            if (!have[j]) all = false;
        if (all) break;
    }

    for (uint32_t k = 0; k < f->chunk_count; k++)
        if (!have[k]) goto done;
    ok = og_file_sync(file);

done:
    if (file && !og_file_close(file)) ok = false;
    og_free(have);
    if (ok) ok = up_file_matches(path, f) && up_set_mode(path, f->kind == OG_RELEASE_RUNTIME);
    return ok;
}

static void add_base(Download *d, const char *base) {
    if (!base || !base[0] || d->base_count >= 3 || !up_url_valid(base)) return;
    for (size_t i = 0; i < d->base_count; i++)
        if (!strcmp(d->bases[i], base)) return;
    og_copy(d->bases[d->base_count++], UP_URL, base);
}

static void mirror_base(char *out, const char *mirror) {
    out[0] = 0;
    if (!mirror[0]) return;
    if (suffix(mirror, ".manifest")) (void)url_parent(out, UP_URL, mirror);
    else og_copy(out, UP_URL, mirror);
}

static void download_job(OgUpdater *u) {
    OgUpdateConfig cfg = config_copy(u);
    Download *d = og_calloc(1, sizeof(*d));
    UpLock *plock = NULL;
    bool ok = false;
    const char *reason = "Unable to download update";

    if (!d) {
        set_status(u, OG_UPDATE_ERROR, "Out of memory");
        return;
    }
    d->u = u;
    d->release = og_calloc(1, sizeof(*d->release));
    d->buf = og_alloc(OG_UPDATE_CHUNK);
    if (!d->release || !d->buf) goto done;

    plock = up_lock(cfg.install_dir);
    if (!plock) {
        reason = "Another update operation is using the installation";
        goto done;
    }
    char base[UP_URL];
    if (!clone_candidate(u, d->release, base)) goto done;
    d->ctx = context_load(u, true);
    if (!d->ctx) {
        reason = "Managed installation state is invalid";
        goto done;
    }
    if (eligible(d->ctx, d->release, &reason) != CANDIDATE_OK) goto done;
    reason = "Unable to download update";

    lock(u);
    u->status.state = OG_UPDATE_DOWNLOADING;
    u->status.downloaded = 0;
    u->status.total = d->release->m.total_size;
    u->staged = false;
    og_copy(u->status.message, sizeof(u->status.message), "Downloading update");
    unlock(u);
    u->download_deadline = og_time();

    char mirror[UP_URL];
    mirror_base(mirror, cfg.mirror_url);
    add_base(d, base);
    add_base(d, mirror);
    if (!strcmp(source_of(&cfg), OG_UPDATE_OFFICIAL_URL)) add_base(d, OFFICIAL_DIRECT);

    if (!prepare_staging(u, d->release) || !index_build(&d->index, d->ctx)) goto done;
    for (uint32_t i = 0; i < d->release->m.file_count; i++) {
        if (cancelled(u) || !download_file(d, i)) goto done;
    }
    char files[UP_PATH];
    if (!up_join(files, sizeof(files), cfg.install_dir, "staging/files") ||
        !up_verify_directory(files, &d->release->m)) goto done;
    ok = !cancelled(u);

done:
    if (cancelled(u)) ok = false;
    bool restart = ok && runtime_changed(d->ctx, &d->release->m);
    lock(u);
    if (ok) {
        u->staged = true;
        u->status.state = OG_UPDATE_STAGED;
        u->status.downloaded = u->status.total;
        og_copy(u->status.message, sizeof(u->status.message),
                restart ? "Update staged; installation requires a restart" :
                          "Update staged; compatible data can be reloaded");
    } else if (cancelled(u)) {
        u->status.state = u->candidate.raw ? OG_UPDATE_AVAILABLE : OG_UPDATE_IDLE;
        og_copy(u->status.message, sizeof(u->status.message), "Download cancelled; verified chunks retained");
    } else {
        u->status.state = OG_UPDATE_ERROR;
        og_copy(u->status.message, sizeof(u->status.message), reason);
    }
    unlock(u);

    if (!ok && !cancelled(u)) {
        /* Keep the candidate so the user can retry and resume. */
        schedule(u, true);
    }
    context_free(d->ctx);
    if (d->release) {
        up_release_free(d->release);
        og_free(d->release);
    }
    up_free(d->index.entries);
    up_free(d->buf);
    og_free(d);
    up_unlock(plock);
}

/* ---------- Installation and rollback ---------- */

typedef struct {
    char ids[128][UP_ID];
    size_t count;
} VersionList;

static bool list_versions(void *user, const char *name, bool is_dir) {
    VersionList *v = user;
    if (is_dir && v->count < OG_ARRAY_LEN(v->ids)) {
        if (og_copy(v->ids[v->count], UP_ID, name)) v->count++;
    }
    return true;
}

/* Whether this executable belongs to an installed version. Installation roots
 * may differ in spelling, so match the unique version directory instead. */
static bool runs_from(const char *id) {
    char running[UP_PATH], version[UP_PATH];
    if (!og_executable_path(running, sizeof(running)) ||
        !up_fmt(version, sizeof(version), "versions/%s/", id)) return false;
#ifdef _WIN32
    for (char *p = running; *p; p++) {
        if (*p == '\\') *p = '/';
        if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + ('a' - 'A'));
    }
    for (char *p = version; *p; p++)
        if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + ('a' - 'A'));
#endif
    return strstr(running, version) != NULL;
}

static bool keep_path(char *out, const char *root, const char *id) {
    char version[UP_PATH];
    return up_release_path(version, root, id, NULL) && up_join(out, UP_PATH, version, "keep");
}

bool og_update_keep_running(const char *install_dir) {
    char path[UP_PATH];
    if (!install_dir || !up_join(path, sizeof(path), install_dir, "versions")) return false;
    VersionList *v = og_calloc(1, sizeof(*v));
    bool ok = false;
    if (v && og_list_dir(path, list_versions, v))
        for (size_t i = 0; !ok && i < v->count; i++)
            ok = runs_from(v->ids[i]) && keep_path(path, install_dir, v->ids[i]) &&
                 (up_exists(path) || og_file_write_atomic(path, "\n", 1, false));
    og_free(v);
    return ok;
}

static void cleanup_versions(OgUpdater *u, const UpState *s) {
    if (u->used_overflow) return;
    char dir[UP_PATH];
    if (!up_join(dir, sizeof(dir), u->config.install_dir, "versions")) return;
    VersionList *v = og_calloc(1, sizeof(*v));
    if (!v) return;
    if (og_list_dir(dir, list_versions, v)) {
        /* Keep two further recent releases for automatic version selection. */
        char retained[2][UP_ID] = {{0}};
        for (size_t k = 0; k < 2; k++) {
            char best[32] = {0};
            for (size_t i = 0; i < v->count; i++) {
                const char *id = v->ids[i];
                if (!strcmp(id, s->current) || !strcmp(id, s->previous) || !strcmp(id, retained[0])) continue;
                const char *dash = strchr(id, '-');
                if (!dash || (size_t)(dash - id) >= sizeof(best)) continue;
                char ver[32] = {0};
                memcpy(ver, id, (size_t)(dash - id));
                if (!up_version_valid(ver) || up_version_cmp(ver, s->highest) > 0) continue;
                if (!best[0] || up_version_cmp(ver, best) > 0) {
                    og_copy(best, sizeof(best), ver);
                    og_copy(retained[k], UP_ID, id);
                }
            }
        }
        for (size_t i = 0; i < v->count; i++) {
            const char *id = v->ids[i];
            bool keep = !strcmp(id, s->current) || !strcmp(id, s->previous) ||
                        (retained[0][0] && !strcmp(id, retained[0])) ||
                        (retained[1][0] && !strcmp(id, retained[1]));
            for (size_t j = 0; !keep && j < u->used_count; j++)
                if (!strcmp(id, u->used[j])) keep = true;
            char path[UP_PATH];
            if (!keep) keep = runs_from(id) || (keep_path(path, u->config.install_dir, id) && up_exists(path));
            if (!keep && up_release_path(path, u->config.install_dir, id, NULL))
                (void)up_remove_tree(path);
        }
    }
    og_free(v);
}

/* Acquire exclusive access for a synchronous installation operation. */
static bool begin_sync(OgUpdater *u) {
    if (!u) return false;
    lock(u);
    if (!u->enabled || u->busy || u->stopping) {
        unlock(u);
        return false;
    }
    u->busy = true;
    unlock(u);
    return true;
}

static void end_sync(OgUpdater *u) {
    lock(u);
    u->busy = false;
    unlock(u);
}

bool og_update_install(OgUpdater *u) {
    if (!begin_sync(u)) return false;
    const char *root = u->config.install_dir;
    UpLock *plock = NULL;
    Context *ctx = NULL;
    UpRelease *r = og_calloc(1, sizeof(*r));
    bool ok = false;
    const char *reason = "Unable to install staged update";

    og_mutex_lock(u->disk);
    plock = up_lock(root);
    if (!plock || !r) goto done;
    lock(u);
    bool staged = u->staged;
    unlock(u);
    if (!staged || !clone_candidate(u, r, NULL)) {
        reason = "No verified update is staged";
        goto done;
    }
    ctx = context_load(u, false);
    if (!ctx) {
        reason = "Managed installation state is invalid";
        goto done;
    }
    if (eligible(ctx, r, &reason) != CANDIDATE_OK) goto done;
    reason = "Staged update failed verification";

    char staging[UP_PATH], files[UP_PATH], manifest[UP_PATH], target[UP_PATH], target_files[UP_PATH];
    if (!up_join(staging, sizeof(staging), root, "staging") ||
        !up_join(files, sizeof(files), root, "staging/files") ||
        !up_join(manifest, sizeof(manifest), root, "staging/manifest.ogm") ||
        !up_safe_tree(root, "staging/manifest.ogm") ||
        !up_safe_tree(root, "staging/files") ||
        !up_release_path(target, root, r->id, NULL) ||
        !up_join(target_files, sizeof(target_files), target, "files")) goto done;

    uint8_t *data = NULL;
    size_t len = 0;
    bool manifest_ok = up_read(manifest, &data, &len, OG_UPDATE_MANIFEST_MAX) &&
                       len == r->len && !memcmp(data, r->raw, len);
    up_free(data);
    if (!manifest_ok || !up_verify_directory(files, &r->m)) {
        lock(u);
        u->staged = false;
        unlock(u);
        goto done;
    }
    for (uint32_t i = 0; i < r->m.file_count; i++) {
        char path[UP_PATH];
        if (!staged_path(path, root, r->m.files[i].path) ||
            !up_set_mode(path, r->m.files[i].kind == OG_RELEASE_RUNTIME)) goto done;
    }

    if (up_exists(target)) {
        if (!strcmp(target, staging) || !strcmp(r->id, ctx->state.current) ||
            !strcmp(r->id, ctx->state.previous)) goto done;
        /* A previous attempt may have moved the directory before crashing.
         * Preserve staging and remove only this inactive orphan. */
        if (!up_remove_tree(target)) goto done;
    }
    if (!og_file_rename(staging, target)) goto done;

    if (!up_verify_directory(target_files, &r->m)) {
        (void)og_file_rename(target, staging);
        goto done;
    }

    UpState next = ctx->state;
    og_copy(next.previous, sizeof(next.previous), ctx->state.current);
    memcpy(next.previous_hash, ctx->state.current_hash, 32);
    og_copy(next.current, sizeof(next.current), r->id);
    memcpy(next.current_hash, r->hash, 32);
    og_copy(next.highest, sizeof(next.highest), r->m.version);

    lock(u);
    bool enabled = u->enabled;
    bool switched = enabled && up_state_write(root, &next);
    unlock(u);
    if (!switched) {
        (void)og_file_rename(target, staging);
        reason = enabled ? "Unable to switch the active release" : "Updates disabled";
        goto done;
    }

    bool restart = runtime_changed(ctx, &r->m);
    remember_used(u, ctx->state.current);
    remember_used(u, r->id);
    lock(u);
    clear_candidate(u);
    u->status.state = OG_UPDATE_CURRENT;
    og_copy(u->status.version, sizeof(u->status.version), r->m.version);
    u->status.restart_required = u->status.restart_required || restart;
    u->status.security_update = r->m.security_update;
    u->status.protocol_min = r->m.protocol_min;
    u->status.protocol_max = r->m.protocol_max;
    og_copy(u->status.message, sizeof(u->status.message),
            u->status.restart_required ? "Update installed; restart to run the new release" :
                                         "Update installed; reload assets and configuration");
    unlock(u);
    cleanup_versions(u, &next);
    ok = true;

done:
    if (!ok) set_status(u, OG_UPDATE_ERROR, reason);
    context_free(ctx);
    if (r) {
        up_release_free(r);
        og_free(r);
    }
    up_unlock(plock);
    og_mutex_unlock(u->disk);
    end_sync(u);
    return ok;
}

bool og_update_staged_release(OgUpdater *u, OgUpdateRelease *out, bool *restart_required) {
    if (!out || !begin_sync(u)) return false;
    memset(out, 0, sizeof(*out));
    og_mutex_lock(u->disk);
    lock(u);
    bool staged = u->staged;
    unlock(u);
    UpRelease *r = og_calloc(1, sizeof(*r));
    Context *ctx = NULL;
    bool ok = staged && r && clone_candidate(u, r, NULL) && (ctx = context_load(u, false)) != NULL &&
              up_fill_release(u->config.install_dir, &ctx->state, r, out);
    if (ok && restart_required) *restart_required = runtime_changed(ctx, &r->m);
    context_free(ctx);
    if (r) { up_release_free(r); og_free(r); }
    og_mutex_unlock(u->disk);
    end_sync(u);
    return ok;
}

bool og_update_rollback(OgUpdater *u) {
    if (!begin_sync(u)) return false;
    const char *root = u->config.install_dir;
    UpLock *plock = NULL;
    Context *ctx = NULL;
    bool ok = false;
    const char *reason = "No compatible previous release is available";

    og_mutex_lock(u->disk);
    plock = up_lock(root);
    if (!plock) goto done;
    ctx = context_load(u, true);
    if (!ctx || !ctx->installed || !ctx->previous.raw) goto done;
    if (up_version_cmp(ctx->previous.m.version, ctx->current.m.version) >= 0) goto done;
    if (!up_compatible(&ctx->current.m, &ctx->previous.m, true)) {
        reason = "Previous release is incompatible with current saves or protocol";
        goto done;
    }
    char dir[UP_PATH], files[UP_PATH];
    if (!up_release_path(dir, root, ctx->previous.id, NULL) ||
        !up_join(files, sizeof(files), dir, "files") ||
        !up_verify_directory(files, &ctx->previous.m)) {
        reason = "Previous release failed verification";
        goto done;
    }

    UpState next = ctx->state;
    og_copy(next.current, sizeof(next.current), ctx->previous.id);
    memcpy(next.current_hash, ctx->previous.hash, 32);
    og_copy(next.previous, sizeof(next.previous), ctx->current.id);
    memcpy(next.previous_hash, ctx->current.hash, 32);
    lock(u);
    bool switched = u->enabled && up_state_write(root, &next);
    unlock(u);
    if (!switched) {
        reason = "Unable to switch to the previous release";
        goto done;
    }

    remember_used(u, ctx->current.id);
    remember_used(u, ctx->previous.id);
    lock(u);
    clear_candidate(u);
    u->status.state = OG_UPDATE_CURRENT;
    og_copy(u->status.version, sizeof(u->status.version), ctx->previous.m.version);
    u->status.restart_required = true;
    u->status.security_update = false;
    u->status.downloaded = u->status.total = 0;
    u->status.protocol_min = ctx->previous.m.protocol_min;
    u->status.protocol_max = ctx->previous.m.protocol_max;
    og_copy(u->status.message, sizeof(u->status.message), "Rolled back; restart to run the previous release");
    unlock(u);
    ok = true;

done:
    if (!ok) set_status(u, OG_UPDATE_ERROR, reason);
    context_free(ctx);
    up_unlock(plock);
    og_mutex_unlock(u->disk);
    end_sync(u);
    return ok;
}

/* ---------- Peer distribution ---------- */

bool og_update_get_chunk(OgUpdater *u, const uint8_t hash[32], uint8_t *out, size_t cap, size_t *len) {
    if (len) *len = 0;
    if (!u || !hash || !out || !len) return false;
    bool ok = false;
    og_mutex_lock(u->disk);
    lock(u);
    bool enabled = u->enabled && u->config.peer_sharing && !u->stopping;
    unlock(u);
    if (!enabled) goto done;

    UpState s;
    UpRelease *r = NULL;
    const char *root = u->config.install_dir;
    if (up_state_read(root, &s) != 1) goto done;
    r = og_calloc(1, sizeof(*r));
    if (!r) goto done;
    if (!up_load_installed(root, s.current, s.current_hash, u->key, r)) goto release;

    for (uint32_t i = 0; i < r->m.file_count && !ok; i++) {
        const OgReleaseFile *f = &r->m.files[i];
        for (uint32_t k = 0; k < f->chunk_count; k++) {
            if (!og_equal(hash, f->chunks[k], 32)) continue;
            size_t n = up_chunk_len(f, k);
            if (n > cap) goto release;
            char path[UP_PATH];
            if (!up_release_path(path, root, r->id, f->path) ||
                !up_chunk_matches(path, f, k, out)) goto release;

            lock(u);
            if (u->enabled && u->config.peer_sharing && !u->stopping) {
                uint32_t limit = u->config.upload_kbps;
                if (!limit) ok = true;
                else {
                    double rate = (double)limit * 1024.0;
                    double capacity = (double)OG_UPDATE_CHUNK;
                    double now = og_time();
                    if (now > u->upload_time)
                        u->upload_tokens += (now - u->upload_time) * rate;
                    u->upload_time = now;
                    if (u->upload_tokens > capacity) u->upload_tokens = capacity;
                    if (u->upload_tokens >= (double)n) {
                        u->upload_tokens -= (double)n;
                        ok = true;
                    }
                }
            }
            unlock(u);
            if (ok) *len = n;
            goto release;
        }
    }
release:
    up_release_free(r);
    og_free(r);
done:
    og_mutex_unlock(u->disk);
    return ok;
}

/* ---------- Lifecycle and scheduling ---------- */

static void worker(void *arg) {
    OgUpdater *u = arg;
    if (u->job == JOB_CHECK) {
        check_job(u);
        lock(u);
        bool download = u->enabled && u->config.auto_download && u->candidate.raw &&
                        !u->staged && !cancelled(u) &&
                        u->status.state == OG_UPDATE_AVAILABLE;
        unlock(u);
        if (download) download_job(u);
    } else {
        download_job(u);
    }
    lock(u);
    if (!u->enabled) {
        u->status.state = OG_UPDATE_DISABLED;
        og_copy(u->status.message, sizeof(u->status.message),
                "Updates disabled: no trusted release public key");
    }
    u->busy = false;
    unlock(u);
}

/* Caller holds u->lock. */
static bool start_job(OgUpdater *u, Job job, bool force, bool manual) {
    if (!u->enabled || u->busy || u->stopping) return false;
    if (u->thread) {
        og_thread_join(u->thread);
        u->thread = NULL;
    }
    u->job = job;
    u->force = force;
    u->manual = manual;
    u->busy = true;
    og_atomic_store(&u->cancel, 0);
    OgUpdateState previous = u->status.state;
    u->status.state = job == JOB_CHECK ? OG_UPDATE_CHECKING : OG_UPDATE_DOWNLOADING;
    u->thread = og_thread_start(worker, u);
    if (!u->thread) {
        u->busy = false;
        u->status.state = previous;
        og_copy(u->status.message, sizeof(u->status.message), "Unable to start update worker");
        return false;
    }
    return true;
}

OgUpdater *og_update_create(const OgUpdateConfig *c) {
    if (!config_valid(c)) return NULL;
    OgUpdater *u = og_calloc(1, sizeof(*u));
    if (!u) return NULL;
    u->config = *c;
    size_t n = strlen(u->config.install_dir);
    while (n > 1 && (u->config.install_dir[n - 1] == '/' || u->config.install_dir[n - 1] == '\\')) {
#ifdef _WIN32
        if (n == 3 && u->config.install_dir[1] == ':') break;
#endif
        u->config.install_dir[--n] = 0;
    }
    u->lock = og_mutex_create();
    u->disk = og_mutex_create();
    u->peer_lock = og_mutex_create();
    if (!u->lock || !u->disk || !u->peer_lock) goto fail;

    uint8_t compiled[32];
    bool configured = false;
    bool compiled_ok = up_compiled_key(compiled, &configured);
    if (c->has_key && up_key_valid(c->public_key)) {
        if (!configured || (compiled_ok && og_equal(compiled, c->public_key, 32))) {
            memcpy(u->key, c->public_key, 32);
            u->pinned = u->enabled = true;
        }
    }
    u->upload_tokens = 0;
    u->upload_time = og_time();
    /* Allow an initial chunk, then enforce the configured average rate. */
    u->upload_tokens = OG_UPDATE_CHUNK;

    og_copy(u->status.version, sizeof(u->status.version), OG_VERSION);
    u->status.protocol_min = OG_PROTOCOL_MIN;
    u->status.protocol_max = OG_PROTOCOL_MAX;
    if (!u->enabled) {
        u->status.state = OG_UPDATE_DISABLED;
        og_copy(u->status.message, sizeof(u->status.message),
                "Updates disabled: no trusted release public key");
        return u;
    }
    if (!up_prepare_root(u->config.install_dir)) goto fail;

    Context *ctx = context_load(u, false);
    if (!ctx) {
        u->status.state = OG_UPDATE_ERROR;
        og_copy(u->status.message, sizeof(u->status.message), "Managed installation state is invalid");
        return u;
    }
    const OgReleaseManifest *base = base_manifest(ctx);
    og_copy(u->status.version, sizeof(u->status.version), base->version);
    u->status.protocol_min = base->protocol_min;
    u->status.protocol_max = base->protocol_max;
    if (ctx->installed) remember_used(u, ctx->state.current);

    /* Recover a previously downloaded candidate. Its files are rechecked by
     * download or installation before use. */
    char path[UP_PATH];
    uint8_t *data = NULL;
    size_t len = 0;
    if (up_safe_tree(u->config.install_dir, "staging/manifest.ogm") &&
        up_join(path, sizeof(path), u->config.install_dir, "staging/manifest.ogm") &&
        up_read(path, &data, &len, OG_UPDATE_MANIFEST_MAX)) {
        UpRelease *r = og_calloc(1, sizeof(*r));
        if (r && up_release_decode(r, data, len, u->key)) {
            const char *reason;
            if (eligible(ctx, r, &reason) == CANDIDATE_OK) {
                Cache *cache = og_calloc(1, sizeof(*cache));
                char base_url[UP_URL] = {0};
                if (cache && cache_read(u, c, cache) && cache->release.raw &&
                    og_equal(cache->release.hash, r->hash, 32)) {
                    r->bundle = cache->release.bundle;
                    og_copy(base_url, sizeof(base_url), cache->base);
                }
                if (cache) {
                    up_release_free(&cache->release);
                    og_free(cache);
                }
                publish_candidate(u, r, base_url);
                char files[UP_PATH];
                if (up_join(files, sizeof(files), u->config.install_dir, "staging/files") &&
                    up_verify_directory(files, &u->candidate.m)) {
                    u->staged = true;
                    u->status.state = OG_UPDATE_STAGED;
                    u->status.downloaded = u->status.total;
                    og_copy(u->status.message, sizeof(u->status.message), "Update staged and verified");
                }
            }
        }
        if (r) {
            up_release_free(r);
            og_free(r);
        }
        up_free(data);
    }
    context_free(ctx);
    return u;
fail:
    if (u->lock) og_mutex_destroy(u->lock);
    if (u->disk) og_mutex_destroy(u->disk);
    if (u->peer_lock) og_mutex_destroy(u->peer_lock);
    og_free(u);
    return NULL;
}

void og_update_destroy(OgUpdater *u) {
    if (!u) return;
    lock(u);
    u->stopping = true;
    og_atomic_store(&u->cancel, 1);
    OgThread *thread = u->thread;
    u->thread = NULL;
    unlock(u);
    if (thread) og_thread_join(thread);
    clear_candidate(u);
    og_mutex_destroy(u->peer_lock);
    og_mutex_destroy(u->disk);
    og_mutex_destroy(u->lock);
    og_free(u);
}

bool og_update_check(OgUpdater *u, bool force) {
    if (!u) return false;
    lock(u);
    bool ok = start_job(u, JOB_CHECK, force, true);
    if (ok) u->started = true;
    unlock(u);
    return ok;
}

bool og_update_download(OgUpdater *u) {
    if (!u) return false;
    lock(u);
    bool ok = false;
    if (u->candidate.raw && !u->staged)
        ok = start_job(u, JOB_DOWNLOAD, false, true);
    unlock(u);
    return ok;
}

void og_update_cancel(OgUpdater *u) {
    if (!u) return;
    lock(u);
    if (u->busy) og_atomic_store(&u->cancel, 1);
    unlock(u);
}

void og_update_status(OgUpdater *u, OgUpdateStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!u) {
        out->state = OG_UPDATE_DISABLED;
        return;
    }
    lock(u);
    *out = u->status;
    unlock(u);
}

bool og_update_busy(OgUpdater *u) {
    if (!u) return false;
    lock(u);
    bool busy = u->busy;
    unlock(u);
    return busy;
}

void og_update_poll(OgUpdater *u) {
    if (!u) return;
    lock(u);
    if (u->enabled && !u->busy && !u->stopping && u->config.automatic) {
        double now = og_time();
        if (!u->started || now >= u->next_check) {
            if (start_job(u, JOB_CHECK, false, false)) u->started = true;
        }
    }
    unlock(u);
}

void og_update_configure(OgUpdater *u, const OgUpdateConfig *c) {
    if (!u || !config_valid(c)) return;
    lock(u);
    if (strcmp(c->install_dir, u->config.install_dir)) {
        /* The installation directory is fixed for the lifetime of an updater. */
        char normalized[512];
        og_copy(normalized, sizeof(normalized), c->install_dir);
        size_t n = strlen(normalized);
        while (n > 1 && (normalized[n - 1] == '/' || normalized[n - 1] == '\\'))
            normalized[--n] = 0;
        if (strcmp(normalized, u->config.install_dir)) {
            og_copy(u->status.message, sizeof(u->status.message),
                    "Cannot change the installation directory of an active updater");
            unlock(u);
            return;
        }
    }

    bool sources_changed = strcmp(source_of(c), source_of(&u->config)) != 0 ||
                           strcmp(c->mirror_url, u->config.mirror_url) != 0;
    bool sources_deferred = sources_changed && u->busy;
    if (sources_deferred) {
        sources_changed = false;
        og_copy(u->status.message, sizeof(u->status.message),
                "Cannot change update sources while an update operation is running");
    }

    bool key_ok = u->pinned && c->has_key && og_equal(c->public_key, u->key, 32);
    unsigned old_interval = poll_interval(&u->config);
    if (!sources_deferred) {
        memcpy(u->config.source_url, c->source_url, sizeof(c->source_url));
        memcpy(u->config.mirror_url, c->mirror_url, sizeof(c->mirror_url));
    }
    u->config.has_key = key_ok;
    u->config.automatic = c->automatic;
    u->config.auto_download = c->auto_download;
    u->config.peer_sharing = c->peer_sharing;
    u->config.poll_seconds = c->poll_seconds;
    u->config.download_kbps = c->download_kbps;
    u->config.upload_kbps = c->upload_kbps;
    u->enabled = key_ok;

    if (!key_ok) {
        if (u->busy) og_atomic_store(&u->cancel, 1);
        u->status.state = OG_UPDATE_DISABLED;
        og_copy(u->status.message, sizeof(u->status.message),
                "Updates disabled: trusted release public key is unavailable or changed");
    } else if (sources_changed) {
        clear_candidate(u);
        u->status.state = OG_UPDATE_IDLE;
        u->status.downloaded = u->status.total = 0;
        u->started = false;
        u->failures = 0;
        u->retry_after = 0;
        og_copy(u->status.message, sizeof(u->status.message), "Update source changed");
    } else if (u->status.state == OG_UPDATE_DISABLED) {
        u->status.state = u->staged ? OG_UPDATE_STAGED :
                          u->candidate.raw ? OG_UPDATE_AVAILABLE : OG_UPDATE_IDLE;
    }
    if (old_interval != poll_interval(c) && !u->failures)
        u->next_check = og_time() + jitter((double)poll_interval(c));
    unlock(u);
}

void og_update_set_peers(OgUpdater *u, const OgUpdatePeers *peers) {
    if (!u) return;
    og_mutex_lock(u->peer_lock);
    if (peers) u->peers = *peers;
    else memset(&u->peers, 0, sizeof(u->peers));
    og_mutex_unlock(u->peer_lock);
}