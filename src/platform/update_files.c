#include "../updates/internal.h"

/* Small filesystem operations not exposed by the platform interface. */
#ifdef _WIN32
#include <windows.h>

static bool wide(const char *s, wchar_t *out, int cap) {
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, cap) > 0;
}

bool up_is_link(const char *path) {
    wchar_t w[UP_PATH];
    if (!wide(path, w, UP_PATH)) return true;
    DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES) {
        DWORD e = GetLastError();
        return e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND;
    }
    return (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool up_exists(const char *path) {
    wchar_t w[UP_PATH];
    return wide(path, w, UP_PATH) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

bool up_set_mode(const char *path, bool executable) {
    (void)executable;
    return !up_is_link(path);
}

static bool remove_dir(const char *path) {
    wchar_t w[UP_PATH];
    return wide(path, w, UP_PATH) && RemoveDirectoryW(w);
}

struct UpLock { HANDLE h; };

UpLock *up_lock(const char *root) {
    char path[UP_PATH];
    wchar_t w[UP_PATH];
    if (!up_join(path, sizeof(path), root, "update.lock") || up_is_link(path) ||
        !wide(path, w, UP_PATH)) return NULL;
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    UpLock *l = og_alloc(sizeof(*l));
    if (!l) {
        CloseHandle(h);
        return NULL;
    }
    l->h = h;
    return l;
}

void up_unlock(UpLock *lock) {
    if (lock) {
        CloseHandle(lock->h);
        og_free(lock);
    }
}
#else
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

bool up_is_link(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return errno != ENOENT && errno != ENOTDIR;
    return S_ISLNK(st.st_mode) || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode));
}

bool up_exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

bool up_set_mode(const char *path, bool executable) {
    if (up_is_link(path)) return false;
    return chmod(path, executable ? 0755 : 0644) == 0;
}

static bool remove_dir(const char *path) {
    return rmdir(path) == 0;
}

struct UpLock { int fd; };

UpLock *up_lock(const char *root) {
    char path[UP_PATH];
    if (!up_join(path, sizeof(path), root, "update.lock") || up_is_link(path)) return NULL;
    int fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return NULL;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return NULL;
    }
    UpLock *l = og_alloc(sizeof(*l));
    if (!l) {
        close(fd);
        return NULL;
    }
    l->fd = fd;
    return l;
}

void up_unlock(UpLock *lock) {
    if (lock) {
        flock(lock->fd, LOCK_UN);
        close(lock->fd);
        og_free(lock);
    }
}
#endif

bool up_safe_tree(const char *root, const char *relative) {
    char path[UP_PATH];
    if (!root || !relative || up_is_link(root)) return false;
    if (!relative[0]) return true;
    if (!up_join(path, sizeof(path), root, relative)) return false;
    size_t start = strlen(root);
    for (size_t i = start + 1; path[i]; i++) {
        if (path[i] == '/') {
            path[i] = 0;
            bool bad = up_is_link(path);
            path[i] = '/';
            if (bad) return false;
        }
    }
    return !up_is_link(path);
}

bool up_parent_mkdir(const char *path) {
    char dir[UP_PATH];
    if (!og_copy(dir, sizeof(dir), path)) return false;
    char *slash = strrchr(dir, '/');
    if (!slash) return true;
    if (slash == dir) slash[1] = 0;
    else *slash = 0;
    return og_mkdirs(dir);
}

bool up_read(const char *path, uint8_t **data, size_t *len, size_t max) {
    *data = NULL;
    *len = 0;
    if (up_is_link(path)) return false;
    return og_file_read(path, data, len, max);
}

bool up_remove(const char *path) {
    if (!up_exists(path)) return !up_is_link(path);
    if (up_is_link(path)) return false;
    return og_file_remove(path);
}

typedef struct {
    char name[256];
    bool dir;
} Entry;

typedef struct {
    Entry *items;
    size_t count, cap;
    bool failed;
} Entries;

static bool collect(void *user, const char *name, bool is_dir) {
    Entries *e = user;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return true;
    if (strchr(name, '/') || strchr(name, '\\') || e->count >= 4096) {
        e->failed = true;
        return false;
    }
    if (e->count == e->cap) {
        size_t cap = e->cap ? e->cap * 2 : 16;
        Entry *p = og_realloc(e->items, cap * sizeof(*p));
        if (!p) {
            e->failed = true;
            return false;
        }
        e->items = p;
        e->cap = cap;
    }
    if (!og_copy(e->items[e->count].name, sizeof(e->items[e->count].name), name)) {
        e->failed = true;
        return false;
    }
    e->items[e->count++].dir = is_dir;
    return true;
}

static bool remove_tree(const char *path, unsigned depth) {
    if (depth > 16 || up_is_link(path)) return false;
    if (!up_exists(path)) return true;
    Entries e = {0};
    if (!og_list_dir(path, collect, &e) || e.failed) {
        up_free(e.items);
        return false;
    }
    bool ok = true;
    for (size_t i = 0; i < e.count; i++) {
        char child[UP_PATH];
        if (!up_join(child, sizeof(child), path, e.items[i].name) || up_is_link(child)) {
            ok = false;
            continue;
        }
        bool removed = e.items[i].dir ? remove_tree(child, depth + 1) : up_remove(child);
        if (!removed) ok = false;
    }
    up_free(e.items);
    return ok && remove_dir(path);
}

bool up_remove_tree(const char *path) {
    return remove_tree(path, 0);
}