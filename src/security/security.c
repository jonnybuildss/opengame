#include "og/security.h"
#include "og/platform.h"
#include "monocypher.h"
#include "monocypher-ed25519.h"

void og_hash(uint8_t out[32], const void *data, size_t len) {
    crypto_blake2b(out, 32, (const uint8_t *)data, len);
}
void og_hash_keyed(uint8_t out[32], const uint8_t key[32], const void *data, size_t len) {
    crypto_blake2b_keyed(out, 32, key, 32, (const uint8_t *)data, len);
}
bool og_equal(const void *a, const void *b, size_t len) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    uint8_t d = 0;
    for (size_t i = 0; i < len; i++) d |= (uint8_t)(x[i] ^ y[i]);
    return d == 0;
}
bool og_is_zero(const uint8_t *data, size_t len) {
    uint8_t d = 0;
    for (size_t i = 0; i < len; i++) d |= data[i];
    return d == 0;
}
void og_wipe(void *data, size_t len) { crypto_wipe(data, len); }

bool og_identity_from_seed(OgIdentity *id, const uint8_t seed[32], const char *name) {
    if (!og_text_valid(name, sizeof(id->name), false)) return false;
    uint8_t tmp[32];
    memcpy(id->seed, seed, 32);
    memcpy(tmp, seed, 32);
    crypto_ed25519_key_pair(id->secret, id->public_key, tmp);
    og_wipe(tmp, sizeof(tmp));
    return og_copy(id->name, sizeof(id->name), name);
}
bool og_identity_generate(OgIdentity *id, const char *name) {
    uint8_t seed[32];
    if (!og_random(seed, sizeof(seed))) return false;
    bool ok = og_identity_from_seed(id, seed, name);
    og_wipe(seed, sizeof(seed));
    return ok;
}

static void identity_encode(const OgIdentity *id, OgWriter *w) {
    og_put(w, "OGID", 4);
    og_put_u8(w, 1);
    og_put(w, id->seed, 32);
    og_put_str(w, id->name);
}
static bool identity_decode(OgIdentity *id, const uint8_t *data, size_t len) {
    OgReader r = og_reader(data, len);
    char magic[4], name[32];
    uint8_t seed[32];
    og_get(&r, magic, 4);
    uint8_t version = og_get_u8(&r);
    og_get(&r, seed, 32);
    og_get_str(&r, name, sizeof(name));
    bool ok = og_reader_done(&r) && memcmp(magic, "OGID", 4) == 0 && version == 1;
    if (ok) ok = og_identity_from_seed(id, seed, name);
    og_wipe(seed, sizeof(seed));
    return ok;
}

bool og_identity_save(const OgIdentity *id, const char *path) {
    OgWriter w;
    og_writer_init(&w, 256);
    identity_encode(id, &w);
    bool ok = w.ok && og_file_write_atomic(path, w.data, w.len, true);
    if (w.data) og_wipe(w.data, w.cap);
    og_writer_free(&w);
    return ok;
}

bool og_identity_load(OgIdentity *id, const char *path, const char *default_name) {
    if (!og_file_exists(path)) {
        return og_identity_generate(id, default_name) && og_identity_save(id, path);
    }
    uint8_t *data = NULL;
    size_t len = 0;
    if (!og_file_read(path, &data, &len, 256)) return false;
    bool ok = identity_decode(id, data, len);
    og_wipe(data, len);
    og_free(data);
    return ok;
}

static bool derive(const char *passphrase, const uint8_t salt[16], uint8_t key[32]) {
    if (!passphrase) return false;
    size_t plen = 0;
    while (plen <= 1024 && passphrase[plen]) plen++;
    if (plen < 8 || plen > 1024) return false;
    crypto_argon2_config cfg = {CRYPTO_ARGON2_ID, 32768, 3, 1};
    crypto_argon2_inputs in = {
        (const uint8_t *)passphrase, salt,
        (uint32_t)plen, 16
    };
    void *work = og_alloc((size_t)cfg.nb_blocks * 1024);
    if (!work) return false;
    crypto_argon2(key, 32, work, cfg, in, crypto_argon2_no_extras);
    og_wipe(work, (size_t)cfg.nb_blocks * 1024);
    og_free(work);
    return true;
}

/* Encrypted backup: magic, version, salt, nonce, tag, ciphertext. */
bool og_identity_backup(const OgIdentity *id, const char *path, const char *passphrase) {
    OgWriter w;
    og_writer_init(&w, 256);
    identity_encode(id, &w);
    uint8_t out[512] = {0}, key[32];
    bool ok = false;
    if (!w.ok) goto done;
    memcpy(out, "OGIB", 4);
    out[4] = 1;
    if (!og_random(out + 5, 40) || !derive(passphrase, out + 5, key)) goto done;
    crypto_aead_lock(out + 61, out + 45, key, out + 21, out, 45, w.data, w.len);
    ok = og_file_write_atomic(path, out, 61 + w.len, true);
done:
    og_wipe(key, sizeof(key));
    og_wipe(out, sizeof(out));
    if (w.data) og_wipe(w.data, w.cap);
    og_writer_free(&w);
    return ok;
}

bool og_identity_restore(OgIdentity *id, const char *path, const char *passphrase) {
    uint8_t *data = NULL, plain[256], key[32];
    size_t len = 0;
    bool ok = false;
    if (!og_file_read(path, &data, &len, 256 + 61)) return false;
    if (len <= 61 || memcmp(data, "OGIB", 4) != 0 || data[4] != 1) goto done;
    if (!derive(passphrase, data + 5, key)) goto done;
    if (crypto_aead_unlock(plain, data + 45, key, data + 21, data, 45, data + 61, len - 61) != 0) goto done;
    ok = identity_decode(id, plain, len - 61);
done:
    og_wipe(key, sizeof(key));
    og_wipe(plain, sizeof(plain));
    og_free(data);
    return ok;
}

static bool domain_hash(uint8_t out[32], const char *domain, const void *data, size_t len) {
    if (!domain || (!data && len)) return false;
    size_t n = 0;
    while (n <= UINT16_MAX && domain[n]) n++;
    if (n > UINT16_MAX) return false;
    crypto_blake2b_ctx c;
    crypto_blake2b_init(&c, 32);
    uint8_t prefix[2] = {(uint8_t)n, (uint8_t)(n >> 8)};
    crypto_blake2b_update(&c, (const uint8_t *)"opengame-signature-v1", 21);
    crypto_blake2b_update(&c, prefix, 2);
    crypto_blake2b_update(&c, (const uint8_t *)domain, n);
    if (len) crypto_blake2b_update(&c, (const uint8_t *)data, len);
    crypto_blake2b_final(&c, out);
    return true;
}
void og_sign(const OgIdentity *id, const char *domain, const void *data, size_t len, uint8_t sig[64]) {
    uint8_t h[32];
    if (!id || !sig || !domain_hash(h, domain, data, len)) {
        if (sig) memset(sig, 0, 64);
        return;
    }
    crypto_ed25519_sign(sig, id->secret, h, sizeof(h));
}
bool og_verify(const uint8_t public_key[32], const char *domain, const void *data, size_t len, const uint8_t sig[64]) {
    uint8_t h[32];
    if (!public_key || !sig || !domain_hash(h, domain, data, len)) return false;
    return crypto_ed25519_check(sig, public_key, h, sizeof(h)) == 0;
}
