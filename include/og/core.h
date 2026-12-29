#ifndef OG_CORE_H
#define OG_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <limits.h>

#ifndef OG_VERSION
#define OG_VERSION "0.2.0"
#endif
/* Protocol 2 is the legacy city protocol. Protocol 3 adds network identity and
 * release verification. Protocol 4 adds coordinated upgrades and policy gossip.
 * Protocol 5 adds civilization state. Protocol 6 adds hand building, crafting
 * and blueprint actions. */
#define OG_PROTOCOL_LEGACY 2
#define OG_PROTOCOL_NETWORK 3
#define OG_PROTOCOL_UPGRADE 4
#define OG_PROTOCOL_CIV 5
#define OG_PROTOCOL_BUILDING 6
#define OG_PROTOCOL_MIN OG_PROTOCOL_LEGACY
#define OG_PROTOCOL_MAX OG_PROTOCOL_BUILDING
#define OG_CONTENT_MIN 2
#define OG_CONTENT_VERSION 2
/* Default save format written to disk. Newer extensible formats can be read. */
#define OG_SAVE_VERSION 3
#define OG_SAVE_EXTENDED 4
#define OG_SAVE_READ_MAX OG_SAVE_EXTENDED
#define OG_SECURITY_LEVEL 2
#define OG_MIN_SECURITY_LEVEL 1

#ifndef OG_NETWORK_NAME
#define OG_NETWORK_NAME "opengame"
#endif
#ifndef OG_UPDATE_URL
#define OG_UPDATE_URL ""
#endif

#define OG_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
/* These use their arguments more than once, so an argument must not change anything. */
#define OG_MIN(a, b) ((a) < (b) ? (a) : (b))
#define OG_MAX(a, b) ((a) > (b) ? (a) : (b))
#define OG_CLAMP(a, lo, hi) OG_MIN(OG_MAX((a), (lo)), (hi))

typedef struct {
    size_t current, peak, limit;
    uint64_t allocations, frees, failures;
} OgMemStats;

void *og_alloc(size_t size);
void *og_calloc(size_t count, size_t size);
void *og_realloc(void *ptr, size_t size);
void og_free(void *ptr);
void og_mem_limit(size_t bytes);
OgMemStats og_mem_stats(void);

typedef struct {
    uint8_t *data;
    size_t size, used;
} OgArena;
bool og_arena_init(OgArena *a, size_t size);
void *og_arena_alloc(OgArena *a, size_t size, size_t align);
void og_arena_reset(OgArena *a);
void og_arena_free(OgArena *a);

/* Growable writer bounded by max. On failure, ok remains false. */
typedef struct {
    uint8_t *data;
    size_t len, cap, max;
    bool ok;
} OgWriter;
void og_writer_init(OgWriter *w, size_t max);
void og_writer_free(OgWriter *w);
void og_writer_reset(OgWriter *w);
void og_put(OgWriter *w, const void *data, size_t len);
void og_put_u8(OgWriter *w, uint8_t v);
void og_put_u16(OgWriter *w, uint16_t v);
void og_put_u32(OgWriter *w, uint32_t v);
void og_put_u64(OgWriter *w, uint64_t v);
void og_put_i32(OgWriter *w, int32_t v);
void og_put_f32(OgWriter *w, float v);
void og_put_f64(OgWriter *w, double v);
void og_put_str(OgWriter *w, const char *s);

typedef struct {
    const uint8_t *data;
    size_t len, pos;
    bool ok;
} OgReader;
OgReader og_reader(const void *data, size_t len);
void og_get(OgReader *r, void *out, size_t len);
uint8_t og_get_u8(OgReader *r);
uint16_t og_get_u16(OgReader *r);
uint32_t og_get_u32(OgReader *r);
uint64_t og_get_u64(OgReader *r);
int32_t og_get_i32(OgReader *r);
float og_get_f32(OgReader *r);
double og_get_f64(OgReader *r);
void og_get_str(OgReader *r, char *out, size_t cap);
bool og_reader_done(const OgReader *r);

bool og_copy(char *dst, size_t cap, const char *src);
bool og_path(char *dst, size_t cap, const char *dir, const char *name);
bool og_text_valid(const char *s, size_t cap, bool allow_empty);
void og_hex_encode(const uint8_t *in, size_t len, char *out);
bool og_hex_decode(const char *in, uint8_t *out, size_t len);
int32_t og_floor_div(int32_t a, int32_t b);
int32_t og_floor_mod(int32_t a, int32_t b);
uint64_t og_mix64(uint64_t x);

/* Simple bounded byte-oriented compression. Returns allocated data. */
bool og_compress(const uint8_t *in, size_t len, uint8_t **out, size_t *out_len);
bool og_decompress(const uint8_t *in, size_t len, size_t expected, uint8_t **out);

#endif
