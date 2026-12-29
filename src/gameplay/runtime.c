#include "runtime.h"
#include "building_ui.h"
#include "og/client_updates.h"
#include "og/relay.h"
#include <signal.h>
#include <ctype.h>

volatile sig_atomic_t cl_interrupted;
void cl_on_signal(int sig) { (void)sig; cl_interrupted = 1; }

static bool windows_paths(void) {
    return !strncmp(og_platform_name(), "windows", 7);
}

static void normalize_path(char *out, size_t cap, const char *in) {
    if (!og_copy(out, cap, in)) { out[0] = 0; return; }
    bool win = windows_paths();
    for (char *p = out; *p; p++) {
        if (*p == '\\') *p = '/';
        if (win) *p = (char)tolower((unsigned char)*p);
    }
    size_t n = strlen(out);
    while (n > 1 && out[n-1] == '/') out[--n] = 0;
}

bool same_path(const char *a, const char *b) {
    char x[CL_PATH], y[CL_PATH];
    normalize_path(x, sizeof(x), a);
    normalize_path(y, sizeof(y), b);
    return x[0] && !strcmp(x, y);
}

static bool inside_directory(const char *path, const char *dir) {
    char x[CL_PATH], y[CL_PATH];
    normalize_path(x, sizeof(x), path);
    normalize_path(y, sizeof(y), dir);
    size_t n = strlen(y);
    return n && !strncmp(x, y, n) && x[n] == '/';
}

static bool parent_path(char *path) {
    size_t n = strlen(path);
    while (n && path[n-1] != '/' && path[n-1] != '\\') n--;
    if (!n) return false;
    while (n > 1 && (path[n-1] == '/' || path[n-1] == '\\')) n--;
    path[n] = 0;
    return true;
}

bool active_release(App *a, OgUpdateRelease *release) {
    return og_update_active_release(a->install_dir, NULL, release);
}

/* Detect a managed installation from the executable's ancestry as well as
 * from the configured data directory. */
bool detect_installation(App *a, char *exe, size_t cap) {
    exe[0] = 0;
    bool have_exe = og_executable_path(exe, cap);
    OgUpdateRelease *r = (OgUpdateRelease *)og_alloc(sizeof(*r));
    if (!r) return false;
    bool managed = false;
    if (have_exe && inside_directory(exe, a->install_dir))
        managed = active_release(a, r);
    else if (have_exe && !a->opt.install_dir[0] && active_release(a, r)) {
        /* A standalone launcher follows updates it previously installed. */
        managed = og_release_version_cmp(r->version, OG_VERSION) >= 0 ||
                  (r->previous_version[0] && og_release_version_cmp(r->previous_version, OG_VERSION) >= 0);
    }
    if (!managed && have_exe && !a->opt.install_dir[0]) {
        char parent[CL_PATH];
        og_copy(parent, sizeof(parent), exe);
        /* A Mac application bundle keeps its executable seven levels down. */
        for (int i = 0; i < 8 && parent_path(parent); i++) {
            if (og_update_active_release(parent, NULL, r)) {
                og_copy(a->install_dir, sizeof(a->install_dir), parent);
                managed = true;
                break;
            }
        }
    }
    og_free(r);
    return managed;
}

bool spawn_managed(App *a, const char *exe, int argc, char **argv, bool restart) {
    const char *args[128];
    size_t n = 0;
    char data_copy[CL_PATH];
    og_copy(data_copy, sizeof(data_copy), a->data_dir);
    if (!restart) {
        for (int i = 1; i < argc; i++) {
            if (n >= OG_ARRAY_LEN(args)-8) return false;
            args[n++] = argv[i];
        }
    } else {
        args[n++] = "--data-dir"; args[n++] = data_copy;
        if (a->resume_restart) args[n++] = "--resume";
        else if (a->restart_world[0]) {
            args[n++] = "--load"; args[n++] = a->restart_world;
            if (a->restart_host) args[n++] = "--host";
        }
        if (a->opt.no_audio) args[n++] = "--no-audio";
        if (a->opt.loopback) args[n++] = "--loopback";
        if (a->opt.relay[0]) { args[n++] = "--relay"; args[n++] = a->opt.relay; }
        if (a->opt.internet_address[0]) { args[n++] = "--internet-address"; args[n++] = a->opt.internet_address; }
    }
    args[n++] = "--managed-child";
    args[n++] = a->install_dir;
    return og_spawn(exe, args, n);
}

bool app_restart_updated(App *a) {
    OgUpdateRelease *r = (OgUpdateRelease *)og_alloc(sizeof(*r));
    if (!r) return false;
    bool ok = active_release(a, r);
    if (ok) ok = og_copy(a->active_exe, sizeof(a->active_exe), r->executable) &&
                 og_file_exists(a->active_exe);
    og_free(r);
    if (!ok) {
        app_notice(a, "No verified active version is available for restart.");
        return false;
    }
    if (a->session) {
        OgSessionStats st;
        og_session_stats(a->session, &st);
        bool multiplayer = a->joined || a->hosting || st.connected_peers > 0;
        a->restart_world[0] = 0;
        a->restart_host = false;
        if (multiplayer && st.ready) {
            OgResume resume;
            if (!app_save(a)) return false;
            if (!og_session_prepare_restart(a->session, &resume)) {
                app_notice(a, "Could not prepare this multiplayer world for restart.");
                return false;
            }
            og_copy(resume.world, sizeof(resume.world), a->current_world);
            a->resume_restart = og_resume_write(a->data_dir, &resume);
            app_store_policy(a);
            app_sync_identity(a);
            cl_stream_clear(&a->stream, a->session);
            cl_peer_bridge_detach();
            og_session_destroy(a->session);
            a->session = NULL;
            a->persistence_handle = NULL;
            a->have_persistence = false;
            a->hosting = a->joined = false;
            a->current_world[0] = 0;
        } else {
            if (!a->joined) og_copy(a->restart_world, sizeof(a->restart_world), a->current_world);
            if (!app_close_world(a)) return false;
        }
    }
    a->restart_requested = true;
    a->quit = true;
    return true;
}

static uint64_t file_fingerprint(const char *path) {
    if (!path[0] || !og_file_exists(path)) return 0;
    uint8_t *data = NULL; size_t len = 0;
    if (!og_file_read(path, &data, &len, 65536)) return 1;
    uint8_t hash[32];
    og_hash(hash, data, len);
    og_free(data);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)hash[i] << (i*8);
    return v < 3 ? v+3 : v;
}

void config_paths(App *a, char paths[3][CL_PATH]) {
    paths[0][0] = 0;
    if (a->managed_config[0]) og_path(paths[0], CL_PATH, a->managed_config, "client.cfg");
    og_copy(paths[1], CL_PATH, a->settings_path);
    paths[2][0] = 0;
    og_path(paths[2], CL_PATH, a->assets.live_dir, "client.cfg");
}

void app_config_saved(App *a) {
    a->config_fingerprints[1] = file_fingerprint(a->settings_path);
}

void apply_command_overrides(App *a) {
    if (a->opt.low_spec) {
        a->settings.low_spec = 1;
        a->settings.textures = 0;
        if (a->settings.render_distance > 3) a->settings.render_distance = 3;
        if (a->settings.resolution > 60) a->settings.resolution = 60;
    }
    if (a->opt.render_distance) a->settings.render_distance = a->opt.render_distance;
    if (a->opt.diagnostics) a->settings.diagnostics = 1;
}

void load_config_layer(App *a, int layer, const char *path) {
    uint64_t f = file_fingerprint(path);
    a->config_fingerprints[layer] = f;
    if (!f) return;
    if (layer == 0 && a->releases.signed_releases) {
        uint8_t *data = NULL;
        size_t len = 0;
        bool verified = a->managed_id[0] && og_file_read(path, &data, &len, 65536) &&
                        og_installed_verify_file(a->install_dir, &a->releases, a->managed_id,
                                                 "config/client.cfg", data, len);
        og_free(data);
        if (!verified) {
            app_notice(a, "Managed configuration failed release verification.");
            return;
        }
    }
    char error[160];
    bool saved = layer == 1; /* settings.cfg; people write the other files */
    bool ok = saved ? cl_settings_load_saved(&a->settings, path, error, sizeof(error))
                    : cl_settings_load(&a->settings, path, error, sizeof(error));
    if (!ok) app_notice(a, "Configuration rejected (%.80s): %.90s", path, error);
    else if (error[0]) app_notice(a, "Some saved settings were skipped: %.90s", error);
}

void app_reload(App *a, bool force) {
    bool managed_changed = false;
    OgUpdateRelease *r = (OgUpdateRelease *)og_alloc(sizeof(*r));
    if (r) {
        if (a->use_managed && active_release(a, r)) {
            if ((strcmp(a->assets.managed_dir, r->assets) ||
                 strcmp(a->managed_config, r->config)) && strcmp(a->rejected_managed, r->id)) {
                /* Hot-reload only content this running executable can use. */
                bool usable = r->content_min <= OG_CONTENT_VERSION && r->content_version >= OG_CONTENT_MIN;
                if (usable && a->managed_id[0] && a->releases.signed_releases &&
                    !og_installed_same_runtime(a->install_dir, &a->releases, a->managed_id, r->id))
                    usable = false;
                if (!usable) {
                    og_copy(a->rejected_managed, sizeof(a->rejected_managed), r->id);
                } else if (og_copy(a->assets.managed_dir, sizeof(a->assets.managed_dir), r->assets) &&
                           og_copy(a->managed_config, sizeof(a->managed_config), r->config)) {
                    og_copy(a->managed_version, sizeof(a->managed_version), r->version);
                    og_copy(a->managed_id, sizeof(a->managed_id), r->id);
                    managed_changed = true;
                }
            }
        }
        og_free(r);
    }
    unsigned errors = a->assets.errors;
    cl_audio_lock(&a->audio);
    bool reloaded = cl_assets_reload(&a->assets, force || managed_changed);
    if (reloaded) {
        memset(a->audio.voices, 0, sizeof(a->audio.voices));
        a->audio.ambient_cursor = 0;
    }
    cl_audio_unlock(&a->audio);
    if (reloaded) {
        cl_stream_invalidate(&a->stream);
        if (!force || a->assets.reloads > 1) app_notice(a, "Live assets reloaded.");
    }
    if (a->assets.errors != errors) app_notice(a, "%s", a->assets.status);

    char paths[3][CL_PATH];
    config_paths(a, paths);
    bool changed = false;
    for (int i = 0; i < 3; i++) {
        uint64_t f = file_fingerprint(paths[i]);
        if (f != a->config_fingerprints[i] || (force && f)) {
            load_config_layer(a, i, paths[i]);
            changed = true;
        }
    }
    if (changed) app_apply_settings(a, false);
    else ui_load_locale(a);
}

static bool key_pressed(App *a, ClControl c) {
    return a->ui.in.pressed[a->settings.keys[c]];
}

void process_input(App *a) {
    OgInput *in = &a->ui.in;
    if (in->quit) { a->quit = true; return; }

    if (a->ui.binding >= 0) {
        for (int k = 1; k < OG_KEY_COUNT; k++) {
            if (!in->pressed[k]) continue;
            ClControl c = (ClControl)a->ui.binding;
            if (cl_bind_key(&a->settings, c, k)) {
                a->ui.binding = -1;
                app_apply_settings(a, true);
            } else app_notice(a, "This key cannot be assigned.");
            in->pressed[k] = false;
            break;
        }
        return;
    }

    if (key_pressed(a, CL_ACT_FULLSCREEN)) {
        a->settings.fullscreen = !a->settings.fullscreen;
        app_apply_settings(a, true);
    }

    if (a->screen == SCR_PLAY) {
        if (!in->focused && a->window) {
            if (a->captured) og_window_capture(a->window, false);
            a->captured = false;
            return;
        }
        if (!a->captured && a->window) {
            og_window_capture(a->window, true);
            a->captured = true;
            in->mouse_dx = in->mouse_dy = 0;
        }
        if (building_input(a)) return;
        if (key_pressed(a, CL_ACT_PAUSE) || in->pressed[OG_KEY_ESCAPE]) {
            app_screen(a, SCR_PAUSE); return;
        }
        if (key_pressed(a, CL_ACT_DIAGNOSTICS)) {
            a->settings.diagnostics = !a->settings.diagnostics;
            app_apply_settings(a, true);
        }
        if (city_input(a)) return;
        if (key_pressed(a, CL_ACT_CHAT) || in->pressed[OG_KEY_ENTER]) {
            a->chat_input[0] = 0;
            app_screen(a, SCR_CHAT);
            return;
        }
        float sensitivity = (float)a->settings.sensitivity * .00005f;
        a->yaw -= in->mouse_dx * sensitivity + a->pad.turn_x;
        a->pitch -= (in->mouse_dy * sensitivity - a->pad.turn_y) * (a->settings.invert_y ? -1 : 1);
        const float tau = 6.28318530718f;
        if (a->yaw > tau) a->yaw -= tau;
        if (a->yaw < -tau) a->yaw += tau;
        a->pitch = OG_CLAMP(a->pitch, -1.54f, 1.54f);

        if (key_pressed(a, CL_ACT_JUMP)) a->jump_queued = true;
        if (key_pressed(a, CL_ACT_RESPAWN)) app_respawn(a);

        if (in->pressed[OG_KEY_F5]) {
            if (app_save(a)) {
                const OgContribution *c = og_session_contribution(a->session);
                if (a->joined && c && !c->contribute_storage)
                    app_notice(a, "Local storage is disabled for this joined world.");
                else app_notice(a, "World saved.");
            }
        }
        return;
    }

    if (building_input(a)) return;
    if (city_input(a)) return;
    if (in->pressed[OG_KEY_ESCAPE] || key_pressed(a, CL_ACT_PAUSE)) {
        in->pressed[OG_KEY_ESCAPE] = false;
        if (a->screen == SCR_CONTROLS) app_screen(a, SCR_SETTINGS);
        else if (a->screen == SCR_CONFIRM) {
            a->confirm = CONFIRM_NONE;
            app_screen(a, a->return_screen);
        } else if (a->screen == SCR_PAUSE || a->screen == SCR_CHAT || a->screen == SCR_INVENTORY ||
                 a->screen == SCR_MAP || a->screen == SCR_PHONE || a->screen == SCR_DIALOGUE ||
                 a->screen == SCR_CIV)
            app_screen(a, a->session ? SCR_PLAY : SCR_MAIN);
        else if (a->screen != SCR_MAIN)
            app_screen(a, a->session ? SCR_PAUSE : SCR_MAIN);
        return;
    }
    if (a->screen == SCR_INVENTORY && key_pressed(a, CL_ACT_INVENTORY)) {
        /* Inventory is a menu; avoid closing it while... no text fields exist there. */
        app_screen(a, SCR_PLAY);
    }
}

void poll_messages(App *a) {
    if (!a->session) return;
    char message[192];
    for (int i = 0; i < 32 && og_session_message(a->session, message, sizeof(message)); i++) {
        for (int j = 0; j < 7; j++) {
            memcpy(a->chat[j], a->chat[j+1], sizeof(a->chat[j]));
            a->chat_time[j] = a->chat_time[j+1];
        }
        og_copy(a->chat[7], sizeof(a->chat[7]), message);
        a->chat_time[7] = a->now;
        if (a->opt.headless) fprintf(stdout, "%s\n", message);
    }
    if (og_session_incompatible(a->session) && !a->incompatible_reported) {
        a->incompatible_reported = true;
        OgCompatResult why = og_session_compat_result(a->session);
        if (why == OG_COMPAT_NETWORK || why == OG_COMPAT_SIGNATURE || why == OG_COMPAT_UNSIGNED) {
            app_notice(a, "%s.", og_compat_message(why));
            return;
        }
        if (app_select_release_for_peer(a)) return;
        app_update_check(a, true);
        app_notice(a, "%s. Checking for updates.",
                   why ? og_compat_message(why) : "Incompatible multiplayer version");
    }
}

void sample_diagnostics(App *a) {
    if (a->last_diag > 0 && a->now - a->last_diag < 1) return;
    OgHardware hw;
    memset(&hw, 0, sizeof(hw));
    og_hardware(&hw);
    double elapsed = a->now-a->last_diag;
    if (a->last_diag > 0 && elapsed > 0) {
        a->cpu_percent = OG_MAX(0, (hw.process_cpu_seconds-a->hardware.process_cpu_seconds)/elapsed*100);
        OgMemStats m = og_mem_stats();
        a->allocations_per_second = (uint64_t)((double)(m.allocations-a->last_allocations)/elapsed);
        a->last_allocations = m.allocations;
    } else a->last_allocations = og_mem_stats().allocations;
    a->hardware = hw;
    a->last_diag = a->now;
    if (a->persistence_handle) {
        og_persistence_stats(a->persistence_handle, &a->persistence);
        a->have_persistence = true;
    }
}

bool read_passphrase(char *out, size_t cap) {
    fprintf(stderr, "Enter identity backup passphrase on standard input: ");
    fflush(stderr);
    if (!fgets(out, (int)cap, stdin)) return false;
    size_t n = strlen(out);
    if (n && out[n-1] == '\n') out[--n] = 0;
    else if (n == cap-1) return false;
    if (n && out[n-1] == '\r') out[--n] = 0;
    return n >= 8;
}

int run_relay(App *a) {
    OgRelayConfig c;
    memset(&c, 0, sizeof(c));
    c.port = (uint16_t)(a->opt.has_port ? a->opt.port : OG_DEFAULT_PORT);
    c.loopback_only = a->opt.loopback;
    c.max_clients = (unsigned)a->opt.relay_clients;
    c.bandwidth_kbps = (uint32_t)a->opt.relay_bandwidth;
    OgRelay *relay = og_relay_open(&c);
    if (!relay) { fprintf(stderr, "Could not start relay.\n"); return 1; }
    printf("Relay listening on port %u\n", (unsigned)og_relay_port(relay));
    fflush(stdout);
    double start = og_time();
    long long frames = 0;
    while (!cl_interrupted) {
        og_relay_poll(relay);
        frames++;
        if (a->opt.has_frames && frames >= a->opt.frames) break;
        if (a->opt.has_seconds && og_time()-start >= a->opt.seconds) break;
        og_sleep_ms(2);
    }
    if (a->opt.diagnostics) {
        OgRelayStats s;
        memset(&s, 0, sizeof(s));
        og_relay_stats(relay, &s);
        printf("Relay clients=%u forwarded_packets=%llu forwarded_bytes=%llu rejected_packets=%llu\n",
               s.clients, (unsigned long long)s.forwarded_packets,
               (unsigned long long)s.forwarded_bytes, (unsigned long long)s.rejected_packets);
    }
    og_relay_close(relay);
    return 0;
}

/* The graphics card draws if the player wants that and it can. */
static void choose_renderer(App *a) {
    ClRenderer *r = &a->renderer;
    r->quality = a->settings.low_spec ? CL_QUALITY_LOW : a->settings.graphics_quality;
    if (!a->window || !a->settings.use_opengl) {
        a->gpu_failed = false;
        cl_renderer_detach_window(r);
    } else if (!r->gpu && !a->gpu_failed) {
        a->gpu_failed = !cl_renderer_attach_window(r, a->window, &a->assets.materials);
        if (!a->gpu_failed) return;
        fprintf(stderr, "OpenGL 3.3 is not available, so the processor draws the game.\n");
        if (a->now > 0) app_notice(a, "This computer has no OpenGL 3.3, so the processor draws the game.");
    }
}

/* The graphics card has been too slow for a while. */
void lower_quality(App *a) {
    a->slow_time = 0;
    if (a->settings.low_spec || a->settings.graphics_quality <= CL_QUALITY_LOW) return;
    a->settings.graphics_quality--;
    a->renderer.gpu_ms = 0;
    a->renderer.dynamic_scale = 1;
    app_apply_settings(a, true);
    app_notice(a, "Graphics quality was lowered so the game runs smoothly.");
}

/* Called between two frames. */
bool resize_renderer(App *a) {
    choose_renderer(a);
    int w = a->opt.width, h = a->opt.height;
    if (a->window) og_window_size(a->window, &w, &h);
    if (w <= 0 || h <= 0) return a->renderer.pixels != NULL;
    /* Bound presentation memory on very large displays. */
    if (w > 1920 || h > 1080) {
        float scale = OG_MIN(1920.0f/(float)w, 1080.0f/(float)h);
        w = (int)((float)w*scale); h = (int)((float)h*scale);
    }
    float scale = (float)a->settings.resolution/100.0f;
    if (a->settings.dynamic_resolution) {
        if (a->renderer.dynamic_scale <= 0) a->renderer.dynamic_scale = 1;
        scale *= a->renderer.dynamic_scale;
    } else a->renderer.dynamic_scale = 1;
    return cl_renderer_resize(&a->renderer, w, h, scale);
}

