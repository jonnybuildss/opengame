#include "discovery.h"

/* A bundle has one record per architecture. Records contain the ordinary
 * signed manifest and an offset for each file, in manifest order. No archive
 * path or executable bit is ever taken from the network by the installer. */
bool up_bundle_valid(const UpRelease *r) {
    if (!r->bundle.size || r->bundle.size > UP_BUNDLE_MAX) return false;
    for (uint32_t i = 0; i < r->m.file_count; i++) {
        uint32_t start = r->bundle.offset[i];
        if (start > r->bundle.size || r->m.files[i].size > r->bundle.size - start) return false;
    }
    return true;
}

static bool records(UpRelease *out, OgReader r, uint32_t size,
                    const char *platform, const uint8_t key[32]) {
    unsigned count = og_get_u8(&r);
    if (!count || count > 2) return false;
    UpRelease *item = og_calloc(1, sizeof(*item));
    if (!item) return false;
    bool ok = false;
    for (unsigned i = 0; i < count; i++) {
        uint32_t n = og_get_u32(&r);
        if (!r.ok || !n || n > r.len - r.pos ||
            !up_release_decode(item, r.data + r.pos, n, key)) goto done;
        r.pos += n;
        item->bundle.size = size;
        for (uint32_t j = 0; j < item->m.file_count; j++)
            item->bundle.offset[j] = og_get_u32(&r);
        if (!r.ok || !up_bundle_valid(item)) goto done;
        if (!strcmp(item->m.platform, platform)) {
            if (out->raw) goto done;
            *out = *item;
            memset(item, 0, sizeof(*item));
        } else up_release_free(item);
    }
    ok = og_reader_done(&r) && out->raw;
done:
    up_release_free(item);
    og_free(item);
    if (!ok) up_release_free(out);
    return ok;
}

/* Hex keeps ZIP comments printable and prevents embedded ZIP end markers.
 * The final four hex digits encode the little-endian binary record length. */
bool up_bundle_decode(UpRelease *out, const uint8_t *tail, size_t len, uint32_t size,
                      const char *platform, const uint8_t key[32]) {
    memset(out, 0, sizeof(*out));
    if (!tail || len < 12 || len > size || size > UP_BUNDLE_MAX ||
        memcmp(tail + len - 8, UP_TAIL_MAGIC, 8)) return false;
    char length[5] = {0};
    uint8_t bytes[2];
    memcpy(length, tail + len - 12, 4);
    if (!og_hex_decode(length, bytes, 2)) return false;
    size_t n = bytes[0] + 256u * bytes[1];
    if (!n || 2 * n + 12 > OG_MIN(len, UP_TAIL_MAX)) return false;
    char *buf = og_alloc(2 * n + 1);
    if (!buf) return false;
    memcpy(buf, tail + len - 12 - 2 * n, 2 * n);
    buf[2 * n] = 0;
    bool ok = og_hex_decode(buf, (uint8_t *)buf, n) &&
              records(out, og_reader(buf, n), size, platform, key);
    og_free(buf);
    return ok;
}
