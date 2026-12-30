#include "internal.h"
#include <inttypes.h>

#if defined(__GNUC__) || defined(__clang__)

int32_t og_atomic_load(const OgAtomic *a) { return __atomic_load_n(&a->value, __ATOMIC_SEQ_CST); }
void og_atomic_store(OgAtomic *a, int32_t v) { __atomic_store_n(&a->value, v, __ATOMIC_SEQ_CST); }
int32_t og_atomic_add(OgAtomic *a, int32_t v) {
    return __atomic_add_fetch(&a->value, v, __ATOMIC_SEQ_CST);
}
bool og_atomic_cas(OgAtomic *a, int32_t expected, int32_t desired) {
    return __atomic_compare_exchange_n(&a->value, &expected, desired, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
int64_t og_atomic64_load(const OgAtomic64 *a) { return __atomic_load_n(&a->value, __ATOMIC_SEQ_CST); }
int64_t og_atomic64_add(OgAtomic64 *a, int64_t v) {
    return __atomic_add_fetch(&a->value, v, __ATOMIC_SEQ_CST);
}
bool og_atomic64_cas(OgAtomic64 *a, int64_t expected, int64_t desired) {
    return __atomic_compare_exchange_n(&a->value, &expected, desired, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

#elif defined(_MSC_VER)
#include <intrin.h>

int32_t og_atomic_load(const OgAtomic *a) {
    return (int32_t)_InterlockedCompareExchange((volatile long *)&a->value, 0, 0);
}
void og_atomic_store(OgAtomic *a, int32_t v) { (void)_InterlockedExchange((volatile long *)&a->value, v); }
int32_t og_atomic_add(OgAtomic *a, int32_t v) {
    uint32_t u = (uint32_t)_InterlockedExchangeAdd((volatile long *)&a->value, v) + (uint32_t)v;
    int32_t r; memcpy(&r, &u, sizeof(r)); return r;
}
bool og_atomic_cas(OgAtomic *a, int32_t expected, int32_t desired) {
    return _InterlockedCompareExchange((volatile long *)&a->value, desired, expected) == expected;
}
int64_t og_atomic64_load(const OgAtomic64 *a) {
    return (int64_t)_InterlockedCompareExchange64((volatile __int64 *)&a->value, 0, 0);
}
int64_t og_atomic64_add(OgAtomic64 *a, int64_t v) {
    uint64_t u = (uint64_t)_InterlockedExchangeAdd64((volatile __int64 *)&a->value, v) + (uint64_t)v;
    int64_t r; memcpy(&r, &u, sizeof(r)); return r;
}
bool og_atomic64_cas(OgAtomic64 *a, int64_t expected, int64_t desired) {
    return _InterlockedCompareExchange64((volatile __int64 *)&a->value, desired, expected) == expected;
}
#else
#error "No atomic operations available for this compiler"
#endif

char *ogp_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    if (n == SIZE_MAX) return NULL;
    char *p = og_alloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

const char *og_platform_name(void) {
#if defined(_WIN32)
#define OGP_OS "windows"
#elif defined(__APPLE__)
#define OGP_OS "macos"
#elif defined(__linux__)
#define OGP_OS "linux"
#else
#define OGP_OS "unknown"
#endif
#if defined(__x86_64__) || defined(_M_X64)
    return OGP_OS "-x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return OGP_OS "-aarch64";
#elif defined(__i386__) || defined(_M_IX86)
    return OGP_OS "-x86";
#elif defined(__arm__) || defined(_M_ARM)
    return OGP_OS "-arm";
#elif defined(__riscv) && __riscv_xlen == 64
    return OGP_OS "-riscv64";
#else
    return OGP_OS "-unknown";
#endif
}

static bool digit(char c) { return c >= '0' && c <= '9'; }
static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
static bool prefix_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (lower(*s) != lower(*prefix)) return false;
        s++; prefix++;
    }
    return true;
}

static bool parse_uint(const char *s, size_t n, unsigned max, unsigned *out) {
    if (!n || n > 5) return false;
    unsigned v = 0;
    for (size_t i = 0; i < n; i++) {
        if (!digit(s[i])) return false;
        v = v * 10 + (unsigned)(s[i] - '0');
    }
    if (v > max) return false;
    *out = v;
    return true;
}

bool og_addr_parse(const char *text, uint16_t default_port, OgAddr *out) {
    if (!text || !out) return false;
    uint32_t ip = 0;
    const char *p = text;
    for (int i = 0; i < 4; i++) {
        const char *start = p;
        while (digit(*p)) p++;
        size_t n = (size_t)(p - start);
        unsigned v;
        if (n > 3 || (n > 1 && start[0] == '0') || !parse_uint(start, n, 255, &v)) return false;
        ip = (ip << 8) | v;
        if (i < 3) {
            if (*p != '.') return false;
            p++;
        }
    }
    unsigned port = default_port;
    if (*p == ':') {
        p++;
        const char *start = p;
        while (digit(*p)) p++;
        if (!parse_uint(start, (size_t)(p - start), 65535, &port)) return false;
    }
    if (*p) return false;
    out->ip = ip;
    out->port = (uint16_t)port;
    return true;
}

bool og_ip_public(uint32_t ip) {
    static const struct { uint32_t net; int bits; } reserved[] = {
        {0x00000000u, 8}, {0x0a000000u, 8}, {0x64400000u, 10}, {0x7f000000u, 8}, {0xa9fe0000u, 16},
        {0xac100000u, 12}, {0xc0000000u, 24}, {0xc0000200u, 24}, {0xc0a80000u, 16}, {0xc6120000u, 15},
        {0xc6336400u, 24}, {0xcb007100u, 24}, {0xe0000000u, 3}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(reserved); i++)
        if ((ip ^ reserved[i].net) >> (32 - reserved[i].bits) == 0) return false;
    return true;
}

void og_addr_format(OgAddr addr, char *out, size_t cap) {
    if (!out || !cap) return;
    int n = snprintf(out, cap, "%u.%u.%u.%u:%u",
                     (unsigned)((addr.ip >> 24) & 255), (unsigned)((addr.ip >> 16) & 255),
                     (unsigned)((addr.ip >> 8) & 255), (unsigned)(addr.ip & 255),
                     (unsigned)addr.port);
    if (n < 0 || (size_t)n >= cap) out[0] = 0;
}

bool og_addr_equal(OgAddr a, OgAddr b) { return a.ip == b.ip && a.port == b.port; }

bool ogp_temp_path(const char *path, char *out, size_t cap) {
    if (!path || !*path || !out) return false;
    uint8_t rnd[12];
    if (!og_random(rnd, sizeof(rnd))) return false;
    char hex[25];
    og_hex_encode(rnd, sizeof(rnd), hex);
    /* Keep the temporary name short even when the destination name is near
       the filesystem's component limit. */
    size_t n = strlen(path), dir = 0;
    for (size_t i = 0; i < n; i++) {
        if (path[i] == '/') dir = i + 1;
#ifdef _WIN32
        if (path[i] == '\\' || (i == 1 && path[i] == ':')) dir = i + 1;
#endif
    }
    if (dir > (size_t)INT_MAX) return false;
    int r = snprintf(out, cap, "%.*s.og-%s.tmp", (int)dir, path, hex);
    return r >= 0 && (size_t)r < cap;
}

bool og_file_read(const char *path, uint8_t **out, size_t *len, size_t max) {
    if (out) *out = NULL;
    if (len) *len = 0;
    if (!path || !out || !len) return false;
    OgFile *f = og_file_open(path, "rb");
    if (!f) return false;
    uint64_t size = 0;
    bool ok = og_file_size(path, &size) && size <= max && size < SIZE_MAX;
    uint8_t *buf = NULL;
    size_t used = 0;
    if (ok) {
        buf = og_alloc((size_t)size + 1);
        ok = buf != NULL;
    }
    while (ok && used < (size_t)size) {
        size_t got = og_file_fread(f, buf + used, (size_t)size - used);
        if (!got) { ok = false; break; }
        used += got;
    }
    if (ok) {
        uint8_t extra;
        /* Detect growth or a concurrent replacement between opening and reading. */
        if (og_file_fread(f, &extra, 1) != 0) ok = false;
    }
    if (!og_file_close(f)) ok = false;
    if (!ok) {
        if (buf) {
            volatile uint8_t *v = buf;
            for (size_t i = 0; i < used; i++) v[i] = 0;
            og_free(buf);
        }
        return false;
    }
    buf[used] = 0;
    *out = buf;
    *len = used;
    return true;
}

/* UTF-8 */
size_t ogp_utf8_encode(uint32_t cp, char out[4]) {
    if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return 0;
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 63));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xe0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 63));
        out[2] = (char)(0x80 | (cp & 63));
        return 3;
    }
    out[0] = (char)(0xf0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 63));
    out[2] = (char)(0x80 | ((cp >> 6) & 63));
    out[3] = (char)(0x80 | (cp & 63));
    return 4;
}

size_t ogp_utf8_decode(const char *s, size_t len, uint32_t *cp) {
    if (!s || !len) return 0;
    const uint8_t *p = (const uint8_t *)s;
    uint32_t c = p[0];
    size_t n;
    uint32_t min;
    if (c < 0x80) { *cp = c; return 1; }
    if (c >= 0xc2 && c <= 0xdf) { n = 2; c &= 0x1f; min = 0x80; }
    else if (c >= 0xe0 && c <= 0xef) { n = 3; c &= 0x0f; min = 0x800; }
    else if (c >= 0xf0 && c <= 0xf4) { n = 4; c &= 7; min = 0x10000; }
    else return 0;
    if (len < n) return 0;
    for (size_t i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80) return 0;
        c = (c << 6) | (p[i] & 63);
    }
    if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return 0;
    *cp = c;
    return n;
}

bool ogp_utf8_valid(const char *s, size_t len) {
    if (!s) return false;
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        size_t n = ogp_utf8_decode(s + i, len - i, &cp);
        if (!n) return false;
        i += n;
    }
    return true;
}

/* Input */
void ogp_input_begin(OgInput *in) {
    memset(in->pressed, 0, sizeof(in->pressed));
    memset(in->released, 0, sizeof(in->released));
    memset(in->mouse_pressed, 0, sizeof(in->mouse_pressed));
    in->mouse_dx = 0;
    in->mouse_dy = 0;
    in->wheel = 0;
    memset(in->text, 0, sizeof(in->text));
    in->text_len = 0;
}

void ogp_input_key(OgInput *in, int key, bool down) {
    if (key <= 0 || key >= OG_KEY_COUNT) return;
    if (down) {
        if (!in->down[key]) in->pressed[key] = true;
        in->down[key] = true;
    } else {
        if (in->down[key]) in->released[key] = true;
        in->down[key] = false;
    }
}

void ogp_input_button(OgInput *in, int button, bool down) {
    if (button < 0 || button >= 3) return;
    if (down && !in->mouse_down[button]) in->mouse_pressed[button] = true;
    in->mouse_down[button] = down;
}

void ogp_input_focus(OgInput *in, bool focused) {
    in->focused = focused;
    if (!focused) {
        for (int i = 1; i < OG_KEY_COUNT; i++) ogp_input_key(in, i, false);
        memset(in->mouse_down, 0, sizeof(in->mouse_down));
    }
}

void ogp_input_codepoint(OgInput *in, uint32_t cp) {
    if (cp < 32 || (cp >= 127 && cp < 160)) return;
    char bytes[4];
    size_t n = ogp_utf8_encode(cp, bytes);
    if (!n || in->text_len >= sizeof(in->text) || n > sizeof(in->text) - 1 - in->text_len) return;
    memcpy(in->text + in->text_len, bytes, n);
    in->text_len += n;
    in->text[in->text_len] = 0;
}

void ogp_input_text(OgInput *in, const char *utf8) {
    if (!utf8) return;
    size_t len = strlen(utf8);
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        size_t n = ogp_utf8_decode(utf8 + i, len - i, &cp);
        if (!n) return;
        ogp_input_codepoint(in, cp);
        i += n;
    }
}

/* Project the last window position on every poll, even when the UI changed size
 * under a stationary pointer. Relative motion stays in native units. */
void ogp_input_copy(OgInput *out, const OgInput *raw, int win_w, int win_h, int ui_w, int ui_h) {
    if (!out) return;
    *out = *raw;
    if (win_w <= 0 || win_h <= 0) return;
    if (ui_w <= 0 || ui_h <= 0) { ui_w = win_w; ui_h = win_h; }
    int64_t mx = (int64_t)raw->mouse_x * ui_w / win_w;
    int64_t my = (int64_t)raw->mouse_y * ui_h / win_h;
    out->mouse_x = (int)OG_CLAMP(mx, 0, (int64_t)ui_w - 1);
    out->mouse_y = (int)OG_CLAMP(my, 0, (int64_t)ui_h - 1);
}

/* URLs */
static bool host_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || digit(c) || c == '-' || c == '.' || c == '_';
}

bool ogp_url_parse(const char *text, OgpUrl *out) {
    if (!text || !out) return false;
    size_t len = 0;
    while (len < OGP_URL_MAX && text[len]) {
        unsigned char c = (unsigned char)text[len];
        if (c <= 32 || c == 127 || c == '\\') return false;
        len++;
    }
    if (!len || len >= OGP_URL_MAX) return false;
    memset(out, 0, sizeof(*out));
    const char *p;
    if (prefix_ci(text, "https://")) { out->https = true; p = text + 8; }
    else if (prefix_ci(text, "http://")) { out->https = false; p = text + 7; }
    else return false;

    const char *end = p;
    while (*end && *end != '/' && *end != '?' && *end != '#') end++;
    const char *port = NULL;
    size_t host_len;
    bool ipv6 = false;
    if (p < end && *p == '[') {
        const char *close = p + 1;
        while (close < end && *close != ']') close++;
        if (close == end) return false;
        host_len = (size_t)(close - p - 1);
        if (!host_len || host_len >= sizeof(out->host)) return false;
        for (size_t i = 0; i < host_len; i++) {
            char c = p[1 + i];
            if (!(digit(c) || (lower(c) >= 'a' && lower(c) <= 'f') || c == ':' || c == '.')) return false;
            out->host[i] = lower(c);
        }
        if (close + 1 < end) {
            if (close[1] != ':') return false;
            port = close + 2;
        }
        ipv6 = true;
    } else {
        const char *h = p;
        while (h < end && *h != ':') h++;
        host_len = (size_t)(h - p);
        if (!host_len || host_len >= sizeof(out->host)) return false;
        for (size_t i = 0; i < host_len; i++) {
            if (!host_char(p[i])) return false;
            out->host[i] = lower(p[i]);
        }
        if (h < end) port = h + 1;
    }
    out->host[host_len] = 0;
    out->port = out->https ? 443 : 80;
    if (port) {
        unsigned v;
        if (!parse_uint(port, (size_t)(end - port), 65535, &v) || v == 0) return false;
        out->port = (uint16_t)v;
    }
    if (ipv6) out->loopback = strcmp(out->host, "::1") == 0;
    else out->loopback = strcmp(out->host, "127.0.0.1") == 0 || strcmp(out->host, "localhost") == 0;
    if (!out->https && !out->loopback) return false;

    size_t n = 0;
    if (*end != '/') out->path[n++] = '/';
    static const char hex[] = "0123456789ABCDEF";
    for (; *end && *end != '#'; end++) {
        unsigned char c = (unsigned char)*end;
        if (c >= 128) {
            if (n + 3 >= sizeof(out->path)) return false;
            out->path[n++] = '%';
            out->path[n++] = hex[c >> 4];
            out->path[n++] = hex[c & 15];
        } else {
            if (n + 1 >= sizeof(out->path)) return false;
            out->path[n++] = (char)c;
        }
    }
    out->path[n] = 0;
    return true;
}

bool ogp_url_format(const OgpUrl *u, char *out, size_t cap) {
    if (!u || !out || !cap) return false;
    bool v6 = strchr(u->host, ':') != NULL;
    bool default_port = u->port == (u->https ? 443 : 80);
    char port[8] = "";
    if (!default_port) snprintf(port, sizeof(port), ":%u", (unsigned)u->port);
    int n = snprintf(out, cap, "%s://%s%s%s%s%s", u->https ? "https" : "http",
                     v6 ? "[" : "", u->host, v6 ? "]" : "", port, u->path);
    return n >= 0 && (size_t)n < cap;
}

bool ogp_is_redirect(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

/* Remove '.' and '..' segments from an absolute path, preserving its query. */
static bool normalize_path(const char *in, char *out, size_t cap) {
    size_t n = 0;
    const char *p = in;
    if (cap < 2) return false;
    /* RFC 3986 section 5.2.4. */
    while (*p && *p != '?' && *p != '#') {
        if (strncmp(p, "../", 3) == 0) { p += 3; continue; }
        if (strncmp(p, "./", 2) == 0) { p += 2; continue; }
        if (strncmp(p, "/./", 3) == 0) { p += 2; continue; }
        if (strncmp(p, "/.", 2) == 0 && (p[2] == 0 || p[2] == '?' || p[2] == '#')) {
            p += 2;
            if (n + 1 >= cap) return false;
            out[n++] = '/';
            continue;
        }
        bool parent_mid = strncmp(p, "/../", 4) == 0;
        bool parent_end = strncmp(p, "/..", 3) == 0 && (p[3] == 0 || p[3] == '?' || p[3] == '#');
        if (parent_mid || parent_end) {
            p += 3;
            while (n > 0 && out[n - 1] != '/') n--;
            if (n > 0) n--;
            if (parent_end) {
                if (n + 1 >= cap) return false;
                out[n++] = '/';
            }
            continue;
        }
        if ((p[0] == '.' && (p[1] == 0 || p[1] == '?' || p[1] == '#'))) { p++; continue; }
        if (p[0] == '.' && p[1] == '.' && (p[2] == 0 || p[2] == '?' || p[2] == '#')) { p += 2; continue; }
        do {
            if (n + 1 >= cap) return false;
            out[n++] = *p++;
        } while (*p && *p != '/' && *p != '?' && *p != '#');
    }
    if (n == 0) out[n++] = '/';
    if (*p == '?') {
        const char *q = p;
        while (*p && *p != '#') p++;
        size_t qn = (size_t)(p - q);
        if (qn >= cap - n) return false;
        memcpy(out + n, q, qn);
        n += qn;
    }
    out[n] = 0;
    return true;
}

bool ogp_url_redirect(const OgpUrl *base, const char *location, OgpUrl *out) {
    if (!base || !location || !*location || !out) return false;
    size_t ln = strlen(location);
    if (ln >= OGP_URL_MAX) return false;
    for (size_t i = 0; i < ln; i++) {
        unsigned char c = (unsigned char)location[i];
        if (c <= 32 || c == 127 || c == '\\') return false;
    }

    /* Detect an absolute URI scheme. */
    size_t i = 0;
    if ((lower(location[0]) >= 'a' && lower(location[0]) <= 'z')) {
        i = 1;
        while ((lower(location[i]) >= 'a' && lower(location[i]) <= 'z') || digit(location[i]) ||
               location[i] == '+' || location[i] == '-' || location[i] == '.') i++;
    }
    bool absolute = i > 0 && location[i] == ':';
    char *buf = og_alloc(OGP_URL_MAX * 3);
    if (!buf) return false;
    char *merged = buf;
    char *normalized = buf + OGP_URL_MAX * 2;
    bool ok = false;

    if (absolute) {
        ok = ogp_url_parse(location, out);
    } else if (location[0] == '/' && location[1] == '/') {
        int n = snprintf(merged, OGP_URL_MAX * 2, "%s:%s", base->https ? "https" : "http", location);
        ok = n >= 0 && n < OGP_URL_MAX * 2 && ogp_url_parse(merged, out);
    } else {
        const char *base_path = base->path;
        size_t path_len = strcspn(base_path, "?");
        int n;
        if (location[0] == '/') {
            n = snprintf(merged, OGP_URL_MAX * 2, "%s", location);
        } else if (location[0] == '?') {
            n = snprintf(merged, OGP_URL_MAX * 2, "%.*s%s", (int)path_len, base_path, location);
        } else if (location[0] == '#') {
            n = snprintf(merged, OGP_URL_MAX * 2, "%s", base_path);
        } else {
            size_t dir = path_len;
            while (dir > 0 && base_path[dir - 1] != '/') dir--;
            n = snprintf(merged, OGP_URL_MAX * 2, "%.*s%s", (int)dir, base_path, location);
        }
        if (n >= 0 && n < OGP_URL_MAX * 2 && normalize_path(merged, normalized, OGP_URL_MAX)) {
            *out = *base;
            ok = og_copy(out->path, sizeof(out->path), normalized);
            if (ok) {
                /* Reparse to encode non-ASCII bytes and validate. */
                ok = ogp_url_format(out, merged, OGP_URL_MAX * 2) && ogp_url_parse(merged, out);
            }
        }
    }
    og_free(buf);
    if (ok && base->https && !out->https) ok = false;
    return ok;
}
