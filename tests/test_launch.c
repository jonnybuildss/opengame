/* Opens the real game against a local update server and checks which version
 * reaches its first frame. Whatever the server does, some version must. */
#include "../src/updates/discovery.h"
#include "og/client.h"
#include <stdlib.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET TestSocket;
typedef int TestLength;
#define TEST_INVALID INVALID_SOCKET
#define test_close closesocket
#define test_setenv(name, value) _putenv_s(name, value)
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int TestSocket;
typedef socklen_t TestLength;
#define TEST_INVALID (-1)
#define test_close close
#define test_setenv(name, value) setenv(name, value, 1)
#endif

#define NEW_VERSION "99.0.0"
#define PATIENCE 60.0 /* seconds until a missing event counts as a failure */

#ifdef _WIN32
#define PAYLOAD "opengame.exe"
#elif defined(__APPLE__)
#define PAYLOAD "OpenGame.app/Contents/MacOS/opengame"
#else
#define PAYLOAD "opengame"
#endif
#define LIBRARY "library.bin"

static char events[64]; /* log written by launch_stubs.c */

static void dump_events(void) {
    uint8_t *data = NULL;
    size_t len = 0;
    if (og_file_read(events, &data, &len, 65536)) {
        fprintf(stderr, "events:\n%.*s", (int)len, (const char *)data);
        og_free(data);
    } else fprintf(stderr, "events: none\n");
}

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #x); \
    dump_events(); \
    exit(1); } } while (0)

/* ---------- A signed release containing the game itself ---------- */

typedef struct {
    uint8_t *data;
    size_t len;
    char asset[80];
} Download;

typedef struct {
    uint8_t *manifest;
    size_t manifest_len;
    Download files[3];
    uint8_t key[32];
} Release;

static Release make_release(const char *game) {
    static const char *const paths[] = {PAYLOAD, "padding.bin", LIBRARY};
    Release r;
    memset(&r, 0, sizeof(r));
    CHECK(og_file_read(game, &r.files[0].data, &r.files[0].len, OG_UPDATE_MAX_SIZE));
    /* At the default speed limit, which is meant for play, this takes 20 s. */
    ClSettings defaults;
    cl_settings_defaults(&defaults);
    r.files[1].len = (size_t)defaults.download_kbps * 1024 * 20;
    r.files[1].data = og_calloc(r.files[1].len, 1);
    r.files[2].len = 1000;
    r.files[2].data = og_calloc(r.files[2].len, 1);
    CHECK(r.files[1].data && r.files[2].data);

    OgReleaseManifest *m = og_calloc(1, sizeof(*m));
    CHECK(m);
    up_baseline(m);
    og_copy(m->version, sizeof(m->version), NEW_VERSION);
    og_copy(m->executable, sizeof(m->executable), PAYLOAD);
    /* Every earlier version must accept it, as tools/create-updates.sh declares,
     * even with a network protocol and save format that they do not know. */
    m->protocol_min = m->protocol_max = OG_PROTOCOL_MAX + 1;
    m->upgrade_protocol_min = 1;
    m->upgrade_protocol_max = UINT16_MAX;
    m->save_read_max = m->save_write = OG_SAVE_READ_MAX + 1;
    m->migration = OG_MIGRATION_BACKUP;
    for (; m->file_count < OG_ARRAY_LEN(r.files); m->file_count++) {
        Download *d = &r.files[m->file_count];
        OgReleaseFile *f = &m->files[m->file_count];
        og_copy(f->path, sizeof(f->path), paths[m->file_count]);
        f->kind = m->file_count == 1 ? OG_RELEASE_DATA : OG_RELEASE_RUNTIME;
        f->size = d->len;
        m->total_size += d->len;
        og_hash(f->hash, d->data, d->len);
        f->chunk_count = up_chunk_count(f->size);
        f->chunks = og_calloc(f->chunk_count, 32);
        CHECK(f->chunks);
        for (uint32_t i = 0; i < f->chunk_count; i++)
            og_hash(f->chunks[i], d->data + (size_t)i * OG_UPDATE_CHUNK, up_chunk_len(f, i));
        CHECK(up_asset_name(d->asset, sizeof(d->asset), f->hash));
    }

    OgIdentity signer;
    CHECK(og_identity_generate(&signer, "test-release"));
    CHECK(og_update_manifest_sign(m, &signer, &r.manifest, &r.manifest_len));
    memcpy(r.key, signer.public_key, 32);
    og_wipe(&signer, sizeof(signer));
    og_update_manifest_free(m);
    og_free(m);
    return r;
}

/* ---------- Update server ---------- */

typedef enum {
    SERVER_WORKS,
    SERVER_DAMAGES, /* the download does not match the signed release */
    SERVER_LATE,    /* answers only after the game has given up waiting */
    SERVER_SILENT   /* accepts connections and never answers */
} ServerMode;

typedef struct {
    const Release *release;
    ServerMode mode;
    TestSocket listener;
    TestSocket silent[32];
    size_t silent_count, downloads;
    double first; /* when the first request arrived */
    OgAtomic stop;
    OgThread *thread;
} Server;

static void send_all(TestSocket c, const void *data, size_t len) {
    const char *p = data;
    while (len) {
        int n = (int)send(c, p, (int)OG_MIN(len, (size_t)65536), 0);
        if (n <= 0) return;
        p += n;
        len -= (size_t)n;
    }
}

static void answer(Server *s, TestSocket c) {
    char request[2048], header[160];
    size_t used = 0;
    while (used < sizeof(request) - 1) {
        int n = (int)recv(c, request + used, (int)(sizeof(request) - 1 - used), 0);
        if (n <= 0) return;
        used += (size_t)n;
        request[used] = 0;
        if (strstr(request, "\r\n\r\n")) break;
    }
    const uint8_t *body = NULL;
    size_t len = 0;
    if (strstr(request, ".manifest ")) {
        body = s->release->manifest;
        len = s->release->manifest_len;
    }
    for (size_t i = 0; i < OG_ARRAY_LEN(s->release->files); i++) {
        const Download *d = &s->release->files[i];
        if (!strstr(request, d->asset)) continue;
        body = d->data;
        len = d->len;
        s->downloads++;
    }
    snprintf(header, sizeof(header), "HTTP/1.1 %s\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
             body ? "200 OK" : "404 Not Found", (unsigned long)len);
    send_all(c, header, strlen(header));
    if (body && body != s->release->manifest && s->mode == SERVER_DAMAGES) {
        uint8_t wrong = (uint8_t)(body[0] ^ 1);
        send_all(c, &wrong, 1);
        body++;
        len--;
    }
    send_all(c, body, len);
}

static void serve(void *arg) {
    Server *s = arg;
    while (!og_atomic_load(&s->stop)) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s->listener, &set);
        struct timeval wait = {0, 20000};
        if (select((int)s->listener + 1, &set, NULL, NULL, &wait) <= 0) continue;
        TestSocket c = accept(s->listener, NULL, NULL);
        if (c == TEST_INVALID) continue;
        if (!s->first) s->first = og_time();
        if (s->mode == SERVER_SILENT && s->silent_count < OG_ARRAY_LEN(s->silent)) {
            s->silent[s->silent_count++] = c;
            continue;
        }
        while (s->mode == SERVER_LATE && og_time() - s->first < 10 && !og_atomic_load(&s->stop)) og_sleep_ms(20);
        answer(s, c);
        test_close(c);
    }
}

static void server_stop(Server *s) {
    og_atomic_store(&s->stop, 1);
    og_thread_join(s->thread);
    test_close(s->listener);
    for (size_t i = 0; i < s->silent_count; i++) test_close(s->silent[i]);
}

static const char *player_settings = "version=1\n"; /* content of settings.cfg */

static void write_file(const char *data, const char *name, const char *text) {
    char path[UP_PATH];
    CHECK(up_join(path, sizeof(path), data, name));
    CHECK(og_file_write_atomic(path, text, strlen(text), false));
}

/* Start a server and make the game use it. Its address is in the second file that
 * the game reads, so that it counts even if the game rejects settings.cfg. */
static void server_start(Server *s, const Release *release, ServerMode mode, const char *data) {
    memset(s, 0, sizeof(*s));
    s->release = release;
    s->mode = mode;
    s->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(s->listener != TEST_INVALID);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    TestLength len = sizeof(a);
    CHECK(bind(s->listener, (struct sockaddr *)&a, sizeof(a)) == 0);
    CHECK(getsockname(s->listener, (struct sockaddr *)&a, &len) == 0);
    CHECK(listen(s->listener, 8) == 0);
    s->thread = og_thread_start(serve, s);
    CHECK(s->thread);

    char live[UP_PATH], source[128];
    CHECK(up_join(live, sizeof(live), data, "live") && og_mkdirs(live));
    snprintf(source, sizeof(source), "version=1\nupdate_source=http://127.0.0.1:%u\n",
             (unsigned)ntohs(a.sin_port));
    write_file(live, "client.cfg", source);
    write_file(data, "settings.cfg", player_settings);
}

/* ---------- Running the game ---------- */

static const char *game;

static void open_game(const char *data, const char *press) {
    const char *file = getenv("OG_TEST_QUIT_FILE");
    bool play = file && *file;
    const char *args[] = {"--data-dir", data, "--no-audio", play ? "--seconds" : "--frames", play ? "60" : "3"};
    (void)og_file_remove(events);
    test_setenv("OG_TEST_PRESS", press);
    CHECK(og_spawn(game, args, OG_ARRAY_LEN(args)));
}

static char *read_events(void) {
    uint8_t *data = NULL;
    size_t len = 0;
    if (!og_file_read(events, &data, &len, 65536)) return NULL;
    char *text = og_calloc(len + 1, 1);
    CHECK(text);
    memcpy(text, data, len);
    og_free(data);
    return text;
}

/* Find the executable that recorded an event. */
static bool find_event(const char *event, char *exe, size_t cap) {
    char *text = read_events();
    if (!text) return false;
    bool found = false;
    for (char *line = text, *end; !found && (end = strchr(line, '\n')) != NULL; line = end + 1) {
        *end = 0;
        size_t n = strlen(event);
        if (strncmp(line, event, n) || line[n] != ' ') continue;
        found = og_copy(exe, cap, line + n + 1);
        for (char *p = exe; *p; p++) if (*p == '\\') *p = '/';
    }
    og_free(text);
    return found;
}

static double wait_event(const char *event, char *exe, size_t cap) {
    double start = og_time();
    while (!find_event(event, exe, cap)) {
        if (og_time() - start > PATIENCE) {
            fprintf(stderr, "no version of the game reported \"%s\"\n", event);
            dump_events();
            exit(1);
        }
        og_sleep_ms(10);
    }
    return og_time() - start;
}

/* Every process that used the installation must be gone, including one whose
 * update request is still waiting for an answer. */
static void wait_exit(const char *install) {
    double start = og_time();
    UpLock *lock;
    while ((lock = up_lock(install)) == NULL) {
        CHECK(og_time() - start < 20);
        og_sleep_ms(20);
    }
    up_unlock(lock);
}

/* The game must open its window before the update window closes. In between,
 * another program could come to the front and keep the game behind it. */
static void expect_overlap(void) {
    char *text = read_events();
    CHECK(text);
    const char *closed = strstr(text, "update-closed "), *opened = strstr(text, "game-opened ");
    CHECK(opened && (!closed || opened < closed));
    og_free(text);
}

/* Open the game and return once it has drawn a frame and closed again. The result
 * is the time until that frame. */
static double expect_version(const char *data, const char *install, bool updated) {
    char exe[4096], wanted[4096];
    open_game(data, "");
    double took = wait_event("game-shown", exe, sizeof(exe));
    CHECK(og_copy(wanted, sizeof(wanted), game));
    for (char *p = wanted; *p; p++) if (*p == '\\') *p = '/';
    if (updated) CHECK(strstr(exe, "/versions/" NEW_VERSION "-") && strstr(exe, PAYLOAD));
    else CHECK(!strstr(exe, "/versions/"));
    wait_event("game-closed", exe, sizeof(exe));
    if (!updated) expect_overlap();
    CHECK(!find_event("error-opened", exe, sizeof(exe)));
    wait_exit(install);
    printf("  first frame from %s after %.1f s\n", updated ? NEW_VERSION : "the opened copy", took);
    return took;
}

static bool installed(const char *install, const Release *r) {
    OgUpdateRelease active;
    return og_update_active_release(install, r->key, &active) && !strcmp(active.version, NEW_VERSION);
}

static void test_available(const Release *r, const char *data, const char *install) {
    Server s;
    char exe[4096];
    puts("an update is available");
    server_start(&s, r, SERVER_WORKS, data);
    CHECK(expect_version(data, install, true) < 15); /* the default speed limit was lifted */
    CHECK(find_event("update-shown", exe, sizeof(exe)));
    CHECK(installed(install, r));
    server_stop(&s);
    CHECK(s.downloads);
}

/* An update is installed on opening, and from then on also runs offline. */
static void test_updates(const Release *r, const char *data, const char *install) {
    Server s;
    char exe[4096];
    test_available(r, data, install);
    puts("already up to date");
    server_start(&s, r, SERVER_WORKS, data);
    expect_version(data, install, true);
    CHECK(!find_event("update-opened", exe, sizeof(exe)));
    server_stop(&s);
    CHECK(!s.downloads);
    puts("updated, then offline");
    expect_version(data, install, true);
    puts("updated, then the server never answers");
    server_start(&s, r, SERVER_SILENT, data);
    expect_version(data, install, true);
    server_stop(&s);

    /* A Dock or taskbar shortcut opens the installed copy itself. */
    puts("opened from a shortcut to the installed copy");
    OgUpdateRelease active;
    char version[UP_PATH], keep[UP_PATH];
    CHECK(og_update_active_release(install, r->key, &active));
    CHECK(up_release_path(version, install, active.id, NULL) && up_join(keep, sizeof(keep), version, "keep"));
    CHECK(!up_exists(keep));
    const char *opened = game;
    game = active.executable;
    expect_version(data, install, true);
    game = opened;
    CHECK(up_exists(keep));
}

static void overwrite(const char *path, size_t from, size_t to, uint8_t value) {
    uint8_t *old = NULL;
    size_t len = 0;
    CHECK(og_file_read(path, &old, &len, 1u << 26));
    uint8_t *data = og_calloc(OG_MAX(len, to), 1);
    CHECK(data);
    memcpy(data, old, len);
    memset(data + from, value, to - from);
    CHECK(og_file_write_atomic(path, data, OG_MAX(len, to), false));
    og_free(old);
    og_free(data);
}

/* Whatever happened to the installed version, opening the game repairs it. Until
 * that is possible, the copy that was opened runs. */
static void test_repair(const Release *r, const char *data, const char *install) {
    static const char *const damage[] = {
        "the record of the installed version is damaged", "the record is empty", "the record is too long",
        "the list of files is damaged", "the program is cut off", "the program is gone",
        "another program file is gone", "all versions are gone"};
    Server s;
    char record[UP_PATH], versions[UP_PATH], version[UP_PATH], list[UP_PATH], file[UP_PATH];
    OgUpdateRelease now;
    CHECK(up_join(record, sizeof(record), install, "active") && up_join(versions, sizeof(versions), install, "versions"));
    test_available(r, data, install);
    for (size_t i = 0; i < OG_ARRAY_LEN(damage); i++) {
        CHECK(og_update_active_release(install, r->key, &now));
        CHECK(up_release_path(version, install, now.id, NULL) && up_join(list, sizeof(list), version, "manifest.ogm"));
        puts(damage[i]);
        switch (i) {
        case 0: overwrite(record, 20, 21, 'x'); break;
        case 1: CHECK(og_file_write_atomic(record, "", 0, false)); break;
        case 2: overwrite(record, 0, 5000, 'x'); break;
        case 3: overwrite(list, 40, 41, 'x'); break;
        case 4: CHECK(og_file_write_atomic(now.executable, "MZ", 2, false)); break;
        case 5: CHECK(og_file_remove(now.executable)); break;
        case 6: CHECK(up_join(file, sizeof(file), now.directory, LIBRARY) && og_file_remove(file)); break;
        default: CHECK(up_remove_tree(versions)); break;
        }
        CHECK(!installed(install, r));
        expect_version(data, install, false);
        server_start(&s, r, SERVER_WORKS, data);
        expect_version(data, install, true);
        CHECK(installed(install, r));
        server_stop(&s);
        CHECK(s.downloads);
    }
    puts("repaired, then offline and without a data file");
    CHECK(og_update_active_release(install, r->key, &now));
    CHECK(up_join(file, sizeof(file), now.directory, "padding.bin") && og_file_remove(file));
    expect_version(data, install, true);
}

/* Without a usable update the copy that was opened still runs. */
static void test_unavailable(const Release *r, const char *data, const char *install) {
    Server s;
    puts("offline");
    server_start(&s, r, SERVER_WORKS, data);
    server_stop(&s);
    expect_version(data, install, false);
    puts("the download is damaged");
    server_start(&s, r, SERVER_DAMAGES, data);
    expect_version(data, install, false);
    CHECK(!installed(install, r));
    server_stop(&s);
    puts("the server never answers");
    server_start(&s, r, SERVER_SILENT, data);
    expect_version(data, install, false);
    CHECK(!installed(install, r));
    server_stop(&s);
}

/* An update that comes too late for this launch is installed while the player
 * is at the main menu, and starts the next time. */
static void test_late(const Release *r, const char *data, const char *install) {
    Server s;
    char active[UP_PATH];
    CHECK(up_join(active, sizeof(active), install, "active"));
    puts("the server answers late");
    player_settings = "version=1\ndownload_kbps=100000\n"; /* keep the wait at the main menu short */
    server_start(&s, r, SERVER_LATE, data);
    test_setenv("OG_TEST_QUIT_FILE", active);
    expect_version(data, install, false);
    CHECK(installed(install, r));
    server_stop(&s);
    test_setenv("OG_TEST_QUIT_FILE", "");
    puts("the next opening");
    expect_version(data, install, true);
}

/* The player's settings decide, also after a newer version has saved them. */
static void test_settings(const Release *r, const char *data, const char *install) {
    Server s;
    char exe[4096];
    puts("the player turned updates off in a newer version");
    player_settings = "version=1\nadded_later=1\nrender_distance=9999\nauto_update=0\n";
    server_start(&s, r, SERVER_WORKS, data);
    expect_version(data, install, false);
    CHECK(!find_event("update-opened", exe, sizeof(exe)));
    CHECK(!installed(install, r));
    server_stop(&s);
    CHECK(!s.first);
    /* At 1 KB/s the game stops waiting before it has downloaded anything. */
    puts("the player chose a low speed limit");
    player_settings = "version=1\ndownload_kbps=1\n";
    server_start(&s, r, SERVER_WORKS, data);
    expect_version(data, install, false);
    CHECK(!installed(install, r));
    server_stop(&s);
    CHECK(s.downloads);
}

/* The player can end the wait at any time. */
static void test_player(const Release *r, const char *data, const char *install) {
    Server s;
    char exe[4096];
    server_start(&s, r, SERVER_SILENT, data);
    puts("Escape starts the game at once");
    open_game(data, "escape");
    wait_event("update-opened", exe, sizeof(exe));
    CHECK(wait_event("update-closed", exe, sizeof(exe)) < 3);
    wait_event("game-shown", exe, sizeof(exe));
    CHECK(!strstr(exe, "/versions/"));
    wait_event("game-closed", exe, sizeof(exe));
    expect_overlap();
    wait_exit(install);
    puts("closing the update window closes the game");
    open_game(data, "close");
    wait_event("update-closed", exe, sizeof(exe));
    wait_exit(install);
    CHECK(!find_event("game-opened", exe, sizeof(exe)));
    server_stop(&s);
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: test_launch <game> updates|relative|repair|unavailable|late|settings|player\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
#ifdef _WIN32
    WSADATA wsa;
    CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    game = argv[1];
    uint8_t random[8];
    char hex[17], name[64], data[UP_PATH], install[UP_PATH], key[65];
    CHECK(og_random(random, sizeof(random)));
    og_hex_encode(random, sizeof(random), hex);
    snprintf(events, sizeof(events), "og-launch-%s.log", hex);

    /* Real paths contain spaces and characters outside the system code page. */
    CHECK(og_executable_path(data, sizeof(data)));
    char *slash = strrchr(data, '/'), *backslash = strrchr(data, '\\');
    if (!slash || (backslash && backslash > slash)) slash = backslash;
    CHECK(slash);
    *slash = 0;
    snprintf(name, sizeof(name), "og launch \xC3\xBC\xE2\x98\x83 %s", hex);
    char parent[UP_PATH];
    CHECK(og_copy(parent, sizeof(parent), data) && up_join(data, sizeof(data), parent, name));
    bool relative = !strcmp(argv[2], "relative");
    if (relative) CHECK(og_copy(data, sizeof(data), name));
    CHECK(up_join(install, sizeof(install), data, "install") && og_mkdirs(data));

    Release r = make_release(game);
    og_hex_encode(r.key, 32, key);
    test_setenv("OG_TEST_KEY", key);
    test_setenv("OG_TEST_LOG", events);
    if (relative) test_available(&r, data, install);
    else if (!strcmp(argv[2], "updates")) test_updates(&r, data, install);
    else if (!strcmp(argv[2], "repair")) test_repair(&r, data, install);
    else if (!strcmp(argv[2], "unavailable")) test_unavailable(&r, data, install);
    else if (!strcmp(argv[2], "late")) test_late(&r, data, install);
    else if (!strcmp(argv[2], "settings")) test_settings(&r, data, install);
    else if (!strcmp(argv[2], "player")) test_player(&r, data, install);
    else CHECK(!"unknown scenario");

    og_free(r.manifest);
    for (size_t i = 0; i < OG_ARRAY_LEN(r.files); i++) og_free(r.files[i].data);
    /* Windows keeps an executable locked until its process has fully ended. */
    double start = og_time();
    while (!up_remove_tree(data) && og_time() - start < 10) og_sleep_ms(50);
    (void)og_file_remove(events);
    puts("passed");
    return 0;
}
