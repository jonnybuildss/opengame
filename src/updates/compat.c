#include "internal.h"
#include "og/compat.h"
#include "og/persistence.h"

#define POLICY_DOMAIN "opengame-security-policy-v1"

bool og_network_init(OgNetwork *n, const char *name, const uint8_t *release_key) {
    if (!n) return false;
    memset(n, 0, sizeof(*n));
    if (!up_network_valid(name)) return false;
    og_copy(n->name, sizeof(n->name), name);
    if (release_key && up_key_valid(release_key)) {
        memcpy(n->release_key, release_key, 32);
        n->signed_releases = true;
    }
    OgWriter w;
    og_writer_init(&w, 160);
    og_put_str(&w, "opengame-network-v1");
    og_put_str(&w, n->name);
    og_put_u8(&w, n->signed_releases ? 1 : 0);
    og_put(&w, n->release_key, 32);
    bool ok = w.ok;
    if (ok) og_hash(n->id, w.data, w.len);
    og_writer_free(&w);
    uint8_t compiled[32];
    bool configured = false;
    n->official = ok && n->signed_releases && !strcmp(n->name, "opengame") &&
                  !strcmp(OG_NETWORK_NAME, "opengame") &&
                  up_compiled_key(compiled, &configured) && og_equal(compiled, n->release_key, 32);
    return ok;
}

bool og_network_default(OgNetwork *n) {
    uint8_t key[32];
    bool configured = false;
    bool have = up_compiled_key(key, &configured);
    if (configured && !have) {
        if (n) memset(n, 0, sizeof(*n));
        return false;
    }
    return og_network_init(n, OG_NETWORK_NAME, have ? key : NULL);
}

bool og_network_equal(const OgNetwork *a, const OgNetwork *b) {
    return a && b && og_equal(a->id, b->id, 32);
}

uint16_t og_network_discovery_port(const OgNetwork *n, uint16_t base) {
    if (!n || !strcmp(n->name, "opengame")) return base;
    uint16_t offset = (uint16_t)(1 + (((unsigned)n->id[0] << 8 | n->id[1]) % 1000));
    return (uint16_t)(base + offset);
}

int og_release_version_cmp(const char *a, const char *b) {
    return up_version_cmp(a, b);
}

void og_release_local(OgReleaseInfo *out) {
    memset(out, 0, sizeof(*out));
    og_copy(out->version, sizeof(out->version), OG_VERSION);
    out->protocol_min = OG_PROTOCOL_MIN;
    out->protocol_max = OG_PROTOCOL_MAX;
    out->content_min = OG_CONTENT_MIN;
    out->content_max = OG_CONTENT_VERSION;
    out->security_level = OG_SECURITY_LEVEL;
    out->min_security_level = OG_MIN_SECURITY_LEVEL;
}

void og_release_from_manifest(OgReleaseInfo *out, const OgReleaseManifest *m, const uint8_t hash[32]) {
    memset(out, 0, sizeof(*out));
    og_copy(out->version, sizeof(out->version), m->version);
    out->protocol_min = m->protocol_min;
    out->protocol_max = m->protocol_max;
    out->content_min = up_content_min(m);
    out->content_max = m->content_version;
    out->security_level = up_security_level(m);
    out->min_security_level = m->network[0] ? m->min_security_level : 1;
    if (hash) memcpy(out->release_hash, hash, 32);
}

const char *og_compat_message(OgCompatResult r) {
    switch (r) {
    case OG_COMPAT_OK: return "Compatible";
    case OG_COMPAT_NETWORK: return "Different multiplayer network";
    case OG_COMPAT_PROTOCOL: return "Incompatible network protocol";
    case OG_COMPAT_CONTENT: return "Incompatible game content";
    case OG_COMPAT_SECURITY: return "Release is below the minimum security version";
    case OG_COMPAT_UNSIGNED: return "A signed release is required on this network";
    case OG_COMPAT_SIGNATURE: return "Release signature is invalid";
    case OG_COMPAT_REVOKED: return "Release has been revoked";
    case OG_COMPAT_EXPIRED: return "Release manifest has expired";
    case OG_COMPAT_MISMATCH: return "Release metadata does not match its manifest";
    }
    return "Incompatible release";
}

uint16_t og_compat_protocol(const OgReleaseInfo *a, const OgReleaseInfo *b) {
    uint16_t lo = OG_MAX(a->protocol_min, b->protocol_min);
    uint16_t hi = OG_MIN(a->protocol_max, b->protocol_max);
    return lo && lo <= hi ? hi : 0;
}

uint32_t og_compat_content(const OgReleaseInfo *a, const OgReleaseInfo *b) {
    uint32_t lo = OG_MAX(a->content_min, b->content_min);
    uint32_t hi = OG_MIN(a->content_max, b->content_max);
    return lo && lo <= hi ? hi : 0;
}

bool og_policy_revoked(const OgSecurityPolicy *p, const uint8_t hash[32]) {
    if (!p) return false;
    for (unsigned i = 0; i < p->revoked_count && i < OG_POLICY_MAX_REVOKED; i++)
        if (og_equal(p->revoked[i], hash, 32)) return true;
    return false;
}

OgCompatResult og_compat_check(const OgNetwork *n, const OgReleaseInfo *local,
                               const OgReleaseInfo *remote, const OgSecurityPolicy *policy) {
    if (!n || !local || !remote) return OG_COMPAT_MISMATCH;
    if (!remote->protocol_min || remote->protocol_min > remote->protocol_max ||
        !remote->content_min || remote->content_min > remote->content_max ||
        !remote->security_level || !remote->min_security_level ||
        remote->min_security_level > remote->security_level ||
        !up_version_valid(remote->version))
        return OG_COMPAT_MISMATCH;
    uint16_t protocol = og_compat_protocol(local, remote);
    if (!protocol) return OG_COMPAT_PROTOCOL;
    if (n->signed_releases && protocol < OG_PROTOCOL_NETWORK) return OG_COMPAT_PROTOCOL;
    if (policy && policy->min_protocol && protocol < policy->min_protocol) return OG_COMPAT_PROTOCOL;
    if (!og_compat_content(local, remote)) return OG_COMPAT_CONTENT;
    uint32_t floor_level = OG_MAX(local->min_security_level, remote->min_security_level);
    if (policy) floor_level = OG_MAX(floor_level, policy->min_security_level);
    if (remote->security_level < floor_level || local->security_level < floor_level)
        return OG_COMPAT_SECURITY;
    if (n->signed_releases && og_is_zero(remote->release_hash, 32)) return OG_COMPAT_UNSIGNED;
    if (og_policy_revoked(policy, remote->release_hash)) return OG_COMPAT_REVOKED;
    return OG_COMPAT_OK;
}

static bool manifest_network(const OgNetwork *n, const OgReleaseManifest *m) {
    /* Legacy manifests carry no network name and belong only to opengame. */
    const char *name = m->network[0] ? m->network : "opengame";
    return !strcmp(name, n->name);
}

static bool info_equal(const OgReleaseInfo *a, const OgReleaseInfo *b) {
    return !strcmp(a->version, b->version) && a->protocol_min == b->protocol_min &&
           a->protocol_max == b->protocol_max && a->content_min == b->content_min &&
           a->content_max == b->content_max && a->security_level == b->security_level &&
           a->min_security_level == b->min_security_level &&
           og_equal(a->release_hash, b->release_hash, 32);
}

OgCompatResult og_compat_verify_release(const OgNetwork *n, const OgReleaseInfo *local,
                                        const OgReleaseInfo *advertised,
                                        const void *manifest, size_t len,
                                        const OgSecurityPolicy *policy) {
    if (!n || !local || !advertised) return OG_COMPAT_MISMATCH;
    if (!n->signed_releases) return og_compat_check(n, local, advertised, policy);
    if (!manifest || !len) return OG_COMPAT_UNSIGNED;
    OgReleaseManifest *m = og_alloc(sizeof(*m));
    if (!m) return OG_COMPAT_SIGNATURE;
    if (!og_update_manifest_decode(manifest, len, n->release_key, m)) {
        og_free(m);
        return OG_COMPAT_SIGNATURE;
    }
    uint8_t hash[32];
    og_hash(hash, manifest, len);
    OgReleaseInfo actual;
    og_release_from_manifest(&actual, m, hash);
    OgCompatResult r;
    if (!manifest_network(n, m)) r = OG_COMPAT_NETWORK;
    else if (m->expires && m->expires <= og_unix_time()) r = OG_COMPAT_EXPIRED;
    else if (!info_equal(&actual, advertised)) r = OG_COMPAT_MISMATCH;
    else r = og_compat_check(n, local, &actual, policy);
    og_update_manifest_free(m);
    og_free(m);
    return r;
}

bool og_policy_sign(const OgSecurityPolicy *p, const OgNetwork *n, const OgIdentity *key,
                    uint8_t **out, size_t *len) {
    if (!p || !n || !key || !out || !len || !n->signed_releases || !p->sequence ||
        p->revoked_count > OG_POLICY_MAX_REVOKED || !og_equal(key->public_key, n->release_key, 32))
        return false;
    OgWriter w;
    og_writer_init(&w, OG_POLICY_MAX_BYTES);
    og_put(&w, "OGPOL001", 8);
    og_put(&w, n->id, 32);
    og_put_u64(&w, p->sequence);
    og_put_u32(&w, p->min_security_level);
    og_put_u16(&w, p->min_protocol);
    og_put_u8(&w, p->revoked_count);
    og_put(&w, p->revoked, (size_t)p->revoked_count * 32);
    if (w.ok) {
        uint8_t sig[64];
        og_sign(key, POLICY_DOMAIN, w.data, w.len, sig);
        og_put(&w, sig, 64);
    }
    if (!w.ok) { og_writer_free(&w); return false; }
    *out = w.data;
    *len = w.len;
    return true;
}

bool og_policy_decode(OgSecurityPolicy *out, const OgNetwork *n, const void *data, size_t len) {
    if (!out || !n || !n->signed_releases || !data || len < 8 + 32 + 64 || len > OG_POLICY_MAX_BYTES)
        return false;
    const uint8_t *b = data;
    if (!og_verify(n->release_key, POLICY_DOMAIN, b, len - 64, b + len - 64)) return false;
    OgReader r = og_reader(b, len - 64);
    char magic[8];
    uint8_t id[32];
    OgSecurityPolicy p;
    memset(&p, 0, sizeof(p));
    og_get(&r, magic, 8);
    og_get(&r, id, 32);
    p.sequence = og_get_u64(&r);
    p.min_security_level = og_get_u32(&r);
    p.min_protocol = og_get_u16(&r);
    p.revoked_count = og_get_u8(&r);
    if (!r.ok || memcmp(magic, "OGPOL001", 8) || !og_equal(id, n->id, 32) || !p.sequence ||
        p.revoked_count > OG_POLICY_MAX_REVOKED) return false;
    og_get(&r, p.revoked, (size_t)p.revoked_count * 32);
    if (!og_reader_done(&r)) return false;
    *out = p;
    return true;
}

bool og_policy_accept(OgSecurityPolicy *current, const OgNetwork *n, const void *data, size_t len) {
    OgSecurityPolicy next;
    if (!current || !og_policy_decode(&next, n, data, len)) return false;
    if (next.sequence <= current->sequence) return false;
    *current = next;
    return true;
}

/* ---------- Local release ---------- */

static bool parent_dir(char *path) {
    size_t n = strlen(path);
    while (n && path[n - 1] != '/' && path[n - 1] != '\\') n--;
    if (n <= 1) return false;
    path[n - 1] = 0;
    return true;
}

static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *c = path; *c; c++)
        if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

static bool local_fail(OgLocalRelease *r, const char *why) {
    og_copy(r->error, sizeof(r->error), why);
    up_free(r->manifest);
    r->manifest = NULL;
    r->manifest_len = 0;
    r->verified = false;
    return false;
}

#define TRAILER_MAGIC "OGTRAIL1"
#define TRAILER_FOOTER 12

static bool read_trailer(const char *exe, uint8_t **manifest, size_t *len, uint64_t *body) {
    uint64_t size = 0;
    if (!og_file_size(exe, &size) || size <= TRAILER_FOOTER) return false;
    uint8_t footer[TRAILER_FOOTER];
    if (!up_read_chunk(exe, size - TRAILER_FOOTER, footer, TRAILER_FOOTER) ||
        memcmp(footer + 4, TRAILER_MAGIC, 8)) return false;
    OgReader r = og_reader(footer, 4);
    uint32_t n = og_get_u32(&r);
    if (!n || n > OG_UPDATE_MANIFEST_MAX || n >= size - TRAILER_FOOTER) return false;
    uint8_t *m = og_alloc(n);
    if (!m) return false;
    *body = size - TRAILER_FOOTER - n;
    if (!up_read_chunk(exe, *body, m, n)) { og_free(m); return false; }
    *manifest = m;
    *len = n;
    return true;
}

static bool prefix_matches(const char *exe, uint64_t body, const OgReleaseFile *f) {
    if (f->size != body) return false;
    uint8_t *buf = og_alloc(OG_UPDATE_CHUNK);
    if (!buf) return false;
    bool ok = true;
    for (uint32_t i = 0; ok && i < f->chunk_count; i++) ok = up_chunk_matches(exe, f, i, buf);
    og_free(buf);
    return ok;
}

static const OgReleaseFile *exe_file(const OgReleaseManifest *m) {
    for (uint32_t i = 0; i < m->file_count; i++)
        if (!strcmp(m->files[i].path, m->executable)) return &m->files[i];
    return NULL;
}

bool og_release_attach(const char *executable, const void *manifest, size_t len,
                       const uint8_t public_key[32], const char *output) {
    if (!executable || !manifest || !output || !strcmp(executable, output)) return false;
    OgReleaseManifest *m = og_alloc(sizeof(*m));
    if (!m) return false;
    bool ok = og_update_manifest_decode(manifest, len, public_key, m);
    const OgReleaseFile *f = ok ? exe_file(m) : NULL;
    ok = f && up_file_matches(executable, f);
    uint8_t *data = NULL;
    size_t size = 0;
    if (ok) ok = og_file_read(executable, &data, &size, OG_UPDATE_MAX_SIZE);
    if (ok) {
        OgWriter w;
        og_writer_init(&w, size + len + TRAILER_FOOTER);
        og_put(&w, data, size);
        og_put(&w, manifest, len);
        og_put_u32(&w, (uint32_t)len);
        og_put(&w, TRAILER_MAGIC, 8);
        ok = w.ok && og_file_write_atomic(output, w.data, w.len, false) && up_set_mode(output, true);
        og_writer_free(&w);
    }
    up_free(data);
    og_update_manifest_free(m);
    og_free(m);
    return ok;
}

bool og_local_release_load(OgLocalRelease *out, const OgNetwork *n, const char *executable,
                           const char *manifest_path) {
    if (!out || !n) return false;
    memset(out, 0, sizeof(*out));
    out->network = *n;
    og_release_local(&out->info);
    if (!n->signed_releases) {
        out->verified = true;
        return true;
    }
    char exe[UP_PATH], dir[UP_PATH], path[UP_PATH];
    if (executable) {
        if (!og_copy(exe, sizeof(exe), executable)) return local_fail(out, "Executable path is too long");
    } else if (!og_executable_path(exe, sizeof(exe))) {
        return local_fail(out, "Unable to locate the running executable");
    }
    og_copy(dir, sizeof(dir), exe);
    if (!parent_dir(dir)) return local_fail(out, "Unable to locate the executable directory");
    uint64_t body = 0;
    if (manifest_path) {
        if (!og_copy(path, sizeof(path), manifest_path)) return local_fail(out, "Manifest path is too long");
    } else {
        char managed[UP_PATH];
        og_copy(managed, sizeof(managed), dir);
        bool found = false;
        if (!strcmp(base_name(managed), "files") && parent_dir(managed) &&
            up_join(path, sizeof(path), managed, "manifest.ogm") && og_file_exists(path))
            found = true;
        if (!found && !read_trailer(exe, &out->manifest, &out->manifest_len, &body) &&
            (!up_join(path, sizeof(path), dir, "release.ogm") || !og_file_exists(path)))
            return local_fail(out, "No signed release manifest was found for this executable");
    }
    if (!body && (up_is_link(path) || !up_read(path, &out->manifest, &out->manifest_len, OG_UPDATE_MANIFEST_MAX)))
        return local_fail(out, "Unable to read the release manifest");
    OgReleaseManifest *m = og_alloc(sizeof(*m));
    if (!m) return local_fail(out, "Out of memory");
    if (!og_update_manifest_decode(out->manifest, out->manifest_len, n->release_key, m)) {
        og_free(m);
        return local_fail(out, og_compat_message(OG_COMPAT_SIGNATURE));
    }
    const char *why = NULL;
    uint8_t hash[32];
    og_hash(hash, out->manifest, out->manifest_len);
    OgReleaseInfo info;
    og_release_from_manifest(&info, m, hash);
    if (!manifest_network(n, m)) why = og_compat_message(OG_COMPAT_NETWORK);
    else if (strcmp(m->platform, og_platform_name())) why = "Release manifest is for another platform";
    else if (m->expires && m->expires <= og_unix_time()) why = og_compat_message(OG_COMPAT_EXPIRED);
    else if (info.protocol_min < OG_PROTOCOL_MIN || info.protocol_max > OG_PROTOCOL_MAX ||
             info.content_min < OG_CONTENT_MIN || info.content_max > OG_CONTENT_VERSION)
        why = og_compat_message(OG_COMPAT_MISMATCH);
    else {
        const OgReleaseFile *f = exe_file(m);
        bool matched = f && (body ? prefix_matches(exe, body, f) : up_file_matches(exe, f));
        if (!matched) why = "The executable does not match its signed release manifest";
    }
    og_update_manifest_free(m);
    og_free(m);
    if (why) return local_fail(out, why);
    out->info = info;
    og_copy(out->directory, sizeof(out->directory), dir);
    out->verified = true;
    return true;
}

void og_local_release_free(OgLocalRelease *r) {
    if (!r) return;
    up_free(r->manifest);
    memset(r, 0, sizeof(*r));
}

bool og_local_release_verify_payload(const OgLocalRelease *r) {
    if (!r || !r->verified) return false;
    if (!r->network.signed_releases) return true;
    OgReleaseManifest *m = og_alloc(sizeof(*m));
    if (!m) return false;
    bool ok = og_update_manifest_decode(r->manifest, r->manifest_len, r->network.release_key, m) &&
              up_verify_directory(r->directory, m);
    og_update_manifest_free(m);
    og_free(m);
    return ok;
}

/* ---------- Installed releases ---------- */

typedef struct {
    char ids[64][UP_ID];
    size_t count;
} IdList;

static bool id_cb(void *user, const char *name, bool is_dir) {
    IdList *l = user;
    if (is_dir && l->count < OG_ARRAY_LEN(l->ids) && og_copy(l->ids[l->count], UP_ID, name)) l->count++;
    return true;
}

static bool load_any(const char *root, const char *id, const OgNetwork *n, UpRelease *r) {
    memset(r, 0, sizeof(*r));
    char dir[UP_PATH], path[UP_PATH], files[UP_PATH];
    if (!up_release_path(dir, root, id, NULL) || !up_join(path, sizeof(path), dir, "manifest.ogm") ||
        !up_join(files, sizeof(files), dir, "files") || up_is_link(path)) return false;
    uint8_t *data = NULL;
    size_t len = 0;
    if (!up_read(path, &data, &len, OG_UPDATE_MANIFEST_MAX)) return false;
    bool ok = up_release_decode(r, data, len, n->release_key);
    up_free(data);
    if (ok && (strcmp(r->id, id) || strcmp(r->m.platform, og_platform_name()) ||
               !manifest_network(n, &r->m) || !up_verify_directory(files, &r->m))) {
        up_release_free(r);
        ok = false;
    }
    return ok;
}

bool og_installed_list(const char *install_dir, const OgNetwork *n, OgInstalledReleases *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!install_dir || !n || !n->signed_releases) return false;
    UpState s;
    char dir[UP_PATH];
    if (up_state_read(install_dir, &s) != 1 || !up_join(dir, sizeof(dir), install_dir, "versions"))
        return false;
    IdList *ids = og_calloc(1, sizeof(*ids));
    UpRelease *r = og_calloc(1, sizeof(*r));
    OgUpdateRelease *tmp = og_alloc(sizeof(*tmp));
    bool ok = ids && r && tmp && og_list_dir(dir, id_cb, ids);
    for (size_t i = 0; ok && i < ids->count; i++) {
        if (!load_any(install_dir, ids->ids[i], n, r)) continue;
        if (up_fill_release(install_dir, &s, r, tmp)) {
            size_t at = 0;
            while (at < out->count && up_version_cmp(out->releases[at].version, tmp->version) >= 0) at++;
            if (at < OG_INSTALLED_MAX) {
                size_t last = OG_MIN(out->count, (size_t)OG_INSTALLED_MAX - 1);
                memmove(&out->releases[at + 1], &out->releases[at], (last - at) * sizeof(*tmp));
                out->releases[at] = *tmp;
                if (out->count < OG_INSTALLED_MAX) out->count++;
            }
        }
        up_release_free(r);
    }
    up_free(ids);
    up_free(r);
    up_free(tmp);
    return ok;
}

static void installed_info(OgReleaseInfo *i, const OgUpdateRelease *r) {
    memset(i, 0, sizeof(*i));
    og_copy(i->version, sizeof(i->version), r->version);
    i->protocol_min = r->protocol_min;
    i->protocol_max = r->protocol_max;
    i->content_min = r->content_min;
    i->content_max = r->content_version;
    i->security_level = r->security_level;
    i->min_security_level = r->min_security_level;
    memcpy(i->release_hash, r->hash, 32);
}

int og_installed_select(const OgInstalledReleases *list, const OgNetwork *n,
                        const OgReleaseInfo *peer, uint32_t save_format,
                        const OgSecurityPolicy *policy) {
    if (!list || !n) return -1;
    for (size_t i = 0; i < list->count; i++) {
        const OgUpdateRelease *r = &list->releases[i];
        if (save_format && (save_format < r->save_read_min || save_format > r->save_read_max)) continue;
        OgReleaseInfo info;
        installed_info(&info, r);
        if (og_policy_revoked(policy, info.release_hash)) continue;
        if (peer) {
            if (og_compat_check(n, &info, peer, policy) != OG_COMPAT_OK) continue;
        } else if (policy && info.security_level < policy->min_security_level) continue;
        return (int)i;
    }
    return -1;
}

bool og_installed_activate(const char *install_dir, const OgNetwork *n, const char *id) {
    if (!install_dir || !n || !n->signed_releases || !id) return false;
    UpLock *l = up_lock(install_dir);
    if (!l) return false;
    UpState s;
    UpRelease *cur = og_calloc(1, sizeof(*cur));
    UpRelease *next = og_calloc(1, sizeof(*next));
    bool ok = cur && next && up_state_read(install_dir, &s) == 1 &&
              up_load_installed(install_dir, s.current, s.current_hash, n->release_key, cur) &&
              load_any(install_dir, id, n, next);
    if (ok && strcmp(s.current, id)) {
        ok = up_compatible(&cur->m, &next->m, true);
        if (ok) {
            og_copy(s.previous, sizeof(s.previous), s.current);
            memcpy(s.previous_hash, s.current_hash, 32);
            og_copy(s.current, sizeof(s.current), next->id);
            memcpy(s.current_hash, next->hash, 32);
            ok = up_state_write(install_dir, &s);
        }
    }
    if (cur) { up_release_free(cur); og_free(cur); }
    if (next) { up_release_free(next); og_free(next); }
    up_unlock(l);
    return ok;
}

static bool load_manifest_only(const char *root, const char *id, const OgNetwork *n, UpRelease *r) {
    memset(r, 0, sizeof(*r));
    char dir[UP_PATH], path[UP_PATH];
    if (!n->signed_releases || !up_release_path(dir, root, id, NULL) ||
        !up_join(path, sizeof(path), dir, "manifest.ogm") || up_is_link(path)) return false;
    uint8_t *data = NULL;
    size_t len = 0;
    if (!up_read(path, &data, &len, OG_UPDATE_MANIFEST_MAX)) return false;
    bool ok = up_release_decode(r, data, len, n->release_key);
    up_free(data);
    if (ok && (strcmp(r->id, id) || !manifest_network(n, &r->m))) {
        up_release_free(r);
        ok = false;
    }
    return ok;
}

bool og_installed_verify_file(const char *install_dir, const OgNetwork *n, const char *id,
                              const char *relative, const void *data, size_t len) {
    if (!install_dir || !n || !id || !relative || (!data && len)) return false;
    UpRelease *r = og_alloc(sizeof(*r));
    if (!r) return false;
    bool ok = false;
    if (load_manifest_only(install_dir, id, n, r)) {
        for (uint32_t i = 0; i < r->m.file_count; i++) {
            const OgReleaseFile *f = &r->m.files[i];
            if (strcmp(f->path, relative)) continue;
            uint8_t h[32];
            og_hash(h, data ? data : "", len);
            ok = f->kind != OG_RELEASE_RUNTIME && f->size == len && og_equal(h, f->hash, 32);
            break;
        }
        up_release_free(r);
    }
    og_free(r);
    return ok;
}

bool og_installed_same_runtime(const char *install_dir, const OgNetwork *n, const char *a, const char *b) {
    if (!install_dir || !n || !a || !b) return false;
    UpRelease *x = og_calloc(1, sizeof(*x)), *y = og_calloc(1, sizeof(*y));
    bool ok = x && y && load_manifest_only(install_dir, a, n, x) && load_manifest_only(install_dir, b, n, y) &&
              !strcmp(x->m.executable, y->m.executable);
    unsigned cx = 0, cy = 0;
    for (uint32_t i = 0; ok && i < x->m.file_count; i++) {
        const OgReleaseFile *f = &x->m.files[i];
        if (f->kind != OG_RELEASE_RUNTIME) continue;
        cx++;
        bool found = false;
        for (uint32_t j = 0; j < y->m.file_count && !found; j++) {
            const OgReleaseFile *g = &y->m.files[j];
            found = g->kind == OG_RELEASE_RUNTIME && !strcmp(f->path, g->path) &&
                    f->size == g->size && og_equal(f->hash, g->hash, 32);
        }
        ok = found;
    }
    for (uint32_t j = 0; ok && j < y->m.file_count; j++)
        if (y->m.files[j].kind == OG_RELEASE_RUNTIME) cy++;
    if (x) { up_release_free(x); og_free(x); }
    if (y) { up_release_free(y); og_free(y); }
    return ok && cx == cy;
}

/* ---------- Small sealed records ---------- */

static bool write_sealed(const char *path, OgWriter *w) {
    if (!w->ok) return false;
    uint8_t h[32];
    og_hash(h, w->data, w->len);
    og_put(w, h, 32);
    return w->ok && og_file_write_atomic(path, w->data, w->len, true);
}

static bool sealed_ok(const uint8_t *d, size_t len) {
    if (len < 36) return false;
    uint8_t h[32];
    og_hash(h, d, len - 32);
    return og_equal(h, d + len - 32, 32);
}

int og_binding_read(const char *dir, OgWorldBinding *out) {
    char path[UP_PATH];
    if (!dir || !out || !og_path(path, sizeof(path), dir, "og-network")) return -1;
    memset(out, 0, sizeof(*out));
    if (!og_file_exists(path)) return 0;
    uint8_t *d = NULL;
    size_t len = 0;
    if (!og_file_read(path, &d, &len, 256)) return -1;
    int result = -1;
    if (sealed_ok(d, len)) {
        OgReader r = og_reader(d, len - 32);
        char magic[4];
        og_get(&r, magic, 4);
        uint16_t v = og_get_u16(&r);
        og_get(&r, out->network, 32);
        out->content_version = og_get_u32(&r);
        if (og_reader_done(&r) && !memcmp(magic, "OGNB", 4) && v == 1 && out->content_version) result = 1;
    }
    og_free(d);
    return result;
}

bool og_binding_write(const char *dir, const OgWorldBinding *b) {
    char path[UP_PATH];
    if (!dir || !b || !b->content_version || !og_path(path, sizeof(path), dir, "og-network")) return false;
    OgWriter w;
    og_writer_init(&w, 256);
    og_put(&w, "OGNB", 4);
    og_put_u16(&w, 1);
    og_put(&w, b->network, 32);
    og_put_u32(&w, b->content_version);
    bool ok = write_sealed(path, &w);
    og_writer_free(&w);
    return ok;
}

OgCompatResult og_binding_claim(const char *dir, const OgNetwork *n, const OgReleaseInfo *local,
                                OgWorldBinding *out) {
    OgWorldBinding b;
    int st = og_binding_read(dir, &b);
    if (st < 0) return OG_COMPAT_MISMATCH;
    if (st == 0) {
        memcpy(b.network, n->id, 32);
        b.content_version = local->content_max;
        if (!og_binding_write(dir, &b)) return OG_COMPAT_MISMATCH;
    } else if (!og_equal(b.network, n->id, 32)) {
        return OG_COMPAT_NETWORK;
    } else if (b.content_version < local->content_min || b.content_version > local->content_max) {
        return OG_COMPAT_CONTENT;
    }
    if (out) *out = b;
    return OG_COMPAT_OK;
}

bool og_resume_write(const char *data_dir, const OgResume *r) {
    char path[UP_PATH];
    if (!data_dir || !r || !og_path(path, sizeof(path), data_dir, "resume.ogr")) return false;
    OgWriter w;
    og_writer_init(&w, 1024);
    og_put(&w, "OGRS", 4);
    og_put_str(&w, r->world);
    og_put_str(&w, r->invitation);
    og_put(&w, r->world_id, 16);
    og_put(&w, r->host_key, 32);
    og_put_u16(&w, r->port);
    og_put_u8(&w, r->hosting ? 1 : 0);
    og_put_u8(&w, r->lan ? 1 : 0);
    og_put_u8(&w, r->retry);
    og_put_u64(&w, r->expires ? r->expires : og_unix_time() + 300);
    bool ok = write_sealed(path, &w);
    og_writer_free(&w);
    return ok;
}

bool og_resume_take(const char *data_dir, OgResume *out) {
    char path[UP_PATH];
    if (!data_dir || !out || !og_path(path, sizeof(path), data_dir, "resume.ogr")) return false;
    memset(out, 0, sizeof(*out));
    if (!og_file_exists(path)) return false;
    uint8_t *d = NULL;
    size_t len = 0;
    bool read = og_file_read(path, &d, &len, 1024);
    og_file_remove(path);
    if (!read) return false;
    bool ok = false;
    if (sealed_ok(d, len)) {
        OgReader r = og_reader(d, len - 32);
        char magic[4];
        og_get(&r, magic, 4);
        og_get_str(&r, out->world, sizeof(out->world));
        og_get_str(&r, out->invitation, sizeof(out->invitation));
        og_get(&r, out->world_id, 16);
        og_get(&r, out->host_key, 32);
        out->port = og_get_u16(&r);
        out->hosting = og_get_u8(&r) != 0;
        out->lan = og_get_u8(&r) != 0;
        out->retry = og_get_u8(&r);
        out->expires = og_get_u64(&r);
        ok = og_reader_done(&r) && !memcmp(magic, "OGRS", 4) && out->retry <= 2 &&
             out->expires > og_unix_time();
    }
    og_free(d);
    if (!ok) memset(out, 0, sizeof(*out));
    return ok;
}

/* ---------- Rollback save preparation ---------- */

bool og_saves_backup(const char *world_dir, const char *label) {
    return og_persistence_backup_files(world_dir, label);
}

typedef struct {
    const char *root;
    const OgUpdateRelease *target;
    bool apply;
    bool ok;
    char *error;
    size_t cap;
} RollbackScan;

static bool rollback_cb(void *user, const char *name, bool is_dir) {
    RollbackScan *s = user;
    if (!is_dir) return true;
    char dir[UP_PATH], manifest[UP_PATH];
    if (!og_path(dir, sizeof(dir), s->root, name) || !og_path(manifest, sizeof(manifest), dir, "og-manifest-0")) {
        s->ok = false;
        return false;
    }
    bool has = og_file_exists(manifest);
    if (!has && og_path(manifest, sizeof(manifest), dir, "og-manifest-1")) has = og_file_exists(manifest);
    if (!has) return true;
    uint16_t f = og_persistence_format(dir);
    if (!f) return true; /* already unreadable stores are left untouched */
    if (f >= s->target->save_read_min && f <= s->target->save_read_max) return true;
    uint32_t to = 0;
    if (f <= OG_SAVE_READ_MAX) {
        if (OG_SAVE_VERSION >= s->target->save_read_min && OG_SAVE_VERSION <= s->target->save_read_max)
            to = OG_SAVE_VERSION;
        else if (OG_SAVE_EXTENDED >= s->target->save_read_min && OG_SAVE_EXTENDED <= s->target->save_read_max)
            to = OG_SAVE_EXTENDED;
    }
    if (!to) {
        if (s->error) snprintf(s->error, s->cap, "World %s cannot be converted for the selected release", name);
        s->ok = false;
        return false;
    }
    if (s->apply && (!og_persistence_backup_files(dir, "pre-rollback") ||
                     !og_persistence_convert(dir, (uint16_t)to))) {
        if (s->error) snprintf(s->error, s->cap, "Unable to convert world %s", name);
        s->ok = false;
        return false;
    }
    return true;
}

bool og_saves_prepare_rollback(const char *worlds_dir, const OgUpdateRelease *target,
                               char *error, size_t cap) {
    if (error && cap) error[0] = 0;
    if (!worlds_dir || !target) return false;
    if (!og_file_exists(worlds_dir)) return true;
    RollbackScan s = {worlds_dir, target, false, true, cap ? error : NULL, cap};
    if (!og_list_dir(worlds_dir, rollback_cb, &s) || !s.ok) return false;
    s.apply = true;
    return og_list_dir(worlds_dir, rollback_cb, &s) && s.ok;
}
