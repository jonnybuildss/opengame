#ifndef OG_CLIENT_H
#define OG_CLIENT_H

#include "og/session.h"
#include "og/physics.h"
#include "og/updates.h"

/* Client-side rendering, resources, entities, audio and configuration.
 * All owned allocations use og_alloc/og_free. */

#define CL_PATH 768
#define CL_TEX_SIZE 16
#define CL_MESH_UNITS 64.0f
#define CL_MAX_CHUNK_RADIUS 8
#define CL_MAX_CHUNKS ((CL_MAX_CHUNK_RADIUS * 2 + 1) * (CL_MAX_CHUNK_RADIUS * 2 + 1))
#define CL_MAX_ENTITIES 512
#define CL_ASSET_MAX (4 * 1024 * 1024)

typedef struct { int16_t x, y, z; } ClVertex;

enum {
    CL_TRI_DOUBLE = 1,
    CL_TRI_WATER = 2,
    CL_TRI_DETAIL = 4,
    CL_TRI_EMISSIVE = 8,
    CL_TRI_NIGHT = 16
};

typedef struct {
    uint16_t v[3];
    uint8_t material, shade, tint, flags;
} ClTri;

typedef struct {
    ClVertex *vertices;
    ClTri *tris;
    uint32_t vertex_count, tri_count;
    uint32_t vertex_cap, tri_cap;
    float min[3], max[3];
    bool failed;
} ClMesh;

typedef struct {
    uint32_t color;
    uint8_t opacity;
    uint8_t texels[CL_TEX_SIZE * CL_TEX_SIZE * 3];
} ClMaterial;

/* Additional rendering-only palette; world inventory materials remain unchanged. */
enum {
    CL_ASPHALT = OG_MAT_COUNT,
    CL_SIDEWALK,
    CL_WHITE,
    CL_YELLOW,
    CL_DARK,
    CL_METAL,
    CL_GLASS_BLUE,
    CL_GLASS_TEAL,
    CL_GLASS_DARK,
    CL_GLASS_LIT,
    CL_CONCRETE,
    CL_CREAM,
    CL_TERRACOTTA,
    CL_RED,
    CL_BLUE,
    CL_GREEN,
    CL_TEAL,
    CL_ORANGE,
    CL_BROWN,
    CL_SKIN_LIGHT,
    CL_SKIN_MEDIUM,
    CL_SKIN_DARK,
    CL_HAIR,
    CL_DENIM,
    CL_PURPLE,
    CL_LAMP,
    CL_SIGNAL_RED,
    CL_SIGNAL_GREEN,
    CL_SIGNAL_AMBER,
    CL_SILVER,
    CL_FLOOR,
    CL_RENDER_MAT_COUNT
};

typedef struct {
    ClMaterial items[CL_RENDER_MAT_COUNT];
} ClMaterials;

typedef enum {
    CL_SND_STEP = 0,
    CL_SND_JUMP,
    CL_SND_LAND,
    CL_SND_PLACE,
    CL_SND_COLLECT,
    CL_SND_DIG,
    CL_SND_CLICK,
    CL_SND_AMBIENT,
    CL_SND_ERROR,
    CL_SND_COUNT
} ClSoundId;

typedef struct {
    uint32_t sample_rate;
    uint32_t count;
    int16_t *samples;
} ClSound;

typedef enum {
    CL_MODEL_CANOPY = 0,
    CL_MODEL_GRASS,
    CL_MODEL_FLOWER,
    CL_MODEL_VEHICLE,
    CL_MODEL_COUNT
} ClModelId;

typedef enum {
    CL_ASSET_MESH = 1,
    CL_ASSET_MATERIALS = 2,
    CL_ASSET_SOUND = 3
} ClAssetType;

void cl_mesh_free(ClMesh *m);
void cl_mesh_bounds(ClMesh *m);
bool cl_mesh_clone(ClMesh *dst, const ClMesh *src);
void cl_mesh_triangle(ClMesh *m, const float a[3], const float b[3], const float c[3],
                      uint8_t material, uint8_t tint, uint8_t flags);
/* Quad with shared vertices, oriented toward the supplied outward normal. */
void cl_mesh_quad(ClMesh *m, const float a[3], const float b[3], const float c[3], const float d[3],
                  const float normal[3], uint8_t material, uint8_t tint, uint8_t flags);
void cl_mesh_box(ClMesh *m, float x0, float y0, float z0, float x1, float y1, float z1,
                 uint8_t material, uint8_t tint, unsigned face_mask);
void cl_mesh_append(ClMesh *dst, const ClMesh *src, float x, float y, float z,
                    float scale, int quarter_turns, uint8_t extra_flags);
void cl_mesh_shrink(ClMesh *m);

bool cl_mesh_encode(const ClMesh *m, OgWriter *out);
bool cl_mesh_decode(ClMesh *m, const uint8_t *data, size_t len);
bool cl_materials_encode(const ClMaterials *m, OgWriter *out);
bool cl_materials_decode(ClMaterials *m, const uint8_t *data, size_t len);
bool cl_sound_encode(const ClSound *s, OgWriter *out);
bool cl_sound_decode(ClSound *s, const uint8_t *data, size_t len);
void cl_sound_free(ClSound *s);

typedef struct {
    ClMaterials materials;
    ClMesh models[CL_MODEL_COUNT];
    ClSound sounds[CL_SND_COUNT];
    char cache_dir[CL_PATH];
    char live_dir[CL_PATH];
    char managed_dir[CL_PATH];
    /* Optional check of managed asset bytes before they are applied. */
    bool (*verify_managed)(void *user, const char *name, const uint8_t *data, size_t len);
    void *verify_user;
    /* Per watched file and layer: fingerprint of the last observed contents. */
    uint64_t observed[2][CL_MODEL_COUNT + CL_SND_COUNT + 1];
    bool initialized;
    bool cache_enabled;
    uint64_t cache_limit;
    unsigned cache_hits, cache_writes, reloads, errors;
    uint32_t generation;
    char status[160];
} ClAssets;

bool cl_assets_init(ClAssets *a, const char *data_dir, bool cache_enabled, uint64_t cache_limit);
void cl_assets_free(ClAssets *a);
/* Returns true if any active asset changed. */
bool cl_assets_reload(ClAssets *a, bool force);
bool cl_assets_export(const ClAssets *a, const char *directory);
const char *cl_material_name(unsigned material);

/* Data-oriented entity storage. IDs are stable 64-bit values; zero is invalid. */
enum {
    CL_COMP_TRANSFORM = 1,
    CL_COMP_CHARACTER = 2,
    CL_COMP_OBJECT = 4,
    CL_COMP_OWNER = 8
};

typedef struct {
    uint32_t count;
    uint64_t id[CL_MAX_ENTITIES];
    uint32_t mask[CL_MAX_ENTITIES];
    OgVec3 position[CL_MAX_ENTITIES];
    OgVec3 target[CL_MAX_ENTITIES];
    float yaw[CL_MAX_ENTITIES];
    float animation[CL_MAX_ENTITIES];
    uint8_t kind[CL_MAX_ENTITIES];
    uint8_t owner[CL_MAX_ENTITIES][32];
    char name[CL_MAX_ENTITIES][32];
    uint64_t next_id;
} ClEntities;

void cl_entities_clear(ClEntities *e);
uint64_t cl_entity_create(ClEntities *e, uint64_t stable_id);
bool cl_entity_destroy(ClEntities *e, uint64_t id);
int cl_entity_find(const ClEntities *e, uint64_t id);
bool cl_entity_set_transform(ClEntities *e, uint64_t id, OgVec3 p, float yaw);
void cl_entity_remove_components(ClEntities *e, uint64_t id, uint32_t mask);
size_t cl_entities_query(const ClEntities *e, OgVec3 center, double radius, uint32_t mask,
                         uint64_t *out, size_t cap);
bool cl_entities_encode(const ClEntities *e, OgWriter *w);
bool cl_entities_decode(ClEntities *e, const uint8_t *data, size_t len);

typedef enum {
    CL_ACT_FORWARD = 0,
    CL_ACT_BACK,
    CL_ACT_LEFT,
    CL_ACT_RIGHT,
    CL_ACT_JUMP,
    CL_ACT_SPRINT,
    CL_ACT_REMOVE,
    CL_ACT_PLACE,
    CL_ACT_CHAT,
    CL_ACT_INVENTORY,
    CL_ACT_DIAGNOSTICS,
    CL_ACT_PAUSE,
    CL_ACT_PREVIOUS,
    CL_ACT_NEXT,
    CL_ACT_PICK,
    CL_ACT_RESPAWN,
    CL_ACT_FULLSCREEN,
    CL_ACT_COUNT
} ClControl;

typedef struct {
    int render_distance, resolution, dynamic_resolution, low_spec, fps_limit;
    int fov, sensitivity, invert_y, textures, fullscreen;
    int volume, ambient_volume, ui_scale, language, high_contrast;
    int diagnostics, detailed_diagnostics, head_bob;
    int ram_mb, disk_mb, autosave_seconds, tick_rate;
    int port, discovery, loopback_only;
    int contribute_compute, contribute_storage, relay;
    int cpu_percent, contribution_memory, contribution_storage;
    int upload_kbps, download_kbps, worker_threads;
    int auto_update, auto_download, peer_updates, update_poll;
    int graphics_quality, use_opengl;
    int keys[CL_ACT_COUNT];
    char update_source[512];
    char update_mirror[512];
    char relay_address[64];
} ClSettings;

typedef enum { CL_SET_INT, CL_SET_BOOL, CL_SET_STRING, CL_SET_KEY } ClSettingType;
typedef struct {
    const char *name;
    ClSettingType type;
    size_t offset, size;
    int min, max;
} ClSettingDef;

void cl_settings_defaults(ClSettings *s);
const ClSettingDef *cl_setting_defs(size_t *count);
bool cl_settings_parse(ClSettings *s, const char *text, size_t len, char *error, size_t cap);
bool cl_settings_validate(const ClSettings *s);
bool cl_settings_load(ClSettings *s, const char *path, char *error, size_t cap);
/* Load a file that another version of the game, even a newer one, may have saved.
 * Lines that this version cannot use are skipped, and error describes the first. */
bool cl_settings_load_saved(ClSettings *s, const char *path, char *error, size_t cap);
bool cl_settings_save(const ClSettings *s, const char *path);
const char *cl_key_name(int key, char *out, size_t cap);
bool cl_parse_int(const char *s, long long min, long long max, long long *out);
bool cl_parse_seed(const char *s, uint64_t *out);
bool cl_bind_key(ClSettings *s, ClControl control, int key);

typedef struct {
    ClSound *sounds; /* borrowed array of CL_SND_COUNT */
    struct {
        bool active;
        uint8_t sound;
        double cursor;
        float left, right, pitch;
    } voices[16];
    float master, ambient;
    bool ambient_enabled;
    double ambient_cursor;
    uint32_t random;
    uint64_t mixed_frames;
} ClAudio;

void cl_audio_init(ClAudio *a, ClSound *sounds);
void cl_audio_play(ClAudio *a, ClSoundId sound, float volume, float pan);
void cl_audio_mix(ClAudio *a, int16_t *out, int frames);
void cl_audio_pump(ClAudio *a);

typedef struct {
    uint32_t *pixels;
    float *depth;
    int width, height;
    uint32_t *scene;
    int scene_width, scene_height;
    OgVec3 origin;
    float right[3], up[3], forward[3];
    float focal, distance;
    uint32_t fog_color;
    bool textures, low_spec;
    float night; /* 0 = daylight, 1 = night */
    float dynamic_scale;
    void *scratch;
    uint32_t scratch_cap;
    struct {
        uint64_t triangles, drawn, pixels;
        unsigned chunks_visible, chunks_culled;
    } stats;
    /* Optional OpenGL 3.3 Core backend; NULL uses the software rasterizer. */
    void *gpu;
    int graphics_quality;
    int weather;
    float weather_intensity;
    float hour;
    bool has_hour;
    uint64_t world_seed;
    bool has_world_seed;
    bool gpu_active;
    bool ui_alpha;
    float gpu_frame_ms;
    uint32_t gpu_draws, gpu_tris;
    char gpu_name[128];
} ClRenderer;

typedef struct {
    OgVec3 position;
    float yaw, pitch, fov;
} ClCamera;

/* Matches PR #5 og_civ_weather: 0 Clear, 1 Cloudy, 2 Rain, 3 Storm, 4 Heatwave, 5 Snow. */
typedef enum {
    CL_WEATHER_CLEAR = 0,
    CL_WEATHER_CLOUDY = 1,
    CL_WEATHER_RAIN = 2,
    CL_WEATHER_STORM = 3,
    CL_WEATHER_HEATWAVE = 4,
    CL_WEATHER_SNOW = 5,
    CL_WEATHER_COUNT = 6
} ClWeatherKind;

typedef enum {
    CL_QUALITY_LOW = 0,
    CL_QUALITY_MEDIUM = 1,
    CL_QUALITY_HIGH = 2,
    CL_QUALITY_ULTRA = 3,
    CL_QUALITY_COUNT = 4
} ClQuality;

struct OgWindow;
bool cl_renderer_resize(ClRenderer *r, int width, int height, float scale);
void cl_renderer_free(ClRenderer *r);
bool cl_renderer_attach_window(ClRenderer *r, struct OgWindow *window, const ClMaterials *materials);
void cl_renderer_detach_window(ClRenderer *r);
void cl_renderer_set_quality(ClRenderer *r, int quality);
void cl_renderer_set_weather(ClRenderer *r, int weather, float intensity);
void cl_renderer_set_hour(ClRenderer *r, float hour);
void cl_renderer_set_world_info(ClRenderer *r, uint64_t seed);
void cl_renderer_menu_backdrop(ClRenderer *r, double time);
void cl_renderer_ui_begin(ClRenderer *r);
bool cl_renderer_present(ClRenderer *r, struct OgWindow *window);
bool cl_renderer_capture(ClRenderer *r, uint32_t *out_pixels, int width, int height);
void cl_renderer_begin(ClRenderer *r, const ClCamera *camera, float distance, double time);
void cl_renderer_mesh(ClRenderer *r, const ClMesh *m, OgVec3 offset, float yaw,
                      const ClMaterials *materials, bool water);
void cl_renderer_end(ClRenderer *r);
bool cl_renderer_visible(const ClRenderer *r, const ClMesh *m, OgVec3 offset);
void cl_renderer_dynamic(ClRenderer *r, double frame_ms, int target_fps);
bool cl_renderer_project(const ClRenderer *r, OgVec3 world, float *x, float *y);
bool cl_write_image(const char *path, const uint32_t *pixels, int width, int height);
OgVec3 cl_direction(float yaw, float pitch);

typedef struct {
    bool used, ready, dirty;
    int32_t cx, cz;
    double requested;
    uint64_t signature;
    OgTerrain terrain;
    ClMesh mesh;
} ClChunk;

typedef struct {
    ClChunk *chunks; /* fixed capacity CL_MAX_CHUNKS */
    uint16_t table[1024];
    uint64_t revision;
    bool revision_valid;
    size_t mesh_bytes;
    uint64_t loaded, unloaded, rebuilt, local_fallbacks, session_results;
    double last_generation_ms, last_stream_ms;
    unsigned pending;
    int radius;
    bool memory_limited;
    bool low_spec;
} ClStream;

bool cl_stream_init(ClStream *s);
void cl_stream_clear(ClStream *s, OgSession *session);
void cl_stream_free(ClStream *s, OgSession *session);
ClChunk *cl_stream_find(ClStream *s, int32_t cx, int32_t cz);
void cl_stream_update(ClStream *s, OgSession *session, const ClAssets *assets,
                      OgVec3 position, int radius, double budget_ms, bool immediate);
void cl_stream_invalidate(ClStream *s);
bool cl_build_chunk(ClMesh *m, const OgWorld *w, const OgTerrain *t,
                    const ClAssets *assets, bool low_spec);
void cl_build_character(ClMesh *m, uint32_t color_variant, float animation);

#endif
