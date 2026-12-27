#ifndef OG_UPDATES_DISCOVERY_H
#define OG_UPDATES_DISCOVERY_H
#include "internal.h"

#define UP_URL 1024

typedef struct {
    char manifest[UP_URL];
    char tag[64];
} UpGithub;

/* Parse a GitHub release response and retain only the requested manifest and
 * content assets. */
bool up_github_parse(const uint8_t *data, size_t len, const char *platform, UpGithub *out);
bool up_url_valid(const char *url);
bool up_asset_name(char *out, size_t cap, const uint8_t hash[32]);

#endif