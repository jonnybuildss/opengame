#ifndef OG_UPDATES_INTERNAL_H
#define OG_UPDATES_INTERNAL_H

#include "og/updates.h"
#include <stdarg.h>

#define UP_PATH 1024
#define UP_ID 64
#define UP_DOMAIN "opengame-release-manifest-v1"
#define UP_MAX_CHUNKS (OG_UPDATE_MAX_SIZE / OG_UPDATE_CHUNK + OG_UPDATE_MAX_FILES)

typedef struct {
    char current[UP_ID];
    char previous[UP_ID];
    uint8_t current_hash[32];
    uint8_t previous_hash[32];
    char highest[32];
} UpState;

/* Untrusted byte ranges in a desktop download. Only the signed manifest
 * supplies paths, sizes and hashes. Installed releases need no transport data. */
typedef struct {
    uint32_t size;
    uint32_t offset[OG_UPDATE_MAX_FILES];
} UpBundle;

typedef struct {
    UpBundle bundle;
    OgReleaseManifest m;
    uint8_t *raw;
    size_t len;
    uint8_t hash[32];
    char id[UP_ID];
} UpRelease;

void up_free(void *p);
bool up_fmt(char *out, size_t cap, const char *format, ...);
bool up_join(char *out, size_t cap, const char *a, const char *b);
bool up_parent_mkdir(const char *path);
bool up_read(const char *path, uint8_t **data, size_t *len, size_t max);
bool up_remove(const char *path);
bool up_remove_tree(const char *path);
bool up_safe_tree(const char *root, const char *relative);
bool up_set_mode(const char *path, bool executable);
bool up_is_link(const char *path);
bool up_exists(const char *path);

typedef struct UpLock UpLock;
UpLock *up_lock(const char *root);
void up_unlock(UpLock *lock);

bool up_version_valid(const char *v);
int up_version_cmp(const char *a, const char *b);
bool up_key_valid(const uint8_t *key);
bool up_compiled_key(uint8_t key[32], bool *configured);
bool up_platform_valid(const char *p);
uint32_t up_chunk_count(uint64_t size);
size_t up_chunk_len(const OgReleaseFile *f, uint32_t index);

bool up_network_valid(const char *name);
uint32_t up_security_level(const OgReleaseManifest *m);
uint32_t up_content_min(const OgReleaseManifest *m);
uint32_t up_save_write_min(const OgReleaseManifest *m);
bool up_fill_release(const char *root, const UpState *s, const UpRelease *r, OgUpdateRelease *out);
bool up_resolve_key(const uint8_t *public_key, uint8_t out[32]);
bool up_manifest_validate(const OgReleaseManifest *m);
bool up_release_decode(UpRelease *r, const void *data, size_t len, const uint8_t key[32]);
void up_release_free(UpRelease *r);
bool up_compatible(const OgReleaseManifest *base, const OgReleaseManifest *next, bool rollback);
void up_baseline(OgReleaseManifest *m);

bool up_read_chunk(const char *path, uint64_t offset, uint8_t *buf, size_t len);
bool up_chunk_matches(const char *path, const OgReleaseFile *f, uint32_t index, uint8_t *buf);
bool up_file_matches(const char *path, const OgReleaseFile *f);
bool up_copy_file(const char *from, const char *to, const OgReleaseFile *f);
bool up_release_path(char *out, const char *root, const char *id, const char *file);
bool up_verify_directory(const char *dir, const OgReleaseManifest *m);

/* Returns 1 if loaded, 0 if absent or damaged, -1 if it cannot be read now. */
int up_state_read(const char *root, UpState *s);
bool up_state_write(const char *root, const UpState *s);
/* Whether all program files are there. Virus scanners and cleaning tools remove
 * some. Their content was verified when they were installed. */
bool up_program_present(const char *root, const UpRelease *r);
bool up_load_installed(const char *root, const char *id, const uint8_t hash[32],
                       const uint8_t key[32], UpRelease *out);
bool up_prepare_root(const char *root);

/* Internal transport override for deterministic updater tests. Set only while
 * no updater instance is running. */
typedef bool (*UpHttpGet)(const char *url, uint64_t offset, OgHttpCallback cb, void *user);
extern UpHttpGet up_test_http;

#endif