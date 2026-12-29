/* Damaged and forged files: saves, exported worlds, update lists, settings,
 * and everything else the game reads from outside. None may crash it, make it
 * read outside its data, or leave it with a state that it would refuse. */
#include "hostile.h"
#include "og/client.h"
#include "../src/platform/internal.h"
#include "../src/updates/discovery.h"
#include "monocypher.h"

#define FOLDER "hostile-data"

static OgWorld *sample, *target;

static void file_path(char out[256], const char *name) {
    snprintf(out, 256, "%s/%s", FOLDER, name);
}

/* Without the disk flush of og_file_write_atomic, which takes too long here. */
static void write_plain(const char *path, const void *data, size_t len) {
    OgFile *f = og_file_open(path, "wb");
    CHECK(f && (!len || og_file_fwrite(f, data, len)));
    if (f) CHECK(og_file_close(f));
}

static void read_sample(OgWriter *w, const char *path) {
    uint8_t *data = NULL;
    size_t len = 0;
    og_writer_init(w, 1 << 21);
    if (og_file_read(path, &data, &len, 1 << 20)) og_put(w, data, len);
    og_free(data);
    if (!w->len) { fprintf(stderr, "no sample %s\n", path); exit(1); }
}

/* ---------- Worlds and their changes ---------- */

static void part_world(void) {
    uint8_t before[32], after[32];
    CHECK(og_world_copy(target, sample));
    target->members[0].x += 1;
    world_hash(before, target);
    OgWriter w;
    og_writer_init(&w, 1 << 20);
    CHECK(og_world_encode_format(sample, &w, pick(2) ? OG_SAVE_VERSION : OG_SAVE_EXTENDED));
    damage(&w);
    uint8_t *data = exact(w.data, w.len);
    (void)og_world_is_future(data, w.len);
    if (og_world_decode(target, data, w.len)) {
        play(target);
        /* What was accepted can be saved and loaded again. */
        OgWriter again;
        og_writer_init(&again, 1 << 20);
        CHECK(og_world_encode_format(target, &again, OG_SAVE_EXTENDED));
        CHECK(og_world_decode(target, again.data, again.len));
        og_writer_free(&again);
    } else {
        world_hash(after, target);
        CHECK(!memcmp(before, after, 32) && all_edits_found(target));
    }
    free(data);
    og_writer_free(&w);
}

/* Claim that there are more chests or protected areas than fit into a world. */
static void miscount(const OgWorld *w, uint8_t *data, size_t len) {
    uint8_t magic[4];
    for (int i = 0; i < 4; i++) magic[i] = (uint8_t)(OG_BUILD_MAGIC >> (8 * i));
    for (size_t at = 0; at + 14 <= len; at++) {
        if (memcmp(data + at, magic, 4)) continue;
        uint8_t *count = data + at + (pick(2) ? 10 : 12);
        uint16_t n = (uint16_t)(pick(2) ? pick(100) : odd_number());
        count[0] = (uint8_t)n;
        count[1] = (uint8_t)(n >> 8);
        return;
    }
    CHECK(w->build->magic != OG_BUILD_MAGIC || !w->build->initialized);
}

/* All things of one kind in the world. ONE of them exists. */
typedef struct {
    uint8_t *first;
    size_t size, stride;
    int count, one;
} Kind;

#define KINDS 19
#define BYTES 6000 /* one of each kind has fewer */
#define ALWAYS SIZE_MAX

static Kind kind_of(void *first, size_t size, size_t stride, int count, size_t active) {
    Kind k = {first, size, stride, count, 0};
    while (active != ALWAYS && k.one < count - 1 && !k.first[stride * (size_t)k.one + active]) k.one++;
    return k;
}

static void kinds_of(OgWorld *w, Kind kinds[KINDS]) {
    OgCiv *c = w->civ;
    OgBuild *b = w->build;
    int driver = 0;
    while (driver < P_COUNT - 1 && !w->members[driver].life.has_car) driver++;
#define ALL(array, count, active) kind_of(array, sizeof((array)[0]), sizeof((array)[0]), count, active)
    const Kind all[KINDS] = {
        kind_of(c, offsetof(OgCiv, countries), 0, 1, ALWAYS),
        ALL(c->countries, OG_COUNTRIES, ALWAYS),
        ALL(c->companies, CIV_COMPANIES, offsetof(CivCompany, active)),
        ALL(c->teams, CIV_TEAMS, ALWAYS),
        ALL(c->players, P_COUNT, offsetof(CivPlayer, active)),
        ALL(c->orders, CIV_ORDERS, offsetof(CivOrder, active)),
        ALL(c->guilds, CIV_GUILDS, offsetof(CivGuild, active)),
        ALL(c->builds, CIV_BUILDS, offsetof(CivBuild, active)),
        ALL(c->treaties, CIV_TREATIES, offsetof(CivTreaty, active)),
        ALL(c->media, CIV_MEDIA, ALWAYS),
        ALL(c->routes, CIV_ROUTES, offsetof(CivRoute, active)),
        kind_of(&c->climate, 1, 0, 1, ALWAYS),
        ALL(c->auctions, CIV_AUCTIONS, offsetof(CivAuction, active)),
        kind_of(c->collectible_value, sizeof(OgCiv) - offsetof(OgCiv, collectible_value), 0, 1, ALWAYS),
        ALL(b->members, P_COUNT, ALWAYS),
        ALL(b->chests, b->chest_count, ALWAYS),
        ALL(b->claims, b->claim_count, ALWAYS),
        ALL(b->blueprints, OG_BUILD_BLUEPRINTS, offsetof(OgBuildBlueprint, used)),
        kind_of(&w->members[driver].life, sizeof(OgLife), 0, 1, ALWAYS)
    };
#undef ALL
    memcpy(kinds, all, sizeof(all));
}

static uint8_t *thing_of(const Kind *k, int i) { return k->first + k->stride * (size_t)i; }

/* Would the game accept this world from somebody else? Then it now is as it would arrive. */
static bool sent(OgWorld *world) {
    OgWriter w;
    og_writer_init(&w, 1 << 20);
    bool ok = og_world_encode_format(world, &w, OG_SAVE_EXTENDED) && og_world_decode(world, w.data, w.len);
    og_writer_free(&w);
    return ok;
}

/* One byte after the other is too large for anything to exist with this number. */
static void part_bytes(void) {
    Kind kinds[KINDS];
    CHECK(og_world_copy(target, sample));
    kinds_of(target, kinds);
    size_t n = (size_t)part_case, i = 0;
    while (i < KINDS && n >= kinds[i].size) n -= kinds[i++].size;
    if (part_case + 1 == BYTES) CHECK(i == KINDS); /* that was all */
    if (i == KINDS) return;
    thing_of(&kinds[i], kinds[i].one)[n] = 200;
    if (!sent(target)) return;
    played++;
    check_references(target);
}

/* The highest number with which the world is still accepted. */
static void raise(OgWorld *w, uint8_t *byte) {
    int good = *byte, bad = 256;
    for (int next = 255; bad - good > 1; next = (good + bad) / 2) {
        *byte = (uint8_t)next;
        if (og_world_validate(w)) good = next;
        else bad = next;
    }
    *byte = (uint8_t)good;
}

/* Everybody has as much of everything as possible, or a little less. Then days pass and
 * everybody goes on, and nothing may exceed its limit. */
static void part_limits(void) {
    static OgWorld *highest;
    Kind from[KINDS], to[KINDS], normal[KINDS];
    if (!highest) {
        highest = og_world_new();
        if (!highest || !og_world_copy(highest, sample)) exit(1);
        kinds_of(highest, from);
        for (int i = 0; i < KINDS; i++)
            for (size_t n = from[i].size; n--;) raise(highest, thing_of(&from[i], from[i].one) + n);
    }
    CHECK(og_world_copy(target, sample));
    kinds_of(highest, from);
    kinds_of(target, to);
    kinds_of(sample, normal);
    for (int i = 0; i < KINDS; i++) {
        /* With a little less, somebody may refer to something else that does not exist. */
        for (int attempt = pick(4) ? 0 : 2; attempt < 3; attempt++) {
            for (int k = 0; k < to[i].count; k++) {
                uint8_t *thing = thing_of(&to[i], k);
                bool full = attempt < 2 && (k == to[i].one || pick(2));
                memcpy(thing, full ? thing_of(&from[i], from[i].one) : thing_of(&normal[i], k), to[i].size);
                for (uint32_t less = full && !attempt ? pick(6) : 0; less; less--) {
                    uint8_t *byte = &thing[pick(to[i].size)];
                    *byte = (uint8_t)(*byte - OG_MIN(*byte, 1 + part_case % 3));
                }
            }
            if (og_world_validate(target)) break;
        }
    }
    CHECK(sent(target));
    play(target);
    for (int day = 0; day < 5; day++) {
        og_civ_day(target);
        CHECK(og_world_validate(target));
    }
}

/* A well-formed world with any numbers in it, which a dishonest host can send. */
static void part_numbers(void) {
    CHECK(og_world_copy(target, sample));
    odd_numbers(target);
    OgWriter w;
    og_writer_init(&w, 1 << 20);
    if (og_world_encode_format(target, &w, OG_SAVE_EXTENDED)) {
        if (!pick(16)) miscount(target, w.data, w.len);
        uint8_t *data = exact(w.data, w.len);
        if (og_world_decode(target, data, w.len)) play(target);
        free(data);
    }
    og_writer_free(&w);
}

static void change_world(OgWorld *w) {
    static OgWorld *trial;
    if (!trial) trial = og_world_new();
    if (!trial) exit(1);
    for (uint32_t n = 1 + pick(4); n; n--) {
        OgMember *m = &w->members[pick(w->member_count)];
        const char *why;
        OgAction a;
        switch (pick(12)) {
        case 9: a = civ_deed(w); (void)civ_do(w, trial, (int)pick(P_VISITOR), &a); break;
        case 10: og_civ_day(w); break;
        case 11:
            a = build_deed(w);
            m = &w->members[pick(P_VISITOR)];
            m->x = a.x + 2.5; m->y = a.y; m->z = a.z + .5;
            if (og_build_validate_action(w, (int)(m - w->members), &a, &why))
                (void)og_build_execute_action(w, (int)(m - w->members), &a);
            break;
        case 0: w->epoch += 1 + pick(3); break;
        case 1: w->sequence++; next_random(); memset(w->head, (int)pick(256), 32); break;
        case 2: w->access = (uint8_t)pick(4); w->replication = (uint8_t)(1 + pick(5)); break;
        case 3: m->x += pick(5); m->inventory[pick(OG_MAT_COUNT)] = pick(500); m->life.cash = pick(900); break;
        case 4: w->invite_count = (uint16_t)pick(3); break;
        case 5: w->region_count = (uint16_t)pick(3); break;
        case 6: w->edit_count -= pick(w->edit_count / 2 + 1); CHECK(og_world_rebuild_index(w)); break;
        case 7:
            if (w->edit_count) {
                OgEdit *e = &w->edits[pick(w->edit_count)];
                if (e->kind == OG_EDIT_BLOCK) e->value = (uint8_t)pick(OG_MAT_COUNT);
            }
            break;
        default: {
            OgEdit e = {(int32_t)pick(40) - 20, (int32_t)pick(9), (int32_t)pick(40), 0, OG_EDIT_BLOCK,
                        (uint8_t)pick(OG_MAT_COUNT), (uint8_t)pick(w->member_count)};
            og_world_set_edit(w, &e);
        }
        }
    }
}

static void part_delta(void) {
    static OgWorld *changed;
    if (!changed) changed = og_world_new();
    CHECK(og_world_copy(target, sample) && og_world_copy(changed, sample));
    change_world(changed);
    OgWriter w;
    og_writer_init(&w, OG_DELTA_BYTES);
    bool any = false;
    CHECK(og_delta_encode(target, changed, &w, &any));
    if (pick(8)) damage(&w);
    uint8_t before[32], after[32];
    world_hash(before, target);
    uint8_t *data = exact(w.data, w.len);
    if (og_delta_apply(target, data, w.len)) play(target);
    else {
        world_hash(after, target);
        CHECK(!memcmp(before, after, 32) && all_edits_found(target));
    }
    free(data);
    og_writer_free(&w);
}

/* The container around a world, with a matching hash. Anyone can compute it. */
static void put_container(OgWriter *out, const char *magic, const OgWriter *raw) {
    uint8_t hash[32], *small = NULL;
    size_t small_len = 0;
    bool use = pick(2) && og_compress(raw->data, raw->len, &small, &small_len);
    og_hash(hash, raw->data, raw->len);
    og_put(out, magic, 4);
    og_put_u16(out, 2);
    og_put_u8(out, use ? 1 : 0);
    og_put_u32(out, (uint32_t)raw->len);
    og_put_u32(out, (uint32_t)(use ? small_len : raw->len));
    og_put(out, hash, 32);
    og_put(out, use ? small : raw->data, use ? small_len : raw->len);
    og_free(small);
}

static void part_import(void) {
    OgWriter raw, w;
    og_writer_init(&raw, 1 << 20);
    og_writer_init(&w, 1 << 20);
    CHECK(og_world_encode_format(sample, &raw, pick(2) ? OG_SAVE_VERSION : OG_SAVE_EXTENDED));
    if (pick(3)) damage(&raw);
    put_container(&w, "OGEX", &raw);
    if (!pick(3)) damage(&w);
    char path[256];
    file_path(path, "import.world");
    write_plain(path, w.data, w.len);
    if (og_world_import(target, path)) play(target);
    og_writer_free(&w);
    og_writer_free(&raw);
}

/* ---------- Saved games ---------- */

typedef struct { char name[96]; OgWriter data; } Stored;
static Stored stored[16];
static size_t stored_count;
static uint64_t newest_sequence, checkpoint_sequence;

static bool store_file(void *user, const char *name, bool is_dir) {
    char path[256];
    (void)user;
    if (is_dir) return true;
    if (stored_count == OG_ARRAY_LEN(stored)) exit(1);
    CHECK(og_path(path, sizeof(path), FOLDER "/save", name));
    og_copy(stored[stored_count].name, sizeof(stored[0].name), name);
    read_sample(&stored[stored_count++].data, path);
    return true;
}

static bool remove_file(void *user, const char *name, bool is_dir) {
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s", (const char *)user, name) >= (int)sizeof(path)) return false;
    if (!is_dir) return og_file_remove(path);
    og_list_dir(path, remove_file, path);
    return true;
}

static void make_save(void) {
    char dir[] = FOLDER "/save";
    og_list_dir(dir, remove_file, dir);
    OgWorld *w = og_world_new();
    CHECK(w && og_world_copy(w, sample));
    OgPersistence *p = og_persistence_create(dir, w, 0);
    CHECK(p != NULL);
    if (!p) exit(1);
    for (int i = 0; i < 12; i++) {
        w->sequence++;
        w->members[0].x += 1;
        if (i == 6) {
            CHECK(og_persistence_checkpoint(p, w));
            checkpoint_sequence = w->sequence;
        } else CHECK(og_persistence_record(p, w));
    }
    newest_sequence = w->sequence;
    og_persistence_close(p);
    og_world_delete(w);
    CHECK(og_list_dir(dir, store_file, NULL));
}

static void put_hash(OgWriter *w) {
    uint8_t hash[32];
    og_hash(hash, w->data, w->len);
    og_put(w, hash, 32);
}

/* One damaged file may cost the newest changes, but never the world. */
static void part_save(void) {
    char dir[] = FOLDER "/save", path[256];
    if (!stored_count) make_save();
    og_list_dir(dir, remove_file, dir);
    size_t bad = part_case < 3 * stored_count ? (size_t)part_case % stored_count : pick(stored_count);
    bool forged = false, header = false;
    for (size_t i = 0; i < stored_count; i++) {
        OgWriter w;
        og_writer_init(&w, 1 << 21);
        og_put(&w, stored[i].data.data, stored[i].data.len);
        if (i == bad) {
            if (part_case < 3 * stored_count) {
                /* As if a newer game had written the file. */
                w.data[part_case < stored_count ? 4 : 5] ^= (uint8_t)(1u << pick(8));
                header = true;
            } else if (!strncmp(stored[i].name, "og-manifest", 11) && pick(2)) {
                /* Half of the other damaged manifests get a matching checksum. */
                w.len -= 32;
                damage(&w);
                put_hash(&w);
                forged = true;
            } else damage(&w);
        }
        CHECK(og_path(path, sizeof(path), dir, stored[i].name));
        write_plain(path, w.data, w.len);
        og_writer_free(&w);
    }
    OgPersistence *p = og_persistence_open(dir, target, 0);
    CHECK(p != NULL || forged);
    if (!p) return;
    play(target);
    CHECK(forged || target->sequence >= checkpoint_sequence - 1);
    if (header && !strncmp(stored[bad].name, "og-j-", 5)) CHECK(target->sequence == newest_sequence);
    target->sequence++;
    CHECK(og_persistence_record(p, target));
    uint64_t saved = target->sequence;
    og_persistence_close(p);
    p = og_persistence_open(dir, target, 0);
    CHECK(p != NULL && target->sequence == saved);
    og_persistence_close(p);
}

/* ---------- Update lists, policies, and GitHub's answer ---------- */

static void part_manifest(void) {
    static OgWriter list;
    static const OgIdentity *key = &people[P_OWNER];
    if (!list.len) {
        OgReleaseManifest *m = (OgReleaseManifest *)og_calloc(1, sizeof(*m));
        CHECK(m != NULL);
        if (!m) exit(1);
        up_baseline(m);
        og_copy(m->version, sizeof(m->version), "9.8.7");
        og_copy(m->executable, sizeof(m->executable), "bin/opengame");
        static const char *const files[] = {"bin/opengame", "assets/world.ogc", "config/game.cfg"};
        for (uint32_t i = 0; i < 3; i++) {
            OgReleaseFile *f = &m->files[m->file_count++];
            og_copy(f->path, sizeof(f->path), files[i]);
            f->kind = (OgReleaseFileKind)(i + 1);
            f->size = 150000 / (i + 1);
            f->chunk_count = up_chunk_count(f->size);
            f->chunks = og_calloc(f->chunk_count, 32);
            memset(f->hash, (int)i + 1, 32);
            m->total_size += f->size;
        }
        uint8_t *data = NULL;
        size_t len = 0;
        CHECK(og_update_manifest_sign(m, key, &data, &len));
        og_writer_init(&list, OG_UPDATE_MANIFEST_MAX);
        og_put(&list, data, len);
        og_free(data);
        og_update_manifest_free(m);
        og_free(m);
        if (!list.len) exit(1);
    }
    OgWriter w;
    og_writer_init(&w, OG_UPDATE_MANIFEST_MAX + 256);
    og_put(&w, list.data, list.len - 64);
    if (pick(16)) damage(&w);
    uint8_t sig[64];
    og_sign(key, UP_DOMAIN, w.data, w.len, sig);
    og_put(&w, sig, 64);
    if (!pick(8)) damage(&w);
    uint8_t *data = exact(w.data, w.len);
    static OgReleaseManifest m;
    if (og_update_manifest_decode(data, w.len, key->public_key, &m)) {
        CHECK(up_manifest_validate(&m) && m.file_count <= OG_UPDATE_MAX_FILES);
        for (uint32_t i = 0; i < m.file_count; i++) {
            CHECK(og_update_path_safe(m.files[i].path));
            CHECK(!strstr(m.files[i].path, "..") && m.files[i].path[0] != '/');
        }
        og_update_manifest_free(&m);
    }
    free(data);
    og_writer_free(&w);
}

static void part_policy(void) {
    static OgNetwork n;
    if (!n.name[0]) CHECK(og_network_init(&n, "opengame", people[P_OWNER].public_key));
    OgSecurityPolicy p, out;
    memset(&p, 0, sizeof(p));
    p.sequence = 4;
    p.min_security_level = 1;
    p.min_protocol = 2;
    p.revoked_count = (uint8_t)pick(4);
    memset(p.revoked, 0x42, sizeof(p.revoked[0]) * p.revoked_count);
    uint8_t *signed_data = NULL;
    size_t len = 0;
    CHECK(og_policy_sign(&p, &n, &people[P_OWNER], &signed_data, &len));
    OgWriter w;
    og_writer_init(&w, 1 << 16);
    og_put(&w, signed_data, len - 64);
    og_free(signed_data);
    damage(&w);
    uint8_t sig[64];
    og_sign(&people[P_OWNER], "opengame-security-policy-v1", w.data, w.len, sig);
    og_put(&w, sig, 64);
    uint8_t *data = exact(w.data, w.len);
    if (og_policy_decode(&out, &n, data, w.len)) {
        CHECK(out.sequence && out.revoked_count <= OG_POLICY_MAX_REVOKED);
        (void)og_policy_revoked(&out, sig);
    }
    free(data);
    og_writer_free(&w);
}

static void part_github(void) {
    static const char answer[] =
        "{\"url\":\"https:\\/\\/api.github.com\\/x\",\"id\":123456,\"tag_name\":\"v1.2.3\",\"draft\":false,"
        "\"prerelease\":false,\"author\":{\"login\":\"some\\u00e9one\\ud83d\\ude00\",\"list\":[1,-2.5e+3,"
        "true,null,[[]],{}]},\"assets\":[{\"name\":\"other.zip\",\"size\":1,\"browser_download_url\":"
        "\"https://example.test/other.zip\"},{\"name\":\"opengame-test.manifest\",\"uploader\":{\"id\":7},"
        "\"browser_download_url\":\"https://example.test/opengame-test.manifest\"}],\"body\":\"a\\nb\"}";
    OgWriter w;
    og_writer_init(&w, 1 << 16);
    og_put(&w, answer, sizeof(answer) - 1);
    if (pick(16)) damage(&w);
    uint8_t *data = exact(w.data, w.len);
    UpGithub out;
    if (up_github_parse(data, w.len, "test", &out)) CHECK(up_url_valid(out.manifest));
    free(data);
    og_writer_free(&w);
}

/* ---------- Small files of the game ---------- */

static void part_records(void) {
    static OgWriter files[4];
    static const char *const names[] = {"resume.ogr", "og-network", "active", "identity"};
    char dir[] = FOLDER, path[256];
    if (!files[0].len) {
        OgResume r;
        memset(&r, 0, sizeof(r));
        og_copy(r.world, sizeof(r.world), "Hostile test");
        og_copy(r.invitation, sizeof(r.invitation), "127.0.0.1:27840");
        r.expires = og_unix_time() + 100000;
        OgWorldBinding b = {{5}, 2};
        UpState s;
        memset(&s, 0, sizeof(s));
        og_copy(s.current, sizeof(s.current), "1.2.3-0123456789abcdef");
        og_copy(s.highest, sizeof(s.highest), "1.2.3");
        file_path(path, names[3]);
        CHECK(og_resume_write(dir, &r) && og_binding_write(dir, &b) && up_state_write(dir, &s) &&
              og_identity_save(&people[0], path));
        for (int i = 0; i < 4; i++) {
            file_path(path, names[i]);
            read_sample(&files[i], path);
        }
    }
    uint32_t k = pick(4);
    OgWriter w;
    og_writer_init(&w, 1 << 16);
    og_put(&w, files[k].data, files[k].len - (k < 3 ? 32 : 0));
    damage(&w);
    if (k < 3) put_hash(&w);
    file_path(path, names[k]);
    write_plain(path, w.data, w.len);
    og_writer_free(&w);
    if (k == 0) {
        OgResume r;
        if (og_resume_take(dir, &r)) CHECK(og_text_valid(r.world, sizeof(r.world), true) && r.retry <= 2);
        CHECK(!og_file_exists(path));
    } else if (k == 1) {
        OgWorldBinding b;
        if (og_binding_read(dir, &b) == 1) CHECK(b.content_version != 0);
    } else if (k == 2) {
        UpState s;
        if (up_state_read(dir, &s) == 1)
            CHECK(up_version_valid(s.highest) && !strpbrk(s.current, "/\\:") && !strpbrk(s.previous, "/\\:"));
    } else {
        OgIdentity id;
        if (og_identity_load(&id, path, "x")) CHECK(og_text_valid(id.name, sizeof(id.name), false));
    }
}

static void part_settings(void) {
    static OgWriter text;
    ClSettings s, before;
    char error[160];
    if (!text.len) {
        char path[256];
        file_path(path, "settings.cfg");
        cl_settings_defaults(&s);
        CHECK(cl_settings_save(&s, path));
        read_sample(&text, path);
    }
    OgWriter w;
    og_writer_init(&w, 1 << 16);
    og_put(&w, text.data, text.len);
    if (pick(16)) damage(&w);
    char *data = (char *)exact(w.data, w.len);
    cl_settings_defaults(&s);
    before = s;
    if (cl_settings_parse(&s, data, w.len, error, sizeof(error))) CHECK(cl_settings_validate(&s));
    else CHECK(!memcmp(&s, &before, sizeof(s)));
    free(data);
    og_writer_free(&w);
}

/* ---------- Models, textures, sounds, and characters ---------- */

static void put_asset(OgWriter *out, uint8_t type, const OgWriter *raw) {
    uint8_t hash[32], *small = NULL;
    size_t small_len = 0;
    bool use = pick(2) && og_compress(raw->data, raw->len, &small, &small_len);
    og_hash(hash, raw->data, raw->len);
    og_put(out, "OGCA", 4);
    og_put_u16(out, 1);
    og_put_u8(out, type);
    og_put_u8(out, use ? 1 : 0);
    og_put_u32(out, OG_CONTENT_VERSION);
    og_put_u32(out, (uint32_t)raw->len);
    og_put_u32(out, (uint32_t)(use ? small_len : raw->len));
    og_put(out, hash, 32);
    og_put(out, use ? small : raw->data, use ? small_len : raw->len);
    og_free(small);
}

static void part_assets(void) {
    OgWriter raw, w;
    og_writer_init(&raw, 1 << 20);
    og_writer_init(&w, 1 << 21);
    uint32_t kind = pick(3);
    if (kind == 0) {
        og_put_u32(&raw, 4);
        og_put_u32(&raw, 2);
        for (int i = 0; i < 12; i++) og_put_u16(&raw, (uint16_t)(i * 40));
        static const uint8_t tris[2][10] = {{0, 0, 1, 0, 2, 0, 3, 200, 1, 0}, {0, 0, 2, 0, 3, 0, 9, 90, 2, 1}};
        og_put(&raw, tris, sizeof(tris));
    } else if (kind == 1) {
        static const uint8_t texels[CL_TEX_SIZE * CL_TEX_SIZE * 3] = {0};
        og_put_u8(&raw, OG_MAT_COUNT);
        og_put_u8(&raw, CL_TEX_SIZE);
        for (int i = 0; i < OG_MAT_COUNT; i++) {
            og_put_u32(&raw, 0x336699);
            og_put_u8(&raw, 255);
            og_put(&raw, texels, sizeof(texels));
        }
    } else {
        og_put_u32(&raw, 22050);
        og_put_u32(&raw, 300);
        for (int i = 0; i < 300; i++) og_put_u16(&raw, (uint16_t)(i * 97));
    }
    if (pick(8)) damage(&raw);
    put_asset(&w, (uint8_t)(kind + 1), &raw);
    if (!pick(4)) damage(&w);
    uint8_t *data = exact(w.data, w.len);
    if (kind == 0) {
        ClMesh m, copy;
        memset(&m, 0, sizeof(m));
        memset(&copy, 0, sizeof(copy));
        if (cl_mesh_decode(&m, data, w.len)) {
            for (uint32_t i = 0; i < m.tri_count; i++)
                for (int k = 0; k < 3; k++) CHECK(m.tris[i].v[k] < m.vertex_count);
            CHECK(cl_mesh_clone(&copy, &m));
        }
        cl_mesh_free(&m);
        cl_mesh_free(&copy);
    } else if (kind == 1) {
        static ClMaterials m;
        if (cl_materials_decode(&m, data, w.len)) CHECK(m.items[1].color <= 0xffffff);
    } else {
        ClSound s = {0};
        if (cl_sound_decode(&s, data, w.len)) CHECK(s.samples && s.count && s.sample_rate);
        cl_sound_free(&s);
    }
    free(data);
    og_writer_free(&w);
    og_writer_free(&raw);
}

static void part_entities(void) {
    static ClEntities *all;
    static OgWriter list;
    if (!all) {
        all = (ClEntities *)og_calloc(1, sizeof(*all));
        if (!all) exit(1);
        cl_entities_clear(all);
        for (uint64_t i = 1; i <= 5; i++) {
            CHECK(cl_entity_create(all, i * 1000) == i * 1000);
            CHECK(cl_entity_set_transform(all, i * 1000, (OgVec3){(double)i, 8, -2}, 0.5f));
        }
        all->mask[1] |= CL_COMP_CHARACTER;
        all->mask[2] |= CL_COMP_OWNER;
        og_copy(all->name[1], sizeof(all->name[1]), "Mia");
        og_writer_init(&list, 1 << 16);
        CHECK(cl_entities_encode(all, &list));
    }
    OgWriter w;
    og_writer_init(&w, 1 << 17);
    og_put(&w, list.data, list.len);
    if (pick(8)) damage(&w);
    uint8_t *data = exact(w.data, w.len);
    if (cl_entities_decode(all, data, w.len)) {
        uint64_t near[8];
        CHECK(all->count <= CL_MAX_ENTITIES);
        CHECK(cl_entities_query(all, (OgVec3){0, 8, 0}, 50, 0, near, 8) <= 8);
        for (uint32_t i = 0; i < all->count; i++) CHECK(cl_entity_find(all, all->id[i]) == (int)i);
    }
    free(data);
    og_writer_free(&w);
}

/* ---------- Text that people paste or servers send ---------- */

static void part_text(void) {
    static const char *const samples[] = {
        "192.168.1.20:27840", "localhost", "255.255.255.255:65535", "1.2.3.4",
        "https://example.test:8443/a/b?c=d", "http://127.0.0.1:8080/x", "http://[::1]:99/", "//host/path",
        "../up/./here?x", "/absolute", "?only=query", "https://user@host/", "1.20.300", "0.2.1-beta",
        "bin/opengame", "assets/..", "C:\\x", "con.txt", "18446744073709551615", "-42", "0x1f", "a seed",
        "og1i:0102030405060708", "og1a:00", "\xf0\x9f\x98\x80 \xc3\xa9 \xe2\x82\xac", "\xed\xa0\x80\xff"};
    const char *sample_text = samples[pick(OG_ARRAY_LEN(samples))];
    OgWriter w;
    og_writer_init(&w, 1 << 16);
    og_put(&w, sample_text, strlen(sample_text));
    if (pick(8)) damage(&w);
    while (w.len && memchr(w.data, 0, w.len)) *(uint8_t *)memchr(w.data, 0, w.len) = '0';
    og_put_u8(&w, 0);
    char *text = (char *)exact(w.data, w.len), out[2048];
    size_t len = w.len - 1;

    OgAddr a, b;
    if (og_addr_parse(text, 27840, &a)) {
        og_addr_format(a, out, sizeof(out));
        CHECK(og_addr_parse(out, 0, &b) && og_addr_equal(a, b));
    }
    OgpUrl base, url;
    CHECK(ogp_url_parse("https://example.test/dir/file?q", &base));
    if (ogp_url_parse(text, &url)) {
        CHECK(ogp_url_format(&url, out, sizeof(out)) && ogp_url_parse(out, &url));
        CHECK(!strpbrk(out, " \r\n\t"));
        CHECK(!strchr(url.host, '@') && !strpbrk(url.host, "/?#\\"));
    }
    if (ogp_url_redirect(&base, text, &url)) {
        CHECK(ogp_url_format(&url, out, sizeof(out)));
        CHECK(!strncmp(out, "https://", 8) && !strpbrk(out, " \r\n\t"));
    }
    if (up_url_valid(text)) CHECK(!strpbrk(text, " \r\n\t\\"));
    if (up_version_valid(text)) CHECK(up_version_cmp(text, text) == 0 && !strpbrk(text, "/\\:"));
    if (og_update_path_safe(text))
        CHECK(text[0] != '/' && !strpbrk(text, "\\:") && strcmp(text, "..") && !strstr(text, "../") &&
              !strstr(text, "/.."));
    long long number;
    uint64_t seed;
    if (cl_parse_int(text, -100, 100, &number)) CHECK(number >= -100 && number <= 100);
    (void)cl_parse_seed(text, &seed);
    uint8_t bytes[64];
    if (len / 2 <= sizeof(bytes)) (void)og_hex_decode(text, bytes, len / 2);
    free(text);

    /* Not terminated: the length alone has to be respected. */
    uint8_t *raw = exact(w.data, len);
    uint32_t cp;
    for (size_t pos = 0; pos < len;) {
        size_t n = ogp_utf8_decode((const char *)raw + pos, len - pos, &cp);
        CHECK(n <= len - pos);
        pos += n ? n : 1;
    }
    (void)ogp_utf8_valid((const char *)raw, len);
    free(raw);
    og_writer_free(&w);
}

static void part_compress(void) {
    static const char repeated[] = "abcabcabcabcabcdefdefdefdefghijklmnopqrstuvwxyz0000000000000000000000";
    uint8_t *small = NULL, *out = NULL;
    size_t small_len = 0;
    CHECK(og_compress((const uint8_t *)repeated, sizeof(repeated), &small, &small_len));
    OgWriter w;
    og_writer_init(&w, 1 << 16);
    og_put(&w, small, small_len);
    og_free(small);
    damage(&w);
    uint8_t *data = exact(w.data, w.len);
    if (og_decompress(data, w.len, pick(2) ? sizeof(repeated) : pick(400), &out)) CHECK(out != NULL);
    og_free(out);
    free(data);
    og_writer_free(&w);
}

int main(int argc, char **argv) {
    static const Part parts[] = {
        {"world", 4000, part_world},       {"bytes", BYTES, part_bytes},
        {"numbers", 4000, part_numbers},   {"limits", 1000, part_limits},
        {"delta", 4000, part_delta},
        {"import", 1500, part_import},     {"save", 60, part_save},
        {"manifest", 1500, part_manifest}, {"policy", 1000, part_policy},
        {"github", 20000, part_github},    {"records", 800, part_records},
        {"settings", 4000, part_settings}, {"assets", 3000, part_assets},
        {"entities", 4000, part_entities}, {"text", 40000, part_text},
        {"compress", 20000, part_compress}};
    if (!og_mkdirs(FOLDER) || !og_mkdirs(FOLDER "/save")) return 1;
    sample = (OgWorld *)og_alloc(sizeof(*sample));
    target = og_world_new();
    if (!sample || !target) return 1;
    sample_world(sample);
    return run_parts(parts, OG_ARRAY_LEN(parts), argc, argv);
}
