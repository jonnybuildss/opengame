#include "runtime.h"
#include "building_ui.h"
#include <stdarg.h>
#include "pad.h"

static char last_error[768];
static bool graphical_run = true;
static bool updater_stuck;

static void report_error(const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vsnprintf(last_error, sizeof(last_error), format, ap);
    va_end(ap);
    fputs(last_error, stderr);
}

static void show_error(void) {
    const int width = 720, height = 320;
    char message[1400], dir[CL_PATH], path[CL_PATH];
    const char *error = last_error[0] ? last_error : "OpenGame could not start or continue.\n";
    snprintf(message, sizeof(message), "%s", error);
    if (og_data_dir(dir, sizeof(dir)) && og_mkdirs(dir) &&
        og_path(path, sizeof(path), dir, "last-error.txt"))
        og_file_write_atomic(path, error, strlen(error), true);

    OgWindow *window = og_window_create("OpenGame - Error", width, height, true);
    if (!window) return;
    uint32_t *pixels = (uint32_t *)malloc((size_t)width * height * sizeof(uint32_t));
    if (!pixels) { og_window_destroy(window); return; }
    for (int i = 0; i < width * height; i++) pixels[i] = 0x18332f;
    const char *title = "OpenGame encountered a problem";
    cl_font_draw(pixels, width, height, 24, 24, title, strlen(title), 2, 0xfff1cc);

    int y = 70;
    const char *p = message;
    while (*p && y < height - 55) {
        size_t n = 0;
        while (p[n] && p[n] != '\n' && n < 56) n++;
        size_t consumed = n;
        if (p[n] && p[n] != '\n') {
            size_t space = n;
            while (space > 0 && p[space] != ' ') space--;
            if (space > 0) { n = space; consumed = space + 1; }
        }
        cl_font_draw(pixels, width, height, 24, y, p, n, 2, 0xffffff);
        p += consumed;
        if (*p == '\n') p++;
        y += 23;
    }
    const char *close = "Press Enter or Escape to close.";
    cl_font_draw(pixels, width, height, 24, height - 36, close, strlen(close), 1, 0xc5d9c9);

    OgInput input;
    memset(&input, 0, sizeof(input));
    for (;;) {
        og_window_poll(window, &input);
        if (input.quit || input.pressed[OG_KEY_ESCAPE] || input.pressed[OG_KEY_ENTER] ||
            input.mouse_pressed[0]) break;
        og_window_present(window, pixels, width, height);
        og_sleep_ms(30);
    }
    free(pixels);
    og_window_destroy(window);
}

/* Destroying the updater waits for its worker, and a request on a dead
 * connection can hold that worker for two minutes. Give it a moment to stop;
 * otherwise leave it running and let the process end underneath it. Everything
 * the updater writes is verified again before use, so stopping it is safe. */
static void close_updater(App *a) {
    if (!a->updater) return;
    og_update_cancel(a->updater);
    double limit = og_time() + .5;
    while (og_update_busy(a->updater) && og_time() < limit) og_sleep_ms(5);
    updater_stuck = og_update_busy(a->updater);
    if (!updater_stuck) og_update_destroy(a->updater);
    a->updater = NULL;
}

static int game_main(int argc, char **argv) {
    AppOptions *options = (AppOptions *)calloc(1, sizeof(AppOptions));
    if (!options) return 1;
    char error[256];
    if (!cli_parse(options, argc, argv, error, sizeof(error))) {
        report_error("%s\nUse --help for usage.\n", error);
        graphical_run = false;
        free(options);
        return 2;
    }
    if (options->help || options->version) {
        if (options->help) cli_help(stdout);
        else printf("OpenGame %s\n", OG_VERSION);
        free(options);
        return 0;
    }

    graphical_run = !options->headless && !options->relay_server && !options->screenshot[0];
    App *a = (App *)og_calloc(1, sizeof(App));
    if (!a) { free(options); return 1; }
    a->opt = *options;
    free(options);
    signal(SIGINT, cl_on_signal);
    signal(SIGTERM, cl_on_signal);

    if (a->opt.relay_server) {
        int result = run_relay(a);
        og_free(a);
        return result;
    }

    int result = 0;
    bool rendering = !a->opt.headless || a->opt.screenshot[0];
    cl_settings_defaults(&a->settings);
    a->ui.binding = -1;
    a->create_access = OG_ACCESS_INVITE;
    a->invite_role = OG_ROLE_MEMBER;
    a->invite_uses = 1;
    og_copy(a->world_name, sizeof(a->world_name), "New World");
    cl_entities_clear(&a->entities);

    if (a->opt.data_dir[0]) {
        if (!og_copy(a->data_dir, sizeof(a->data_dir), a->opt.data_dir)) goto fail;
    } else if (!og_data_dir(a->data_dir, sizeof(a->data_dir))) goto fail;
    else if (strcmp(OG_NETWORK_NAME, "opengame")) {
        /* Forks keep their saves and settings apart from official OpenGame. */
        char base[CL_PATH];
        og_copy(base, sizeof(base), a->data_dir);
        int n = snprintf(a->data_dir, sizeof(a->data_dir), "%s-%s", base, OG_NETWORK_NAME);
        if (n < 0 || (size_t)n >= sizeof(a->data_dir)) goto fail;
    }

    if (!og_mkdirs(a->data_dir)) {
        report_error("Could not create data directory: %s\n", a->data_dir);
        goto fail;
    }
    if (!og_path(a->settings_path, sizeof(a->settings_path), a->data_dir, "settings.cfg") ||
        !og_path(a->identity_path, sizeof(a->identity_path), a->data_dir, "identity.key")) goto fail;

    if (a->opt.install_dir[0]) og_copy(a->install_dir, sizeof(a->install_dir), a->opt.install_dir);
    if (!a->install_dir[0]) {
        if (a->opt.managed_child[0]) og_copy(a->install_dir, sizeof(a->install_dir), a->opt.managed_child);
        else og_path(a->install_dir, sizeof(a->install_dir), a->data_dir, "install");
    }
    if (strlen(a->install_dir) >= sizeof(((OgUpdateConfig *)0)->install_dir)) {
        report_error("Installation directory path is too long.\n");
        goto fail;
    }

    char exe[CL_PATH];
    bool managed = detect_installation(a, exe, sizeof(exe));
    if (managed && !a->opt.managed_child[0]) og_update_keep_running(a->install_dir);
    app_init_compat(a);

    bool utility = a->opt.identity_backup[0] || a->opt.identity_restore[0] || a->opt.export_assets[0];
    if (!utility) {
        LaunchUpdate launch = app_launch_update(a);
        if (launch == LAUNCH_QUIT) goto cleanup;
        if (launch == LAUNCH_UPDATED) managed = detect_installation(a, exe, sizeof(exe));
    }
    a->use_managed = managed || a->opt.install_dir[0] || a->opt.managed_child[0];
    if (managed && !utility && !a->opt.no_relaunch && !a->opt.managed_child[0]) {
        OgUpdateRelease *r = (OgUpdateRelease *)og_alloc(sizeof(*r));
        if (r && active_release(a, r) && !same_path(exe, r->executable)) {
            if (og_file_exists(r->executable) && spawn_managed(a, r->executable, argc, argv, false)) {
                og_free(r);
                close_updater(a);
                app_close_launch_window(a);
                app_free_compat(a);
                og_free(a);
                return 0;
            }
            report_error("Could not launch the active managed version; continuing with this executable.\n");
        }
        og_free(r);
    }

    if (a->opt.identity_restore[0]) {
        char pass[1026] = {0};
        og_copy(a->identity_path, sizeof(a->identity_path), a->identity_path);
        bool ok = read_passphrase(pass, sizeof(pass)) &&
                  app_identity_restore(a, a->opt.identity_restore, pass, a->opt.force_restore);
        og_wipe(pass, sizeof(pass));
        if (ok) printf("Identity restored.\n");
        else report_error("Identity restoration failed.\n");
        result = ok ? 0 : 1;
        goto cleanup;
    }

    if (!og_identity_load(&a->identity, a->identity_path, a->opt.name[0] ? a->opt.name : "Explorer")) {
        report_error("Could not load player identity. The existing identity was not overwritten.\n");
        goto fail;
    }
    if (a->opt.name[0] && strcmp(a->identity.name, a->opt.name)) {
        og_copy(a->identity.name, sizeof(a->identity.name), a->opt.name);
        if (!og_identity_save(&a->identity, a->identity_path)) goto fail;
    }
    og_copy(a->player_name, sizeof(a->player_name), a->identity.name);

    if (a->opt.identity_backup[0]) {
        char pass[1026] = {0};
        bool ok = read_passphrase(pass, sizeof(pass)) &&
                  app_identity_backup(a, a->opt.identity_backup, pass);
        og_wipe(pass, sizeof(pass));
        if (ok) printf("Encrypted identity backup written.\n");
        else report_error("Identity backup failed.\n");
        result = ok ? 0 : 1;
        goto cleanup;
    }

    og_path(a->assets.live_dir, sizeof(a->assets.live_dir), a->data_dir, "live");
    {
        char paths[3][CL_PATH];
        /* Resolve managed content before loading configuration. */
        if (a->use_managed) {
            OgUpdateRelease *r = (OgUpdateRelease *)og_alloc(sizeof(*r));
            if (r && active_release(a, r)) {
                og_copy(a->managed_config, sizeof(a->managed_config), r->config);
                og_copy(a->managed_version, sizeof(a->managed_version), r->version);
                og_copy(a->managed_id, sizeof(a->managed_id), r->id);
            }
            og_free(r);
        }
        config_paths(a, paths);
        for (int i = 0; i < 3; i++) load_config_layer(a, i, paths[i]);
    }
    apply_command_overrides(a);
    og_mem_limit((size_t)a->settings.ram_mb * 1024 * 1024);

    uint64_t cache_limit = (uint64_t)a->settings.disk_mb * 1024 * 1024 / 16;
    if (cache_limit > 16*1024*1024) cache_limit = 16*1024*1024;
    if (!cl_assets_init(&a->assets, a->data_dir, !a->opt.no_cache, cache_limit)) {
        report_error("Could not initialize game assets.\n");
        goto fail;
    }
    app_attach_asset_check(a);
    cl_audio_init(&a->audio, a->assets.sounds);
    og_path(a->transfer_path, sizeof(a->transfer_path), a->data_dir, "world-export.ogworld");
    og_path(a->identity_file, sizeof(a->identity_file), a->data_dir, "identity-backup.ogidentity");

    if (a->opt.export_assets[0]) {
        app_reload(a, false);
        bool ok = cl_assets_export(&a->assets, a->opt.export_assets);
        if (!ok) report_error("Asset export failed.\n");
        else printf("Assets exported to %s\n", a->opt.export_assets);
        result = ok ? 0 : 1;
        goto cleanup;
    }

    if (rendering) {
        if (!cl_stream_init(&a->stream)) goto fail;
        if (!a->opt.headless) {
            a->window = og_window_create("OpenGame", a->opt.width, a->opt.height, !a->opt.screenshot[0]);
            app_close_launch_window(a);
            if (!a->window) { report_error("Could not create game window.\n"); goto fail; }
            a->ui.in.focused = true;
        }
        if (!resize_renderer(a)) goto fail;
    }

    app_apply_settings(a, false);
    app_reload(a, false);
    if (!a->opt.headless && !a->opt.no_audio && !a->opt.screenshot[0])
        cl_audio_start(&a->audio);

    app_init_updater(a);
    a->now = og_time();
    a->last_reload = a->now;
    app_refresh_worlds(a);

    bool started = true;
    if (a->opt.resume) {
        if (!app_resume_session(a)) app_notice(a, "Could not rejoin the previous world after restarting.");
    } else if (a->opt.create[0]) {
        uint64_t seed = 0;
        started = cl_parse_seed(a->opt.seed, &seed) && app_create(a, a->opt.create, seed);
    } else if (a->opt.load[0]) started = app_load(a, a->opt.load);
    else if (a->opt.join[0]) {
        started = a->opt.join_public ? app_join_public(a, a->opt.join) : app_join(a, a->opt.join);
    }
    if (!started && a->restart_requested) goto cleanup;
    if (!started) {
        report_error("Could not open the selected world.\n");
        goto fail;
    }
    if (a->opt.host && !app_host(a)) goto fail;
    if (a->opt.print_invite) {
        /* The router may first have to let friends on the internet in. */
        double limit = og_time() + OG_ROUTER_WAIT;
        while (app_internet_pending(a) && og_time() < limit && !cl_interrupted) {
            og_session_update(a->session, 0.01);
            og_sleep_ms(10);
        }
        if (!og_session_invite(a->session, OG_ROLE_MEMBER, 3600,
                               a->generated_invite, sizeof(a->generated_invite))) {
            report_error("Could not create invitation.\n");
            goto fail;
        }
        printf("%s\n", a->generated_invite);
        fflush(stdout);
    }
    if (a->opt.screen >= 0) app_screen(a, (AppScreen)a->opt.screen);

    {
        double start = og_time(), previous = start;
        long long frames = 0;
        while (!a->quit && !cl_interrupted) {
            double frame_start = og_time();
            double dt = frame_start-previous;
            previous = frame_start;
            a->now = frame_start;
            if (dt < 0) dt = 0;
            if (dt > .25) dt = .25;

            if (a->window) {
                og_window_poll(a->window, &a->ui.in);
                app_controller(a, dt);
                process_input(a);
            } else {
                a->ui.in.focused = true;
            }
            if (a->quit) break;

            double sim_start = og_time();
            if (a->session) {
                double step = 1.0/(double)a->settings.tick_rate;
                a->accumulator += dt;
                int steps = 0;
                while (a->accumulator + 1e-12 >= step && steps < 30) {
                    app_tick(a, step);
                    a->accumulator -= step;
                    steps++;
                }
                if (steps == 30) a->accumulator = 0;
                og_session_update(a->session, dt);
                if (a->opt.headless) app_report_internet(a);
                app_sync_identity(a);
                poll_messages(a);
                if (a->session && !a->player_ready) app_tick(a, 0);
                if (a->session && a->now-a->last_save >= a->settings.autosave_seconds)
                    app_save(a);
            }
            a->sim_ms = (og_time()-sim_start)*1000;

            if (a->updater) {
                og_update_poll(a->updater);
                og_update_status(a->updater, &a->update);
                cl_peer_bridge_poll();
            }
            app_compat_poll(a);

            if (a->screen == SCR_MULTIPLAYER && !a->session) {
                if (!a->discovery) a->discovery = og_discovery_open();
                if (a->discovery) {
                    og_discovery_poll(a->discovery);
                    a->discovered_count = og_discovery_list(a->discovery, a->discovered, OG_MAX_DISCOVERED);
                    if (a->discovered_count > OG_MAX_DISCOVERED) a->discovered_count = OG_MAX_DISCOVERED;
                }
            } else if (a->discovery) {
                og_discovery_close(a->discovery);
                a->discovery = NULL;
                a->discovered_count = 0;
            }

            if (a->now-a->last_reload >= 1) {
                app_reload(a, false);
                a->last_reload = a->now;
            }

            bool final_screenshot = a->opt.screenshot[0] &&
                                    (!a->opt.has_frames || frames+1 >= a->opt.frames);
            if (rendering) {
                if (a->session && a->player_ready) {
                    cl_stream_update(&a->stream, a->session, &a->assets, a->body.position,
                                     a->settings.render_distance, 6.0, final_screenshot);
                }
                if (!resize_renderer(a)) {
                    report_error("Could not allocate rendering buffers within the memory budget.\n");
                    result = 1;
                    break;
                }
                double render_start = og_time();
                a->renderer.copy = final_screenshot;
                app_render(a, a->accumulator*a->settings.tick_rate);
                if (a->renderer.gpu) {
                    if (!cl_renderer_present(&a->renderer)) {
                        cl_renderer_detach_window(&a->renderer);
                        a->gpu_failed = true;
                        app_notice(a, "The graphics card stopped working, so the processor draws the game.");
                    }
                } else if (a->window) {
                    og_window_present(a->window, a->renderer.pixels, a->renderer.width, a->renderer.height);
                }
                a->render_ms = (og_time()-render_start)*1000;
            }
            city_sound(a, dt);

            frames++;
            double end = og_time();
            a->frame_ms = (end-frame_start)*1000;
            if (rendering && a->settings.dynamic_resolution) {
                a->dynamic_timer += dt;
                if (a->dynamic_timer >= .5) {
                    bool slow = cl_renderer_dynamic(&a->renderer, a->frame_ms, a->settings.fps_limit);
                    a->slow_time = slow ? a->slow_time + a->dynamic_timer : 0;
                    if (a->slow_time > 2) lower_quality(a);
                    a->dynamic_timer = 0;
                }
            }
            sample_diagnostics(a);

            if (final_screenshot) {
                if (a->opt.join[0] && !a->player_ready && !a->opt.has_frames) {
                    /* Wait for a joining session before capturing, with a timeout. */
                    if (end-start < 15) continue;
                    report_error("Timed out waiting for multiplayer world.\n");
                    result = 1;
                    break;
                }
                if (!cl_write_image(a->opt.screenshot, a->renderer.pixels,
                                    a->renderer.width, a->renderer.height)) {
                    report_error("Could not write screenshot.\n");
                    result = 1;
                } else printf("Screenshot written to %s\n", a->opt.screenshot);
                break;
            }
            if (a->opt.has_frames && frames >= a->opt.frames) break;
            if (a->opt.has_seconds && end-start >= a->opt.seconds) break;

            double target = a->opt.headless ? 1.0/60.0 : 1.0/(double)a->settings.fps_limit;
            if (!a->opt.headless && a->window && !a->ui.in.focused) target = OG_MAX(target, 1.0/20.0);
            double remaining = target-(og_time()-frame_start);
            if (remaining > .001) og_sleep_ms((unsigned)(remaining*1000));
        }
    }
    goto cleanup;

fail:
    result = 1;
cleanup:
    if (a->session) {
        if (!app_close_world(a)) {
            result = 1;
            /* Preserve the failure and release resources during forced shutdown. */
            cl_stream_clear(&a->stream, a->session);
            cl_peer_bridge_detach();
            og_session_destroy(a->session);
            a->session = NULL;
            a->persistence_handle = NULL;
        }
    }
    if (a->opt.diagnostics) {
        OgMemStats m = og_mem_stats();
        printf("Diagnostics: frame_ms=%.3f simulation_ms=%.3f memory_bytes=%llu chunks_loaded=%llu chunks_unloaded=%llu\n",
               a->frame_ms, a->sim_ms, (unsigned long long)m.current,
               (unsigned long long)a->stream.loaded, (unsigned long long)a->stream.unloaded);
        const ClRenderer *r = &a->renderer;
        if (r->gpu)
            printf("Graphics card: name=%s render_ms=%.3f gpu_ms=%.3f scale=%.2f triangles=%llu\n", r->gpu_name,
                   a->render_ms, (double)r->gpu_ms, (double)r->dynamic_scale, (unsigned long long)r->stats.drawn);
    }
    if (a->discovery) og_discovery_close(a->discovery);
    cl_peer_bridge_detach();
    close_updater(a);
    app_close_launch_window(a);
    city_sound_stop(a);
    cl_renderer_free(&a->renderer);
    if (a->window) og_window_destroy(a->window);
    og_pad_close();
    cl_stream_free(&a->stream, NULL);
    cl_mesh_free(&a->character);
    building_free(a);
    city_free(a);
    cl_assets_free(&a->assets);

    if (a->restart_requested && result == 0) {
        if (!spawn_managed(a, a->active_exe, argc, argv, true)) {
            report_error("Could not restart into the updated version.\n");
            result = 1;
        }
    }
    app_free_compat(a);
    og_wipe(&a->identity, sizeof(a->identity));
    og_wipe(&a->pending_identity, sizeof(a->pending_identity));
    og_wipe(a->passphrase, sizeof(a->passphrase));
    og_wipe(a->generated_invite, sizeof(a->generated_invite));
    og_wipe(a->invitation, sizeof(a->invitation));
    og_free(a);
    return result;
}

int main(int argc, char **argv) {
    og_trust_system_only();
    og_command_line(&argc, &argv);
    if (argc > 1) og_console_attach();
#ifdef __APPLE__
    /* Older versions of macOS Finder pass a process serial number. */
    int kept = 1;
    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], "-psn_", 5) != 0) argv[kept++] = argv[i];
    }
    argc = kept;
    argv[argc] = NULL;
#endif
    int result = game_main(argc, argv);
    if (result != 0 && graphical_run) show_error();
    if (updater_stuck) {
        /* Skip exit handlers, which would tear down libraries still in use. */
        fflush(NULL);
        _Exit(result);
    }
    return result;
}
