#include "internal.h"
#include "monocypher.h"

bool up_read_chunk(const char *path, uint64_t offset, uint8_t *buf, size_t len) {
    if (up_is_link(path)) return false;
    OgFile *f = og_file_open(path, "rb");
    if (!f) return false;
    bool ok = og_file_seek(f, offset) && og_file_fread(f, buf, len) == len;
    if (!og_file_close(f)) ok = false;
    return ok;
}

bool up_chunk_matches(const char *path, const OgReleaseFile *f, uint32_t index, uint8_t *buf) {
    size_t len = up_chunk_len(f, index);
    if (!len || !up_read_chunk(path, (uint64_t)index * OG_UPDATE_CHUNK, buf, len)) return false;
    uint8_t hash[32];
    og_hash(hash, buf, len);
    return og_equal(hash, f->chunks[index], 32);
}

bool up_file_matches(const char *path, const OgReleaseFile *file) {
    uint64_t size = 0;
    if (up_is_link(path) || !og_file_size(path, &size) || size != file->size) return false;
    OgFile *f = og_file_open(path, "rb");
    if (!f) return false;
    uint8_t *buf = og_alloc(OG_UPDATE_CHUNK);
    bool ok = buf != NULL;
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    for (uint32_t i = 0; ok && i < file->chunk_count; i++) {
        size_t len = up_chunk_len(file, i);
        uint8_t hash[32];
        if (og_file_fread(f, buf, len) != len) {
            ok = false;
            break;
        }
        og_hash(hash, buf, len);
        if (!og_equal(hash, file->chunks[i], 32)) ok = false;
        crypto_blake2b_update(&ctx, buf, len);
    }
    if (ok) {
        uint8_t extra, hash[32];
        if (og_file_fread(f, &extra, 1) != 0) ok = false;
        crypto_blake2b_final(&ctx, hash);
        if (!og_equal(hash, file->hash, 32)) ok = false;
    }
    up_free(buf);
    if (!og_file_close(f)) ok = false;
    return ok;
}

bool up_copy_file(const char *from, const char *to, const OgReleaseFile *file) {
    if (up_is_link(from) || up_is_link(to) || !up_parent_mkdir(to)) return false;
    OgFile *in = og_file_open(from, "rb");
    if (!in) return false;
    OgFile *out = og_file_open(to, "wb");
    uint8_t *buf = og_alloc(OG_UPDATE_CHUNK);
    bool ok = out && buf;
    uint64_t left = file->size;
    while (ok && left) {
        size_t n = (size_t)OG_MIN(left, (uint64_t)OG_UPDATE_CHUNK);
        ok = og_file_fread(in, buf, n) == n && og_file_fwrite(out, buf, n);
        left -= n;
    }
    if (ok) ok = og_file_sync(out);
    if (out && !og_file_close(out)) ok = false;
    if (!og_file_close(in)) ok = false;
    up_free(buf);
    if (ok) ok = up_file_matches(to, file) &&
                 up_set_mode(to, file->kind == OG_RELEASE_RUNTIME);
    return ok;
}

static bool id_valid(const char *id) {
    if (!id || !memchr(id, 0, UP_ID)) return false;
    const char *dash = strchr(id, '-');
    if (!dash || strlen(dash + 1) != 16) return false;
    char version[32];
    size_t n = (size_t)(dash - id);
    if (n >= sizeof(version)) return false;
    memcpy(version, id, n);
    version[n] = 0;
    if (!up_version_valid(version)) return false;
    for (size_t i = 1; i <= 16; i++) {
        char c = dash[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool up_release_path(char *out, const char *root, const char *id, const char *file) {
    char rel[UP_PATH];
    if (!id_valid(id)) return false;
    if (file) {
        if (!og_update_path_safe(file)) return false;
        if (!up_fmt(rel, sizeof(rel), "versions/%s/files/%s", id, file)) return false;
    } else if (!up_fmt(rel, sizeof(rel), "versions/%s", id)) return false;
    return up_safe_tree(root, rel) && up_join(out, UP_PATH, root, rel);
}

bool up_verify_directory(const char *dir, const OgReleaseManifest *m) {
    for (uint32_t i = 0; i < m->file_count; i++) {
        char path[UP_PATH];
        if (!up_safe_tree(dir, m->files[i].path) ||
            !up_join(path, sizeof(path), dir, m->files[i].path) ||
            !up_file_matches(path, &m->files[i])) return false;
    }
    return true;
}

bool up_prepare_root(const char *root) {
    if (!root || !root[0] || up_is_link(root) || !og_mkdirs(root)) return false;
    static const char *const dirs[] = {"versions", "cache"};
    for (size_t i = 0; i < OG_ARRAY_LEN(dirs); i++) {
        char path[UP_PATH];
        if (!up_safe_tree(root, dirs[i]) || !up_join(path, sizeof(path), root, dirs[i]) ||
            !og_mkdirs(path)) return false;
    }
    return up_safe_tree(root, "active") && up_safe_tree(root, "staging");
}

int up_state_read(const char *root, UpState *s) {
    memset(s, 0, sizeof(*s));
    char path[UP_PATH];
    if (!up_join(path, sizeof(path), root, "active") || up_is_link(path)) return -1;
    if (!up_exists(path)) return 0;
    uint8_t *data = NULL;
    size_t len = 0;
    uint64_t size = 0;
    if (!og_file_size(path, &size)) return -1;
    if (size < 40 || size > 1024) return 0;
    if (!up_read(path, &data, &len, 1024)) return -1;
    uint8_t hash[32] = {0};
    if (len >= 40) og_hash(hash, data, len - 32);
    if (len < 40 || !og_equal(hash, data + len - 32, 32)) {
        up_free(data);
        return 0;
    }
    OgReader r = og_reader(data, len - 32);
    char magic[8];
    og_get(&r, magic, 8);
    og_get_str(&r, s->current, sizeof(s->current));
    og_get(&r, s->current_hash, 32);
    og_get_str(&r, s->previous, sizeof(s->previous));
    og_get(&r, s->previous_hash, 32);
    og_get_str(&r, s->highest, sizeof(s->highest));
    bool ok = og_reader_done(&r) && !memcmp(magic, "OGACT001", 8) &&
              id_valid(s->current) && (!s->previous[0] || id_valid(s->previous)) &&
              up_version_valid(s->highest);
    up_free(data);
    if (!ok) memset(s, 0, sizeof(*s));
    return ok;
}

bool up_state_write(const char *root, const UpState *s) {
    char path[UP_PATH];
    if (!up_join(path, sizeof(path), root, "active") || up_is_link(path)) return false;
    OgWriter w;
    og_writer_init(&w, 1024);
    og_put(&w, "OGACT001", 8);
    og_put_str(&w, s->current);
    og_put(&w, s->current_hash, 32);
    og_put_str(&w, s->previous);
    og_put(&w, s->previous_hash, 32);
    og_put_str(&w, s->highest);
    uint8_t hash[32];
    if (w.ok) {
        og_hash(hash, w.data, w.len);
        og_put(&w, hash, 32);
    }
    bool ok = w.ok && og_file_write_atomic(path, w.data, w.len, false);
    og_writer_free(&w);
    return ok;
}

bool up_load_installed(const char *root, const char *id, const uint8_t hash[32],
                       const uint8_t key[32], UpRelease *out) {
    memset(out, 0, sizeof(*out));
    char dir[UP_PATH], path[UP_PATH];
    if (!up_release_path(dir, root, id, NULL) ||
        !up_join(path, sizeof(path), dir, "manifest.ogm")) return false;
    uint8_t *data = NULL;
    size_t len = 0;
    if (!up_read(path, &data, &len, OG_UPDATE_MANIFEST_MAX)) return false;
    uint8_t actual[32];
    og_hash(actual, data, len);
    bool ok = og_equal(actual, hash, 32) && up_release_decode(out, data, len, key);
    up_free(data);
    if (ok && (strcmp(out->id, id) || strcmp(out->m.platform, og_platform_name()))) {
        up_release_free(out);
        ok = false;
    }
    return ok;
}

bool up_program_present(const char *root, const UpRelease *r) {
    for (uint32_t i = 0; i < r->m.file_count; i++) {
        const OgReleaseFile *f = &r->m.files[i];
        char path[UP_PATH];
        uint64_t size = 0;
        if (f->kind == OG_RELEASE_RUNTIME &&
            (!up_release_path(path, root, r->id, f->path) || !og_file_size(path, &size) ||
             size != f->size)) return false;
    }
    return true;
}

bool up_fill_release(const char *root, const UpState *s, const UpRelease *r, OgUpdateRelease *out) {
    char dir[UP_PATH];
    memset(out, 0, sizeof(*out));
    if (!up_release_path(dir, root, r->id, NULL)) return false;
    bool ok = og_copy(out->version, sizeof(out->version), r->m.version) &&
              up_join(out->directory, sizeof(out->directory), dir, "files") &&
              up_join(out->executable, sizeof(out->executable), out->directory, r->m.executable) &&
              up_join(out->assets, sizeof(out->assets), out->directory, "assets") &&
              up_join(out->shaders, sizeof(out->shaders), out->directory, "shaders") &&
              up_join(out->config, sizeof(out->config), out->directory, "config");
    if (s->previous[0]) {
        const char *dash = strchr(s->previous, '-');
        size_t n = (size_t)(dash - s->previous);
        memcpy(out->previous_version, s->previous, n);
        out->previous_version[n] = 0;
    }
    out->protocol_min = r->m.protocol_min;
    out->protocol_max = r->m.protocol_max;
    out->content_version = r->m.content_version;
    out->save_read_min = r->m.save_read_min;
    out->save_read_max = r->m.save_read_max;
    out->save_write = r->m.save_write;
    out->migration = r->m.migration;
    out->security_update = r->m.security_update;
    out->security_level = up_security_level(&r->m);
    out->min_security_level = r->m.network[0] ? r->m.min_security_level : 1;
    out->content_min = up_content_min(&r->m);
    out->save_write_min = up_save_write_min(&r->m);
    og_copy(out->id, sizeof(out->id), r->id);
    memcpy(out->hash, r->hash, 32);
    return ok;
}

bool up_resolve_key(const uint8_t *public_key, uint8_t out[32]) {
    uint8_t compiled[32];
    bool configured = false;
    bool compiled_ok = up_compiled_key(compiled, &configured);
    if (configured) {
        if (!compiled_ok) return false;
        if (public_key && !og_equal(public_key, compiled, 32)) return false;
        public_key = compiled;
    }
    if (!public_key) return og_update_trusted_key(out);
    if (!up_key_valid(public_key)) return false;
    memcpy(out, public_key, 32);
    return true;
}

bool og_update_active_release(const char *install_dir, const uint8_t *public_key, OgUpdateRelease *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!install_dir || !install_dir[0]) return false;
    uint8_t key[32];
    if (!up_resolve_key(public_key, key)) return false;
    UpState s;
    UpRelease r;
    if (up_state_read(install_dir, &s) != 1) return false;
    if (!up_load_installed(install_dir, s.current, s.current_hash, key, &r)) return false;
    bool ok = up_program_present(install_dir, &r) && up_fill_release(install_dir, &s, &r, out);
    up_release_free(&r);
    if (!ok) memset(out, 0, sizeof(*out));
    return ok;
}

bool og_update_active_executable(const char *install_dir, char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    OgUpdateRelease *r = og_alloc(sizeof(*r));
    if (!r) return false;
    bool ok = og_update_active_release(install_dir, NULL, r) && og_copy(out, cap, r->executable);
    og_free(r);
    return ok;
}

bool og_update_initialize(const char *install_dir, const char *source_dir,
                          const void *manifest, size_t len, const uint8_t public_key[32]) {
    if (!install_dir || !install_dir[0] || !source_dir || !source_dir[0]) return false;
    uint8_t compiled[32];
    bool configured = false;
    bool compiled_ok = up_compiled_key(compiled, &configured);
    if (configured && (!compiled_ok || !public_key || !og_equal(compiled, public_key, 32)))
        return false;

    UpRelease r;
    if (!up_release_decode(&r, manifest, len, public_key)) return false;
    bool ok = false;
    UpLock *lock = NULL;
    char staging[UP_PATH] = {0}, target[UP_PATH] = {0};
    bool own_staging = false;
    if (strcmp(r.m.platform, og_platform_name()) || !up_prepare_root(install_dir)) goto done;
    lock = up_lock(install_dir);
    if (!lock) goto done;
    UpState s;
    if (up_state_read(install_dir, &s) != 0) goto done;
    if (!up_join(staging, sizeof(staging), install_dir, "staging") ||
        !up_release_path(target, install_dir, r.id, NULL)) goto done;
    if (up_exists(staging) || up_exists(target)) goto done;
    if (!og_mkdirs(staging)) goto done;
    own_staging = true;

    for (uint32_t i = 0; i < r.m.file_count; i++) {
        const OgReleaseFile *f = &r.m.files[i];
        char from[UP_PATH], to[UP_PATH], rel[UP_PATH];
        if (!up_safe_tree(source_dir, f->path) ||
            !up_join(from, sizeof(from), source_dir, f->path) ||
            !up_fmt(rel, sizeof(rel), "files/%s", f->path) ||
            !up_join(to, sizeof(to), staging, rel) ||
            !up_copy_file(from, to, f)) goto done;
    }
    char mp[UP_PATH];
    if (!up_join(mp, sizeof(mp), staging, "manifest.ogm") ||
        !og_file_write_atomic(mp, r.raw, r.len, false)) goto done;
    if (!og_file_rename(staging, target)) goto done;
    own_staging = false;

    og_copy(s.current, sizeof(s.current), r.id);
    memcpy(s.current_hash, r.hash, 32);
    og_copy(s.highest, sizeof(s.highest), r.m.version);
    ok = up_state_write(install_dir, &s);
    if (!ok) up_remove_tree(target);
done:
    if (own_staging) up_remove_tree(staging);
    up_unlock(lock);
    up_release_free(&r);
    return ok;
}