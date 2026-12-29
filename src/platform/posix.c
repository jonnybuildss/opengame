#include "internal.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <net/route.h>
#include <sys/sysctl.h>
#include <sys/random.h>
#else
#include <sys/random.h>
#include <sys/syscall.h>
#endif

extern char **environ;

double og_time(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

uint64_t og_unix_time(void) {
    time_t t = time(NULL);
    return t < 0 ? 0 : (uint64_t)t;
}

void og_sleep_ms(unsigned ms) {
    struct timespec ts = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
}

bool og_random(void *buf, size_t len) {
    if (!buf) return len == 0;
    uint8_t *p = buf;
    size_t done = 0;
    while (done < len) {
#ifdef __APPLE__
        size_t n = OG_MIN(len - done, (size_t)256);
        if (getentropy(p + done, n) != 0) {
            if (errno == EINTR) continue;
            goto fail;
        }
        done += n;
#else
        size_t n = OG_MIN(len - done, (size_t)0x1000000);
        ssize_t got = getrandom(p + done, n, 0);
        if (got < 0) {
            if (errno == EINTR) continue;
            if (errno == ENOSYS) {
                /* Older Linux kernels: use the kernel random device directly. */
                int fd;
                do { fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC); } while (fd < 0 && errno == EINTR);
                if (fd < 0) goto fail;
                while (done < len) {
                    ssize_t r = read(fd, p + done, len - done);
                    if (r < 0 && errno == EINTR) continue;
                    if (r <= 0) { close(fd); goto fail; }
                    done += (size_t)r;
                }
                close(fd);
                return true;
            }
            goto fail;
        }
        if (got == 0) goto fail;
        done += (size_t)got;
#endif
    }
    return true;
fail:
    for (volatile uint8_t *v = p; v < p + len; v++) *v = 0;
    return false;
}

bool og_data_dir(char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    const char *home = getenv("HOME");
    char base[4096];
    bool ok;
#ifdef __APPLE__
    if (!home || home[0] != '/') return false;
    ok = og_path(base, sizeof(base), home, "Library/Application Support");
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0] == '/') ok = og_copy(base, sizeof(base), xdg);
    else {
        if (!home || home[0] != '/') return false;
        ok = og_path(base, sizeof(base), home, ".local/share");
    }
#endif
    if (!ok || !og_path(out, cap, base, "opengame")) { out[0] = 0; return false; }
    if (!og_mkdirs(out)) { out[0] = 0; return false; }
    return true;
}

bool og_executable_path(char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(NULL, &size);
    if (!size) return false;
    char *buf = og_alloc(size);
    if (!buf) return false;
    bool ok = false;
    if (_NSGetExecutablePath(buf, &size) == 0) {
        char *resolved = realpath(buf, NULL);
        ok = og_copy(out, cap, resolved ? resolved : buf);
        free(resolved);
    }
    og_free(buf);
    return ok;
#else
    size_t size = 512;
    while (size <= 1024 * 1024) {
        char *buf = og_alloc(size);
        if (!buf) return false;
        ssize_t n = readlink("/proc/self/exe", buf, size - 1);
        if (n < 0) { og_free(buf); return false; }
        if ((size_t)n < size - 1) {
            buf[n] = 0;
            bool ok = og_copy(out, cap, buf);
            og_free(buf);
            return ok;
        }
        og_free(buf);
        size *= 2;
    }
    return false;
#endif
}

static void copy_truncated(char *dst, size_t cap, const char *src) {
    if (!dst || !cap || !src) return;
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)src[n] & 0xc0) == 0x80) n--;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

void og_hardware(OgHardware *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    struct utsname un;
    if (uname(&un) == 0) {
#ifdef __APPLE__
        snprintf(out->os, sizeof(out->os), "macOS (Darwin %.40s)", un.release);
#else
        snprintf(out->os, sizeof(out->os), "%.20s %.40s", un.sysname, un.release);
#endif
    }
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    out->logical_cpus = cpus > 0 ? (unsigned)cpus : 1;

#ifdef __APPLE__
    size_t len = sizeof(out->cpu);
    if (sysctlbyname("machdep.cpu.brand_string", out->cpu, &len, NULL, 0) != 0) out->cpu[0] = 0;
    out->cpu[sizeof(out->cpu) - 1] = 0;
    uint64_t mem = 0;
    len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, NULL, 0) == 0) out->total_ram = mem;

    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &count) == KERN_SUCCESS)
        out->process_ram = (uint64_t)info.resident_size;
#else
    long pages = sysconf(_SC_PHYS_PAGES), page_size = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page_size > 0) out->total_ram = (uint64_t)pages * (uint64_t)page_size;
    FILE *f = fopen("/proc/self/statm", "r");
    if (f) {
        unsigned long long total = 0, resident = 0;
        if (fscanf(f, "%llu %llu", &total, &resident) == 2 && page_size > 0)
            out->process_ram = (uint64_t)resident * (uint64_t)page_size;
        fclose(f);
    }
    f = fopen("/proc/cpuinfo", "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            char *colon = strchr(line, ':');
            if (!colon) continue;
            if (strncmp(line, "model name", 10) == 0 || strncmp(line, "Hardware", 8) == 0 ||
                strncmp(line, "cpu model", 9) == 0 || strncmp(line, "Model", 5) == 0) {
                char *v = colon + 1;
                while (*v == ' ' || *v == '\t') v++;
                v[strcspn(v, "\r\n")] = 0;
                if (*v) { copy_truncated(out->cpu, sizeof(out->cpu), v); break; }
            }
        }
        fclose(f);
    }
#endif
    if (!out->cpu[0]) copy_truncated(out->cpu, sizeof(out->cpu), og_platform_name());
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
        out->process_cpu_seconds =
            (double)usage.ru_utime.tv_sec + (double)usage.ru_utime.tv_usec / 1e6 +
            (double)usage.ru_stime.tv_sec + (double)usage.ru_stime.tv_usec / 1e6;
    }
}

/* Threads */
struct OgThread {
    pthread_t thread;
    void (*fn)(void *);
    void *arg;
};
struct OgMutex { pthread_mutex_t mutex; };

static void *thread_main(void *arg) {
    OgThread *t = arg;
    t->fn(t->arg);
    return NULL;
}

OgThread *og_thread_start(void (*fn)(void *), void *arg) {
    if (!fn) return NULL;
    OgThread *t = og_calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&t->thread, NULL, thread_main, t) != 0) {
        og_free(t);
        return NULL;
    }
    return t;
}

void og_thread_join(OgThread *t) {
    if (!t) return;
    if (pthread_join(t->thread, NULL) != 0) return;
    og_free(t);
}

void og_thread_urgent(void) {
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    /* Linux lets threads that mostly sleep run at once anyway. */
}

OgMutex *og_mutex_create(void) {
    OgMutex *m = og_alloc(sizeof(*m));
    if (!m) return NULL;
    if (pthread_mutex_init(&m->mutex, NULL) != 0) { og_free(m); return NULL; }
    return m;
}
void og_mutex_destroy(OgMutex *m) {
    if (!m) return;
    pthread_mutex_destroy(&m->mutex);
    og_free(m);
}
void og_mutex_lock(OgMutex *m) { if (m) pthread_mutex_lock(&m->mutex); }
void og_mutex_unlock(OgMutex *m) { if (m) pthread_mutex_unlock(&m->mutex); }

/* Files */
struct OgFile {
    int fd;
    bool append;
};

static int open_retry(const char *path, int flags, mode_t mode) {
    int fd;
    do { fd = open(path, flags | O_CLOEXEC, mode); } while (fd < 0 && errno == EINTR);
    return fd;
}

static bool sync_fd(int fd) {
#ifdef __APPLE__
    /* fsync on macOS does not necessarily flush the drive cache. */
    if (fcntl(fd, F_FULLFSYNC) == 0) return true;
#endif
    int r;
    do { r = fsync(fd); } while (r != 0 && errno == EINTR);
    return r == 0;
}

bool og_file_exists(const char *path) {
    struct stat st;
    return path && *path && stat(path, &st) == 0;
}

bool og_file_size(const char *path, uint64_t *size) {
    struct stat st;
    if (!path || !*path || !size || stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0)
        return false;
    *size = (uint64_t)st.st_size;
    return true;
}

bool og_file_modified(const char *path, uint64_t *modified) {
    struct stat st;
    if (!path || !*path || !modified || stat(path, &st) != 0) return false;
    *modified = st.st_mtime < 0 ? 0 : (uint64_t)st.st_mtime;
    return true;
}

OgFile *og_file_open(const char *path, const char *mode) {
    if (!path || !*path || !mode) return NULL;
    int flags;
    bool append = false;
    if (strcmp(mode, "rb") == 0) flags = O_RDONLY;
    else if (strcmp(mode, "wb") == 0) flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (strcmp(mode, "ab") == 0) { flags = O_WRONLY | O_CREAT | O_APPEND; append = true; }
    else if (strcmp(mode, "r+b") == 0) flags = O_RDWR;
    else return NULL;

    OgFile *f = og_alloc(sizeof(*f));
    if (!f) return NULL;
    /* Nonblocking open prevents hanging if the path names a FIFO. */
    int fd = open_retry(path, flags | O_NONBLOCK, 0644);
    if (fd < 0) { og_free(f); return NULL; }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        og_free(f);
        return NULL;
    }
    int current = fcntl(fd, F_GETFL);
    if (current < 0 || fcntl(fd, F_SETFL, current & ~O_NONBLOCK) < 0) {
        close(fd);
        og_free(f);
        return NULL;
    }
    f->fd = fd;
    f->append = append;
    return f;
}

bool og_file_seek(OgFile *f, uint64_t offset) {
    if (!f || offset > INT64_MAX) return false;
    off_t target = (off_t)offset;
    if (target < 0 || (uint64_t)target != offset) return false;
    return lseek(f->fd, target, SEEK_SET) >= 0;
}

size_t og_file_fread(OgFile *f, void *data, size_t len) {
    if (!f || (!data && len)) return 0;
    size_t total = 0;
    while (total < len) {
        size_t chunk = OG_MIN(len - total, (size_t)0x40000000);
        ssize_t n = read(f->fd, (uint8_t *)data + total, chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        total += (size_t)n;
    }
    return total;
}

static bool write_fd(int fd, const void *data, size_t len) {
    if (!data && len) return false;
    size_t total = 0;
    while (total < len) {
        size_t chunk = OG_MIN(len - total, (size_t)0x40000000);
        ssize_t n = write(fd, (const uint8_t *)data + total, chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        total += (size_t)n;
    }
    return true;
}

bool og_file_fwrite(OgFile *f, const void *data, size_t len) {
    return f && write_fd(f->fd, data, len);
}
bool og_file_sync(OgFile *f) { return f && sync_fd(f->fd); }
bool og_file_close(OgFile *f) {
    if (!f) return false;
    /* Do not retry close after EINTR: the descriptor may already be reused. */
    bool ok = close(f->fd) == 0;
    og_free(f);
    return ok;
}

static void sync_parent(const char *path) {
    char *dir = ogp_strdup(path);
    if (!dir) return;
    char *slash = strrchr(dir, '/');
    const char *parent;
    if (!slash) parent = ".";
    else if (slash == dir) { dir[1] = 0; parent = dir; }
    else { *slash = 0; parent = dir; }
    int fd = open_retry(parent, O_RDONLY | O_DIRECTORY, 0);
    if (fd >= 0) {
        /* Some filesystems do not support syncing directories. The file itself
           has already been flushed and renamed successfully. */
        (void)fsync(fd);
        close(fd);
    }
    og_free(dir);
}

bool og_file_write_atomic(const char *path, const void *data, size_t len, bool private_file) {
    if (!path || !*path || (!data && len)) return false;
    size_t cap = strlen(path) + 64;
    char *tmp = og_alloc(cap);
    if (!tmp) return false;

    mode_t mode = 0644;
    struct stat existing;
    bool preserve = false;
    if (!private_file && lstat(path, &existing) == 0 && S_ISREG(existing.st_mode)) {
        mode = existing.st_mode & 0777;
        preserve = true;
    }
    if (private_file) mode = 0600;

    int fd = -1;
    for (int i = 0; i < 8; i++) {
        if (!ogp_temp_path(path, tmp, cap)) break;
        fd = open_retry(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
        if (fd >= 0 || errno != EEXIST) break;
    }
    if (fd < 0) { og_free(tmp); return false; }

    bool ok = true;
    if (private_file || preserve) ok = fchmod(fd, mode) == 0;
    ok = ok && write_fd(fd, data, len) && sync_fd(fd);
    if (close(fd) != 0) ok = false;
    if (ok) ok = rename(tmp, path) == 0;
    if (ok) sync_parent(path);
    else unlink(tmp);
    og_free(tmp);
    return ok;
}

bool og_file_remove(const char *path) {
    if (!path || !*path) return false;
    if (unlink(path) == 0) return true;
    if (errno == EISDIR || errno == EPERM) {
        struct stat st;
        if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) return rmdir(path) == 0;
    }
    return false;
}

bool og_file_rename(const char *from, const char *to) {
    if (!from || !*from || !to || !*to) return false;
    if (rename(from, to) != 0) return false;
    sync_parent(to);
    return true;
}

bool og_file_truncate(const char *path, uint64_t size) {
    if (!path || !*path || size > INT64_MAX) return false;
    int fd = open_retry(path, O_WRONLY | O_NONBLOCK, 0);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
    if (ok) {
        int r;
        do { r = ftruncate(fd, (off_t)size); } while (r != 0 && errno == EINTR);
        ok = r == 0;
    }
    if (close(fd) != 0) ok = false;
    return ok;
}

static bool make_one_dir(const char *path) {
    if (mkdir(path, 0700) == 0) return true;
    if (errno == EEXIST) {
        struct stat st;
        return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
    }
    return false;
}

bool og_mkdirs(const char *path) {
    if (!path || !*path) return false;
    char *p = ogp_strdup(path);
    if (!p) return false;
    size_t n = strlen(p);
    bool ok = true;
    for (size_t i = 1; i < n && ok; i++) {
        if (p[i] == '/' && p[i - 1] != '/') {
            p[i] = 0;
            ok = make_one_dir(p);
            p[i] = '/';
        }
    }
    while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    if (ok) {
        if (n == 1 && p[0] == '/') ok = true;
        else ok = make_one_dir(p);
    }
    og_free(p);
    return ok;
}

bool og_list_dir(const char *path, bool (*cb)(void *user, const char *name, bool is_dir), void *user) {
    if (!path || !*path || !cb) return false;
    DIR *dir = opendir(path);
    if (!dir) return false;
    bool ok = true;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            if (errno != 0) ok = false;
            break;
        }
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        bool is_dir = false;
        if (e->d_type == DT_DIR) is_dir = true;
        else if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK) {
            struct stat st;
            if (fstatat(dirfd(dir), e->d_name, &st, 0) == 0) is_dir = S_ISDIR(st.st_mode);
        }
        if (!cb(user, e->d_name, is_dir)) break;
    }
    closedir(dir);
    return ok;
}

/* Dynamic libraries */
struct OgLib { void *handle; };

OgLib *og_lib_open(const char *name) {
    if (!name || !*name) return NULL;
    OgLib *lib = og_alloc(sizeof(*lib));
    if (!lib) return NULL;
    lib->handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (!lib->handle) { og_free(lib); return NULL; }
    return lib;
}
void *og_lib_sym(OgLib *lib, const char *name) {
    return lib && name ? dlsym(lib->handle, name) : NULL;
}
void og_lib_close(OgLib *lib) {
    if (!lib) return;
    dlclose(lib->handle);
    og_free(lib);
}

/* UDP */
struct OgSocket {
    int fd;
    uint16_t port;
};

OgSocket *og_udp_open(uint16_t port, bool loopback_only, bool shared) {
    OgSocket *s = og_calloc(1, sizeof(*s));
    if (!s) return NULL;
#ifdef SOCK_CLOEXEC
    s->fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
#else
    s->fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#endif
    if (s->fd < 0) { og_free(s); return NULL; }
    int yes = 1;
    bool ok = fcntl(s->fd, F_SETFD, FD_CLOEXEC) == 0;
    int flags = fcntl(s->fd, F_GETFL);
    ok = ok && flags >= 0 && fcntl(s->fd, F_SETFL, flags | O_NONBLOCK) == 0;
    ok = ok && setsockopt(s->fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes)) == 0;
    if (shared) {
        ok = ok && setsockopt(s->fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == 0;
#ifdef SO_REUSEPORT
        ok = ok && setsockopt(s->fd, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes)) == 0;
#endif
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
#ifdef __APPLE__
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(loopback_only ? INADDR_LOOPBACK : INADDR_ANY);
    ok = ok && bind(s->fd, (struct sockaddr *)&addr, sizeof(addr)) == 0;
    socklen_t len = sizeof(addr);
    ok = ok && getsockname(s->fd, (struct sockaddr *)&addr, &len) == 0;
    if (!ok) {
        close(s->fd);
        og_free(s);
        return NULL;
    }
    s->port = ntohs(addr.sin_port);
    return s;
}

void og_udp_close(OgSocket *s) {
    if (!s) return;
    close(s->fd);
    og_free(s);
}
uint16_t og_udp_port(const OgSocket *s) { return s ? s->port : 0; }

bool og_udp_send(OgSocket *s, OgAddr to, const void *data, size_t len) {
    if (!s || (!data && len) || len > OGP_UDP_MAX) return false;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
#ifdef __APPLE__
    addr.sin_len = sizeof(addr);
#endif
    addr.sin_family = AF_INET;
    addr.sin_port = htons(to.port);
    addr.sin_addr.s_addr = htonl(to.ip);
    const char empty = 0;
    ssize_t n;
    do {
        n = sendto(s->fd, len ? data : (const void *)&empty, len, 0,
                   (struct sockaddr *)&addr, sizeof(addr));
    } while (n < 0 && errno == EINTR);
    return n >= 0 && (size_t)n == len;
}

int og_udp_recv(OgSocket *s, OgAddr *from, void *data, size_t cap) {
    if (!s || (!data && cap)) return -1;
    for (int attempt = 0; attempt < 64; attempt++) {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        struct iovec iov = {data, cap};
        struct msghdr msg;
        memset(&msg, 0, sizeof(msg));
        msg.msg_name = &addr;
        msg.msg_namelen = sizeof(addr);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        ssize_t n = recvmsg(s->fd, &msg, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
            if (errno == EINTR || errno == ECONNREFUSED) continue;
            return -1;
        }
        if ((msg.msg_flags & MSG_TRUNC) || (size_t)n > cap || n == 0) continue;
        if (n > INT_MAX) continue;
        if (from) {
            from->ip = ntohl(addr.sin_addr.s_addr);
            from->port = ntohs(addr.sin_port);
        }
        return (int)n;
    }
    return 0;
}

uint32_t og_local_ip(void) {
    uint32_t result = 0x7f000001u;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd >= 0) {
        (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(9);
        addr.sin_addr.s_addr = htonl(0xc0000201u);
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            socklen_t len = sizeof(addr);
            if (getsockname(fd, (struct sockaddr *)&addr, &len) == 0 && addr.sin_addr.s_addr)
                result = ntohl(addr.sin_addr.s_addr);
        }
        close(fd);
    }
    if (result != 0x7f000001u) return result;

    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) == 0) {
        for (struct ifaddrs *i = list; i; i = i->ifa_next) {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
            if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
            const struct sockaddr_in *a = (const struct sockaddr_in *)(const void *)i->ifa_addr;
            result = ntohl(a->sin_addr.s_addr);
            break;
        }
        freeifaddrs(list);
    }
    return result;
}

uint32_t og_gateway_ip(void) {
    uint32_t result = 0;
#ifdef __APPLE__
    int query[6] = {CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_FLAGS, RTF_GATEWAY};
    size_t len = 0;
    if (sysctl(query, 6, NULL, &len, NULL, 0) != 0 || !len) return 0;
    uint8_t *data = og_alloc(len);
    if (!data) return 0;
    if (sysctl(query, 6, data, &len, NULL, 0) != 0) len = 0;
    struct rt_msghdr h;
    for (size_t at = 0; !result && len - at >= sizeof(h); at += h.rtm_msglen) {
        memcpy(&h, data + at, sizeof(h));
        if (h.rtm_msglen < sizeof(h) || h.rtm_msglen > len - at) break;
        /* Routes of a single interface serve only programs that ask for them. */
        if ((h.rtm_addrs & (RTA_DST | RTA_GATEWAY)) != (RTA_DST | RTA_GATEWAY) ||
            !(h.rtm_flags & RTF_UP) || (h.rtm_flags & RTF_IFSCOPE)) continue;
        uint32_t ip[2] = {0, 0}; /* destination and router */
        size_t p = at + sizeof(h), end = at + h.rtm_msglen;
        bool valid = true;
        for (int i = 0; i < 2 && valid; i++) {
            size_t n = p < end ? data[p] : 0;
            valid = p < end && n <= end - p && (n < 2 || data[p + 1] == AF_INET);
            for (size_t b = 0; valid && b < 4; b++) ip[i] = ip[i] << 8 | (4 + b < n ? data[p + 4 + b] : 0u);
            p += n ? (n + 3) & ~(size_t)3 : 4;
        }
        if (valid && !ip[0]) result = ip[1];
    }
    og_free(data);
#else
    FILE *f = fopen("/proc/net/route", "re");
    if (!f) return 0;
    char line[256];
    unsigned best = UINT_MAX;
    while (fgets(line, sizeof(line), f)) {
        unsigned to, by, flags, metric, mask;
        if (sscanf(line, "%*s %x %x %x %*u %*u %u %x", &to, &by, &flags, &metric, &mask) != 5) continue;
        if (to || mask || (flags & 3) != 3 || metric >= best) continue; /* not up or not a router */
        best = metric;
        result = ntohl(by);
    }
    fclose(f);
#endif
    return result;
}

/* TCP */
struct OgTcp { int fd; };

OgTcp *og_tcp_open(OgAddr to) {
    OgTcp *t = og_calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int flags = t->fd < 0 ? -1 : fcntl(t->fd, F_GETFL);
    bool ok = flags >= 0 && fcntl(t->fd, F_SETFD, FD_CLOEXEC) == 0 &&
              fcntl(t->fd, F_SETFL, flags | O_NONBLOCK) == 0;
#ifdef SO_NOSIGPIPE
    int yes = 1;
    ok = ok && setsockopt(t->fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes)) == 0;
#endif
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(to.port);
    addr.sin_addr.s_addr = htonl(to.ip);
    ok = ok && (connect(t->fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 || errno == EINPROGRESS);
    if (!ok) { og_tcp_close(t); return NULL; }
    return t;
}

void og_tcp_close(OgTcp *t) {
    if (!t) return;
    if (t->fd >= 0) close(t->fd);
    og_free(t);
}

/* What a failed call means: 0 for later, -1 for the end. */
static int tcp_result(OgTcp *t) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
    if (errno != ENOTCONN) return -1;
    int error = 0;
    socklen_t len = sizeof(error);
    return getsockopt(t->fd, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && !error ? 0 : -1;
}

int og_tcp_send(OgTcp *t, const void *data, size_t len) {
    if (!t || !data || !len) return -1;
#ifdef MSG_NOSIGNAL
    ssize_t n = send(t->fd, data, OG_MIN(len, (size_t)INT_MAX), MSG_NOSIGNAL);
#else
    ssize_t n = send(t->fd, data, OG_MIN(len, (size_t)INT_MAX), 0);
#endif
    return n >= 0 ? (int)n : tcp_result(t);
}

int og_tcp_recv(OgTcp *t, void *data, size_t cap) {
    if (!t || !data || !cap) return -1;
    ssize_t n = recv(t->fd, data, OG_MIN(cap, (size_t)INT_MAX), 0);
    return n > 0 ? (int)n : n < 0 ? tcp_result(t) : -1;
}

/* Processes */
static bool make_pipe(int p[2]) {
#ifdef __linux__
    return pipe2(p, O_CLOEXEC) == 0;
#else
    if (pipe(p) != 0) return false;
    if (fcntl(p[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(p[1], F_SETFD, FD_CLOEXEC) < 0) {
        close(p[0]); close(p[1]);
        return false;
    }
    return true;
#endif
}

/* Move a descriptor above stderr so redirecting standard streams cannot close it. */
static bool ensure_high(int *fd) {
    if (*fd > STDERR_FILENO) return true;
    int n = fcntl(*fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (n < 0) return false;
    close(*fd);
    *fd = n;
    return true;
}

/* Resolve PATH before forking so the child only needs execve. */
static char *resolve_executable(const char *executable) {
    if (strchr(executable, '/')) return ogp_strdup(executable);
    const char *path = getenv("PATH");
    if (!path) path = "/usr/bin:/bin";
    size_t elen = strlen(executable);
    for (;;) {
        const char *end = strchr(path, ':');
        size_t n = end ? (size_t)(end - path) : strlen(path);
        if (n > (size_t)INT_MAX || n > SIZE_MAX - elen - 3) return NULL;
        char *candidate = og_alloc(n + elen + 3);
        if (!candidate) return NULL;
        if (n == 0) snprintf(candidate, n + elen + 3, "./%s", executable);
        else snprintf(candidate, n + elen + 3, "%.*s/%s", (int)n, path, executable);
        struct stat st;
        if (stat(candidate, &st) == 0 && S_ISREG(st.st_mode) && access(candidate, X_OK) == 0)
            return candidate;
        og_free(candidate);
        if (!end) return NULL;
        path = end + 1;
    }
}

bool og_spawn(const char *executable, const char *const *args, size_t argc) {
    if (!executable || !*executable || (argc && !args) || argc > 65536) return false;
    char *resolved = resolve_executable(executable);
    if (!resolved) return false;
    char **argv = og_calloc(argc + 2, sizeof(*argv));
    if (!argv) { og_free(resolved); return false; }
    argv[0] = (char *)executable;
    for (size_t i = 0; i < argc; i++) {
        if (!args[i]) { og_free(argv); og_free(resolved); return false; }
        argv[i + 1] = (char *)args[i];
    }
    argv[argc + 1] = NULL;

    int p[2];
    if (!make_pipe(p)) { og_free(argv); og_free(resolved); return false; }
    if (!ensure_high(&p[0]) || !ensure_high(&p[1])) {
        close(p[0]); close(p[1]); og_free(argv); og_free(resolved); return false;
    }
    int nullfd = open_retry("/dev/null", O_RDWR, 0);
    if (nullfd < 0 || !ensure_high(&nullfd)) {
        if (nullfd >= 0) close(nullfd);
        close(p[0]); close(p[1]); og_free(argv); og_free(resolved); return false;
    }

    long maxfd = sysconf(_SC_OPEN_MAX);
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY &&
        rl.rlim_cur < (rlim_t)LONG_MAX)
        maxfd = (long)rl.rlim_cur;
    if (maxfd < 0 || maxfd > 65536) maxfd = 65536;

    pid_t child = fork();
    if (child == 0) {
        /* Only async-signal-safe operations are used between fork and exec. */
        close(p[0]);
        if (setsid() < 0) goto child_fail;
        pid_t grandchild = fork();
        if (grandchild < 0) goto child_fail;
        if (grandchild > 0) _exit(0);

        for (int i = 0; i < 3; i++) {
            if (dup2(nullfd, i) < 0) goto child_fail;
        }
        for (int i = 1; i < NSIG; i++) {
            if (i != SIGKILL && i != SIGSTOP) signal(i, SIG_DFL);
        }
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, NULL);

#if defined(__linux__) && defined(SYS_close_range)
        /* Close descriptors around the error pipe, which itself closes on exec. */
        bool closed = false;
        int first = 3;
        if (p[1] > first) {
            if (syscall(SYS_close_range, (unsigned)first, (unsigned)(p[1] - 1), 0) == 0) closed = true;
        } else closed = true;
        if (closed) {
            if (syscall(SYS_close_range, (unsigned)(p[1] + 1), ~0U, 0) != 0) closed = false;
        }
        if (!closed)
#endif
        {
            for (long fd = 3; fd < maxfd; fd++)
                if (fd != p[1]) close((int)fd);
        }
        fcntl(p[1], F_SETFD, FD_CLOEXEC);
        execve(resolved, argv, environ);
    child_fail: {
        int err = errno;
        ssize_t ignored = write(p[1], &err, sizeof(err));
        (void)ignored;
        _exit(127);
    }
    }

    close(p[1]);
    close(nullfd);
    og_free(argv); og_free(resolved);
    if (child < 0) { close(p[0]); return false; }

    int err = 0;
    size_t got = 0;
    bool read_error = false;
    while (got < sizeof(err)) {
        ssize_t n = read(p[0], (char *)&err + got, sizeof(err) - got);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) read_error = true;
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(p[0]);
    int status;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    return !read_error && got == 0;
}
