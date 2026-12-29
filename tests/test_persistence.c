#include "og/persistence.h"
#include "og/city.h"
#include "og/civ.h"
#include "og/platform.h"
#include "../src/persistence/delta.h"

static int failures, checks;
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static char root[512];

static void path(char *out, const char *name) {
    snprintf(out, 1024, "%s/%s", root, name);
}

typedef struct {
    char names[64][128];
    int count;
} Files;

static bool list_cb(void *user, const char *name, bool dir) {
    Files *f = (Files *)user;
    if (!dir && f->count < 64) {
        og_copy(f->names[f->count++], 128, name);
    }
    return true;
}

static int find_file(const char *dir, const char *prefix, char *out) {
    Files f = {0};
    og_list_dir(dir, list_cb, &f);
    for (int i = 0; i < f.count; i++) {
        if (!strncmp(f.names[i], prefix, strlen(prefix))) {
            CHECK(og_path(out, 1024, dir, f.names[i]));
            return 1;
        }
    }
    return 0;
}

static void edit(OgWorld *w, int i, uint8_t value) {
    OgEdit e = {0};
    e.x = i; e.y = 10; e.z = 2;
    e.kind = OG_EDIT_BLOCK;
    e.value = value;
    CHECK(og_world_set_edit(w, &e));
}

static bool has(OgWorld *w, int i, uint8_t value) {
    const OgEdit *e = og_world_edit(w, OG_EDIT_BLOCK, i, 10, 2);
    return e && e->value == value;
}

static bool equal_world(const OgWorld *a, const OgWorld *b) {
    OgWriter x, y;
    og_writer_init(&x, 1024 * 1024);
    og_writer_init(&y, 1024 * 1024);
    bool ok = og_world_encode(a, &x) && og_world_encode(b, &y) &&
              x.len == y.len && !memcmp(x.data, y.data, x.len);
    og_writer_free(&x); og_writer_free(&y);
    return ok;
}

static void test_civ_round_trip(OgWorld *w, OgWorld *loaded) {
    OgWriter raw, civ;
    og_writer_init(&raw, OG_WORLD_BYTES);
    og_writer_init(&civ, UINT16_MAX);
    w->civ->players[0].wallet[0] += 123;
    CHECK(og_world_encode(w, &raw));
    CHECK(og_world_decode(loaded, raw.data, raw.len));
    CHECK(loaded->civ->players[0].wallet[0] == w->civ->players[0].wallet[0]);

    /* A second civilization record must not override the first. */
    og_civ_encode(w->civ, &civ);
    CHECK(civ.ok && civ.len < UINT16_MAX);
    og_put_u16(&raw, 2); /* EXT_CIV */
    og_put_u16(&raw, (uint16_t)civ.len);
    og_put(&raw, civ.data, civ.len);
    CHECK(raw.ok && !og_world_decode(loaded, raw.data, raw.len));

    /* Build a v4 world without a civilization, then supply malformed records. */
    uint64_t rng = w->civ->rng;
    w->civ->rng = 0;
    og_writer_reset(&raw);
    CHECK(og_world_encode_format(w, &raw, OG_SAVE_EXTENDED));
    og_put_u16(&raw, 2);
    size_t length_pos = raw.len;
    og_put_u16(&raw, (uint16_t)(civ.len + 1));
    og_put(&raw, civ.data, civ.len);
    og_put_u8(&raw, 0);
    CHECK(raw.ok && !og_world_decode(loaded, raw.data, raw.len));

    raw.len = length_pos;
    og_put_u16(&raw, (uint16_t)civ.len);
    og_civ_encode(w->civ, &raw); /* Zero RNG must not reset the civilization. */
    CHECK(raw.ok && !og_world_decode(loaded, raw.data, raw.len));
    w->civ->rng = rng;
    CHECK(equal_world(w, loaded));
    w->civ->players[0].wallet[0] -= 123;
    og_writer_free(&civ);
    og_writer_free(&raw);
}

static void test_legacy_member_delta(const OgWorld *w, OgWorld *loaded) {
    uint8_t key[32] = {2};
    CHECK(og_world_copy(loaded, w));
    CHECK(og_world_add_member(loaded, key, "Guest", OG_ROLE_MEMBER) == 1);
    OgWriter delta;
    og_writer_init(&delta, OG_DELTA_BYTES);
    og_put_u8(&delta, 2);
    og_put_u16(&delta, 32); /* D_MEMBERS */
    og_put_u16(&delta, 2);
    og_put_u32(&delta, 1u << 1);
    og_member_encode(&delta, &loaded->members[1]);
    CHECK(og_world_copy(loaded, w));
    CHECK(delta.ok && !og_delta_apply(loaded, delta.data, delta.len - 1));
    CHECK(loaded->member_count == 1 && !loaded->civ->players[1].active);
    CHECK(og_delta_apply(loaded, delta.data, delta.len));
    CHECK(loaded->member_count == 2 && loaded->civ->players[1].active);
    CHECK(loaded->civ->players[1].wallet[0] == w->civ->players[0].wallet[0]);

    /* Version 1 omitted everyday-life fields at the end of each member. */
    OgWriter life;
    og_writer_init(&life, 1024);
    og_life_encode(&life, &loaded->members[1].life);
    CHECK(og_world_copy(loaded, w));
    if (delta.ok && delta.len > life.len) {
        delta.data[0] = 1;
        CHECK(life.ok && og_delta_apply(loaded, delta.data, delta.len - life.len));
        CHECK(loaded->member_count == 2 && loaded->civ->players[1].active);
    }
    og_writer_free(&life);
    og_writer_free(&delta);
}

static void seal(OgWriter *w) {
    uint8_t h[32];
    og_hash(h, w->data, w->len);
    og_put(w, h, 32);
}

/* Build a version-1 store to verify migration. */
static void write_legacy(const char *dir, const OgWorld *world) {
    OgWriter raw, cp, journal, manifest;
    og_writer_init(&raw, 1024 * 1024);
    og_writer_init(&cp, 1024 * 1024);
    og_writer_init(&journal, 256);
    og_writer_init(&manifest, 256);
    CHECK(og_world_encode_format(world, &raw, OG_SAVE_VERSION));

    /* Remove the version-2 quorum byte from the canonical world encoding. */
    size_t offset = 4 + 2 + 16 + 2 + strlen(world->name) + 8 + 32 + 32 + 8 + 8 + 32 + 8 + 3;
    CHECK(offset < raw.len);
    /* Remove version-3 everyday-life data from each member. */
    size_t pos = offset + 1 + 2;
    for (int i = 0; i < world->member_count; i++) {
        pos += 32;
        size_t name_len = (size_t)raw.data[pos] | ((size_t)raw.data[pos + 1] << 8);
        pos += 2 + name_len;
        pos += 3 + OG_MAT_COUNT * 4 + 8 * 3 + 4 * 2 + 4 + 2;
        OgWriter life;
        og_writer_init(&life, 1024);
        og_life_encode(&life, &world->members[i].life);
        CHECK(pos + life.len <= raw.len);
        memmove(raw.data + pos, raw.data + pos + life.len, raw.len - pos - life.len);
        raw.len -= life.len;
        og_writer_free(&life);
    }
    memmove(raw.data + offset, raw.data + offset + 1, raw.len - offset - 1);
    raw.len--;
    raw.data[4] = 1; raw.data[5] = 0;

    uint8_t hash[32], object[32];
    og_hash(hash, raw.data, raw.len);
    og_put(&cp, "OGCP", 4);
    og_put_u16(&cp, 1);
    og_put_u32(&cp, (uint32_t)raw.len);
    og_put(&cp, hash, 32);
    og_put(&cp, raw.data, raw.len);
    og_hash(object, cp.data, cp.len);

    char hex[65], file[1024], name[128];
    og_hex_encode(object, 32, hex);
    snprintf(name, sizeof(name), "og-cp-%s.bin", hex);
    og_path(file, sizeof(file), dir, name);
    CHECK(og_mkdirs(dir));
    CHECK(og_file_write_atomic(file, cp.data, cp.len, true));

    og_put(&journal, "OGJL", 4);
    og_put_u16(&journal, 1);
    og_put_u64(&journal, 1);
    og_put(&journal, object, 32);
    seal(&journal);
    og_path(file, sizeof(file), dir, "og-j-0000000000000001.log");
    CHECK(og_file_write_atomic(file, journal.data, journal.len, true));

    uint8_t zero[32] = {0};
    og_put(&manifest, "OGMF", 4);
    og_put_u16(&manifest, 1);
    og_put_u64(&manifest, 1);
    og_put(&manifest, object, 32);
    og_put_u64(&manifest, 1);
    og_put_u8(&manifest, 0);
    og_put(&manifest, zero, 32);
    og_put_u64(&manifest, 0);
    seal(&manifest);
    og_path(file, sizeof(file), dir, "og-manifest-0");
    CHECK(og_file_write_atomic(file, manifest.data, manifest.len, true));

    og_writer_free(&raw); og_writer_free(&cp);
    og_writer_free(&journal); og_writer_free(&manifest);
}

/* Copies of other versions. Copy number i contains block i. */
static int find_copies(const char *dir, bool found[32], int wanted, char *out) {
    Files f = {0};
    OgWorld w;
    int count = 0;
    memset(found, 0, 32 * sizeof(found[0]));
    CHECK(og_world_alloc(&w));
    og_list_dir(dir, list_cb, &f);
    for (int i = 0; i < f.count; i++) {
        char file[1024];
        if (strncmp(f.names[i], "og-conflict", 11) || !og_path(file, sizeof(file), dir, f.names[i])) continue;
        CHECK(og_world_import(&w, file));
        count++;
        for (int k = 0; k < 32; k++) {
            if (!has(&w, k, OG_MAT_BRICK)) continue;
            found[k] = true;
            if (k == wanted) og_copy(out, 1024, file);
        }
    }
    og_world_free(&w);
    return count;
}

static void set_aside(OgPersistence *p, const OgWorld *world, int i) {
    OgWorld copy;
    CHECK(og_world_alloc(&copy));
    CHECK(og_world_copy(&copy, world));
    edit(&copy, i, OG_MAT_BRICK);
    CHECK(og_persistence_set_aside(p, &copy));
    og_world_free(&copy);
}

static void test_copies(void) {
    char dir[1024], file[1024], old[1024];
    path(dir, "copies");
    OgIdentity id;
    uint8_t seed[32] = {3};
    CHECK(og_identity_from_seed(&id, seed, "Owner"));
    OgWorld w;
    CHECK(og_world_init(&w, "Copies", 99, &id));
    OgPersistence *p = og_persistence_create(dir, &w, 0);
    CHECK(p != NULL);
    if (!p) return;

    /* The first ones of a series stay, and so does the last one. */
    bool found[32];
    for (int i = 0; i < 12; i++) set_aside(p, &w, i);
    CHECK(find_copies(dir, found, 3, file) == 8);
    for (int i = 0; i < 7; i++) CHECK(found[i]);
    CHECK(found[11]);

    /* Old ones are replaced first. One is from 2001, and version 0.2 wrote the
     * other one, which has no time. */
    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(og_file_read(file, &data, &len, 1024 * 1024));
    CHECK(og_path(old, sizeof(old), dir, "og-conflict-1000000000.ogworld"));
    CHECK(og_file_write_atomic(old, data, len, false) && og_file_remove(file));
    CHECK(og_path(file, sizeof(file), dir, "og-conflict.export"));
    CHECK(og_file_write_atomic(file, data, len, false));
    og_free(data);
    set_aside(p, &w, 12);
    CHECK(!og_file_exists(file) && !og_file_exists(old));
    CHECK(find_copies(dir, found, 0, file) == 8);
    CHECK(found[0] && found[1] && found[2] && !found[3] && found[4] && found[5] && found[6]);
    CHECK(found[11] && found[12]);

    /* An update keeps a second copy of the save, but not of these. */
    CHECK(og_persistence_backup_files(dir, "pre-update"));
    CHECK(og_path(old, sizeof(old), dir, "backup-pre-update"));
    CHECK(find_file(old, "og-manifest-", file) && !find_file(old, "og-conflict", file));

    /* The world itself is more important than the copies. */
    OgPersistenceStats st;
    og_persistence_stats(p, &st);
    og_persistence_set_limit(p, st.disk_bytes + 1);
    edit(&w, 100, OG_MAT_STONE);
    CHECK(og_persistence_record(p, &w));
    int left = find_copies(dir, found, 0, file);
    CHECK(left > 0 && left < 8 && found[0]);
    og_persistence_set_limit(p, 100);
    CHECK(!og_persistence_set_aside(p, &w));
    og_persistence_close(p);

    CHECK(og_persistence_delete(dir));
    CHECK(!find_file(dir, "og-", file));
    og_world_free(&w);
    og_wipe(&id, sizeof(id));
}

int main(void) {
    uint8_t random[8];
    char hex[17];
    if (!og_random(random, sizeof(random))) return 1;
    og_hex_encode(random, sizeof(random), hex);
    const char *tmp = getenv("TEMP");
    if (!tmp) tmp = getenv("TMPDIR");
    if (!tmp) tmp = "/tmp";
    snprintf(root, sizeof(root), "%s/og-persistence-%s", tmp, hex);

    char dir[1024], file[1024], exported[1024];
    path(dir, "world");
    path(exported, "export.ogw");

    OgIdentity id;
    uint8_t seed[32] = {1};
    CHECK(og_identity_from_seed(&id, seed, "Owner"));
    OgWorld w, loaded;
    CHECK(og_world_init(&w, "Persistence", 1234, &id));
    CHECK(og_world_alloc(&loaded));
    test_civ_round_trip(&w, &loaded);
    test_legacy_member_delta(&w, &loaded);

    OgPersistence *p = og_persistence_create(dir, &w, 0);
    CHECK(p != NULL);
    if (!p) return 1;
    CHECK(og_persistence_create(dir, &w, 0) == NULL);

    OgPersistenceStats st;
    og_persistence_stats(p, &st);
    uint64_t initial = st.disk_bytes;

    for (int i = 0; i < 200; i++) edit(&w, i, OG_MAT_WOOD);
    CHECK(og_persistence_checkpoint(p, &w));
    og_persistence_stats(p, &st);
    CHECK(st.disk_bytes > initial);

    edit(&w, 201, OG_MAT_STONE);
    w.civ->players[0].wallet[0] += 77;
    CHECK(og_persistence_record(p, &w));
    og_persistence_stats(p, &st);
    CHECK(st.journal_records == 1);

    uint64_t before = st.disk_bytes;
    CHECK(og_persistence_record(p, &w));
    og_persistence_stats(p, &st);
    CHECK(st.disk_bytes == before);

    w.members[0].x += 1;
    CHECK(og_persistence_record(p, &w));
    og_persistence_close(p);

    p = og_persistence_open(dir, &loaded, 0);
    CHECK(p != NULL);
    if (!p) return 1;
    CHECK(equal_world(&w, &loaded));

    /* Restore the previous checkpoint. */
    CHECK(og_persistence_restore_backup(p, &loaded));
    CHECK(loaded.edit_count == 0);
    CHECK(!og_world_edit(&loaded, OG_EDIT_BLOCK, 201, 10, 2));
    og_world_copy(&w, &loaded);

    /* Corrupt the newest journal tail and recover the valid prefix. */
    edit(&w, 300, OG_MAT_BRICK);
    CHECK(og_persistence_record(p, &w));

    /* The current journal is identified through the manifest. Find the journal
     * containing records by checking file sizes. */
    Files files = {0};
    og_list_dir(dir, list_cb, &files);
    int corrupted = 0;
    for (int i = 0; i < files.count; i++) {
        if (!strncmp(files.names[i], "og-j-", 5)) {
            uint64_t size = 0;
            CHECK(og_path(file, sizeof(file), dir, files.names[i]));
            if (og_file_size(file, &size) && size > 78) {
                OgFile *f = og_file_open(file, "ab");
                CHECK(f != NULL);
                if (f) {
                    CHECK(og_file_fwrite(f, "OGR", 3));
                    og_file_close(f);
                    corrupted++;
                }
            }
        }
    }
    CHECK(corrupted > 0);
    og_persistence_close(p);

    p = og_persistence_open(dir, &loaded, 0);
    CHECK(p != NULL);
    if (!p) return 1;
    og_persistence_stats(p, &st);
    CHECK(st.recovered);
    CHECK(has(&loaded, 300, OG_MAT_BRICK));

    /* Corrupt every copy? Corrupt one checkpoint and verify fallback. */
    edit(&w, 301, OG_MAT_SAND);
    CHECK(og_persistence_checkpoint(p, &w));

    /* Determine the newest manifest and damage its current checkpoint. */
    uint64_t best = 0;
    char current[1024] = {0};
    for (int i = 0; i < 2; i++) {
        CHECK(og_path(file, sizeof(file), dir, i == 0 ? "og-manifest-0" : "og-manifest-1"));
        uint8_t *data = NULL; size_t len = 0;
        if (og_file_read(file, &data, &len, 1024)) {
            OgReader r = og_reader(data, len);
            r.pos = 6;
            uint64_t generation = og_get_u64(&r);
            uint8_t hash[32];
            og_get(&r, hash, 32);
            if (generation >= best) {
                best = generation;
                char h[65];
                og_hex_encode(hash, 32, h);
                char name[80];
                snprintf(name, sizeof(name), "og-cp-%s.bin", h);
                CHECK(og_path(current, sizeof(current), dir, name));
            }
            og_free(data);
        }
    }
    CHECK(current[0] != 0);
    og_persistence_close(p);
    uint8_t *data = NULL; size_t len = 0;
    CHECK(og_file_read(current, &data, &len, 1024 * 1024));
    if (data && len > 10) {
        data[len / 2] ^= 0x40;
        CHECK(og_file_write_atomic(current, data, len, true));
    }
    og_free(data);

    p = og_persistence_open(dir, &loaded, 0);
    CHECK(p != NULL);
    if (!p) return 1;
    og_persistence_stats(p, &st);
    CHECK(st.recovered);
    CHECK(has(&loaded, 300, OG_MAT_BRICK));
    CHECK(!og_world_edit(&loaded, OG_EDIT_BLOCK, 301, 10, 2));

    /* Disk budget failure preserves the last durable state. */
    og_world_copy(&w, &loaded);
    og_persistence_stats(p, &st);
    og_persistence_set_limit(p, st.disk_bytes + 1);
    edit(&w, 400, OG_MAT_STONE);
    CHECK(!og_persistence_record(p, &w));
    og_persistence_close(p);

    p = og_persistence_open(dir, &loaded, 0);
    CHECK(p != NULL);
    if (p) {
        CHECK(!og_world_edit(&loaded, OG_EDIT_BLOCK, 400, 10, 2));
        og_persistence_close(p);
    }

    CHECK(og_world_export(&w, exported));
    CHECK(og_world_import(&loaded, exported));
    CHECK(equal_world(&w, &loaded));

    data = NULL;
    CHECK(og_file_read(exported, &data, &len, 1024 * 1024));
    if (data) {
        data[len - 1] ^= 1;
        CHECK(og_file_write_atomic(exported, data, len, true));
        og_free(data);
    }
    edit(&loaded, 500, OG_MAT_WOOD);
    CHECK(!og_world_import(&loaded, exported));
    CHECK(has(&loaded, 500, OG_MAT_WOOD));

    char legacy[1024];
    path(legacy, "legacy");
    write_legacy(legacy, &w);
    p = og_persistence_open(legacy, &loaded, 0);
    CHECK(p != NULL);
    if (p) {
        CHECK(equal_world(&w, &loaded));
        og_persistence_close(p);
    }

    /* Deleting a store leaves unrelated files untouched. */
    CHECK(og_path(file, sizeof(file), dir, "unrelated.txt"));
    CHECK(og_file_write_atomic(file, "keep", 4, false));
    CHECK(og_persistence_delete(dir));
    CHECK(og_file_exists(file));
    CHECK(!find_file(dir, "og-", current));
    og_file_remove(file);
    og_file_remove(exported);
    CHECK(og_persistence_delete(legacy));
    test_copies();

    og_world_free(&w);
    og_world_free(&loaded);
    og_wipe(&id, sizeof(id));
    printf("persistence: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
