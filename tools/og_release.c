#include "../src/updates/discovery.h"
#include "monocypher.h"
#include "og/compat.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

typedef struct {
    const char *name;
    const char *value;
} Option;

typedef struct {
    Option opts[40];
    size_t count;
} Options;

static const char *opt(const Options *o, const char *name, const char *fallback) {
    for (size_t i = 0; i < o->count; i++)
        if (!strcmp(o->opts[i].name, name)) return o->opts[i].value;
    return fallback;
}

static int fail(const char *message) {
    fprintf(stderr, "og-release: %s\n", message);
    return 1;
}

static void usage(void) {
    puts("Usage:\n"
         "  og-release keygen <private-key-file> <public-key-file>\n"
         "  og-release create --source <dir> --out <distribution-dir> --version <x.y.z> [options]\n"
         "  og-release sign --manifest <unsigned-manifest> --key <private-key-file>\n"
         "  og-release verify --manifest <manifest> --key <public-key-file-or-hex> [--source <dir> | --dist <dir>]\n"
         "  og-release init --install <dir> --source <dir> --manifest <manifest> --key <public-key-file-or-hex>\n"
         "  og-release attach --executable <file> --manifest <manifest> --key <public-key-file-or-hex> --out <file>\n"
         "  og-release bundle --source <stored-zip-or-exe> --manifest <file> [--second <file>] --key <public-key> --out <file>\n"
         "  og-release policy --key <private-key-file> --sequence <n> --out <file> [--network <name>]\n"
         "                    [--min-security <n>] [--min-protocol <n>] [--revoke <manifest>]\n"
         "\nCreate options:\n"
         "  --network <name>               Multiplayer network this release belongs to\n"
         "  --security-level <level:min>   Security level and minimum accepted peer level\n"
         "  --content-min <version>        Oldest supported content version\n"
         "  --save-write-min <version>     Oldest save format this release can write\n"
         "  --key <private-key-file>       Sign immediately; otherwise write an unsigned manifest\n"
         "  --platform <os-arch>           Defaults to the current platform\n"
         "  --executable <relative-path>   Defaults to opengame.exe on Windows, opengame elsewhere\n"
         "  --protocol <min:max>           Network protocols supported by this release\n"
         "  --upgrade-protocol <min:max>   Installed protocols allowed to upgrade (default: --protocol)\n"
         "  --content <version>            Content compatibility version\n"
         "  --save <read-min:read-max:write> Save compatibility and written save version\n"
         "  --migration <none|backup>      Required save migration\n"
         "  --expires <unix-seconds>       Expiration for installing this release; 0 disables\n"
         "  --security                     Mark as a security update\n"
         "\nKeep private keys outside the source repository.");
}

static bool number(const char *s, uint64_t max, uint64_t *out) {
    if (!s || !*s) return false;
    uint64_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
        unsigned d = (unsigned)(*s - '0');
        if (v > max / 10 || (v == max / 10 && d > max % 10)) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

static bool numbers(const char *s, unsigned count, uint64_t max, uint64_t *out) {
    char tmp[128];
    if (!og_copy(tmp, sizeof(tmp), s)) return false;
    char *p = tmp;
    for (unsigned i = 0; i < count; i++) {
        char *colon = strchr(p, ':');
        if (i + 1 < count) {
            if (!colon) return false;
            *colon = 0;
        } else if (colon) return false;
        if (!number(p, max, &out[i])) return false;
        if (colon) p = colon + 1;
    }
    return true;
}

static bool absolute_path(const char *path, char *out, size_t cap) {
#ifdef _WIN32
    wchar_t w[UP_PATH], full[UP_PATH];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, UP_PATH)) return false;
    DWORD n = GetFullPathNameW(w, UP_PATH, full, NULL);
    if (!n || n >= UP_PATH) return false;
    int k = WideCharToMultiByte(CP_UTF8, 0, full, -1, out, (int)cap, NULL, NULL);
    if (k <= 0) return false;
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';
    return true;
#else
    char *resolved = realpath(path, NULL);
    if (resolved) {
        bool ok = og_copy(out, cap, resolved);
        free(resolved);
        return ok;
    }
    if (path[0] == '/') return og_copy(out, cap, path);
    char cwd[UP_PATH];
    if (!getcwd(cwd, sizeof(cwd))) return false;
    return up_join(out, cap, cwd, path);
#endif
}

/* Refuse to place release signing keys inside a Git working tree. */
static bool inside_git(const char *path) {
    char full[UP_PATH];
    if (!absolute_path(path, full, sizeof(full))) return true;
    for (;;) {
        char *slash = strrchr(full, '/');
        if (!slash) break;
        *slash = 0;
        char git[UP_PATH];
        const char *dir = full[0] ? full : "/";
        if (up_join(git, sizeof(git), dir, ".git") && up_exists(git)) return true;
        if (!slash[0] && slash == full) break;
    }
    return false;
}

static int keygen(const char *private_path, const char *public_path) {
    if (!strcmp(private_path, public_path)) return fail("key output paths must differ");
    if (up_exists(private_path) || up_exists(public_path) ||
        up_is_link(private_path) || up_is_link(public_path))
        return fail("refusing to overwrite an existing key file");
    if (inside_git(private_path))
        return fail("private key must be stored outside a Git working tree");
    OgIdentity id;
    memset(&id, 0, sizeof(id));
    if (!og_identity_generate(&id, "release-signing")) {
        og_wipe(&id, sizeof(id));
        return fail("unable to generate signing key");
    }
    bool ok = og_identity_save(&id, private_path);
    char hex[66];
    og_hex_encode(id.public_key, 32, hex);
    hex[64] = '\n';
    hex[65] = 0;
    if (ok) ok = og_file_write_atomic(public_path, hex, 65, false);
    if (!ok) (void)up_remove(private_path);
    og_wipe(&id, sizeof(id));
    if (!ok) return fail("unable to write key files");
    printf("Public key: %.64s\n", hex);
    return 0;
}

static bool load_private(const char *path, OgIdentity *id) {
    if (!path || !up_exists(path) || up_is_link(path)) return false;
    return og_identity_load(id, path, "release-signing");
}

static bool load_public(const char *arg, uint8_t key[32]) {
    if (!arg) return false;
    if (og_hex_decode(arg, key, 32)) return up_key_valid(key);
    uint8_t *data = NULL;
    size_t len = 0;
    if (!up_read(arg, &data, &len, 128)) return false;
    while (len && (data[len - 1] == '\n' || data[len - 1] == '\r' ||
                   data[len - 1] == ' ' || data[len - 1] == '\t')) len--;
    char hex[65];
    bool ok = len == 64;
    if (ok) {
        memcpy(hex, data, 64);
        hex[64] = 0;
        ok = og_hex_decode(hex, key, 32) && up_key_valid(key);
    }
    up_free(data);
    return ok;
}

typedef struct {
    char root[UP_PATH];
    OgReleaseManifest *m;
    bool failed;
} Scan;

typedef struct {
    char names[256][256];
    bool dirs[256];
    size_t count;
    bool failed;
} Listing;

static bool list_entry(void *user, const char *name, bool dir) {
    Listing *l = user;
    if (l->count == OG_ARRAY_LEN(l->names) ||
        !og_copy(l->names[l->count], sizeof(l->names[0]), name)) {
        l->failed = true;
        return false;
    }
    l->dirs[l->count++] = dir;
    return true;
}

static bool has_suffix(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    if (a < b) return false;
    for (size_t i = 0; i < b; i++) {
        char c = s[a - b + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != suffix[i]) return false;
    }
    return true;
}

static OgReleaseFileKind classify(const char *path) {
    if (!strncmp(path, "assets/", 7) || !strncmp(path, "shaders/", 8))
        return OG_RELEASE_ASSET;
    if (!strncmp(path, "config/", 7)) return OG_RELEASE_CONFIG;
    if (!strncmp(path, "data/", 5)) return OG_RELEASE_DATA;
    return OG_RELEASE_RUNTIME;
}

static bool hash_source(const char *path, OgReleaseFile *f) {
    if (!og_file_size(path, &f->size) || f->size > OG_UPDATE_MAX_SIZE) return false;
    f->chunk_count = up_chunk_count(f->size);
    if (f->chunk_count) {
        f->chunks = og_calloc(f->chunk_count, sizeof(*f->chunks));
        if (!f->chunks) return false;
    }
    OgFile *in = og_file_open(path, "rb");
    uint8_t *buf = og_alloc(OG_UPDATE_CHUNK);
    bool ok = in && buf;
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    for (uint32_t i = 0; ok && i < f->chunk_count; i++) {
        size_t n = up_chunk_len(f, i);
        ok = og_file_fread(in, buf, n) == n;
        if (ok) {
            og_hash(f->chunks[i], buf, n);
            crypto_blake2b_update(&ctx, buf, n);
        }
    }
    crypto_blake2b_final(&ctx, f->hash);
    if (in && !og_file_close(in)) ok = false;
    up_free(buf);
    return ok;
}

static bool scan(Scan *s, const char *relative, unsigned depth) {
    if (depth > 12) return false;
    char dir[UP_PATH];
    if (relative[0]) {
        if (!up_join(dir, sizeof(dir), s->root, relative)) return false;
    } else if (!og_copy(dir, sizeof(dir), s->root)) return false;

    Listing *l = og_calloc(1, sizeof(*l));
    if (!l) return false;
    bool ok = og_list_dir(dir, list_entry, l) && !l->failed;
    for (size_t i = 0; ok && i < l->count; i++) {
        char rel[UP_PATH], path[UP_PATH];
        if (relative[0]) ok = up_fmt(rel, sizeof(rel), "%s/%s", relative, l->names[i]);
        else ok = og_copy(rel, sizeof(rel), l->names[i]);
        if (!ok || !og_update_path_safe(rel) || !up_safe_tree(s->root, rel) ||
            !up_join(path, sizeof(path), s->root, rel)) {
            fprintf(stderr, "og-release: unsafe input path: %s\n", l->names[i]);
            ok = false;
            break;
        }
        if (l->dirs[i]) {
            ok = scan(s, rel, depth + 1);
            continue;
        }
        if (has_suffix(rel, ".key") || has_suffix(rel, ".pem") ||
            has_suffix(rel, ".ogidentity")) {
            fprintf(stderr, "og-release: refusing to package key or identity file: %s\n", rel);
            ok = false;
            break;
        }
        if (s->m->file_count >= OG_UPDATE_MAX_FILES) {
            fprintf(stderr, "og-release: too many files (maximum %d)\n", OG_UPDATE_MAX_FILES);
            ok = false;
            break;
        }
        OgReleaseFile *f = &s->m->files[s->m->file_count++];
        ok = og_copy(f->path, sizeof(f->path), rel) && hash_source(path, f);
        if (!ok) break;
        f->kind = classify(rel);
        if (s->m->total_size > OG_UPDATE_MAX_SIZE - f->size) {
            ok = false;
            break;
        }
        s->m->total_size += f->size;
    }
    og_free(l);
    return ok;
}

static int compare_files(const void *a, const void *b) {
    return strcmp(((const OgReleaseFile *)a)->path, ((const OgReleaseFile *)b)->path);
}

static bool path_contains(const char *parent, const char *child) {
    char a[UP_PATH], b[UP_PATH];
    if (!absolute_path(parent, a, sizeof(a)) || !absolute_path(child, b, sizeof(b))) return true;
    size_t n = strlen(a);
    while (n > 1 && a[n - 1] == '/') a[--n] = 0;
#ifdef _WIN32
    for (size_t i = 0; a[i]; i++) if (a[i] >= 'A' && a[i] <= 'Z') a[i] = (char)(a[i] + 32);
    for (size_t i = 0; b[i]; i++) if (b[i] >= 'A' && b[i] <= 'Z') b[i] = (char)(b[i] + 32);
#endif
    return !strncmp(a, b, n) && (b[n] == 0 || b[n] == '/');
}

static bool write_distribution(const char *dist, const char *source, const OgReleaseManifest *m,
                               const uint8_t *manifest, size_t len) {
    if (!og_mkdirs(dist)) return false;
    for (uint32_t i = 0; i < m->file_count; i++) {
        const OgReleaseFile *f = &m->files[i];
        if (!f->size) continue;
        char name[80], from[UP_PATH], to[UP_PATH];
        if (!up_asset_name(name, sizeof(name), f->hash) ||
            !up_join(from, sizeof(from), source, f->path) ||
            !up_join(to, sizeof(to), dist, name) ||
            !up_copy_file(from, to, f)) return false;
    }
    char name[80], path[UP_PATH];
    return up_fmt(name, sizeof(name), "opengame-%s.manifest", m->platform) &&
           up_join(path, sizeof(path), dist, name) &&
           og_file_write_atomic(path, manifest, len, false);
}

static int create(const Options *o) {
    const char *source = opt(o, "--source", NULL);
    const char *out = opt(o, "--out", NULL);
    const char *version = opt(o, "--version", NULL);
    if (!source || !out || !version) return fail("create requires --source, --out and --version");
    if (path_contains(source, out)) return fail("distribution directory must be outside the source directory");

    OgReleaseManifest *m = og_calloc(1, sizeof(*m));
    Scan *s = og_calloc(1, sizeof(*s));
    int result = 1;
    OgIdentity id;
    memset(&id, 0, sizeof(id));
    uint8_t *encoded = NULL;
    size_t len = 0;
    if (!m || !s) {
        fail("out of memory");
        goto done;
    }
    const char *platform = opt(o, "--platform", og_platform_name());
    const char *exe = opt(o, "--executable", !strncmp(platform, "windows-", 8) ? "opengame.exe" : "opengame");
    if (!og_copy(m->version, sizeof(m->version), version) ||
        !og_copy(m->platform, sizeof(m->platform), platform) ||
        !og_copy(m->executable, sizeof(m->executable), exe)) {
        fail("version, platform or executable is too long");
        goto done;
    }

    uint64_t v[3];
    m->protocol_min = OG_PROTOCOL_MIN;
    m->protocol_max = OG_PROTOCOL_MAX;
    const char *p = opt(o, "--protocol", NULL);
    if (p) {
        if (!numbers(p, 2, UINT16_MAX, v)) { fail("invalid --protocol"); goto done; }
        m->protocol_min = (uint16_t)v[0];
        m->protocol_max = (uint16_t)v[1];
    }
    m->upgrade_protocol_min = m->protocol_min;
    m->upgrade_protocol_max = m->protocol_max;
    p = opt(o, "--upgrade-protocol", NULL);
    if (p) {
        if (!numbers(p, 2, UINT16_MAX, v)) { fail("invalid --upgrade-protocol"); goto done; }
        m->upgrade_protocol_min = (uint16_t)v[0];
        m->upgrade_protocol_max = (uint16_t)v[1];
    }
    m->content_version = OG_CONTENT_VERSION;
    p = opt(o, "--content", NULL);
    if (p) {
        if (!number(p, UINT32_MAX, &v[0])) { fail("invalid --content"); goto done; }
        m->content_version = (uint32_t)v[0];
    }
    m->save_read_min = 1;
    m->save_read_max = OG_SAVE_READ_MAX;
    m->save_write = OG_SAVE_VERSION;
    p = opt(o, "--save", NULL);
    if (p) {
        if (!numbers(p, 3, UINT32_MAX, v)) { fail("invalid --save"); goto done; }
        m->save_read_min = (uint32_t)v[0];
        m->save_read_max = (uint32_t)v[1];
        m->save_write = (uint32_t)v[2];
    }
    p = opt(o, "--migration", "none");
    if (!strcmp(p, "none")) m->migration = OG_MIGRATION_NONE;
    else if (!strcmp(p, "backup")) m->migration = OG_MIGRATION_BACKUP;
    else { fail("invalid --migration"); goto done; }
    if (!number(opt(o, "--expires", "0"), UINT64_MAX, &m->expires)) {
        fail("invalid --expires");
        goto done;
    }
    m->security_update = opt(o, "--security", NULL) != NULL;

    p = opt(o, "--network", OG_NETWORK_NAME);
    if (!up_network_valid(p) || !og_copy(m->network, sizeof(m->network), p)) {
        fail("invalid --network");
        goto done;
    }
    m->security_level = OG_SECURITY_LEVEL;
    m->min_security_level = OG_MIN_SECURITY_LEVEL;
    p = opt(o, "--security-level", NULL);
    if (p) {
        if (!numbers(p, 2, UINT32_MAX, v)) { fail("invalid --security-level"); goto done; }
        m->security_level = (uint32_t)v[0];
        m->min_security_level = (uint32_t)v[1];
    }
    m->content_min = OG_MIN((uint32_t)OG_CONTENT_MIN, m->content_version);
    p = opt(o, "--content-min", NULL);
    if (p) {
        if (!number(p, UINT32_MAX, &v[0])) { fail("invalid --content-min"); goto done; }
        m->content_min = (uint32_t)v[0];
    }
    m->save_write_min = m->save_write;
    p = opt(o, "--save-write-min", NULL);
    if (p) {
        if (!number(p, UINT32_MAX, &v[0])) { fail("invalid --save-write-min"); goto done; }
        m->save_write_min = (uint32_t)v[0];
    }

    if (!og_copy(s->root, sizeof(s->root), source) || up_is_link(source)) {
        fail("invalid source directory");
        goto done;
    }
    s->m = m;
    if (!scan(s, "", 0)) {
        fail("unable to read source directory or source exceeds release limits");
        goto done;
    }
    qsort(m->files, m->file_count, sizeof(m->files[0]), compare_files);
    if (!up_manifest_validate(m)) {
        fail("invalid release metadata, duplicate paths, or missing executable");
        goto done;
    }

    const char *key = opt(o, "--key", NULL);
    if (key) {
        if (!load_private(key, &id)) { fail("unable to load private key"); goto done; }
        if (!og_update_manifest_sign(m, &id, &encoded, &len)) {
            fail("unable to sign manifest");
            goto done;
        }
    } else {
        /* Generate the canonical payload with an ephemeral key, then discard
         * that signature. The resulting unsigned file is signed separately. */
        if (!og_identity_generate(&id, "unsigned-draft") ||
            !og_update_manifest_sign(m, &id, &encoded, &len)) {
            fail("unable to encode manifest");
            goto done;
        }
        len -= OG_SIG_SIZE;
    }
    if (!write_distribution(out, source, m, encoded, len)) {
        fail("unable to write distribution");
        goto done;
    }
    printf("%s manifest for %s %s (%u files, %llu bytes)\n",
           key ? "Created signed" : "Created unsigned", m->platform, m->version,
           (unsigned)m->file_count, (unsigned long long)m->total_size);
    result = 0;
done:
    og_wipe(&id, sizeof(id));
    up_free(encoded);
    if (m) {
        og_update_manifest_free(m);
        og_free(m);
    }
    up_free(s);
    return result;
}

static int sign_manifest(const Options *o) {
    const char *path = opt(o, "--manifest", NULL);
    const char *key = opt(o, "--key", NULL);
    if (!path || !key) return fail("sign requires --manifest and --key");
    uint8_t *data = NULL;
    size_t len = 0;
    if (!up_read(path, &data, &len, OG_UPDATE_MANIFEST_MAX - OG_SIG_SIZE))
        return fail("unable to read unsigned manifest");

    OgIdentity id;
    memset(&id, 0, sizeof(id));
    int result = 1;
    uint8_t *signed_data = og_alloc(len + OG_SIG_SIZE);
    OgReleaseManifest *m = og_calloc(1, sizeof(*m));
    if (!signed_data || !m || !load_private(key, &id)) {
        fail("unable to load private key or allocate memory");
        goto done;
    }
    memcpy(signed_data, data, len);
    og_sign(&id, UP_DOMAIN, data, len, signed_data + len);
    if (!og_update_manifest_decode(signed_data, len + OG_SIG_SIZE, id.public_key, m)) {
        fail("input is not a valid unsigned manifest");
        goto done;
    }
    if (!og_file_write_atomic(path, signed_data, len + OG_SIG_SIZE, false)) {
        fail("unable to write signed manifest");
        goto done;
    }
    printf("Signed %s %s\n", m->platform, m->version);
    result = 0;
done:
    og_wipe(&id, sizeof(id));
    up_free(data);
    up_free(signed_data);
    if (m) {
        og_update_manifest_free(m);
        og_free(m);
    }
    return result;
}

static int verify_or_init(const Options *o, bool initialize) {
    const char *path = opt(o, "--manifest", NULL);
    const char *key_arg = opt(o, "--key", NULL);
    const char *source = opt(o, "--source", NULL);
    const char *dist = opt(o, "--dist", NULL);
    const char *install = opt(o, "--install", NULL);
    uint8_t key[32];
    if (!path || !load_public(key_arg, key)) return fail("a valid public key and manifest are required");
    if (source && dist) return fail("choose either --source or --dist");

    uint8_t *data = NULL;
    size_t len = 0;
    if (!up_read(path, &data, &len, OG_UPDATE_MANIFEST_MAX)) return fail("unable to read manifest");
    OgReleaseManifest *m = og_calloc(1, sizeof(*m));
    int result = 1;
    if (!m || !og_update_manifest_decode(data, len, key, m)) {
        fail("manifest verification failed");
        goto done;
    }
    if (initialize) {
        if (!source || !install) {
            fail("init requires --install and --source");
            goto done;
        }
        if (!og_update_initialize(install, source, data, len, key)) {
            fail("unable to initialize managed installation");
            goto done;
        }
        printf("Initialized %s with version %s\n", install, m->version);
        result = 0;
        goto done;
    }
    if (source && !up_verify_directory(source, m)) {
        fail("source files do not match the manifest");
        goto done;
    }
    if (dist) {
        for (uint32_t i = 0; i < m->file_count; i++) {
            const OgReleaseFile *f = &m->files[i];
            if (!f->size) continue;
            char name[80], file[UP_PATH];
            if (!up_asset_name(name, sizeof(name), f->hash) ||
                !up_join(file, sizeof(file), dist, name) || !up_file_matches(file, f)) {
                fail("distribution files do not match the manifest");
                goto done;
            }
        }
    }
    printf("Verified %s %s (%u files, %llu bytes)\n", m->platform, m->version,
           (unsigned)m->file_count, (unsigned long long)m->total_size);
    result = 0;
done:
    if (m) {
        og_update_manifest_free(m);
        og_free(m);
    }
    up_free(data);
    return result;
}

static int attach(const Options *o) {
    const char *exe = opt(o, "--executable", NULL), *path = opt(o, "--manifest", NULL);
    const char *out = opt(o, "--out", NULL);
    uint8_t key[32];
    if (!exe || !path || !out || !load_public(opt(o, "--key", NULL), key))
        return fail("attach requires --executable, --manifest, --key and --out");
    uint8_t *data = NULL;
    size_t len = 0;
    if (!up_read(path, &data, &len, OG_UPDATE_MANIFEST_MAX)) return fail("unable to read manifest");
    bool ok = og_release_attach(exe, data, len, key, out);
    up_free(data);
    if (!ok) return fail("unable to attach manifest to executable");
    printf("Wrote %s with an attached release manifest\n", out);
    return 0;
}

/* The packaging job creates flat, stored ZIPs with zip -0 -X. Read only
 * those local headers here, on the build machine. The game never unzips an
 * archive. A Windows package contains just the executable before the index. */
static bool locate_file(const uint8_t *data, size_t len, bool zip, const OgReleaseFile *f,
                        uint32_t *offset) {
    size_t pos = 0;
    if (zip) {
        for (;;) {
            if (len - pos < 30 || memcmp(data + pos, "PK\003\004", 4)) return false;
            OgReader r = og_reader(data + pos + 6, 24);
            if (og_get_u16(&r) & 9u || og_get_u16(&r)) return false;
            r.pos = 12;
            uint32_t size = og_get_u32(&r);
            if (size != og_get_u32(&r)) return false;
            size_t name = og_get_u16(&r), extra = og_get_u16(&r);
            pos += 30;
            if (name + extra > len - pos || size > len - pos - name - extra) return false;
            bool match = name == strlen(f->path) && !memcmp(data + pos, f->path, name);
            pos += name + extra;
            if (match) {
                if (size != f->size) return false;
                break;
            }
            pos += size;
        }
    } else if (len != f->size) return false;
    uint8_t hash[32];
    og_hash(hash, data + pos, (size_t)f->size);
    if (!og_equal(hash, f->hash, 32)) return false;
    *offset = (uint32_t)pos;
    return true;
}

static int bundle(const Options *o) {
    const char *source = opt(o, "--source", NULL), *out = opt(o, "--out", NULL);
    const char *paths[] = {opt(o, "--manifest", NULL), opt(o, "--second", NULL)};
    uint8_t key[32];
    if (!source || !out || !paths[0] || !load_public(opt(o, "--key", NULL), key))
        return fail("bundle requires --source, --manifest, --key and --out");
    unsigned count = paths[1] ? 2u : 1u;
    bool zip = strlen(source) >= 4 && !strcmp(source + strlen(source) - 4, ".zip");
    int result = 1;
    OgWriter index;
    og_writer_init(&index, (UP_TAIL_MAX - 12) / 2);
    og_put_u8(&index, (uint8_t)count);
    uint8_t *input = NULL, *manifest = NULL;
    size_t len = 0, n = 0;
    UpRelease *r = og_calloc(1, sizeof(*r));
    char platforms[2][64];
    if (!r || !up_read(source, &input, &len, UP_BUNDLE_MAX) || !len) goto done;
    if (zip && (len < 22 || memcmp(input + len - 22, "PK\005\006", 4) ||
                input[len - 2] || input[len - 1])) goto done;
    for (unsigned i = 0; i < count; i++) {
        if (!up_read(paths[i], &manifest, &n, OG_UPDATE_MANIFEST_MAX) ||
            !up_release_decode(r, manifest, n, key) ||
            !og_copy(platforms[i], sizeof(platforms[i]), r->m.platform)) goto done;
        og_put_u32(&index, (uint32_t)n);
        og_put(&index, manifest, n);
        for (uint32_t j = 0; j < r->m.file_count; j++) {
            uint32_t offset;
            if (!locate_file(input, len, zip, &r->m.files[j], &offset)) goto done;
            og_put_u32(&index, offset);
        }
        up_free(manifest);
        manifest = NULL;
        up_release_free(r);
    }
    size_t tail = index.len * 2 + 12;
    if (!index.ok || len + tail > UP_BUNDLE_MAX) goto done;
    uint8_t *dest = og_realloc(input, len + tail);
    if (!dest) goto done;
    input = dest;
    if (zip) {
        input[len - 2] = (uint8_t)tail;
        input[len - 1] = (uint8_t)(tail >> 8);
    }
    uint8_t size[2] = {(uint8_t)index.len, (uint8_t)(index.len >> 8)};
    og_hex_encode(index.data, index.len, (char *)input + len);
    og_hex_encode(size, 2, (char *)input + len + tail - 12);
    memcpy(input + len + tail - 8, UP_TAIL_MAGIC, 8);
    for (unsigned i = 0; i < count; i++) {
        if (!up_bundle_decode(r, input + len, tail, (uint32_t)(len + tail), platforms[i], key)) goto done;
        for (uint32_t j = 0; j < r->m.file_count; j++) {
            uint8_t hash[32];
            og_hash(hash, input + r->bundle.offset[j], (size_t)r->m.files[j].size);
            if (!og_equal(hash, r->m.files[j].hash, 32)) goto done;
        }
        up_release_free(r);
    }
    if (!og_file_write_atomic(out, input, len + tail, false)) goto done;
    printf("Verified %s (%u signed manifests)\n", out, count);
    result = 0;
done:
    if (result) fail("cannot build download from the supplied file and signed manifests");
    if (r) up_release_free(r);
    up_free(r);
    up_free(input);
    up_free(manifest);
    og_writer_free(&index);
    return result;
}

static int policy(const Options *o) {
    const char *out = opt(o, "--out", NULL);
    OgSecurityPolicy p;
    memset(&p, 0, sizeof(p));
    uint64_t v = 0;
    if (!out || !number(opt(o, "--sequence", NULL), UINT64_MAX, &p.sequence) || !p.sequence)
        return fail("policy requires --key, --sequence and --out");
    if (!number(opt(o, "--min-security", "1"), UINT32_MAX, &v)) return fail("invalid --min-security");
    p.min_security_level = (uint32_t)v;
    if (!number(opt(o, "--min-protocol", "0"), UINT16_MAX, &v)) return fail("invalid --min-protocol");
    p.min_protocol = (uint16_t)v;
    OgIdentity id;
    memset(&id, 0, sizeof(id));
    if (!load_private(opt(o, "--key", NULL), &id)) return fail("unable to load private key");
    OgNetwork n;
    int result = 1;
    uint8_t *data = NULL;
    size_t len = 0;
    if (!og_network_init(&n, opt(o, "--network", OG_NETWORK_NAME), id.public_key)) {
        fail("invalid --network");
        goto done;
    }
    const char *revoke = opt(o, "--revoke", NULL);
    if (revoke) {
        if (!up_read(revoke, &data, &len, OG_UPDATE_MANIFEST_MAX)) { fail("unable to read --revoke"); goto done; }
        og_hash(p.revoked[0], data, len);
        p.revoked_count = 1;
        up_free(data);
        data = NULL;
    }
    if (!og_policy_sign(&p, &n, &id, &data, &len) || !og_file_write_atomic(out, data, len, false)) {
        fail("unable to write security policy");
        goto done;
    }
    printf("Wrote security policy %llu for %s\n", (unsigned long long)p.sequence, n.name);
    result = 0;
done:
    up_free(data);
    og_wipe(&id, sizeof(id));
    return result;
}

static int run(int argc, char **argv) {
    if (argc < 2 || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help")) {
        usage();
        return argc < 2 ? 1 : 0;
    }
    if (!strcmp(argv[1], "keygen")) {
        if (argc != 4) return fail("keygen requires private and public key output paths");
        return keygen(argv[2], argv[3]);
    }
    static const char *const allowed[] = {
        "--source", "--out", "--version", "--key", "--platform", "--executable",
        "--protocol", "--upgrade-protocol", "--content", "--save", "--migration",
        "--expires", "--security", "--manifest", "--dist", "--install",
        "--network", "--security-level", "--content-min", "--save-write-min",
        "--sequence", "--min-security", "--min-protocol", "--revoke", "--second"
    };
    Options o;
    memset(&o, 0, sizeof(o));
    for (int i = 2; i < argc; i++) {
        bool known = false;
        for (size_t j = 0; j < OG_ARRAY_LEN(allowed); j++)
            if (!strcmp(argv[i], allowed[j])) known = true;
        if (!known || opt(&o, argv[i], NULL) || o.count == OG_ARRAY_LEN(o.opts)) {
            fprintf(stderr, "og-release: unknown or repeated option: %s\n", argv[i]);
            return 1;
        }
        o.opts[o.count].name = argv[i];
        if (!strcmp(argv[i], "--security")) o.opts[o.count++].value = "1";
        else {
            if (i + 1 >= argc) return fail("option requires a value");
            o.opts[o.count++].value = argv[++i];
        }
    }
    if (!strcmp(argv[1], "create")) return create(&o);
    if (!strcmp(argv[1], "sign")) return sign_manifest(&o);
    if (!strcmp(argv[1], "verify")) return verify_or_init(&o, false);
    if (!strcmp(argv[1], "init")) return verify_or_init(&o, true);
    if (!strcmp(argv[1], "attach")) return attach(&o);
    if (!strcmp(argv[1], "bundle")) return bundle(&o);
    if (!strcmp(argv[1], "policy")) return policy(&o);
    return fail("unknown command; use --help");
}

#ifdef _WIN32
int wmain(int argc, wchar_t **wargv) {
    char **argv = calloc((size_t)argc + 1, sizeof(*argv));
    if (!argv) return 1;
    int result = 1;
    for (int i = 0; i < argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, NULL, 0, NULL, NULL);
        if (n <= 0 || !(argv[i] = malloc((size_t)n))) goto done;
        WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, argv[i], n, NULL, NULL);
    }
    result = run(argc, argv);
done:
    for (int i = 0; i < argc; i++) free(argv[i]);
    free(argv);
    return result;
}
#else
int main(int argc, char **argv) {
    return run(argc, argv);
}
#endif