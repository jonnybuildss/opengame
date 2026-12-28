#include "gl_procs.h"
#include "../platform/gl_context.h"

static bool has_extension(const OgGL *gl, const char *target) {
    if (!gl->glGetIntegerv || !gl->glGetStringi) return false;
    GLint count = 0;
    gl->glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    if (count <= 0 || count > 4096) return false;
    for (GLint i = 0; i < count; i++) {
        const char *ext = (const char *)gl->glGetStringi(GL_EXTENSIONS, (GLuint)i);
        if (ext && strcmp(ext, target) == 0) return true;
    }
    return false;
}

bool og_gl_load(OgGL *gl, struct OgWindow *window) {
    if (!gl || !window) return false;
    memset(gl, 0, sizeof(*gl));
    bool ok = true;

#define OG_GL_LOAD(ret, name, params) do { \
    void *og_sym_ = og_window_gl_proc(window, #name); \
    if (!og_sym_) { ok = false; } \
    else if (sizeof(gl->name) == sizeof(og_sym_)) { \
        memcpy(&gl->name, &og_sym_, sizeof(gl->name)); \
    } else { ok = false; } \
} while (0);
    OG_GL_FUNCS(OG_GL_LOAD)
#undef OG_GL_LOAD

    if (!ok) {
        memset(gl, 0, sizeof(*gl));
        return false;
    }

    gl->glGetIntegerv(GL_MAJOR_VERSION, &gl->major);
    gl->glGetIntegerv(GL_MINOR_VERSION, &gl->minor);
    if (gl->major < 3 || (gl->major == 3 && gl->minor < 3)) {
        memset(gl, 0, sizeof(*gl));
        return false;
    }

    gl->glGetIntegerv(GL_MAX_SAMPLES, &gl->max_samples);
    gl->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &gl->max_tex_size);
    gl->glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &gl->max_array_layers);
    if (gl->max_tex_size < 1024 || gl->max_array_layers < 64) {
        memset(gl, 0, sizeof(*gl));
        return false;
    }

    gl->max_anisotropy = 1.0f;
    if (has_extension(gl, "GL_EXT_texture_filter_anisotropic")) {
        GLfloat max_a = 1.0f;
        gl->glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &max_a);
        if (isfinite(max_a) && max_a >= 1.0f)
            gl->max_anisotropy = OG_MIN(max_a, 16.0f);
    }

    const char *rn = (const char *)gl->glGetString(GL_RENDERER);
    const char *vs = (const char *)gl->glGetString(GL_VERSION);
    if (rn) og_copy(gl->renderer_name, sizeof(gl->renderer_name), rn);
    if (vs) og_copy(gl->version_str, sizeof(gl->version_str), vs);
    /* Drain any benign query errors from extension probing. */
    while (gl->glGetError() != 0) {}
    return true;
}
