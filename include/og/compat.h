#ifndef OG_COMPAT_H
#define OG_COMPAT_H

#include "og/updates.h"

/* Network identity and release compatibility.
 *
 * A network identifier is derived from a network name and the release signing
 * key. Signed release manifests identify which release a peer claims to run.
 * They do not attest the code a remote peer is actually executing. */

#define OG_POLICY_MAX_REVOKED 32
#define OG_POLICY_MAX_BYTES 2048
#define OG_INSTALLED_MAX 8

typedef enum {
    OG_COMPAT_OK = 0,
    OG_COMPAT_NETWORK,
    OG_COMPAT_PROTOCOL,
    OG_COMPAT_CONTENT,
    OG_COMPAT_SECURITY,
    OG_COMPAT_UNSIGNED,
    OG_COMPAT_SIGNATURE,
    OG_COMPAT_REVOKED,
    OG_COMPAT_EXPIRED,
    OG_COMPAT_MISMATCH
} OgCompatResult;

typedef struct {
    char name[48];
    uint8_t id[32];
    uint8_t release_key[32];
    bool signed_releases; /* true when a release signing key is configured */
    bool official;
} OgNetwork;

typedef struct {
    char version[32];
    uint16_t protocol_min, protocol_max;
    uint32_t content_min, content_max;
    uint32_t security_level, min_security_level;
    uint8_t release_hash[32];
} OgReleaseInfo;

typedef struct {
    uint64_t sequence;
    uint32_t min_security_level;
    uint16_t min_protocol;
    uint8_t revoked_count;
    uint8_t revoked[OG_POLICY_MAX_REVOKED][32];
} OgSecurityPolicy;

bool og_network_init(OgNetwork *n, const char *name, const uint8_t *release_key);
/* Uses OG_NETWORK_NAME and OG_UPDATE_PUBLIC_KEY. */
bool og_network_default(OgNetwork *n);
bool og_network_equal(const OgNetwork *a, const OgNetwork *b);
uint16_t og_network_discovery_port(const OgNetwork *n, uint16_t base);

void og_release_local(OgReleaseInfo *out);
int og_release_version_cmp(const char *a, const char *b);
void og_release_from_manifest(OgReleaseInfo *out, const OgReleaseManifest *m, const uint8_t hash[32]);

const char *og_compat_message(OgCompatResult r);
uint16_t og_compat_protocol(const OgReleaseInfo *a, const OgReleaseInfo *b);
uint32_t og_compat_content(const OgReleaseInfo *a, const OgReleaseInfo *b);
OgCompatResult og_compat_check(const OgNetwork *n, const OgReleaseInfo *local,
                               const OgReleaseInfo *remote, const OgSecurityPolicy *policy);

/* Verify a peer's signed manifest and confirm it matches the advertised info. */
OgCompatResult og_compat_verify_release(const OgNetwork *n, const OgReleaseInfo *local,
                                        const OgReleaseInfo *advertised,
                                        const void *manifest, size_t len,
                                        const OgSecurityPolicy *policy);

bool og_policy_sign(const OgSecurityPolicy *p, const OgNetwork *n, const OgIdentity *key,
                    uint8_t **out, size_t *len);
bool og_policy_decode(OgSecurityPolicy *out, const OgNetwork *n, const void *data, size_t len);
bool og_policy_revoked(const OgSecurityPolicy *p, const uint8_t hash[32]);
/* Accept a newer signed policy. Returns true if it replaced current. */
bool og_policy_accept(OgSecurityPolicy *current, const OgNetwork *n, const void *data, size_t len);

/* Local release verification. */
typedef struct {
    OgNetwork network;
    OgReleaseInfo info;
    uint8_t *manifest;
    size_t manifest_len;
    bool verified;
    char directory[1024];
    char error[160];
} OgLocalRelease;

/* Load the manifest beside a managed executable or a release.ogm next to a
 * standalone executable, and verify the executable on disk against it. */
bool og_local_release_load(OgLocalRelease *out, const OgNetwork *n, const char *executable,
                           const char *manifest_path);
void og_local_release_free(OgLocalRelease *r);
/* Append a signed manifest to a standalone executable so one file carries its
 * release proof. The manifest must describe the executable without the trailer. */
bool og_release_attach(const char *executable, const void *manifest, size_t len,
                       const uint8_t public_key[32], const char *output);
/* Re-verify the managed payload before hot-reloading its files. */
bool og_local_release_verify_payload(const OgLocalRelease *r);

/* Verify the bytes of one file belonging to an installed release. */
bool og_installed_verify_file(const char *install_dir, const OgNetwork *n, const char *id,
                              const char *relative, const void *data, size_t len);
/* True when two installed releases share identical runtime files. */
bool og_installed_same_runtime(const char *install_dir, const OgNetwork *n, const char *a, const char *b);

/* Installed version selection. */
typedef struct {
    OgUpdateRelease releases[OG_INSTALLED_MAX];
    size_t count;
} OgInstalledReleases;

bool og_installed_list(const char *install_dir, const OgNetwork *n, OgInstalledReleases *out);
/* Select the newest verified installed release compatible with a peer and a
 * save format. save_format 0 means any. Returns index or -1. */
int og_installed_select(const OgInstalledReleases *list, const OgNetwork *n,
                        const OgReleaseInfo *peer, uint32_t save_format,
                        const OgSecurityPolicy *policy);
bool og_installed_activate(const char *install_dir, const OgNetwork *n, const char *id);

/* World network binding stored beside a save directory. */
typedef struct {
    uint8_t network[32];
    uint32_t content_version;
} OgWorldBinding;
/* 1 loaded, 0 absent, -1 invalid */
int og_binding_read(const char *dir, OgWorldBinding *out);
bool og_binding_write(const char *dir, const OgWorldBinding *b);
/* Bind an unbound world, or verify an existing binding. */
OgCompatResult og_binding_claim(const char *dir, const OgNetwork *n, const OgReleaseInfo *local,
                                OgWorldBinding *out);

/* Restart resume ticket. */
typedef struct {
    char world[96];
    char invitation[512];
    uint8_t world_id[16];
    uint8_t host_key[32];
    uint16_t port;
    bool hosting;
    bool lan;
    uint8_t retry; /* 1 = invitation, 2 = public address */
    uint64_t expires;
} OgResume;
bool og_resume_write(const char *data_dir, const OgResume *r);
bool og_resume_take(const char *data_dir, OgResume *out);

/* Convert every world under worlds_dir to a format readable by target,
 * backing up each world first. Fails without switching if any world cannot
 * be converted. */
bool og_saves_prepare_rollback(const char *worlds_dir, const OgUpdateRelease *target,
                               char *error, size_t cap);
bool og_saves_backup(const char *world_dir, const char *label);

#endif
