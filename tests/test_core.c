#include "og/world.h"
#include "og/physics.h"
#include "og/platform.h"

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static void test_serialization(void) {
    OgWriter w;
    og_writer_init(&w, 64);
    og_put_u8(&w, 7);
    og_put_u16(&w, 0x1234);
    og_put_u32(&w, 0x89abcdef);
    og_put_u64(&w, UINT64_C(0x0123456789abcdef));
    og_put_i32(&w, -123);
    og_put_f64(&w, -42.25);
    og_put_str(&w, "hello");
    CHECK(w.ok && w.cap <= 64);
    CHECK(w.data[1] == 0x34 && w.data[2] == 0x12);
    OgReader r = og_reader(w.data, w.len);
    char s[8];
    CHECK(og_get_u8(&r) == 7);
    CHECK(og_get_u16(&r) == 0x1234);
    CHECK(og_get_u32(&r) == 0x89abcdef);
    CHECK(og_get_u64(&r) == UINT64_C(0x0123456789abcdef));
    CHECK(og_get_i32(&r) == -123);
    CHECK(og_get_f64(&r) == -42.25);
    og_get_str(&r, s, sizeof(s));
    CHECK(strcmp(s, "hello") == 0 && og_reader_done(&r));
    (void)og_get_u8(&r);
    CHECK(!r.ok);
    uint8_t big[65] = {0};
    og_put(&w, big, sizeof(big));
    CHECK(!w.ok);
    og_writer_free(&w);

    uint8_t nan[4] = {0, 0, 0xc0, 0x7f};
    r = og_reader(nan, sizeof(nan));
    (void)og_get_f32(&r);
    CHECK(!r.ok);

    char path[8];
    CHECK(og_path(path, sizeof(path), "ab", "cd") && strcmp(path, "ab/cd") == 0);
    CHECK(og_path(path, sizeof(path), "ab/", "cd") && strcmp(path, "ab/cd") == 0);
    CHECK(!og_path(path, 5, "ab", "cd") && path[0] == 0);
    CHECK(!og_path(path, 0, "ab", "cd"));
    CHECK(!og_path(NULL, 8, "ab", "cd"));
}

static void test_compression(void) {
    uint8_t input[4096];
    for (size_t i = 0; i < sizeof(input); i++) input[i] = (uint8_t)((i / 7) % 13);
    for (size_t n = 0; n <= sizeof(input); n = n ? n * 2 : 1) {
        uint8_t *c = NULL, *d = NULL;
        size_t clen = 0;
        CHECK(og_compress(input, n, &c, &clen));
        if (c) {
            CHECK(og_decompress(c, clen, n, &d));
            if (d) CHECK(memcmp(input, d, n) == 0);
            if (n == sizeof(input)) CHECK(clen < n / 2);
        }
        og_free(c);
        og_free(d);
    }
    uint8_t bad[] = {1, 1, 0, 3};
    uint8_t *out = NULL;
    CHECK(!og_decompress(bad, sizeof(bad), 6, &out));
    CHECK(out == NULL);

    uint8_t *c = NULL, *d = NULL;
    size_t clen = 0;
    CHECK(!og_compress(NULL, 4, &c, &clen));
    CHECK(!og_decompress(NULL, 4, 4, &d));
    CHECK(!og_decompress(bad, 0, 4, &d));
    CHECK(og_decompress(NULL, 0, 0, &d) && d != NULL);
    og_free(d);
    d = NULL;

    /* RLE (distance 1), overlapping (distance 3), non-overlapping, and noisy inputs. */
    uint8_t rle[1024], overlap[1025], noisy[515];
    memset(rle, 'A', sizeof(rle));
    for (size_t i = 0; i < sizeof(overlap); i++) overlap[i] = (uint8_t)("abc"[i % 3]);
    uint64_t x = 1;
    for (size_t i = 0; i < sizeof(noisy); i++) { x = og_mix64(x); noisy[i] = (uint8_t)x; }
    const uint8_t *cases[] = {rle, overlap, noisy};
    const size_t lens[] = {sizeof(rle), sizeof(overlap), sizeof(noisy)};
    for (size_t k = 0; k < 3; k++) {
        CHECK(og_compress(cases[k], lens[k], &c, &clen));
        if (c) {
            CHECK(og_decompress(c, clen, lens[k], &d));
            if (d) CHECK(memcmp(cases[k], d, lens[k]) == 0);
            if (k < 2) CHECK(clen < lens[k] / 8);
        }
        og_free(c);
        og_free(d);
        c = d = NULL;
    }
}

static void test_world(void) {
    OgIdentity id;
    uint8_t seed[32] = {1, 2, 3};
    CHECK(og_identity_from_seed(&id, seed, "Tester"));
    uint8_t sig[64];
    og_sign(&id, "test", "message", 7, sig);
    CHECK(og_verify(id.public_key, "test", "message", 7, sig));
    CHECK(!og_verify(id.public_key, "other", "message", 7, sig));
    CHECK(!og_verify(id.public_key, "test", "Message", 7, sig));
    CHECK(!og_verify(id.public_key, NULL, "message", 7, sig));
    CHECK(!og_verify(id.public_key, "test", NULL, 7, sig));

    OgWorld w, copy;
    CHECK(og_world_init(&w, "Test world", 12345, &id));
    CHECK(og_world_alloc(&copy));

    OgTerrain a, b, c;
    og_generate_terrain(&a, w.seed, -3, 7);
    og_generate_terrain(&b, w.seed, -3, 7);
    og_generate_terrain(&c, w.seed + 1, -3, 7);
    uint8_t ha[32], hb[32], hc[32];
    og_terrain_hash(&a, ha);
    og_terrain_hash(&b, hb);
    og_terrain_hash(&c, hc);
    CHECK(memcmp(ha, hb, 32) == 0);
    CHECK(memcmp(ha, hc, 32) != 0);

    OgTerrain left, right;
    og_generate_terrain(&left, w.seed, -1, 0);
    og_generate_terrain(&right, w.seed, 0, 0);
    for (int z = 0; z <= 16; z++)
        CHECK(left.heights[z * 17 + 16] == right.heights[z * 17]);

    OgWriter tw;
    og_writer_init(&tw, 8192);
    CHECK(og_terrain_encode(&a, &tw));
    OgReader tr = og_reader(tw.data, tw.len);
    CHECK(og_terrain_decode(&b, &tr) && og_reader_done(&tr));
    og_writer_free(&tw);

    CHECK(og_floor_div(-1, 16) == -1);
    CHECK(og_floor_mod(-1, 16) == 15);
    CHECK(og_chunk_of(-0.1) == -1);

    OgEdit e = {2, 8, 2, 0, OG_EDIT_BLOCK, OG_MAT_BRICK, 0};
    CHECK(og_world_set_edit(&w, &e));
    CHECK(og_world_solid(&w, 2, 8, 2));
    OgWriter ww;
    og_writer_init(&ww, 1024 * 1024);
    CHECK(og_world_encode(&w, &ww));
    CHECK(og_world_decode(&copy, ww.data, ww.len));
    CHECK(copy.edit_count == 1 && og_world_solid(&copy, 2, 8, 2));
    CHECK(!og_world_decode(&copy, ww.data, ww.len - 1));
    CHECK(copy.edit_count == 1);

    OgBody body;
    OgVec3 p = og_world_spawn(&w);
    p.y += 5;
    og_body_init(&body, p);
    for (int i = 0; i < 180; i++) og_body_step(&w, &body, 0, 0, false, 1.0 / 60.0);
    CHECK(body.grounded);
    CHECK(fabs(body.position.y - og_world_height(&w, p.x, p.z)) < .01);
    double ground = body.position.y;
    og_body_step(&w, &body, 0, 0, true, 1.0 / 60.0);
    CHECK(body.position.y > ground);

    OgVec3 origin = {2.5, 8.5, -1};
    OgVec3 dir = {0, 0, 1};
    OgHit hit = og_world_raycast(&w, origin, dir, 10);
    CHECK(hit.hit && hit.kind == OG_EDIT_BLOCK && hit.x == 2 && hit.z == 2);
    CHECK(hit.nz == -1);

    og_writer_free(&ww);
    og_world_free(&w);
    og_world_free(&copy);
    og_wipe(&id, sizeof(id));
}

static void test_memory(void) {
    OgArena a;
    CHECK(og_arena_init(&a, 128));
    void *p = og_arena_alloc(&a, 16, 16);
    CHECK(p && ((uintptr_t)p % 16) == 0);
    CHECK(og_arena_alloc(&a, 256, 8) == NULL);
    og_arena_reset(&a);
    CHECK(a.used == 0);
    og_arena_free(&a);
    CHECK(og_calloc(SIZE_MAX, 2) == NULL);

    /* Ensure cur + size + sizeof(Header) cannot overflow int64_t and bypass limit. */
    void *hold = og_alloc(64);
    CHECK(hold != NULL && ((uintptr_t)hold & 15) == 0);
    OgMemStats before = og_mem_stats();
    CHECK(og_alloc((size_t)INT64_MAX - 16) == NULL);
    CHECK(og_alloc((size_t)INT64_MAX - 32) == NULL);
    OgMemStats after = og_mem_stats();
    CHECK(after.current == before.current && after.failures == before.failures + 2);
    og_free(hold);
}

int main(void) {
    test_serialization();
    test_compression();
    test_world();
    test_memory();
    OgMemStats m = og_mem_stats();
    CHECK(m.current == 0);
    if (failures) {
        fprintf(stderr, "%d core checks failed\n", failures);
        return 1;
    }
    puts("Core tests passed");
    return 0;
}
