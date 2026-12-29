#include "delta.h"
#include "monocypher.h"
#include "../updates/internal.h"

#define PATH_CAP 1024
#define DEFAULT_DISK_LIMIT (256ull * 1024 * 1024)
#define JOURNAL_LIMIT (64u * 1024u * 1024u)
#define AUTO_RECORDS 128
#define AUTO_JOURNAL_BYTES (1024u * 1024u)
#define OBJECT_LIMIT (OG_WORLD_BYTES + OG_WORLD_BYTES / 8 + 256)
#define RECORD_HEADER 16

typedef struct {
    uint8_t checkpoint[32];
    uint64_t journal;
} SnapshotRef;

typedef struct {
    uint64_t generation;
    SnapshotRef current, backup;
    bool has_backup;
    uint16_t version;
} Manifest;

struct OgPersistence {
    char dir[768];
    Manifest m;
    int slot;
    OgWorld *saved;
    OgPersistenceStats stats;
    uint8_t journal_head[32];
    uint64_t journal_size;
    uint64_t next_journal;
    bool needs_repair;
    bool current_bad;
    uint16_t format;
    uint16_t loaded_format;
    bool future_checkpoint;
    bool backup_pending;
};

static bool path_of(const OgPersistence *p, char out[PATH_CAP], const char *name) {
    return og_path(out, PATH_CAP, p->dir, name);
}

static void checkpoint_name(const uint8_t hash[32], char out[96]) {
    char hex[65];
    og_hex_encode(hash, 32, hex);
    snprintf(out, 96, "og-cp-%s.bin", hex);
}

static void journal_name(uint64_t id, char out[96]) {
    snprintf(out, 96, "og-j-%016llx.log", (unsigned long long)id);
}

static bool cp_path(const OgPersistence *p, const uint8_t hash[32], char out[PATH_CAP]) {
    char n[96]; checkpoint_name(hash, n); return path_of(p, out, n);
}
static bool j_path(const OgPersistence *p, uint64_t id, char out[PATH_CAP]) {
    char n[96]; journal_name(id, n); return path_of(p, out, n);
}

static bool hex_chars(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}

enum { F_NONE, F_MANIFEST, F_CHECKPOINT, F_JOURNAL, F_DAMAGED, F_ASIDE };

#define ASIDE_PREFIX "og-conflict-"
#define ASIDE_SUFFIX ".ogworld"

static int file_kind(const char *n) {
    size_t l = strlen(n);
    if (!strcmp(n, "og-manifest-0") || !strcmp(n, "og-manifest-1")) return F_MANIFEST;
    if (l == 74 && !strncmp(n, "og-cp-", 6) && hex_chars(n + 6, 64) && !strcmp(n + 70, ".bin"))
        return F_CHECKPOINT;
    if (l == 25 && !strncmp(n, "og-j-", 5) && hex_chars(n + 5, 16) && !strcmp(n + 21, ".log"))
        return F_JOURNAL;
    if (!strcmp(n, "og-damaged.log")) return F_DAMAGED;
    if (!strcmp(n, "og-conflict.export")) return F_ASIDE; /* written up to version 0.2 */
    if (l == 30 && !strncmp(n, ASIDE_PREFIX, 12) && !strcmp(n + 22, ASIDE_SUFFIX)) {
        for (int i = 12; i < 22; i++)
            if (n[i] < '0' || n[i] > '9') return F_NONE;
        return F_ASIDE;
    }
    return F_NONE;
}

static void set_status(OgPersistence *p, const char *s) {
    og_copy(p->stats.status, sizeof(p->stats.status), s);
}

typedef struct {
    OgPersistence *p;
    uint64_t bytes;
    uint64_t checkpoints;
    uint64_t max_journal;
    unsigned files;
    bool remove_unused;
    bool remove_all;
    bool ok;
    char (*names)[96];
    size_t count, cap;
} Scan;

static bool referenced(const Manifest *m, const char *name) {
    char n[96];
    checkpoint_name(m->current.checkpoint, n);
    if (!strcmp(n, name)) return true;
    journal_name(m->current.journal, n);
    if (!strcmp(n, name)) return true;
    if (m->has_backup) {
        checkpoint_name(m->backup.checkpoint, n);
        if (!strcmp(n, name)) return true;
        journal_name(m->backup.journal, n);
        if (!strcmp(n, name)) return true;
    }
    return false;
}

static bool scan_cb(void *user, const char *name, bool is_dir) {
    Scan *s = (Scan *)user;
    if (is_dir) return true;
    int k = file_kind(name);
    if (!k) return true;
    char path[PATH_CAP];
    uint64_t size = 0;
    if (!path_of(s->p, path, name)) { s->ok = false; return false; }
    if (og_file_size(path, &size)) s->bytes += size;
    s->files++;
    if (k == F_CHECKPOINT) s->checkpoints++;
    if (k == F_JOURNAL) {
        uint64_t id = 0;
        for (int i = 5; i < 21; i++) {
            char c = name[i];
            id = (id << 4) | (uint64_t)(c <= '9' ? c - '0' : c - 'a' + 10);
        }
        if (id > s->max_journal) s->max_journal = id;
    }
    bool remove = s->remove_all ||
        (s->remove_unused && (k == F_CHECKPOINT || k == F_JOURNAL) && !referenced(&s->p->m, name));
    if (remove) {
        if (s->count == s->cap) {
            size_t cap = s->cap ? s->cap * 2 : 16;
            if (cap > 65536) { s->ok = false; return false; }
            void *q = og_realloc(s->names, cap * 96);
            if (!q) { s->ok = false; return false; }
            s->names = (char (*)[96])q;
            s->cap = cap;
        }
        og_copy(s->names[s->count++], 96, name);
    }
    return true;
}

static bool scan(OgPersistence *p, Scan *s, bool unused, bool all) {
    memset(s, 0, sizeof(*s));
    s->p = p; s->ok = true; s->remove_unused = unused; s->remove_all = all;
    if (!og_list_dir(p->dir, scan_cb, s)) s->ok = false;
    return s->ok;
}

static void refresh(OgPersistence *p) {
    Scan s;
    if (scan(p, &s, false, false)) {
        p->stats.disk_bytes = s.bytes;
        p->stats.checkpoints = s.checkpoints;
    }
    og_free(s.names);
}

static bool cleanup(OgPersistence *p, bool all) {
    Scan s;
    bool ok = scan(p, &s, !all, all);
    for (size_t i = 0; i < s.count; i++) {
        char path[PATH_CAP];
        if (!path_of(p, path, s.names[i]) || !og_file_remove(path)) ok = false;
    }
    og_free(s.names);
    refresh(p);
    return ok;
}

/* ---------- Versions that were set aside ---------- */

/* Several conflicts in a row usually have one cause, and the first of them replaced
 * the version that matters. So copies of the last days stay, and further ones
 * replace each other. */
#define ASIDE_COUNT 8
#define ASIDE_SECONDS (3u * 24u * 60u * 60u)

typedef struct {
    const OgPersistence *p;
    uint64_t bytes, oldest, newest;
    char oldest_name[96], newest_name[96];
    unsigned count;
} Aside;

static bool aside_cb(void *user, const char *name, bool is_dir) {
    Aside *a = user;
    char path[PATH_CAP];
    if (is_dir || file_kind(name) != F_ASIDE || !path_of(a->p, path, name)) return true;
    uint64_t time = 0, size = 0;
    for (const char *c = name + 12; *c >= '0' && *c <= '9'; c++) time = time * 10 + (uint64_t)(*c - '0');
    if (og_file_size(path, &size)) a->bytes += size;
    if (!a->count || time < a->oldest) {
        a->oldest = time;
        og_copy(a->oldest_name, sizeof(a->oldest_name), name);
    }
    if (!a->count || time > a->newest) {
        a->newest = time;
        og_copy(a->newest_name, sizeof(a->newest_name), name);
    }
    a->count++;
    return true;
}

static bool list_aside(const OgPersistence *p, Aside *a) {
    memset(a, 0, sizeof(*a));
    a->p = p;
    return og_list_dir(p->dir, aside_cb, a);
}

static bool drop_aside(const OgPersistence *p, const Aside *a) {
    char path[PATH_CAP];
    bool old = a->oldest + ASIDE_SECONDS < og_unix_time();
    return a->count && path_of(p, path, old ? a->oldest_name : a->newest_name) && og_file_remove(path);
}

static bool fits_cached(OgPersistence *p, uint64_t additional) {
    if (p->stats.disk_bytes <= p->stats.disk_limit &&
        additional <= p->stats.disk_limit - p->stats.disk_bytes) return true;
    set_status(p, "World storage limit reached");
    return false;
}

static bool fits(OgPersistence *p, uint64_t additional) {
    refresh(p);
    return fits_cached(p, additional);
}

/* The world itself is more important than the copies. */
static bool fits_without_copies(OgPersistence *p, uint64_t additional) {
    Aside a;
    while (!fits(p, additional))
        if (!list_aside(p, &a) || !drop_aside(p, &a)) return false;
    return true;
}

static void seal(OgWriter *w) {
    uint8_t h[32];
    og_hash(h, w->data, w->len);
    og_put(w, h, 32);
}

static bool unseal(const uint8_t *data, size_t len) {
    if (len < 32) return false;
    uint8_t h[32];
    og_hash(h, data, len - 32);
    return og_equal(h, data + len - 32, 32);
}

static bool pack_format(const OgWorld *world, const char magic[4], OgWriter *out, uint16_t format) {
    if (!og_world_validate(world)) return false;
    OgWriter raw;
    og_writer_init(&raw, OG_WORLD_BYTES);
    if (!og_world_encode_format(world, &raw, format)) { og_writer_free(&raw); return false; }
    uint8_t *compressed = NULL;
    size_t clen = 0;
    if (!og_compress(raw.data, raw.len, &compressed, &clen)) {
        og_writer_free(&raw); return false;
    }
    bool use = clen < raw.len;
    uint8_t hash[32];
    og_hash(hash, raw.data, raw.len);
    og_put(out, magic, 4);
    og_put_u16(out, 2);
    og_put_u8(out, use ? 1 : 0);
    og_put_u32(out, (uint32_t)raw.len);
    og_put_u32(out, (uint32_t)(use ? clen : raw.len));
    og_put(out, hash, 32);
    og_put(out, use ? compressed : raw.data, use ? clen : raw.len);
    og_free(compressed);
    og_writer_free(&raw);
    return out->ok;
}

static bool pack(const OgWorld *world, const char magic[4], OgWriter *out) {
    return pack_format(world, magic, out, og_world_save_format(world));
}

static uint16_t read_version(const uint8_t *data, size_t len, const char magic[4]) {
    if (len < 6 || memcmp(data, magic, 4)) return 0;
    return (uint16_t)(data[4] | ((uint16_t)data[5] << 8));
}

static bool unpack_info(OgWorld *out, const char magic[4], const uint8_t *data, size_t len,
                        bool *legacy, uint16_t *format, bool *future) {
    uint16_t version = read_version(data, len, magic);
    if (future) *future = version > 2;
    if (version != 1 && version != 2) return false;
    OgReader r = og_reader(data, len);
    r.pos = 6;
    uint8_t codec = 0;
    if (version == 2) codec = og_get_u8(&r);
    uint32_t raw_len = og_get_u32(&r);
    uint32_t stored = version == 2 ? og_get_u32(&r) : raw_len;
    uint8_t hash[32], actual[32];
    og_get(&r, hash, 32);
    if (!r.ok || codec > 1 || raw_len == 0 || raw_len > OG_WORLD_BYTES ||
        stored != len - r.pos) return false;
    const uint8_t *raw = data + r.pos;
    uint8_t *decoded = NULL;
    if (codec == 1) {
        if (!og_decompress(raw, stored, raw_len, &decoded)) return false;
        raw = decoded;
    } else if (stored != raw_len) return false;
    og_hash(actual, raw, raw_len);
    bool intact = og_equal(hash, actual, 32);
    uint16_t wv = raw_len >= 6 ? (uint16_t)(raw[4] | ((uint16_t)raw[5] << 8)) : 0;
    if (format && intact) *format = wv;
    bool ok = intact && out && og_world_decode(out, raw, raw_len);
    if (intact && !ok && future) *future = og_world_is_future(raw, raw_len);
    if (ok && legacy) *legacy = version == 1 || wv < OG_SAVE_VERSION;
    og_free(decoded);
    return ok;
}

static bool unpack(OgWorld *out, const char magic[4], const uint8_t *data, size_t len, bool *legacy) {
    return unpack_info(out, magic, data, len, legacy, NULL, NULL);
}

static void put_ref(OgWriter *w, const SnapshotRef *r) {
    og_put(w, r->checkpoint, 32);
    og_put_u64(w, r->journal);
}
static void get_ref(OgReader *r, SnapshotRef *s) {
    og_get(r, s->checkpoint, 32);
    s->journal = og_get_u64(r);
}

static void encode_manifest(const Manifest *m, OgWriter *w) {
    og_put(w, "OGMF", 4);
    og_put_u16(w, 2);
    og_put_u64(w, m->generation);
    put_ref(w, &m->current);
    og_put_u8(w, m->has_backup ? 1 : 0);
    put_ref(w, &m->backup);
    seal(w);
}

/* 0 = missing, 1 = valid, -1 = corrupt, -2 = future version */
static int read_manifest(OgPersistence *p, int slot, Manifest *m) {
    char path[PATH_CAP];
    path_of(p, path, slot ? "og-manifest-1" : "og-manifest-0");
    if (!og_file_exists(path)) return 0;
    uint8_t *data = NULL; size_t len = 0;
    if (!og_file_read(path, &data, &len, 1024)) return -1;
    uint16_t v = read_version(data, len, "OGMF");
    int result = -1;
    /* Every version ends with a checksum. Without a matching one, a high version
     * number is damage and not the work of a newer game. */
    bool sealed = unseal(data, len);
    if (v > 2 && sealed) result = -2;
    else if ((v == 1 || v == 2) && sealed) {
        OgReader r = og_reader(data, len - 32);
        r.pos = 6;
        memset(m, 0, sizeof(*m));
        m->version = v;
        m->generation = og_get_u64(&r);
        get_ref(&r, &m->current);
        m->has_backup = og_get_bool(&r);
        get_ref(&r, &m->backup);
        if (og_reader_done(&r)) result = 1;
    }
    og_free(data);
    return result;
}

static bool write_manifest(OgPersistence *p, const Manifest *m) {
    OgWriter w;
    og_writer_init(&w, 256);
    encode_manifest(m, &w);
    int slot = p->slot == 0 ? 1 : 0;
    char path[PATH_CAP];
    path_of(p, path, slot ? "og-manifest-1" : "og-manifest-0");
    bool ok = w.ok && og_file_write_atomic(path, w.data, w.len, true);
    og_writer_free(&w);
    if (ok) {
        p->slot = slot;
        p->m = *m;
        p->m.version = 2;
    }
    return ok;
}

static void journal_header(const SnapshotRef *ref, OgWriter *w) {
    og_put(w, "OGJL", 4);
    og_put_u16(w, 2);
    og_put_u64(w, ref->journal);
    og_put(w, ref->checkpoint, 32);
    seal(w);
}

static void record_hash(uint8_t out[32], const uint8_t previous[32], const uint8_t *data, size_t len) {
    crypto_blake2b_ctx c;
    crypto_blake2b_init(&c, 32);
    crypto_blake2b_update(&c, previous, 32);
    crypto_blake2b_update(&c, data, len);
    crypto_blake2b_final(&c, out);
}

typedef struct {
    uint8_t head[32];
    uint64_t size, records;
    bool damaged;
    bool legacy;
    bool future;
} JournalState;

static bool load_checkpoint(OgPersistence *p, const uint8_t hash[32], OgWorld *out, bool *legacy) {
    char path[PATH_CAP];
    uint8_t *data = NULL; size_t len = 0;
    if (!cp_path(p, hash, path) || !og_file_read(path, &data, &len, OBJECT_LIMIT)) return false;
    uint8_t actual[32];
    og_hash(actual, data, len);
    p->future_checkpoint = false;
    bool ok = og_equal(actual, hash, 32) &&
              unpack_info(out, "OGCP", data, len, legacy, &p->loaded_format, &p->future_checkpoint);
    og_free(data);
    return ok;
}

static bool load_snapshot(OgPersistence *p, const SnapshotRef *ref, OgWorld *out, JournalState *js) {
    memset(js, 0, sizeof(*js));
    p->future_checkpoint = false;
    if (!load_checkpoint(p, ref->checkpoint, out, &js->legacy)) {
        js->future = p->future_checkpoint;
        return false;
    }
    char path[PATH_CAP];
    j_path(p, ref->journal, path);

    OgWriter expected;
    og_writer_init(&expected, 128);
    journal_header(ref, &expected);
    if (!expected.ok) { og_writer_free(&expected); return false; }
    og_hash(js->head, expected.data, expected.len);

    uint8_t *data = NULL; size_t len = 0;
    if (!og_file_read(path, &data, &len, JOURNAL_LIMIT)) {
        og_writer_free(&expected);
        js->damaged = true;
        return true;
    }
    uint16_t version = read_version(data, len, "OGJL");
    bool sealed = len >= expected.len && unseal(data, expected.len);
    if (version > 2 && sealed) {
        js->future = true;
        og_free(data); og_writer_free(&expected);
        return false;
    }
    if (len < expected.len || memcmp(data, expected.data, expected.len)) {
        /* Legacy journal headers differ only by version and checksum. */
        bool legacy_ok = false;
        if (version == 1 && sealed) {
            OgReader h = og_reader(data, expected.len - 32);
            h.pos = 6;
            uint64_t id = og_get_u64(&h);
            uint8_t cp[32]; og_get(&h, cp, 32);
            legacy_ok = id == ref->journal && !memcmp(cp, ref->checkpoint, 32);
        }
        if (legacy_ok) {
            js->legacy = true;
            og_hash(js->head, data, expected.len);
        } else {
            /* Only the header is damaged if the records still continue the chain
             * that starts with the expected header. */
            js->damaged = true;
            if (len < expected.len) {
                og_free(data); og_writer_free(&expected);
                return true;
            }
        }
    }
    size_t pos = expected.len;
    og_writer_free(&expected);

    while (pos < len) {
        if (len - pos < RECORD_HEADER + 32) { js->damaged = true; break; }
        OgReader r = og_reader(data + pos, len - pos);
        char magic[4]; og_get(&r, magic, 4);
        uint32_t n = og_get_u32(&r);
        uint64_t index = og_get_u64(&r);
        if (memcmp(magic, "OGRC", 4) || n > OG_DELTA_BYTES || index != js->records + 1 ||
            (size_t)n + RECORD_HEADER + 32 > len - pos) {
            js->damaged = true; break;
        }
        uint8_t h[32];
        record_hash(h, js->head, data + pos, RECORD_HEADER + n);
        if (!og_equal(h, data + pos + RECORD_HEADER + n, 32)) { js->damaged = true; break; }
        if (n && data[pos + RECORD_HEADER] > 3) {
            js->future = true;
            og_free(data);
            return false;
        }
        if (!og_delta_apply(out, data + pos + RECORD_HEADER, n)) { js->damaged = true; break; }
        memcpy(js->head, h, 32);
        js->records++;
        pos += RECORD_HEADER + (size_t)n + 32;
    }
    js->size = pos;
    og_free(data);
    return true;
}

static bool store_checkpoint(OgPersistence *p, const OgWriter *packed,
                             uint8_t hash[32], bool *created) {
    og_hash(hash, packed->data, packed->len);
    char path[PATH_CAP];
    *created = false;
    if (!cp_path(p, hash, path)) return false;
    if (og_file_exists(path)) {
        uint8_t *data = NULL; size_t len = 0;
        bool same = false;
        if (og_file_read(path, &data, &len, OBJECT_LIMIT))
            same = len == packed->len && !memcmp(data, packed->data, len);
        og_free(data);
        if (same) return true;
    }
    if (!og_file_write_atomic(path, packed->data, packed->len, true)) return false;
    *created = true;
    return true;
}

enum { CP_NORMAL, CP_REPAIR, CP_RESTORE, CP_CONVERT };

static bool checkpoint_impl(OgPersistence *p, const OgWorld *world, int mode) {
    double start = og_time();
    if (!p || !world || !og_world_validate(world)) return false;
    if (p->backup_pending) {
        if (!og_persistence_backup_files(p->dir, "pre-migration")) {
            set_status(p, "Migration backup could not be written");
            return false;
        }
        p->backup_pending = false;
    }
    if (p->saved && p->m.generation && memcmp(p->saved->id, world->id, 16)) {
        set_status(p, "Cannot save a different world into this store");
        return false;
    }

    OgWriter packed, journal;
    og_writer_init(&packed, OBJECT_LIMIT);
    og_writer_init(&journal, 128);
    bool ok = false;
    uint16_t format = p->format;
    if (mode != CP_CONVERT && og_world_save_format(world) == OG_SAVE_EXTENDED)
        format = OG_SAVE_EXTENDED;
    if (!pack_format(world, "OGCP", &packed, format)) goto done;

    uint8_t hash[32];
    og_hash(hash, packed.data, packed.len);

    if (mode == CP_NORMAL && p->m.generation && !p->needs_repair &&
        !memcmp(hash, p->m.current.checkpoint, 32) && p->stats.journal_records == 0) {
        ok = true;
        goto done;
    }

    Manifest next;
    memset(&next, 0, sizeof(next));
    next.generation = p->m.generation + 1;
    memcpy(next.current.checkpoint, hash, 32);
    next.current.journal = ++p->next_journal;

    if (p->m.generation && mode != CP_CONVERT) {
        if (mode == CP_NORMAL && !p->current_bad) {
            next.backup = p->m.current;
            next.has_backup = true;
        } else if (mode == CP_RESTORE) {
            /* Keep the state being replaced only if it is readable. */
            OgWorld *tmp = og_world_new();
            JournalState js;
            if (tmp && !p->current_bad && load_snapshot(p, &p->m.current, tmp, &js) && !js.damaged) {
                next.backup = p->m.current;
                next.has_backup = true;
            } else if (p->m.has_backup) {
                next.backup = p->m.backup;
                next.has_backup = true;
            }
            og_world_delete(tmp);
        } else if (p->m.has_backup) {
            next.backup = p->m.backup;
            next.has_backup = true;
        }
    }

    journal_header(&next.current, &journal);
    if (!journal.ok) goto done;

    char cpath[PATH_CAP], jpath[PATH_CAP];
    if (!cp_path(p, hash, cpath) || !j_path(p, next.current.journal, jpath)) goto done;
    uint64_t needed = (og_file_exists(cpath) ? 0 : packed.len) + journal.len + 160;

    if (!fits(p, needed)) {
        cleanup(p, false);
        if (!fits_without_copies(p, needed)) {
            /* Under storage pressure, discard only the older backup if the current
             * state is healthy. The new checkpoint still needs to be written before
             * the current state can be replaced. */
            if (p->m.has_backup && !p->current_bad && mode == CP_NORMAL) {
                Manifest reduced = p->m;
                reduced.generation++;
                reduced.has_backup = false;
                memset(&reduced.backup, 0, sizeof(reduced.backup));
                if (fits_cached(p, 160) && write_manifest(p, &reduced)) {
                    cleanup(p, false);
                    next.generation = p->m.generation + 1;
                    next.has_backup = false;
                    memset(&next.backup, 0, sizeof(next.backup));
                }
            }
            if (!fits_cached(p, needed)) goto done;
        }
    }

    bool created = false;
    if (!store_checkpoint(p, &packed, hash, &created)) {
        set_status(p, "Failed to write world checkpoint");
        goto done;
    }
    if (!og_file_write_atomic(jpath, journal.data, journal.len, true)) {
        set_status(p, "Failed to create world journal");
        {
            char name[96]; checkpoint_name(hash, name);
            if (created && !referenced(&p->m, name)) og_file_remove(cpath);
        }
        goto done;
    }
    if (!write_manifest(p, &next)) {
        set_status(p, "Failed to commit world manifest");
        /* Determine whether the manifest actually reached disk before deleting. */
        Manifest check;
        bool committed = false;
        for (int i = 0; i < 2; i++) {
            if (read_manifest(p, i, &check) == 1 && check.generation == next.generation &&
                check.current.journal == next.current.journal) {
                committed = true;
                p->m = check;
                p->slot = i;
            }
        }
        if (!committed) {
            og_file_remove(jpath);
            if (created) og_file_remove(cpath);
            goto done;
        }
    }

    og_world_copy(p->saved, world);
    og_hash(p->journal_head, journal.data, journal.len);
    p->journal_size = journal.len;
    p->stats.journal_records = 0;
    p->needs_repair = false;
    p->current_bad = false;
    cleanup(p, false);
    set_status(p, p->stats.recovered ? "World recovered and saved" : "World checkpoint saved");
    ok = true;

done:
    og_writer_free(&packed);
    og_writer_free(&journal);
    if (!ok) refresh(p);
    p->stats.last_save_ms = (og_time() - start) * 1000.0;
    return ok;
}


static OgPersistence *allocate_store(const char *directory, uint64_t disk_limit) {
    if (!directory || !directory[0]) return NULL;
    OgPersistence *p = (OgPersistence *)og_calloc(1, sizeof(*p));
    if (!p) return NULL;
    if (!og_copy(p->dir, sizeof(p->dir), directory)) { og_free(p); return NULL; }
    p->saved = og_world_new();
    if (!p->saved) { og_free(p); return NULL; }
    p->slot = -1;
    p->format = OG_SAVE_VERSION;
    p->stats.disk_limit = disk_limit ? disk_limit : DEFAULT_DISK_LIMIT;
    return p;
}

static void free_store(OgPersistence *p) {
    if (!p) return;
    og_world_delete(p->saved);
    og_free(p);
}

OgPersistence *og_persistence_create(const char *directory, const OgWorld *world, uint64_t disk_limit) {
    if (!world || !og_world_validate(world)) return NULL;
    OgPersistence *p = allocate_store(directory, disk_limit);
    if (!p) return NULL;
    if (!og_mkdirs(directory)) { free_store(p); return NULL; }
    Scan s;
    bool listed = scan(p, &s, false, false);
    unsigned files = s.files;
    og_free(s.names);
    if (!listed || files) { free_store(p); return NULL; }
    if (!checkpoint_impl(p, world, CP_NORMAL)) { free_store(p); return NULL; }
    return p;
}

typedef struct {
    OgPersistence *p;
    OgWorld *best;
    SnapshotRef ref;
    bool found;
    bool future;
    unsigned examined;
} OrphanScan;

static bool orphan_cb(void *user, const char *name, bool is_dir) {
    OrphanScan *s = (OrphanScan *)user;
    if (is_dir || file_kind(name) != F_CHECKPOINT) return true;
    if (++s->examined > 1024) return false;
    char hex[65];
    memcpy(hex, name + 6, 64); hex[64] = 0;
    uint8_t hash[32];
    if (!og_hex_decode(hex, hash, 32)) return false;
    OgWorld *w = og_world_new();
    if (!w) return false;
    bool legacy = false;
    if (load_checkpoint(s->p, hash, w, &legacy)) {
        if (!s->found || w->epoch > s->best->epoch ||
            (w->epoch == s->best->epoch && w->sequence > s->best->sequence)) {
            og_world_copy(s->best, w);
            memcpy(s->ref.checkpoint, hash, 32);
            s->found = true;
        }
    } else if (s->p->future_checkpoint) {
        s->future = true;
    }
    og_world_delete(w);
    return true;
}

static void preserve_damaged_journal(OgPersistence *p, const SnapshotRef *ref) {
    char from[PATH_CAP], to[PATH_CAP];
    j_path(p, ref->journal, from);
    path_of(p, to, "og-damaged.log");
    uint64_t size = 0;
    if (!og_file_size(from, &size) || size == 0) return;
    uint8_t *data = NULL; size_t len = 0;
    if (og_file_read(from, &data, &len, JOURNAL_LIMIT)) {
        uint64_t old = 0;
        og_file_size(to, &old);
        if (fits(p, len)) og_file_write_atomic(to, data, len, true);
        og_free(data);
    }
}

OgPersistence *og_persistence_open(const char *directory, OgWorld *out, uint64_t disk_limit) {
    if (!out || !out->edits) return NULL;
    double start = og_time();
    OgPersistence *p = allocate_store(directory, disk_limit);
    if (!p) return NULL;

    Manifest manifests[2];
    int state[2];
    memset(manifests, 0, sizeof(manifests));
    for (int i = 0; i < 2; i++) {
        state[i] = read_manifest(p, i, &manifests[i]);
        if (state[i] == -2) { free_store(p); return NULL; }
    }

    Scan s;
    if (scan(p, &s, false, false)) p->next_journal = s.max_journal;
    og_free(s.names);

    int order[2] = {0, 1};
    if (state[1] == 1 && (state[0] != 1 || manifests[1].generation > manifests[0].generation)) {
        order[0] = 1; order[1] = 0;
    }

    OgWorld *loaded = og_world_new();
    if (!loaded) { free_store(p); return NULL; }
    JournalState js;
    memset(&js, 0, sizeof(js));
    bool found = false, recovered = false, used_backup = false;
    SnapshotRef chosen;
    memset(&chosen, 0, sizeof(chosen));
    uint16_t chosen_format = OG_SAVE_VERSION;

    for (int k = 0; k < 2 && !found; k++) {
        int slot = order[k];
        if (state[slot] != 1) continue;
        for (int b = 0; b < 2 && !found; b++) {
            if (b == 1 && !manifests[slot].has_backup) continue;
            const SnapshotRef *ref = b ? &manifests[slot].backup : &manifests[slot].current;
            if (load_snapshot(p, ref, loaded, &js)) {
                found = true;
                chosen = *ref;
                chosen_format = p->loaded_format;
                p->m = manifests[slot];
                p->slot = slot;
                used_backup = b == 1;
                recovered = k > 0 || b > 0 || js.damaged;
                if (state[order[0]] == -1) recovered = true;
            } else if (js.future) {
                og_world_delete(loaded); free_store(p); return NULL;
            }
        }
    }

    if (!found) {
        OrphanScan o;
        memset(&o, 0, sizeof(o));
        o.p = p; o.best = loaded;
        og_list_dir(p->dir, orphan_cb, &o);
        if (!o.found || o.future) {
            og_world_delete(loaded); free_store(p); return NULL;
        }
        found = true;
        recovered = true;
        chosen = o.ref;
        memset(&js, 0, sizeof(js));
        js.damaged = true;
        /* Establish a generation so the recovery checkpoint can retain this object. */
        p->m.generation = 1;
        p->m.current = chosen;
    }

    if (chosen_format == OG_SAVE_EXTENDED || og_world_save_format(loaded) == OG_SAVE_EXTENDED)
        p->format = OG_SAVE_EXTENDED;
    og_world_copy(p->saved, loaded);
    memcpy(p->journal_head, js.head, 32);
    p->journal_size = js.size;
    p->stats.journal_records = js.records;
    p->stats.recovered = recovered;

    if (used_backup) {
        p->current_bad = true;
        /* Make the recovered backup the active reference for repair. */
        p->m.current = chosen;
    }

    if (recovered || js.legacy || p->m.version == 1) {
        if (js.damaged && chosen.journal) preserve_damaged_journal(p, &chosen);
        if (!recovered && (js.legacy || p->m.version == 1) &&
            !og_persistence_backup_files(p->dir, "pre-migration")) {
            /* Keep the original files untouched if a backup cannot be made. */
            p->needs_repair = true;
            p->backup_pending = true;
            set_status(p, "World loaded; migration backup could not be written");
            goto loaded_done;
        }
        p->needs_repair = true;
        if (used_backup) {
            /* The original current checkpoint is unusable; retain the recovered one. */
            p->m.backup = chosen;
            p->m.has_backup = true;
        }
        if (!checkpoint_impl(p, loaded, CP_REPAIR)) {
            set_status(p, "World recovered in memory; repair could not be written");
        } else {
            set_status(p, recovered ? "World recovered from backup or valid journal prefix" :
                                      "World save migrated to current format");
        }
    } else {
        /* Remove files left by a checkpoint interrupted before its manifest commit. */
        cleanup(p, false);
        set_status(p, "World loaded");
    }

loaded_done:
    og_world_copy(out, p->saved);
    out->revision++;
    og_world_delete(loaded);
    refresh(p);
    p->stats.last_load_ms = (og_time() - start) * 1000.0;
    return p;
}

bool og_persistence_record(OgPersistence *p, const OgWorld *world) {
    if (!p || !world) return false;
    double start = og_time();
    if (memcmp(p->saved->id, world->id, 16)) {
        set_status(p, "Cannot save a different world into this store");
        return false;
    }
    if (p->needs_repair) return checkpoint_impl(p, world, CP_REPAIR);

    OgWriter delta;
    og_writer_init(&delta, OG_DELTA_BYTES);
    bool changed = false;
    if (!og_delta_encode(p->saved, world, &delta, &changed)) {
        og_writer_free(&delta);
        set_status(p, "Failed to encode world changes");
        return false;
    }
    if (!changed) { og_writer_free(&delta); return true; }

    if (p->stats.journal_records >= AUTO_RECORDS ||
        p->journal_size + delta.len > AUTO_JOURNAL_BYTES) {
        if (checkpoint_impl(p, world, CP_NORMAL)) {
            og_writer_free(&delta);
            return true;
        }
        /* A checkpoint needs temporary space; try an incremental append instead. */
    }

    OgWriter rec;
    og_writer_init(&rec, OG_DELTA_BYTES + 64);
    og_put(&rec, "OGRC", 4);
    og_put_u32(&rec, (uint32_t)delta.len);
    og_put_u64(&rec, p->stats.journal_records + 1);
    og_put(&rec, delta.data, delta.len);
    uint8_t h[32];
    bool ok = rec.ok;
    if (ok) {
        record_hash(h, p->journal_head, rec.data, rec.len);
        og_put(&rec, h, 32);
        ok = rec.ok;
    }

    /* Validate the delta before making it durable. */
    OgWorld *check = NULL;
    if (ok) {
        check = og_world_new();
        ok = check && og_world_copy(check, p->saved) && og_delta_apply(check, delta.data, delta.len);
        if (!ok) set_status(p, "World changes failed validation");
    }

    if (ok && !fits(p, rec.len)) {
        /* Compaction may reclaim space, but only if the resulting checkpoint fits. */
        ok = false;
        if (checkpoint_impl(p, world, CP_NORMAL)) {
            og_world_delete(check);
            og_writer_free(&rec);
            og_writer_free(&delta);
            return true;
        }
        set_status(p, "World storage limit reached");
    }

    if (ok) {
        char path[PATH_CAP];
        j_path(p, p->m.current.journal, path);
        OgFile *f = og_file_open(path, "ab");
        ok = f != NULL;
        if (f) {
            ok = og_file_fwrite(f, rec.data, rec.len) && og_file_sync(f);
            if (!og_file_close(f)) ok = false;
        }
        if (ok) {
            og_world_copy(p->saved, check);
            memcpy(p->journal_head, h, 32);
            p->journal_size += rec.len;
            p->stats.journal_records++;
            set_status(p, "World changes recorded");
        } else {
            if (!og_file_truncate(path, p->journal_size)) p->needs_repair = true;
            set_status(p, "Failed to write world journal");
        }
    }

    og_world_delete(check);
    og_writer_free(&rec);
    og_writer_free(&delta);
    refresh(p);
    p->stats.last_save_ms = (og_time() - start) * 1000.0;
    return ok;
}

bool og_persistence_checkpoint(OgPersistence *p, const OgWorld *world) {
    if (!p || !world) return false;
    return checkpoint_impl(p, world, p->needs_repair ? CP_REPAIR : CP_NORMAL);
}

bool og_persistence_restore_backup(OgPersistence *p, OgWorld *out) {
    if (!p || !out || !out->edits) return false;
    double start = og_time();
    if (!p->m.has_backup) {
        set_status(p, "No backup checkpoint is available");
        return false;
    }
    OgWorld *w = og_world_new();
    if (!w) return false;
    JournalState js;
    bool ok = load_snapshot(p, &p->m.backup, w, &js);
    if (ok) ok = checkpoint_impl(p, w, CP_RESTORE);
    if (ok) {
        og_world_copy(out, w);
        out->revision++;
        p->stats.recovered = js.damaged;
        set_status(p, "Backup checkpoint restored");
    } else {
        set_status(p, "Failed to restore backup checkpoint");
    }
    og_world_delete(w);
    p->stats.last_load_ms = (og_time() - start) * 1000.0;
    return ok;
}

void og_persistence_close(OgPersistence *p) {
    free_store(p);
}

void og_persistence_stats(const OgPersistence *p, OgPersistenceStats *out) {
    if (!out) return;
    if (!p) { memset(out, 0, sizeof(*out)); return; }
    *out = p->stats;
}

void og_persistence_set_limit(OgPersistence *p, uint64_t disk_limit) {
    if (!p) return;
    p->stats.disk_limit = disk_limit ? disk_limit : DEFAULT_DISK_LIMIT;
    cleanup(p, false);
    if (p->stats.disk_bytes > p->stats.disk_limit)
        set_status(p, "World storage exceeds the new limit; further writes may fail");
}

bool og_world_export(const OgWorld *world, const char *path) {
    if (!world || !path) return false;
    OgWriter w;
    og_writer_init(&w, OBJECT_LIMIT);
    bool ok = pack(world, "OGEX", &w) && og_file_write_atomic(path, w.data, w.len, true);
    og_writer_free(&w);
    return ok;
}

bool og_persistence_set_aside(OgPersistence *p, const OgWorld *world) {
    if (!p || !world) return false;
    uint64_t room = p->stats.disk_limit / 4;
    OgWriter w;
    og_writer_init(&w, OBJECT_LIMIT);
    bool ok = pack(world, "OGEX", &w) && w.len <= room;
    Aside a;
    while (ok && (ok = list_aside(p, &a)) && (a.count >= ASIDE_COUNT || a.bytes + w.len > room))
        ok = drop_aside(p, &a);

    char name[96], path[PATH_CAP];
    uint64_t time = og_unix_time() % 10000000000u;
    do {
        snprintf(name, sizeof(name), ASIDE_PREFIX "%010llu" ASIDE_SUFFIX, (unsigned long long)time++);
        ok = ok && path_of(p, path, name);
    } while (ok && og_file_exists(path));
    ok = ok && og_file_write_atomic(path, w.data, w.len, true);
    og_writer_free(&w);
    refresh(p);
    return ok;
}

bool og_world_import(OgWorld *out, const char *path) {
    if (!out || !out->edits || !path) return false;
    uint8_t *data = NULL; size_t len = 0;
    if (!og_file_read(path, &data, &len, OBJECT_LIMIT)) return false;
    bool ok = unpack(out, "OGEX", data, len, NULL);
    og_free(data);
    return ok;
}

bool og_persistence_delete(const char *directory) {
    OgPersistence *p = allocate_store(directory, 0);
    if (!p) return false;
    bool ok = true;
    if (og_file_exists(directory)) {
        ok = cleanup(p, true);
        char binding[PATH_CAP];
        if (path_of(p, binding, "og-network") && og_file_exists(binding) && !og_file_remove(binding))
            ok = false;
        static const char *const backups[] = {"backup-pre-migration", "backup-pre-rollback", "backup-pre-update"};
        for (size_t i = 0; i < OG_ARRAY_LEN(backups); i++) {
            char dir[PATH_CAP];
            if (path_of(p, dir, backups[i]) && og_file_exists(dir)) {
                if (!og_persistence_delete(dir)) ok = false;
                up_remove_tree(dir);
            }
        }
    }
    free_store(p);
    return ok;
}

const char *og_persistence_directory(const OgPersistence *p) {
    return p ? p->dir : NULL;
}

bool og_persistence_set_format(OgPersistence *p, uint16_t format) {
    if (!p || (format != OG_SAVE_VERSION && format != OG_SAVE_EXTENDED)) return false;
    p->format = format;
    return true;
}

uint16_t og_persistence_format(const char *directory) {
    OgPersistence *p = allocate_store(directory, 0);
    if (!p) return 0;
    Manifest best, m;
    bool found = false;
    uint16_t result = 0;
    memset(&best, 0, sizeof(best));
    for (int i = 0; i < 2; i++) {
        int st = read_manifest(p, i, &m);
        if (st == -2) { result = UINT16_MAX; goto done; }
        if (st == 1 && (!found || m.generation > best.generation)) { best = m; found = true; }
    }
    if (found) {
        char path[PATH_CAP];
        uint8_t *data = NULL;
        size_t len = 0;
        if (cp_path(p, best.current.checkpoint, path) && og_file_read(path, &data, &len, OBJECT_LIMIT)) {
            uint8_t actual[32];
            bool future = false;
            og_hash(actual, data, len);
            if (og_equal(actual, best.current.checkpoint, 32)) {
                unpack_info(NULL, "OGCP", data, len, NULL, &result, &future);
                if (future && !result) result = UINT16_MAX;
            }
            og_free(data);
        }
    }
done:
    free_store(p);
    return result;
}

bool og_persistence_convert(const char *directory, uint16_t format) {
    if (format != OG_SAVE_VERSION && format != OG_SAVE_EXTENDED) return false;
    OgWorld *w = og_world_new();
    if (!w) return false;
    OgPersistence *p = og_persistence_open(directory, w, 0);
    bool ok = false;
    if (p) {
        if (format == OG_SAVE_VERSION) {
            w->extension_len = 0;
            memset(w->extensions, 0, sizeof(w->extensions));
        }
        p->format = format;
        ok = checkpoint_impl(p, w, CP_CONVERT);
        if (ok) {
            /* Replace the other manifest slot so no reference to the old format remains. */
            Manifest next = p->m;
            next.generation++;
            ok = write_manifest(p, &next);
        }
        og_persistence_close(p);
    }
    og_world_delete(w);
    return ok && og_persistence_format(directory) == format;
}

typedef struct {
    const char *from, *to;
    bool ok;
    unsigned count;
} BackupCopy;

static bool backup_cb(void *user, const char *name, bool is_dir) {
    BackupCopy *b = user;
    int kind = file_kind(name);
    if (is_dir || kind == F_ASIDE || (!kind && strcmp(name, "og-network"))) return true;
    char src[PATH_CAP], dst[PATH_CAP];
    uint8_t *data = NULL;
    size_t len = 0;
    if (++b->count > 1024 || !og_path(src, sizeof(src), b->from, name) ||
        !og_path(dst, sizeof(dst), b->to, name) || !og_file_read(src, &data, &len, JOURNAL_LIMIT)) {
        b->ok = false;
        return false;
    }
    if (!og_file_write_atomic(dst, data, len, true)) b->ok = false;
    og_free(data);
    return b->ok;
}

bool og_persistence_backup_files(const char *directory, const char *label) {
    if (!directory || !label || !label[0] || strlen(label) > 48) return false;
    for (const char *c = label; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '.')) return false;
    if (label[0] == '.') return false;
    char name[64], dst[PATH_CAP];
    snprintf(name, sizeof(name), "backup-%s", label);
    if (!og_path(dst, sizeof(dst), directory, name) || !og_mkdirs(dst)) return false;
    BackupCopy b = {directory, dst, true, 0};
    return og_list_dir(directory, backup_cb, &b) && b.ok;
}
