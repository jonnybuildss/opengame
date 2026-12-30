#include "../src/updates/discovery.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #x); \
    exit(1); } } while (0)

#define MAX_RESOURCES 96

typedef struct {
    char url[1024];
    uint8_t *data;
    size_t len;
} Resource;

typedef struct {
    char url[1024];
    uint64_t offset;
} Request;

static Resource resources[MAX_RESOURCES];
static Request requests[512];
static size_t resource_count, request_count;
static bool interrupt_download, ignore_ranges, corrupt_primary, block_fallback;
static uint64_t served_before_interrupt;
static char temp[512];
static OgIdentity signing, other_key;
static OgUpdater *cancel_target;

typedef struct {
    uint8_t *data;
    size_t len;
    OgReleaseManifest *m;
} Package;

static void path_of(char *out, const char *a, const char *b) {
    CHECK(og_path(out, UP_PATH, a, b));
}

static void write_file(const char *path, const void *data, size_t len) {
    CHECK(up_parent_mkdir(path));
    CHECK(og_file_write_atomic(path, data, len, false));
}

static void clear_resources(void) {
    for (size_t i = 0; i < resource_count; i++) og_free(resources[i].data);
    resource_count = request_count = 0;
}

static void add_resource(const char *url, const void *data, size_t len) {
    Resource *r = NULL;
    for (size_t i = 0; i < resource_count; i++)
        if (!strcmp(resources[i].url, url)) r = &resources[i];
    if (r) og_free(r->data);
    else {
        CHECK(resource_count < MAX_RESOURCES);
        r = &resources[resource_count++];
    }
    CHECK(og_copy(r->url, sizeof(r->url), url));
    r->data = og_alloc(len ? len : 1);
    CHECK(r->data);
    if (len) memcpy(r->data, data, len);
    r->len = len;
}

static bool mock_http_get(const char *url, uint64_t offset, OgHttpCallback cb, void *user) {
    if (request_count < OG_ARRAY_LEN(requests)) {
        og_copy(requests[request_count].url, sizeof(requests[0].url), url);
        requests[request_count++].offset = offset;
    }
    Resource *r = NULL;
    for (size_t i = 0; i < resource_count; i++)
        if (!strcmp(resources[i].url, url)) r = &resources[i];
    if (!r || (block_fallback && strstr(url, ".bin"))) {
        (void)cb(user, 404, NULL, 0);
        return false;
    }
    size_t n = strlen(url);
    bool content = n > 4 && !strcmp(url + n - 4, ".bin");
    int status = offset && !ignore_ranges ? 206 : 200;
    size_t pos = status == 206 ? (size_t)offset : 0;
    if (pos > r->len) return false;
    if (!r->len) return cb(user, status, NULL, 0);

    uint8_t buf[8192];
    while (pos < r->len) {
        size_t count = OG_MIN(sizeof(buf), r->len - pos);
        memcpy(buf, r->data + pos, count);
        if (content && corrupt_primary && strstr(url, "https://primary.test/"))
            buf[0] ^= 0x5a;
        if (!cb(user, status, buf, count)) return false;
        pos += count;
        if (content && interrupt_download) {
            served_before_interrupt += count;
            if (served_before_interrupt >= OG_UPDATE_CHUNK) {
                interrupt_download = false;
                block_fallback = true;
                if (cancel_target) og_update_cancel(cancel_target);
                return false;
            }
        }
    }
    return true;
}

static size_t count_requests(const char *part) {
    size_t n = 0;
    for (size_t i = 0; i < request_count; i++)
        if (strstr(requests[i].url, part)) n++;
    return n;
}

static uint8_t *pattern(size_t len, unsigned seed) {
    uint8_t *p = og_alloc(len ? len : 1);
    CHECK(p);
    uint32_t x = seed * 2654435761u + 1;
    for (size_t i = 0; i < len; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        p[i] = (uint8_t)x;
    }
    return p;
}

static void set_file(OgReleaseFile *f, const char *path, OgReleaseFileKind kind,
                     const uint8_t *data, size_t len) {
    memset(f, 0, sizeof(*f));
    CHECK(og_copy(f->path, sizeof(f->path), path));
    f->kind = kind;
    f->size = len;
    og_hash(f->hash, data, len);
    f->chunk_count = up_chunk_count(len);
    if (f->chunk_count) {
        f->chunks = og_calloc(f->chunk_count, 32);
        CHECK(f->chunks);
        for (uint32_t i = 0; i < f->chunk_count; i++)
            og_hash(f->chunks[i], data + (size_t)i * OG_UPDATE_CHUNK, up_chunk_len(f, i));
    }
}

/* Build a release and publish its files to both mock HTTP servers.
 * generation 0: initial
 * generation 1: changed executable chunks and assets
 * generation 2: further changes
 */
static Package make_package(const char *version, unsigned generation, const char *source) {
    Package p;
    memset(&p, 0, sizeof(p));
    p.m = og_calloc(1, sizeof(*p.m));
    CHECK(p.m);
    OgReleaseManifest *m = p.m;
    og_copy(m->version, sizeof(m->version), version);
    og_copy(m->platform, sizeof(m->platform), og_platform_name());
    og_copy(m->executable, sizeof(m->executable), "opengame.exe");
    m->protocol_min = OG_PROTOCOL_MIN;
    m->protocol_max = OG_PROTOCOL_MAX;
    m->upgrade_protocol_min = OG_PROTOCOL_MIN;
    m->upgrade_protocol_max = OG_PROTOCOL_MAX;
    m->content_version = OG_CONTENT_VERSION;
    m->save_read_min = 1;
    m->save_read_max = m->save_write = OG_SAVE_VERSION;

    const char *names[] = {
        "opengame.exe", "assets/common.bin", "assets/changed.bin",
        "config/default.cfg", "assets/empty.bin"
    };
    size_t sizes[] = {3 * OG_UPDATE_CHUNK + 123, 2 * OG_UPDATE_CHUNK,
                      3 * OG_UPDATE_CHUNK + 17, 20, 0};
    m->file_count = 5;
    for (uint32_t i = 0; i < m->file_count; i++) {
        uint8_t *data = pattern(sizes[i], i + 1);
        if (generation && (i == 0 || i == 2)) {
            size_t start = i == 0 ? OG_UPDATE_CHUNK : 0;
            for (size_t j = start; j < sizes[i]; j++)
                data[j] ^= (uint8_t)(generation + 0x31);
        }
        OgReleaseFileKind kind = i == 0 ? OG_RELEASE_RUNTIME :
                                 i == 3 ? OG_RELEASE_CONFIG : OG_RELEASE_ASSET;
        set_file(&m->files[i], names[i], kind, data, sizes[i]);
        m->total_size += sizes[i];

        char hex[65], url[1024], local[UP_PATH];
        og_hex_encode(m->files[i].hash, 32, hex);
        snprintf(url, sizeof(url), "https://primary.test/og-%s.bin", hex);
        add_resource(url, data, sizes[i]);
        snprintf(url, sizeof(url), "https://mirror.test/og-%s.bin", hex);
        add_resource(url, data, sizes[i]);
        if (source) {
            path_of(local, source, names[i]);
            write_file(local, data, sizes[i]);
        }
        og_free(data);
    }
    CHECK(og_update_manifest_sign(m, &signing, &p.data, &p.len));
    return p;
}

static void free_package(Package *p) {
    og_update_manifest_free(p->m);
    og_free(p->m);
    og_free(p->data);
    memset(p, 0, sizeof(*p));
}

static void publish(const Package *p, const char *base) {
    char url[1024];
    snprintf(url, sizeof(url), "%s/opengame-%s.manifest", base, og_platform_name());
    add_resource(url, p->data, p->len);
}

static void publish_github(const Package *p) {
    char json[2048];
    int n = snprintf(json, sizeof(json),
        "{\"url\":\"https://api.github.com/repos/jonnybuildss/opengame/releases/1\","
        "\"tag_name\":\"v%s\",\"draft\":false,\"prerelease\":false,"
        "\"body\":\"Release notes\\n\\u2603\",\"assets\":["
        "{\"name\":\"unrelated\",\"browser_download_url\":\"https://primary.test/unrelated\"},"
        "{\"name\":\"opengame-%s.manifest\",\"size\":%u,"
        "\"browser_download_url\":\"https://primary.test/opengame-%s.manifest\"}]}",
        p->m->version, og_platform_name(), (unsigned)p->len, og_platform_name());
    CHECK(n > 0 && (size_t)n < sizeof(json));
    add_resource(OG_UPDATE_OFFICIAL_URL, json, (size_t)n);
    publish(p, "https://primary.test");
}

static OgUpdateConfig config_for(const char *install) {
    OgUpdateConfig c;
    og_update_config_defaults(&c, install);
    c.has_key = true;
    memcpy(c.public_key, signing.public_key, 32);
    c.automatic = false;
    c.auto_download = false;
    c.download_kbps = 0;
    og_copy(c.mirror_url, sizeof(c.mirror_url), "https://mirror.test");
    return c;
}

static OgUpdateStatus wait_update(OgUpdater *u) {
    double start = og_time();
    while (og_update_busy(u)) {
        if (og_time() - start > 30) {
            fprintf(stderr, "timed out waiting for updater\n");
            exit(1);
        }
        og_sleep_ms(2);
    }
    OgUpdateStatus s;
    og_update_status(u, &s);
    return s;
}

static OgUpdateStatus check(OgUpdater *u, bool force) {
    CHECK(og_update_check(u, force));
    return wait_update(u);
}

static OgUpdateStatus download(OgUpdater *u) {
    CHECK(og_update_download(u));
    return wait_update(u);
}

static void expect_version(const char *install, const char *version) {
    OgUpdateRelease r;
    CHECK(og_update_active_release(install, signing.public_key, &r));
    CHECK(!strcmp(r.version, version));
}

static void resign(uint8_t *data, size_t len, const OgIdentity *key) {
    CHECK(len >= 64);
    og_sign(key, UP_DOMAIN, data, len - 64, data + len - 64);
}

static bool decodes(const uint8_t *data, size_t len, const uint8_t key[32]) {
    OgReleaseManifest *m = og_alloc(sizeof(*m));
    CHECK(m);
    bool ok = og_update_manifest_decode(data, len, key, m);
    if (ok) og_update_manifest_free(m);
    og_free(m);
    return ok;
}

static size_t find_bytes(const uint8_t *data, size_t len, const void *needle, size_t n) {
    for (size_t i = 0; i + n <= len; i++)
        if (!memcmp(data + i, needle, n)) return i;
    CHECK(false);
    return 0;
}

/* Replace a path with another path of equal length and sign the result. */
static void test_bad_path(Package *p, const char *replacement) {
    const char *original = "assets/common.bin";
    CHECK(strlen(original) == strlen(replacement));
    size_t at = find_bytes(p->data, p->len, original, strlen(original));
    memcpy(p->data + at, replacement, strlen(original));
    resign(p->data, p->len, &signing);
    CHECK(!decodes(p->data, p->len, signing.public_key));
    memcpy(p->data + at, original, strlen(original));
    resign(p->data, p->len, &signing);
}

static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void test_manifests(void) {
    Package p = make_package("1.1.0", 1, NULL);
    CHECK(decodes(p.data, p.len, signing.public_key));
    CHECK(!decodes(p.data, p.len, other_key.public_key));
    uint8_t zero[32] = {0};
    CHECK(!decodes(p.data, p.len, zero));

    p.data[20] ^= 1;
    CHECK(!decodes(p.data, p.len, signing.public_key));
    p.data[20] ^= 1;
    p.data[p.len - 1] ^= 1;
    CHECK(!decodes(p.data, p.len, signing.public_key));
    p.data[p.len - 1] ^= 1;
    CHECK(!decodes(p.data, p.len - 1, signing.public_key));

    test_bad_path(&p, "../assets/commonX");
    test_bad_path(&p, "/assets/common.bi");
    test_bad_path(&p, "C:/assets/commonX");
    test_bad_path(&p, "assets\\common.bin");
    test_bad_path(&p, "assets//common.bi");
    test_bad_path(&p, "assets/NUL.txt/xx");
    test_bad_path(&p, "assets/common.bi:");
    test_bad_path(&p, "assets/common.bi.");

    CHECK(og_update_path_safe("assets/terrain/tile.bin"));
    CHECK(!og_update_path_safe(""));
    CHECK(!og_update_path_safe(".."));
    CHECK(!og_update_path_safe("a/../b"));
    CHECK(!og_update_path_safe("a/./b"));
    CHECK(!og_update_path_safe("a/"));
    CHECK(!og_update_path_safe("\\\\server\\share"));
    CHECK(!og_update_path_safe("file:stream"));
    CHECK(!og_update_path_safe("COM1"));
    CHECK(!og_update_path_safe("assets/lpt9.txt"));
    CHECK(!og_update_path_safe("assets/trailing "));

    /* Duplicate, case-insensitive duplicate, and file/directory collision. */
    char saved[OG_UPDATE_PATH_MAX];
    og_copy(saved, sizeof(saved), p.m->files[2].path);
    const char *duplicates[] = {"assets/common.bin", "ASSETS/COMMON.BIN"};
    for (size_t i = 0; i < OG_ARRAY_LEN(duplicates); i++) {
        og_copy(p.m->files[2].path, sizeof(p.m->files[2].path), duplicates[i]);
        uint8_t *out = NULL;
        size_t len = 0;
        CHECK(!og_update_manifest_sign(p.m, &signing, &out, &len));
        const char *changed = "assets/changed.bin";
        size_t at = find_bytes(p.data, p.len, changed, strlen(changed));
        size_t old_len = strlen(changed), new_len = strlen(duplicates[i]);
        CHECK(at >= 2 && new_len <= old_len);
        uint8_t *modified = og_alloc(p.len);
        CHECK(modified);
        memcpy(modified, p.data, at);
        modified[at - 2] = (uint8_t)new_len;
        modified[at - 1] = 0;
        memcpy(modified + at, duplicates[i], new_len);
        memcpy(modified + at + new_len, p.data + at + old_len, p.len - at - old_len);
        size_t modified_len = p.len - old_len + new_len;
        resign(modified, modified_len, &signing);
        CHECK(!decodes(modified, modified_len, signing.public_key));
        og_free(modified);
    }
    og_copy(p.m->files[2].path, sizeof(p.m->files[2].path), saved);

    /* Locate the size field following the first file's kind byte. */
    const char *exe = "opengame.exe";
    size_t at = find_bytes(p.data, p.len, exe, strlen(exe));
    /* The first occurrence is the manifest executable field. */
    at = at + strlen(exe);
    at += find_bytes(p.data + at, p.len - at, exe, strlen(exe));
    at += strlen(exe) + 1;
    uint64_t original_size = p.m->files[0].size;
    put64(p.data + at, (uint64_t)OG_UPDATE_MAX_SIZE + 1);
    resign(p.data, p.len, &signing);
    CHECK(!decodes(p.data, p.len, signing.public_key));
    put64(p.data + at, original_size);
    resign(p.data, p.len, &signing);
    CHECK(decodes(p.data, p.len, signing.public_key));

    p.m->files[1].kind = OG_RELEASE_ASSET;
    og_copy(p.m->files[1].path, sizeof(p.m->files[1].path), "assets/library.dll");
    uint8_t *out = NULL;
    size_t len = 0;
    CHECK(!og_update_manifest_sign(p.m, &signing, &out, &len));

    CHECK(up_version_cmp("1.10.0", "1.9.9") > 0);
    CHECK(!up_version_valid("01.0.0"));
    CHECK(!up_version_valid("1.0"));
    CHECK(!up_version_valid("1.0.0/.."));
    free_package(&p);
    puts("manifest validation: ok");
}

static void resign_package(Package *p) {
    og_free(p->data);
    p->data = NULL;
    CHECK(og_update_manifest_sign(p->m, &signing, &p->data, &p->len));
}

typedef struct {
    OgUpdater *server;
    unsigned calls;
    bool corrupt;
} PeerContext;

static bool fetch_peer(void *user, const uint8_t hash[32], uint8_t *out, size_t len) {
    PeerContext *p = user;
    size_t got = 0;
    p->calls++;
    bool ok = og_update_get_chunk(p->server, hash, out, len, &got) && got == len;
    if (ok && p->corrupt) out[0] ^= 0xff;
    return ok;
}

static void initialize(const char *install, const char *source, Package *initial) {
    CHECK(og_update_initialize(install, source, initial->data, initial->len, signing.public_key));
    CHECK(!og_update_initialize(install, source, initial->data, initial->len, signing.public_key));
    expect_version(install, initial->m->version);
}

static void test_lifecycle(void) {
    char install[UP_PATH], source[UP_PATH];
    path_of(install, temp, "install");
    path_of(source, temp, "source");
    Package initial = make_package("1.0.0", 0, source);
    initialize(install, source, &initial);
    Package next = make_package("1.1.0", 1, NULL);
    publish_github(&next);

    OgUpdateConfig c = config_for(install);
    OgUpdateConfig disabled = c;
    disabled.has_key = false;
    OgUpdater *u = og_update_create(&disabled);
    CHECK(u);
    OgUpdateStatus s;
    og_update_status(u, &s);
    CHECK(s.state == OG_UPDATE_DISABLED);
    CHECK(!og_update_check(u, true));
    CHECK(!og_update_download(u));
    CHECK(!og_update_install(u));
    CHECK(!og_update_rollback(u));
    og_update_destroy(u);

    u = og_update_create(&c);
    CHECK(u);

    /* Tampered primary and mirror manifests must both be rejected. */
    next.data[15] ^= 1;
    publish(&next, "https://primary.test");
    publish(&next, "https://mirror.test");
    s = check(u, true);
    CHECK(s.state == OG_UPDATE_ERROR);
    CHECK(!og_update_download(u));
    CHECK(!og_update_install(u));
    expect_version(install, "1.0.0");
    next.data[15] ^= 1;
    publish_github(&next);
    publish(&next, "https://mirror.test");

    /* A non-forced check respects persisted failure backoff. */
    size_t before = request_count;
    s = check(u, false);
    CHECK(s.state == OG_UPDATE_ERROR);
    CHECK(request_count == before);

    s = check(u, true);
    CHECK(s.state == OG_UPDATE_AVAILABLE);
    CHECK(!strcmp(s.version, "1.1.0"));

    before = request_count;
    s = check(u, false);
    CHECK(s.state == OG_UPDATE_AVAILABLE);
    CHECK(request_count == before);

    /* Interrupt after a complete chunk and resume in a new updater instance. */
    interrupt_download = true;
    served_before_interrupt = 0;
    s = download(u);
    CHECK(s.state == OG_UPDATE_ERROR);
    CHECK(!og_update_install(u));
    expect_version(install, "1.0.0");
    block_fallback = false;
    og_update_destroy(u);

    u = og_update_create(&c);
    CHECK(u);
    og_update_status(u, &s);
    CHECK(s.state == OG_UPDATE_AVAILABLE);
    request_count = 0;
    s = download(u);
    CHECK(s.state == OG_UPDATE_STAGED);
    CHECK(s.downloaded == s.total);

    char hex[65];
    og_hex_encode(next.m->files[0].hash, 32, hex);
    bool resumed = false;
    for (size_t i = 0; i < request_count; i++) {
        if (strstr(requests[i].url, hex)) {
            /* The first executable chunk was reused; the second was downloaded
             * before interruption, so recovery starts at the third chunk. */
            CHECK(requests[i].offset == 2 * OG_UPDATE_CHUNK);
            resumed = true;
        }
    }
    CHECK(resumed);
    og_hex_encode(next.m->files[1].hash, 32, hex);
    CHECK(count_requests(hex) == 0);

    /* Tampering with staged content prevents installation. */
    char staged[UP_PATH];
    path_of(staged, install, "staging/files/assets/changed.bin");
    uint8_t *saved = NULL;
    size_t saved_len = 0;
    CHECK(og_file_read(staged, &saved, &saved_len, OG_UPDATE_MAX_SIZE));
    saved[0] ^= 1;
    write_file(staged, saved, saved_len);
    CHECK(!og_update_install(u));
    expect_version(install, "1.0.0");
    saved[0] ^= 1;
    write_file(staged, saved, saved_len);
    og_free(saved);

    s = download(u);
    CHECK(s.state == OG_UPDATE_STAGED);
    CHECK(og_update_install(u));
    expect_version(install, "1.1.0");
    og_update_status(u, &s);
    CHECK(s.restart_required);

    OgUpdateRelease active;
    CHECK(og_update_active_release(install, signing.public_key, &active));
    CHECK(!strcmp(active.previous_version, "1.0.0"));
    char old_exe[UP_PATH];
    UpState state;
    CHECK(up_state_read(install, &state) == 1);
    CHECK(up_release_path(old_exe, install, state.previous, "opengame.exe"));
    CHECK(up_file_matches(old_exe, &initial.m->files[0]));

    /* Sharing is opt-in and only serves verified chunks of the active release. */
    uint8_t *buf = og_alloc(OG_UPDATE_CHUNK);
    CHECK(buf);
    size_t len = 0;
    const uint8_t *chunk = next.m->files[2].chunks[0];
    CHECK(!og_update_get_chunk(u, chunk, buf, OG_UPDATE_CHUNK, &len));
    c.peer_sharing = true;
    c.upload_kbps = 1;
    og_update_configure(u, &c);
    CHECK(og_update_get_chunk(u, chunk, buf, OG_UPDATE_CHUNK, &len));
    CHECK(len == OG_UPDATE_CHUNK);
    CHECK(!og_update_get_chunk(u, chunk, buf, OG_UPDATE_CHUNK, &len));
    CHECK(len == 0);

    c.upload_kbps = 0;
    og_update_configure(u, &c);
    uint8_t unknown[32] = {1};
    CHECK(!og_update_get_chunk(u, unknown, buf, OG_UPDATE_CHUNK, &len));
    CHECK(!og_update_get_chunk(u, initial.m->files[2].chunks[0], buf, OG_UPDATE_CHUNK, &len));
    CHECK(!og_update_get_chunk(u, chunk, buf, 1, &len));

    char active_file[UP_PATH];
    path_of(active_file, active.directory, "assets/changed.bin");
    CHECK(og_file_read(active_file, &saved, &saved_len, OG_UPDATE_MAX_SIZE));
    saved[0] ^= 1;
    write_file(active_file, saved, saved_len);
    CHECK(!og_update_get_chunk(u, chunk, buf, OG_UPDATE_CHUNK, &len));
    saved[0] ^= 1;
    write_file(active_file, saved, saved_len);
    og_free(saved);

    /* Download from a consenting peer into a separate installation. */
    char second[UP_PATH];
    path_of(second, temp, "second");
    /* The initial source was overwritten only if regenerated; recreate it. */
    Package initial_copy = make_package("1.0.0", 0, source);
    initialize(second, source, &initial_copy);
    free_package(&initial_copy);
    publish_github(&next);

    OgUpdateConfig pc = config_for(second);
    OgUpdater *client = og_update_create(&pc);
    CHECK(client);
    PeerContext peer = {u, 0, false};
    OgUpdatePeers peers = {&peer, fetch_peer};
    og_update_set_peers(client, &peers);
    CHECK(check(client, true).state == OG_UPDATE_AVAILABLE);
    request_count = 0;
    CHECK(download(client).state == OG_UPDATE_STAGED);
    CHECK(peer.calls > 0);
    CHECK(count_requests(".bin") == 0);
    og_update_destroy(client);

    /* Corrupt peer data falls back to HTTP; corrupted primary falls back to mirror. */
    char staging[UP_PATH];
    path_of(staging, second, "staging");
    CHECK(up_remove_tree(staging));
    client = og_update_create(&pc);
    CHECK(client);
    peer.corrupt = true;
    peer.calls = 0;
    og_update_set_peers(client, &peers);
    CHECK(check(client, true).state == OG_UPDATE_AVAILABLE);
    corrupt_primary = true;
    ignore_ranges = true;
    request_count = 0;
    CHECK(download(client).state == OG_UPDATE_STAGED);
    CHECK(count_requests("https://mirror.test/og-") > 0);
    corrupt_primary = false;
    ignore_ranges = false;
    og_update_destroy(client);

    c.peer_sharing = false;
    og_update_configure(u, &c);
    CHECK(!og_update_get_chunk(u, chunk, buf, OG_UPDATE_CHUNK, &len));
    og_free(buf);

    /* Explicit rollback preserves the high-water version. */
    CHECK(og_update_rollback(u));
    expect_version(install, "1.0.0");
    CHECK(!og_update_rollback(u));
    s = check(u, true);
    CHECK(s.state == OG_UPDATE_CURRENT);
    CHECK(!og_update_download(u));

    Package older = make_package("0.9.0", 0, NULL);
    publish_github(&older);
    publish(&older, "https://mirror.test");
    s = check(u, true);
    CHECK(s.state == OG_UPDATE_ERROR);
    expect_version(install, "1.0.0");
    free_package(&older);

    /* Reject incompatible save and protocol metadata. */
    Package incompatible = make_package("1.2.0", 2, NULL);
    incompatible.m->save_read_min = OG_SAVE_VERSION + 1;
    incompatible.m->save_read_max = OG_SAVE_VERSION + 1;
    incompatible.m->save_write = OG_SAVE_VERSION + 1;
    incompatible.m->migration = OG_MIGRATION_BACKUP;
    resign_package(&incompatible);
    publish_github(&incompatible);
    publish(&incompatible, "https://mirror.test");
    CHECK(check(u, true).state == OG_UPDATE_ERROR);

    incompatible.m->save_read_min = 1;
    incompatible.m->save_read_max = incompatible.m->save_write = OG_SAVE_VERSION;
    incompatible.m->migration = OG_MIGRATION_NONE;
    incompatible.m->protocol_min = incompatible.m->protocol_max = OG_PROTOCOL_MAX + 1;
    incompatible.m->upgrade_protocol_min = incompatible.m->upgrade_protocol_max = OG_PROTOCOL_MAX + 1;
    resign_package(&incompatible);
    publish_github(&incompatible);
    publish(&incompatible, "https://mirror.test");
    CHECK(check(u, true).state == OG_UPDATE_ERROR);

    /* A newer compatible release can be installed after rollback. */
    incompatible.m->protocol_min = OG_PROTOCOL_MIN;
    incompatible.m->protocol_max = OG_PROTOCOL_MAX;
    incompatible.m->upgrade_protocol_min = OG_PROTOCOL_MIN;
    incompatible.m->upgrade_protocol_max = OG_PROTOCOL_MAX;
    incompatible.m->save_read_max = incompatible.m->save_write = OG_SAVE_VERSION + 1;
    incompatible.m->migration = OG_MIGRATION_BACKUP;
    incompatible.m->security_update = true;
    resign_package(&incompatible);
    publish_github(&incompatible);
    publish(&incompatible, "https://mirror.test");
    s = check(u, true);
    CHECK(s.state == OG_UPDATE_AVAILABLE && s.security_update);

    cancel_target = u;
    interrupt_download = true;
    served_before_interrupt = 0;
    s = download(u);
    CHECK(s.state == OG_UPDATE_AVAILABLE);
    cancel_target = NULL;
    block_fallback = false;

    CHECK(download(u).state == OG_UPDATE_STAGED);
    CHECK(og_update_install(u));
    expect_version(install, "1.2.0");
    /* The previous release cannot read the migrated save format. */
    CHECK(!og_update_rollback(u));
    expect_version(install, "1.2.0");

    og_update_destroy(u);
    free_package(&incompatible);
    free_package(&initial);
    free_package(&next);
    puts("download, installation, rollback and peers: ok");
}

static void test_hot_update_and_polling(void) {
    char install[UP_PATH], source[UP_PATH];
    path_of(install, temp, "hot-install");
    path_of(source, temp, "hot-source");
    Package initial = make_package("2.0.0", 0, source);
    initialize(install, source, &initial);

    Package hot = make_package("2.0.1", 0, NULL);
    char content[16384];
    memset(content, 'c', sizeof(content));
    content[sizeof(content) - 1] = 0;
    og_free(hot.m->files[3].chunks);
    uint64_t old_size = hot.m->files[3].size;
    set_file(&hot.m->files[3], "config/default.cfg", OG_RELEASE_CONFIG,
             (const uint8_t *)content, strlen(content));
    hot.m->total_size = hot.m->total_size - old_size + strlen(content);
    char hex[65], url[1024];
    og_hex_encode(hot.m->files[3].hash, 32, hex);
    snprintf(url, sizeof(url), "https://mirror.test/og-%s.bin", hex);
    add_resource(url, content, strlen(content));
    resign_package(&hot);
    publish(&hot, "https://mirror.test");

    OgUpdateConfig c = config_for(install);
    og_copy(c.source_url, sizeof(c.source_url), "https://mirror.test");
    c.mirror_url[0] = 0;
    c.automatic = true;
    c.auto_download = true;
    c.poll_seconds = 1;
    c.download_kbps = 128;
    OgUpdater *u = og_update_create(&c);
    CHECK(u);
    request_count = 0;
    double start = og_time();
    og_update_poll(u);
    OgUpdateStatus s = wait_update(u);
    CHECK(s.state == OG_UPDATE_STAGED);
    CHECK(og_time() - start >= 0.10);
    size_t requests_before = request_count;
    og_update_poll(u);
    CHECK(!og_update_busy(u));
    CHECK(request_count == requests_before);

    CHECK(og_update_install(u));
    og_update_status(u, &s);
    CHECK(!s.restart_required);
    expect_version(install, "2.0.1");

    og_sleep_ms(1150);
    og_update_poll(u);
    s = wait_update(u);
    CHECK(s.state == OG_UPDATE_CURRENT);
    CHECK(request_count > requests_before);

    c.automatic = false;
    og_update_configure(u, &c);
    requests_before = request_count;
    og_sleep_ms(1150);
    og_update_poll(u);
    CHECK(!og_update_busy(u));
    CHECK(request_count == requests_before);
    og_update_destroy(u);

    free_package(&initial);
    free_package(&hot);
    puts("hot updates, bandwidth and polling: ok");
}

/* Old versions are removed, except one that a player has opened directly. */
static void test_cleanup(void) {
    char install[UP_PATH], source[UP_PATH], path[UP_PATH], keep[UP_PATH];
    char ids[7][UP_ID];
    path_of(install, temp, "cleanup-install");
    path_of(source, temp, "cleanup-source");
    clear_resources();
    Package p = make_package("3.0.0", 0, source);
    initialize(install, source, &p);
    free_package(&p);
    /* This test does not run from an installed version. */
    CHECK(!og_update_keep_running(install));

    OgUpdateConfig c = config_for(install);
    og_copy(c.source_url, sizeof(c.source_url), "https://mirror.test");
    c.mirror_url[0] = 0;
    for (unsigned i = 1; i < OG_ARRAY_LEN(ids); i++) {
        char version[16];
        snprintf(version, sizeof(version), "3.0.%u", i);
        p = make_package(version, i, NULL);
        publish(&p, "https://mirror.test");
        /* An updater also protects every version it has used itself. */
        OgUpdater *u = og_update_create(&c);
        CHECK(u);
        CHECK(check(u, true).state == OG_UPDATE_AVAILABLE);
        CHECK(download(u).state == OG_UPDATE_STAGED);
        CHECK(og_update_install(u));
        og_update_destroy(u);
        free_package(&p);

        OgUpdateRelease active;
        CHECK(og_update_active_release(install, signing.public_key, &active));
        CHECK(!strcmp(active.version, version) && og_copy(ids[i], UP_ID, active.id));
        CHECK(up_release_path(path, install, ids[i], NULL));
        path_of(keep, path, "keep");
        if (i == 1) write_file(keep, "", 0);
    }
    for (unsigned i = 1; i < OG_ARRAY_LEN(ids); i++) {
        CHECK(up_release_path(path, install, ids[i], NULL));
        CHECK(up_exists(path) == (i != 2));
    }
    puts("cleanup of old versions: ok");
}

/* Simulate a stored desktop package. The updater should read no ZIP
 * headers, only the signed records and the exact byte ranges they cover. */
static void test_bundle(void) {
    const char *name = up_download_name(og_platform_name());
    if (!name) return; /* No official binary for this architecture. */
    clear_resources();
    char install[UP_PATH], url[UP_URL], json[2048];
    path_of(install, temp, "packed");
    Package p = make_package("9.3.7", 1, NULL);
    OgWriter body, index;
    og_writer_init(&body, UP_BUNDLE_MAX);
    og_writer_init(&index, UP_TAIL_MAX / 2);
    og_put_u8(&index, 1);
    og_put_u32(&index, (uint32_t)p.len);
    og_put(&index, p.data, p.len);
    for (uint32_t i = 0; i < p.m->file_count; i++) {
        og_put(&body, "space", 5);
        og_put_u32(&index, (uint32_t)body.len);
        Resource *file = &resources[2 * i];
        og_put(&body, file->data, file->len);
    }
    CHECK(index.ok && body.ok);
    size_t where = body.len;
    uint8_t length[2] = {(uint8_t)index.len, (uint8_t)(index.len >> 8)};
    char *encoded = og_alloc(2 * index.len + 5);
    CHECK(encoded);
    og_hex_encode(index.data, index.len, encoded);
    og_hex_encode(length, 2, encoded + 2 * index.len);
    og_put(&body, encoded, 2 * index.len + 4);
    og_put(&body, UP_TAIL_MAGIC, 8);
    CHECK(body.ok);
    og_free(encoded);
    og_writer_free(&index);
    clear_resources();
    CHECK(up_fmt(url, sizeof(url), "https://primary.test/%s", name));
    CHECK(up_fmt(json, sizeof(json),
        "{\"tag_name\":\"v9.3.7\",\"assets\":[{\"name\":\"%s\",\"size\":%u,"
        "\"browser_download_url\":\"%s\"}]}", name, (unsigned)body.len, url));
    add_resource(OG_UPDATE_OFFICIAL_URL, json, strlen(json));
    OgUpdateConfig c = config_for(install);
    c.mirror_url[0] = 0;
    OgUpdater *u = og_update_create(&c);
    CHECK(u);
    /* Invalid signatures, invalid file offsets and a short response. */
    size_t corrupt[] = {where + 22, where + 2 * (5 + p.len) + 7};
    for (size_t i = 0; i < OG_ARRAY_LEN(corrupt); i++) {
        uint8_t saved = body.data[corrupt[i]];
        body.data[corrupt[i]] = saved == 'f' ? 'e' : 'f';
        add_resource(url, body.data, body.len);
        CHECK(check(u, true).state == OG_UPDATE_ERROR);
        body.data[corrupt[i]] = saved;
    }
    add_resource(url, body.data, body.len - 1);
    CHECK(check(u, true).state == OG_UPDATE_ERROR);
    body.data[5 + OG_UPDATE_CHUNK] ^= 42;
    add_resource(url, body.data, body.len);
    request_count = 0;
    CHECK(check(u, true).state == OG_UPDATE_AVAILABLE);
    CHECK(request_count == 2 && requests[1].offset == body.len - UP_TAIL_MAX);
    CHECK(download(u).state == OG_UPDATE_ERROR);
    CHECK(!og_update_install(u));
    og_update_destroy(u);

    /* Resume from disk after the first verified chunk. A server that
     * ignores Range sends the whole archive, including unrelated files. */
    body.data[5 + OG_UPDATE_CHUNK] ^= 42;
    add_resource(url, body.data, body.len);
    ignore_ranges = true;
    u = og_update_create(&c);
    request_count = 0;
    CHECK(u && check(u, false).state == OG_UPDATE_AVAILABLE && !request_count);
    CHECK(download(u).state == OG_UPDATE_STAGED);
    CHECK(requests[0].offset == 5 + OG_UPDATE_CHUNK);
    CHECK(!count_requests(".bin") && !count_requests(".manifest"));
    CHECK(og_update_install(u));
    expect_version(install, "9.3.7");
    CHECK(check(u, true).state == OG_UPDATE_CURRENT);

    /* Even if release discovery is down, the direct download works. */
    clear_resources();
    CHECK(up_fmt(url, sizeof(url),
        "https://github.com/jonnybuildss/opengame/releases/latest/download/%s", name));
    add_resource(url, body.data, body.len);
    CHECK(check(u, true).state == OG_UPDATE_CURRENT);
    ignore_ranges = false;
    og_update_destroy(u);
    free_package(&p);
    og_writer_free(&body);
    clear_resources();
    puts("single-download release and restart: ok");
}

int main(void) {
    up_test_http = mock_http_get;
    uint8_t random[8];
    CHECK(og_random(random, sizeof(random)));
    char hex[17];
    og_hex_encode(random, sizeof(random), hex);
    snprintf(temp, sizeof(temp), "og-update-test-%s", hex);
    CHECK(og_mkdirs(temp));
    CHECK(og_identity_generate(&signing, "test-release"));
    CHECK(og_identity_generate(&other_key, "other-release"));

    test_manifests();
    test_lifecycle();
    test_hot_update_and_polling();
    test_cleanup();
    test_bundle();

    clear_resources();
    og_wipe(&signing, sizeof(signing));
    og_wipe(&other_key, sizeof(other_key));
    CHECK(up_remove_tree(temp));
    puts("all update tests passed");
    return 0;
}