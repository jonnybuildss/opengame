#ifndef OG_GL_PROCS_H
#define OG_GL_PROCS_H

#include "og/core.h"

#ifdef _WIN32
#define OG_GL_API __stdcall
#else
#define OG_GL_API
#endif

typedef unsigned int GLenum;
typedef unsigned int GLbitfield;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef float GLfloat;
typedef double GLdouble;
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

/* Core OpenGL 3.3 constants (no system GL header dependency). */
#define GL_FALSE 0
#define GL_TRUE 1
#define GL_NONE 0
#define GL_ZERO 0
#define GL_ONE 1

#define GL_DEPTH_BUFFER_BIT 0x00000100u
#define GL_COLOR_BUFFER_BIT 0x00004000u

#define GL_LINES 0x0001u
#define GL_TRIANGLES 0x0004u
#define GL_TRIANGLE_STRIP 0x0005u

#define GL_NEVER 0x0200u
#define GL_LESS 0x0201u
#define GL_LEQUAL 0x0203u
#define GL_GREATER 0x0204u
#define GL_ALWAYS 0x0207u

#define GL_SRC_ALPHA 0x0302u
#define GL_ONE_MINUS_SRC_ALPHA 0x0303u

#define GL_FRONT 0x0404u
#define GL_BACK 0x0405u
#define GL_CW 0x0900u
#define GL_CCW 0x0901u

#define GL_CULL_FACE 0x0B44u
#define GL_DEPTH_TEST 0x0B71u
#define GL_BLEND 0x0BE2u
#define GL_SCISSOR_TEST 0x0C11u
#define GL_UNPACK_ALIGNMENT 0x0CF5u
#define GL_PACK_ALIGNMENT 0x0D05u
#define GL_TEXTURE_2D 0x0DE1u
#define GL_TEXTURE_2D_ARRAY 0x8C1Au

#define GL_POLYGON_OFFSET_FILL 0x8037u
#define GL_MULTISAMPLE 0x809Du
#define GL_CLAMP_TO_BORDER 0x812Du
#define GL_CLAMP_TO_EDGE 0x812Fu
#define GL_REPEAT 0x2901u

#define GL_TEXTURE_BORDER_COLOR 0x1004u
#define GL_TEXTURE_MAG_FILTER 0x2800u
#define GL_TEXTURE_MIN_FILTER 0x2801u
#define GL_TEXTURE_WRAP_S 0x2802u
#define GL_TEXTURE_WRAP_T 0x2803u
#define GL_NEAREST 0x2600u
#define GL_LINEAR 0x2601u
#define GL_NEAREST_MIPMAP_NEAREST 0x2700u
#define GL_LINEAR_MIPMAP_NEAREST 0x2701u
#define GL_LINEAR_MIPMAP_LINEAR 0x2703u

#define GL_BYTE 0x1400u
#define GL_UNSIGNED_BYTE 0x1401u
#define GL_SHORT 0x1402u
#define GL_UNSIGNED_SHORT 0x1403u
#define GL_UNSIGNED_INT 0x1405u
#define GL_FLOAT 0x1406u
#define GL_HALF_FLOAT 0x140Bu

#define GL_DEPTH_COMPONENT 0x1902u
#define GL_RED 0x1903u
#define GL_RG 0x8227u
#define GL_RGB 0x1907u
#define GL_RGBA 0x1908u
#define GL_BGRA 0x80E1u

#define GL_R8 0x8229u
#define GL_RG8 0x822Bu
#define GL_RGB8 0x8051u
#define GL_RGBA8 0x8058u
#define GL_R16F 0x822Du
#define GL_RG16F 0x822Fu
#define GL_RGBA16F 0x881Au
#define GL_R11F_G11F_B10F 0x8C3Au
#define GL_DEPTH_COMPONENT24 0x81A6u
#define GL_DEPTH_COMPONENT32F 0x8CACu

#define GL_VENDOR 0x1F00u
#define GL_RENDERER 0x1F01u
#define GL_VERSION 0x1F02u
#define GL_EXTENSIONS 0x1F03u
#define GL_NUM_EXTENSIONS 0x821Du
#define GL_MAJOR_VERSION 0x821Bu
#define GL_MINOR_VERSION 0x821Cu
#define GL_MAX_SAMPLES 0x8D57u
#define GL_MAX_TEXTURE_SIZE 0x0D33u
#define GL_MAX_ARRAY_TEXTURE_LAYERS 0x88FFu

#define GL_CLIP_DISTANCE0 0x3000u
#define GL_DEPTH_CLAMP 0x864Fu
#define GL_UNIFORM_BUFFER 0x8A11u
#define GL_INVALID_INDEX 0xFFFFFFFFu
#define GL_TIME_ELAPSED 0x88BFu
#define GL_ANY_SAMPLES_PASSED 0x8C2Fu
#define GL_QUERY_RESULT 0x8866u
#define GL_QUERY_RESULT_AVAILABLE 0x8867u

#define GL_TEXTURE0 0x84C0u
#define GL_TEXTURE1 0x84C1u
#define GL_TEXTURE2 0x84C2u
#define GL_TEXTURE3 0x84C3u
#define GL_TEXTURE4 0x84C4u
#define GL_TEXTURE5 0x84C5u
#define GL_TEXTURE6 0x84C6u
#define GL_TEXTURE7 0x84C7u
#define GL_TEXTURE_COMPARE_MODE 0x884Cu
#define GL_TEXTURE_COMPARE_FUNC 0x884Du
#define GL_COMPARE_REF_TO_TEXTURE 0x884Eu

#define GL_ARRAY_BUFFER 0x8892u
#define GL_ELEMENT_ARRAY_BUFFER 0x8893u
#define GL_STATIC_DRAW 0x88E4u
#define GL_DYNAMIC_DRAW 0x88E8u
#define GL_STREAM_DRAW 0x88E0u

#define GL_FRAGMENT_SHADER 0x8B30u
#define GL_VERTEX_SHADER 0x8B31u
#define GL_COMPILE_STATUS 0x8B81u
#define GL_LINK_STATUS 0x8B82u
#define GL_INFO_LOG_LENGTH 0x8B84u

#define GL_READ_FRAMEBUFFER 0x8CA8u
#define GL_DRAW_FRAMEBUFFER 0x8CA9u
#define GL_FRAMEBUFFER 0x8D40u
#define GL_RENDERBUFFER 0x8D41u
#define GL_COLOR_ATTACHMENT0 0x8CE0u
#define GL_DEPTH_ATTACHMENT 0x8D00u
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5u
#define GL_FRAMEBUFFER_SRGB 0x8DB9u
#define GL_TEXTURE_CUBE_MAP_SEAMLESS 0x884Fu

#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FEu
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FFu
#define GL_OUT_OF_MEMORY 0x0505u
#define GL_CONTEXT_LOST 0x0507u

#define OG_GL_FUNCS(F) \
    F(GLenum, glGetError, (void)) \
    F(const GLubyte *, glGetString, (GLenum)) \
    F(const GLubyte *, glGetStringi, (GLenum, GLuint)) \
    F(void, glGetIntegerv, (GLenum, GLint *)) \
    F(void, glGetFloatv, (GLenum, GLfloat *)) \
    F(void, glEnable, (GLenum)) \
    F(void, glDisable, (GLenum)) \
    F(void, glViewport, (GLint, GLint, GLsizei, GLsizei)) \
    F(void, glScissor, (GLint, GLint, GLsizei, GLsizei)) \
    F(void, glClear, (GLbitfield)) \
    F(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    F(void, glClearDepth, (GLdouble)) \
    F(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    F(void, glDepthMask, (GLboolean)) \
    F(void, glDepthFunc, (GLenum)) \
    F(void, glCullFace, (GLenum)) \
    F(void, glFrontFace, (GLenum)) \
    F(void, glBlendFunc, (GLenum, GLenum)) \
    F(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
    F(void, glPolygonOffset, (GLfloat, GLfloat)) \
    F(void, glPixelStorei, (GLenum, GLint)) \
    F(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
    F(void, glDrawBuffer, (GLenum)) \
    F(void, glReadBuffer, (GLenum)) \
    F(void, glDrawBuffers, (GLsizei, const GLenum *)) \
    F(void, glFlush, (void)) \
    F(void, glFinish, (void)) \
    F(void, glGenBuffers, (GLsizei, GLuint *)) \
    F(void, glDeleteBuffers, (GLsizei, const GLuint *)) \
    F(void, glBindBuffer, (GLenum, GLuint)) \
    F(void, glBufferData, (GLenum, GLsizeiptr, const void *, GLenum)) \
    F(void, glBufferSubData, (GLenum, GLintptr, GLsizeiptr, const void *)) \
    F(void, glGenVertexArrays, (GLsizei, GLuint *)) \
    F(void, glDeleteVertexArrays, (GLsizei, const GLuint *)) \
    F(void, glBindVertexArray, (GLuint)) \
    F(void, glEnableVertexAttribArray, (GLuint)) \
    F(void, glDisableVertexAttribArray, (GLuint)) \
    F(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    F(void, glVertexAttribIPointer, (GLuint, GLint, GLenum, GLsizei, const void *)) \
    F(void, glVertexAttribDivisor, (GLuint, GLuint)) \
    F(GLuint, glCreateShader, (GLenum)) \
    F(void, glDeleteShader, (GLuint)) \
    F(void, glShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
    F(void, glCompileShader, (GLuint)) \
    F(void, glGetShaderiv, (GLuint, GLenum, GLint *)) \
    F(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    F(GLuint, glCreateProgram, (void)) \
    F(void, glDeleteProgram, (GLuint)) \
    F(void, glAttachShader, (GLuint, GLuint)) \
    F(void, glLinkProgram, (GLuint)) \
    F(void, glGetProgramiv, (GLuint, GLenum, GLint *)) \
    F(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    F(void, glUseProgram, (GLuint)) \
    F(GLint, glGetUniformLocation, (GLuint, const GLchar *)) \
    F(void, glUniform1i, (GLint, GLint)) \
    F(void, glUniform1f, (GLint, GLfloat)) \
    F(void, glUniform2f, (GLint, GLfloat, GLfloat)) \
    F(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat)) \
    F(void, glUniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) \
    F(void, glUniform3fv, (GLint, GLsizei, const GLfloat *)) \
    F(void, glUniform4fv, (GLint, GLsizei, const GLfloat *)) \
    F(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    F(void, glGenTextures, (GLsizei, GLuint *)) \
    F(void, glDeleteTextures, (GLsizei, const GLuint *)) \
    F(void, glActiveTexture, (GLenum)) \
    F(void, glBindTexture, (GLenum, GLuint)) \
    F(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    F(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    F(void, glTexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    F(void, glTexSubImage3D, \
      (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    F(void, glTexParameteri, (GLenum, GLenum, GLint)) \
    F(void, glTexParameterf, (GLenum, GLenum, GLfloat)) \
    F(void, glTexParameterfv, (GLenum, GLenum, const GLfloat *)) \
    F(void, glGenerateMipmap, (GLenum)) \
    F(void, glGenFramebuffers, (GLsizei, GLuint *)) \
    F(void, glDeleteFramebuffers, (GLsizei, const GLuint *)) \
    F(void, glBindFramebuffer, (GLenum, GLuint)) \
    F(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    F(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
    F(GLenum, glCheckFramebufferStatus, (GLenum)) \
    F(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    F(void, glGenRenderbuffers, (GLsizei, GLuint *)) \
    F(void, glDeleteRenderbuffers, (GLsizei, const GLuint *)) \
    F(void, glBindRenderbuffer, (GLenum, GLuint)) \
    F(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
    F(void, glRenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei)) \
    F(void, glDrawArrays, (GLenum, GLint, GLsizei)) \
    F(void, glDrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei)) \
    F(void, glFramebufferTextureLayer, (GLenum, GLenum, GLuint, GLint, GLint)) \
    F(GLuint, glGetUniformBlockIndex, (GLuint, const GLchar *)) \
    F(void, glUniformBlockBinding, (GLuint, GLuint, GLuint)) \
    F(void, glBindBufferBase, (GLenum, GLuint, GLuint)) \
    F(void, glGenQueries, (GLsizei, GLuint *)) \
    F(void, glDeleteQueries, (GLsizei, const GLuint *)) \
    F(void, glBeginQuery, (GLenum, GLuint)) \
    F(void, glEndQuery, (GLenum)) \
    F(void, glGetQueryObjectuiv, (GLuint, GLenum, GLuint *)) \
    F(void, glGetQueryObjectui64v, (GLuint, GLenum, uint64_t *))

typedef struct {
#define OG_GL_FIELD(ret, name, params) ret (OG_GL_API *name) params;
    OG_GL_FUNCS(OG_GL_FIELD)
#undef OG_GL_FIELD
    int major, minor;
    int max_samples;
    int max_tex_size;
    int max_array_layers;
    float max_anisotropy;
    char renderer_name[128];
    char version_str[64];
} OgGL;

struct OgWindow;
bool og_gl_load(OgGL *gl, struct OgWindow *window);

#endif
