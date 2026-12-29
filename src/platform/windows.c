#include "windows_internal.h"
#include <bcrypt.h>
#include <iphlpapi.h>
#include <mswsock.h>
#include <psapi.h>
#include <process.h>
#include <sddl.h>
#include <shlobj.h>
#include <inttypes.h>
#include <time.h>

wchar_t *ogw_wide(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    if (len >= INT_MAX) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, (int)len + 1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = og_alloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, (int)len + 1, w, n) != n) {
        og_free(w);
        return NULL;
    }
    return w;
}

char *ogw_utf8(const wchar_t *s) {
    if (!s) return NULL;
    size_t len = wcslen(s);
    if (len >= INT_MAX) return NULL;
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, (int)len + 1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *out = og_alloc((size_t)n);
    if (!out) return NULL;
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, (int)len + 1, out, n, NULL, NULL) != n) {
        og_free(out);
        return NULL;
    }
    return out;
}

wchar_t *ogw_path(const char *s) {
    if (!s || !*s) return NULL;
    wchar_t *w = ogw_wide(s);
    if (!w) return NULL;
    size_t n = wcslen(w);
    if (n < MAX_PATH - 12 || wcsncmp(w, L"\\\\?\\", 4) == 0 || wcsncmp(w, L"\\\\.\\", 4) == 0)
        return w;
    DWORD need = GetFullPathNameW(w, 0, NULL, NULL);
    if (!need || need > 32760) { og_free(w); return NULL; }
    wchar_t *full = og_alloc(((size_t)need + 1) * sizeof(wchar_t));
    if (!full) { og_free(w); return NULL; }
    DWORD got = GetFullPathNameW(w, need + 1, full, NULL);
    og_free(w);
    if (!got || got > need) { og_free(full); return NULL; }
    wchar_t *ext = og_alloc(((size_t)got + 9) * sizeof(wchar_t));
    if (ext) {
        if (full[0] == L'\\' && full[1] == L'\\') {
            wcscpy(ext, L"\\\\?\\UNC\\");
            wcscat(ext, full + 2);
        } else {
            wcscpy(ext, L"\\\\?\\");
            wcscat(ext, full);
        }
    }
    og_free(full);
    return ext;
}

static bool copy_wide_out(const wchar_t *w, char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    char *s = ogw_utf8(w);
    if (!s) return false;
    bool ok = og_copy(out, cap, s);
    og_free(s);
    return ok;
}

double og_time(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

static uint64_t filetime_u64(FILETIME t) {
    return ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime;
}

static uint64_t filetime_unix(FILETIME t) {
    uint64_t v = filetime_u64(t);
    const uint64_t epoch = 116444736000000000ULL;
    return v >= epoch ? (v - epoch) / 10000000ULL : 0;
}

uint64_t og_unix_time(void) {
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    return filetime_unix(t);
}

void og_sleep_ms(unsigned ms) {
    while (ms == INFINITE) {
        Sleep(INFINITE - 1);
        ms -= INFINITE - 1;
    }
    Sleep((DWORD)ms);
}

bool og_random(void *buf, size_t len) {
    if (!buf) return len == 0;
    uint8_t *p = buf;
    while (len) {
        ULONG n = len > 0x40000000u ? 0x40000000u : (ULONG)len;
        if (BCryptGenRandom(NULL, p, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
            SecureZeroMemory(buf, (size_t)(p - (uint8_t *)buf) + n);
            return false;
        }
        p += n;
        len -= n;
    }
    return true;
}

bool og_data_dir(char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    wchar_t base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, base)))
        return false;
    char *s = ogw_utf8(base);
    if (!s) return false;
    bool ok = og_path(out, cap, s, "opengame");
    og_free(s);
    if (!ok) return false;
    for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
    if (!og_mkdirs(out)) { out[0] = 0; return false; }
    return true;
}

bool og_executable_path(char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    for (DWORD n = 512; n <= 32768; n *= 2) {
        wchar_t *w = og_alloc((size_t)n * sizeof(wchar_t));
        if (!w) return false;
        DWORD got = GetModuleFileNameW(NULL, w, n);
        if (got && got < n) {
            w[got] = 0;
            bool ok = copy_wide_out(w, out, cap);
            og_free(w);
            return ok;
        }
        og_free(w);
        if (!got) return false;
    }
    return false;
}

static void truncate_copy(char *dst, size_t cap, const char *src) {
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
    og_copy(out->os, sizeof(out->os), "Windows");
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (nt) {
        typedef LONG (WINAPI *RtlGetVersionFn)(OSVERSIONINFOW *);
        FARPROC proc = GetProcAddress(nt, "RtlGetVersion");
        RtlGetVersionFn fn = NULL;
        if (proc) memcpy(&fn, &proc, sizeof(fn));
        OSVERSIONINFOW v;
        memset(&v, 0, sizeof(v));
        v.dwOSVersionInfoSize = sizeof(v);
        if (fn && fn(&v) == 0)
            snprintf(out->os, sizeof(out->os), "Windows %lu.%lu.%lu",
                     (unsigned long)v.dwMajorVersion, (unsigned long)v.dwMinorVersion,
                     (unsigned long)v.dwBuildNumber);
    }
    wchar_t cpu[256];
    DWORD bytes = sizeof(cpu) - sizeof(wchar_t);
    memset(cpu, 0, sizeof(cpu));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, NULL, cpu, &bytes) == ERROR_SUCCESS) {
        char *s = ogw_utf8(cpu);
        if (s) {
            const char *p = s;
            while (*p == ' ') p++;
            truncate_copy(out->cpu, sizeof(out->cpu), p);
            size_t n = strlen(out->cpu);
            while (n && out->cpu[n - 1] == ' ') out->cpu[--n] = 0;
            og_free(s);
        }
    }
    if (!out->cpu[0]) og_copy(out->cpu, sizeof(out->cpu), og_platform_name());
    out->logical_cpus = (unsigned)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (!out->logical_cpus) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        out->logical_cpus = (unsigned)si.dwNumberOfProcessors;
    }
    MEMORYSTATUSEX mem;
    memset(&mem, 0, sizeof(mem));
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) out->total_ram = mem.ullTotalPhys;
    PROCESS_MEMORY_COUNTERS pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        out->process_ram = (uint64_t)pmc.WorkingSetSize;
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        out->process_cpu_seconds = (double)(filetime_u64(kernel) + filetime_u64(user)) / 10000000.0;
}

/* Threads */
struct OgThread {
    HANDLE handle;
    void (*fn)(void *);
    void *arg;
};
struct OgMutex { SRWLOCK lock; };

static unsigned __stdcall thread_main(void *arg) {
    OgThread *t = arg;
    t->fn(t->arg);
    return 0;
}

OgThread *og_thread_start(void (*fn)(void *), void *arg) {
    if (!fn) return NULL;
    OgThread *t = og_calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->fn = fn;
    t->arg = arg;
    uintptr_t h = _beginthreadex(NULL, 0, thread_main, t, 0, NULL);
    if (!h) { og_free(t); return NULL; }
    t->handle = (HANDLE)h;
    return t;
}

void og_thread_join(OgThread *t) {
    if (!t) return;
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    og_free(t);
}

void og_thread_urgent(void) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
}

OgMutex *og_mutex_create(void) {
    OgMutex *m = og_alloc(sizeof(*m));
    if (m) InitializeSRWLock(&m->lock);
    return m;
}
void og_mutex_destroy(OgMutex *m) { og_free(m); }
void og_mutex_lock(OgMutex *m) { if (m) AcquireSRWLockExclusive(&m->lock); }
void og_mutex_unlock(OgMutex *m) { if (m) ReleaseSRWLockExclusive(&m->lock); }

/* Files */
#define OGW_SHARE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

struct OgFile {
    HANDLE h;
    bool append;
};

static HANDLE open_handle(const wchar_t *p, DWORD access, DWORD disposition, SECURITY_ATTRIBUTES *sa) {
    return CreateFileW(p, access, OGW_SHARE, sa, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
}

bool og_file_exists(const char *path) {
    wchar_t *p = ogw_path(path);
    if (!p) return false;
    DWORD a = GetFileAttributesW(p);
    og_free(p);
    return a != INVALID_FILE_ATTRIBUTES;
}

static bool attributes(const char *path, WIN32_FILE_ATTRIBUTE_DATA *d) {
    wchar_t *p = ogw_path(path);
    if (!p) return false;
    bool ok = GetFileAttributesExW(p, GetFileExInfoStandard, d) != 0;
    og_free(p);
    return ok;
}

bool og_file_size(const char *path, uint64_t *size) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!size || !attributes(path, &d) || (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    *size = ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
    return true;
}

bool og_file_modified(const char *path, uint64_t *modified) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!modified || !attributes(path, &d)) return false;
    *modified = filetime_unix(d.ftLastWriteTime);
    return true;
}

OgFile *og_file_open(const char *path, const char *mode) {
    if (!path || !mode) return NULL;
    DWORD access, disposition;
    bool append = false;
    if (strcmp(mode, "rb") == 0) { access = GENERIC_READ; disposition = OPEN_EXISTING; }
    else if (strcmp(mode, "wb") == 0) { access = GENERIC_WRITE; disposition = CREATE_ALWAYS; }
    else if (strcmp(mode, "ab") == 0) {
        access = FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
        disposition = OPEN_ALWAYS;
        append = true;
    } else if (strcmp(mode, "r+b") == 0) { access = GENERIC_READ | GENERIC_WRITE; disposition = OPEN_EXISTING; }
    else return NULL;

    OgFile *f = og_alloc(sizeof(*f));
    wchar_t *p = ogw_path(path);
    if (!f || !p) { og_free(f); og_free(p); return NULL; }
    f->h = open_handle(p, access, disposition, NULL);
    f->append = append;
    og_free(p);
    if (f->h == INVALID_HANDLE_VALUE) { og_free(f); return NULL; }
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(f->h) != FILE_TYPE_DISK || !GetFileInformationByHandle(f->h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        CloseHandle(f->h);
        og_free(f);
        return NULL;
    }
    return f;
}

bool og_file_seek(OgFile *f, uint64_t offset) {
    if (!f || offset > INT64_MAX) return false;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)offset;
    return SetFilePointerEx(f->h, li, NULL, FILE_BEGIN) != 0;
}

size_t og_file_fread(OgFile *f, void *data, size_t len) {
    if (!f || (!data && len)) return 0;
    size_t total = 0;
    while (total < len) {
        DWORD chunk = (DWORD)OG_MIN(len - total, (size_t)0x40000000);
        DWORD got = 0;
        if (!ReadFile(f->h, (uint8_t *)data + total, chunk, &got, NULL) || !got) break;
        total += got;
    }
    return total;
}

static bool write_handle(HANDLE h, const void *data, size_t len) {
    if (!data && len) return false;
    size_t total = 0;
    while (total < len) {
        DWORD chunk = (DWORD)OG_MIN(len - total, (size_t)0x40000000);
        DWORD wrote = 0;
        if (!WriteFile(h, (const uint8_t *)data + total, chunk, &wrote, NULL) || !wrote) return false;
        total += wrote;
    }
    return true;
}

bool og_file_fwrite(OgFile *f, const void *data, size_t len) {
    if (!f) return false;
    return write_handle(f->h, data, len);
}

bool og_file_sync(OgFile *f) {
    if (!f) return false;
    return FlushFileBuffers(f->h) != 0;
}

bool og_file_close(OgFile *f) {
    if (!f) return false;
    bool ok = CloseHandle(f->h) != 0;
    og_free(f);
    return ok;
}

/* Build a protected DACL granting access only to the current user. */
static PSECURITY_DESCRIPTOR private_descriptor(void) {
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return NULL;
    DWORD need = 0;
    GetTokenInformation(token, TokenUser, NULL, 0, &need);
    TOKEN_USER *user = need ? og_alloc(need) : NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    if (user && GetTokenInformation(token, TokenUser, user, need, &need)) {
        LPWSTR sid = NULL;
        if (ConvertSidToStringSidW(user->User.Sid, &sid)) {
            wchar_t sddl[256];
            int n = _snwprintf(sddl, OG_ARRAY_LEN(sddl), L"O:%lsD:P(A;;FA;;;%ls)", sid, sid);
            if (n > 0 && (size_t)n < OG_ARRAY_LEN(sddl)) {
                if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL))
                    sd = NULL;
            }
            LocalFree(sid);
        }
    }
    og_free(user);
    CloseHandle(token);
    return sd;
}

bool og_file_write_atomic(const char *path, const void *data, size_t len, bool private_file) {
    if (!path || !*path || (!data && len)) return false;
    size_t cap = strlen(path) + 64;
    char *tmp = og_alloc(cap);
    wchar_t *dest = ogw_path(path);
    if (!tmp || !dest) { og_free(tmp); og_free(dest); return false; }

    PSECURITY_DESCRIPTOR sd = NULL;
    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    if (private_file) {
        sd = private_descriptor();
        if (!sd) { og_free(tmp); og_free(dest); return false; }
        sa.lpSecurityDescriptor = sd;
    }

    HANDLE h = INVALID_HANDLE_VALUE;
    wchar_t *wp = NULL;
    for (int attempt = 0; attempt < 8; attempt++) {
        if (!ogp_temp_path(path, tmp, cap)) break;
        wp = ogw_path(tmp);
        if (!wp) break;
        h = open_handle(wp, GENERIC_WRITE, CREATE_NEW, private_file ? &sa : NULL);
        if (h != INVALID_HANDLE_VALUE) break;
        DWORD err = GetLastError();
        og_free(wp);
        wp = NULL;
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS) break;
    }
    if (sd) LocalFree(sd);

    bool ok = false;
    if (h != INVALID_HANDLE_VALUE) {
        ok = write_handle(h, data, len) && FlushFileBuffers(h);
        if (!CloseHandle(h)) ok = false;
        if (ok) ok = MoveFileExW(wp, dest, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (!ok) DeleteFileW(wp);
    }
    og_free(wp);
    og_free(tmp);
    og_free(dest);
    return ok;
}

bool og_file_remove(const char *path) {
    wchar_t *p = ogw_path(path);
    if (!p) return false;
    DWORD a = GetFileAttributesW(p);
    bool ok = false;
    if (a != INVALID_FILE_ATTRIBUTES) {
        if (a & FILE_ATTRIBUTE_DIRECTORY) ok = RemoveDirectoryW(p) != 0;
        else ok = DeleteFileW(p) != 0;
    }
    og_free(p);
    return ok;
}

bool og_file_rename(const char *from, const char *to) {
    wchar_t *a = ogw_path(from), *b = ogw_path(to);
    bool ok = a && b && MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    og_free(a);
    og_free(b);
    return ok;
}

bool og_file_truncate(const char *path, uint64_t size) {
    if (size > INT64_MAX) return false;
    wchar_t *p = ogw_path(path);
    if (!p) return false;
    HANDLE h = open_handle(p, GENERIC_WRITE, OPEN_EXISTING, NULL);
    og_free(p);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)size;
    bool ok = SetFilePointerEx(h, li, NULL, FILE_BEGIN) && SetEndOfFile(h);
    if (!CloseHandle(h)) ok = false;
    return ok;
}

static bool is_sep(char c) { return c == '/' || c == '\\'; }

static bool make_one_dir(const char *path) {
    wchar_t *p = ogw_path(path);
    if (!p) return false;
    bool ok = CreateDirectoryW(p, NULL) != 0;
    if (!ok) {
        DWORD a = GetFileAttributesW(p);
        ok = a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
    }
    og_free(p);
    return ok;
}

bool og_mkdirs(const char *path) {
    if (!path || !*path) return false;
    char *p = ogp_strdup(path);
    if (!p) return false;
    size_t n = strlen(p);
    size_t start = 0;
    if (n >= 2 && p[1] == ':') start = 2;
    else if (n >= 2 && is_sep(p[0]) && is_sep(p[1])) {
        /* Skip \\server\share. */
        size_t i = 2;
        int parts = 0;
        while (i < n && parts < 2) {
            while (i < n && !is_sep(p[i])) i++;
            parts++;
            if (parts < 2 && i < n) i++;
        }
        start = i;
    }
    bool ok = true;
    for (size_t i = start; i < n && ok; i++) {
        if (is_sep(p[i]) && i > start && !is_sep(p[i - 1])) {
            char saved = p[i];
            p[i] = 0;
            ok = make_one_dir(p);
            p[i] = saved;
        }
    }
    if (ok) {
        while (n > start + 1 && is_sep(p[n - 1])) p[--n] = 0;
        ok = make_one_dir(p);
    }
    og_free(p);
    return ok;
}

bool og_list_dir(const char *path, bool (*cb)(void *user, const char *name, bool is_dir), void *user) {
    if (!path || !*path || !cb) return false;
    size_t n = strlen(path);
    char *pattern = og_alloc(n + 3);
    if (!pattern) return false;
    memcpy(pattern, path, n);
    if (!is_sep(path[n - 1])) pattern[n++] = '\\';
    pattern[n++] = '*';
    pattern[n] = 0;
    wchar_t *wp = ogw_path(pattern);
    og_free(pattern);
    if (!wp) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    og_free(wp);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    for (;;) {
        if (wcscmp(fd.cFileName, L".") != 0 && wcscmp(fd.cFileName, L"..") != 0) {
            char *name = ogw_utf8(fd.cFileName);
            if (!name) { ok = false; break; }
            bool more = cb(user, name, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
            og_free(name);
            if (!more) break;
        }
        if (!FindNextFileW(h, &fd)) {
            if (GetLastError() != ERROR_NO_MORE_FILES) ok = false;
            break;
        }
    }
    FindClose(h);
    return ok;
}

/* Dynamic libraries */
struct OgLib { HMODULE module; };

OgLib *og_lib_open(const char *name) {
    if (!name || !*name) return NULL;
    wchar_t *w = ogw_wide(name);
    if (!w) return NULL;
    OgLib *lib = og_alloc(sizeof(*lib));
    if (!lib) { og_free(w); return NULL; }
    bool absolute = (wcslen(w) >= 3 && w[1] == L':' && (w[2] == L'\\' || w[2] == L'/')) ||
                    (w[0] == L'\\' && w[1] == L'\\');
    DWORD flags = LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    if (absolute) flags |= LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR;
    lib->module = LoadLibraryExW(w, NULL, flags);
    og_free(w);
    if (!lib->module) { og_free(lib); return NULL; }
    return lib;
}

void *og_lib_sym(OgLib *lib, const char *name) {
    if (!lib || !name) return NULL;
    FARPROC p = GetProcAddress(lib->module, name);
    void *out = NULL;
    if (p) memcpy(&out, &p, sizeof(out));
    return out;
}

void og_lib_close(OgLib *lib) {
    if (!lib) return;
    FreeLibrary(lib->module);
    og_free(lib);
}

/* UDP */
struct OgSocket {
    SOCKET fd;
    uint16_t port;
};

static INIT_ONCE winsock_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK winsock_init(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}
static bool winsock_ready(void) {
    return InitOnceExecuteOnce(&winsock_once, winsock_init, NULL, NULL) != 0;
}

OgSocket *og_udp_open(uint16_t port, bool loopback_only, bool shared) {
    if (!winsock_ready()) return NULL;
    OgSocket *s = og_calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->fd = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0,
                       WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (s->fd == INVALID_SOCKET) { og_free(s); return NULL; }
    BOOL yes = TRUE;
    u_long nonblock = 1;
    bool ok = setsockopt(s->fd, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof(yes)) == 0;
    if (shared) ok = ok && setsockopt(s->fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes)) == 0;
    else ok = ok && setsockopt(s->fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&yes, sizeof(yes)) == 0;
    ok = ok && ioctlsocket(s->fd, FIONBIO, &nonblock) == 0;

    /* Ignore ICMP port-unreachable reports caused by departed peers. */
    BOOL report = FALSE;
    DWORD returned = 0;
    WSAIoctl(s->fd, SIO_UDP_CONNRESET, &report, sizeof(report), NULL, 0, &returned, NULL, NULL);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(loopback_only ? INADDR_LOOPBACK : INADDR_ANY);
    ok = ok && bind(s->fd, (struct sockaddr *)&addr, sizeof(addr)) == 0;
    int alen = sizeof(addr);
    ok = ok && getsockname(s->fd, (struct sockaddr *)&addr, &alen) == 0;
    if (!ok) {
        closesocket(s->fd);
        og_free(s);
        return NULL;
    }
    s->port = ntohs(addr.sin_port);
    return s;
}

void og_udp_close(OgSocket *s) {
    if (!s) return;
    closesocket(s->fd);
    og_free(s);
}

uint16_t og_udp_port(const OgSocket *s) { return s ? s->port : 0; }

bool og_udp_send(OgSocket *s, OgAddr to, const void *data, size_t len) {
    if (!s || (!data && len) || len > OGP_UDP_MAX) return false;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(to.port);
    addr.sin_addr.s_addr = htonl(to.ip);
    const char empty = 0;
    int n = sendto(s->fd, len ? (const char *)data : &empty, (int)len, 0,
                   (struct sockaddr *)&addr, sizeof(addr));
    return n >= 0 && (size_t)n == len;
}

int og_udp_recv(OgSocket *s, OgAddr *from, void *data, size_t cap) {
    if (!s || (!data && cap)) return -1;
    char dummy;
    for (int attempt = 0; attempt < 64; attempt++) {
        struct sockaddr_in addr;
        int alen = sizeof(addr);
        memset(&addr, 0, sizeof(addr));
        int n = recvfrom(s->fd, cap ? (char *)data : &dummy,
                         (int)OG_MIN(cap, (size_t)65536), 0, (struct sockaddr *)&addr, &alen);
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK) return 0;
            if (err == WSAEMSGSIZE || err == WSAECONNRESET || err == WSAEINTR || err == WSAENETRESET)
                continue;
            return -1;
        }
        if (n == 0) continue;
        if (from) {
            from->ip = ntohl(addr.sin_addr.s_addr);
            from->port = ntohs(addr.sin_port);
        }
        return n;
    }
    return 0;
}

uint32_t og_local_ip(void) {
    if (!winsock_ready()) return 0x7f000001u;
    uint32_t result = 0x7f000001u;
    SOCKET fd = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, WSA_FLAG_NO_HANDLE_INHERIT);
    if (fd == INVALID_SOCKET) return result;
    /* Connecting a UDP socket selects a route without sending a packet. */
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9);
    addr.sin_addr.s_addr = htonl(0xc0000201u); /* 192.0.2.1, documentation address */
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
        int len = sizeof(addr);
        if (getsockname(fd, (struct sockaddr *)&addr, &len) == 0 && addr.sin_addr.s_addr != 0)
            result = ntohl(addr.sin_addr.s_addr);
    }
    closesocket(fd);
    return result;
}

uint32_t og_gateway_ip(void) {
    MIB_IPFORWARDROW route;
    if (GetBestRoute(htonl(0xc0000201u), 0, &route) != NO_ERROR) return 0; /* 192.0.2.1, see above */
    uint32_t ip = ntohl(route.dwForwardNextHop);
    return ip == og_local_ip() ? 0 : ip;
}

/* TCP */
struct OgTcp { SOCKET fd; };

OgTcp *og_tcp_open(OgAddr to) {
    if (!winsock_ready()) return NULL;
    OgTcp *t = og_calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->fd = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0,
                       WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    u_long nonblock = 1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(to.port);
    addr.sin_addr.s_addr = htonl(to.ip);
    if (t->fd == INVALID_SOCKET || ioctlsocket(t->fd, FIONBIO, &nonblock) != 0 ||
        (connect(t->fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 && WSAGetLastError() != WSAEWOULDBLOCK)) {
        og_tcp_close(t);
        return NULL;
    }
    return t;
}

void og_tcp_close(OgTcp *t) {
    if (!t) return;
    if (t->fd != INVALID_SOCKET) closesocket(t->fd);
    og_free(t);
}

/* What a failed call means: 0 for later, -1 for the end. */
static int tcp_result(OgTcp *t) {
    int error = WSAGetLastError(), len = sizeof(error);
    if (error == WSAEWOULDBLOCK || error == WSAEINTR) return 0;
    if (error != WSAENOTCONN) return -1;
    return getsockopt(t->fd, SOL_SOCKET, SO_ERROR, (char *)&error, &len) == 0 && !error ? 0 : -1;
}

int og_tcp_send(OgTcp *t, const void *data, size_t len) {
    if (!t || !data || !len) return -1;
    int n = send(t->fd, (const char *)data, (int)OG_MIN(len, (size_t)INT_MAX), 0);
    return n >= 0 ? n : tcp_result(t);
}

int og_tcp_recv(OgTcp *t, void *data, size_t cap) {
    if (!t || !data || !cap) return -1;
    int n = recv(t->fd, (char *)data, (int)OG_MIN(cap, (size_t)INT_MAX), 0);
    return n > 0 ? n : n < 0 ? tcp_result(t) : -1;
}

/* Processes */
static size_t quote_arg(wchar_t *out, size_t pos, const wchar_t *arg) {
    bool quote = !*arg || wcspbrk(arg, L" \t\n\v\"") != NULL;
    if (!quote) {
        size_t n = wcslen(arg);
        if (out) memcpy(out + pos, arg, n * sizeof(wchar_t));
        return pos + n;
    }
    if (out) out[pos] = L'"';
    pos++;
    size_t slashes = 0;
    for (const wchar_t *p = arg; *p; p++) {
        if (*p == L'\\') { slashes++; continue; }
        size_t count = *p == L'"' ? slashes * 2 + 1 : slashes;
        for (size_t i = 0; i < count; i++, pos++) if (out) out[pos] = L'\\';
        slashes = 0;
        if (out) out[pos] = *p;
        pos++;
    }
    for (size_t i = 0; i < slashes * 2; i++, pos++) if (out) out[pos] = L'\\';
    if (out) out[pos] = L'"';
    return pos + 1;
}

bool og_spawn(const char *executable, const char *const *args, size_t argc) {
    if (!executable || !*executable || (argc && !args) || argc > 32767) return false;
    wchar_t **argv = og_calloc(argc + 1, sizeof(*argv));
    if (!argv) return false;
    bool ok = true;
    argv[0] = ogw_wide(executable);
    if (!argv[0]) ok = false;
    for (size_t i = 0; i < argc && ok; i++) {
        argv[i + 1] = args[i] ? ogw_wide(args[i]) : NULL;
        if (!argv[i + 1]) ok = false;
    }
    wchar_t *cmd = NULL;
    if (ok) {
        size_t n = wcslen(argv[0]);
        /* Batch files are executed by the command interpreter; refuse them. */
        if (n >= 4 && (_wcsicmp(argv[0] + n - 4, L".bat") == 0 || _wcsicmp(argv[0] + n - 4, L".cmd") == 0))
            ok = false;
        size_t total = 1;
        for (size_t i = 0; i <= argc && ok; i++) {
            size_t len = wcslen(argv[i]);
            if (len > 32766) { ok = false; break; }
            total += quote_arg(NULL, 0, argv[i]) + 1;
            if (total > 32767) ok = false;
        }
        if (ok) {
            cmd = og_alloc(total * sizeof(wchar_t));
            if (!cmd) ok = false;
        }
        if (ok) {
            size_t pos = 0;
            for (size_t i = 0; i <= argc; i++) {
                if (i) cmd[pos++] = L' ';
                pos = quote_arg(cmd, pos, argv[i]);
            }
            cmd[pos] = 0;
            STARTUPINFOW si;
            PROCESS_INFORMATION pi;
            memset(&si, 0, sizeof(si));
            memset(&pi, 0, sizeof(pi));
            si.cb = sizeof(si);
            ok = CreateProcessW(argv[0], cmd, NULL, NULL, FALSE,
                                DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT,
                                NULL, NULL, &si, &pi) != 0;
            if (ok) {
                /* The player opened this process. Pass on its right to bring a
                 * window to the front, or the new one may open behind others. */
                AllowSetForegroundWindow(pi.dwProcessId);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
    }
    og_free(cmd);
    for (size_t i = 0; i <= argc; i++) og_free(argv[i]);
    og_free(argv);
    return ok;
}
