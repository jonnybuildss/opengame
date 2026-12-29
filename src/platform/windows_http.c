#include "windows_internal.h"
#include <winhttp.h>
#include <inttypes.h>

typedef struct {
    bool ok;
    bool redirect;
    char *location;
} HttpResult;

static bool set_dword(HINTERNET h, DWORD option, DWORD value) {
    return WinHttpSetOption(h, option, &value, sizeof(value)) != 0;
}

static HttpResult request(const OgpUrl *u, uint64_t offset, OgHttpCallback cb, void *user) {
    HttpResult r = {false, false, NULL};
    HINTERNET session = NULL, connection = NULL, req = NULL;
    wchar_t *host = NULL;
    if (strchr(u->host, ':')) {
        char bracketed[260];
        snprintf(bracketed, sizeof(bracketed), "[%s]", u->host);
        host = ogw_wide(bracketed);
    } else host = ogw_wide(u->host);
    wchar_t *path = ogw_wide(u->path);
    uint8_t *buffer = og_alloc(32768);
    if (!host || !path || !buffer) goto done;

    /* Loopback test traffic must not be sent through a proxy. */
    const char *ua_ascii = "opengame/" OG_VERSION;
    wchar_t ua[64];
    size_t ui = 0;
    for (; ua_ascii[ui] && ui + 1 < OG_ARRAY_LEN(ua); ui++)
        ua[ui] = (wchar_t)(unsigned char)ua_ascii[ui];
    ua[ui] = 0;
    session = WinHttpOpen(ua, u->loopback ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) goto done;
    if (!WinHttpSetTimeouts(session, 15000, 15000, 30000, 30000)) goto done;
    if (u->https) {
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!set_dword(session, WINHTTP_OPTION_SECURE_PROTOCOLS, protocols)) {
            if (!set_dword(session, WINHTTP_OPTION_SECURE_PROTOCOLS, WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2))
                goto done;
        }
    }
    connection = WinHttpConnect(session, host, (INTERNET_PORT)u->port, 0);
    if (!connection) goto done;
    req = WinHttpOpenRequest(connection, L"GET", path, NULL, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, u->https ? WINHTTP_FLAG_SECURE : 0);
    if (!req) goto done;
    if (!set_dword(req, WINHTTP_OPTION_DISABLE_FEATURE,
                   WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION))
        goto done;

    wchar_t headers[128];
    if (offset) {
        /* uint64_t formatting through a narrow string avoids CRT format differences. */
        char range[80];
        snprintf(range, sizeof(range), "Range: bytes=%" PRIu64 "-\r\n", offset);
        size_t i = 0;
        for (; range[i]; i++) headers[i] = (wchar_t)(unsigned char)range[i];
        headers[i] = 0;
    } else {
        headers[0] = 0;
    }
    if (!WinHttpSendRequest(req, offset ? headers : WINHTTP_NO_ADDITIONAL_HEADERS,
                            offset ? (DWORD)-1L : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
        goto done;
    if (!WinHttpReceiveResponse(req, NULL)) goto done;

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        goto done;

    if (ogp_is_redirect((int)status)) {
        DWORD bytes = 0;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                            WINHTTP_NO_OUTPUT_BUFFER, &bytes, WINHTTP_NO_HEADER_INDEX);
        DWORD err = GetLastError();
        if (err == ERROR_INSUFFICIENT_BUFFER && bytes > 0) {
            if (bytes > (OGP_URL_MAX + 1) * sizeof(wchar_t)) goto done;
            wchar_t *loc = og_alloc((size_t)bytes + sizeof(wchar_t));
            if (!loc) goto done;
            memset(loc, 0, (size_t)bytes + sizeof(wchar_t));
            if (WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                    loc, &bytes, WINHTTP_NO_HEADER_INDEX))
                r.location = ogw_utf8(loc);
            og_free(loc);
            if (!r.location) goto done;
            r.redirect = true;
            r.ok = true;
            goto done;
        } else if (err != ERROR_WINHTTP_HEADER_NOT_FOUND) {
            goto done;
        }
    }

    bool delivered = false;
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(req, buffer, 32768, &got)) goto done;
        if (!got) break;
        delivered = true;
        if (!cb(user, (int)status, buffer, got)) goto done;
    }
    if (!delivered && !cb(user, (int)status, buffer, 0)) goto done;
    r.ok = true;

done:
    if (req) WinHttpCloseHandle(req);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    og_free(host);
    og_free(path);
    og_free(buffer);
    return r;
}

bool og_http_get(const char *url, uint64_t offset, OgHttpCallback cb, void *user) {
    if (!url || !cb) return false;
    OgpUrl *current = og_alloc(sizeof(*current));
    OgpUrl *next = og_alloc(sizeof(*next));
    bool ok = false;
    if (!current || !next || !ogp_url_parse(url, current)) goto done;
    for (int hop = 0; hop <= OGP_MAX_REDIRECTS; hop++) {
        HttpResult r = request(current, offset, cb, user);
        if (!r.ok) { og_free(r.location); break; }
        if (!r.redirect) { ok = true; break; }
        bool valid = hop < OGP_MAX_REDIRECTS && ogp_url_redirect(current, r.location, next);
        og_free(r.location);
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
