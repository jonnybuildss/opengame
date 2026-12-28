#include "internal.h"

void up_free(void *p) {
    if (p) og_free(p);
}

bool up_fmt(char *out, size_t cap, const char *format, ...) {
    if (!out || !cap) return false;
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(out, cap, format, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = 0;
        return false;
    }
    return true;
}

bool up_join(char *out, size_t cap, const char *a, const char *b) {
    return og_path(out, cap, a, b);
}

bool up_key_valid(const uint8_t *key) {
    return key && !og_is_zero(key, 32);
}

bool up_compiled_key(uint8_t key[32], bool *configured) {
#ifdef OG_UPDATE_PUBLIC_KEY
    const char *s = OG_UPDATE_PUBLIC_KEY;
#else
    const char *s = "";
#endif
    memset(key, 0, 32);
    *configured = s[0] != 0;
    if (!*configured) return false;
    return og_hex_decode(s, key, 32) && up_key_valid(key);
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static int icmp(const char *a, const char *b) {
    while (*a && *b) {
        char x = lower(*a++), y = lower(*b++);
        if (x != y) return (unsigned char)x - (unsigned char)y;
    }
    return (unsigned char)lower(*a) - (unsigned char)lower(*b);
}

static bool alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static bool reserved_component(const char *s, size_t n) {
    char base[16];
    size_t k = 0;
    while (k < n && s[k] != '.') k++;
    if (k >= sizeof(base)) return false;
    for (size_t i = 0; i < k; i++) base[i] = lower(s[i]);
    base[k] = 0;
    if (!strcmp(base, "con") || !strcmp(base, "prn") || !strcmp(base, "aux") ||
        !strcmp(base, "nul") || !strcmp(base, "conin") || !strcmp(base, "conout"))
        return true;
    if (k == 4 && (!memcmp(base, "com", 3) || !memcmp(base, "lpt", 3)) &&
        base[3] >= '0' && base[3] <= '9')
        return true;
    return false;
}

bool og_update_path_safe(const char *path) {
    if (!path) return false;
    size_t n = 0;
    while (n < OG_UPDATE_PATH_MAX && path[n]) n++;
    if (!n || n >= OG_UPDATE_PATH_MAX) return false;
    size_t start = 0;
    unsigned depth = 0;
    for (size_t i = 0; i <= n; i++) {
        char c = path[i];
        if (c == '/' || c == 0) {
            size_t len = i - start;
            if (!len || len > 100) return false;
            if (path[start] == '.' || path[start] == '-' || path[i - 1] == '.') return false;
            if (reserved_component(path + start, len)) return false;
            if (++depth > 12) return false;
            start = i + 1;
        } else if (!alnum(c) && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

bool up_version_valid(const char *v) {
    if (!v) return false;
    size_t n = 0;
    while (n < 32 && v[n]) n++;
    if (!n || n == 32) return false;
    unsigned parts = 0;
    size_t i = 0;
    while (i < n) {
        size_t start = i;
        uint64_t value = 0;
        while (i < n && v[i] >= '0' && v[i] <= '9') {
            value = value * 10 + (uint64_t)(v[i++] - '0');
            if (value > UINT32_MAX) return false;
        }
        if (i == start || (i - start > 1 && v[start] == '0')) return false;
        parts++;
        if (i == n) break;
        if (v[i++] != '.' || i == n) return false;
    }
    return parts == 3;
}

int up_version_cmp(const char *a, const char *b) {
    for (int p = 0; p < 3; p++) {
        uint64_t x = 0, y = 0;
        while (*a >= '0' && *a <= '9') x = x * 10 + (uint64_t)(*a++ - '0');
        while (*b >= '0' && *b <= '9') y = y * 10 + (uint64_t)(*b++ - '0');
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

bool up_platform_valid(const char *p) {
    static const char *const platforms[] = {
        "windows-x86_64", "windows-aarch64", "linux-x86_64",
        "linux-aarch64", "macos-x86_64", "macos-aarch64"
    };
    if (!p) return false;
    for (size_t i = 0; i < OG_ARRAY_LEN(platforms); i++)
        if (!strcmp(p, platforms[i])) return true;
    return false;
}

uint32_t up_chunk_count(uint64_t size) {
    return (uint32_t)((size + OG_UPDATE_CHUNK - 1) / OG_UPDATE_CHUNK);
}

size_t up_chunk_len(const OgReleaseFile *f, uint32_t index) {
    uint64_t off = (uint64_t)index * OG_UPDATE_CHUNK;
    if (off >= f->size) return 0;
    return (size_t)OG_MIN((uint64_t)OG_UPDATE_CHUNK, f->size - off);
}

static bool ends_with(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && icmp(s + a - b, suffix) == 0;
}

static bool code_name(const char *s) {
    static const char *const ext[] = {
        ".exe", ".dll", ".so", ".dylib", ".com", ".bat", ".cmd", ".ps1",
        ".sh", ".scr", ".msi", ".app", ".command", ".js", ".vbs"
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(ext); i++)
        if (ends_with(s, ext[i])) return true;
    /* Versioned shared libraries such as libgame.so.1. */
    char tmp[OG_UPDATE_PATH_MAX];
    if (!og_copy(tmp, sizeof(tmp), s)) return true;
    for (size_t i = 0; tmp[i]; i++) tmp[i] = lower(tmp[i]);
    return strstr(tmp, ".so.") != NULL || strstr(tmp, ".dylib.") != NULL;
}

static bool prefix_dir(const char *dir, const char *path) {
    size_t n = strlen(dir);
    for (size_t i = 0; i < n; i++) {
        if (!path[i] || lower(dir[i]) != lower(path[i])) return false;
    }
    return path[n] == '/';
}

static bool terminated(const char *s, size_t cap) {
    return memchr(s, 0, cap) != NULL;
}

bool up_network_valid(const char *name) {
    if (!name) return false;
    size_t n = 0;
    while (n < 48 && name[n]) {
        char c = name[n];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  (n > 0 && (c == '.' || c == '_' || c == '-'));
        if (!ok) return false;
        n++;
    }
    return n > 0 && n < 48;
}

bool up_manifest_validate(const OgReleaseManifest *m) {
    if (!m || !terminated(m->version, sizeof(m->version)) ||
        !terminated(m->platform, sizeof(m->platform)) ||
        !terminated(m->executable, sizeof(m->executable))) return false;
    if (!up_version_valid(m->version) || !up_platform_valid(m->platform) ||
        !og_update_path_safe(m->executable)) return false;
    if (!m->protocol_min || m->protocol_min > m->protocol_max ||
        !m->upgrade_protocol_min || m->upgrade_protocol_min > m->upgrade_protocol_max)
        return false;
    if (!m->content_version || !m->save_read_min ||
        m->save_read_min > m->save_read_max ||
        m->save_write < m->save_read_min || m->save_write > m->save_read_max)
        return false;
    if (m->migration != OG_MIGRATION_NONE && m->migration != OG_MIGRATION_BACKUP) return false;
    if (!terminated(m->network, sizeof(m->network))) return false;
    if (m->network[0]) {
        if (!up_network_valid(m->network) || !m->security_level || !m->min_security_level ||
            m->min_security_level > m->security_level ||
            !m->content_min || m->content_min > m->content_version ||
            m->save_write_min < m->save_read_min || m->save_write_min > m->save_write)
            return false;
    }
    if (!m->file_count || m->file_count > OG_UPDATE_MAX_FILES) return false;

    uint64_t total = 0;
    bool executable = false;
    for (uint32_t i = 0; i < m->file_count; i++) {
        const OgReleaseFile *f = &m->files[i];
        if (!terminated(f->path, sizeof(f->path)) || !og_update_path_safe(f->path)) return false;
        if (f->kind < OG_RELEASE_RUNTIME || f->kind > OG_RELEASE_DATA) return false;
        if (f->kind != OG_RELEASE_RUNTIME && code_name(f->path)) return false;
        if (f->size > OG_UPDATE_MAX_SIZE || total > OG_UPDATE_MAX_SIZE - f->size) return false;
        total += f->size;
        if (f->chunk_count != up_chunk_count(f->size) || (f->chunk_count && !f->chunks)) return false;
        if (!strcmp(f->path, m->executable)) {
            if (f->kind != OG_RELEASE_RUNTIME || f->size == 0) return false;
            executable = true;
        }
        for (uint32_t j = 0; j < i; j++) {
            const char *other = m->files[j].path;
            if (!icmp(f->path, other) || prefix_dir(f->path, other) || prefix_dir(other, f->path))
                return false;
        }
    }
    return executable && total == m->total_size;
}

void og_update_manifest_free(OgReleaseManifest *m) {
    if (!m) return;
    for (uint32_t i = 0; i < OG_UPDATE_MAX_FILES; i++) up_free(m->files[i].chunks);
    memset(m, 0, sizeof(*m));
}

void up_release_free(UpRelease *r) {
    if (!r) return;
    og_update_manifest_free(&r->m);
    up_free(r->raw);
    memset(r, 0, sizeof(*r));
}

bool og_update_manifest_sign(const OgReleaseManifest *m, const OgIdentity *key,
                             uint8_t **out, size_t *out_len) {
    if (!out || !out_len) return false;
    *out = NULL;
    *out_len = 0;
    if (!key || !up_manifest_validate(m)) return false;
    OgWriter w;
    og_writer_init(&w, OG_UPDATE_MANIFEST_MAX);
    og_put(&w, "OGREL001", 8);
    og_put_u16(&w, m->network[0] ? 2 : 1); /* format version */
    og_put_u8(&w, 1);  /* BLAKE2b-256 */
    og_put_u32(&w, OG_UPDATE_CHUNK);
    og_put_str(&w, m->version);
    og_put_str(&w, m->platform);
    og_put_str(&w, m->executable);
    og_put_u16(&w, m->protocol_min);
    og_put_u16(&w, m->protocol_max);
    og_put_u16(&w, m->upgrade_protocol_min);
    og_put_u16(&w, m->upgrade_protocol_max);
    og_put_u32(&w, m->content_version);
    og_put_u32(&w, m->save_read_min);
    og_put_u32(&w, m->save_read_max);
    og_put_u32(&w, m->save_write);
    og_put_u8(&w, m->migration);
    og_put_u8(&w, m->security_update ? 1 : 0);
    og_put_u64(&w, m->expires);
    og_put_u64(&w, m->total_size);
    og_put_u16(&w, (uint16_t)m->file_count);
    for (uint32_t i = 0; i < m->file_count; i++) {
        const OgReleaseFile *f = &m->files[i];
        og_put_str(&w, f->path);
        og_put_u8(&w, (uint8_t)f->kind);
        og_put_u64(&w, f->size);
        og_put(&w, f->hash, 32);
        og_put_u32(&w, f->chunk_count);
        og_put(&w, f->chunks, (size_t)f->chunk_count * 32);
    }
    if (m->network[0]) {
        og_put_str(&w, m->network);
        og_put_u32(&w, m->security_level);
        og_put_u32(&w, m->min_security_level);
        og_put_u32(&w, m->content_min);
        og_put_u32(&w, m->save_write_min);
    }
    uint8_t sig[64];
    if (w.ok) {
        og_sign(key, UP_DOMAIN, w.data, w.len, sig);
        og_put(&w, sig, sizeof(sig));
    }
    if (!w.ok) {
        og_writer_free(&w);
        return false;
    }
    *out = w.data;
    *out_len = w.len;
    return true;
}

bool og_update_manifest_decode(const void *data, size_t len, const uint8_t public_key[32],
                               OgReleaseManifest *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!data || len < 8 + 64 || len > OG_UPDATE_MANIFEST_MAX || !up_key_valid(public_key))
        return false;
    const uint8_t *bytes = (const uint8_t *)data;
    size_t payload = len - 64;
    /* Authenticate before interpreting any metadata. */
    if (!og_verify(public_key, UP_DOMAIN, bytes, payload, bytes + payload)) return false;

    OgReader r = og_reader(bytes, payload);
    char magic[8];
    og_get(&r, magic, 8);
    uint16_t format = og_get_u16(&r);
    uint8_t algorithm = og_get_u8(&r);
    uint32_t chunk = og_get_u32(&r);
    if (!r.ok || memcmp(magic, "OGREL001", 8) || (format != 1 && format != 2) || algorithm != 1 ||
        chunk != OG_UPDATE_CHUNK) goto fail;

    og_get_str(&r, out->version, sizeof(out->version));
    og_get_str(&r, out->platform, sizeof(out->platform));
    og_get_str(&r, out->executable, sizeof(out->executable));
    out->protocol_min = og_get_u16(&r);
    out->protocol_max = og_get_u16(&r);
    out->upgrade_protocol_min = og_get_u16(&r);
    out->upgrade_protocol_max = og_get_u16(&r);
    out->content_version = og_get_u32(&r);
    out->save_read_min = og_get_u32(&r);
    out->save_read_max = og_get_u32(&r);
    out->save_write = og_get_u32(&r);
    out->migration = og_get_u8(&r);
    uint8_t security = og_get_u8(&r);
    if (security > 1) goto fail;
    out->security_update = security != 0;
    out->expires = og_get_u64(&r);
    out->total_size = og_get_u64(&r);
    uint16_t count = og_get_u16(&r);
    if (!r.ok || !count || count > OG_UPDATE_MAX_FILES || out->total_size > OG_UPDATE_MAX_SIZE)
        goto fail;

    uint64_t total = 0;
    for (uint16_t i = 0; i < count; i++) {
        OgReleaseFile *f = &out->files[i];
        og_get_str(&r, f->path, sizeof(f->path));
        f->kind = (OgReleaseFileKind)og_get_u8(&r);
        f->size = og_get_u64(&r);
        og_get(&r, f->hash, 32);
        f->chunk_count = og_get_u32(&r);
        if (!r.ok || f->size > OG_UPDATE_MAX_SIZE || total > OG_UPDATE_MAX_SIZE - f->size ||
            f->chunk_count != up_chunk_count(f->size)) goto fail;
        total += f->size;
        size_t hash_bytes = (size_t)f->chunk_count * 32;
        if (hash_bytes > r.len - r.pos) goto fail;
        if (f->chunk_count) {
            f->chunks = og_alloc(hash_bytes);
            if (!f->chunks) goto fail;
            og_get(&r, f->chunks, hash_bytes);
        }
        out->file_count++;
    }
    if (format == 2) {
        og_get_str(&r, out->network, sizeof(out->network));
        out->security_level = og_get_u32(&r);
        out->min_security_level = og_get_u32(&r);
        out->content_min = og_get_u32(&r);
        out->save_write_min = og_get_u32(&r);
        if (!out->network[0]) goto fail;
    }
    if (!og_reader_done(&r) || !up_manifest_validate(out)) goto fail;
    return true;
fail:
    og_update_manifest_free(out);
    return false;
}

bool up_release_decode(UpRelease *r, const void *data, size_t len, const uint8_t key[32]) {
    memset(r, 0, sizeof(*r));
    if (!og_update_manifest_decode(data, len, key, &r->m)) return false;
    r->raw = og_alloc(len);
    if (!r->raw) {
        up_release_free(r);
        return false;
    }
    memcpy(r->raw, data, len);
    r->len = len;
    og_hash(r->hash, data, len);
    char hex[65];
    og_hex_encode(r->hash, 32, hex);
    hex[16] = 0;
    if (!up_fmt(r->id, sizeof(r->id), "%s-%s", r->m.version, hex)) {
        up_release_free(r);
        return false;
    }
    return true;
}

void up_baseline(OgReleaseManifest *m) {
    memset(m, 0, sizeof(*m));
    og_copy(m->version, sizeof(m->version), OG_VERSION);
    og_copy(m->platform, sizeof(m->platform), og_platform_name());
    m->protocol_min = m->upgrade_protocol_min = OG_PROTOCOL_MIN;
    m->protocol_max = m->upgrade_protocol_max = OG_PROTOCOL_MAX;
    m->content_version = OG_CONTENT_VERSION;
    m->save_read_min = 1;
    m->save_read_max = OG_SAVE_READ_MAX;
    m->save_write = OG_SAVE_VERSION;
    og_copy(m->network, sizeof(m->network), OG_NETWORK_NAME);
    m->security_level = OG_SECURITY_LEVEL;
    m->min_security_level = OG_MIN_SECURITY_LEVEL;
    m->content_min = OG_CONTENT_MIN;
    m->save_write_min = OG_SAVE_VERSION;
}

uint32_t up_security_level(const OgReleaseManifest *m) {
    return m->network[0] ? m->security_level : 1;
}
uint32_t up_content_min(const OgReleaseManifest *m) {
    return m->network[0] ? m->content_min : m->content_version;
}
uint32_t up_save_write_min(const OgReleaseManifest *m) {
    return m->network[0] ? m->save_write_min : m->save_write;
}

static bool overlap(uint16_t amin, uint16_t amax, uint16_t bmin, uint16_t bmax) {
    return amin <= bmax && bmin <= amax;
}

bool up_compatible(const OgReleaseManifest *base, const OgReleaseManifest *next, bool rollback) {
    if (strcmp(next->platform, og_platform_name())) return false;
    if (next->network[0] && strcmp(next->network, OG_NETWORK_NAME)) return false;
    if (base->network[0] && next->network[0] && strcmp(base->network, next->network)) return false;
    if (rollback) {
        /* Rollback may rewrite saves into an older format that the current
         * release can still write, preserving world progress. */
        uint32_t floor_write = up_save_write_min(base);
        if (base->save_write < next->save_read_min) return false;
        if (base->save_write > next->save_read_max && floor_write > next->save_read_max) return false;
        if (base->network[0] && up_security_level(next) < base->min_security_level) return false;
    } else if (base->save_write < next->save_read_min || base->save_write > next->save_read_max) {
        return false;
    }
    if (rollback) {
        /* The previous release declares which protocols it can communicate with.
         * Require overlap so a rollback does not silently change protocol families. */
        return overlap(base->protocol_min, base->protocol_max, next->protocol_min, next->protocol_max) ||
               overlap(base->upgrade_protocol_min, base->upgrade_protocol_max,
                       next->protocol_min, next->protocol_max);
    }
    if (next->save_write < base->save_write) return false;
    if (base->network[0] && up_security_level(next) < base->min_security_level) return false;
    if (next->save_write != base->save_write && next->migration != OG_MIGRATION_BACKUP) return false;
    return overlap(base->protocol_min, base->protocol_max,
                   next->upgrade_protocol_min, next->upgrade_protocol_max);
}