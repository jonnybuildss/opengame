#ifndef OG_GL_INTERNAL_H
#define OG_GL_INTERNAL_H

#include "og/client.h"
#include "gl_procs.h"
#include "gl_math.h"
#include "../platform/gl_context.h"

#define GL_LIGHTS 24
#define GL_MESH_LIGHTS 8
#define GL_LAMP_SHADOWS 4
#define GL_CASCADES 3
#define GL_GLOWS 5
#define GL_QUERIES 4
#define GL_LOADED 32           /* chunks along each side of the map of loaded chunks */
#define GL_UNITS 64.0f         /* positions in meshes, as in ClVertex */
#define GL_FAR_UNITS 16.0f     /* positions in the distant landscape */

typedef struct {
    float scale;               /* size of the 3D picture relative to the window */
    float megapixels;          /* and its limit */
    int samples;               /* per pixel, for smooth edges */
    int cascades, shadow_size, shadow_taps;
    int lamp_shadows, lamp_size;
    float mirror;              /* size of reflections in water relative to the picture; 0: none */
    int occlusion;             /* samples that darken corners; 0: none */
    int glows;                 /* steps of the glow around bright places */
    bool rays;                 /* visible sunbeams */
    int lights, particles, texture;
    float landscape;           /* how far it reaches, in meters */
    float detail;              /* how far small plants are drawn */
} GlQuality;

/* In meshes, sway tells how far wind moves the vertex, or is a random number for each lit
 * window, and extra holds the corner of that window. In the distant landscape, tint and
 * extra name the chunk that shows the same thing up close. */
typedef struct {
    int16_t x, y, z;
    int16_t axis;              /* the direction along which the texture is projected */
    int8_t nx, ny, nz, sway;
    uint8_t material, tint, flags, extra;
} GlVertex;

enum { GL_LIGHT_ROOM, GL_LIGHT_LAMP, GL_LIGHT_HEAD, GL_LIGHT_TAIL };

/* What a surface of the distant landscape shows, stored in the flags of its vertices. */
enum { GL_SHOW_GROUND, GL_SHOW_WINDOWS, GL_SHOW_GLASS, GL_SHOW_WALL, GL_SHOW_BEACON };

/* The layouts of GlLight and GlFrame are repeated in gl_shaders.c. */
typedef struct {
    float x, y, z, radius;
    float r, g, b, kind;
    float dx, dy, dz, edge;    /* direction and the cosine at the edge of its cone */
} GlLight;

/* Everything that stays the same for a whole pass. Positions are relative to the camera. */
typedef struct {
    OgMat4 view;               /* from positions to the picture */
    OgMat4 inverse;
    OgMat4 mirror;             /* the view of the camera below the water */
    OgMat4 cascade[GL_CASCADES];
    OgMat4 lamp[GL_LAMP_SHADOWS];
    OgMat4 above;              /* the view from the sky, to see what has a roof */
    GlLight light[GL_LIGHTS];  /* those with shadows come first */
    float counts[4];           /* lights, cascades, lamp shadows, samples along a shadow's edge */
    float texel[4];            /* size of a texel of each cascade; w: 1 while above can be used */
    float camera[4];           /* place in the world; x and z repeat every 1024 m; w: far plane */
    float eye[4];              /* where this pass looks from; w: 1 for the mirrored view */
    float screen[4];           /* size of a pixel; the landscape on the map of loaded chunks */
    float sun[4], moon[4];     /* directions and how visible they are */
    float lit[4];              /* direction of the light that casts shadows */
    float lit_color[4], sun_color[4], zenith[4], horizon[4], ambient[4];
    float weather[4];          /* clouds, rain, snow, wetness */
    float sky[4];              /* night, dusk, lightning, storm */
    float mood[4];             /* time, wind, heat, 1 under water */
    float fog[4];              /* range, density, detail distance, exposure */
    float drift[4];            /* clouds, rain */
    float city[4];             /* place of the camera, seen from the center of its country */
} GlFrame;

typedef struct {
    uint32_t id;
    GLuint vao, vbo;
    uint32_t solid, detail, water; /* vertices, stored in this order */
    bool car;
    GlLight lights[GL_MESH_LIGHTS];
    int light_count;
    uint64_t used;             /* number of the last frame that showed it */
} GlMesh;

typedef struct {
    const GlMesh *mesh;
    float x, y, z, sine, cosine;
    float lo[3], hi[3];        /* a box around it, relative to the camera */
    float distance;            /* to the box, squared */
    float opacity;             /* below 1 for the preview of a building */
    bool chunk;
} GlDraw;

typedef struct {
    GLuint frame, color, depth;
    int width, height, samples;
} GlTarget;

/* Pictures from the view of lights, which only store distances. */
typedef struct {
    GLuint texture, frames[GL_LAMP_SHADOWS];
    int size, layers;
} GlShadows;

typedef struct {
    GLuint id;
    GLint place, turn;         /* of a mesh */
    GLint a, b;                /* what they mean depends on the program */
} GlProgram;

typedef struct {
    GLuint vao, vbo;
    uint32_t count;
} GlLandscape;

struct GlTextureWork;

typedef struct ClGL {
    OgGL gl;
    OgWindow *window;
    const ClMaterials *materials; /* of everything except previews */
    bool failed;
    int errors;                /* that OpenGL has reported; tests expect none */
    int quality;

    struct {
        GlProgram sky, world, shadow, landscape, water, particles, lightning;
        GlProgram occlusion, smooth, bright, down, up, tone, finish, menu, picture;
    } program;
    GLuint empty, block;       /* a vertex array without data; the buffer for GlFrame */

    GlTarget scene, resolved, mirror, occlusion, smooth, glow[GL_GLOWS], tone, copy;
    GlShadows shadows, lamps, above;
    uint64_t above_key;

    GLuint albedo, surface, noise, loaded, interface;
    int interface_width, interface_height;
    uint32_t texture_key;
    struct GlTextureWork *work;

    GlMesh **meshes;           /* hash table */
    uint32_t mesh_count, mesh_capacity;
    size_t mesh_bytes;
    GlVertex *scratch;
    uint32_t scratch_capacity;

    GlLandscape land, sea;     /* beyond the loaded chunks */
    bool landscape_ready;
    uint64_t landscape_seed;
    double landscape_x, landscape_z;
    float landscape_radius;

    /* the current frame */
    uint64_t number;
    bool drawing;
    double last, clock;
    int width, height;         /* of the window */
    GLuint out;                /* the framebuffer of the finished picture */
    int out_width, out_height;
    ClCamera camera;
    float right[3], up[3], forward[3];
    OgMat4 projection;
    GlFrame frame;
    GlDraw *draws;
    uint32_t draw_count, draw_capacity;
    int32_t loaded_x, loaded_z; /* first chunk of the map */
    uint8_t loaded_map[GL_LOADED * GL_LOADED];
    GlLight lights[GL_LIGHTS + 1]; /* the nearest ones, sorted */
    float light_distance[GL_LIGHTS + 1];
    int light_count;

    /* weather */
    bool weather_known;
    float weather[8];
    double cloud_drift[2], rain_drift[2];
    float flash, flash_wait, bolt[2]; /* direction and form of the lightning */

    /* how long frames take, and whether water can be seen */
    GLuint timers[GL_QUERIES], sights[GL_QUERIES];
    bool timing[GL_QUERIES], looking[GL_QUERIES];
    int water_seen;            /* frames since */
} ClGL;

/* Set by tests: also use OpenGL that has no graphics card behind it. */
extern bool og_gl_allow_software;

const GlQuality *og_gl_quality(int quality);

/* gl_shaders.c */
bool og_gl_build_programs(ClGL *g);
void og_gl_free_programs(ClGL *g);

/* Where every texture is bound. */
enum {
    GL_UNIT_ALBEDO, GL_UNIT_SURFACE, GL_UNIT_NOISE, GL_UNIT_SHADOWS, GL_UNIT_LAMPS,
    GL_UNIT_ABOVE, GL_UNIT_LOADED, GL_UNIT_MIRROR, GL_UNIT_SCENE, GL_UNIT_DEPTH,
    GL_UNIT_PICTURE, GL_UNIT_GLOW, GL_UNIT_OCCLUSION, GL_UNIT_COUNT
};

/* gl_textures.c: threads draw the materials while the menu is already shown. */
bool og_gl_noise(ClGL *g);
void og_gl_textures_start(ClGL *g);
bool og_gl_textures_ready(ClGL *g, bool wait);
void og_gl_free_textures(ClGL *g);

/* gl_mesh.c */
void og_gl_vertex_array(const OgGL *gl, GLuint *vao, GLuint *vbo, const GlVertex *vertices, uint32_t count);
const GlMesh *og_gl_mesh(ClGL *g, const ClMesh *m);
void og_gl_forget_meshes(ClGL *g);
void og_gl_free_meshes(ClGL *g);

/* gl_landscape.c */
void og_gl_landscape(ClGL *g, uint64_t seed, OgVec3 position, float radius);
void og_gl_free_landscape(ClGL *g);

/* gl_render.c, called by render.c */
void cl_gl_begin(ClRenderer *r, const ClCamera *camera, double time);
void cl_gl_mesh(ClRenderer *r, const ClMesh *m, OgVec3 offset, float yaw, const ClMaterials *materials,
                bool water, bool chunk);
void cl_gl_end(ClRenderer *r);
bool cl_gl_dynamic(ClRenderer *r, int target_fps);

#endif
