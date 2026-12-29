#ifndef OG_UPDATES_DISCOVERY_H
#define OG_UPDATES_DISCOVERY_H
#include "internal.h"

#define UP_URL 1024

typedef struct {
    char manifest[UP_URL];
    char tag[64];
    char download[UP_URL];
    uint32_t size;
} UpGithub;

#define UP_BUNDLE_MAX (OG_UPDATE_MAX_SIZE + 1024 * 1024)
#define UP_TAIL_MAX 65535u
#define UP_TAIL_MAGIC "OGPKG001"
const char *up_download_name(const char *platform);
bool up_bundle_valid(const UpRelease *r);
bool up_bundle_decode(UpRelease *out, const uint8_t *tail, size_t len, uint32_t size,
                      const char *platform, const uint8_t key[32]);

/* Accept both standalone manifests and indexed downloads. */
bool up_github_parse(const uint8_t *data, size_t len, const char *platform, UpGithub *out);
bool up_url_valid(const char *url);
bool up_asset_name(char *out, size_t cap, const uint8_t hash[32]);

#endif