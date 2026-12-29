#ifndef OG_PLATFORM_GL_CONTEXT_H
#define OG_PLATFORM_GL_CONTEXT_H

#include "og/platform.h"

/* OpenGL 3.3 Core in a window of the game. When creating it fails, or after destroying
 * it, og_window_present() shows pictures in the same window again. */
bool og_window_gl_create(OgWindow *w);
void og_window_gl_destroy(OgWindow *w);
bool og_window_gl_make_current(OgWindow *w);
void og_window_gl_swap(OgWindow *w);
void *og_window_gl_proc(OgWindow *w, const char *name);

#endif
