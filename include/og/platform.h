#ifndef OG_PLATFORM_H
#define OG_PLATFORM_H

#include "og/core.h"

/* All paths are UTF-8. Functions returning false indicate failure. */
double og_time(void);
uint64_t og_unix_time(void);
void og_sleep_ms(unsigned ms);
bool og_random(void *buf, size_t len);
const char *og_platform_name(void); /* windows-x86_64, linux-aarch64, macos-aarch64, ... */
bool og_data_dir(char *out, size_t cap);
bool og_executable_path(char *out, size_t cap);

typedef struct {
    char os[64];
    char cpu[128];
    unsigned logical_cpus;
    uint64_t total_ram;
    uint64_t process_ram;
    double process_cpu_seconds;
} OgHardware;
void og_hardware(OgHardware *out);

typedef struct OgThread OgThread;
typedef struct OgMutex OgMutex;
OgThread *og_thread_start(void (*fn)(void *), void *arg);
void og_thread_join(OgThread *thread);
/* Let the calling thread go first when the computer is busy. Only for a thread that
 * must be on time and does little, such as the one for sound. */
void og_thread_urgent(void);
OgMutex *og_mutex_create(void);
void og_mutex_destroy(OgMutex *m);
void og_mutex_lock(OgMutex *m);
void og_mutex_unlock(OgMutex *m);

typedef struct { volatile int32_t value; } OgAtomic;
int32_t og_atomic_load(const OgAtomic *a);
void og_atomic_store(OgAtomic *a, int32_t v);
int32_t og_atomic_add(OgAtomic *a, int32_t v);
bool og_atomic_cas(OgAtomic *a, int32_t expected, int32_t desired);

typedef struct { volatile int64_t value; } OgAtomic64;
int64_t og_atomic64_load(const OgAtomic64 *a);
int64_t og_atomic64_add(OgAtomic64 *a, int64_t v);
bool og_atomic64_cas(OgAtomic64 *a, int64_t expected, int64_t desired);

typedef struct OgFile OgFile;
bool og_file_exists(const char *path);
bool og_file_size(const char *path, uint64_t *size);
bool og_file_read(const char *path, uint8_t **out, size_t *len, size_t max);
bool og_file_write_atomic(const char *path, const void *data, size_t len, bool private_file);
bool og_file_remove(const char *path);
bool og_file_rename(const char *from, const char *to);
bool og_file_truncate(const char *path, uint64_t size);
bool og_mkdirs(const char *path);
bool og_file_modified(const char *path, uint64_t *modified);
/* mode: "rb", "wb", "ab", "r+b". */
OgFile *og_file_open(const char *path, const char *mode);
bool og_file_seek(OgFile *f, uint64_t offset);
size_t og_file_fread(OgFile *f, void *data, size_t len);
bool og_file_fwrite(OgFile *f, const void *data, size_t len);
bool og_file_sync(OgFile *f);
bool og_file_close(OgFile *f);
/* Callback receives each entry name, excluding . and .. . Return false to stop. */
bool og_list_dir(const char *path, bool (*cb)(void *user, const char *name, bool is_dir), void *user);

typedef struct OgLib OgLib;
OgLib *og_lib_open(const char *name);
void *og_lib_sym(OgLib *lib, const char *name);
void og_lib_close(OgLib *lib);

/* IPv4 UDP. Addresses are numeric to avoid blocking DNS in the game loop. */
typedef struct {
    uint32_t ip; /* host byte order */
    uint16_t port;
} OgAddr;
typedef struct OgSocket OgSocket;
OgSocket *og_udp_open(uint16_t port, bool loopback_only, bool shared);
void og_udp_close(OgSocket *s);
uint16_t og_udp_port(const OgSocket *s);
bool og_udp_send(OgSocket *s, OgAddr to, const void *data, size_t len);
/* Returns datagram length, 0 if no datagram, -1 on error. Oversized datagrams are discarded. */
int og_udp_recv(OgSocket *s, OgAddr *from, void *data, size_t cap);
bool og_addr_parse(const char *text, uint16_t default_port, OgAddr *out);
void og_addr_format(OgAddr addr, char *out, size_t cap);
bool og_addr_equal(OgAddr a, OgAddr b);
/* Whether an address can belong to a computer on the internet, not only to one at home. */
bool og_ip_public(uint32_t ip);
uint32_t og_local_ip(void);
/* The router that leads to the internet, or 0 if there is none. */
uint32_t og_gateway_ip(void);

/* IPv4 TCP for short questions to the router. Nothing here waits. */
typedef struct OgTcp OgTcp;
OgTcp *og_tcp_open(OgAddr to);
void og_tcp_close(OgTcp *t);
/* Both return the number of bytes, 0 if nothing is possible yet, or -1 at the end. */
int og_tcp_send(OgTcp *t, const void *data, size_t len);
int og_tcp_recv(OgTcp *t, void *data, size_t cap);

/* Keys: ASCII uppercase letters and digits map to themselves. */
enum {
    OG_KEY_SPACE = 32,
    OG_KEY_ESCAPE = 256,
    OG_KEY_ENTER,
    OG_KEY_BACKSPACE,
    OG_KEY_TAB,
    OG_KEY_SHIFT,
    OG_KEY_CTRL,
    OG_KEY_LEFT,
    OG_KEY_RIGHT,
    OG_KEY_UP,
    OG_KEY_DOWN,
    OG_KEY_DELETE,
    OG_KEY_HOME,
    OG_KEY_END,
    OG_KEY_F1,
    OG_KEY_F2,
    OG_KEY_F3,
    OG_KEY_F4,
    OG_KEY_F5,
    OG_KEY_F6,
    OG_KEY_F7,
    OG_KEY_F8,
    OG_KEY_F9,
    OG_KEY_F10,
    OG_KEY_F11,
    OG_KEY_F12,
    OG_KEY_COUNT = 512
};

typedef struct {
    bool down[OG_KEY_COUNT];
    bool pressed[OG_KEY_COUNT];
    bool released[OG_KEY_COUNT];
    bool mouse_down[3];    /* 0 left, 1 right, 2 middle */
    bool mouse_pressed[3];
    int mouse_x, mouse_y;  /* framebuffer coordinates */
    float mouse_dx, mouse_dy;
    int wheel;
    char text[128];
    size_t text_len;
    bool quit;
    bool focused;
} OgInput;

typedef struct OgWindow OgWindow;
/* Tests and screenshots use a window that is not shown. */
OgWindow *og_window_create(const char *title, int width, int height, bool shown);
void og_window_destroy(OgWindow *w);
void og_window_poll(OgWindow *w, OgInput *input);
/* Pixels are 0x00RRGGBB. The framebuffer is scaled to the window. */
void og_window_present(OgWindow *w, const uint32_t *pixels, int width, int height);
void og_window_capture(OgWindow *w, bool captured);
void og_window_size(OgWindow *w, int *width, int *height);
void og_window_fullscreen(OgWindow *w, bool fullscreen);
bool og_clipboard_get(char *out, size_t cap);
bool og_clipboard_set(const char *text);

/* Nonblocking audio output: 48 kHz, signed 16-bit, interleaved stereo. */
bool og_audio_open(void);
void og_audio_close(void);
int og_audio_writable(void); /* frames */
void og_audio_write(const int16_t *samples, int frames);

/* Blocking HTTP(S), intended for worker threads. Return false to abort from callback.
 * offset requests a Range starting at offset. The callback receives the actual
 * response status and body bytes. HTTPS certificate verification is mandatory. */
typedef bool (*OgHttpCallback)(void *user, int status, const uint8_t *data, size_t len);
bool og_http_get(const char *url, uint64_t offset, OgHttpCallback cb, void *user);

/* Take system libraries only from the system from now on. Windows would prefer files
 * next to the game, which may be in a downloads folder. Call this first. */
void og_trust_system_only(void);
/* Connect optional command-line use to an existing parent console. */
void og_console_attach(void);
/* Replace the arguments of main() with UTF-8 ones. Windows passes them in a
 * legacy code page, which cannot represent every path. */
void og_command_line(int *argc, char ***argv);

/* Start a detached process, used to launch an installed update after exit. */
bool og_spawn(const char *executable, const char *const *args, size_t argc);

#endif
