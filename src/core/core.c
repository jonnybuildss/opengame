#include "og/core.h"

void og_writer_init(OgWriter *w, size_t max) {
    memset(w, 0, sizeof(*w));
    w->max = max;
    w->ok = true;
}
void og_writer_free(OgWriter *w) {
    og_free(w->data);
    memset(w, 0, sizeof(*w));
}
void og_writer_reset(OgWriter *w) {
    w->len = 0;
    w->ok = true;
}
void og_put(OgWriter *w, const void *data, size_t len) {
    if (!w->ok) return;
    if (len > w->max - w->len) { w->ok = false; return; }
    if (len == 0) return;
    size_t need = w->len + len;
    if (need > w->cap) {
        size_t cap = w->cap ? w->cap : 256;
        if (cap > w->max) cap = w->max;
        while (cap < need) {
            if (cap > w->max / 2) { cap = w->max; break; }
            cap *= 2;
        }
        uint8_t *p = (uint8_t *)og_realloc(w->data, cap);
        if (!p) { w->ok = false; return; }
        w->data = p;
        w->cap = cap;
    }
    memcpy(w->data + w->len, data, len);
    w->len = need;
}
void og_put_u8(OgWriter *w, uint8_t v) { og_put(w, &v, 1); }
void og_put_u16(OgWriter *w, uint16_t v) {
    uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    og_put(w, b, 2);
}
void og_put_u32(OgWriter *w, uint32_t v) {
    uint8_t b[4];
    for (int i = 0; i < 4; i++) b[i] = (uint8_t)(v >> (8 * i));
    og_put(w, b, 4);
}
void og_put_u64(OgWriter *w, uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; i++) b[i] = (uint8_t)(v >> (8 * i));
    og_put(w, b, 8);
}
void og_put_i32(OgWriter *w, int32_t v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    og_put_u32(w, u);
}
void og_put_f32(OgWriter *w, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    og_put_u32(w, u);
}
void og_put_f64(OgWriter *w, double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    og_put_u64(w, u);
}
void og_put_str(OgWriter *w, const char *s) {
    size_t n = strlen(s);
    if (n > UINT16_MAX) { w->ok = false; return; }
    og_put_u16(w, (uint16_t)n);
    og_put(w, s, n);
}

OgReader og_reader(const void *data, size_t len) {
    OgReader r = {(const uint8_t *)data, len, 0, data != NULL || len == 0};
    return r;
}
void og_get(OgReader *r, void *out, size_t len) {
    if (!r->ok || len > r->len - r->pos) {
        r->ok = false;
        if (out && len) memset(out, 0, len);
        return;
    }
    if (len) memcpy(out, r->data + r->pos, len);
    r->pos += len;
}
uint8_t og_get_u8(OgReader *r) { uint8_t v; og_get(r, &v, 1); return v; }
uint16_t og_get_u16(OgReader *r) {
    uint8_t b[2]; og_get(r, b, 2);
    return (uint16_t)(b[0] | ((uint16_t)b[1] << 8));
}
uint32_t og_get_u32(OgReader *r) {
    uint8_t b[4]; og_get(r, b, 4);
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)b[i] << (8 * i);
    return v;
}
uint64_t og_get_u64(OgReader *r) {
    uint8_t b[8]; og_get(r, b, 8);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)b[i] << (8 * i);
    return v;
}
int32_t og_get_i32(OgReader *r) {
    uint32_t u = og_get_u32(r);
    int32_t v; memcpy(&v, &u, 4); return v;
}
float og_get_f32(OgReader *r) {
    uint32_t u = og_get_u32(r);
    float v; memcpy(&v, &u, 4);
    if (!isfinite(v)) { r->ok = false; return 0; }
    return v;
}
double og_get_f64(OgReader *r) {
    uint64_t u = og_get_u64(r);
    double v; memcpy(&v, &u, 8);
    if (!isfinite(v)) { r->ok = false; return 0; }
    return v;
}
bool og_text_valid(const char *s, size_t cap, bool allow_empty) {
    if (!s) return false;
    size_t n = 0;
    while (n < cap && s[n]) {
        unsigned char c = (unsigned char)s[n];
        if (c < 32 || c == 127) return false;
        n++;
    }
    return n < cap && (allow_empty || n > 0);
}
void og_get_str(OgReader *r, char *out, size_t cap) {
    uint16_t n = og_get_u16(r);
    if (!cap || n >= cap) {
        r->ok = false;
        if (cap) out[0] = 0;
        return;
    }
    og_get(r, out, n);
    out[n] = 0;
    if (!r->ok || strlen(out) != n || !og_text_valid(out, cap, true)) {
        r->ok = false;
        out[0] = 0;
    }
}
bool og_reader_done(const OgReader *r) { return r->ok && r->pos == r->len; }

bool og_copy(char *dst, size_t cap, const char *src) {
    if (!dst || !cap || !src) return false;
    size_t n = strlen(src);
    if (n >= cap) { dst[0] = 0; return false; }
    memmove(dst, src, n + 1);
    return true;
}
bool og_path(char *dst, size_t cap, const char *dir, const char *name) {
    if (!dst || !cap || !dir || !name) return false;
    size_t a = strlen(dir), b = strlen(name);
    size_t sep = a > 0 && dir[a - 1] != '/' && dir[a - 1] != '\\' ? 1 : 0;
    if (a >= cap || sep >= cap - a || b >= cap - a - sep) { dst[0] = 0; return false; }
    memcpy(dst, dir, a);
    if (sep) dst[a++] = '/';
    memcpy(dst + a, name, b + 1);
    return true;
}
void og_hex_encode(const uint8_t *in, size_t len, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = hex[in[i] >> 4];
        out[2 * i + 1] = hex[in[i] & 15];
    }
    out[2 * len] = 0;
}
static int unhex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool og_hex_decode(const char *in, uint8_t *out, size_t len) {
    if (!in || strlen(in) != len * 2) return false;
    for (size_t i = 0; i < len; i++) {
        int a = unhex(in[2 * i]), b = unhex(in[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = (uint8_t)((a << 4) | b);
    }
    return true;
}
int32_t og_floor_div(int32_t a, int32_t b) {
    int32_t q = a / b, r = a % b;
    return (r != 0 && ((r < 0) != (b < 0))) ? q - 1 : q;
}
int32_t og_floor_mod(int32_t a, int32_t b) {
    int32_t r = a % b;
    return (r != 0 && ((r < 0) != (b < 0))) ? r + b : r;
}
uint64_t og_mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

/* LZ compression: groups of eight tokens, each preceded by a flag byte.
 * A clear flag denotes a literal; a set flag denotes a 16-bit distance and
 * an 8-bit length minus 3. */
static uint32_t hash3(const uint8_t *p) {
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    return (v * 2654435761u) >> 20;
}

bool og_compress(const uint8_t *in, size_t len, uint8_t **out, size_t *out_len) {
    if (!out || !out_len) return false;
    *out = NULL; *out_len = 0;
    if ((!in && len) || len > SIZE_MAX / 2 || len > UINT32_MAX) return false;
    size_t cap = len + len / 8 + 16;
    uint8_t *dst = (uint8_t *)og_alloc(cap);
    if (!dst) return false;
    uint32_t table[4096];
    memset(table, 0xff, sizeof(table));
    size_t i = 0, o = 0;
    while (i < len) {
        size_t flag_pos = o++;
        uint8_t flags = 0;
        for (int bit = 0; bit < 8 && i < len; bit++) {
            size_t match = 0, dist = 0;
            if (len - i >= 4) {
                uint32_t h = hash3(in + i);
                uint32_t prev = table[h];
                table[h] = (uint32_t)i;
                if (prev != UINT32_MAX && i > prev && i - prev <= 65535 &&
                    memcmp(in + prev, in + i, 4) == 0) {
                    dist = i - prev;
                    match = 4;
                    size_t limit = len - i;
                    if (limit > 258) limit = 258;
                    while (match < limit && in[prev + match] == in[i + match]) match++;
                }
            }
            if (match >= 4) {
                flags |= (uint8_t)(1u << bit);
                dst[o++] = (uint8_t)dist;
                dst[o++] = (uint8_t)(dist >> 8);
                dst[o++] = (uint8_t)(match - 3);
                i += match;
            } else {
                dst[o++] = in[i++];
            }
        }
        dst[flag_pos] = flags;
    }
    *out = dst;
    *out_len = o;
    return true;
}

bool og_decompress(const uint8_t *in, size_t len, size_t expected, uint8_t **out) {
    if (!out) return false;
    *out = NULL;
    if ((!in && len) || (!len && expected)) return false;
    uint8_t *dst = (uint8_t *)og_alloc(expected ? expected : 1);
    if (!dst) return false;
    size_t i = 0, o = 0;
    while (i < len) {
        uint8_t flags = in[i++];
        for (int bit = 0; bit < 8; bit++) {
            if (i == len) {
                if (flags >> bit) goto fail;
                break;
            }
            if (flags & (1u << bit)) {
                if (len - i < 3) goto fail;
                size_t dist = (size_t)in[i] | ((size_t)in[i + 1] << 8);
                size_t n = (size_t)in[i + 2] + 3;
                i += 3;
                if (!dist || dist > o || n > expected - o) goto fail;
                if (dist >= n) {
                    memcpy(dst + o, dst + o - dist, n);
                } else if (dist == 1) {
                    memset(dst + o, dst[o - 1], n);
                } else {
                    for (size_t k = 0; k < n; k++) dst[o + k] = dst[o + k - dist];
                }
                o += n;
            } else {
                if (o == expected) goto fail;
                dst[o++] = in[i++];
            }
        }
    }
    if (o != expected) goto fail;
    *out = dst;
    return true;
fail:
    og_free(dst);
    return false;
}
