#ifndef OG_PLATFORM_GL_CONTEXT_H
#define OG_PLATFORM_GL_CONTEXT_H

#include "og/platform.h"

/* Internal OpenGL 3.3 Core context interface implemented by each platform window backend.
 * All functions fail safely and leave software presentation working when OpenGL is
 * unavailable or rejects a 3.3 Core context. */
bool og_window_gl_create(OgWindow *w);
void og_window_gl_destroy(OgWindow *w);
bool og_window_gl_make_current(OgWindow *w);
void og_window_gl_swap(OgWindow *w);
void og_window_gl_size(OgWindow *w, int *width, int *height);
void og_window_gl_swap_interval(OgWindow *w, int interval);
void *og_window_gl_proc(OgWindow *w, const char *name);

#endif
