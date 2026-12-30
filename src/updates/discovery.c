#include "discovery.h"

typedef struct {
    const uint8_t *p;
    size_t len, pos;
} Json;

static void ws(Json *j) {
    while (j->pos < j->len) {
        uint8_t c = j->p[j->pos];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        j->pos++;
    }
}

static bool take(Json *j, char c) {
    ws(j);
    if (j->pos < j->len && j->p[j->pos] == (uint8_t)c) {
        j->pos++;
        return true;
    }
    return false;
}

static int hex(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool hex4(Json *j, uint32_t *out) {
    if (j->len - j->pos < 4) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex(j->p[j->pos++]);
        if (h < 0) return false;
        v = (v << 4) | (uint32_t)h;
    }
    *out = v;
    return true;
}

static void emit(char *out, size_t cap, size_t *n, uint8_t c, bool *overflow) {
    if (out) {
        if (*n + 1 < cap) out[*n] = (char)c;
        else *overflow = true;
    }
    (*n)++;
}

/* If out is provided, strings that cannot be represented exactly fail only
 * when required by the caller; overflow is reported separately. */
static bool string(Json *j, char *out, size_t cap, bool *overflow) {
    bool local_overflow = false;
    if (!overflow) overflow = &local_overflow;
    *overflow = false;
    if (!take(j, '"')) return false;
    size_t n = 0;
    while (j->pos < j->len) {
        uint8_t c = j->p[j->pos++];
        if (c == '"') {
            if (out && cap) out[OG_MIN(n, cap - 1)] = 0;
            return true;
        }
        if (c < 0x20) return false;
        if (c != '\\') {
            emit(out, cap, &n, c, overflow);
            continue;
        }
        if (j->pos >= j->len) return false;
        c = j->p[j->pos++];
        switch (c) {
        case '"': case '\\': case '/': emit(out, cap, &n, c, overflow); break;
        case 'b': emit(out, cap, &n, '\b', overflow); break;
        case 'f': emit(out, cap, &n, '\f', overflow); break;
        case 'n': emit(out, cap, &n, '\n', overflow); break;
        case 'r': emit(out, cap, &n, '\r', overflow); break;
        case 't': emit(out, cap, &n, '\t', overflow); break;
        case 'u': {
            uint32_t u;
            if (!hex4(j, &u)) return false;
            if (u >= 0xd800 && u <= 0xdbff) {
                if (j->len - j->pos < 2 || j->p[j->pos] != '\\' || j->p[j->pos + 1] != 'u')
                    return false;
                j->pos += 2;
                uint32_t lo;
                if (!hex4(j, &lo) || lo < 0xdc00 || lo > 0xdfff) return false;
                u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
            } else if (u >= 0xdc00 && u <= 0xdfff) return false;
            if (u == 0) {
                *overflow = true;
                emit(out, cap, &n, '?', overflow);
            } else if (u < 0x80) emit(out, cap, &n, (uint8_t)u, overflow);
            else if (u < 0x800) {
                emit(out, cap, &n, (uint8_t)(0xc0 | (u >> 6)), overflow);
                emit(out, cap, &n, (uint8_t)(0x80 | (u & 63)), overflow);
            } else if (u < 0x10000) {
                emit(out, cap, &n, (uint8_t)(0xe0 | (u >> 12)), overflow);
                emit(out, cap, &n, (uint8_t)(0x80 | ((u >> 6) & 63)), overflow);
                emit(out, cap, &n, (uint8_t)(0x80 | (u & 63)), overflow);
            } else {
                emit(out, cap, &n, (uint8_t)(0xf0 | (u >> 18)), overflow);
                emit(out, cap, &n, (uint8_t)(0x80 | ((u >> 12) & 63)), overflow);
                emit(out, cap, &n, (uint8_t)(0x80 | ((u >> 6) & 63)), overflow);
                emit(out, cap, &n, (uint8_t)(0x80 | (u & 63)), overflow);
            }
            break;
        }
        default: return false;
        }
    }
    return false;
}

static bool literal(Json *j, const char *s) {
    size_t n = strlen(s);
    if (j->len - j->pos < n || memcmp(j->p + j->pos, s, n)) return false;
    j->pos += n;
    return true;
}

static bool digit(Json *j) {
    return j->pos < j->len && j->p[j->pos] >= '0' && j->p[j->pos] <= '9';
}

static bool skip(Json *j, unsigned depth) {
    ws(j);
    if (depth > 32 || j->pos >= j->len) return false;
    uint8_t c = j->p[j->pos];
    if (c == '"') return string(j, NULL, 0, NULL);
    if (c == '{') {
        j->pos++;
        if (take(j, '}')) return true;
        do {
            if (!string(j, NULL, 0, NULL) || !take(j, ':') || !skip(j, depth + 1)) return false;
            if (take(j, '}')) return true;
        } while (take(j, ','));
        return false;
    }
    if (c == '[') {
        j->pos++;
        if (take(j, ']')) return true;
        do {
            if (!skip(j, depth + 1)) return false;
            if (take(j, ']')) return true;
        } while (take(j, ','));
        return false;
    }
    if (c == 't') return literal(j, "true");
    if (c == 'f') return literal(j, "false");
    if (c == 'n') return literal(j, "null");
    if (c == '-') j->pos++;
    if (!digit(j)) return false;
    if (j->p[j->pos] == '0') j->pos++;
    else while (digit(j)) j->pos++;
    if (j->pos < j->len && j->p[j->pos] == '.') {
        j->pos++;
        if (!digit(j)) return false;
        while (digit(j)) j->pos++;
    }
    if (j->pos < j->len && (j->p[j->pos] == 'e' || j->p[j->pos] == 'E')) {
        j->pos++;
        if (j->pos < j->len && (j->p[j->pos] == '+' || j->p[j->pos] == '-')) j->pos++;
        if (!digit(j)) return false;
        while (digit(j)) j->pos++;
    }
    return true;
}

static bool exact_string(Json *j, char *out, size_t cap) {
    bool overflow = false;
    return string(j, out, cap, &overflow) && !overflow;
}

const char *up_download_name(const char *platform) {
    if (!strcmp(platform, "windows-x86_64")) return "opengame.exe";
    if (!strcmp(platform, "macos-aarch64") || !strcmp(platform, "macos-x86_64")) return "OpenGame-macos.zip";
    if (!strcmp(platform, "linux-x86_64")) return "OpenGame-linux.zip";
    return NULL;
}

static bool asset(Json *j, const char *wanted, const char *download, UpGithub *out) {
    if (!take(j, '{')) return false;
    char name[256] = {0}, url[UP_URL] = {0};
    bool have_name = false, have_url = false, have_size = false;
    uint32_t size = 0;
    if (!take(j, '}')) {
        do {
            char key[128];
            bool overflow = false;
            if (!string(j, key, sizeof(key), &overflow) || !take(j, ':')) return false;
            if (!overflow && !strcmp(key, "name")) {
                if (have_name || !exact_string(j, name, sizeof(name))) return false;
                have_name = true;
            } else if (!overflow && !strcmp(key, "browser_download_url")) {
                if (have_url || !exact_string(j, url, sizeof(url))) return false;
                have_url = true;
            } else if (!overflow && !strcmp(key, "size")) {
                ws(j);
                if (have_size || !digit(j)) return false;
                have_size = true;
                bool zero = j->p[j->pos] == '0';
                do {
                    uint32_t d = (uint32_t)(j->p[j->pos++] - '0');
                    if (size <= UP_BUNDLE_MAX) size = size * 10 + d;
                } while (!zero && digit(j));
            } else if (!skip(j, 1)) return false;
            if (take(j, '}')) break;
            if (!take(j, ',')) return false;
        } while (true);
    }
    if (have_name && !strcmp(name, wanted)) {
        if (out->manifest[0] || !have_url || !up_url_valid(url)) return false;
        return og_copy(out->manifest, sizeof(out->manifest), url);
    }
    if (have_name && download && !strcmp(name, download)) {
        if (out->download[0] || !have_url || !up_url_valid(url) || !size || size > UP_BUNDLE_MAX)
            return false;
        out->size = size;
        return og_copy(out->download, sizeof(out->download), url);
    }
    return true;
}

static bool assets(Json *j, const char *platform, UpGithub *out) {
    char wanted[80];
    if (!up_fmt(wanted, sizeof(wanted), "opengame-%s.manifest", platform)) return false;
    if (!take(j, '[')) return false;
    const char *download = up_download_name(platform);
    unsigned count = 0;
    if (take(j, ']')) return false;
    do {
        if (++count > 2000 || !asset(j, wanted, download, out)) return false;
        if (take(j, ']')) return out->download[0] || out->manifest[0];
        if (!take(j, ',')) return false;
    } while (true);
}

bool up_github_parse(const uint8_t *data, size_t len, const char *platform, UpGithub *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!platform || (!data && len)) return false;
    Json j = {data, len, 0};
    bool have_assets = false, have_tag = false, have_draft = false, have_pre = false;
    if (!take(&j, '{')) return false;
    if (take(&j, '}')) return false;
    do {
        char key[128];
        bool overflow = false;
        if (!string(&j, key, sizeof(key), &overflow) || !take(&j, ':')) return false;
        if (!overflow && !strcmp(key, "assets")) {
            if (have_assets || !assets(&j, platform, out)) return false;
            have_assets = true;
        } else if (!overflow && !strcmp(key, "tag_name")) {
            if (have_tag || !exact_string(&j, out->tag, sizeof(out->tag))) return false;
            have_tag = true;
        } else if (!overflow && (!strcmp(key, "draft") || !strcmp(key, "prerelease"))) {
            bool *seen = !strcmp(key, "draft") ? &have_draft : &have_pre;
            ws(&j);
            if (*seen || !literal(&j, "false")) return false;
            *seen = true;
        } else if (!skip(&j, 1)) return false;
        if (take(&j, '}')) break;
        if (!take(&j, ',')) return false;
    } while (true);
    ws(&j);
    return j.pos == j.len && have_assets && have_tag;
}

bool up_url_valid(const char *url) {
    if (!url) return false;
    size_t n = 0;
    while (n < UP_URL && url[n]) n++;
    if (!n || n == UP_URL) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 32 || c >= 127 || c == '\\' || c == '#') return false;
    }
    const char *host = NULL;
    bool local_allowed = false;
    if (!strncmp(url, "https://", 8)) host = url + 8;
    else if (!strncmp(url, "http://", 7)) {
        host = url + 7;
        local_allowed = true;
    } else return false;
    size_t end = strcspn(host, "/?");
    if (!end) return false;
    for (size_t i = 0; i < end; i++)
        if (host[i] == '@') return false;
    if (local_allowed) {
        char authority[128];
        if (end >= sizeof(authority)) return false;
        memcpy(authority, host, end);
        authority[end] = 0;
        char *port = NULL;
        if (!strncmp(authority, "[::1]", 5)) {
            if (authority[5]) {
                if (authority[5] != ':') return false;
                port = authority + 6;
            }
        } else {
            port = strchr(authority, ':');
            if (port) *port++ = 0;
            if (strcmp(authority, "localhost") && strcmp(authority, "127.0.0.1")) return false;
        }
        if (port) {
            if (!*port) return false;
            unsigned value = 0;
            for (; *port; port++) {
                if (*port < '0' || *port > '9') return false;
                value = value * 10 + (unsigned)(*port - '0');
                if (value > 65535) return false;
            }
            if (!value) return false;
        }
    }
    return true;
}

bool up_asset_name(char *out, size_t cap, const uint8_t hash[32]) {
    char h[65];
    og_hex_encode(hash, 32, h);
    return up_fmt(out, cap, "og-%s.bin", h);
}