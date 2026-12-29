#include "app.h"
#include "og/civ.h"
#include "building_ui.h"
#include "og/client_updates.h"
#include "og/session_ext.h"
#include "pad.h"
#include <stdarg.h>

void app_notice(App *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->notice, sizeof(a->notice), fmt, ap);
    va_end(ap);
    a->notice_until = a->now + 6;
    if (a->opt.headless) fprintf(stderr, "%s\n", a->notice);
}

void app_screen(App *a, AppScreen screen) {
    if (a->screen != screen) {
        a->ui.focus = 0;
        a->ui.scroll = 0;
        a->ui.count = 0;
        a->ui.follow_focus = false;
        a->ui.selected_field = NULL;
    }
    a->screen = screen;
    a->ui.binding = -1;
    a->ui.keyboard_activate = false;
    a->ui.in.mouse_pressed[0] = false;
    a->ui.in.mouse_pressed[1] = false;
    a->ui.in.mouse_pressed[2] = false;
    a->ui.in.text_len = 0;
    a->ui.in.text[0] = 0;
    a->jump_queued = false;
    if (screen == SCR_LOAD || screen == SCR_SAVES) app_refresh_worlds(a);
    bool capture = screen == SCR_PLAY && a->window && a->ui.in.focused;
    if (a->window && capture != a->captured) og_window_capture(a->window, capture);
    a->captured = capture;
}

static bool world_path(App *a, const char *relative, char *out) {
    return og_path(out, CL_PATH, a->data_dir, relative);
}

typedef struct {
    App *a;
    const char *parent;
    uint64_t bytes;
    int depth;
} Scan;

static uint64_t directory_size(const char *path, int depth);

static bool size_entry(void *user, const char *name, bool is_dir) {
    Scan *s = (Scan *)user;
    char path[CL_PATH];
    if (!og_path(path, sizeof(path), s->parent, name)) return true;
    if (is_dir) s->bytes += directory_size(path, s->depth + 1);
    else {
        uint64_t size = 0;
        if (og_file_size(path, &size)) s->bytes += size;
    }
    return true;
}

static uint64_t directory_size(const char *path, int depth) {
    if (depth > 8) return 0;
    Scan s = {NULL, path, 0, depth};
    og_list_dir(path, size_entry, &s);
    return s.bytes;
}

static bool has_entries(void *user, const char *name, bool is_dir) {
    (void)name; (void)is_dir;
    *(bool *)user = true;
    return false;
}

static bool list_world(void *user, const char *name, bool is_dir) {
    Scan *s = (Scan *)user;
    App *a = s->a;
    if (!is_dir || a->world_count >= (int)OG_ARRAY_LEN(a->worlds)) return true;
    if (!og_text_valid(name, 64, false) || strchr(name, '/') || strchr(name, '\\')) return true;
    SavedWorld *saved = &a->worlds[a->world_count];
    memset(saved, 0, sizeof(*saved));
    snprintf(saved->dir, sizeof(saved->dir), "%s/%s", s->parent, name);
    char path[CL_PATH], meta[CL_PATH];
    if (!world_path(a, saved->dir, path) || !og_path(meta, sizeof(meta), path, "client-world.txt")) return true;

    /* Persistence deletion may leave an empty directory behind. */
    bool nonempty = false;
    og_list_dir(path, has_entries, &nonempty);
    if (!nonempty) return true;

    /* Metadata avoids opening every persistence store just to display a menu. */
    uint8_t *data = NULL; size_t len = 0;
    if (og_file_read(meta, &data, &len, 512)) {
        char text[513];
        memcpy(text, data, len); text[len] = 0;
        char *nl = strchr(text, '\n');
        if (nl) {
            *nl = 0;
            if (og_text_valid(text, sizeof(saved->name), false)) {
                og_copy(saved->name, sizeof(saved->name), text);
                saved->valid = true;
                cl_parse_seed(nl + 1, &saved->seed);
            }
        }
        og_free(data);
    }
    if (!saved->valid) og_copy(saved->name, sizeof(saved->name), name);
    a->world_count++;
    return true;
}

void app_refresh_worlds(App *a) {
    a->world_count = 0;
    static const char *parents[] = {"worlds", "replicas"};
    for (int i = 0; i < 2; i++) {
        char path[CL_PATH];
        if (!world_path(a, parents[i], path)) continue;
        Scan s = {a, parents[i], 0, 0};
        og_list_dir(path, list_world, &s);
    }
    if (a->selected_world >= a->world_count) a->selected_world = 0;
}

static void write_world_metadata(App *a, const char *relative) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    if (!w) return;
    char path[CL_PATH], meta[CL_PATH], text[160];
    if (!world_path(a, relative, path) || !og_path(meta, sizeof(meta), path, "client-world.txt")) return;
    int n = snprintf(text, sizeof(text), "%s\n%llu\n", w->name, (unsigned long long)w->seed);
    if (n > 0 && (size_t)n < sizeof(text)) og_file_write_atomic(meta, text, (size_t)n, false);
}

static uint64_t disk_allowance(App *a, const char *current) {
    uint64_t total = (uint64_t)a->settings.disk_mb * 1024 * 1024;
    uint64_t used = 0;
    app_refresh_worlds(a);
    for (int i = 0; i < a->world_count; i++) {
        if (current && !strcmp(current, a->worlds[i].dir)) continue;
        char path[CL_PATH];
        if (world_path(a, a->worlds[i].dir, path)) used += directory_size(path, 0);
    }
    static const char *extra[] = {"backups", "cache"};
    for (int i = 0; i < 2; i++) {
        char path[CL_PATH];
        if (world_path(a, extra[i], path)) used += directory_size(path, 0);
    }
    return used < total ? total - used : 1;
}

uint64_t app_disk_remaining(App *a) {
    return disk_allowance(a, NULL);
}

static void session_config(App *a, OgSessionConfig *c, const char *relative) {
    og_session_config_defaults(c);
    c->port = (uint16_t)(a->opt.has_port ? a->opt.port : a->settings.port);
    c->loopback_only = a->settings.loopback_only || a->opt.loopback;
    c->discovery = a->settings.discovery != 0;
    c->unattended = a->opt.headless;
    c->disk_limit = disk_allowance(a, relative);
    c->tick_rate = (unsigned)a->settings.tick_rate;
    c->use_relay = false;
    const char *relay = a->opt.relay[0] ? a->opt.relay : a->settings.relay_address;
    if (relay[0] && og_addr_parse(relay, OG_DEFAULT_PORT, &c->relay)) c->use_relay = true;
    c->internet = a->settings.internet != 0;
    const char *outside = a->opt.internet_address[0] ? a->opt.internet_address : a->settings.internet_address;
    if (outside[0] && !c->loopback_only)
        og_addr_parse(outside, c->port ? c->port : OG_DEFAULT_PORT, &c->outside);
    if (a->compat.network.name[0]) {
        a->compat.policy = a->policy_raw;
        a->compat.policy_len = a->policy_len;
        c->compat = &a->compat;
    }
}

static OgContribution contribution(const ClSettings *s) {
    OgContribution c;
    memset(&c, 0, sizeof(c));
    c.contribute_compute = s->contribute_compute != 0;
    c.contribute_storage = s->contribute_storage != 0;
    c.relay = s->relay != 0;
    c.cpu_percent = (unsigned)s->cpu_percent;
    c.memory_mb = (uint32_t)s->contribution_memory;
    c.storage_mb = (uint32_t)s->contribution_storage;
    c.upload_kbps = (uint32_t)s->upload_kbps;
    c.download_kbps = (uint32_t)s->download_kbps;
    c.worker_threads = (unsigned)s->worker_threads;
    c.peer_updates = s->peer_updates != 0;
    return c;
}

static void update_config(App *a, OgUpdateConfig *c) {
    /* The defaults carry the key compiled into this executable. Settings can
     * change where updates come from, never who may sign them. */
    og_update_config_defaults(c, a->install_dir);
    if (a->settings.update_source[0]) og_copy(c->source_url, sizeof(c->source_url), a->settings.update_source);
    og_copy(c->mirror_url, sizeof(c->mirror_url), a->settings.update_mirror);
    c->automatic = a->settings.auto_update && !a->opt.no_updates;
    c->auto_download = a->settings.auto_download != 0;
    c->peer_sharing = a->settings.peer_updates != 0;
    c->poll_seconds = (unsigned)a->settings.update_poll;
    c->download_kbps = (uint32_t)a->settings.download_kbps;
    c->upload_kbps = (uint32_t)a->settings.upload_kbps;
}

bool app_create_updater(App *a) {
    if (a->updater) return true;
    if (a->opt.no_updates) {
        a->update.state = OG_UPDATE_DISABLED;
        og_copy(a->update.message, sizeof(a->update.message), "Updates disabled by command line");
        return false;
    }
    OgUpdateConfig c;
    update_config(a, &c);
    a->updater = og_update_create(&c);
    if (!a->updater) {
        a->update.state = OG_UPDATE_ERROR;
        og_copy(a->update.message, sizeof(a->update.message), "Could not initialize updater");
    }
    return a->updater != NULL;
}

/* Shared initialization hook used by main.c. */
void app_init_updater(App *a) {
    /* Opening the game may have started a check already. Keep that updater: it
     * can still be downloading, and a second one could not take its lock. */
    bool checked = a->updater != NULL;
    if (!app_create_updater(a)) return;
    if (a->settings.auto_update && !checked) app_update_check(a, false);
    a->last_update_check = og_time();
}

void app_apply_settings(App *a, bool persist) {
    ClSettings *s = &a->settings;
    if (!cl_settings_validate(s)) {
        app_notice(a, "Settings are invalid; previous values were not saved.");
        return;
    }
    og_mem_limit((size_t)s->ram_mb * 1024 * 1024);
    cl_audio_volumes(&a->audio, (float)s->volume / 100, (float)s->effects_volume / 100,
                     (float)s->music_volume / 100, (float)s->ambient_volume / 100);
    a->renderer.textures = s->textures && !s->low_spec;
    a->renderer.low_spec = s->low_spec != 0;
    if (a->stream.low_spec != (s->low_spec != 0)) {
        a->stream.low_spec = s->low_spec != 0;
        cl_stream_invalidate(&a->stream);
    }
    if (a->window) og_window_fullscreen(a->window, s->fullscreen != 0);
    if (a->session) {
        OgContribution c = contribution(s);
        og_session_set_contribution(a->session, &c);
        if (a->persistence_handle)
            og_persistence_set_limit(a->persistence_handle, disk_allowance(a, a->current_world));
    }
    if (a->updater) {
        OgUpdateConfig c;
        update_config(a, &c);
        og_update_configure(a->updater, &c);
    }
    ui_load_locale(a);
    if (persist) {
        if (!cl_settings_save(s, a->settings_path)) app_notice(a, "Could not save settings.");
        else app_config_saved(a);
    }
}

static void free_world(OgWorld *w) {
    if (!w) return;
    og_world_free(w);
    og_free(w);
}

static OgWorld *new_world(void) {
    OgWorld *w = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    if (w && !og_world_alloc(w)) { og_free(w); return NULL; }
    return w;
}

static void reset_player(App *a) {
    city_reset(a);
    building_reset(a);
    a->player_ready = false;
    a->accumulator = 0;
    a->jump_queued = false;
    memset(&a->target, 0, sizeof(a->target));
    cl_entities_clear(&a->entities);
    memset(a->chat, 0, sizeof(a->chat));
    og_wipe(a->generated_invite, sizeof(a->generated_invite));
    a->invite_limit = 0;
    a->internet_reported = OG_ROUTER_OFF;
}

static void attach_session(App *a, OgSession *s, OgPersistence *p, const char *relative, bool joined) {
    a->session = s;
    a->persistence_handle = p;
    a->hosting = false;
    a->joined = joined;
    a->incompatible_reported = false;
    a->metadata_written = false;
    og_copy(a->current_world, sizeof(a->current_world), relative);
    reset_player(a);
    OgContribution c = contribution(&a->settings);
    og_session_set_contribution(s, &c);
    cl_peer_bridge_attach(s, a->updater);
    a->last_save = og_time();
    a->selected = OG_MAT_WOOD;
    if (!joined) {
        write_world_metadata(a, relative);
        a->metadata_written = true;
    }
    {
        char path[CL_PATH];
        if (world_path(a, "last-world.txt", path))
            og_file_write_atomic(path, relative, strlen(relative), false);
    }
    app_screen(a, SCR_PLAY);
}

bool app_quick_play(App *a) {
    if (a->session) return false;
    app_refresh_worlds(a);
    char path[CL_PATH];
    uint8_t *data = NULL;
    size_t len = 0;
    if (world_path(a, "last-world.txt", path) && og_file_read(path, &data, &len, 95)) {
        char last[96];
        memcpy(last, data, len);
        last[len] = 0;
        og_free(data);
        for (int i = 0; i < a->world_count; i++) {
            if (!strcmp(a->worlds[i].dir, last)) {
                char dir[96];
                og_copy(dir, sizeof(dir), last);
                if (app_load(a, dir)) return true;
                break;
            }
        }
    }
    app_refresh_worlds(a);
    for (int i = 0; i < a->world_count; i++) {
        char dir[96];
        og_copy(dir, sizeof(dir), a->worlds[i].dir);
        if (app_load(a, dir)) return true;
    }
    if (a->world_count > 0) {
        /* Preserve existing saves if none could be opened. */
        app_notice(a, "Could not open a saved world. Use Create world to start a new city.");
        return false;
    }
    uint64_t seed = 0;
    if (!og_random(&seed, sizeof(seed))) seed = 42;
    return app_create(a, "My City", seed);
}

static bool unique_world_name(App *a, const char *name) {
    app_refresh_worlds(a);
    for (int i = 0; i < a->world_count; i++)
        if (!strcmp(a->worlds[i].name, name)) return false;
    return true;
}

static bool store_new_world(App *a, OgWorld *w) {
    char id[33], relative[96], path[CL_PATH];
    og_hex_encode(w->id, 16, id);
    snprintf(relative, sizeof(relative), "worlds/%s", id);
    if (!world_path(a, relative, path)) return false;
    if (og_file_exists(path)) {
        /* Importing an existing world creates an independent copy. */
        if (!og_random(w->id, sizeof(w->id))) return false;
        og_hex_encode(w->id, 16, id);
        snprintf(relative, sizeof(relative), "worlds/%s", id);
        if (!world_path(a, relative, path) || og_file_exists(path)) return false;
    }
    OgSessionConfig c;
    session_config(a, &c, relative);
    OgPersistence *p = og_persistence_create(path, w, c.disk_limit);
    if (!p) {
        app_notice(a, "Could not create world storage; check the disk budget.");
        return false;
    }
    if (a->compat.network.name[0]) og_binding_claim(path, &a->compat.network, &a->compat.release, NULL);
    OgSession *s = og_session_create(w, p, &a->identity, &c);
    if (!s) {
        og_persistence_close(p);
        app_notice(a, "Could not start the world session.");
        return false;
    }
    attach_session(a, s, p, relative, false);
    return true;
}

bool app_create(App *a, const char *name, uint64_t seed) {
    if (a->session) { app_notice(a, "Leave the current world first."); return false; }
    if (!og_text_valid(name, 48, false)) { app_notice(a, "Enter a world name of 1 to 47 bytes."); return false; }
    if (!unique_world_name(a, name)) { app_notice(a, "A world with that name already exists."); return false; }
    OgWorld *w = (OgWorld *)og_calloc(1, sizeof(OgWorld));
    if (!w) return false;
    if (!og_world_init(w, name, seed, &a->identity)) { og_free(w); return false; }
    w->access = (uint8_t)OG_CLAMP(a->create_access, 0, 3);
    double start = og_time();
    bool ok = store_new_world(a, w);
    a->load_ms = (og_time() - start) * 1000;
    free_world(w);
    return ok;
}

bool app_load(App *a, const char *which) {
    if (a->session) { app_notice(a, "Leave the current world first."); return false; }
    app_refresh_worlds(a);
    int found = -1;
    for (int i = 0; i < a->world_count; i++) {
        if (!strcmp(a->worlds[i].dir, which)) { found = i; break; }
    }
    if (found < 0) {
        for (int i = 0; i < a->world_count; i++) {
            const char *slash = strchr(a->worlds[i].dir, '/');
            if (!strcmp(a->worlds[i].name, which) || (slash && !strcmp(slash + 1, which))) {
                if (found >= 0) {
                    app_notice(a, "Several worlds match; load using the saved directory.");
                    return false;
                }
                found = i;
            }
        }
    }
    if (found < 0) { app_notice(a, "World not found: %.120s", which); return false; }
    char relative[96], path[CL_PATH];
    og_copy(relative, sizeof(relative), a->worlds[found].dir);
    if (!world_path(a, relative, path)) return false;
    if (a->compat.network.name[0]) {
        OgWorldBinding b;
        int bound = og_binding_read(path, &b);
        if (bound < 0 || (bound > 0 && !og_equal(b.network, a->compat.network.id, 32))) {
            app_notice(a, "This world belongs to a different multiplayer network.");
            return false;
        }
    }
    uint16_t format = og_persistence_format(path);
    if (format > OG_SAVE_READ_MAX) {
        if (app_select_release_for_save(a, relative, format)) return false;
        app_notice(a, "This world was saved by a newer version of OpenGame.");
        return false;
    }
    OgSessionConfig c;
    session_config(a, &c, relative);
    OgWorld *w = new_world();
    if (!w) return false;
    double start = og_time();
    OgPersistence *p = og_persistence_open(path, w, c.disk_limit);
    if (!p) {
        free_world(w);
        app_notice(a, "Could not load world. The save may be damaged or inaccessible.");
        return false;
    }
    if (a->compat.network.name[0]) og_binding_claim(path, &a->compat.network, &a->compat.release, NULL);
    OgPersistenceStats ps;
    og_persistence_stats(p, &ps);
    OgSession *s = og_session_create(w, p, &a->identity, &c);
    free_world(w);
    if (!s) {
        og_persistence_close(p);
        app_notice(a, "Could not open world with the current player identity.");
        return false;
    }
    a->load_ms = (og_time() - start) * 1000;
    attach_session(a, s, p, relative, false);
    if (ps.recovered) app_notice(a, "World recovered from a backup or interrupted save.");
    return true;
}

static bool join_common(App *a, const char *address, bool public_world) {
    if (a->session) { app_notice(a, "Leave the current world first."); return false; }
    if (!og_text_valid(address, 1024, false)) { app_notice(a, "Enter an invitation or address."); return false; }

    /* If a previous connection reported incompatibility, check for an update
     * before attempting another connection. */
    if (a->incompatible_reported && !a->opt.no_updates) app_update_check(a, true);
    if (a->compat.network.signed_releases && !a->local.verified) {
        app_notice(a, "Multiplayer is unavailable: %.140s", a->local.error);
        return false;
    }

    uint8_t hash[32];
    char hex[33], relative[96], path[CL_PATH];
    og_hash(hash, address, strlen(address));
    og_hex_encode(hash, 16, hex);
    snprintf(relative, sizeof(relative), "replicas/%s", hex);
    if (!world_path(a, relative, path)) return false;
    OgSessionConfig c;
    session_config(a, &c, relative);
    /* Joining clients use an ephemeral local port unless explicitly requested. The
     * address on the internet belongs to the port of a host. */
    if (!a->opt.has_port) {
        c.port = 0;
        c.outside = (OgAddr){0, 0};
    }
    double start = og_time();
    OgSession *s = public_world ? og_session_join_public(address, &a->identity, path, &c) :
                                  og_session_join(address, &a->identity, path, &c);
    a->load_ms = (og_time() - start) * 1000;
    if (!s) {
        app_update_check(a, false);
        app_notice(a, "Could not join. Check the invitation or address; an update check was requested.");
        return false;
    }
    attach_session(a, s, NULL, relative, true);
    if (!og_copy(a->join_address, sizeof(a->join_address), address)) a->join_address[0] = 0;
    a->join_was_public = public_world;
    og_wipe(hash, sizeof(hash));
    return true;
}

bool app_resume_session(App *a) {
    OgResume r;
    if (a->session || !og_resume_take(a->data_dir, &r)) return false;
    bool ok = false;
    if (r.retry) {
        ok = join_common(a, r.invitation, r.retry == 2);
    } else if (r.hosting || og_is_zero(r.host_key, 32)) {
        ok = app_load(a, r.world);
        if (ok && r.hosting) ok = app_host(a);
    } else {
        char path[CL_PATH];
        bool safe = (!strncmp(r.world, "worlds/", 7) || !strncmp(r.world, "replicas/", 9)) &&
                    !strstr(r.world, "..") && !strchr(r.world, '\\');
        if (safe && world_path(a, r.world, path)) {
            OgSessionConfig c;
            session_config(a, &c, r.world);
            OgSession *s = NULL;
            for (int i = 0; i < 20 && !s; i++) {
                s = og_session_resume(&r, &a->identity, path, &c);
                if (!s) og_sleep_ms(100);
            }
            if (s) {
                attach_session(a, s, NULL, r.world, true);
                ok = true;
            }
        }
    }
    og_wipe(&r, sizeof(r));
    if (ok) app_notice(a, "Rejoined the world after restarting.");
    return ok;
}

bool app_join(App *a, const char *invitation) { return join_common(a, invitation, false); }
bool app_join_public(App *a, const char *address) { return join_common(a, address, true); }

static int host_port(const App *a) { return a->opt.has_port ? a->opt.port : a->settings.port; }

bool app_host(App *a) {
    if (!a->session) return false;
    if (a->hosting) return true;
    if (a->compat.network.signed_releases && !a->local.verified) {
        app_notice(a, "Multiplayer is unavailable: %.140s", a->local.error);
        return false;
    }
    if (!og_session_host(a->session, (uint16_t)host_port(a))) {
        app_notice(a, "Could not host world: %.140s", og_session_status(a->session));
        return false;
    }
    a->hosting = true;
    app_notice(a, "World is now hosting multiplayer.");
    return true;
}

const char *app_internet_text(const App *a, int *forward) {
    OgRouterState state = og_session_internet(a->session, NULL);
    *forward = 0;
    if (state == OG_ROUTER_OFF) return "";
    if (state == OG_ROUTER_ASKING) return "Asking your router to let friends on the internet in...";
    if (state == OG_ROUTER_OPEN) return "Friends can join over the internet.";
    if (a->settings.relay_address[0] || a->opt.relay[0]) return "Friends on the internet can join through the relay.";
    if (state == OG_ROUTER_SHARED)
        return "Your router has no internet address of its own, so friends on the internet need a relay.";
    if (state == OG_ROUTER_BLOCKED)
        return "This computer does not let the game talk to your router. On a Mac, allow OpenGame in the "
               "system settings under Privacy & Security, Local Network.";
    *forward = host_port(a);
    return "Your router does not let friends on the internet in. Turn on UPnP in the router, or forward "
           "this port to this computer and enter your internet address in the network settings:";
}

bool app_internet_pending(const App *a) {
    OgRouterState state = og_session_internet(a->session, NULL);
    return state == OG_ROUTER_ASKING || state == OG_ROUTER_BLOCKED;
}

void app_report_internet(App *a) {
    OgRouterState state = og_session_internet(a->session, NULL);
    if (state == OG_ROUTER_ASKING || state == a->internet_reported) return;
    a->internet_reported = state;
    int forward;
    const char *text = app_internet_text(a, &forward);
    if (forward) fprintf(stderr, "%s UDP %d\n", text, forward);
    else if (text[0]) fprintf(stderr, "%s\n", text);
}

static void submit_position(App *a) {
    if (a->civ.travel_to) return;
    if (a->city.returning) {
        OgMember *m = city_member(a);
        OgWorld *w = a->session ? og_session_world(a->session) : NULL;
        if (m && w) {
            OgVec3 p = og_city_safe_position(w, og_world_spawn(w));
            if (hypot(m->x - p.x, m->z - p.z) > 1.0 && a->city.return_time < 3.0) return;
        }
        a->city.returning = false;
    }
    if (a->session && a->player_ready && !a->opt.dedicated)
        og_session_move(a->session, a->body.position,
                        a->city.driving ? a->city.car_yaw : a->city.body_yaw, a->pitch);
}

void app_submit_position(App *a) { submit_position(a); }

bool app_save(App *a) {
    if (!a->session) return true;
    if (a->city.preview_saved) {
        /* Screenshot previews do not change the saved player. */
        a->last_save = og_time();
        return true;
    }
    submit_position(a);
    OgSessionStats stats;
    memset(&stats, 0, sizeof(stats));
    og_session_stats(a->session, &stats);
    const OgContribution *c = og_session_contribution(a->session);
    if (c && !c->contribute_storage && (!stats.coordinator || a->joined)) {
        /* Respect the player's decision not to store another player's world. */
        a->last_save = og_time();
        return true;
    }
    double start = og_time();
    bool ok = og_session_save(a->session);
    a->save_ms = (og_time() - start) * 1000;
    a->last_save = og_time();
    if (a->persistence_handle) {
        og_persistence_stats(a->persistence_handle, &a->persistence);
        a->have_persistence = true;
    }
    if (!ok) app_notice(a, "Saving failed: %.150s", og_session_status(a->session));
    return ok;
}

bool app_close_world(App *a) {
    if (!a->session) return true;
    if (a->city.preview_saved) {
        OgMember *m = city_member(a);
        if (m) {
            *m = a->city.preview_original;
            a->body.position = (OgVec3){m->x, m->y, m->z};
            a->previous_position = a->body.position;
        }
        a->city.preview_saved = false;
        a->city.driving = m ? m->life.driving != 0 : false;
    }
    OgSessionStats stats;
    memset(&stats, 0, sizeof(stats));
    og_session_stats(a->session, &stats);
    bool saved = true;
    if (stats.ready) saved = app_save(a);
    if (!saved) return false;
    const OgContribution *contribution = og_session_contribution(a->session);
    if (a->joined && stats.coordinator && contribution && !contribution->contribute_storage && stats.replicas == 0)
        app_notice(a, "Closed a world that was only in memory. No connected player had enabled storage contribution.");
    app_sync_identity(a);
    app_store_policy(a);
    cl_stream_clear(&a->stream, a->session);
    cl_peer_bridge_detach();
    og_session_destroy(a->session);
    a->session = NULL;
    a->persistence_handle = NULL;
    a->have_persistence = false;
    a->hosting = a->joined = false;
    a->current_world[0] = 0;
    a->upgrade_answered[0] = 0;
    a->upgrade_consented = false;
    og_wipe(a->join_address, sizeof(a->join_address));
    reset_player(a);
    app_screen(a, SCR_MAIN);
    app_refresh_worlds(a);
    return true;
}

bool app_delete_world(App *a, int index) {
    if (index < 0 || index >= a->world_count) return false;
    char relative[96], path[CL_PATH], meta[CL_PATH];
    og_copy(relative, sizeof(relative), a->worlds[index].dir);
    if (a->session && !strcmp(a->current_world, relative)) {
        app_notice(a, "Leave this world before deleting it.");
        return false;
    }
    if (!world_path(a, relative, path) || !og_path(meta, sizeof(meta), path, "client-world.txt")) return false;
    bool ok = og_persistence_delete(path);
    if (ok && og_file_exists(meta)) ok = og_file_remove(meta);
    app_refresh_worlds(a);
    app_notice(a, ok ? "World deleted." : "Could not delete world.");
    return ok;
}

bool app_export_world(App *a, const char *path) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    if (!w || !path || !*path) { app_notice(a, "Open a world and enter an export path."); return false; }
    bool ok = og_world_export(w, path);
    app_notice(a, ok ? "World exported." : "World export failed.");
    return ok;
}

bool app_import_world(App *a, const char *path) {
    if (a->session) { app_notice(a, "Leave the current world before importing."); return false; }
    OgWorld *w = new_world();
    if (!w) return false;
    bool ok = path && *path && og_world_import(w, path) && og_world_validate(w);
    if (!ok) {
        free_world(w);
        app_notice(a, "Could not import world; the file is missing or invalid.");
        return false;
    }
    if (og_world_member(w, a->identity.public_key) < 0) {
        free_world(w);
        app_notice(a, "The imported world does not include your player identity.");
        return false;
    }
    if (!unique_world_name(a, w->name)) {
        char base[48];
        og_copy(base, sizeof(base), w->name);
        /* Keep the imported name distinct and within the UTF-8-safe limit. */
        size_t n = strlen(base);
        if (n > 36) {
            n = 36;
            while (n && ((unsigned char)base[n] & 0xc0) == 0x80) n--;
            base[n] = 0;
        }
        for (int i = 2; i < 1000; i++) {
            snprintf(w->name, sizeof(w->name), "%s (%d)", base, i);
            if (unique_world_name(a, w->name)) break;
        }
    }
    ok = store_new_world(a, w);
    free_world(w);
    if (ok) app_notice(a, "World imported.");
    return ok;
}

bool app_restore_backup(App *a) {
    if (!a->session) { app_notice(a, "Open a world to restore its backup."); return false; }
    if (!a->persistence_handle) {
        app_notice(a, "Leave and reload this replica before restoring its backup.");
        return false;
    }
    char relative[96];
    og_copy(relative, sizeof(relative), a->current_world);
    if (!app_close_world(a)) return false;
    char path[CL_PATH];
    if (!world_path(a, relative, path)) return false;
    OgWorld *w = new_world();
    if (!w) return false;
    OgPersistence *p = og_persistence_open(path, w, disk_allowance(a, relative));
    bool ok = p && og_persistence_restore_backup(p, w);
    if (p) og_persistence_close(p);
    free_world(w);
    bool loaded = app_load(a, relative);
    app_notice(a, ok ? "Previous checkpoint restored." : "No backup checkpoint could be restored.");
    return ok && loaded;
}

static bool read_passphrase_valid(const char *p) {
    return p && strlen(p) >= 8 && strlen(p) <= 1024;
}

bool app_identity_backup(App *a, const char *path, const char *passphrase) {
    if (!path || !*path || !read_passphrase_valid(passphrase)) {
        app_notice(a, "Enter a backup path and a passphrase of at least 8 characters.");
        return false;
    }
    if (!strcmp(path, a->identity_path)) {
        app_notice(a, "Choose a backup path different from the active identity file.");
        return false;
    }
    bool ok = og_identity_backup(&a->identity, path, passphrase);
    app_notice(a, ok ? "Encrypted identity backup written." : "Identity backup failed.");
    return ok;
}

bool app_identity_restore(App *a, const char *path, const char *passphrase, bool force) {
    if (a->session) { app_notice(a, "Leave the current world before restoring an identity."); return false; }
    if (!force && og_file_exists(a->identity_path)) {
        app_notice(a, "An identity already exists. Use --force to replace it.");
        return false;
    }
    OgIdentity restored;
    memset(&restored, 0, sizeof(restored));
    bool ok = og_identity_restore(&restored, path, passphrase);
    if (ok) ok = og_identity_save(&restored, a->identity_path);
    if (ok) {
        og_wipe(&a->identity, sizeof(a->identity));
        a->identity = restored;
        og_copy(a->player_name, sizeof(a->player_name), restored.name);
    }
    og_wipe(&restored, sizeof(restored));
    app_notice(a, ok ? "Identity restored." : "Identity restoration failed.");
    return ok;
}

bool app_rotate_identity(App *a) {
    if (!a->session) { app_notice(a, "Open a world before rotating your identity key."); return false; }
    if (a->rotation_pending) { app_notice(a, "A key rotation is already pending."); return false; }
    OgIdentity replacement;
    memset(&replacement, 0, sizeof(replacement));
    char pending[CL_PATH];
    bool ok = og_identity_generate(&replacement, a->identity.name) &&
              og_path(pending, sizeof(pending), a->data_dir, "identity-rotation.key") &&
              og_identity_save(&replacement, pending);
    if (ok) ok = og_session_rotate_identity(a->session, &replacement);
    if (ok) {
        a->pending_identity = replacement;
        a->rotation_pending = true;
        app_sync_identity(a);
        app_notice(a, "Identity key rotation requested.");
    } else {
        if (og_path(pending, sizeof(pending), a->data_dir, "identity-rotation.key"))
            og_file_remove(pending);
        app_notice(a, "Identity key rotation failed.");
    }
    og_wipe(&replacement, sizeof(replacement));
    return ok;
}

void app_sync_identity(App *a) {
    if (!a->session) return;
    const OgIdentity *current = og_session_identity(a->session);
    if (!current) return;
    if (a->rotation_pending && og_equal(current->public_key, a->pending_identity.public_key, 32)) {
        if (og_identity_save(&a->pending_identity, a->identity_path)) {
            char pending[CL_PATH];
            og_wipe(&a->identity, sizeof(a->identity));
            a->identity = a->pending_identity;
            og_wipe(&a->pending_identity, sizeof(a->pending_identity));
            a->rotation_pending = false;
            if (og_path(pending, sizeof(pending), a->data_dir, "identity-rotation.key"))
                og_file_remove(pending);
            app_notice(a, "Identity key rotated and saved.");
        }
    }
}

void app_update_check(App *a, bool force) {
    if (!a->updater || a->opt.no_updates) return;
    og_update_check(a->updater, force);
    a->last_update_check = og_time();
}

static bool held(App *a, ClControl c) {
    return a->ui.in.down[a->settings.keys[c]];
}

static OgMember *local_member(App *a) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    if (!w) return NULL;
    const OgIdentity *id = og_session_identity(a->session);
    int i = og_world_member(w, id ? id->public_key : a->identity.public_key);
    return i >= 0 ? &w->members[i] : NULL;
}

void app_respawn(App *a) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    if (!w) return;
    if (a->city.driving) {
        app_notice(a, "Get out of the car before returning to the starting point.");
        return;
    }
    OgVec3 p = og_world_spawn(w);
    /* Search nearby positions if the spawn point has been built over. */
    if (og_body_blocked(w, p, .3, 1.75)) {
        bool found = false;
        for (int r = 1; r <= 4 && !found; r++)
            for (int dz = -r; dz <= r && !found; dz++)
                for (int dx = -r; dx <= r && !found; dx++) {
                    OgVec3 q = {p.x + dx, 0, p.z + dz};
                    q.y = og_world_height(w, q.x, q.z);
                    if (!og_body_blocked(w, q, .3, 1.75)) { p = q; found = true; break; }
                }
    }
    p = og_city_safe_position(w, og_world_spawn(w));
    OgAction act;
    memset(&act, 0, sizeof(act));
    act.type = OG_ACT_RETURN_HOME;
    if (!og_session_action(a->session, &act)) {
        app_notice(a, "Could not return to the starting point.");
        return;
    }
    og_body_init(&a->body, p);
    a->previous_position = p;
    a->city.returning = true;
    a->city.return_time = 0;
}

static void initialize_player(App *a) {
    if (!a->session || a->player_ready) return;
    OgSessionStats stats;
    memset(&stats, 0, sizeof(stats));
    og_session_stats(a->session, &stats);
    if (!stats.ready) return;
    OgWorld *w = og_session_world(a->session);
    if (!w) return;
    OgMember *m = local_member(a);
    if (!m) return;
    OgVec3 p = og_city_safe_position(w, (OgVec3){m->x, m->y, m->z});
    if (m->life.driving) p = (OgVec3){m->x, m->y, m->z};
    og_body_init(&a->body, p);
    a->previous_position = p;
    a->yaw = m->yaw;
    a->pitch = m->pitch;
    if (w->tick == 0 && a->yaw == 0 && a->pitch == 0) {
        a->yaw = -.20f;
        a->pitch = -.08f;
    }
    if (a->opt.has_yaw) { a->yaw = a->opt.yaw; a->opt.has_yaw = false; }
    if (a->opt.has_pitch) { a->pitch = a->opt.pitch; a->opt.has_pitch = false; }
    if (a->opt.screenshot[0]) {
        const char *view = a->opt.preview;
        if (view[0]) {
            a->city.preview_saved = true;
            a->city.preview_original = *m;
        }
        OgVec3 q = a->body.position;
        bool move = true;
        if (!strcmp(view, "street")) {
            q = (OgVec3){5.5, 8, 12.0};
            a->yaw = -.10f;
        } else if (!strcmp(view, "interior")) {
            OgBuilding b;
            if (og_city_building(w->seed, 0, 0, 0, &b)) {
                q = og_city_point(&b, -0.5, 4.5);
                a->yaw = og_city_inward_yaw(&b);
            }
        } else if (!strcmp(view, "park")) {
            q = (OgVec3){120, 8, 20};
            a->yaw = 0;
        } else if (!strcmp(view, "countryside")) {
            q = (OgVec3){0, 0, 355};
            a->yaw = 3.14159265f;
        } else if (!strcmp(view, "drive")) {
            OgCar car;
            if (og_city_parked_car(w->seed, 0, 0, 0, &car)) {
                m->life.has_car = 1; m->life.driving = 1;
                m->life.car_x = 0; m->life.car_z = 0; m->life.car_slot = 0;
                q = (OgVec3){-1.85, 8, 30};
                a->yaw = 0;
            }
        } else move = false;
        if (move) {
            q.y = og_world_height(w, q.x, q.z);
            /* Otherwise the game would soon bring the player back from there. */
            m->x = q.x; m->y = q.y; m->z = q.z; m->yaw = a->yaw;
            og_body_init(&a->body, q);
            a->previous_position = q;
            a->pitch = -.08f;
        }
        if (a->opt.has_yaw) { a->yaw = a->opt.yaw; }
        if (a->opt.has_pitch) { a->pitch = a->opt.pitch; }
        if (!strcmp(view, "map")) app_screen(a, SCR_MAP);
        if (!strcmp(view, "phone")) app_screen(a, SCR_PHONE);
        a->city.has_hour_override = a->opt.has_hour;
        a->city.hour_override = a->opt.hour;
        a->city.has_weather_override = a->opt.has_weather;
        a->city.weather_override = a->opt.weather;
    }
    a->player_ready = true;
    city_start(a);
    if (!a->metadata_written) {
        write_world_metadata(a, a->current_world);
        a->metadata_written = true;
    }
}

static uint64_t player_entity_id(const uint8_t key[32]) {
    uint64_t id = 1469598103934665603ULL;
    for (int i = 0; i < 32; i++) { id ^= key[i]; id *= 1099511628211ULL; }
    return id ? id : 1;
}

static void sync_entities(App *a, double dt) {
    OgPlayerView players[OG_MAX_MEMBERS];
    size_t n = og_session_players(a->session, players, OG_MAX_MEMBERS);
    if (n > OG_MAX_MEMBERS) n = OG_MAX_MEMBERS;
    ClEntities *e = &a->entities;
    for (uint32_t i = 0; i < e->count;) {
        bool found = false;
        for (size_t j = 0; j < n; j++)
            if (players[j].online && !players[j].local && player_entity_id(players[j].key) == e->id[i])
                found = true;
        if (!found) cl_entity_destroy(e, e->id[i]);
        else i++;
    }
    for (size_t j = 0; j < n; j++) {
        OgPlayerView *p = &players[j];
        if (!p->online || p->local) continue;
        uint64_t id = player_entity_id(p->key);
        int i = cl_entity_find(e, id);
        if (i < 0) {
            if (!cl_entity_create(e, id)) continue;
            i = cl_entity_find(e, id);
        }
        cl_entity_set_transform(e, id, p->position, p->yaw);
        e->mask[i] |= CL_COMP_CHARACTER | CL_COMP_OWNER;
        memcpy(e->owner[i], p->key, 32);
        og_copy(e->name[i], sizeof(e->name[i]), p->name);
        OgVec3 *v = &e->position[i];
        double dx = p->position.x - v->x, dy = p->position.y - v->y, dz = p->position.z - v->z;
        double dist = sqrt(dx*dx + dy*dy + dz*dz);
        if (dist > 12) *v = p->position;
        else {
            double t = 1 - exp(-12 * dt);
            v->x += dx*t; v->y += dy*t; v->z += dz*t;
        }
        if (dist > .03) e->animation[i] += (float)(dt * 10);
        else e->animation[i] = 0;
    }
}

static OgVec3 eye_position(App *a) {
    OgVec3 p = a->body.position;
    p.y += 1.6;
    return p;
}

static void update_target(App *a) {
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    memset(&a->target, 0, sizeof(a->target));
    if (!w || !a->player_ready) return;
    OgVec3 eye = eye_position(a);
    OgVec3 dir = cl_direction(a->yaw, a->pitch);
    a->target = og_world_raycast(w, eye, dir, 6.0);

    /* Small vegetation has no collision, but can still be collected by aiming
     * at it. Test a small bounding volume around nearby plants. */
    double limit = a->target.hit ? a->target.distance : 6.0;
    int32_t cx = og_chunk_of(eye.x), cz = og_chunk_of(eye.z);
    for (int dz = -1; dz <= 1; dz++) {
        for (int dx = -1; dx <= 1; dx++) {
            ClChunk *c = cl_stream_find(&a->stream, cx + dx, cz + dz);
            if (!c || !c->ready) continue;
            for (int i = 0; i < c->terrain.object_count; i++) {
                OgObject o = c->terrain.objects[i];
                if (o.type != OG_OBJ_GRASS && o.type != OG_OBJ_FLOWER) continue;
                if (og_world_edit(w, OG_EDIT_OBJECT, o.x, 0, o.z)) continue;
                const OgEdit *terrain = og_world_edit(w, OG_EDIT_TERRAIN, o.x, 0, o.z);
                if (terrain) o.y = terrain->height;
                OgAABB b = {{o.x + .25, o.y, o.z + .25}, {o.x + .75, o.y + .55, o.z + .75}};
                double d; int normal[3];
                if (og_ray_aabb(eye, dir, b, limit, &d, normal)) {
                    limit = d;
                    memset(&a->target, 0, sizeof(a->target));
                    a->target.hit = true;
                    a->target.distance = d;
                    a->target.x = o.x; a->target.z = o.z;
                    a->target.kind = OG_EDIT_OBJECT;
                    a->target.object = o;
                    a->target.material = o.type == OG_OBJ_FLOWER ? OG_MAT_FLOWER : OG_MAT_LEAVES;
                    a->target.point = (OgVec3){eye.x + dir.x*d, eye.y + dir.y*d, eye.z + dir.z*d};
                }
            }
        }
    }
}

void app_refresh_target(App *a) { update_target(a); }

bool app_interact(App *a, bool place) {
    if (!a->session || !a->player_ready) return false;
    OgWorld *w = og_session_world(a->session);
    if (!w) return false;
    update_target(a);
    OgHit *h = &a->target;
    if (!h->hit) return false;
    OgAction act;
    memset(&act, 0, sizeof(act));
    ClSoundId sound = CL_SND_COLLECT;
    if (place) {
        act.type = OG_ACT_PLACE;
        act.material = (uint8_t)a->selected;
        if (h->kind == OG_EDIT_TERRAIN) {
            act.x = (int32_t)floor(h->point.x);
            act.z = (int32_t)floor(h->point.z);
            double ground = og_world_height(w, act.x + .5, act.z + .5);
            act.y = (int32_t)floor(ground + .5);
            if (act.y + 1 <= ground) act.y++;
        } else {
            act.x = h->x + h->nx;
            act.y = h->y + h->ny;
            act.z = h->z + h->nz;
            if (h->kind == OG_EDIT_OBJECT) {
                /* Use the actual surface point, since object hits store anchors. */
                act.x = (int32_t)floor(h->point.x + h->nx * .51);
                act.y = (int32_t)floor(h->point.y + h->ny * .51);
                act.z = (int32_t)floor(h->point.z + h->nz * .51);
                if (h->ny > 0) act.y = (int32_t)ceil(h->point.y - .001);
                if (h->ny < 0) act.y = (int32_t)floor(h->point.y + .001) - 1;
            }
        }
        if (act.material == OG_MAT_AIR || act.material >= OG_MAT_COUNT) return false;
        OgMember *m = local_member(a);
        if (m && !m->inventory[act.material]) {
            app_notice(a, "No %s in inventory.", cl_material_name(act.material));
            cl_audio_play(&a->audio, CL_SND_ERROR, .5f, 0);
            return false;
        }
        if (act.material != OG_MAT_WATER) {
            OgAABB b = {{act.x, act.y, act.z}, {act.x+1.0, act.y+1.0, act.z+1.0}};
            OgVec3 p = a->body.position;
            OgAABB body = {{p.x-.3, p.y, p.z-.3}, {p.x+.3, p.y+1.75, p.z+.3}};
            if (og_aabb_intersect(b, body)) {
                app_notice(a, "Cannot place a block inside yourself.");
                return false;
            }
        }
        sound = CL_SND_PLACE;
    } else if (h->kind == OG_EDIT_BLOCK || h->kind == OG_EDIT_BUILD) {
        act.type = OG_ACT_REMOVE;
        act.x = h->x; act.y = h->y; act.z = h->z;
    } else if (h->kind == OG_EDIT_OBJECT) {
        act.type = OG_ACT_COLLECT;
        act.x = h->object.x; act.z = h->object.z;
        if (h->object.type == OG_OBJ_HOUSE) {
            app_notice(a, "Houses cannot be collected.");
            return false;
        }
    } else {
        act.type = OG_ACT_DIG;
        act.x = h->x; act.z = h->z;
        sound = CL_SND_DIG;
    }
    submit_position(a);
    bool ok = og_session_action(a->session, &act);
    if (ok) cl_audio_play(&a->audio, sound, .7f, 0);
    else {
        const char *status = og_session_status(a->session);
        app_notice(a, "Action failed%s%.140s", status && *status ? ": " : ".", status && *status ? status : "");
        cl_audio_play(&a->audio, CL_SND_ERROR, .5f, 0);
    }
    return ok;
}

void app_tick(App *a, double dt) {
    if (!a->session) return;
    initialize_player(a);
    if (a->player_ready && !a->opt.dedicated) {
        OgWorld *w = og_session_world(a->session);
        OgMember *m = local_member(a);
        bool driving = a->city.driving || (m && m->life.driving);
        if (driving) {
            a->previous_position = a->body.position;
            a->jump_queued = false;
            city_tick(a, dt);
            submit_position(a);
        } else {
            double forward = 0, side = 0, pace = 1;
            bool jump = false;
            if (a->screen == SCR_PLAY && (a->ui.in.focused || !a->window)) {
                forward = (held(a, CL_ACT_FORWARD) ? 1 : 0) - (held(a, CL_ACT_BACK) ? 1 : 0);
                side = (held(a, CL_ACT_RIGHT) ? 1 : 0) - (held(a, CL_ACT_LEFT) ? 1 : 0);
                if (forward == 0 && side == 0) { /* a stick can also walk slowly */
                    forward = a->pad.move_y;
                    side = a->pad.move_x;
                    pace = hypot(forward, side);
                }
                jump = held(a, CL_ACT_JUMP) || a->jump_queued;
            }
            a->jump_queued = false;
            double len = sqrt(forward*forward + side*side);
            if (len > 0) { forward /= len; side /= len; }
            bool flying = building_flying(a);
            bool sprint = held(a, CL_ACT_SPRINT) && (!m || m->life.energy > 0);
            double speed = flying ? 6.0 : (sprint ? 7.0 : 3.6);
            bool swimming = a->body.position.y < -.3;
            if (swimming && !flying) speed *= .65;
            double fx = sin(a->yaw), fz = cos(a->yaw);
            double rx = -cos(a->yaw), rz = sin(a->yaw);
            speed *= pace;
            double mx = (fx*forward + rx*side) * speed;
            double mz = (fz*forward + rz*side) * speed;
            a->previous_position = a->body.position;
            bool was_grounded = a->body.grounded;
            double fall = a->body.velocity.y;
            if (flying && w) {
                OgVec3 p = a->body.position, q = p;
                q.x += mx * dt;
                if (og_coord_valid((int32_t)floor(q.x), (int32_t)floor(q.z)) &&
                    !og_body_blocked(w, q, .3, 1.75)) p.x = q.x;
                q = p;
                q.z += mz * dt;
                if (og_coord_valid((int32_t)floor(q.x), (int32_t)floor(q.z)) &&
                    !og_body_blocked(w, q, .3, 1.75)) p.z = q.z;
                double dy = 0;
                bool up = jump;
                if (up) dy = 4.0 * dt;
                else if (held(a, CL_ACT_SPRINT)) dy = -4.0 * dt;
                if (dy != 0) {
                    q = p;
                    q.y += dy;
                    double ground = og_world_height(w, q.x, q.z);
                    if (q.y < ground + .35) q.y = ground + .35;
                    if (q.y > 2000) q.y = 2000;
                    if (!og_body_blocked(w, q, .3, 1.75)) p.y = q.y;
                }
                a->body.position = p;
                a->body.velocity.x = a->body.velocity.y = a->body.velocity.z = 0;
                a->body.grounded = false;
            } else if (w) {
                og_body_step(w, &a->body, mx, mz, jump, dt);
            }
            if (swimming && !flying && jump && a->body.position.y < .1)
                a->body.velocity.y = OG_MAX(a->body.velocity.y, 4.0);
            if (jump && was_grounded && !a->body.grounded && !flying)
                cl_audio_play(&a->audio, CL_SND_JUMP, .55f, 0);
            if (!was_grounded && a->body.grounded && fall < -5) {
                cl_audio_play(&a->audio, CL_SND_LAND, .55f, 0);
                app_bump(a, .4f, .15f);
            }
            double dx = a->body.position.x - a->previous_position.x;
            double dz = a->body.position.z - a->previous_position.z;
            if (a->body.grounded) {
                a->step_distance += sqrt(dx*dx + dz*dz);
                if (a->step_distance > 1.8) {
                    a->step_distance = 0;
                    cl_audio_play(&a->audio, CL_SND_STEP, .4f, 0);
                }
            }
            city_tick(a, dt);
            submit_position(a);
        }
    }
    if (a->city.returning) a->city.return_time += dt;
    if (a->player_ready && !a->opt.dedicated && !a->city.pending_vehicle && !a->city.returning && !a->civ.travel_to) {
        /* Recover if the authority rejected movement, without fighting normal
         * network latency. */
        OgMember *m = local_member(a);
        if (m) {
            double dx = m->x - a->body.position.x, dy = m->y - a->body.position.y;
            double dz = m->z - a->body.position.z;
            double error = sqrt(dx * dx + dy * dy + dz * dz);
            if (error > (a->city.driving ? 8.0 : 4.0)) a->city.correction_time += dt;
            else a->city.correction_time = 0;
            if (a->city.correction_time > .5) {
                OgVec3 p = {m->x, m->y, m->z};
                og_body_init(&a->body, p);
                a->previous_position = p;
                a->city.car_speed = 0;
                if (a->city.driving) a->city.car_yaw = m->yaw;
                a->city.correction_time = 0;
            }
        }
    }
    sync_entities(a, dt);
    if (a->player_ready && !a->opt.dedicated) building_tick(a, dt);
    a->ticks++;
}

void app_render(App *a, double alpha) {
    ClRenderer *r = &a->renderer;
    if (!r->pixels) return;
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    if (w && a->player_ready) {
        alpha = OG_CLAMP(alpha, 0, 1);
        OgVec3 feet = {
            a->previous_position.x + (a->body.position.x-a->previous_position.x)*alpha,
            a->previous_position.y + (a->body.position.y-a->previous_position.y)*alpha,
            a->previous_position.z + (a->body.position.z-a->previous_position.z)*alpha
        };
        ClCamera cam;
        city_camera(a, feet, &cam);
        float hour = city_hour(a);
        r->hour = hour;
        r->seed = w->seed;
        r->weather = CL_WEATHER_CLEAR;
        if (a->city.has_weather_override) r->weather = a->city.weather_override;
        else if (w->civ && w->civ->rng) r->weather = w->civ->countries[og_country_at(feet.x, feet.z)].weather;
        if (hour >= 7 && hour < 18) r->night = 0;
        else if (hour >= 18 && hour < 20) r->night = (hour-18)/2;
        else if (hour >= 5 && hour < 7) r->night = 1-(hour-5)/2;
        else r->night = 1;
        float distance = (float)(a->settings.render_distance * 16 + 8);
        cl_renderer_begin(r, &cam, distance, a->now);
        if (!r->gpu && cam.position.y < 0) {
            r->fog_color = 0x286f80;
            for (size_t i = 0; i < (size_t)r->scene_width * (size_t)r->scene_height; i++)
                r->scene[i] = r->fog_color;
        }
        for (int pass = 0; pass < 2; pass++) {
            if (a->stream.chunks) {
                for (int i = 0; i < CL_MAX_CHUNKS; i++) {
                    ClChunk *c = &a->stream.chunks[i];
                    if (!c->used || !c->ready) continue;
                    cl_renderer_chunk(r, &c->mesh, c->cx, c->cz, &a->assets.materials, pass == 1);
                }
            }
            if (pass == 0) city_render_entities(a, feet);
            if (pass == 1) building_render(a, true);
        }
        cl_renderer_end(r);
    } else if (r->gpu) {
        cl_renderer_menu_backdrop(r, a->now);
    } else {
        /* Menu backdrop: an original city skyline at dusk. */
        for (int y = 0; y < r->height; y++) {
            float t = (float)y / (float)r->height;
            for (int x = 0; x < r->width; x++) {
                float u = (float)x / (float)r->width;
                int rr = (int)(30 + 190*t), gg = (int)(55 + 120*t), bb = (int)(100 + 65*t);
                uint32_t color = ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
                int col = (int)(u * 28);
                uint64_t h = og_mix64((uint64_t)col + 71);
                float top = .25f + (float)(h % 100) / 300.0f;
                if (t > top) {
                    color = 0x52677e;
                    if ((x / 5) % 3 == 0 && (y / 7) % 3 == 0) color = 0x71869a;
                }
                int front = (int)(u * 19 + .4f);
                uint64_t q = og_mix64((uint64_t)front + 191);
                float top2 = .48f + (float)(q % 100) / 350.0f;
                if (t > top2) {
                    color = 0x29394d;
                    if ((x % 12) > 4 && (x % 12) < 8 && (y % 14) > 4 && (y % 14) < 9)
                        color = ((x/12 + y/14 + front) % 3 == 0) ? 0xd8bd86 : 0x3b5068;
                }
                if (t > .88f) color = 0x202a36;
                r->pixels[(size_t)y*(size_t)r->width + (size_t)x] = color;
            }
        }
    }
    cl_renderer_ui_begin(r);
    ui_draw(a);
}
