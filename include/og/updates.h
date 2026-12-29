#ifndef OG_UPDATES_H
#define OG_UPDATES_H
#include "og/platform.h"
#include "og/security.h"

/* Every copy that players already have enforces these limits. A release beyond
 * them would never reach those copies. */
#define OG_UPDATE_CHUNK (64 * 1024)
#define OG_UPDATE_MAX_FILES 32
#define OG_UPDATE_MAX_SIZE (128 * 1024 * 1024)

typedef struct OgUpdater OgUpdater;

typedef enum {
    OG_UPDATE_IDLE = 0,
    OG_UPDATE_CHECKING,
    OG_UPDATE_CURRENT,
    OG_UPDATE_AVAILABLE,
    OG_UPDATE_DOWNLOADING,
    OG_UPDATE_STAGED,
    OG_UPDATE_ERROR,
    OG_UPDATE_DISABLED
} OgUpdateState;

typedef struct {
    char install_dir[512];     /* managed installation directory */
    char source_url[512];      /* GitHub latest-release API URL or direct manifest URL */
    char mirror_url[512];      /* optional alternative base URL */
    uint8_t public_key[32];
    bool has_key;
    bool automatic;
    bool auto_download;
    bool peer_sharing;
    unsigned poll_seconds;
    uint32_t download_kbps;
    uint32_t upload_kbps;
} OgUpdateConfig;

typedef struct {
    OgUpdateState state;
    char version[32];
    char message[192];
    uint64_t downloaded, total;
    bool security_update;
    bool restart_required;
    uint16_t protocol_min, protocol_max;
} OgUpdateStatus;

/* Peer exchange callback interface. Implementations must be thread-safe or
 * queue requests; the updater calls these from its worker thread. */
typedef struct {
    void *user;
    /* Fetch one verified-manifest chunk from a consenting peer.
     * Returns true and fills out with exactly len bytes. */
    bool (*fetch)(void *user, const uint8_t hash[32], uint8_t *out, size_t len);
} OgUpdatePeers;

void og_update_config_defaults(OgUpdateConfig *c, const char *install_dir);
OgUpdater *og_update_create(const OgUpdateConfig *c);
void og_update_destroy(OgUpdater *u);
void og_update_poll(OgUpdater *u);
bool og_update_check(OgUpdater *u, bool force);
bool og_update_download(OgUpdater *u);
void og_update_cancel(OgUpdater *u);
void og_update_status(OgUpdater *u, OgUpdateStatus *out);
/* True until the current operation has completely finished. */
bool og_update_busy(OgUpdater *u);
void og_update_configure(OgUpdater *u, const OgUpdateConfig *c);
void og_update_set_peers(OgUpdater *u, const OgUpdatePeers *peers);

/* Install a verified staged update by atomically switching the active version.
 * The running executable is preserved. */
bool og_update_install(OgUpdater *u);
bool og_update_rollback(OgUpdater *u);
/* Resolve the active executable in a managed installation. */
bool og_update_active_executable(const char *install_dir, char *out, size_t cap);

/* Serve only chunks belonging to the currently verified official release. */
bool og_update_get_chunk(OgUpdater *u, const uint8_t hash[32], uint8_t *out, size_t cap, size_t *len);

/* Additive interfaces for managed installations and release tooling.
 * Bandwidth values in OgUpdateConfig are KiB/s (1024 bytes/s); zero means
 * unlimited. Peer sharing is disabled by default. */
#define OG_UPDATE_OFFICIAL_URL "https://api.github.com/repos/jonnybuildss/opengame/releases/latest"
const char *og_update_default_source(void);
#define OG_UPDATE_MANIFEST_MAX (256 * 1024)
#define OG_UPDATE_PATH_MAX 160

typedef enum {
    OG_RELEASE_RUNTIME = 1, /* executable or native library; restart required */
    OG_RELEASE_ASSET = 2,   /* hot-reloadable asset or shader */
    OG_RELEASE_CONFIG = 3,  /* hot-reloadable default configuration */
    OG_RELEASE_DATA = 4     /* compatible gameplay data */
} OgReleaseFileKind;

enum {
    OG_MIGRATION_NONE = 0,
    OG_MIGRATION_BACKUP = 1 /* back up saves before the new release migrates them */
};

typedef struct {
    char path[OG_UPDATE_PATH_MAX];
    OgReleaseFileKind kind;
    uint64_t size;
    uint8_t hash[32];
    uint32_t chunk_count;
    uint8_t (*chunks)[32];
} OgReleaseFile;

typedef struct {
    char version[32];
    char platform[32];
    char executable[OG_UPDATE_PATH_MAX];
    uint16_t protocol_min, protocol_max;
    /* Installed protocol ranges from which this release permits an upgrade. */
    uint16_t upgrade_protocol_min, upgrade_protocol_max;
    uint32_t content_version;
    uint32_t save_read_min, save_read_max, save_write;
    uint8_t migration;
    bool security_update;
    uint64_t expires; /* Unix time; zero means no expiration */
    uint64_t total_size;
    uint32_t file_count;
    OgReleaseFile files[OG_UPDATE_MAX_FILES];
    /* Format 2 metadata. An empty network name selects the legacy format 1. */
    char network[48];
    uint32_t security_level;
    uint32_t min_security_level;
    uint32_t content_min;
    uint32_t save_write_min; /* oldest save format this release can write */
} OgReleaseManifest;

typedef struct {
    char version[32];
    char previous_version[32];
    char directory[1024];  /* root of the active release payload */
    char executable[1024];
    char assets[1024];
    char shaders[1024];
    char config[1024];
    uint16_t protocol_min, protocol_max;
    uint32_t content_version;
    uint32_t save_read_min, save_read_max, save_write;
    uint8_t migration;
    bool security_update;
    uint32_t security_level;
    uint32_t min_security_level;
    uint32_t content_min;
    uint32_t save_write_min;
    char id[64];
    uint8_t hash[32];
} OgUpdateRelease;

/* Verify the signature first, then decode and validate. out must be freed with
 * og_update_manifest_free after a successful call. */
bool og_update_manifest_decode(const void *data, size_t len, const uint8_t public_key[32],
                               OgReleaseManifest *out);
void og_update_manifest_free(OgReleaseManifest *m);
bool og_update_manifest_sign(const OgReleaseManifest *m, const OgIdentity *key,
                             uint8_t **out, size_t *out_len);
bool og_update_path_safe(const char *path);

/* The key that updates must be signed with: OG_UPDATE_PUBLIC_KEY, or
 * OG_DESKTOP_UPDATE_PUBLIC_KEY in desktop releases. Fails and clears key in
 * builds that have neither. */
bool og_update_trusted_key(uint8_t key[32]);

/* Resolve the active release. A NULL public_key uses og_update_trusted_key.
 * Fails if no trusted key is available. */
bool og_update_active_release(const char *install_dir, const uint8_t *public_key,
                              OgUpdateRelease *out);

/* A Dock or taskbar shortcut to an updated game points at one installed
 * version. Protect the version containing this executable from cleanup. */
bool og_update_keep_running(const char *install_dir);

/* Describe the verified staged update and whether installing it needs a restart. */
bool og_update_staged_release(OgUpdater *u, OgUpdateRelease *out, bool *restart_required);

/* Create a managed installation from a local payload directory. Refuses to
 * replace an existing managed installation. */
bool og_update_initialize(const char *install_dir, const char *source_dir,
                          const void *manifest, size_t len, const uint8_t public_key[32]);

#endif
