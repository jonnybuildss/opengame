#include "runtime.h"
#include <math.h>

/* Opening the game brings it up to date first. Nothing here may keep the game
 * from starting: unless a verified update is ready in time, the version already
 * on this computer runs, and the download continues while the player plays. */

#define VIEW_WIDTH 480
#define VIEW_HEIGHT 170
#define VIEW_MARGIN 24
#define VIEW_DELAY 2.0 /* seconds; most checks end sooner, and a window would only flicker */

static void view_text(uint32_t *pixels, int y, int scale, const char *text, uint32_t color) {
    cl_font_draw(pixels, VIEW_WIDTH, VIEW_HEIGHT, VIEW_MARGIN, y, text, strlen(text), scale, color);
}

static void view_bar(uint32_t *pixels, int x, int width, uint32_t color) {
    for (int row = 98; row < 108; row++)
        for (int col = x; col < x + width; col++) pixels[row * VIEW_WIDTH + col] = color;
}

static void view_draw(OgWindow *window, uint32_t *pixels, const OgUpdateStatus *s) {
    const int width = VIEW_WIDTH - 2 * VIEW_MARGIN, block = 60;
    for (int i = 0; i < VIEW_WIDTH * VIEW_HEIGHT; i++) pixels[i] = 0x142131;
    view_text(pixels, 24, 3, "OpenGame", 0xfff1cc);
    view_bar(pixels, VIEW_MARGIN, width, 0x243c55);
    if (s->state == OG_UPDATE_DOWNLOADING && s->total) {
        char text[64];
        snprintf(text, sizeof(text), "Updating to version %s", s->version);
        view_text(pixels, 66, 2, text, 0xdce6d9);
        double part = (double)s->downloaded / (double)s->total;
        view_bar(pixels, VIEW_MARGIN, (int)(OG_CLAMP(part, 0, 1) * width), 0x65c3df);
    } else {
        view_text(pixels, 66, 2, "Checking for updates", 0xdce6d9);
        double sweep = fmod(og_time(), 1.6) / 1.6;
        view_bar(pixels, VIEW_MARGIN + (int)(sweep * (width - block)), block, 0x65c3df);
    }
    view_text(pixels, 130, 2, "Press Escape to play now", 0x81948b);
    og_window_present(window, pixels, VIEW_WIDTH, VIEW_HEIGHT);
}

void app_close_launch_window(App *a) {
    if (a->launch_window) og_window_destroy(a->launch_window);
    a->launch_window = NULL;
}

/* Decide whether opening the game should go on waiting for the updater. Both
 * times are in seconds: since the game was opened, and since anything last
 * happened. The player can also end the wait with a key press. */
static bool keep_waiting(const OgUpdateStatus *s, double elapsed, double idle) {
    if (s->state == OG_UPDATE_CHECKING) return elapsed < 8;
    return idle < 8 && elapsed < 60;
}

/* Returns false if the player closed the game instead of waiting. Otherwise the
 * window stays open until the game has one of its own: only a process that owns
 * the window in front may open another in front. */
static bool wait_for_updater(App *a, OgUpdateStatus *s) {
    OgUpdateStatus last;
    double start = og_time(), changed = start;
    uint32_t *pixels = NULL;
    bool opened = false, play = true;
    og_update_status(a->updater, &last);
    for (;;) {
        /* Once the updater is no longer busy its status is final, so ask first. */
        bool busy = og_update_busy(a->updater);
        og_update_status(a->updater, s);
        if (!busy) break;
        double now = og_time();
        if (s->state != last.state || s->downloaded != last.downloaded) changed = now;
        last = *s;
        if (!keep_waiting(s, now - start, now - changed)) break;
        if (cl_interrupted) { play = false; break; }

        if (!opened && (s->state == OG_UPDATE_DOWNLOADING || now - start >= VIEW_DELAY)) {
            opened = true;
            pixels = og_alloc((size_t)VIEW_WIDTH * VIEW_HEIGHT * sizeof(*pixels));
            if (pixels) a->launch_window = og_window_create("OpenGame - Update", VIEW_WIDTH, VIEW_HEIGHT, true);
        }
        if (a->launch_window) {
            OgInput in;
            memset(&in, 0, sizeof(in));
            og_window_poll(a->launch_window, &in);
            if (in.quit) { play = false; break; }
            if (in.pressed[OG_KEY_ESCAPE] || in.pressed[OG_KEY_ENTER] || in.pressed[OG_KEY_SPACE]) break;
            view_draw(a->launch_window, pixels, s);
        }
        og_sleep_ms(15);
    }
    og_free(pixels);
    return play;
}

/* Settings are normally loaded once the version to run is known. */
static void load_preferences(App *a) {
    static const char *const files[] = {"settings.cfg", "live/client.cfg"};
    char path[CL_PATH];
    /* This copy stays the launcher after updates, so both files can contain
     * settings that were added later. */
    for (size_t i = 0; i < OG_ARRAY_LEN(files); i++)
        if (og_path(path, sizeof(path), a->data_dir, files[i]) && og_file_exists(path))
            (void)cl_settings_load_saved(&a->settings, path, NULL, 0);
}

LaunchUpdate app_launch_update(App *a) {
    const AppOptions *o = &a->opt;
    /* A managed child was started by a process that has just done this. */
    if (o->managed_child[0] || o->no_relaunch || o->headless || o->screenshot[0]) return LAUNCH_CONTINUE;

    LaunchUpdate result = LAUNCH_CONTINUE;
    const int usual_limit = a->settings.download_kbps;
    load_preferences(a);
    /* The default speed limit keeps downloads from disturbing play, but the player
     * is waiting for this one. app_apply_settings restores the limit when the game
     * starts. A limit that the player chose always applies. */
    if (a->settings.download_kbps == usual_limit) a->settings.download_kbps = 0;
    if (a->settings.auto_update && a->settings.auto_download &&
        app_create_updater(a) && og_update_check(a->updater, true)) {
        OgUpdateStatus s;
        if (!wait_for_updater(a, &s)) result = LAUNCH_QUIT;
        else if (s.state == OG_UPDATE_STAGED && app_install_at_launch(a)) result = LAUNCH_UPDATED;
    }
    cl_settings_defaults(&a->settings);
    return result;
}
