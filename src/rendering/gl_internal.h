#ifndef OG_GL_INTERNAL_H
#define OG_GL_INTERNAL_H

#include "og/client.h"
#include "gl_procs.h"
#include "gl_math.h"
#include "../platform/gl_context.h"

#define GL_MAX_LIGHTS 24
#define GL_MAX_LAMP_SHADOWS 4
#define GL_MAX_CASCADES 3
#define GL_MAX_BLOOM_MIPS 5
#define GL_MESH_CACHE_CAP 1024
#define GL_STATIC_LIGHTS_PER_MESH 8
#define GL_MAX_STATIC_LIGHTS 1024
#define GL_MAX_FRAME_LIGHTS 128

typedef struct {
    const char *name;
    float res_scale;
    int msaa_samples;
    int shadow_size;
    int sun_cascades;
    int shadow_pcf;
    int lamp_shadows;
    int lamp_shadow_size;
    float water_refl_scale;
    int ssao_mode;      /* 0 off, 1 half-res 8-tap, 2 full-res 12-tap */
    int bloom_mips;
    bool god_rays;
    int max_lights;
    int weather_particles;
    int tex_size;
    float horizon_radius;
    float detail_fade;
} GlQualitySpec;

/* Vertex format: 32 bytes tightly packed. */
typedef struct {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
    uint8_t mat, tint, flags, extra;
} GlVert;

typedef struct {
    float x, y, z;
    float r, g, b;
    float radius;
    uint8_t kind; /* 0 street lamp down spot, 1 interior lamp omni, 2 signal glow */
} GlStaticLight;

typedef struct {
    const ClMesh *key;
    uint32_t vcount, tcount;
    float min_b[3], max_b[3];
    uint64_t sig;
    GLuint vao, vbo;
    uint32_t opaque_start, opaque_count;
    uint32_t double_start, double_count;
    uint32_t glass_start, glass_count;
    uint32_t water_start, water_count;
    uint32_t emissive_start, emissive_count;
    bool has_water;
    bool is_car;
    bool has_car_lights;
    float car_head[2][3];
    float car_tail[2][3];
    GlStaticLight lights[GL_STATIC_LIGHTS_PER_MESH];
    int light_count;
    uint64_t last_frame;
} GlMeshEntry;

typedef struct {
    GlMeshEntry *entry;
    OgVec3 offset;
    float rel[3];
    float yaw;
    bool water;
    bool skip_detail;
} GlDrawCmd;

typedef struct {
    float pos[3];
    float radius;
    float col[3];
    float type; /* 0 omni, 1 down spot, 2 headlight spot, 3 taillight */
    float dir[3];
    float cos_angle;
    float dist2;
    bool casts_shadow;
} GlFrameLight;

typedef struct {
    GLuint fbo;
    GLuint color;
    GLuint depth;
    int width, height;
    int samples;
    bool multisampled;
} GlFBO;

typedef struct {
    GLuint prog;
    /* Common uniform locations looked up cleanly on init (or cached). */
} GlProg;

typedef struct {
    float cloud_cover;
    float rain;
    float snow;
    float storm;
    float wetness;
    float heat;
    float wind;
    float fog_density;
} GlWeatherState;

typedef struct {
    GLuint vao, vbo;
    uint32_t count;
    double anchor_x, anchor_z;
    uint64_t seed;
    float radius;
    bool ready;
} GlHorizonMesh;

typedef struct ClGL {
    OgWindow *window;
    OgGL gl;
    bool active;
    bool failed;
    bool in_scene;
    bool menu_mode;

    int quality;
    int tex_size_built;
    uint32_t mat_gen_hash;

    /* Core FBOs */
    GlFBO hdr_msaa;
    GlFBO hdr_resolve;
    GlFBO refl_fbo;
    GlFBO ssao_fbo;
    GlFBO ssao_blur_fbo;
    GlFBO bloom_fbo[GL_MAX_BLOOM_MIPS];
    GlFBO bloom_tmp[GL_MAX_BLOOM_MIPS];
    GlFBO shadow_fbo[GL_MAX_CASCADES];
    GlFBO lamp_atlas_fbo;
    int shadow_size_built;
    int lamp_atlas_built;
    int fbo_w, fbo_h;

    /* Textures */
    GLuint tex_albedo;   /* GL_TEXTURE_2D_ARRAY */
    GLuint tex_normal;   /* GL_TEXTURE_2D_ARRAY (Nx, Ny, roughness, metal) */
    GLuint tex_noise;    /* 256x256 RGBA8 seamless noise/voronoi/dither */
    GLuint tex_ui;       /* RGBA8 UI overlay */
    int ui_w, ui_h;

    /* Shaders */
    GLuint sh_world;
    GLuint sh_shadow;
    GLuint sh_water;
    GLuint sh_sky;
    GLuint sh_horizon;
    GLuint sh_weather;
    GLuint sh_splash;
    GLuint sh_lightning;
    GLuint sh_ssao;
    GLuint sh_ssao_blur;
    GLuint sh_bright;
    GLuint sh_blur;
    GLuint sh_composite;
    GLuint sh_menu;
    GLuint sh_ui;

    /* Shared unit geometry */
    GLuint empty_vao;
    GLuint weather_vao, weather_vbo;
    int weather_cap;

    /* Horizon / distant skyline */
    GlHorizonMesh horizon_terrain;
    GlHorizonMesh horizon_city;
    GlHorizonMesh horizon_water;
    uint64_t world_seed;
    bool has_world_info;
    float loaded_min_x, loaded_max_x, loaded_min_z, loaded_max_z;
    bool has_loaded_bounds;

    /* Mesh GPU cache */
    GlMeshEntry cache[GL_MESH_CACHE_CAP];
    uint64_t frame_id;

    /* Per-frame draw queue */
    GlDrawCmd *draws;
    uint32_t draw_count, draw_cap;
    GlFrameLight *frame_lights;
    uint32_t frame_light_count;
    bool scene_has_water;
    float water_y;

    /* Camera & matrices */
    ClCamera cam;
    float view_distance;
    float far_plane;
    OgMat4 view, proj, view_proj, inv_view_proj;
    OgMat4 refl_vp;
    OgMat4 cascade_vp[GL_MAX_CASCADES];
    float cascade_splits[GL_MAX_CASCADES];
    int active_cascades;
    OgMat4 lamp_vp[GL_MAX_LAMP_SHADOWS];
    float lamp_tile_info[GL_MAX_LAMP_SHADOWS][4]; /* light_slot, u0, v0, active */
    int active_lamp_shadows;

    /* Atmosphere & time */
    float hour;
    bool has_hour;
    double anim_time;
    double last_frame_time;
    float exposure;
    float sun_dir[3];
    float moon_dir[3];
    float light_dir[3];
    float sun_col[3];
    float sky_zenith[3];
    float sky_horizon[3];
    float ambient_col[3];
    float fog_col[3];
    float night_factor;
    float dusk_factor;

    /* Weather (externally driven via cl_renderer_set_weather) */
    int weather_kind;
    float weather_intensity;
    GlWeatherState weather;
    bool weather_snapped;
    float lightning_flash;
    float lightning_timer;
    float lightning_seed;
    float lightning_dir[3];

    /* Active lights uploaded this frame */
    GlFrameLight active_lights[GL_MAX_LIGHTS];
    int active_light_count;

    /* Diagnostics */
    uint32_t gpu_draws;
    uint32_t gpu_tris;
    uint32_t cache_used;
    float last_gpu_ms;

    /* Scratch build buffer reused across mesh uploads */
    GlVert *upload_scratch;
    uint32_t upload_cap;
} ClGL;

const GlQualitySpec *og_gl_quality_spec(int quality);

/* gl_shaders.c */
GLuint og_gl_compile_program(const OgGL *gl, const char *name, const char *vs_src, const char *fs_src);
bool og_gl_build_shaders(ClGL *g);
void og_gl_free_shaders(ClGL *g);

/* gl_textures.c */
bool og_gl_build_textures(ClGL *g, const ClMaterials *mats, int size);
void og_gl_free_textures(ClGL *g);

/* gl_horizon.c */
void og_gl_horizon_free(ClGL *g);
void og_gl_horizon_update(ClGL *g, uint64_t seed, OgVec3 origin, float radius);

/* gl_render.c internal hooks invoked from render.c */
void cl_gl_free(ClRenderer *r);
bool cl_gl_resize(ClRenderer *r, int width, int height, float scale);
void cl_gl_begin(ClRenderer *r, const ClCamera *cam, float distance, double time);
void cl_gl_mesh(ClRenderer *r, const ClMesh *m, OgVec3 offset, float yaw,
                const ClMaterials *materials, bool water);
void cl_gl_end(ClRenderer *r);

#endif
