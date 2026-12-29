#include "router.h"

/* NAT-PMP (RFC 6886) needs one small packet for a question and one for the answer. A
 * router that does not speak it may know UPnP, which takes a search, a description in
 * XML, and calls over HTTP. What a router says is as untrusted as any other packet: it
 * must come from the router itself, and the game sends requests only back to it. */

#define LEASE 3600u            /* seconds that the port stays open if the game crashes */
#define RENEW_TIME 600.0       /* a router that restarts forgets the port */
#define RETRY_TIME 15.0        /* after a failure: the player may be changing the router */
#define BLOCKED_TIME 1.0       /* a Mac first asks the player and sends nothing until then */
#define PLACE_TIME 10.0        /* has the computer moved to another network? */
#define ANSWER_TIME 3.0
#define ANSWER_CAP 65536
#define PMP_TRIES 3u
#define SEARCH_TRIES 3u
#define PORT_TRIES 4u
#define MAX_SERVICES 4

enum { ASK_ADDRESS, ASK_PORT, SEARCH, DESCRIBE, CALL_ADDRESS, CALL_PORT, REST };

typedef struct {
    OgAddr to;
    char path[256], type[96];
} Service;

struct OgRouter {
    OgSocket *socket;
    bool found;                /* the place comes from the system and may change */
    RouterPlace place;
    uint16_t port;             /* of the game */
    OgRouterState state;
    OgAddr outside;
    int step;
    unsigned tries;
    double next, checked;
    bool heard;                /* any answer since the last start */
    bool shared;
    bool let_out;              /* a packet left this computer since the last start */
    uint32_t lease;

    /* What has to be closed again: */
    bool mapped;               /* by NAT-PMP */
    bool forwarded;            /* by UPnP */
    Service opener;
    uint16_t opened;

    OgAddr base;               /* of links without a host */
    Service services[MAX_SERVICES];
    unsigned service_count, service_next;
    OgTcp *tcp;
    double until;
    char request[1536];
    size_t request_len, sent;
    char answer[ANSWER_CAP + 1];
    size_t answer_len;
};

/* ---------- Text from the router ---------- */

static bool same_text(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y || !x) return false;
    }
    return true;
}

/* Copies a value that may go into a request to the router: visible ASCII characters
 * that have no meaning in HTTP headers or XML. */
static bool copy_plain(char *out, size_t cap, const char *from, size_t len) {
    while (len && (*from == ' ' || *from == '\t' || *from == '\r' || *from == '\n')) { from++; len--; }
    while (len && (from[len - 1] == ' ' || from[len - 1] == '\t' || from[len - 1] == '\r' ||
                   from[len - 1] == '\n')) len--;
    if (!len || len >= cap) return false;
    for (size_t i = 0; i < len; i++)
        if (from[i] <= ' ' || from[i] > '~' || strchr("\"'<>&", from[i])) return false;
    memcpy(out, from, len);
    out[len] = 0;
    return true;
}

static bool header(const char *text, const char *name, char *out, size_t cap) {
    size_t n = strlen(name);
    for (const char *line = strstr(text, "\r\n"); line; line = strstr(line, "\r\n")) {
        line += 2;
        if (!strncmp(line, "\r\n", 2)) break;
        if (same_text(line, name, n) && line[n] == ':') {
            const char *end = strstr(line, "\r\n");
            return end && copy_plain(out, cap, line + n + 1, (size_t)(end - line) - n - 1);
        }
    }
    return false;
}

/* Finds <name> or </name>, whatever its namespace, and returns the text after it. */
static const char *tag(const char *xml, const char *end, const char *name, bool closing) {
    size_t n = strlen(name);
    for (const char *p = xml; (p = memchr(p, '<', (size_t)(end - p))) != NULL;) {
        p++;
        const char *close = memchr(p, '>', (size_t)(end - p));
        if (!close) break;
        if ((*p == '/') != closing) continue;
        if (closing) p++;
        for (const char *c = p; c < close && *c > ' '; c++) if (*c == ':') p = c + 1;
        if ((size_t)(close - p) >= n && !memcmp(p, name, n) && (p + n == close || p[n] <= ' ')) return close + 1;
    }
    return NULL;
}

static bool element(const char *xml, const char *end, const char *name, char *out, size_t cap) {
    const char *text = tag(xml, end, name, false);
    const char *stop = text ? memchr(text, '<', (size_t)(end - text)) : NULL;
    return stop && copy_plain(out, cap, text, (size_t)(stop - text));
}

/* A link may be complete or only a path. It never leads away from the router. */
static bool follow_link(const OgRouter *r, const char *link, OgAddr *to, char *path, size_t cap) {
    OgAddr there = r->base;
    if (same_text(link, "http://", 7)) {
        char host[32];
        link += 7;
        size_t n = strcspn(link, "/");
        if (n >= sizeof(host)) return false;
        memcpy(host, link, n);
        host[n] = 0;
        link += n;
        if (!og_addr_parse(host, 80, &there) || there.ip != r->place.gateway) return false;
    } else if (strstr(link, "://")) return false;
    int n = snprintf(path, cap, "%s%s", *link == '/' ? "" : "/", link);
    if (!there.port || n <= 0 || (size_t)n >= cap) return false;
    *to = there;
    return true;
}

/* ---------- HTTP ---------- */

static void http_end(OgRouter *r) {
    og_tcp_close(r->tcp);
    r->tcp = NULL;
}

/* The request is ready in r->request. */
static bool http_begin(OgRouter *r, OgAddr to, int length) {
    http_end(r);
    r->sent = r->answer_len = 0;
    r->until = og_time() + ANSWER_TIME;
    if (length <= 0 || (size_t)length >= sizeof(r->request)) return false;
    r->request_len = (size_t)length;
    r->tcp = og_tcp_open(to);
    return r->tcp != NULL;
}

/* Joins the pieces of a chunked body. Returns 1 at its end, 0 if a part is missing, and
 * -1 if it makes no sense. */
static int unchunk(char *body, size_t len, bool write, size_t *out) {
    size_t at = 0, n = 0;
    for (;;) {
        size_t size = 0, digits = 0;
        for (; at < len && digits < 6; at++, digits++) {
            char c = body[at];
            int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                    c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (v < 0) break;
            size = size * 16 + (size_t)v;
        }
        while (at < len && body[at] != '\n') at++;
        if (at++ >= len) return 0;
        if (!digits) return -1;
        if (!size) { *out = n; return 1; }
        if (size > len - at) return 0;
        if (write) memmove(body + n, body + at, size);
        n += size;
        at += size;
        if (len - at < 2) return 0;
        if (body[at] != '\r' || body[at + 1] != '\n') return -1;
        at += 2;
    }
}

/* Returns the status of a complete answer, 0 if a part is missing, or -1. */
static int http_answer(char *text, size_t len, bool ended, const char **body, const char **end) {
    char *start = strstr(text, "\r\n\r\n"), value[32];
    if (!start) return ended || len >= ANSWER_CAP ? -1 : 0;
    if (strncmp(text, "HTTP/1.", 7) || strspn(text + 9, "0123456789") != 3) return -1;
    int status = atoi(text + 9);
    start += 4;
    size_t have = len - (size_t)(start - text);
    if (header(text, "Transfer-Encoding", value, sizeof(value)) && same_text(value, "chunked", 7)) {
        int done = unchunk(start, have, false, &have);
        if (done <= 0) return ended || len >= ANSWER_CAP ? -1 : done;
        unchunk(start, len - (size_t)(start - text), true, &have);
    } else if (header(text, "Content-Length", value, sizeof(value))) {
        size_t digits = strspn(value, "0123456789"), want = digits < 7 ? (size_t)atoi(value) : SIZE_MAX;
        if (value[digits] || want > ANSWER_CAP) return -1;
        if (have < want) return ended ? -1 : 0;
        have = want;
    } else if (!ended) return len >= ANSWER_CAP ? -1 : 0;
    *body = start;
    *end = start + have;
    return status;
}

static int http_poll(OgRouter *r, const char **body, const char **end) {
    if (!r->tcp || og_time() > r->until) return -1;
    while (r->sent < r->request_len) {
        int n = og_tcp_send(r->tcp, r->request + r->sent, r->request_len - r->sent);
        if (n <= 0) return n;
        r->sent += (size_t)n;
    }
    int n = 1;
    while (n > 0 && r->answer_len < ANSWER_CAP) {
        n = og_tcp_recv(r->tcp, r->answer + r->answer_len, ANSWER_CAP - r->answer_len);
        if (n > 0) r->answer_len += (size_t)n;
    }
    r->answer[r->answer_len] = 0;
    return http_answer(r->answer, r->answer_len, n < 0, body, end);
}

/* ---------- Steps ---------- */

static void begin(OgRouter *r, int step) {
    r->step = step;
    r->tries = 0;
    r->next = 0;
}

static void restart(OgRouter *r) {
    r->heard = r->shared = r->let_out = false;
    r->lease = LEASE;
    begin(r, ASK_ADDRESS);
}

static void rest(OgRouter *r, OgRouterState state) {
    http_end(r);
    r->state = state;
    r->step = REST;
    r->next = og_time() + (state == OG_ROUTER_OPEN ? RENEW_TIME :
                           state == OG_ROUTER_BLOCKED ? BLOCKED_TIME : RETRY_TIME);
}

static void give_up(OgRouter *r) {
    rest(r, r->shared ? OG_ROUTER_SHARED : r->heard ? OG_ROUTER_REFUSED :
            r->place.gateway && !r->let_out ? OG_ROUTER_BLOCKED : OG_ROUTER_SILENT);
}

static uint16_t other_port(void) {
    uint16_t n = 0;
    (void)og_random(&n, sizeof(n));
    return (uint16_t)(20000 + n % 40000);
}

/* ---------- NAT-PMP ---------- */

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static unsigned get16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) << 16 | get16(p + 2); }

static bool send_mapping(OgRouter *r, unsigned outside, uint32_t lease) {
    uint8_t p[12] = {0, 1}; /* version 0, UDP */
    put16(p + 4, r->port);
    put16(p + 6, outside);
    put16(p + 8, lease >> 16);
    put16(p + 10, lease & 0xffff);
    return og_udp_send(r->socket, r->place.mapping, p, sizeof(p));
}

static void receive_mapping(OgRouter *r, const uint8_t *p, size_t len) {
    bool address = r->step == ASK_ADDRESS;
    if ((!address && r->step != ASK_PORT) || len < 4 || p[1] != (address ? 128 : 129)) return;
    r->heard = true;
    /* Whatever is wrong, perhaps UPnP works. */
    if (p[0] || get16(p + 2) || len != (address ? 12u : 16u)) {
        begin(r, SEARCH);
    } else if (address) {
        r->shared = !og_ip_public(get32(p + 8));
        if (r->shared) { give_up(r); return; }
        r->outside.ip = get32(p + 8);
        begin(r, ASK_PORT);
    } else if (get16(p + 8) != r->port || !get16(p + 10) || !get32(p + 12)) {
        begin(r, SEARCH);
    } else {
        r->outside.port = (uint16_t)get16(p + 10);
        r->mapped = true;
        rest(r, OG_ROUTER_OPEN);
        r->next = og_time() + OG_MIN(RENEW_TIME, get32(p + 12) / 2.0);
    }
}

/* ---------- UPnP ---------- */

static bool send_search(OgRouter *r) {
    static const char text[] =
        "M-SEARCH * HTTP/1.1\r\n"
        "HOST: 239.255.255.250:1900\r\n"
        "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
        "MAN: \"ssdp:discover\"\r\n"
        "MX: 1\r\n"
        "\r\n";
    bool sent = false;
    for (size_t i = 0; i < OG_ARRAY_LEN(r->place.search); i++)
        if (r->place.search[i].port) sent |= og_udp_send(r->socket, r->place.search[i], text, sizeof(text) - 1);
    return sent;
}

static void receive_search(OgRouter *r, const char *text) {
    char link[256], path[256], host[32];
    OgAddr to = {0, 0};
    if (r->step != SEARCH) return;
    r->base.port = 0; /* this link must be complete */
    if (strncmp(text, "HTTP/1.", 7) || !strstr(text, " 200 ") || !header(text, "LOCATION", link, sizeof(link)) ||
        !follow_link(r, link, &to, path, sizeof(path))) return;
    r->heard = true;
    r->base = to;
    og_addr_format(to, host, sizeof(host));
    int n = snprintf(r->request, sizeof(r->request),
                     "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
    begin(r, DESCRIBE);
    if (!http_begin(r, to, n)) give_up(r);
}

static void read_description(OgRouter *r, const char *xml, const char *end) {
    char link[256], unused[256];
    if (element(xml, end, "URLBase", link, sizeof(link)))
        (void)follow_link(r, link, &r->base, unused, sizeof(unused));
    while (r->service_count < MAX_SERVICES && (xml = tag(xml, end, "service", false)) != NULL) {
        Service *s = &r->services[r->service_count];
        const char *stop = tag(xml, end, "service", true);
        if (!stop) break;
        if (element(xml, stop, "serviceType", s->type, sizeof(s->type)) &&
            (strstr(s->type, ":service:WANIPConnection:") || strstr(s->type, ":service:WANPPPConnection:")) &&
            element(xml, stop, "controlURL", link, sizeof(link)) &&
            follow_link(r, link, &s->to, s->path, sizeof(s->path))) r->service_count++;
        xml = stop;
    }
}

static bool call(OgRouter *r, const Service *s, const char *action, const char *arguments) {
    static const char open[] =
        "<?xml version=\"1.0\"?>\r\n"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\""
        " s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>";
    char host[32], body[1024];
    og_addr_format(s->to, host, sizeof(host));
    int n = snprintf(body, sizeof(body), "%s<u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>\r\n",
                     open, action, s->type, arguments, action);
    if (n <= 0 || (size_t)n >= sizeof(body)) return false;
    n = snprintf(r->request, sizeof(r->request),
                 "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: text/xml; charset=\"utf-8\"\r\n"
                 "SOAPAction: \"%s#%s\"\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s",
                 s->path, host, s->type, action, n, body);
    return http_begin(r, s->to, n);
}

static void next_service(OgRouter *r) {
    begin(r, CALL_ADDRESS);
    while (r->service_next < r->service_count)
        if (call(r, &r->services[r->service_next++], "GetExternalIPAddress", "")) return;
    give_up(r);
}

static void add_forward(OgRouter *r) {
    char arguments[512];
    uint32_t ip = r->place.local;
    snprintf(arguments, sizeof(arguments),
             "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort><NewProtocol>UDP</NewProtocol>"
             "<NewInternalPort>%u</NewInternalPort><NewInternalClient>%u.%u.%u.%u</NewInternalClient>"
             "<NewEnabled>1</NewEnabled><NewPortMappingDescription>OpenGame</NewPortMappingDescription>"
             "<NewLeaseDuration>%u</NewLeaseDuration>", (unsigned)r->outside.port, (unsigned)r->port,
             (unsigned)(ip >> 24), (unsigned)(ip >> 16 & 255), (unsigned)(ip >> 8 & 255), (unsigned)(ip & 255),
             (unsigned)r->lease);
    r->step = CALL_PORT;
    if (!call(r, &r->services[r->service_next - 1], "AddPortMapping", arguments)) next_service(r);
}

static void receive_answer(OgRouter *r, int status, const char *body, const char *end) {
    char value[32] = "";
    OgAddr outside = {0, 0};
    if (r->step == DESCRIBE) {
        r->service_count = r->service_next = 0;
        if (status == 200) read_description(r, body, end);
        next_service(r);
    } else if (r->step == CALL_ADDRESS) {
        bool known = status == 200 && element(body, end, "NewExternalIPAddress", value, sizeof(value)) &&
                     og_addr_parse(value, 1, &outside) && outside.ip;
        if (known && og_ip_public(outside.ip)) {
            r->outside.ip = outside.ip;
            add_forward(r);
            return;
        }
        if (known) r->shared = true;
        next_service(r);
    } else {
        if (status > 0 && status != 200) (void)element(body, end, "errorCode", value, sizeof(value));
        bool renewed = r->forwarded && r->opened == r->outside.port && !strcmp(value, "718");
        if (status == 200 || renewed) {
            r->forwarded = true;
            r->opener = r->services[r->service_next - 1];
            r->opened = r->outside.port;
            rest(r, OG_ROUTER_OPEN);
            return;
        }
        /* Some routers know only permanent entries. Another computer may use the port. */
        if (r->lease && (!strcmp(value, "725") || !strcmp(value, "402"))) r->lease = 0;
        else if (value[0] && ++r->tries < PORT_TRIES) r->outside.port = other_port();
        else { next_service(r); return; }
        add_forward(r);
    }
}

/* Only the router itself may answer. */
static void receive(OgRouter *r, OgAddr from, const char *data, size_t len) {
    if (og_addr_equal(from, r->place.mapping)) receive_mapping(r, (const uint8_t *)data, len);
    else if (from.ip == r->place.gateway) receive_search(r, data);
}

/* ---------- Interface ---------- */

static RouterPlace find_place(void) {
    RouterPlace p;
    p.gateway = og_gateway_ip();
    p.local = og_local_ip();
    p.mapping = (OgAddr){p.gateway, 5351};
    p.search[0] = (OgAddr){p.gateway, 1900};
    p.search[1] = (OgAddr){0xeffffffau, 1900}; /* 239.255.255.250, for routers that ignore the other */
    return p;
}

OgRouter *router_open_at(uint16_t port, uint16_t known, const RouterPlace *place) {
    OgRouter *r = (OgRouter *)og_calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->port = port;
    r->outside.port = known ? known : port;
    r->socket = og_udp_open(0, false, false);
    r->state = r->socket ? OG_ROUTER_ASKING : OG_ROUTER_SILENT;
    r->checked = og_time();
    r->found = !place;
    r->place = place ? *place : find_place();
    restart(r);
    return r;
}

OgRouter *og_router_open(uint16_t port, uint16_t known) { return router_open_at(port, known, NULL); }

OgRouterState og_router_state(const OgRouter *r, OgAddr *outside) {
    OgRouterState state = r ? r->state : OG_ROUTER_OFF;
    if (outside) *outside = state == OG_ROUTER_OPEN ? r->outside : (OgAddr){0, 0};
    return state;
}

static void ask(OgRouter *r, double now) {
    static const uint8_t address[2] = {0, 0};
    bool search = r->step == SEARCH;
    if (r->tries++ >= (search ? SEARCH_TRIES : PMP_TRIES)) {
        if (search) give_up(r);
        else begin(r, SEARCH);
        return;
    }
    bool sent = search ? send_search(r) : r->step == ASK_PORT ? send_mapping(r, r->outside.port, LEASE) :
                og_udp_send(r->socket, r->place.mapping, address, sizeof(address));
    r->let_out |= sent;
    r->next = now + (search && sent ? 1 : 0.25);
}

void og_router_poll(OgRouter *r) {
    if (!r || !r->socket) return;
    double now = og_time();
    if (r->found && now - r->checked >= PLACE_TIME) {
        RouterPlace place = find_place();
        r->checked = now;
        if (place.gateway != r->place.gateway || place.local != r->place.local) {
            r->place = place;
            r->mapped = r->forwarded = false; /* in the old network */
            r->state = OG_ROUTER_ASKING;
            restart(r);
        }
    }
    if (og_ip_public(r->place.local) && r->place.local != r->place.gateway) {
        r->outside = (OgAddr){r->place.local, r->port}; /* no router in between */
        r->state = OG_ROUTER_OPEN;
        return;
    }

    char data[1500];
    OgAddr from;
    for (int i = 0, n; i < 16 && (n = og_udp_recv(r->socket, &from, data, sizeof(data) - 1)) > 0; i++) {
        data[n] = 0;
        receive(r, from, data, (size_t)n);
    }

    if (r->tcp) {
        const char *body = NULL, *end = NULL;
        int status = http_poll(r, &body, &end);
        if (status) {
            http_end(r);
            receive_answer(r, status, body, end);
        }
    } else if (now >= r->next) {
        if (r->step == REST) restart(r);
        if (!r->place.gateway) give_up(r);
        else ask(r, now);
    }
}

void og_router_close(OgRouter *r) {
    if (!r) return;
    http_end(r);
    if (r->mapped && r->socket) send_mapping(r, 0, 0);
    if (r->forwarded) {
        char arguments[160];
        const char *body, *end;
        snprintf(arguments, sizeof(arguments), "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort>"
                 "<NewProtocol>UDP</NewProtocol>", (unsigned)r->opened);
        if (call(r, &r->opener, "DeletePortMapping", arguments)) {
            r->until = og_time() + 0.5;
            while (!http_poll(r, &body, &end)) og_sleep_ms(2);
        }
        http_end(r);
    }
    og_udp_close(r->socket);
    og_free(r);
}
