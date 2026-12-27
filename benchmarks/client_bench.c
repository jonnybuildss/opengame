#include "og/client.h"

/* Benchmarks use a temporary local session and never invent measurements. */
static int compare_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void report(const char *name, double *values, int count) {
    double sum = 0;
    for (int i = 0; i < count; i++) sum += values[i];
    qsort(values, (size_t)count, sizeof(double), compare_double);
    printf("%s: iterations=%d mean_ms=%.4f median_ms=%.4f p95_ms=%.4f min_ms=%.4f max_ms=%.4f\n",
           name, count, sum/count, values[count/2], values[(count*95)/100 < count ? (count*95)/100 : count-1],
           values[0], values[count-1]);
}

int main(int argc, char **argv) {
    int iterations = 60;
    if (argc == 3 && !strcmp(argv[1], "--iterations")) {
        long long n;
        if (!cl_parse_int(argv[2], 1, 10000, &n)) {
            fprintf(stderr, "Invalid iteration count\n");
            return 2;
        }
        iterations = (int)n;
    } else if (argc != 1) {
        fprintf(stderr, "Usage: og_client_bench [--iterations N]\n");
        return 2;
    }
    OgHardware hw;
    memset(&hw, 0, sizeof(hw));
    og_hardware(&hw);
    printf("OpenGame %s client benchmark\n", OG_VERSION);
    printf("platform=%s\nos=%s\ncpu=%s\nlogical_cpus=%u\ntotal_ram_bytes=%llu\n",
           og_platform_name(), hw.os, hw.cpu, hw.logical_cpus, (unsigned long long)hw.total_ram);
#if defined(__clang__)
    printf("compiler=clang %s\n", __clang_version__);
#elif defined(__GNUC__)
    printf("compiler=gcc %s\n", __VERSION__);
#elif defined(_MSC_VER)
    printf("compiler=msvc %d\n", _MSC_VER);
#else
    printf("compiler=unknown\n");
#endif
    printf("renderer=software\nwidth=1280\nheight=720\nresolution=75\nrender_distance=4\nseed=42\n");

    OgIdentity id;
    memset(&id, 0, sizeof(id));
    uint8_t seed[32] = {1,2,3,4,5,6,7,8};
    OgWorld *w = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    ClAssets *assets = (ClAssets *)og_calloc(1, sizeof(ClAssets));
    ClStream stream = {0};
    ClRenderer renderer = {0};
    double *times = (double *)og_calloc((size_t)iterations, sizeof(double));
    OgSession *session = NULL;
    int result = 1;
    if (!w || !assets || !times) goto done;
    if (!og_identity_from_seed(&id, seed, "Benchmark") || !og_world_init(w, "Benchmark", 42, &id)) goto done;
    if (!cl_assets_init(assets, NULL, false, 0) || !cl_stream_init(&stream)) goto done;
    OgSessionConfig config;
    og_session_config_defaults(&config);
    session = og_session_create(w, NULL, &id, &config);
    if (!session) {
        fprintf(stderr, "Could not create benchmark session\n");
        goto done;
    }

    OgVec3 spawn = og_world_spawn(w);
    double start = og_time();
    cl_stream_update(&stream, session, assets, spawn, 4, 1000, true);
    printf("initial_streaming_ms=%.4f\n", (og_time()-start)*1000);
    printf("loaded_chunks=%llu\nmesh_bytes=%llu\n",
           (unsigned long long)stream.loaded, (unsigned long long)stream.mesh_bytes);

    for (int i = 0; i < iterations; i++) {
        OgTerrain terrain;
        ClMesh mesh = {0};
        start = og_time();
        og_generate_terrain(&terrain, w->seed, i % 8, i / 8);
        bool ok = cl_build_chunk(&mesh, w, &terrain, assets, false);
        times[i] = (og_time()-start)*1000;
        cl_mesh_free(&mesh);
        if (!ok) goto done;
    }
    report("chunk_generation_and_meshing", times, iterations);

    if (!cl_renderer_resize(&renderer, 1280, 720, .75f)) goto done;
    renderer.textures = true;
    for (int i = 0; i < iterations; i++) {
        ClCamera cam = {{spawn.x, spawn.y+1.6, spawn.z}, .785398f + (float)i*.05f, -.06f, 75};
        start = og_time();
        cl_renderer_begin(&renderer, &cam, 72, 0);
        for (int pass = 0; pass < 2; pass++)
            for (int c = 0; c < CL_MAX_CHUNKS; c++) {
                ClChunk *ch = &stream.chunks[c];
                if (ch->used && ch->ready)
                    cl_renderer_mesh(&renderer, &ch->mesh,
                                     (OgVec3){ch->cx*16.0, 0, ch->cz*16.0}, 0, &assets->materials, pass == 1);
            }
        cl_renderer_end(&renderer);
        times[i] = (og_time()-start)*1000;
    }
    report("render_frame", times, iterations);

    OgBody body;
    og_body_init(&body, spawn);
    for (int i = 0; i < iterations; i++) {
        start = og_time();
        og_body_step(w, &body, 2, 0, false, 1.0/60);
        times[i] = (og_time()-start)*1000;
    }
    report("simulation_tick", times, iterations);

    ClAudio audio;
    cl_audio_init(&audio, assets->sounds);
    audio.ambient_enabled = true;
    int16_t samples[480*2];
    for (int i = 0; i < iterations; i++) {
        cl_audio_play(&audio, CL_SND_STEP, .5f, 0);
        start = og_time();
        cl_audio_mix(&audio, samples, 480);
        times[i] = (og_time()-start)*1000;
    }
    report("audio_mix_480_frames", times, iterations);

    OgMemStats mem = og_mem_stats();
    og_hardware(&hw);
    printf("tracked_memory_bytes=%llu\ntracked_peak_bytes=%llu\nprocess_ram_bytes=%llu\nallocations=%llu\n",
           (unsigned long long)mem.current, (unsigned long long)mem.peak,
           (unsigned long long)hw.process_ram, (unsigned long long)mem.allocations);
    result = 0;
done:
    cl_stream_free(&stream, session);
    if (session) og_session_destroy(session);
    cl_renderer_free(&renderer);
    if (assets) cl_assets_free(assets);
    if (w) og_world_free(w);
    og_free(w); og_free(assets); og_free(times);
    og_wipe(&id, sizeof(id));
    return result;
}
