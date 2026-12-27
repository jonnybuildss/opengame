#ifndef OG_UPDATES_H
#define OG_UPDATES_H
#include "og/platform.h"
#include "og/security.h"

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

#endif
