/* Linked into a copy of the game so that test_launch can open it on a machine
 * without a display. The game's own window code and trusted key each live in a
 * separate object file of og_engine, so defining them here replaces them. */
#include "og/platform.h"
#include "og/updates.h"
#include "../src/platform/gl_context.h"
#include <stdlib.h>

struct OgWindow {
    const char *kind;
    int width, height;
    bool shown;
};

/* Append one line, "<kind>-<event> <executable>", to the log of the test. */
static void record(const OgWindow *w, const char *event) {
    char exe[4096];
    const char *path = getenv("OG_TEST_LOG");
    FILE *f = path && og_executable_path(exe, sizeof(exe)) ? fopen(path, "ab") : NULL;
    if (!f) return;
    fprintf(f, "%s-%s %s\n", w->kind, event, exe);
    fclose(f);
}

bool og_update_trusted_key(uint8_t key[32]) {
    const char *hex = getenv("OG_TEST_KEY");
    return hex && og_hex_decode(hex, key, 32);
}

OgWindow *og_window_create(const char *title, int width, int height) {
    OgWindow *w = og_calloc(1, sizeof(*w));
    if (!w) return NULL;
    w->kind = strstr(title, "Update") ? "update" : strstr(title, "Error") ? "error" : "game";
    w->width = width;
    w->height = height;
    record(w, "opened");
    return w;
}

void og_window_destroy(OgWindow *w) {
    if (!w) return;
    record(w, "closed");
    og_free(w);
}

void og_window_poll(OgWindow *w, OgInput *input) {
    const char *press = getenv("OG_TEST_PRESS"), *file = getenv("OG_TEST_QUIT_FILE");
    memset(input, 0, sizeof(*input));
    input->focused = true;
    if (!strcmp(w->kind, "error")) input->quit = true;
    /* Play until the updater has written this file. */
    if (file && *file && !strcmp(w->kind, "game") && og_file_exists(file)) input->quit = true;
    if (!press || strcmp(w->kind, "update")) return;
    if (!strcmp(press, "escape")) input->pressed[OG_KEY_ESCAPE] = true;
    if (!strcmp(press, "close")) input->quit = true;
}

void og_window_present(OgWindow *w, const uint32_t *pixels, int width, int height) {
    if (!pixels || width <= 0 || height <= 0 || w->shown) return;
    w->shown = true;
    record(w, "shown");
}

void og_window_size(OgWindow *w, int *width, int *height) {
    *width = w->width;
    *height = w->height;
}

void og_window_capture(OgWindow *w, bool captured) { (void)w; (void)captured; }
void og_window_fullscreen(OgWindow *w, bool fullscreen) { (void)w; (void)fullscreen; }
bool og_clipboard_get(char *out, size_t cap) { if (cap) out[0] = 0; return false; }
bool og_clipboard_set(const char *text) { (void)text; return false; }

bool og_window_gl_create(OgWindow *w) { (void)w; return false; }
void og_window_gl_destroy(OgWindow *w) { (void)w; }
bool og_window_gl_make_current(OgWindow *w) { (void)w; return false; }
void og_window_gl_swap(OgWindow *w) { (void)w; }
void og_window_gl_size(OgWindow *w, int *width, int *height) { og_window_size(w, width, height); }
void og_window_gl_swap_interval(OgWindow *w, int interval) { (void)w; (void)interval; }
void *og_window_gl_proc(OgWindow *w, const char *name) { (void)w; (void)name; return NULL; }
