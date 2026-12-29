#include "../src/networking/internal.h"
#include "../src/updates/internal.h"

static int failures, checks;
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static char root[512];
static OgSession *sessions[4];
static OgIdentity signer, fork_signer;

static const char *path(const char *name) {
    static char buf[8][1024];
    static int i;
    i = (i + 1) % 8;
    og_path(buf[i], 1024, root, name);
    return buf[i];
}

static OgIdentity identity(unsigned n, const char *name) {
    OgIdentity id;
    uint8_t seed[32] = {0};
    seed[0] = (uint8_t)n;
    seed[1] = 77;
    og_identity_from_seed(&id, seed, name);
    return id;
}

static void pump(double seconds) {
    double end = og_time() + seconds, last = og_time();
    do {
        double now = og_time();
        for (int i = 0; i < 4; i++) if (sessions[i]) og_session_update(sessions[i], now - last);
        last = now;
        og_sleep_ms(2);
    } while (og_time() < end);
}

static OgSessionStats stats(OgSession *s) {
    OgSessionStats st;
    og_session_stats(s, &st);
    return st;
}

static bool wait_ready(OgSession *s) {
    double end = og_time() + 6;
    while (og_time() < end) {
        if (stats(s).ready) return true;
        if (og_session_incompatible(s)) return false;
        pump(0.01);
    }
    return false;
}

static bool wait_incompatible(OgSession *s) {
    double end = og_time() + 6;
    while (og_time() < end && !og_session_incompatible(s)) pump(0.01);
    return og_session_incompatible(s);
}

static bool wait_phase(OgSession *s, OgUpgradePhase phase, double timeout) {
    double end = og_time() + timeout;
    OgUpgradeStatus u;
    do {
        og_session_upgrade_status(s, &u);
        if (u.phase == phase) return true;
        pump(0.01);
    } while (og_time() < end);
    return false;
}

static void close_all(void) {
    for (int i = 3; i >= 0; i--) {
        og_session_destroy(sessions[i]);
        sessions[i] = NULL;
    }
}

typedef struct {
    OgSessionCompat c;
    uint8_t *manifest;
    size_t len;
} Release;

static const char payload[] = "fake executable payload";

static void make_release(Release *r, const OgNetwork *n, const OgIdentity *key, const char *version,
                         uint16_t pmin, uint16_t pmax, uint32_t security, uint32_t min_security) {
    memset(r, 0, sizeof(*r));
    r->c.network = *n;
    og_release_local(&r->c.release);
    og_copy(r->c.release.version, sizeof(r->c.release.version), version);
    r->c.release.protocol_min = pmin;
    r->c.release.protocol_max = pmax;
    r->c.release.security_level = security;
    r->c.release.min_security_level = min_security;
    if (!key) return;
    OgReleaseManifest *m = og_calloc(1, sizeof(*m));
    up_baseline(m);
    og_copy(m->version, sizeof(m->version), version);
    og_copy(m->network, sizeof(m->network), n->name);
    og_copy(m->executable, sizeof(m->executable), "opengame.exe");
    m->protocol_min = pmin;
    m->protocol_max = pmax;
    m->security_level = security;
    m->min_security_level = min_security;
    m->file_count = 1;
    OgReleaseFile *f = &m->files[0];
    og_copy(f->path, sizeof(f->path), "opengame.exe");
    f->kind = OG_RELEASE_RUNTIME;
    f->size = sizeof(payload);
    og_hash(f->hash, payload, sizeof(payload));
    f->chunk_count = 1;
    f->chunks = og_alloc(32);
    memcpy(f->chunks[0], f->hash, 32);
    m->total_size = f->size;
    CHECK(og_update_manifest_sign(m, key, &r->manifest, &r->len));
    uint8_t h[32];
    og_hash(h, r->manifest, r->len);
    og_release_from_manifest(&r->c.release, m, h);
    r->c.manifest = r->manifest;
    r->c.manifest_len = r->len;
    og_update_manifest_free(m);
    og_free(m);
}

static void free_release(Release *r) {
    og_free(r->manifest);
    memset(r, 0, sizeof(*r));
}

static OgSessionConfig config(const Release *r) {
    OgSessionConfig c;
    og_session_config_defaults(&c);
    c.port = 0;
    c.loopback_only = true;
    c.discovery = false;
    c.compat = r ? &r->c : NULL;
    return c;
}

static OgWorld *world(const OgIdentity *owner) {
    OgWorld *w = og_alloc(sizeof(OgWorld));
    if (!og_world_init(w, "Compat", 1234, owner)) exit(1);
    w->access = OG_ACCESS_PUBLIC;
    return w;
}

static OgSession *host(int slot, const OgIdentity *id, const Release *r, char *address) {
    OgWorld *w = world(id);
    OgSessionConfig c = config(r);
    sessions[slot] = og_session_create(w, NULL, id, &c);
    og_world_delete(w);
    CHECK(sessions[slot] && og_session_host(sessions[slot], 0));
    CHECK(og_session_address(sessions[slot], address, 512));
    return sessions[slot];
}

static OgSession *join(int slot, const char *address, const OgIdentity *id, const Release *r) {
    OgSessionConfig c = config(r);
    sessions[slot] = og_session_join(address, id, NULL, &c);
    return sessions[slot];
}

static void test_networks(void) {
    OgNetwork official, fork, renamed, dev;
    CHECK(og_network_init(&official, "opengame", signer.public_key));
    CHECK(og_network_init(&fork, "opengame", fork_signer.public_key));
    CHECK(og_network_init(&renamed, "myfork", fork_signer.public_key));
    CHECK(og_network_init(&dev, "opengame", NULL));
    CHECK(!og_network_equal(&official, &fork));
    CHECK(!og_network_equal(&fork, &renamed));
    CHECK(!og_network_equal(&official, &dev));
    CHECK(!og_network_init(&dev, "Bad Name", NULL));
    CHECK(og_network_discovery_port(&renamed, OG_DISCOVERY_PORT) != OG_DISCOVERY_PORT);

    OgIdentity a = identity(1, "A"), b = identity(2, "B"), c = identity(3, "C");
    Release ro, rf, rf2;
    make_release(&ro, &official, &signer, "0.2.0", 2, 4, 2, 1);
    make_release(&rf, &renamed, &fork_signer, "0.2.0", 2, 4, 2, 1);
    make_release(&rf2, &renamed, &fork_signer, "0.3.0", 3, 4, 2, 1);
    char addr[512], faddr[512];
    host(0, &a, &ro, addr);
    CHECK(join(1, addr, &b, &rf));
    CHECK(wait_incompatible(sessions[1]));
    CHECK(og_session_compat_result(sessions[1]) == OG_COMPAT_NETWORK);
    og_session_destroy(sessions[1]);
    sessions[1] = NULL;

    /* The fork operates its own network independently. */
    host(1, &b, &rf, faddr);
    CHECK(join(2, faddr, &c, &rf2));
    CHECK(wait_ready(sessions[2]));
    close_all();

    /* A peer claiming the official network with a foreign signature is refused. */
    Release forged;
    make_release(&forged, &official, &fork_signer, "0.2.0", 2, 4, 2, 1);
    OgSessionConfig fc = config(&forged);
    CHECK(og_session_join(addr, &b, NULL, &fc) == NULL);
    host(0, &a, &ro, addr);
    CHECK(join(1, addr, &b, &ro));
    /* Simulate a modified client that swaps in a forged manifest. */
    og_free(sessions[1]->manifest);
    sessions[1]->manifest = og_alloc(forged.len);
    memcpy(sessions[1]->manifest, forged.manifest, forged.len);
    sessions[1]->manifest_len = forged.len;
    sessions[1]->release = forged.c.release;
    /* The hello was already sent, so this is a mismatch or signature failure. */
    CHECK(wait_incompatible(sessions[1]));
    CHECK(!stats(sessions[1]).ready);
    close_all();

    /* Unsigned peers cannot join a signed network. */
    Release unsigned_r;
    make_release(&unsigned_r, &official, NULL, "0.2.0", 2, 4, 2, 1);
    OgWorld *w = world(&a);
    OgSessionConfig uc = config(&unsigned_r);
    sessions[0] = og_session_create(w, NULL, &a, &uc);
    og_world_delete(w);
    CHECK(sessions[0] && !og_session_host(sessions[0], 0));
    CHECK(og_session_compat_result(sessions[0]) == OG_COMPAT_UNSIGNED);
    close_all();

    free_release(&ro); free_release(&rf); free_release(&rf2); free_release(&forged);
}

static void test_versions(void) {
    OgNetwork n;
    og_network_init(&n, "opengame", signer.public_key);
    OgIdentity a = identity(1, "A"), b = identity(2, "B"), c = identity(3, "C");
    Release old_r, new_r, future_r, insecure;
    make_release(&old_r, &n, &signer, "0.2.0", 3, 3, 2, 2);
    make_release(&new_r, &n, &signer, "0.4.0", 3, 4, 3, 2);
    make_release(&future_r, &n, &signer, "0.9.0", 4, 4, 3, 2);
    make_release(&insecure, &n, &signer, "0.1.5", 3, 4, 1, 1);
    char addr[512];
    OgSession *h = host(0, &a, &new_r, addr);
    OgSession *p = join(1, addr, &b, &old_r);
    CHECK(p && wait_ready(p));
    CHECK(og_session_peer_protocol(h, b.public_key) == 3);
    CHECK(og_session_content(p) == OG_CONTENT_VERSION);

    OgAction place;
    memset(&place, 0, sizeof(place));
    place.type = OG_ACT_PLACE;
    place.x = 14; place.y = 8; place.z = 18;
    place.material = OG_MAT_WOOD;
    CHECK(og_session_action(h, &place));
    pump(0.4);
    CHECK(og_world_edit(og_session_world(p), OG_EDIT_BLOCK, 14, 8, 18) != NULL);

    CHECK(join(2, addr, &c, &insecure));
    CHECK(wait_incompatible(sessions[2]));
    CHECK(og_session_compat_result(sessions[2]) == OG_COMPAT_SECURITY);
    close_all();

    host(0, &a, &old_r, addr);
    CHECK(join(1, addr, &b, &future_r));
    CHECK(wait_incompatible(sessions[1]));
    CHECK(og_session_compat_result(sessions[1]) == OG_COMPAT_PROTOCOL);
    OgReleaseInfo remote;
    CHECK(og_session_remote_release(sessions[1], &remote) && remote.protocol_max == 3);
    close_all();

    /* Legacy protocol 2 remains usable on the development network. */
    OgNetwork dev;
    og_network_init(&dev, "opengame", NULL);
    Release legacy, current;
    make_release(&legacy, &dev, NULL, "0.1.0", 2, 2, 1, 1);
    make_release(&current, &dev, NULL, "0.2.0", 2, 4, 2, 1);
    h = host(0, &a, &current, addr);
    p = join(1, addr, &b, &legacy);
    CHECK(p && wait_ready(p));
    CHECK(og_session_peer_protocol(h, b.public_key) == 2);
    close_all();

    /* Content negotiation. */
    OgReleaseInfo x = current.c.release, y = current.c.release;
    x.content_min = 2; x.content_max = 4;
    y.content_min = 3; y.content_max = 5;
    CHECK(og_compat_content(&x, &y) == 4);
    y.content_min = 5;
    CHECK(og_compat_check(&dev, &x, &y, NULL) == OG_COMPAT_CONTENT);

    free_release(&old_r); free_release(&new_r); free_release(&future_r); free_release(&insecure);
}

static void test_policy(void) {
    OgNetwork n;
    og_network_init(&n, "opengame", signer.public_key);
    OgIdentity a = identity(1, "A"), b = identity(2, "B"), c = identity(3, "C");
    Release r1, r2, bad;
    make_release(&r1, &n, &signer, "0.3.0", 3, 4, 3, 1);
    make_release(&r2, &n, &signer, "0.3.1", 3, 4, 3, 1);
    make_release(&bad, &n, &signer, "0.2.5", 3, 4, 2, 1);
    char addr[512];
    OgSession *h = host(0, &a, &r1, addr);
    OgSession *p = join(1, addr, &b, &r2);
    OgSession *q = join(2, addr, &c, &bad);
    CHECK(wait_ready(p) && wait_ready(q));
    pump(0.2);

    OgSecurityPolicy pol;
    memset(&pol, 0, sizeof(pol));
    pol.sequence = 2;
    pol.min_security_level = 3;
    pol.revoked_count = 1;
    memcpy(pol.revoked[0], bad.c.release.release_hash, 32);
    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(!og_policy_sign(&pol, &n, &fork_signer, &data, &len));
    CHECK(og_policy_sign(&pol, &n, &signer, &data, &len));
    CHECK(og_session_set_policy(p, data, len));
    CHECK(!og_session_set_policy(p, data, len));
    pump(0.5);
    CHECK(og_session_policy(h)->sequence == 2);
    CHECK(wait_incompatible(q));
    CHECK(stats(h).connected_peers == 1);

    OgSecurityPolicy older = pol;
    older.sequence = 1;
    older.min_security_level = 1;
    uint8_t *od = NULL;
    size_t ol = 0;
    CHECK(og_policy_sign(&older, &n, &signer, &od, &ol));
    CHECK(!og_session_set_policy(h, od, ol));
    og_free(od);
    og_free(data);
    close_all();
    free_release(&r1); free_release(&r2); free_release(&bad);
}

static void test_upgrade_and_migration(void) {
    OgNetwork n;
    og_network_init(&n, "opengame", signer.public_key);
    OgIdentity a = identity(1, "A"), b = identity(2, "B"), c = identity(3, "C");
    Release cur, next;
    make_release(&cur, &n, &signer, "0.2.0", 3, 4, 2, 1);
    make_release(&next, &n, &signer, "0.3.0", 3, 4, 2, 1);
    char addr[512];
    OgSession *h = host(0, &a, &cur, addr);
    OgSession *p = join(1, addr, &b, &cur);
    OgSession *q = join(2, addr, &c, &cur);
    CHECK(wait_ready(p) && wait_ready(q));
    pump(0.3);

    CHECK(og_session_upgrade_propose(h, "0.3.0"));
    CHECK(wait_phase(p, OG_UPGRADE_PREPARING, 3) && wait_phase(q, OG_UPGRADE_PREPARING, 3));
    og_session_upgrade_abort(h);
    CHECK(wait_phase(p, OG_UPGRADE_ABORTED, 3));

    CHECK(og_session_upgrade_propose(h, "0.3.0"));
    CHECK(wait_phase(p, OG_UPGRADE_PREPARING, 3) && wait_phase(q, OG_UPGRADE_PREPARING, 3));
    CHECK(og_session_upgrade_ready(h, true));
    CHECK(og_session_upgrade_ready(p, true));
    CHECK(og_session_upgrade_ready(q, true));

    for (int round = 0; round < 2; round++) {
        int slot = -1;
        double end = og_time() + 5;
        while (slot < 0 && og_time() < end) {
            for (int i = 1; i <= 2; i++) {
                OgUpgradeStatus u;
                og_session_upgrade_status(sessions[i], &u);
                if (u.phase == OG_UPGRADE_RESTART) slot = i;
            }
            if (slot < 0) pump(0.01);
        }
        CHECK(slot > 0);
        if (slot < 0) break;
        OgUpgradeStatus other;
        og_session_upgrade_status(sessions[3 - slot], &other);
        CHECK(other.phase != OG_UPGRADE_RESTART);
        OgResume r, back;
        CHECK(og_session_prepare_restart(sessions[slot], &r));
        CHECK(og_resume_write(root, &r) && og_resume_take(root, &back));
        CHECK(!og_resume_take(root, &r));
        og_session_destroy(sessions[slot]);
        OgSessionConfig cfg = config(&next);
        sessions[slot] = og_session_resume(&back, slot == 1 ? &b : &c, NULL, &cfg);
        CHECK(sessions[slot] && wait_ready(sessions[slot]));
    }
    CHECK(wait_phase(h, OG_UPGRADE_RESTART, 5));
    pump(0.3);

    /* The host hands off coordination and rejoins after restarting. */
    OgResume r;
    CHECK(og_session_prepare_restart(h, &r));
    CHECK(!r.hosting && !og_is_zero(r.host_key, 32));
    og_session_destroy(h);
    sessions[0] = NULL;
    pump(1.0);
    OgSession *successor = og_equal(r.host_key, b.public_key, 32) ? sessions[1] : sessions[2];
    CHECK(stats(successor).coordinator);
    OgSessionConfig cfg = config(&next);
    sessions[0] = og_session_resume(&r, &a, NULL, &cfg);
    CHECK(sessions[0] && wait_ready(sessions[0]));
    CHECK(!stats(sessions[0]).coordinator);
    close_all();
    free_release(&cur); free_release(&next);
}

static void test_saves(void) {
    OgIdentity a = identity(1, "A");
    OgWorld *w = world(&a);
    char dir[1024];
    og_copy(dir, sizeof(dir), path("worlds/one"));
    OgPersistence *p = og_persistence_create(dir, w, 0);
    CHECK(p != NULL);
    /* Civilization state is stored in the extended format. */
    CHECK(og_persistence_format(dir) == OG_SAVE_EXTENDED);
    w->members[0].life.cash = 4321;
    w->sequence++;
    w->content_version = OG_CONTENT_VERSION;
    uint8_t ext[] = {7, 0, 2, 0, 0xaa, 0xbb};
    memcpy(w->extensions, ext, sizeof(ext));
    w->extension_len = sizeof(ext);
    CHECK(og_persistence_set_format(p, OG_SAVE_EXTENDED));
    CHECK(og_persistence_checkpoint(p, w));
    og_persistence_close(p);
    CHECK(og_persistence_format(dir) == OG_SAVE_EXTENDED);

    OgWorld *l = og_world_new();
    p = og_persistence_open(dir, l, 0);
    CHECK(p && l->extension_len == sizeof(ext) && !memcmp(l->extensions, ext, sizeof(ext)));
    l->members[0].life.cash = 5000;
    l->sequence++;
    CHECK(og_persistence_record(p, l));
    og_persistence_close(p);

    OgUpdateRelease *target = og_calloc(1, sizeof(*target));
    target->save_read_min = 1;
    target->save_read_max = 2;
    char error[160];
    CHECK(!og_saves_prepare_rollback(path("worlds"), target, error, sizeof(error)));
    CHECK(og_persistence_format(dir) == OG_SAVE_EXTENDED);
    target->save_read_max = OG_SAVE_VERSION;
    CHECK(og_saves_prepare_rollback(path("worlds"), target, error, sizeof(error)));
    CHECK(og_persistence_format(dir) == OG_SAVE_VERSION);
    CHECK(og_persistence_format(path("worlds/one/backup-pre-rollback")) == OG_SAVE_EXTENDED);
    p = og_persistence_open(dir, l, 0);
    CHECK(p && l->members[0].life.cash == 5000 && l->extension_len == 0);
    og_persistence_close(p);

    /* Unknown required extensions are treated as a future format. */
    OgWriter out;
    og_writer_init(&out, OG_WORLD_BYTES);
    CHECK(og_world_encode_format(l, &out, OG_SAVE_EXTENDED));
    og_put_u16(&out, 0x8000 | 9);
    og_put_u16(&out, 0);
    CHECK(og_world_is_future(out.data, out.len));
    CHECK(!og_world_decode(l, out.data, out.len));
    og_writer_free(&out);

    /* World network binding. */
    OgNetwork n1, n2;
    og_network_init(&n1, "opengame", signer.public_key);
    og_network_init(&n2, "fork", fork_signer.public_key);
    OgReleaseInfo info;
    og_release_local(&info);
    CHECK(og_binding_claim(dir, &n1, &info, NULL) == OG_COMPAT_OK);
    CHECK(og_binding_claim(dir, &n2, &info, NULL) == OG_COMPAT_NETWORK);
    p = og_persistence_open(dir, l, 0);
    Release other;
    make_release(&other, &n2, &fork_signer, "0.2.0", 3, 4, 2, 1);
    OgSessionConfig cfg = config(&other);
    CHECK(p && og_session_create(l, p, &a, &cfg) == NULL);
    free_release(&other);
    og_persistence_close(p);
    CHECK(og_persistence_delete(dir));
    CHECK(!og_file_exists(path("worlds/one/backup-pre-rollback")));

    og_free(target);
    og_world_delete(l);
    og_world_delete(w);
}

static void install(const char *inst, const Release *r) {
    UpRelease *u = og_calloc(1, sizeof(*u));
    CHECK(up_release_decode(u, r->manifest, r->len, signer.public_key));
    char dir[UP_PATH], files[UP_PATH], file[UP_PATH];
    up_release_path(dir, inst, u->id, NULL);
    up_join(files, sizeof(files), dir, "files");
    CHECK(og_mkdirs(files));
    up_join(file, sizeof(file), files, "opengame.exe");
    CHECK(og_file_write_atomic(file, payload, sizeof(payload), false));
    up_join(file, sizeof(file), dir, "manifest.ogm");
    CHECK(og_file_write_atomic(file, r->manifest, r->len, false));
    up_release_free(u);
    og_free(u);
}

static void test_installed(void) {
    OgNetwork n;
    og_network_init(&n, "opengame", signer.public_key);
    Release r1, r2, r3;
    make_release(&r1, &n, &signer, "0.2.0", 3, 3, 2, 1);
    make_release(&r2, &n, &signer, "0.3.0", 3, 4, 2, 1);
    make_release(&r3, &n, &signer, "0.4.0", 4, 4, 2, 1);
    char src[1024], inst[1024], exe[1024];
    og_copy(src, sizeof(src), path("src"));
    og_copy(inst, sizeof(inst), path("install"));
    og_copy(exe, sizeof(exe), path("src/opengame.exe"));
    CHECK(og_mkdirs(src) && og_file_write_atomic(exe, payload, sizeof(payload), false));
    CHECK(up_prepare_root(inst));
    install(inst, &r3);
    UpState st;
    memset(&st, 0, sizeof(st));
    UpRelease *u = og_calloc(1, sizeof(*u));
    CHECK(up_release_decode(u, r3.manifest, r3.len, signer.public_key));
    og_copy(st.current, sizeof(st.current), u->id);
    memcpy(st.current_hash, u->hash, 32);
    og_copy(st.highest, sizeof(st.highest), "0.4.0");
    CHECK(up_state_write(inst, &st));
    up_release_free(u);
    og_free(u);
    install(inst, &r1);
    install(inst, &r2);

    OgInstalledReleases *list = og_alloc(sizeof(*list));
    CHECK(og_installed_list(inst, &n, list) && list->count == 3);
    CHECK(!strcmp(list->releases[0].version, "0.4.0"));
    int i = og_installed_select(list, &n, &r1.c.release, 0, NULL);
    CHECK(i == 1);
    CHECK(og_installed_select(list, &n, NULL, 99, NULL) == -1);
    if (i >= 0) {
        CHECK(og_installed_activate(inst, &n, list->releases[i].id));
        OgUpdateRelease *active = og_alloc(sizeof(*active));
        UpState now;
        CHECK(up_state_read(inst, &now) == 1 && !strcmp(now.current, list->releases[i].id));
        *active = list->releases[i];
        OgLocalRelease *local = og_alloc(sizeof(*local));
        CHECK(og_local_release_load(local, &n, active->executable, NULL));
        CHECK(local->verified && og_local_release_verify_payload(local));
        og_local_release_free(local);
        CHECK(og_installed_same_runtime(inst, &n, list->releases[0].id, list->releases[1].id));
        CHECK(!og_installed_verify_file(inst, &n, active->id, "opengame.exe", payload, sizeof(payload)));
        CHECK(og_file_write_atomic(active->executable, "tampered", 8, false));
        CHECK(!og_local_release_load(local, &n, active->executable, NULL));
        og_local_release_free(local);
        og_free(local);
        og_free(active);
    }
    CHECK(og_installed_list(inst, &n, list) && list->count == 2);

    char bundled[1024];
    og_copy(bundled, sizeof(bundled), path("bundled.exe"));
    CHECK(og_release_attach(exe, r1.manifest, r1.len, signer.public_key, bundled));
    OgLocalRelease *local = og_alloc(sizeof(*local));
    CHECK(og_local_release_load(local, &n, bundled, NULL) && !strcmp(local->info.version, "0.2.0"));
    og_local_release_free(local);
    og_free(local);
    og_free(list);
    free_release(&r1); free_release(&r2); free_release(&r3);
}

int main(void) {
    const char *tmp = getenv("TEMP");
    if (!tmp) tmp = getenv("TMPDIR");
    if (!tmp) tmp = "/tmp";
    uint8_t rnd[8];
    char hex[17];
    og_random(rnd, sizeof(rnd));
    og_hex_encode(rnd, sizeof(rnd), hex);
    snprintf(root, sizeof(root), "%s/og-compat-%s", tmp, hex);
    CHECK(og_mkdirs(root));
    signer = identity(100, "signer");
    fork_signer = identity(101, "fork");
    test_networks();
    test_versions();
    test_policy();
    test_upgrade_and_migration();
    test_saves();
    test_installed();
    up_remove_tree(root);
    printf("compat: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
