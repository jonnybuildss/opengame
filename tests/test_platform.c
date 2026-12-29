#include "og/platform.h"
#include "og/security.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <direct.h>
#include <process.h>
typedef SOCKET TestSocket;
#define TEST_INVALID INVALID_SOCKET
#define test_close closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
typedef int TestSocket;
#define TEST_INVALID (-1)
#define test_close close
#endif

static int failures;
static int checks;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static char temp_dir[1024];

static void path_for(char *out, size_t cap, const char *name) {
    CHECK(og_path(out, cap, temp_dir, name));
}

static void test_time_random(void) {
    double a = og_time();
    og_sleep_ms(10);
    double b = og_time();
    CHECK(b >= a);
    CHECK(b - a >= 0.005);
    uint64_t now = og_unix_time();
    CHECK(now > 1600000000ULL);

    uint8_t x[64] = {0}, y[64] = {0};
    CHECK(og_random(x, sizeof(x)));
    CHECK(og_random(y, sizeof(y)));
    CHECK(memcmp(x, y, sizeof(x)) != 0);
    CHECK(og_random(NULL, 0));
    CHECK(!og_random(NULL, 4));

    const char *name = og_platform_name();
    CHECK(name && strchr(name, '-'));
    OgHardware hw;
    og_hardware(&hw);
    CHECK(hw.logical_cpus > 0);
    CHECK(hw.total_ram > 0);
    CHECK(hw.os[0] != 0);
    CHECK(hw.cpu[0] != 0);
    CHECK(hw.process_ram > 0);
    CHECK(hw.process_cpu_seconds >= 0);

    char path[4096];
    CHECK(og_executable_path(path, sizeof(path)));
    CHECK(og_file_exists(path));
    CHECK(!og_executable_path(path, 1));
}

typedef struct {
    OgMutex *mutex;
    OgAtomic atomic;
    OgAtomic64 atomic64;
    int counter;
} ThreadState;

static void thread_worker(void *arg) {
    ThreadState *s = arg;
    for (int i = 0; i < 10000; i++) {
        og_atomic_add(&s->atomic, 1);
        og_atomic64_add(&s->atomic64, 1);
        if ((i & 63) == 0) {
            og_mutex_lock(s->mutex);
            s->counter++;
            og_mutex_unlock(s->mutex);
        }
    }
}

static void test_threads(void) {
    ThreadState s;
    memset(&s, 0, sizeof(s));
    s.mutex = og_mutex_create();
    CHECK(s.mutex != NULL);
    if (!s.mutex) return;
    OgThread *threads[4];
    for (int i = 0; i < 4; i++) {
        threads[i] = og_thread_start(thread_worker, &s);
        CHECK(threads[i] != NULL);
    }
    int started = 0;
    for (int i = 0; i < 4; i++) {
        if (threads[i]) { og_thread_join(threads[i]); started++; }
    }
    CHECK(og_atomic_load(&s.atomic) == started * 10000);
    CHECK(og_atomic64_load(&s.atomic64) == (int64_t)started * 10000);
    CHECK(s.counter == started * 157);
    og_mutex_destroy(s.mutex);

    OgAtomic a = {0};
    og_atomic_store(&a, 5);
    CHECK(og_atomic_cas(&a, 5, -3));
    CHECK(!og_atomic_cas(&a, 5, 7));
    CHECK(og_atomic_load(&a) == -3);
    OgAtomic64 b = {INT64_C(1) << 40};
    CHECK(og_atomic64_cas(&b, INT64_C(1) << 40, 9));
    CHECK(og_atomic64_load(&b) == 9);
    og_thread_join(NULL);
}

typedef struct { int count; bool saw_file; bool saw_dir; bool stop; } ListState;

static bool list_cb(void *user, const char *name, bool is_dir) {
    ListState *s = user;
    s->count++;
    CHECK(strcmp(name, ".") != 0 && strcmp(name, "..") != 0);
    if (strcmp(name, "data-\xC3\xA9.bin") == 0 && !is_dir) s->saw_file = true;
    if (strcmp(name, "nested") == 0 && is_dir) s->saw_dir = true;
    return !s->stop;
}

static void test_files(void) {
    char nested[1200], file[1200], renamed[1200], missing[1200];
    path_for(nested, sizeof(nested), "nested/child");
    path_for(file, sizeof(file), "data-\xC3\xA9.bin");
    path_for(renamed, sizeof(renamed), "renamed.bin");
    path_for(missing, sizeof(missing), "missing.bin");

    CHECK(og_mkdirs(nested));
    CHECK(og_mkdirs(nested));
    CHECK(!og_file_exists(file));

    const char first[] = "first";
    const char second[] = "second content";
    CHECK(og_file_write_atomic(file, first, sizeof(first) - 1, false));
    CHECK(og_file_exists(file));
    CHECK(og_file_write_atomic(file, second, sizeof(second) - 1, true));

    uint64_t size = 0, modified = 0;
    CHECK(og_file_size(file, &size) && size == sizeof(second) - 1);
    CHECK(og_file_modified(file, &modified));
    uint64_t now = og_unix_time();
    CHECK(modified + 120 >= now && modified <= now + 120);

    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(og_file_read(file, &data, &len, 1024));
    CHECK(data && len == sizeof(second) - 1 && memcmp(data, second, len) == 0);
    og_free(data);
    CHECK(!og_file_read(file, &data, &len, 2));
    CHECK(data == NULL);

#ifndef _WIN32
    struct stat st;
    CHECK(stat(file, &st) == 0 && (st.st_mode & 0777) == 0600);
#else
    {
        wchar_t wide[1200];
        CHECK(MultiByteToWideChar(CP_UTF8, 0, file, -1, wide, 1200) > 0);
        PSECURITY_DESCRIPTOR sd = NULL;
        PACL dacl = NULL;
        BOOL present = FALSE, defaulted = FALSE;
        DWORD need = 0;
        GetFileSecurityW(wide, DACL_SECURITY_INFORMATION, NULL, 0, &need);
        if (need) sd = og_alloc(need);
        bool restricted = false;
        if (sd && GetFileSecurityW(wide, DACL_SECURITY_INFORMATION, sd, need, &need) &&
            GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present && dacl) {
            SECURITY_DESCRIPTOR_CONTROL control = 0;
            DWORD revision = 0;
            ACL_SIZE_INFORMATION info;
            if (GetSecurityDescriptorControl(sd, &control, &revision) &&
                GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation))
                restricted = (control & SE_DACL_PROTECTED) && info.AceCount == 1;
        }
        CHECK(restricted);
        og_free(sd);
    }
#endif

    ListState list = {0};
    CHECK(og_list_dir(temp_dir, list_cb, &list));
    CHECK(list.saw_file && list.saw_dir && list.count == 2);
    ListState stopped = {0};
    stopped.stop = true;
    CHECK(og_list_dir(temp_dir, list_cb, &stopped));
    CHECK(stopped.count == 1);

    OgFile *f = og_file_open(file, "ab");
    CHECK(f != NULL);
    if (f) {
        CHECK(og_file_fwrite(f, "XYZ", 3));
        CHECK(og_file_sync(f));
        CHECK(og_file_close(f));
    }
    f = og_file_open(file, "r+b");
    CHECK(f != NULL);
    if (f) {
        char buf[8] = {0};
        CHECK(og_file_seek(f, sizeof(second) - 1));
        CHECK(og_file_fread(f, buf, sizeof(buf)) == 3);
        CHECK(memcmp(buf, "XYZ", 3) == 0);
        CHECK(og_file_seek(f, 0));
        CHECK(og_file_fwrite(f, "S", 1));
        CHECK(!og_file_seek(f, UINT64_MAX));
        CHECK(og_file_close(f));
    }
    CHECK(og_file_truncate(file, 3));
    CHECK(og_file_size(file, &size) && size == 3);

    f = og_file_open(renamed, "wb");
    CHECK(f != NULL);
    if (f) {
        CHECK(og_file_fwrite(f, "replace me", 10));
        CHECK(og_file_close(f));
    }
    CHECK(og_file_rename(file, renamed));
    CHECK(!og_file_exists(file));
    CHECK(og_file_size(renamed, &size) && size == 3);

    CHECK(og_file_write_atomic(renamed, NULL, 0, false));
    CHECK(og_file_read(renamed, &data, &len, 0));
    CHECK(len == 0);
    og_free(data);

    CHECK(og_file_remove(renamed));
    CHECK(!og_file_remove(renamed));
    CHECK(og_file_open(missing, "rb") == NULL);
    CHECK(og_file_open(missing, "r+b") == NULL);
    CHECK(og_file_open(missing, "invalid") == NULL);

    char identity[1200];
    path_for(identity, sizeof(identity), "identity.bin");
    OgIdentity id, loaded;
    memset(&id, 0, sizeof(id));
    memset(&loaded, 0, sizeof(loaded));
    CHECK(og_identity_load(&id, identity, "tester"));
    CHECK(og_identity_load(&loaded, identity, "tester"));
    CHECK(memcmp(id.public_key, loaded.public_key, sizeof(id.public_key)) == 0);
    og_wipe(&id, sizeof(id));
    og_wipe(&loaded, sizeof(loaded));
    CHECK(og_file_remove(identity));

    CHECK(og_file_remove(nested));
    path_for(nested, sizeof(nested), "nested");
    CHECK(og_file_remove(nested));
}

static int receive_wait(OgSocket *s, OgAddr *from, void *buf, size_t cap) {
    double deadline = og_time() + 2.0;
    for (;;) {
        int n = og_udp_recv(s, from, buf, cap);
        if (n != 0 || og_time() >= deadline) return n;
        og_sleep_ms(2);
    }
}

static void test_udp(void) {
    OgAddr a = {0}, b = {0};
    CHECK(og_addr_parse("192.168.1.20:27840", 1, &a));
    CHECK(a.ip == 0xc0a80114u && a.port == 27840);
    char text[32];
    og_addr_format(a, text, sizeof(text));
    CHECK(strcmp(text, "192.168.1.20:27840") == 0);
    CHECK(og_addr_parse("127.0.0.1", 42, &b));
    CHECK(b.ip == 0x7f000001u && b.port == 42);
    CHECK(!og_addr_equal(a, b));
    CHECK(!og_addr_parse("256.0.0.1", 1, &b));
    CHECK(!og_addr_parse("1.2.3", 1, &b));
    CHECK(!og_addr_parse("1.2.3.4:65536", 1, &b));
    CHECK(!og_addr_parse("1.2.3.4:", 1, &b));
    CHECK(!og_addr_parse("localhost", 1, &b));
    CHECK(!og_addr_parse("1.2.3.4x", 1, &b));
    CHECK(!og_addr_parse("01.2.3.4", 1, &b));
    CHECK(og_local_ip() != 0);

    OgSocket *rx = og_udp_open(0, true, false);
    OgSocket *tx = og_udp_open(0, true, false);
    CHECK(rx != NULL);
    CHECK(tx != NULL);
    if (rx && tx) {
        OgAddr to = {0x7f000001u, og_udp_port(rx)};
        OgAddr from = {0};
        char buf[16];
        CHECK(to.port != 0);
        CHECK(og_udp_recv(rx, &from, buf, sizeof(buf)) == 0);
        CHECK(og_udp_send(tx, to, "hello", 5));
        int n = receive_wait(rx, &from, buf, sizeof(buf));
        CHECK(n == 5 && memcmp(buf, "hello", 5) == 0);
        CHECK(from.ip == 0x7f000001u && from.port == og_udp_port(tx));

        char big[128];
        memset(big, 'x', sizeof(big));
        CHECK(og_udp_send(tx, to, big, sizeof(big)));
        CHECK(og_udp_send(tx, to, "ok", 2));
        n = receive_wait(rx, &from, buf, sizeof(buf));
        CHECK(n == 2 && memcmp(buf, "ok", 2) == 0);

        OgSocket *conflict = og_udp_open(to.port, true, false);
        CHECK(conflict == NULL);
        og_udp_close(conflict);
    }
    og_udp_close(rx);
    og_udp_close(tx);

    OgSocket *s1 = og_udp_open(0, true, true);
    CHECK(s1 != NULL);
    if (s1) {
        OgSocket *s2 = og_udp_open(og_udp_port(s1), true, true);
        CHECK(s2 != NULL);
        og_udp_close(s2);
        og_udp_close(s1);
    }
    CHECK(og_udp_port(NULL) == 0);
}

/* Local HTTP server for deterministic request tests. */
typedef struct {
    TestSocket listener;
    OgAtomic stop;
    OgAtomic requests;
    char last_request[2048];
    OgMutex *mutex;
    uint16_t port;
    bool ipv6;
} Server;

static bool server_listen(Server *s, bool ipv6) {
    s->ipv6 = ipv6;
    s->listener = socket(ipv6 ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s->listener == TEST_INVALID) return false;
    if (ipv6) {
        struct sockaddr_in6 a;
        memset(&a, 0, sizeof(a));
        a.sin6_family = AF_INET6;
        a.sin6_addr = in6addr_any;
        a.sin6_addr.s6_addr[15] = 1;
        if (bind(s->listener, (struct sockaddr *)&a, sizeof(a)) != 0) goto fail;
#ifdef _WIN32
        int len = sizeof(a);
#else
        socklen_t len = sizeof(a);
#endif
        if (getsockname(s->listener, (struct sockaddr *)&a, &len) != 0) goto fail;
        s->port = ntohs(a.sin6_port);
    } else {
        struct sockaddr_in a;
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(s->listener, (struct sockaddr *)&a, sizeof(a)) != 0) goto fail;
#ifdef _WIN32
        int len = sizeof(a);
#else
        socklen_t len = sizeof(a);
#endif
        if (getsockname(s->listener, (struct sockaddr *)&a, &len) != 0) goto fail;
        s->port = ntohs(a.sin_port);
    }
    if (listen(s->listener, 8) != 0) goto fail;
    return true;
fail:
    test_close(s->listener);
    s->listener = TEST_INVALID;
    return false;
}

static bool contains_ci(const char *haystack, const char *needle) {
    for (; *haystack; haystack++) {
        size_t i = 0;
        while (needle[i]) {
            char a = haystack[i], b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
            if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
            if (a != b) break;
            i++;
        }
        if (!needle[i]) return true;
    }
    return false;
}

static void send_all(TestSocket c, const char *data, size_t len) {
    while (len) {
        int n = (int)send(c, data, (int)len, 0);
        if (n <= 0) return;
        data += n;
        len -= (size_t)n;
    }
}

static void serve_client(Server *s, TestSocket c) {
    char req[2048];
    size_t used = 0;
#ifdef _WIN32
    DWORD timeout = 2000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
#else
    struct timeval timeout = {2, 0};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
#endif
    while (used < sizeof(req) - 1) {
        int n = (int)recv(c, req + used, (int)(sizeof(req) - 1 - used), 0);
        if (n <= 0) break;
        used += (size_t)n;
        req[used] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    req[used] = 0;
    og_mutex_lock(s->mutex);
    memcpy(s->last_request, req, used + 1);
    og_mutex_unlock(s->mutex);
    og_atomic_add(&s->requests, 1);

    char path[256] = "";
    (void)sscanf(req, "GET %255s", path);
    const char *status = "200 OK";
    const char *body = "0123456789";
    const char *extra = "";
    char headers[512];

    if (strcmp(path, "/redirect") == 0) {
        status = "302 Found"; body = ""; extra = "Location: /dir/../data?x=1\r\n";
    } else if (strcmp(path, "/unsafe") == 0) {
        status = "302 Found"; body = ""; extra = "Location: http://example.com/\r\n";
    } else if (strcmp(path, "/loop") == 0) {
        status = "301 Moved Permanently"; body = ""; extra = "Location: /loop\r\n";
    } else if (strcmp(path, "/missing") == 0) {
        status = "404 Not Found"; body = "missing";
    } else if (strcmp(path, "/empty") == 0) {
        status = "204 No Content"; body = "";
    } else if (strcmp(path, "/slow") == 0) {
        /* Close without responding to simulate a transport failure. */
        return;
    } else if (contains_ci(req, "\r\nRange: bytes=4-\r\n")) {
        status = "206 Partial Content"; body = "456789";
        extra = "Content-Range: bytes 4-9/10\r\n";
    }
    int n = snprintf(headers, sizeof(headers),
                     "HTTP/1.1 %s\r\nContent-Length: %u\r\nConnection: close\r\n%s\r\n",
                     status, (unsigned)strlen(body), extra);
    if (n > 0) send_all(c, headers, (size_t)n);
    send_all(c, body, strlen(body));
}

static void server_thread(void *arg) {
    Server *s = arg;
    while (!og_atomic_load(&s->stop)) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s->listener, &set);
        struct timeval tv = {0, 50000};
        int r = select((int)s->listener + 1, &set, NULL, NULL, &tv);
        if (r > 0) {
            TestSocket c = accept(s->listener, NULL, NULL);
            if (c != TEST_INVALID) {
                serve_client(s, c);
                test_close(c);
            }
        }
    }
}

typedef struct {
    int status;
    int calls;
    char body[256];
    size_t len;
    bool abort;
} Response;

static bool http_cb(void *user, int status, const uint8_t *data, size_t len) {
    Response *r = user;
    r->status = status;
    r->calls++;
    size_t n = OG_MIN(len, sizeof(r->body) - 1 - r->len);
    if (n) memcpy(r->body + r->len, data, n);
    r->len += n;
    r->body[r->len] = 0;
    return !r->abort;
}

static bool get(const char *host, uint16_t port, const char *path, uint64_t offset, Response *r) {
    char url[512];
    snprintf(url, sizeof(url), "http://%s:%u%s", host, (unsigned)port, path);
    bool abort = r->abort;
    memset(r, 0, sizeof(*r));
    r->abort = abort;
    return og_http_get(url, offset, http_cb, r);
}

static void test_http(void) {
    Response r;
    memset(&r, 0, sizeof(r));
    const char *bad[] = {
        "http://example.com/",
        "http://127.0.0.1.example.com/",
        "http://localhost.example.com/",
        "http://127.0.0.2/",
        "http://localhost@example.com/",
        "http://example.com@127.0.0.1/",
        "ftp://127.0.0.1/file",
        "file:///tmp/file",
        "https://",
        "http://127.0.0.1:0/",
        "http://127.0.0.1/\\evil",
        "http://127.0.0.1/\r\nInjected: yes",
        ""
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(bad); i++)
        CHECK(!og_http_get(bad[i], 0, http_cb, &r));
    CHECK(r.calls == 0);

    Server s;
    memset(&s, 0, sizeof(s));
    s.mutex = og_mutex_create();
    CHECK(s.mutex != NULL);
    if (!s.mutex) return;
    if (!server_listen(&s, false)) {
        CHECK(false);
        og_mutex_destroy(s.mutex);
        return;
    }
    OgThread *t = og_thread_start(server_thread, &s);
    CHECK(t != NULL);
    if (t) {
        CHECK(get("127.0.0.1", s.port, "/data", 0, &r));
        CHECK(r.status == 200 && strcmp(r.body, "0123456789") == 0);

        CHECK(get("localhost", s.port, "/data", 4, &r));
        CHECK(r.status == 206 && strcmp(r.body, "456789") == 0);

        CHECK(get("127.0.0.1", s.port, "/redirect", 4, &r));
        CHECK(r.status == 206 && strcmp(r.body, "456789") == 0);
        og_mutex_lock(s.mutex);
        CHECK(strncmp(s.last_request, "GET /data?x=1 ", 14) == 0);
        og_mutex_unlock(s.mutex);

        CHECK(get("127.0.0.1", s.port, "/missing", 0, &r));
        CHECK(r.status == 404 && strcmp(r.body, "missing") == 0);

        CHECK(get("127.0.0.1", s.port, "/empty", 0, &r));
        CHECK(r.status == 204 && r.calls == 1 && r.len == 0);

        CHECK(!get("127.0.0.1", s.port, "/unsafe", 0, &r));
        CHECK(r.calls == 0);
        CHECK(!get("127.0.0.1", s.port, "/loop", 0, &r));
        CHECK(!get("127.0.0.1", s.port, "/slow", 0, &r));

        r.abort = true;
        CHECK(!get("127.0.0.1", s.port, "/data", 0, &r));
        r.abort = false;

        og_atomic_store(&s.stop, 1);
        og_thread_join(t);
    }
    test_close(s.listener);
    og_mutex_destroy(s.mutex);

    Server v6;
    memset(&v6, 0, sizeof(v6));
    v6.mutex = og_mutex_create();
    if (v6.mutex && server_listen(&v6, true)) {
        OgThread *vt = og_thread_start(server_thread, &v6);
        CHECK(vt != NULL);
        if (vt) {
            CHECK(get("[::1]", v6.port, "/data", 0, &r));
            CHECK(r.status == 200 && strcmp(r.body, "0123456789") == 0);
            og_atomic_store(&v6.stop, 1);
            og_thread_join(vt);
        }
        test_close(v6.listener);
    } else {
        printf("IPv6 loopback unavailable; skipping IPv6 HTTP test.\n");
    }
    og_mutex_destroy(v6.mutex);
}

static void test_spawn(void) {
    char exe[4096], output[1200];
    CHECK(og_executable_path(exe, sizeof(exe)));
    path_for(output, sizeof(output), "spawn output.txt");
    const char *args[] = {
        "--child", output, "with spaces", "quote\"inside", "trailing\\", "",
        "semi; $HOME & echo", "\xE2\x98\x83"
    };
    CHECK(og_spawn(exe, args, OG_ARRAY_LEN(args)));
    double deadline = og_time() + 10.0;
    while (!og_file_exists(output) && og_time() < deadline) og_sleep_ms(10);
    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(og_file_read(output, &data, &len, 4096));
    const char expected[] = "with spaces\nquote\"inside\ntrailing\\\n\nsemi; $HOME & echo\n\xE2\x98\x83\n";
    CHECK(data && len == sizeof(expected) - 1 && memcmp(data, expected, len) == 0);
    og_free(data);
    (void)og_file_remove(output);

    char missing[1200];
    path_for(missing, sizeof(missing), "no-such-executable");
    CHECK(!og_spawn(missing, NULL, 0));
}

static void test_libraries_audio(void) {
#ifdef _WIN32
    OgLib *lib = og_lib_open("kernel32.dll");
    const char *sym = "GetTickCount";
#elif defined(__APPLE__)
    OgLib *lib = og_lib_open("/usr/lib/libSystem.B.dylib");
    const char *sym = "getpid";
#else
    OgLib *lib = og_lib_open("libc.so.6");
    const char *sym = "getpid";
#endif
    CHECK(lib != NULL);
    if (lib) {
        CHECK(og_lib_sym(lib, sym) != NULL);
        CHECK(og_lib_sym(lib, "og_nonexistent_symbol") == NULL);
        og_lib_close(lib);
    }
    CHECK(og_lib_open("og-nonexistent-library") == NULL);

    bool opened = og_audio_open();
    if (opened) {
        int frames = og_audio_writable();
        CHECK(frames >= 0);
        int16_t silence[256 * 2] = {0};
        og_audio_write(silence, OG_MIN(frames, 256));
        og_audio_close();
    } else {
        printf("Audio device unavailable; continuing without audio.\n");
    }
    CHECK(og_audio_writable() == 0);
    og_audio_close();
}

static void test_window(void) {
    OgWindow *w = og_window_create("opengame platform test", 320, 200, true);
    if (!w) {
        printf("Window creation unavailable; skipping graphical tests.\n");
        return;
    }
    int width = 0, height = 0;
    og_window_size(w, &width, &height);
    CHECK(width > 0 && height > 0);
    uint32_t *pixels = og_alloc(160 * 100 * sizeof(uint32_t));
    CHECK(pixels != NULL);
    if (pixels) {
        for (int i = 0; i < 160 * 100; i++) pixels[i] = 0x00336699;
        og_window_present(w, pixels, 160, 100);
        og_free(pixels);
    }
    OgInput input;
    memset(&input, 0, sizeof(input));
    og_window_poll(w, &input);
    CHECK(!input.quit);

#ifdef _WIN32
    HWND hwnd = FindWindowW(L"OpenGamePlatformWindow", L"opengame platform test");
    CHECK(hwnd != NULL);
    if (hwnd) {
        og_window_size(w, &width, &height);
        LPARAM pos = MAKELPARAM(width / 2, height / 2);
        PostMessageW(hwnd, WM_MOUSEMOVE, 0, pos);
        PostMessageW(hwnd, WM_KEYDOWN, 'W', 0);
        PostMessageW(hwnd, WM_CHAR, 0x2603, 0);
        PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos);
        og_window_poll(w, &input);
        CHECK(input.down['W'] && input.pressed['W']);
        /* TranslateMessage also generates a character for the W key. */
        CHECK(input.text_len == 4 && strstr(input.text, "\xE2\x98\x83") != NULL &&
              strchr(input.text, 'w') != NULL);
        CHECK(input.mouse_down[0] && input.mouse_pressed[0]);
        CHECK(input.mouse_x == 80 && input.mouse_y == 50);

        og_window_poll(w, &input);
        CHECK(input.down['W'] && !input.pressed['W']);
        CHECK(input.text_len == 0 && !input.mouse_pressed[0]);
        CHECK(input.mouse_dx == 0 && input.mouse_dy == 0);

        PostMessageW(hwnd, WM_KEYUP, 'W', 0);
        PostMessageW(hwnd, WM_LBUTTONUP, 0, pos);
        og_window_poll(w, &input);
        CHECK(!input.down['W'] && input.released['W']);
        CHECK(!input.mouse_down[0]);

        og_window_capture(w, true);
        og_window_capture(w, false);
        og_window_fullscreen(w, true);
        og_window_fullscreen(w, false);

        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        og_window_poll(w, &input);
        CHECK(input.quit);
    }
#endif

    char saved[4096], clip[256];
    bool had_clip = og_clipboard_get(saved, sizeof(saved));
    if (og_clipboard_set("opengame \xE2\x98\x83\nclipboard")) {
        CHECK(og_clipboard_get(clip, sizeof(clip)));
        CHECK(strcmp(clip, "opengame \xE2\x98\x83\nclipboard") == 0);
        char tiny[2];
        CHECK(!og_clipboard_get(tiny, sizeof(tiny)));
        if (had_clip) (void)og_clipboard_set(saved);
        else (void)og_clipboard_set("");
    } else {
        printf("Clipboard unavailable; skipping clipboard checks.\n");
    }

    /* The game opens its own window before closing the one that showed an update. */
    OgWindow *next = og_window_create("opengame second window", 320, 200, true);
    CHECK(next != NULL);
    og_window_destroy(w);
    memset(&input, 0, sizeof(input));
    og_window_poll(next, &input);
    CHECK(!input.quit);
    og_window_size(next, &width, &height);
    CHECK(width > 0 && height > 0);
    og_window_destroy(next);
}

static bool make_temp(void) {
    char base[768];
#ifdef _WIN32
    wchar_t wbase[768];
    DWORD n = GetTempPathW((DWORD)OG_ARRAY_LEN(wbase), wbase);
    if (!n || n >= OG_ARRAY_LEN(wbase)) return false;
    if (!WideCharToMultiByte(CP_UTF8, 0, wbase, -1, base, sizeof(base), NULL, NULL)) return false;
#else
    const char *tmp = getenv("TMPDIR");
    if (!og_copy(base, sizeof(base), tmp && *tmp ? tmp : "/tmp")) return false;
#endif
    uint8_t random[8];
    if (!og_random(random, sizeof(random))) return false;
    char hex[17], name[64];
    og_hex_encode(random, sizeof(random), hex);
    snprintf(name, sizeof(name), "og-platform-test-%s", hex);
    return og_path(temp_dir, sizeof(temp_dir), base, name) && og_mkdirs(temp_dir);
}

static int child_main(int argc, char **argv) {
    if (argc < 3) return 2;
    char content[2048] = "";
    size_t used = 0;
    for (int i = 3; i < argc; i++) {
        int n = snprintf(content + used, sizeof(content) - used, "%s\n", argv[i]);
        if (n < 0 || (size_t)n >= sizeof(content) - used) return 3;
        used += (size_t)n;
    }
    return og_file_write_atomic(argv[2], content, used, false) ? 0 : 4;
}

static int run_tests(void) {
    if (!make_temp()) {
        fprintf(stderr, "Cannot create temporary test directory.\n");
        return 1;
    }
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    test_time_random();
    test_threads();
    test_files();
    test_udp();
    test_http();
    test_spawn();
    test_libraries_audio();

    /* Redirect per-user data to the temporary directory on POSIX. */
#ifndef _WIN32
    const char *old_home = getenv("HOME");
    char *saved_home = NULL;
    if (old_home) {
        saved_home = og_alloc(strlen(old_home) + 1);
        if (saved_home) strcpy(saved_home, old_home);
    }
#ifdef __APPLE__
    setenv("HOME", temp_dir, 1);
#else
    const char *old_xdg = getenv("XDG_DATA_HOME");
    char *saved_xdg = NULL;
    if (old_xdg) {
        saved_xdg = og_alloc(strlen(old_xdg) + 1);
        if (saved_xdg) strcpy(saved_xdg, old_xdg);
    }
    setenv("XDG_DATA_HOME", temp_dir, 1);
#endif
#endif
    char data_dir[2048];
    CHECK(og_data_dir(data_dir, sizeof(data_dir)));
    CHECK(og_file_exists(data_dir));
#ifndef _WIN32
    CHECK(og_file_remove(data_dir));
#ifdef __APPLE__
    char p[2048];
    og_path(p, sizeof(p), temp_dir, "Library/Application Support");
    og_file_remove(p);
    og_path(p, sizeof(p), temp_dir, "Library");
    og_file_remove(p);
    if (saved_home) setenv("HOME", saved_home, 1);
#else
    if (saved_xdg) setenv("XDG_DATA_HOME", saved_xdg, 1);
    else unsetenv("XDG_DATA_HOME");
    og_free(saved_xdg);
#endif
    og_free(saved_home);
#endif

    test_window();
    CHECK(og_file_remove(temp_dir));
    printf("Platform tests: %d checks, %d failures.\n", checks, failures);
    return failures ? 1 : 0;
}

#ifdef _WIN32
int main(void) {
    int argc = 0;
    wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wargv) return 5;
    if (argc > 1 && wcscmp(wargv[1], L"--child") == 0) {
        char **argv = og_calloc((size_t)argc, sizeof(char *));
        if (!argv) return 5;
        for (int i = 0; i < argc; i++) {
            int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, NULL, 0, NULL, NULL);
            argv[i] = og_alloc((size_t)(n > 0 ? n : 1));
            if (!argv[i]) return 5;
            WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, argv[i], n, NULL, NULL);
        }
        int result = child_main(argc, argv);
        for (int i = 0; i < argc; i++) og_free(argv[i]);
        og_free(argv);
        LocalFree(wargv);
        return result;
    }
    LocalFree(wargv);
    return run_tests();
}
#else
int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--child") == 0) return child_main(argc, argv);
    return run_tests();
}
#endif
