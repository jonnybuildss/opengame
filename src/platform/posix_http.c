#include "internal.h"
#include <inttypes.h>
#include <pthread.h>

/* Minimal libcurl ABI. Numeric values are stable across libcurl 7.x and 8.x. */
enum {
    C_WRITEDATA = 10001,
    C_URL = 10002,
    C_PROXY = 10004,
    C_RANGE = 10007,
    C_WRITEFUNCTION = 20011,
    C_USERAGENT = 10018,
    C_LOW_SPEED_LIMIT = 19,
    C_LOW_SPEED_TIME = 20,
    C_HEADERDATA = 10029,
    C_SSLVERSION = 32,
    C_FOLLOWLOCATION = 52,
    C_SSL_VERIFYPEER = 64,
    C_CONNECTTIMEOUT = 78,
    C_HEADERFUNCTION = 20079,
    C_SSL_VERIFYHOST = 81,
    C_NOSIGNAL = 99,
    C_PROTOCOLS = 181,
    C_REDIR_PROTOCOLS = 182,
    C_INFO_RESPONSE_CODE = 0x200000 + 2
};

static struct {
    OgLib *lib;
    int (*global_init)(long);
    void *(*init)(void);
    int (*setopt)(void *, int, ...);
    int (*perform)(void *);
    int (*getinfo)(void *, int, ...);
    void (*cleanup)(void *);
    bool ready;
} curl;
static pthread_once_t curl_once = PTHREAD_ONCE_INIT;

static void load_curl(void) {
#ifdef __APPLE__
    const char *names[] = {"/usr/lib/libcurl.4.dylib", "/usr/lib/libcurl.dylib", NULL};
#else
    const char *names[] = {"libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.so", NULL};
#endif
    for (int i = 0; names[i] && !curl.lib; i++) curl.lib = og_lib_open(names[i]);
    if (!curl.lib) return;
    OGP_LOAD_SYM(curl.lib, curl.global_init, "curl_global_init");
    OGP_LOAD_SYM(curl.lib, curl.init, "curl_easy_init");
    OGP_LOAD_SYM(curl.lib, curl.setopt, "curl_easy_setopt");
    OGP_LOAD_SYM(curl.lib, curl.perform, "curl_easy_perform");
    OGP_LOAD_SYM(curl.lib, curl.getinfo, "curl_easy_getinfo");
    OGP_LOAD_SYM(curl.lib, curl.cleanup, "curl_easy_cleanup");
    if (!curl.global_init || !curl.init || !curl.setopt || !curl.perform || !curl.getinfo || !curl.cleanup)
        return;
    curl.ready = curl.global_init(3L) == 0; /* CURL_GLOBAL_DEFAULT */
}

typedef struct {
    int status;
    char *location;
    bool redirect;
    bool aborted;
    bool error;
    bool delivered;
    OgHttpCallback cb;
    void *user;
} Transfer;

static bool header_is(const char *s, size_t n, const char *name) {
    size_t len = strlen(name);
    if (n < len) return false;
    for (size_t i = 0; i < len; i++) {
        char a = s[i], b = name[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

static size_t on_header(char *data, size_t size, size_t count, void *user) {
    Transfer *t = user;
    if (size && count > SIZE_MAX / size) { t->error = true; return 0; }
    size_t n = size * count;
    if (n >= 5 && memcmp(data, "HTTP/", 5) == 0) {
        size_t i = 0;
        while (i < n && data[i] != ' ') i++;
        while (i < n && data[i] == ' ') i++;
        if (i + 3 > n || data[i] < '0' || data[i] > '9' ||
            data[i + 1] < '0' || data[i + 1] > '9' || data[i + 2] < '0' || data[i + 2] > '9') {
            t->error = true;
            return 0;
        }
        t->status = (data[i] - '0') * 100 + (data[i + 1] - '0') * 10 + (data[i + 2] - '0');
        og_free(t->location);
        t->location = NULL;
        return n;
    }
    if ((n == 2 && data[0] == '\r' && data[1] == '\n') || (n == 1 && data[0] == '\n')) {
        if (ogp_is_redirect(t->status) && t->location) {
            t->redirect = true;
            return 0; /* Stop before reading the redirect body. */
        }
        return n;
    }
    if (ogp_is_redirect(t->status) && header_is(data, n, "Location:")) {
        size_t start = 9, end = n;
        while (start < end && (data[start] == ' ' || data[start] == '\t')) start++;
        while (end > start && (data[end - 1] == '\r' || data[end - 1] == '\n' ||
                               data[end - 1] == ' ' || data[end - 1] == '\t')) end--;
        if (t->location || end - start >= OGP_URL_MAX || memchr(data + start, 0, end - start)) {
            t->error = true;
            return 0;
        }
        if (end > start) {
            t->location = og_alloc(end - start + 1);
            if (!t->location) { t->error = true; return 0; }
            memcpy(t->location, data + start, end - start);
            t->location[end - start] = 0;
        }
    }
    return n;
}

static size_t on_body(char *data, size_t size, size_t count, void *user) {
    Transfer *t = user;
    if (size && count > SIZE_MAX / size) { t->error = true; return 0; }
    size_t n = size * count;
    if (!n) return 0;
    t->delivered = true;
    if (!t->cb(t->user, t->status, (const uint8_t *)data, n)) {
        t->aborted = true;
        return 0;
    }
    return n;
}

static bool request(const OgpUrl *u, uint64_t offset, Transfer *t) {
    char *url = og_alloc(OGP_URL_MAX + 512);
    if (!url) return false;
    void *h = NULL;
    bool ok = false;
    if (!ogp_url_format(u, url, OGP_URL_MAX + 512)) goto done;
    h = curl.init();
    if (!h) goto done;

#define SET(option, value) do { if (curl.setopt(h, (option), (value)) != 0) goto done; } while (0)
    SET(C_URL, (const char *)url);
    SET(C_NOSIGNAL, 1L);
    SET(C_FOLLOWLOCATION, 0L);
    SET(C_SSL_VERIFYPEER, 1L);
    SET(C_SSL_VERIFYHOST, 2L);
    SET(C_CONNECTTIMEOUT, 15L);
    SET(C_LOW_SPEED_LIMIT, 1L);
    SET(C_LOW_SPEED_TIME, 120L);
    SET(C_USERAGENT, "opengame/" OG_VERSION);
    SET(C_PROTOCOLS, u->https ? 2L : 1L);
    SET(C_REDIR_PROTOCOLS, 2L);
    if (u->https) SET(C_SSLVERSION, 6L); /* TLS 1.2 or later */
    if (u->loopback) SET(C_PROXY, "");
    char range[48];
    if (offset) {
        snprintf(range, sizeof(range), "%" PRIu64 "-", offset);
        SET(C_RANGE, (const char *)range);
    }
    SET(C_HEADERFUNCTION, on_header);
    SET(C_HEADERDATA, (void *)t);
    SET(C_WRITEFUNCTION, on_body);
    SET(C_WRITEDATA, (void *)t);
#undef SET

    int result = curl.perform(h);
    if (t->error || t->aborted) goto done;
    if (t->redirect) { ok = true; goto done; }
    if (result != 0) goto done;
    long status = 0;
    if (curl.getinfo(h, C_INFO_RESPONSE_CODE, &status) != 0 || status <= 0) goto done;
    if (!t->delivered) {
        static const uint8_t empty = 0;
        if (!t->cb(t->user, (int)status, &empty, 0)) goto done;
    }
    ok = true;
done:
    if (h) curl.cleanup(h);
    og_free(url);
    return ok;
}

bool og_http_get(const char *url, uint64_t offset, OgHttpCallback cb, void *user) {
    if (!url || !cb) return false;
    pthread_once(&curl_once, load_curl);
    if (!curl.ready) return false;
    OgpUrl *current = og_alloc(sizeof(*current));
    OgpUrl *next = og_alloc(sizeof(*next));
    bool ok = false;
    if (!current || !next || !ogp_url_parse(url, current)) goto done;

    for (int hop = 0; hop <= OGP_MAX_REDIRECTS; hop++) {
        Transfer t;
        memset(&t, 0, sizeof(t));
        t.cb = cb;
        t.user = user;
        bool done_request = request(current, offset, &t);
        if (!done_request) { og_free(t.location); break; }
        if (!t.redirect) { og_free(t.location); ok = true; break; }
        bool valid = hop < OGP_MAX_REDIRECTS && ogp_url_redirect(current, t.location, next);
        og_free(t.location);
        if (!valid) break;
        OgpUrl *swap = current;
        current = next;
        next = swap;
    }
done:
    og_free(current);
    og_free(next);
    return ok;
}
