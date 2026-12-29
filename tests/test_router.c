/* The test plays the router. Its steps and readers are internal, so the source comes along. */
#include "og/platform.h"

static OgAddr stopped[2]; /* the system sends nothing to these addresses */

static bool send_or_not(OgSocket *s, OgAddr to, const void *data, size_t len) {
    return !og_addr_equal(to, stopped[0]) && !og_addr_equal(to, stopped[1]) && og_udp_send(s, to, data, len);
}

#define og_udp_send send_or_not
#include "../src/networking/router.c"
#undef og_udp_send
#include <inttypes.h>
#ifdef _WIN32
#include "../src/platform/windows_internal.h"
typedef SOCKET Plug;
#define NO_PLUG INVALID_SOCKET
#define unplug closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int Plug;
#define NO_PLUG (-1)
#define unplug close
#endif

static int failures;
static char scene[96] = "text";
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s (%s)\n", __FILE__, __LINE__, #c, scene); failures++; } } while (0)

#define HOME 0x7f000001u
#define GAME_PORT 27840
#define INTERNET 0x08080404u

/* ---------- A router ---------- */

enum { LINK_PATH, LINK_NO_SLASH, LINK_COMPLETE, LINK_WITH_BASE, LINK_TWO_SERVICES, LINK_STYLES };
enum { WITH_LENGTH, UNTIL_CLOSED, CHUNKED, SLOW, TRANSFER_STYLES };

typedef struct {
    bool mapping, upnp;            /* which protocols it speaks */
    int error, deaf;               /* NAT-PMP result, and how many questions it misses */
    bool twice;                    /* answers everything twice */
    uint32_t address, lease;
    uint16_t taken;                /* another computer uses this port; 1 means all ports */
    bool permanent;                /* knows no leases */
    int links, transfer;
    bool hangs;                    /* takes calls, but says nothing */
    bool silent, stuck;            /* no answer will come to the question, or to the call */

    OgSocket *mapping_socket, *search_socket;
    Plug web, visitor;
    uint16_t web_port;
    char in[4096], out[8192];
    size_t in_len, out_len, out_sent;
    double next;

    uint16_t open, inside;         /* the entry for the game */
    uint32_t open_lease;
    unsigned questions, visits;
} Router;

static bool no_wait(Plug p) {
#ifdef _WIN32
    u_long yes = 1;
    return ioctlsocket(p, FIONBIO, &yes) == 0;
#else
    return fcntl(p, F_SETFL, O_NONBLOCK) == 0;
#endif
}

static void start(Router *f) {
    f->mapping_socket = og_udp_open(0, true, false);
    f->search_socket = og_udp_open(0, true, false); /* starts Winsock, too */
    f->web = socket(AF_INET, SOCK_STREAM, 0);
    f->visitor = NO_PLUG;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(HOME);
    socklen_t len = sizeof(a);
    if (!f->mapping_socket || !f->search_socket || f->web == NO_PLUG ||
        bind(f->web, (struct sockaddr *)&a, sizeof(a)) || listen(f->web, 4) || !no_wait(f->web) ||
        getsockname(f->web, (struct sockaddr *)&a, &len)) exit(1);
    f->web_port = ntohs(a.sin_port);
    if (!f->address) f->address = INTERNET;
    if (!f->lease) f->lease = 7200;
}

static void stop(Router *f) {
    og_udp_close(f->mapping_socket);
    og_udp_close(f->search_socket);
    if (f->visitor != NO_PLUG) unplug(f->visitor);
    unplug(f->web);
}

static RouterPlace place_of(const Router *f) {
    RouterPlace p = {HOME, HOME, {HOME, og_udp_port(f->mapping_socket)},
                     {{HOME, og_udp_port(f->search_socket)}, {0, 0}}};
    return p;
}

static bool port_taken(const Router *f, unsigned port) { return f->taken == 1 || f->taken == port; }

static void answer_mapping(Router *f) {
    uint8_t q[64], a[16] = {0};
    OgAddr from;
    int n = og_udp_recv(f->mapping_socket, &from, q, sizeof(q));
    if (n <= 0) return;
    f->questions++;
    if (!f->mapping || f->deaf-- > 0) { f->silent = true; return; }
    CHECK(!q[0] && ((q[1] == 0 && n == 2) || (q[1] == 1 && n == 12)));
    a[1] = (uint8_t)(128 + q[1]);
    put16(a + 2, (unsigned)f->error);
    if (!q[1]) {
        put16(a + 8, f->address >> 16);
        put16(a + 10, f->address & 0xffff);
    } else if (!f->error) {
        unsigned lease = get32(q + 8);
        CHECK(get16(q + 4) == GAME_PORT);
        f->inside = (uint16_t)get16(q + 4);
        if (!lease) CHECK(!get16(q + 6));
        f->open = (uint16_t)(!lease ? 0 : port_taken(f, get16(q + 6)) ? 40001 : get16(q + 6));
        f->open_lease = OG_MIN(lease, f->lease);
        put16(a + 8, f->inside);
        put16(a + 10, f->open);
        put16(a + 12, f->open_lease >> 16);
        put16(a + 14, f->open_lease & 0xffff);
    }
    for (int i = 0; i <= f->twice; i++) og_udp_send(f->mapping_socket, from, a, q[1] ? 16 : 12);
}

static void answer_search(Router *f) {
    char q[1024], a[512];
    OgAddr from;
    int n = og_udp_recv(f->search_socket, &from, q, sizeof(q) - 1);
    if (n <= 0) return;
    if (!f->upnp) { f->silent = true; return; }
    q[n] = 0;
    CHECK(!strncmp(q, "M-SEARCH * HTTP/1.1\r\n", 21) && strstr(q, "InternetGatewayDevice:1\r\n") &&
          !strcmp(q + n - 4, "\r\n\r\n"));
    n = snprintf(a, sizeof(a), "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\n"
                 "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\nEXT:\r\n"
                 "Location:   http://127.0.0.1:%u/desc/root.xml \r\n\r\n", (unsigned)f->web_port);
    for (int i = 0; i <= f->twice; i++) og_udp_send(f->search_socket, from, a, (size_t)n);
}

static void value_of(const char *text, const char *name, char *out, size_t cap) {
    char tag_text[64];
    snprintf(tag_text, sizeof(tag_text), "<%s>", name);
    const char *p = strstr(text, tag_text);
    out[0] = 0;
    if (p) snprintf(out, cap, "%.*s", (int)strcspn(p + strlen(tag_text), "<"), p + strlen(tag_text));
}

static int describe(const Router *f, char *out, size_t cap) {
    const char *p = f->links == LINK_TWO_SERVICES ? "x:" : "";
    unsigned port = f->web_port;
    char base[64] = "", first[512] = "", link[96];
    snprintf(link, sizeof(link), "%s", f->links == LINK_NO_SLASH ? "ctl/IP" : "/ctl/IP");
    if (f->links == LINK_COMPLETE) snprintf(link, sizeof(link), "http://127.0.0.1:%u/ctl/IP", port);
    if (f->links == LINK_WITH_BASE) snprintf(base, sizeof(base), "<URLBase>http://127.0.0.1:%u/</URLBase>", port);
    if (f->links == LINK_TWO_SERVICES)
        snprintf(first, sizeof(first), "<x:service><x:controlURL>/ctl/PPP</x:controlURL><x:serviceType>"
                 "urn:schemas-upnp-org:service:WANPPPConnection:1</x:serviceType></x:service>");
    return snprintf(out, cap, "<?xml version=\"1.0\"?>\n<root xmlns=\"urn:schemas-upnp-org:device-1-0\">%s<device>"
                    "<deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType><%sserviceList>"
                    "<%sservice><%sserviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</%sserviceType>"
                    "<%scontrolURL>/ctl/L3F</%scontrolURL></%sservice>%s"
                    "<%sservice>\n  <%sserviceType>\n urn:schemas-upnp-org:service:WANIPConnection:1 </%sserviceType>\n"
                    "  <%sserviceId>x</%sserviceId><%scontrolURL>%s</%scontrolURL>\n</%sservice></%sserviceList>"
                    "</device></root>",
                    base, p, p, p, p, p, p, p, first, p, p, p, p, p, p, link, p, p, p);
}

/* Returns the HTTP status and writes the body. */
static int reply(Router *f, const char *q, char *out, size_t cap) {
    char port[32], inside[32], lease[32], client[32], what[600] = "";
    int error = 0;
    f->visits++;
    if (!strncmp(q, "GET /desc/root.xml HTTP/1.1\r\n", 29)) return describe(f, out, cap) > 0 ? 200 : 500;
    bool ppp = !strncmp(q, "POST /ctl/PPP HTTP/1.1\r\n", 24);
    CHECK(ppp || !strncmp(q, "POST /ctl/IP HTTP/1.1\r\n", 23));
    CHECK(strstr(q, ppp ? "WANPPPConnection:1#" : "WANIPConnection:1#"));
    value_of(q, "NewExternalPort", port, sizeof(port));
    if (strstr(q, "#GetExternalIPAddress\"")) {
        snprintf(what, sizeof(what), "<NewExternalIPAddress>%u.%u.%u.%u</NewExternalIPAddress>",
                 ppp ? 0 : f->address >> 24, ppp ? 0 : f->address >> 16 & 255, ppp ? 0 : f->address >> 8 & 255,
                 ppp ? 0 : f->address & 255);
    } else if (strstr(q, "#AddPortMapping\"")) {
        value_of(q, "NewInternalPort", inside, sizeof(inside));
        value_of(q, "NewInternalClient", client, sizeof(client));
        value_of(q, "NewLeaseDuration", lease, sizeof(lease));
        CHECK(!strcmp(client, "127.0.0.1") && strstr(q, "<NewProtocol>UDP</NewProtocol>") &&
              strstr(q, "<NewEnabled>1</NewEnabled>") && strstr(q, "<NewRemoteHost></NewRemoteHost>"));
        if (f->permanent && strcmp(lease, "0")) error = 725;
        else if (port_taken(f, (unsigned)atoi(port))) error = 718;
        else {
            f->open = (uint16_t)atoi(port);
            f->inside = (uint16_t)atoi(inside);
            f->open_lease = (uint32_t)atoi(lease);
        }
    } else if (strstr(q, "#DeletePortMapping\"")) {
        if (atoi(port) != f->open) error = 714;
        else f->open = 0;
    } else CHECK(false);
    if (error) snprintf(what, sizeof(what), "<detail><UPnPError><errorCode>%d</errorCode></UPnPError></detail>", error);
    snprintf(out, cap, "<s:Envelope><s:Body>%s</s:Body></s:Envelope>", what);
    return error ? 500 : 200;
}

static void add_out(Router *f, const char *data, size_t len) {
    if (len > sizeof(f->out) - f->out_len) exit(1);
    memcpy(f->out + f->out_len, data, len);
    f->out_len += len;
}

static void answer_web(Router *f) {
    if (f->visitor == NO_PLUG) {
        f->visitor = accept(f->web, NULL, NULL);
        if (f->visitor == NO_PLUG) return;
        if (!no_wait(f->visitor)) exit(1);
        f->in_len = f->out_len = f->out_sent = 0;
        f->next = 0;
    }
    if (f->hangs) {
        char more;
        f->stuck = true;
        if (recv(f->visitor, &more, 1, 0) == 0) { unplug(f->visitor); f->visitor = NO_PLUG; }
        return;
    }
    if (!f->out_len) {
        int n = (int)recv(f->visitor, f->in + f->in_len, (int)(sizeof(f->in) - 1 - f->in_len), 0);
        if (n > 0) f->in_len += (size_t)n;
        f->in[f->in_len] = 0;
        const char *body = strstr(f->in, "\r\n\r\n"), *length = strstr(f->in, "Content-Length: ");
        if (!body || (length && f->in_len - (size_t)(body + 4 - f->in) < (size_t)atoi(length + 16))) return;
        CHECK(strstr(f->in, "Host: 127.0.0.1:"));
        char text[4096], line[160];
        int status = reply(f, f->in, text, sizeof(text));
        size_t len = strlen(text);
        snprintf(line, sizeof(line), "HTTP/1.1 %d %s\r\nServer: Test\r\n", status, status == 200 ? "OK" : "Error");
        add_out(f, line, strlen(line));
        if (f->transfer == CHUNKED) {
            add_out(f, "transfer-encoding: chunked\r\n\r\n", 30);
            for (size_t at = 0; at < len; at += 13) {
                size_t n13 = OG_MIN(len - at, 13u);
                snprintf(line, sizeof(line), "%zx;x=y\r\n", n13);
                add_out(f, line, strlen(line));
                add_out(f, text + at, n13);
                add_out(f, "\r\n", 2);
            }
            add_out(f, "0\r\n\r\n", 5);
        } else {
            if (f->transfer == UNTIL_CLOSED) line[0] = 0;
            else snprintf(line, sizeof(line), "CONTENT-LENGTH: %zu\r\n", len);
            add_out(f, line, strlen(line));
            add_out(f, "\r\n", 2);
            add_out(f, text, len);
        }
    }
    if (og_time() < f->next) return;
    size_t rest_len = f->out_len - f->out_sent;
    if (f->transfer == SLOW) { rest_len = OG_MIN(rest_len, 200); f->next = og_time() + 0.002; }
    int n = rest_len ? (int)send(f->visitor, f->out + f->out_sent, (int)rest_len, 0) : 0;
    if (n > 0) f->out_sent += (size_t)n;
    /* Some routers keep the connection open although the game asks them to close it. */
    char more;
    bool left = recv(f->visitor, &more, 1, 0) == 0;
    if (f->out_sent == f->out_len && (left || f->transfer == UNTIL_CLOSED || f->transfer == WITH_LENGTH)) {
        unplug(f->visitor);
        f->visitor = NO_PLUG;
    }
}

static void serve(Router *f) {
    answer_mapping(f);
    answer_search(f);
    answer_web(f);
}

/* ---------- Conversations ---------- */

static OgRouterState settle(OgRouter *r, Router *f) {
    double end = og_time() + 30;
    do {
        og_router_poll(r);
        serve(f);
        /* No need to wait for what will not come. */
        if (f->silent && r->step != REST) r->next = 0;
        if (f->stuck) r->until = 0;
        f->silent = f->stuck = false;
        og_sleep_ms(1);
    } while (og_time() < end && (og_router_state(r, NULL) == OG_ROUTER_ASKING || r->step != REST));
    return og_router_state(r, NULL);
}

typedef struct { Router *f; OgAtomic done; } Shift;

static void work(void *arg) {
    Shift *s = arg;
    while (!og_atomic_load(&s->done)) { serve(s->f); og_sleep_ms(1); }
    for (int i = 0; i < 20; i++) serve(s->f); /* the last packets */
}

/* Closing waits for the router, so the router needs a thread of its own. */
static double leave(OgRouter *r, Router *f) {
    Shift s = {f, {0}};
    OgThread *t = og_thread_start(work, &s);
    double begin_time = og_time();
    og_router_close(r);
    double seconds = og_time() - begin_time;
    og_sleep_ms(5);
    og_atomic_store(&s.done, 1);
    og_thread_join(t);
    return seconds;
}

static uint16_t known_port; /* where others already look for this player, or 0 */

static OgRouter *arrive(Router *f) {
    snprintf(scene, sizeof(scene), "%s%s error %d twice %d taken %d permanent %d links %d transfer %d",
             f->mapping ? "NAT-PMP " : "", f->upnp ? "UPnP" : "", f->error, f->twice, f->taken, f->permanent,
             f->links, f->transfer);
    start(f);
    RouterPlace place = place_of(f);
    OgRouter *r = router_open_at(GAME_PORT, known_port, &place);
    if (!r) exit(1);
    return r;
}

/* The port opens, stays open, and closes at the end. */
static void check_open(Router f, uint16_t port) {
    size_t memory = og_mem_stats().current;
    OgRouter *r = arrive(&f);
    OgAddr outside;
    CHECK(settle(r, &f) == OG_ROUTER_OPEN);
    CHECK(og_router_state(r, &outside) == OG_ROUTER_OPEN);
    CHECK(outside.ip == f.address && outside.port == f.open && f.open && f.inside == GAME_PORT);
    CHECK(!port || outside.port == port);
    CHECK(f.permanent ? !f.open_lease : f.open_lease && f.open_lease <= 7200);

    /* The router restarts and forgets the port. The address stays valid until then. */
    uint16_t before = f.open;
    f.open = 0;
    r->next = 0;
    CHECK(settle(r, &f) == OG_ROUTER_OPEN);
    CHECK(f.open == before && r->outside.port == before);

    /* A router that does not overwrite entries, not even those of the same computer */
    if (f.upnp && !f.mapping) {
        uint16_t taken = f.taken;
        f.taken = before;
        r->next = 0;
        CHECK(settle(r, &f) == OG_ROUTER_OPEN && r->outside.port == before);
        f.taken = taken;
    }
    CHECK(leave(r, &f) < 0.4);
    CHECK(!f.open);
    stop(&f);
    CHECK(og_mem_stats().current == memory);
}

static void check_closed(Router f, OgRouterState state) {
    size_t memory = og_mem_stats().current;
    OgRouter *r = arrive(&f);
    OgAddr outside;
    CHECK(settle(r, &f) == state);
    CHECK(og_router_state(r, &outside) == state && !outside.ip && !outside.port);
    CHECK(r->next > og_time() + 10); /* asks again only after a while */
    CHECK(!f.open);

    /* Somebody turns on what was missing. */
    f.mapping = true;
    f.error = 0;
    f.taken = 0;
    f.address = INTERNET;
    r->next = 0;
    CHECK(settle(r, &f) == OG_ROUTER_OPEN && f.open == r->outside.port);
    leave(r, &f);
    CHECK(!f.open);
    stop(&f);
    CHECK(og_mem_stats().current == memory);
}

static void test_mapping(void) {
    check_open((Router){.mapping = true}, GAME_PORT);
    check_open((Router){.mapping = true, .twice = true}, GAME_PORT);
    check_open((Router){.mapping = true, .deaf = 2}, GAME_PORT);
    check_open((Router){.mapping = true, .taken = GAME_PORT}, 40001);
    check_open((Router){.mapping = true, .error = 2, .upnp = true}, GAME_PORT);

    /* Others already look for this player at another port. */
    known_port = 40002;
    check_open((Router){.mapping = true}, 40002);
    known_port = 0;

    /* A short lease is renewed in time. */
    Router f = {.mapping = true, .lease = 60};
    OgRouter *r = arrive(&f);
    CHECK(settle(r, &f) == OG_ROUTER_OPEN && r->next < og_time() + 31);
    leave(r, &f);
    stop(&f);
}

static void test_upnp(void) {
    for (int links = 0; links < LINK_STYLES; links++)
        check_open((Router){.upnp = true, .links = links, .transfer = links % TRANSFER_STYLES}, GAME_PORT);
    for (int transfer = 0; transfer < TRANSFER_STYLES; transfer++)
        check_open((Router){.upnp = true, .links = LINK_TWO_SERVICES, .transfer = transfer, .twice = true}, GAME_PORT);
    check_open((Router){.upnp = true, .taken = GAME_PORT}, 0);
    check_open((Router){.upnp = true, .permanent = true}, GAME_PORT);
    check_open((Router){.upnp = true, .permanent = true, .taken = GAME_PORT}, 0);
}

/* A Mac lets nothing out to the router until the player has allowed it. */
static void test_blocked(void) {
    Router f = {.mapping = true};
    OgRouter *r = arrive(&f);
    og_copy(scene, sizeof(scene), "nothing gets out");
    stopped[0] = r->place.mapping;
    stopped[1] = r->place.search[0];
    CHECK(settle(r, &f) == OG_ROUTER_BLOCKED && !f.questions);
    memset(stopped, 0, sizeof(stopped));
    double allowed = og_time();
    while (og_router_state(r, NULL) == OG_ROUTER_BLOCKED && og_time() < allowed + 20) {
        og_router_poll(r);
        serve(&f);
        og_sleep_ms(1);
    }
    CHECK(og_router_state(r, NULL) == OG_ROUTER_OPEN && f.open == GAME_PORT);

    /* The player takes the permission back, and it ends the same way. */
    stopped[0] = r->place.mapping;
    stopped[1] = r->place.search[0];
    r->next = 0;
    CHECK(settle(r, &f) == OG_ROUTER_BLOCKED);

    /* A firewall that stops only one of the two protocols */
    f.upnp = true;
    memset(&stopped[1], 0, sizeof(stopped[1]));
    r->next = 0;
    CHECK(settle(r, &f) == OG_ROUTER_OPEN && r->forwarded);
    memset(stopped, 0, sizeof(stopped));
    leave(r, &f);
    CHECK(!f.open);
    stop(&f);
}

static void test_no_way(void) {
    check_closed((Router){0}, OG_ROUTER_SILENT);
    check_closed((Router){.mapping = true, .error = 2}, OG_ROUTER_REFUSED);
    check_closed((Router){.upnp = true, .taken = 1}, OG_ROUTER_REFUSED);
    check_closed((Router){.upnp = true, .hangs = true}, OG_ROUTER_REFUSED);
    check_closed((Router){.mapping = true, .address = 0x64400001u}, OG_ROUTER_SHARED); /* 100.64.0.1 */
    check_closed((Router){.upnp = true, .address = 0xc0a80002u, .links = LINK_TWO_SERVICES}, OG_ROUTER_SHARED);

    /* No router at all */
    RouterPlace none;
    memset(&none, 0, sizeof(none));
    none.local = HOME;
    OgRouter *r = router_open_at(GAME_PORT, 0, &none);
    og_router_poll(r);
    CHECK(og_router_state(r, NULL) == OG_ROUTER_SILENT);
    og_router_close(r);

    /* A computer with its own address on the internet needs no router. */
    none.local = INTERNET;
    OgAddr outside;
    r = router_open_at(GAME_PORT, 40001, &none);
    og_router_poll(r);
    CHECK(og_router_state(r, &outside) == OG_ROUTER_OPEN && outside.ip == INTERNET && outside.port == GAME_PORT);
    og_router_close(r);

    CHECK(og_router_state(NULL, &outside) == OG_ROUTER_OFF && !outside.port);
    og_router_poll(NULL);
    og_router_close(NULL);
}

static void receive_bytes(OgRouter *r, OgAddr from, const uint8_t *data, size_t len) {
    receive(r, from, (const char *)data, len);
}

/* Answers count only if the router itself sends them. */
static void test_strangers(void) {
    static const uint8_t address[12] = {0, 128, 0, 0, 0, 0, 0, 1, 8, 8, 4, 4};
    Router f = {.upnp = true};
    OgRouter *r = arrive(&f);
    OgAddr router = r->place.mapping, web = {HOME, 1};
    char text[160];
    receive_bytes(r, (OgAddr){router.ip, (uint16_t)(router.port ^ 1)}, address, sizeof(address));
    receive_bytes(r, (OgAddr){INTERNET, router.port}, address, sizeof(address));
    CHECK(!r->heard && r->step == ASK_ADDRESS && !r->outside.ip);
    receive_bytes(r, router, address, sizeof(address));
    CHECK(r->heard && r->step == ASK_PORT && r->outside.ip == INTERNET);

    /* The router's answers must fit the question, or UPnP gets its turn. */
    static const struct { int at, value, len; } spoiled[] = {
        {0, 2, 16}, {3, 3, 16}, {9, 1, 16}, {11, 0, 16}, {15, 0, 16}, {0, 0, 12}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(spoiled); i++) {
        uint8_t port[16] = {0, 129, 0, 0, 0, 0, 0, 1, GAME_PORT >> 8, GAME_PORT & 255, 0, 9, 0, 0, 0, 9};
        begin(r, ASK_PORT);
        port[spoiled[i].at] = (uint8_t)spoiled[i].value;
        receive_bytes(r, router, port, (size_t)spoiled[i].len);
        CHECK(r->step == SEARCH && r->state == OG_ROUTER_ASKING);
    }

    snprintf(text, sizeof(text), "HTTP/1.1 200 OK\r\nLOCATION: http://127.0.0.1:%u/x\r\n\r\n", (unsigned)f.web_port);
    begin(r, SEARCH);
    receive(r, (OgAddr){INTERNET, 1900}, text, strlen(text));
    CHECK(!r->tcp && r->step == SEARCH);
    receive(r, web, text, strlen(text));
    CHECK(r->tcp && r->step == DESCRIBE);

    /* Later answers, even those of the router itself, do not disturb the call. */
    static const char late[] = "HTTP/1.1 200 OK\r\nLOCATION: http://8.8.8.8/x\r\n\r\n";
    receive(r, web, late, sizeof(late) - 1);
    receive_bytes(r, router, address, sizeof(address));
    CHECK(r->tcp && r->step == DESCRIBE && r->base.ip == HOME && r->base.port == f.web_port);
    og_router_close(r);
    stop(&f);
}

/* The router breaks down while the port is open. */
static void test_breakdown(void) {
    Router f = {.upnp = true};
    OgRouter *r = arrive(&f);
    OgAddr outside;
    CHECK(settle(r, &f) == OG_ROUTER_OPEN);
    f.upnp = false;
    r->next = 0;
    og_router_poll(r);
    CHECK(og_router_state(r, NULL) == OG_ROUTER_OPEN); /* until it is certain */
    CHECK(settle(r, &f) == OG_ROUTER_SILENT && og_router_state(r, &outside) == OG_ROUTER_SILENT && !outside.port);
    og_router_close(r); /* does not wait long for a router that says nothing */
    stop(&f);
}

/* ---------- Text ---------- */

static void test_addresses(void) {
    static const struct { const char *text; bool is_public; } ips[] = {
        {"8.8.8.8", true}, {"1.1.1.1", true}, {"223.255.255.255", true}, {"172.15.0.1", true}, {"172.32.0.1", true},
        {"100.63.0.1", true}, {"100.128.0.1", true}, {"192.167.0.1", true}, {"192.169.0.1", true}, {"11.0.0.1", true},
        {"0.0.0.0", false}, {"10.1.2.3", false}, {"100.64.0.1", false}, {"100.127.255.255", false},
        {"127.0.0.1", false}, {"169.254.1.1", false}, {"172.16.0.1", false}, {"172.31.255.255", false},
        {"192.168.1.1", false}, {"192.0.2.1", false}, {"198.18.0.1", false}, {"198.51.100.7", false},
        {"203.0.113.9", false}, {"224.0.0.1", false}, {"239.255.255.250", false}, {"255.255.255.255", false}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(ips); i++) {
        OgAddr a;
        CHECK(og_addr_parse(ips[i].text, 1, &a) && og_ip_public(a.ip) == ips[i].is_public);
    }
}

static void test_links(void) {
    static const struct { const char *link; const char *path; unsigned port; } links[] = {
        {"/a", "/a", 5000}, {"a", "/a", 5000}, {"http://127.0.0.1:80/a?b", "/a?b", 80}, {"HTTP://127.0.0.1", "/", 80},
        {"http://127.0.0.1:0/a", NULL, 0}, {"http://127.0.0.2/a", NULL, 0}, {"http://router/a", NULL, 0},
        {"http://127.0.0.1@8.8.8.8/a", NULL, 0}, {"https://127.0.0.1/a", NULL, 0}, {"http://127.0.0.1:99999/", NULL, 0},
        {"http://127.0.0.1.8.8.8.8/", NULL, 0}, {"http:///a", NULL, 0}
    };
    OgRouter *r = og_calloc(1, sizeof(*r));
    if (!r) exit(1);
    r->place.gateway = HOME;
    r->base = (OgAddr){HOME, 5000};
    for (size_t i = 0; i < OG_ARRAY_LEN(links); i++) {
        OgAddr to = {1, 1};
        char path[64] = "unchanged";
        bool ok = follow_link(r, links[i].link, &to, path, sizeof(path));
        CHECK(ok == (links[i].path != NULL));
        if (ok) CHECK(to.ip == HOME && to.port == links[i].port && !strcmp(path, links[i].path));
        else CHECK(to.ip == 1 && to.port == 1);
    }

    /* A description must not lead the game elsewhere, not even by its base. */
    static const char xml[] = "<root><URLBase>http://8.8.8.8/</URLBase>"
        "<service><serviceType>urn:x:service:WANIPConnection:1"
        "</serviceType><controlURL>c</controlURL></service><service><serviceType>urn:x:service:WANIPConnection:1"
        "</serviceType><controlURL>http://8.8.8.8/c</controlURL></service><service><serviceType>x\r\n"
        "Evil: yes:service:WANIPConnection:1</serviceType><controlURL>/c</controlURL></service><service><serviceType>"
        "x\":service:WANIPConnection:1</serviceType><controlURL>/c</controlURL></service></root>";
    read_description(r, xml, xml + sizeof(xml) - 1);
    CHECK(r->service_count == 1 && r->services[0].to.ip == HOME && r->services[0].to.port == 5000);
    CHECK(!strcmp(r->services[0].path, "/c"));

    /* But the base may be another port of the router. */
    static const char based[] = "<URLBase>http://127.0.0.1:81/</URLBase><service><serviceType>x:service:"
        "WANPPPConnection:1</serviceType><controlURL>/c</controlURL></service>";
    r->service_count = 0;
    read_description(r, based, based + sizeof(based) - 1);
    CHECK(r->service_count == 1 && r->services[0].to.ip == HOME && r->services[0].to.port == 81);
    og_free(r);
}

static void test_http(void) {
    static const struct { const char *text; bool ended; int status; const char *body; } answers[] = {
        {"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabcdef", false, 200, "abc"},
        {"HTTP/1.1 200 OK\r\ncontent-length:3\r\n\r\nab", false, 0, NULL},
        {"HTTP/1.1 200 OK\r\ncontent-length:3\r\n\r\nab", true, -1, NULL},
        {"HTTP/1.0 500 No\r\n\r\nabc", true, 500, "abc"},
        {"HTTP/1.0 500 No\r\n\r\nabc", false, 0, NULL},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n2\r\nab\r\nA\r\n0123456789\r\n0\r\n\r\n", false, 200,
         "ab0123456789"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nab\r\nA\r\n01234", false, 0, NULL},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nab\r\nA\r\n01234", true, -1, NULL},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nabc\r\n0\r\n\r\n", false, -1, NULL},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nx\r\nabc", false, -1, NULL},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nffffff\r\nabc", false, 0, NULL},
        {"HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\nabc", true, -1, NULL},
        {"HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999\r\n\r\nabc", true, -1, NULL},
        {"HTTP/1.1 2 OK\r\n\r\nabc", true, -1, NULL}, {"HTTP/1.1 \r\n\r\n", true, -1, NULL},
        {"HTTP/1.1 200 OK\r\n", false, 0, NULL}, {"HTTP/1.1 200 OK\r\n", true, -1, NULL}, {"", true, -1, NULL}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(answers); i++) {
        char text[256];
        const char *body = NULL, *end = NULL;
        snprintf(text, sizeof(text), "%s", answers[i].text);
        int status = http_answer(text, strlen(text), answers[i].ended, &body, &end);
        CHECK(status == answers[i].status);
        if (status > 0 && answers[i].body) {
            size_t len = strlen(answers[i].body);
            CHECK((size_t)(end - body) == len && !memcmp(body, answers[i].body, len));
        }
    }
}

/* ---------- Nonsense ---------- */

static uint64_t dice = 1;
static uint32_t pick(uint32_t n) {
    dice ^= dice << 13; dice ^= dice >> 7; dice ^= dice << 17;
    return (uint32_t)((dice * 0x2545f4914f6cdd1dull) >> 33) % n;
}

static size_t spoil(char *data, size_t len, size_t cap) {
    static const char *words[] = {"<", ">", "</", "\r\n", "\r\n\r\n", ":", "service", "http://127.0.0.1:1/", "\"", "0",
                                  "Content-Length: ", "Transfer-Encoding: chunked\r\n", "ffffffff", "&lt;", "%s%n"};
    for (uint32_t n = 1 + pick(5); n; n--) {
        size_t at = pick((uint32_t)len + 1), count = pick(20);
        switch (pick(5)) {
        case 0: if (at < len) data[at] = (char)pick(256); break;
        case 1: len = at; break;
        case 2:
            count = OG_MIN(count, len - at);
            memmove(data + at, data + at + count, len - at - count);
            len -= count;
            break;
        case 3: if (len + count <= cap) { memmove(data + at + count, data + at, len - at); len += count; } break;
        default: {
            const char *word = words[pick(OG_ARRAY_LEN(words))];
            count = OG_MIN(strlen(word), len - at);
            memcpy(data + at, word, count);
        }
        }
    }
    return len;
}

/* The sanitizers notice every read after the end of such a copy. */
static char *exact_copy(const char *text, size_t len) {
    char *copy = malloc(len + 1);
    if (!copy) exit(1);
    memcpy(copy, text, len);
    copy[len] = 0;
    return copy;
}

/* Answers that no honest router would send. Nothing may crash, and no request may contain
 * anything that breaks its form or leads elsewhere. */
static void test_nonsense(double seconds) {
    size_t memory = og_mem_stats().current;
    Router f = {.upnp = true};
    start(&f);
    RouterPlace place = place_of(&f);
    OgRouter *r = router_open_at(GAME_PORT, 0, &place);
    char *text = og_alloc(ANSWER_CAP);
    if (!r || !text) exit(1);
    uint64_t cases = 0, requests = 0;
    snprintf(scene, sizeof(scene), "nonsense");
    for (double end_time = og_time() + seconds; seconds > 0 ? og_time() < end_time : cases < 60000; cases++) {
        f.links = (int)pick(LINK_STYLES);
        f.address = pick(2) ? INTERNET : pick(2) ? 0xc0a80001u : pick(UINT32_MAX);
        r->step = (int)pick(REST);
        r->lease = pick(2) ? LEASE : 0;
        r->outside = (OgAddr){INTERNET, GAME_PORT};
        r->tries = 0;
        r->base = (OgAddr){HOME, f.web_port};
        r->request[0] = 0;
        if (r->step <= ASK_PORT) {
            uint8_t p[20] = {0, (uint8_t)(128 + pick(2))};
            size_t len = pick(4) ? 12 + 4u * (p[1] & 1) : pick(sizeof(p) + 1);
            for (size_t i = 8; i < sizeof(p); i++) p[i] = (uint8_t)pick(256);
            if (!pick(4)) p[pick(8)] = (uint8_t)pick(256);
            receive_mapping(r, p, len);
            OgAddr outside;
            if (og_router_state(r, &outside) == OG_ROUTER_OPEN) CHECK(og_ip_public(outside.ip) && outside.port);
            r->state = OG_ROUTER_ASKING;
        } else if (r->step == SEARCH) {
            int n = snprintf(text, 512, "HTTP/1.1 200 OK\r\nST: x\r\nLOCATION: http://127.0.0.1:%u/x\r\n\r\n",
                             (unsigned)f.web_port);
            char *exact = exact_copy(text, spoil(text, (size_t)n, 1400));
            receive_search(r, exact);
            free(exact);
        } else {
            char body[4096], step_text[64];
            r->service_count = r->service_next = 1 + pick(MAX_SERVICES);
            for (unsigned i = 0; i < MAX_SERVICES; i++) {
                r->services[i].to = r->base;
                og_copy(r->services[i].path, sizeof(r->services[i].path), "/ctl/IP");
                og_copy(r->services[i].type, sizeof(r->services[i].type),
                        "urn:schemas-upnp-org:service:WANIPConnection:1");
            }
            r->service_next = 1 + pick(r->service_count);
            if (r->step == DESCRIBE) describe(&f, body, sizeof(body));
            else snprintf(body, sizeof(body), "<a:b><NewExternalIPAddress>%u.%u.%u.%u</NewExternalIPAddress>"
                          "<errorCode>%d</errorCode></a:b>", f.address >> 24, f.address >> 16 & 255,
                          f.address >> 8 & 255, f.address & 255, pick(2) ? 718 : 725);
            size_t body_len = strlen(body);
            if (pick(2)) body_len = spoil(body, body_len, sizeof(body) - 1);
            snprintf(step_text, sizeof(step_text), "Content-Length: %zu\r\n", body_len);
            int n = snprintf(text, 512, "HTTP/1.1 %d X\r\n%s\r\n", pick(3) ? 200 : 500, pick(2) ? step_text : "");
            memcpy(text + n, body, body_len);
            size_t len = (size_t)n + body_len;
            if (!pick(3)) len = spoil(text, len, ANSWER_CAP);
            char *exact = exact_copy(text, len);
            const char *start_of = NULL, *end_of = NULL;
            int status = http_answer(exact, len, pick(2), &start_of, &end_of);
            if (status > 0) CHECK(start_of >= exact && start_of <= end_of && end_of <= exact + len);
            if (status) receive_answer(r, status, start_of, end_of);
            free(exact);
        }
        if (r->tcp) {
            requests++;
            r->request[r->request_len] = 0;
            const char *head_end = strstr(r->request, "\r\n\r\n"), *host = strstr(r->request, "\r\nHost: 127.0.0.1:");
            CHECK(host && head_end && host < head_end && strlen(r->request) == r->request_len);
            int lines = 0, words = 0;
            for (const char *p = r->request; p < head_end; p++) lines += *p == '\n';
            for (const char *p = r->request; *p != '\r'; p++) words += *p == ' ';
            CHECK(lines == (r->step == DESCRIBE ? 2 : 5) && words == 2);
            http_end(r);
        }
        if (failures > 20) break;
    }
    printf("nonsense: %" PRIu64 " cases, %" PRIu64 " requests\n", cases, requests);
    CHECK(requests > cases / 8 || cases < 1000);
    og_free(text);
    r->mapped = r->forwarded = false;
    og_router_close(r);
    stop(&f);
    CHECK(og_mem_stats().current == memory);
}

/* test_router [seconds of nonsense] [seed] */
int main(int argc, char **argv) {
    double seconds = argc > 1 ? atof(argv[1]) : 0;
    if (argc > 2) dice = strtoull(argv[2], NULL, 10) | 1;
    test_addresses();
    test_links();
    test_http();
    test_nonsense(seconds);
    test_mapping();
    test_upnp();
    test_no_way();
    test_blocked();
    test_strangers();
    test_breakdown();
    if (failures) fprintf(stderr, "%d failures\n", failures);
    return failures != 0;
}
