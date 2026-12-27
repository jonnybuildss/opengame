#ifndef OG_SECURITY_H
#define OG_SECURITY_H
#include "og/core.h"

#define OG_KEY_SIZE 32
#define OG_SIG_SIZE 64

typedef struct {
    uint8_t seed[32];
    uint8_t secret[64];
    uint8_t public_key[32];
    char name[32];
} OgIdentity;

void og_hash(uint8_t out[32], const void *data, size_t len);
void og_hash_keyed(uint8_t out[32], const uint8_t key[32], const void *data, size_t len);
bool og_equal(const void *a, const void *b, size_t len);
bool og_is_zero(const uint8_t *data, size_t len);
void og_wipe(void *data, size_t len);

bool og_identity_from_seed(OgIdentity *id, const uint8_t seed[32], const char *name);
bool og_identity_generate(OgIdentity *id, const char *name);
/* Loads an existing identity or creates one only if the file does not exist.
 * A corrupt existing identity is an error and is never overwritten. */
bool og_identity_load(OgIdentity *id, const char *path, const char *default_name);
bool og_identity_save(const OgIdentity *id, const char *path);
bool og_identity_backup(const OgIdentity *id, const char *path, const char *passphrase);
bool og_identity_restore(OgIdentity *id, const char *path, const char *passphrase);
void og_sign(const OgIdentity *id, const char *domain, const void *data, size_t len, uint8_t sig[64]);
bool og_verify(const uint8_t public_key[32], const char *domain, const void *data, size_t len, const uint8_t sig[64]);

#endif
