#include "runtime.h"
#include "../updates/internal.h"

static bool verify_managed_asset(void *user, const char *name, const uint8_t *data, size_t len) {
    App *a = user;
    char relative[OG_UPDATE_PATH_MAX];
    int n = snprintf(relative, sizeof(relative), "assets/%s", name);
    return n > 0 && (size_t)n < sizeof(relative) && a->managed_id[0] &&
           og_installed_verify_file(a->install_dir, &a->releases, a->managed_id, relative, data, len);
}

void app_init_compat(App *a) {
    OgNetwork n;
    if (!og_network_default(&n)) return;
    og_local_release_load(&a->local, &n, NULL, NULL);
    memset(&a->compat, 0, sizeof(a->compat));
    a->compat.network = n;
    a->compat.release = a->local.info;
    a->compat.manifest = a->local.manifest;
    a->compat.manifest_len = a->local.manifest_len;
    a->releases = n;
    uint8_t key[32];
    if (og_update_trusted_key(key)) og_network_init(&a->releases, n.name, key);

    char path[CL_PATH];
    uint8_t *data = NULL;
    size_t len = 0;
    if (n.signed_releases && og_path(path, sizeof(path), a->data_dir, "security-policy.ogp") &&
        og_file_read(path, &data, &len, OG_POLICY_MAX_BYTES)) {
        if (og_policy_accept(&a->policy, &n, data, len)) {
            memcpy(a->policy_raw, data, len);
            a->policy_len = len;
        }
        og_free(data);
    }
    if (n.signed_releases && a->local.directory[0] &&
        og_path(path, sizeof(path), a->local.directory, "security-policy.ogp") &&
        og_file_read(path, &data, &len, OG_POLICY_MAX_BYTES)) {
        if (og_policy_accept(&a->policy, &n, data, len)) {
            memcpy(a->policy_raw, data, len);
            a->policy_len = len;
        }
        og_free(data);
    }
    app_attach_asset_check(a);
}

void app_attach_asset_check(App *a) {
    if (a->releases.signed_releases) {
        a->assets.verify_managed = verify_managed_asset;
        a->assets.verify_user = a;
    }
}

void app_free_compat(App *a) {
    og_local_release_free(&a->local);
    a->compat.manifest = NULL;
    a->compat.manifest_len = 0;
}

void app_store_policy(App *a) {
    if (!a->session) return;
    const OgSecurityPolicy *p = og_session_policy(a->session);
    if (!p || p->sequence <= a->policy.sequence) return;
    size_t len = og_session_policy_bytes(a->session, a->policy_raw, sizeof(a->policy_raw));
    if (!len) return;
    a->policy_len = len;
    a->policy = *p;
    char path[CL_PATH];
    if (og_path(path, sizeof(path), a->data_dir, "security-policy.ogp"))
        og_file_write_atomic(path, a->policy_raw, len, true);
}

static bool prepare_saves(App *a, const OgUpdateRelease *target) {
    static const char *const parents[] = {"worlds", "replicas"};
    for (int i = 0; i < 2; i++) {
        char dir[CL_PATH], error[160];
        if (!og_path(dir, sizeof(dir), a->data_dir, parents[i])) return false;
        if (!og_saves_prepare_rollback(dir, target, error, sizeof(error))) {
            app_notice(a, "%s", error[0] ? error : "Could not prepare saved worlds for this version.");
            return false;
        }
    }
    return true;
}

static void backup_current(App *a) {
    char dir[CL_PATH];
    if (a->session && a->persistence_handle && og_path(dir, sizeof(dir), a->data_dir, a->current_world))
        og_saves_backup(dir, "pre-update");
}

static bool policy_allows(App *a, const OgUpdateRelease *r) {
    return !og_policy_revoked(&a->policy, r->hash) && r->security_level >= a->policy.min_security_level;
}

/* Install a staged update while the game is still opening. No world is open
 * yet, and the new version copies each world before converting it. */
bool app_install_at_launch(App *a) {
    OgUpdateRelease *r = og_alloc(sizeof(*r));
    bool ok = r && og_update_staged_release(a->updater, r, NULL) && policy_allows(a, r) &&
              og_update_install(a->updater);
    og_free(r);
    return ok;
}

bool app_install_update(App *a) {
    if (!a->updater || !app_save(a)) return false;
    OgUpdateRelease *r = og_alloc(sizeof(*r));
    bool restart = true;
    if (r && og_update_staged_release(a->updater, r, &restart)) {
        if (!policy_allows(a, r)) {
            og_free(r);
            app_notice(a, "This update is blocked by the security policy.");
            return false;
        }
        if (r->migration == OG_MIGRATION_BACKUP) backup_current(a);
    }
    og_free(r);
    if (!og_update_install(a->updater)) {
        app_notice(a, "Update installation failed.");
        return false;
    }
    a->use_managed = true;
    og_update_status(a->updater, &a->update);
    app_reload(a, false);
    app_notice(a, a->update.restart_required ? "Update installed. Restart to run the new executable." :
                                               "Update applied without restarting.");
    return true;
}

bool app_rollback(App *a) {
    if (!a->updater || !app_save(a)) return false;
    OgInstalledReleases *list = og_alloc(sizeof(*list));
    OgUpdateRelease *active = og_alloc(sizeof(*active));
    bool ok = list && active && active_release(a, active) && active->previous_version[0] &&
              og_installed_list(a->install_dir, &a->releases, list);
    const OgUpdateRelease *target = NULL;
    for (size_t i = 0; ok && i < list->count; i++)
        if (!strcmp(list->releases[i].version, active->previous_version)) { target = &list->releases[i]; break; }
    ok = target != NULL;
    if (ok && !policy_allows(a, target)) {
        app_notice(a, "The previous version is blocked by the security policy.");
        ok = false;
    } else if (ok) {
        /* Close the world so its files can be converted safely. */
        char world[96];
        og_copy(world, sizeof(world), a->current_world);
        bool reopen = a->session && !a->joined;
        if (a->session && !app_close_world(a)) ok = false;
        if (ok) ok = prepare_saves(a, target);
        if (ok && !og_update_rollback(a->updater)) {
            app_notice(a, "Rollback failed.");
            ok = false;
        }
        if (ok) {
            og_update_status(a->updater, &a->update);
            og_copy(a->restart_world, sizeof(a->restart_world), reopen ? world : "");
            app_notice(a, "Previous version activated. Restart to use it.");
        } else if (reopen && !a->session) {
            app_load(a, world);
        }
    } else {
        app_notice(a, "No previous version is available.");
    }
    og_free(list);
    og_free(active);
    return ok;
}

static bool switch_to(App *a, const OgUpdateRelease *target, const OgResume *resume) {
    if (a->opt.no_relaunch || a->opt.headless) return false;
    if (!prepare_saves(a, target)) return false;
    if (!og_installed_activate(a->install_dir, &a->compat.network, target->id)) return false;
    if (!og_copy(a->active_exe, sizeof(a->active_exe), target->executable)) return false;
    a->restart_world[0] = 0;
    a->restart_host = false;
    a->resume_restart = resume && og_resume_write(a->data_dir, resume);
    a->restart_requested = true;
    a->quit = true;
    return true;
}

bool app_select_release_for_save(App *a, const char *world, uint32_t format) {
    if (!a->compat.network.signed_releases || a->opt.no_relaunch) return false;
    OgInstalledReleases *list = og_alloc(sizeof(*list));
    if (!list) return false;
    bool ok = false;
    if (og_installed_list(a->install_dir, &a->compat.network, list)) {
        int i = og_installed_select(list, &a->compat.network, NULL, format, &a->policy);
        if (i >= 0) {
            OgResume r;
            memset(&r, 0, sizeof(r));
            og_copy(r.world, sizeof(r.world), world);
            ok = switch_to(a, &list->releases[i], &r);
        }
    }
    og_free(list);
    return ok;
}

bool app_select_release_for_peer(App *a) {
    OgReleaseInfo peer;
    if (!a->session || !a->compat.network.signed_releases || !a->join_address[0] ||
        !og_session_remote_release(a->session, &peer)) return false;
    OgCompatResult why = og_session_compat_result(a->session);
    if (why != OG_COMPAT_PROTOCOL && why != OG_COMPAT_CONTENT && why != OG_COMPAT_SECURITY) return false;
    OgInstalledReleases *list = og_alloc(sizeof(*list));
    if (!list) return false;
    bool ok = false;
    if (og_installed_list(a->install_dir, &a->compat.network, list)) {
        int i = og_installed_select(list, &a->compat.network, &peer, 0, &a->policy);
        if (i >= 0 && !og_equal(list->releases[i].hash, a->compat.release.release_hash, 32)) {
            OgResume r;
            memset(&r, 0, sizeof(r));
            r.retry = a->join_was_public ? 2 : 1;
            og_copy(r.invitation, sizeof(r.invitation), a->join_address);
            if (app_close_world(a)) ok = switch_to(a, &list->releases[i], &r);
            og_wipe(&r, sizeof(r));
        }
    }
    og_free(list);
    return ok;
}

static bool have_target(App *a, const char *version) {
    OgUpdateRelease *r = og_alloc(sizeof(*r));
    if (!r) return false;
    bool ok = active_release(a, r) && !strcmp(r->version, version) && og_file_exists(r->executable);
    if (!ok && a->updater && og_update_staged_release(a->updater, r, NULL) && !strcmp(r->version, version))
        ok = app_install_update(a);
    og_free(r);
    return ok;
}

bool app_coordinate_upgrade(App *a) {
    if (!a->session) return false;
    OgSessionStats st;
    og_session_stats(a->session, &st);
    if (!st.coordinator) {
        OgUpgradeStatus u;
        og_session_upgrade_status(a->session, &u);
        if (u.phase != OG_UPGRADE_PREPARING) return false;
        a->upgrade_consented = true;
        bool ready = have_target(a, u.target);
        og_session_upgrade_ready(a->session, ready);
        og_copy(a->upgrade_answered, sizeof(a->upgrade_answered), u.target);
        app_notice(a, ready ? "Ready for the coordinated upgrade." : "The requested update is not installed yet.");
        return ready;
    }
    OgUpdateRelease *r = og_alloc(sizeof(*r));
    if (!r) return false;
    bool have = a->updater && og_update_staged_release(a->updater, r, NULL);
    if (have) have = app_install_update(a);
    else have = active_release(a, r);
    bool ok = have && og_session_upgrade_propose(a->session, r->version) &&
              og_session_upgrade_ready(a->session, true);
    og_free(r);
    if (ok) a->upgrade_consented = true;
    else app_notice(a, "No newer installed update is available to coordinate.");
    return ok;
}

void app_compat_poll(App *a) {
    if (a->updater && a->settings.auto_update && a->settings.auto_download &&
        a->update.state == OG_UPDATE_STAGED && !og_update_busy(a->updater) &&
        strcmp(a->auto_installed, a->update.version)) {
        og_copy(a->auto_installed, sizeof(a->auto_installed), a->update.version);
        OgUpdateRelease *r = og_alloc(sizeof(*r));
        bool restart = true;
        /* Asset-only updates apply in the background. Runtime updates are
         * installed beside the running version and take effect on restart. */
        if (r && og_update_staged_release(a->updater, r, &restart)) {
            if (!restart || r->security_update || !a->session) app_install_update(a);
            else app_notice(a, "Update %s is ready. It installs when you next open OpenGame.", a->update.version);
        }
        og_free(r);
    }
    if (!a->session) return;
    app_store_policy(a);
    OgUpgradeStatus u;
    og_session_upgrade_status(a->session, &u);
    if (u.phase == OG_UPGRADE_PREPARING && strcmp(a->upgrade_answered, u.target)) {
        OgSessionStats st;
        og_session_stats(a->session, &st);
        if (!st.coordinator) {
            og_copy(a->upgrade_answered, sizeof(a->upgrade_answered), u.target);
            bool ready = a->settings.auto_update && have_target(a, u.target);
            if (ready) a->upgrade_consented = true;
            else app_update_check(a, true);
            og_session_upgrade_ready(a->session, ready);
        }
    } else if (u.phase == OG_UPGRADE_RESTART && a->upgrade_consented && !a->restart_requested) {
        a->upgrade_consented = false;
        if (!app_restart_updated(a)) og_session_upgrade_abort(a->session);
    } else if (u.phase == OG_UPGRADE_ABORTED || u.phase == OG_UPGRADE_IDLE) {
        a->upgrade_answered[0] = 0;
        a->upgrade_consented = false;
    }
}
