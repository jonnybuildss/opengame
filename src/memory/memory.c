#include "og/platform.h"

typedef union {
    size_t size;
    long double align_float;
    long long align_int;
    void *align_ptr;
    void (*align_fn)(void);
#if defined(_MSC_VER)
    __declspec(align(16)) unsigned char alignment[16];
#else
    _Alignas(16) unsigned char alignment[16];
#endif
} Header;

static OgAtomic64 current, peak, allocations, frees, failures;
static OgAtomic64 limit = {512LL * 1024 * 1024};

static bool reserve(size_t size) {
    int64_t lim = og_atomic64_load(&limit);
    if (size > (size_t)INT64_MAX - sizeof(Header)) {
        og_atomic64_add(&failures, 1);
        return false;
    }
    int64_t need = (int64_t)(size + sizeof(Header));
    for (;;) {
        int64_t cur = og_atomic64_load(&current);
        if (cur > INT64_MAX - need || (lim > 0 && (cur > lim || need > lim - cur))) {
            og_atomic64_add(&failures, 1);
            return false;
        }
        int64_t next = cur + need;
        if (og_atomic64_cas(&current, cur, next)) {
            for (;;) {
                int64_t p = og_atomic64_load(&peak);
                if (p >= next || og_atomic64_cas(&peak, p, next)) break;
            }
            return true;
        }
    }
}

void *og_alloc(size_t size) {
    if (!reserve(size)) return NULL;
    Header *h = (Header *)malloc(sizeof(Header) + (size ? size : 1));
    if (!h) {
        og_atomic64_add(&current, -(int64_t)(size + sizeof(Header)));
        og_atomic64_add(&failures, 1);
        return NULL;
    }
    h->size = size;
    og_atomic64_add(&allocations, 1);
    return h + 1;
}

void *og_calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        og_atomic64_add(&failures, 1);
        return NULL;
    }
    void *p = og_alloc(count * size);
    if (p) memset(p, 0, count * size);
    return p;
}

void og_free(void *ptr) {
    if (!ptr) return;
    Header *h = (Header *)ptr - 1;
    og_atomic64_add(&current, -(int64_t)(h->size + sizeof(Header)));
    og_atomic64_add(&frees, 1);
    free(h);
}

void *og_realloc(void *ptr, size_t size) {
    if (!ptr) return og_alloc(size);
    Header *h = (Header *)ptr - 1;
    size_t old = h->size;
    if (size == old) return ptr;
    if (size <= old) {
        h->size = size;
        og_atomic64_add(&current, -(int64_t)(old - size));
        return ptr;
    }
    void *p = og_alloc(size);
    if (!p) return NULL;
    memcpy(p, ptr, old);
    og_free(ptr);
    return p;
}

void og_mem_limit(size_t bytes) {
    int64_t v = bytes > (size_t)INT64_MAX ? INT64_MAX : (int64_t)bytes;
    for (;;) {
        int64_t old = og_atomic64_load(&limit);
        if (og_atomic64_cas(&limit, old, v)) break;
    }
}

OgMemStats og_mem_stats(void) {
    OgMemStats s;
    s.current = (size_t)og_atomic64_load(&current);
    s.peak = (size_t)og_atomic64_load(&peak);
    s.limit = (size_t)og_atomic64_load(&limit);
    s.allocations = (uint64_t)og_atomic64_load(&allocations);
    s.frees = (uint64_t)og_atomic64_load(&frees);
    s.failures = (uint64_t)og_atomic64_load(&failures);
    return s;
}

bool og_arena_init(OgArena *a, size_t size) {
    a->data = (uint8_t *)og_alloc(size);
    a->size = a->data ? size : 0;
    a->used = 0;
    return a->data != NULL;
}

void *og_arena_alloc(OgArena *a, size_t size, size_t align) {
    if (!a->data || align == 0 || (align & (align - 1)) != 0) return NULL;
    uintptr_t base = (uintptr_t)a->data;
    size_t mis = (size_t)((base + a->used) & (align - 1));
    size_t pad = mis ? align - mis : 0;
    if (pad > a->size - a->used) return NULL;
    size_t start = a->used + pad;
    if (size > a->size - start) return NULL;
    a->used = start + size;
    return a->data + start;
}

void og_arena_reset(OgArena *a) { a->used = 0; }
void og_arena_free(OgArena *a) {
    og_free(a->data);
    memset(a, 0, sizeof(*a));
}
