#include "../gameplay/app.h"
#include "../gameplay/building_ui.h"
#include "og/session_ext.h"
#include "../gameplay/pad.h"
#include <stdarg.h>

static const char *access_names[] = {"Public", "Private", "Friends only", "Invite only"};
static const char *role_names[] = {"None", "Visitor", "Member", "Moderator", "Administrator", "Owner"};

static const char *fmt(char *buf, size_t cap, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, cap, format, ap);
    va_end(ap);
    return buf;
}
#define F(...) fmt(buf, sizeof(buf), __VA_ARGS__)

static void back(App *a) {
    if (a->screen == SCR_CONTROLS) { app_screen(a, SCR_SETTINGS); return; }
    if (a->screen == SCR_CONFIRM) {
        app_screen(a, a->return_screen);
        a->confirm = CONFIRM_NONE;
        return;
    }
    if (a->session) app_screen(a, SCR_PAUSE);
    else app_screen(a, SCR_MAIN);
}

static void back_button(App *a) {
    if (ui_button(a, "Back")) back(a);
}

static void open_screen(App *a, AppScreen s) {
    app_screen(a, s);
}

static bool action(App *a, OgAction *act) {
    if (!a->session) return false;
    bool ok = og_session_action(a->session, act);
    if (!ok) {
        const char *s = og_session_status(a->session);
        app_notice(a, "Request failed: %.150s", s ? s : "");
    }
    return ok;
}

static bool simple_action(App *a, uint8_t type, uint32_t amount) {
    OgAction act;
    memset(&act, 0, sizeof(act));
    act.type = type; act.amount = amount;
    return action(a, &act);
}

static void confirm(App *a, int kind, const char *text) {
    AppScreen previous = a->screen;
    app_screen(a, SCR_CONFIRM);
    a->return_screen = previous;
    a->confirm = kind;
    og_copy(a->confirm_text, sizeof(a->confirm_text), text);
}

static int *setting_ptr(App *a, const ClSettingDef *d) {
    return (int *)(void *)((char *)&a->settings + d->offset);
}

static void setting(App *a, const char *name, const char *label, int step) {
    size_t count;
    const ClSettingDef *defs = cl_setting_defs(&count);
    const ClSettingDef *d = NULL;
    for (size_t i = 0; i < count; i++) if (!strcmp(defs[i].name, name)) { d = &defs[i]; break; }
    if (!d) return;
    int *p = setting_ptr(a, d);
    char value[64];
    if (d->type == CL_SET_BOOL) og_copy(value, sizeof(value), *p ? "On" : "Off");
    else if (!strcmp(name, "language")) {
        static const char *langs[] = {"English", "Espanol", "Francais"};
        og_copy(value, sizeof(value), langs[OG_CLAMP(*p, 0, 2)]);
    } else if (!strcmp(name, "graphics_quality")) {
        static const char *tiers[] = {"Low", "Medium", "High", "Ultra"};
        og_copy(value, sizeof(value), tiers[OG_CLAMP(*p, 0, 3)]);
    } else snprintf(value, sizeof(value), "%d", *p);
    int change = ui_choice(a, label, value);
    if (!change) return;
    ClSettings old = a->settings;
    int next = *p + change * step;
    if (d->type == CL_SET_BOOL) next = !*p;
    *p = OG_CLAMP(next, d->min, d->max);
    if (!strcmp(name, "low_spec") && *p) {
        a->settings.textures = 0;
        a->settings.graphics_quality = CL_QUALITY_LOW;
        if (a->settings.render_distance > 3) a->settings.render_distance = 3;
        if (a->settings.resolution > 60) a->settings.resolution = 60;
    } else if (!strcmp(name, "low_spec") && !*p) {
        a->settings.textures = 1;
        if (a->settings.graphics_quality == CL_QUALITY_LOW)
            a->settings.graphics_quality = CL_QUALITY_HIGH;
    }
    if (!cl_settings_validate(&a->settings)) {
        a->settings = old;
        app_notice(a, "Contribution memory cannot exceed the total RAM budget.");
        return;
    }
    app_apply_settings(a, true);
}

static void string_setting(App *a, const char *label, char *value, size_t cap) {
    ui_field(a, label, value, cap, false);
}

/* Clears an address that cannot be used. */
static bool usable_address(App *a, const char *name, char *text) {
    OgAddr addr;
    if (!text[0] || (og_addr_parse(text, OG_DEFAULT_PORT, &addr) && addr.ip && addr.port)) return true;
    app_notice(a, "%s must be a numeric IPv4 address with an optional port.", name);
    text[0] = 0;
    return false;
}

static void main_menu(App *a) {
    ui_panel(a, "OpenGame");
    if (ui_button(a, a->world_count > 0 ? "Continue" : "Play")) {
        app_quick_play(a);
        return;
    }
    if (ui_button(a, "Create world")) open_screen(a, SCR_CREATE);
    if (a->screen != SCR_MAIN) return;
    if (ui_button(a, "Load world")) open_screen(a, SCR_LOAD);
    if (a->screen != SCR_MAIN) return;
    if (ui_button(a, "Multiplayer")) open_screen(a, SCR_MULTIPLAYER);
    if (a->screen != SCR_MAIN) return;
    if (ui_button(a, "Settings")) open_screen(a, SCR_SETTINGS);
    if (a->screen != SCR_MAIN) return;
    if (ui_button(a, "Save management")) open_screen(a, SCR_SAVES);
    if (a->screen != SCR_MAIN) return;
    if (ui_button(a, "Resource contribution")) open_screen(a, SCR_RESOURCES);
    if (a->screen != SCR_MAIN) return;
    if (ui_button(a, "Updates")) open_screen(a, SCR_UPDATES);
    if (a->screen != SCR_MAIN) return;
    if (ui_button(a, "Identity")) open_screen(a, SCR_IDENTITY);
    if (a->screen != SCR_MAIN) return;
    if (ui_button(a, "Exit")) a->quit = true;
}

static void create_menu(App *a) {
    char buf[256];
    ui_panel(a, "Create world");
    ui_field(a, "World name", a->world_name, sizeof(a->world_name), false);
    ui_field(a, "Seed", a->world_seed, sizeof(a->world_seed), false);
    ui_label(a, "Leave the seed empty for a random world. Words are also valid seeds.");
    int change = ui_choice(a, "World access", access_names[OG_CLAMP(a->create_access, 0, 3)]);
    if (change) a->create_access = (a->create_access + change + 4) % 4;
    if (ui_button(a, "Create")) {
        uint64_t seed;
        if (cl_parse_seed(a->world_seed, &seed)) app_create(a, a->world_name, seed);
        else app_notice(a, "Invalid seed.");
        return;
    }
    (void)buf;
    back_button(a);
}

static void load_menu(App *a) {
    char buf[256];
    ui_panel(a, "Load world");
    if (!a->world_count) ui_label(a, "No saved worlds yet. Create a world to begin.");
    for (int i = 0; i < a->world_count; i++) {
        SavedWorld *w = &a->worlds[i];
        F("%s%s", w->name, !strncmp(w->dir, "replicas/", 9) ? " (multiplayer replica)" : "");
        if (ui_button(a, buf)) {
            char dir[96];
            og_copy(dir, sizeof(dir), w->dir);
            app_load(a, dir);
            return;
        }
    }
    if (ui_button(a, "Refresh list")) app_refresh_worlds(a);
    back_button(a);
}

static void pause_menu(App *a) {
    ui_panel(a, "Paused");
    static const struct { const char *name; AppScreen screen; } items[] = {
        {"Resume", SCR_PLAY}, {"Phone", SCR_PHONE}, {"Map", SCR_MAP},
        {"Multiplayer", SCR_MULTIPLAYER}, {"Save management", SCR_SAVES},
        {"Settings", SCR_SETTINGS}, {"Resource contribution", SCR_RESOURCES},
        {"Updates", SCR_UPDATES}, {"Identity", SCR_IDENTITY}
    };
    for (size_t i = 0; i < OG_ARRAY_LEN(items); i++) {
        if (ui_button(a, items[i].name)) { app_screen(a, items[i].screen); return; }
    }
    if (ui_button(a, "Save and return to main menu")) { app_close_world(a); return; }
    if (ui_button(a, "Save and exit")) {
        if (app_close_world(a)) a->quit = true;
    }
}

static void settings_menu(App *a) {
    ui_panel(a, "Settings");
    static const char *tabs[] = {"Graphics", "Audio and interface", "Resources and network"};
    int change = ui_choice(a, "Category", tabs[OG_CLAMP(a->settings_tab, 0, 2)]);
    if (change) a->settings_tab = (a->settings_tab + change + 3) % 3;
    switch (a->settings_tab) {
    case 0:
        setting(a, "use_opengl", "Use the graphics card (OpenGL)", 1);
        if (a->renderer.gpu) setting(a, "graphics_quality", "Graphics quality", 1);
        setting(a, "render_distance", "Render distance (chunks)", 1);
        if (!a->renderer.gpu) setting(a, "resolution", "3D resolution (%)", 5);
        setting(a, "dynamic_resolution", "Dynamic resolution", 1);
        setting(a, "low_spec", "Low-spec mode", 1);
        setting(a, "fps_limit", "Frame rate limit", 15);
        setting(a, "fov", "Field of view", 5);
        if (!a->renderer.gpu) setting(a, "textures", "Surface textures", 1);
        setting(a, "fullscreen", "Fullscreen", 1);
        setting(a, "head_bob", "Head movement", 1);
        break;
    case 1:
        setting(a, "volume", "Master volume (%)", 10);
        setting(a, "music_volume", "Music volume (%)", 10);
        setting(a, "effects_volume", "Effects volume (%)", 10);
        setting(a, "ambient_volume", "Ambient volume (%)", 10);
        setting(a, "ui_scale", "Interface scale (%)", 25);
        setting(a, "language", "Language", 1);
        setting(a, "high_contrast", "High contrast", 1);
        setting(a, "sensitivity", "Mouse sensitivity", 5);
        setting(a, "pad_sensitivity", "Controller look speed", 5);
        setting(a, "vibration", "Controller vibration", 1);
        setting(a, "invert_y", "Invert vertical look", 1);
        setting(a, "diagnostics", "Diagnostics overlay", 1);
        setting(a, "detailed_diagnostics", "Detailed diagnostics", 1);
        break;
    default:
        setting(a, "ram_mb", "RAM budget (MB)", 64);
        setting(a, "disk_mb", "Disk budget (MB)", 128);
        setting(a, "autosave_seconds", "Autosave interval (seconds)", 10);
        setting(a, "tick_rate", "Simulation rate (Hz)", 10);
        setting(a, "port", "Hosting port", 1);
        setting(a, "internet", "Let friends join over the internet", 1);
        setting(a, "discovery", "LAN discovery", 1);
        setting(a, "loopback_only", "Loopback-only hosting", 1);
        string_setting(a, "Community relay (numeric IPv4:port)", a->settings.relay_address,
                       sizeof(a->settings.relay_address));
        string_setting(a, "Internet address, if you forward the port yourself", a->settings.internet_address,
                       sizeof(a->settings.internet_address));
        if (ui_button(a, "Save network settings")) {
            if (usable_address(a, "Relay address", a->settings.relay_address) &&
                usable_address(a, "Internet address", a->settings.internet_address)) {
                app_apply_settings(a, true);
                app_notice(a, "Settings saved. Network changes apply to the next world session.");
            }
        }
        break;
    }
    if (ui_button(a, "Controls")) { app_screen(a, SCR_CONTROLS); return; }
    if (ui_button(a, "Restore default settings")) {
        cl_settings_defaults(&a->settings);
        app_apply_settings(a, true);
    }
    back_button(a);
}

static void controls_menu(App *a) {
    static const char *names[CL_ACT_COUNT] = {
        "Move forward / accelerate", "Move backward / brake / reverse", "Move / steer left",
        "Move / steer right", "Jump / handbrake", "Sprint",
        "Enter / exit car", "", "Chat", "Talk / interact / horn", "Diagnostics",
        "Pause", "Previous radio station", "Next radio station", "",
        "Return to spawn", "Fullscreen"
    };
    char buf[160], key[32];
    ui_panel(a, "Controls");
    if (a->pad.active) app_controller_help(a);
    ui_label(a, "V: switch camera. M: city map. Tab or P: phone. Mouse: look around.");
    ui_label(a, "B toggles build mode and C opens the building menu. O opens the world overview, J jobs, K markets and N news.");
    ui_label(a, "Custom bindings take priority over these shortcuts.");
    ui_label(a, "Choose an action, then press its new key. Assigning a used key swaps the two bindings.");
    for (int i = 0; i < CL_ACT_COUNT; i++) {
        if (!names[i][0]) continue;
        F("%s: %s", names[i], a->ui.binding == i ? "Press a key..." :
          cl_key_name(a->settings.keys[i], key, sizeof(key)));
        if (ui_button(a, buf)) a->ui.binding = i;
    }
    if (!a->pad.active) app_controller_help(a);
    back_button(a);
}

static void resources_menu(App *a) {
    ui_panel(a, "Resource contribution");
    ui_label(a, "Contributions are voluntary. Changes take effect immediately and can be revoked at any time. The game stops using these resources when it closes.");
    setting(a, "contribute_compute", "Contribute computing", 1);
    setting(a, "contribute_storage", "Store world replicas", 1);
    setting(a, "relay", "Relay for world members", 1);
    setting(a, "cpu_percent", "CPU contribution (%)", 5);
    setting(a, "contribution_memory", "Contribution memory (MB)", 16);
    setting(a, "contribution_storage", "Contribution storage (MB)", 64);
    setting(a, "worker_threads", "Worker threads", 1);
    setting(a, "upload_kbps", "Upload limit (KB/s)", 64);
    setting(a, "download_kbps", "Download limit (KB/s)", 128);
    setting(a, "peer_updates", "Share and receive peer updates", 1);
    back_button(a);
}

/* Tells the host whether friends in other homes can join, and what helps if they cannot. */
static void internet_status(App *a) {
    char buf[32];
    int forward;
    const char *text = app_internet_text(a, &forward);
    if (text[0]) ui_label(a, text);
    if (forward) ui_label(a, F("UDP %d", forward));
}

static void create_invitation(App *a) {
    uint8_t key[32];
    bool valid = !a->invite_bound[0] || og_hex_decode(a->invite_bound, key, 32);
    bool ok = false;
    if (valid) {
        ok = og_session_invite_ex(a->session,
             (uint8_t)(a->invite_role ? a->invite_role : OG_ROLE_MEMBER),
             3600, a->invite_bound[0] ? key : NULL, (uint8_t)a->invite_uses,
             a->generated_invite, sizeof(a->generated_invite));
        a->invite_everywhere = og_session_internet(a->session, NULL) == OG_ROUTER_OPEN ||
                               a->settings.relay_address[0] || a->opt.relay[0];
    }
    app_notice(a, ok ? "Invitation created; valid for one hour." :
               valid ? "Could not create invitation." : "The public key must contain 64 hexadecimal characters.");
}

static void multiplayer_menu(App *a) {
    char buf[512];
    ui_panel(a, "Multiplayer");
    if (a->session) {
        OgWorld *w = og_session_world(a->session);
        const char *status = og_session_status(a->session);
        ui_label(a, F("Status: %.180s", status ? status : ""));
        if (!a->hosting && !a->joined) {
            if (ui_button(a, "Host this world")) app_host(a);
        }
        if (a->hosting || a->joined) {
            OgRouterState router = og_session_internet(a->session, NULL);
            internet_status(a);
            int c = ui_choice(a, "Invitation role", a->invite_role == OG_ROLE_VISITOR ? "Visitor" : "Member");
            if (c) a->invite_role = a->invite_role == OG_ROLE_VISITOR ? OG_ROLE_MEMBER : OG_ROLE_VISITOR;
            c = ui_choice(a, "Invitation uses", F("%d", a->invite_uses));
            if (c) a->invite_uses = OG_CLAMP(a->invite_uses + c, 1, 255);
            ui_field(a, "Restrict invitation to public key (optional)", a->invite_bound, sizeof(a->invite_bound), false);
            if (ui_button(a, "Create invitation") && a->invite_limit <= 0) {
                a->invite_limit = a->now + OG_ROUTER_WAIT;
                app_notice(a, "Your invitation will be ready in a moment.");
            }
            if (a->invite_limit > 0 && (!app_internet_pending(a) || a->now >= a->invite_limit)) {
                a->invite_limit = 0;
                create_invitation(a);
            }
            if (a->generated_invite[0]) {
                if (router == OG_ROUTER_OPEN && !a->invite_everywhere)
                    ui_label(a, "This invitation is older than the way through your router and works only at home.");
                ui_field(a, "Invitation", a->generated_invite, sizeof(a->generated_invite), false);
                if (ui_button(a, "Copy invitation"))
                    app_notice(a, og_clipboard_set(a->generated_invite) ? "Invitation copied." : "Could not copy invitation.");
            }
            if (ui_button(a, "Copy direct address")) {
                char address[1024];
                if (router == OG_ROUTER_ASKING)
                    app_notice(a, "Your router has not answered yet. Try again in a moment.");
                else if (og_session_address(a->session, address, sizeof(address)) && og_clipboard_set(address))
                    app_notice(a, "Direct address copied.");
                else app_notice(a, "Could not copy direct address.");
            }
            if (ui_button(a, "Revoke all invitations")) {
                if (simple_action(a, OG_ACT_REVOKE_INVITES, 0)) {
                    og_wipe(a->generated_invite, sizeof(a->generated_invite));
                    app_notice(a, "Invitations revoked.");
                }
            }
        }
        if (w) {
            int c = ui_choice(a, "World access", access_names[OG_CLAMP(w->access, 0, 3)]);
            if (c) simple_action(a, OG_ACT_SET_ACCESS, (uint32_t)((w->access + c + 4) % 4));
            static const char *perms[] = {"Allow world modifications", "Allow collecting natural objects", "Allow trading"};
            for (int i = 2; i < 3; i++) {
                unsigned bit = 1u << i;
                if (ui_choice(a, perms[i], (w->default_permissions & bit) ? "On" : "Off"))
                    simple_action(a, OG_ACT_SET_PERMISSIONS, w->default_permissions ^ bit);
            }
            if (ui_choice(a, "Require majority approval", w->quorum ? "On" : "Off")) {
                if (!og_session_set_quorum(a->session, !w->quorum))
                    app_notice(a, "Only the world owner can change this setting.");
            }
        }
        if (ui_button(a, "Player management")) { app_screen(a, SCR_PLAYERS); return; }
        if (ui_button(a, "Reconnect to surviving members")) {
            bool ok = og_session_reconnect(a->session);
            app_notice(a, ok ? "Reconnecting." : "Could not reconnect.");
        }
        if (ui_button(a, "Resource contribution")) { app_screen(a, SCR_RESOURCES); return; }
    } else {
        ui_field(a, "Invitation or pinned direct address", a->invitation, sizeof(a->invitation), false);
        if (ui_button(a, "Paste invitation")) {
            if (!og_clipboard_get(a->invitation, sizeof(a->invitation)))
                app_notice(a, "Clipboard is empty or contains too much text.");
            else {
                size_t n = strlen(a->invitation);
                while (n && (a->invitation[n-1] == '\n' || a->invitation[n-1] == '\r' ||
                             a->invitation[n-1] == ' ' || a->invitation[n-1] == '\t'))
                    a->invitation[--n] = 0;
            }
        }
        if (ui_button(a, "Join")) { app_join(a, a->invitation); return; }
        ui_field(a, "Public world address (numeric IPv4:port)", a->public_address, sizeof(a->public_address), false);
        if (ui_button(a, "Join public world")) {
            confirm(a, 5, "Connect to this public world and trust its host key for this session?");
            return;
        }
        ui_label(a, "Worlds discovered on the local network:");
        if (!a->discovered_count) ui_label(a, "No local worlds found.");
        for (size_t i = 0; i < a->discovered_count; i++) {
            OgDiscovered *d = &a->discovered[i];
            F("%s - %u players - %s", d->name, (unsigned)d->players,
              access_names[OG_CLAMP(d->access, 0, 3)]);
            if (ui_button(a, buf)) {
                if (d->access == OG_ACCESS_PUBLIC) {
                    if (og_discovered_address(d, a->public_address, sizeof(a->public_address))) {
                        confirm(a, 5, "Connect to this public world and trust its host key for this session?");
                        return;
                    }
                } else {
                    app_notice(a, "This world requires an invitation. Ask its host for one.");
                }
            }
        }
    }
    back_button(a);
}

static void players_menu(App *a) {
    char buf[256];
    ui_panel(a, "Player management");
    OgWorld *w = a->session ? og_session_world(a->session) : NULL;
    if (!w || !w->member_count) { back_button(a); return; }
    a->selected_member = OG_CLAMP(a->selected_member, 0, w->member_count - 1);
    OgMember *m = &w->members[a->selected_member];
    int c = ui_choice(a, "Player", m->name);
    if (c) {
        a->selected_member = (a->selected_member + c + w->member_count) % w->member_count;
        m = &w->members[a->selected_member];
    }
    char key[65];
    og_hex_encode(m->key, 32, key);
    ui_label(a, F("Role: %s%s%s", role_names[OG_CLAMP(m->role, 0, 5)],
                  m->banned ? " - banned" : "", m->friend_ ? " - friend" : ""));
    ui_label(a, F("Public key: %s", key));

    OgAction act;
    memset(&act, 0, sizeof(act));
    memcpy(act.target, m->key, 32);
    int role = ui_choice(a, "Change role", role_names[OG_CLAMP(m->role, 0, 5)]);
    if (role) {
        int next = (int)m->role + role;
        if (next >= OG_ROLE_VISITOR && next <= OG_ROLE_ADMIN) {
            act.type = OG_ACT_SET_ROLE; act.amount = (uint32_t)next;
            action(a, &act);
        }
    }
    if (ui_button(a, m->friend_ ? "Remove friend" : "Add friend")) {
        act.type = OG_ACT_FRIEND; act.amount = m->friend_ ? 0 : 1;
        action(a, &act);
    }
    if (ui_button(a, "Kick player")) { act.type = OG_ACT_KICK; action(a, &act); }
    if (m->banned) {
        if (ui_button(a, "Unban player")) { act.type = OG_ACT_UNBAN; action(a, &act); }
    } else if (ui_button(a, "Ban player")) {
        confirm(a, CONFIRM_BAN, F("Ban player %.32s from this world?", m->name));
        return;
    }
    ui_field(a, "Add friend by public key", a->friend_key, sizeof(a->friend_key), false);
    if (ui_button(a, "Add friend key")) {
        OgAction f;
        memset(&f, 0, sizeof(f));
        f.type = OG_ACT_FRIEND; f.amount = 1;
        if (og_hex_decode(a->friend_key, f.target, 32)) action(a, &f);
        else app_notice(a, "The public key must contain 64 hexadecimal characters.");
    }
    back_button(a);
}

static const char *update_state(OgUpdateState s) {
    switch (s) {
    case OG_UPDATE_IDLE: return "Idle";
    case OG_UPDATE_CHECKING: return "Checking";
    case OG_UPDATE_CURRENT: return "Up to date";
    case OG_UPDATE_AVAILABLE: return "Update available";
    case OG_UPDATE_DOWNLOADING: return "Downloading";
    case OG_UPDATE_STAGED: return "Downloaded and verified";
    case OG_UPDATE_ERROR: return "Error";
    case OG_UPDATE_DISABLED: return "Disabled";
    default: return "Unknown";
    }
}

static void updates_menu(App *a) {
    char buf[1024];
    ui_panel(a, "Updates");
    ui_label(a, F("Current version: %s", OG_VERSION));
    if (a->compat.network.name[0]) {
        ui_label(a, F("Network: %s (%s)", a->compat.network.name,
                      a->compat.network.signed_releases ? "signed releases" : "development builds"));
        if (a->compat.network.signed_releases && !a->local.verified)
            ui_label_color(a, a->local.error, 0xffd080);
    }
    ui_label(a, F("Status: %s", update_state(a->update.state)));
    if (a->update.version[0]) ui_label(a, F("Release: %s", a->update.version));
    if (a->update.message[0]) ui_label(a, a->update.message);
    if (a->update.security_update) ui_label_color(a, "This release contains a security update.", 0xffd080);
    if (a->update.total)
        ui_label(a, F("Downloaded: %.1f / %.1f MB", (double)a->update.downloaded / 1048576,
                      (double)a->update.total / 1048576));
    bool enabled = a->updater != NULL;
    if (ui_button_enabled(a, "Check for updates", enabled)) app_update_check(a, true);
    if (ui_button_enabled(a, "Download update", enabled && a->update.state == OG_UPDATE_AVAILABLE))
        if (!og_update_download(a->updater)) app_notice(a, "Could not start update download.");
    if (ui_button_enabled(a, "Install verified update", enabled && a->update.state == OG_UPDATE_STAGED))
        app_install_update(a);
    if (a->session && (a->hosting || a->joined)) {
        OgUpgradeStatus u;
        og_session_upgrade_status(a->session, &u);
        if (u.phase == OG_UPGRADE_PREPARING || u.phase == OG_UPGRADE_ROLLING)
            ui_label(a, F("Coordinated upgrade to %s: %u of %u ready", u.target, u.ready, u.total));
        bool can = enabled && (a->hosting ? (a->update.state == OG_UPDATE_STAGED || a->update.restart_required)
                                          : u.phase == OG_UPGRADE_PREPARING);
        if (ui_button_enabled(a, a->hosting ? "Upgrade all players together" : "Join coordinated upgrade", can))
            app_coordinate_upgrade(a);
        if (a->hosting && u.phase == OG_UPGRADE_PREPARING && ui_button(a, "Cancel coordinated upgrade"))
            og_session_upgrade_abort(a->session);
    }
    if (ui_button_enabled(a, "Cancel update operation", enabled)) og_update_cancel(a->updater);
    if (ui_button_enabled(a, "Save and restart into active version", enabled && a->update.restart_required)) {
        if (app_restart_updated(a)) return;
    }
    if (ui_button_enabled(a, "Roll back to previous version", enabled)) {
        if (app_rollback(a)) return;
    }
    setting(a, "auto_update", "Automatic update checks", 1);
    setting(a, "auto_download", "Automatic downloads", 1);
    setting(a, "peer_updates", "Peer-to-peer update sharing", 1);
    setting(a, "update_poll", "Check interval (seconds)", 300);
    ui_field(a, "Update source (empty uses official releases)", a->settings.update_source,
             sizeof(a->settings.update_source), false);
    ui_field(a, "Alternative update mirror", a->settings.update_mirror, sizeof(a->settings.update_mirror), false);
    if (ui_button(a, "Save update sources")) app_apply_settings(a, true);
    if (ui_button(a, "Reload live assets and configuration")) {
        app_reload(a, true);
    }
    if (ui_button(a, "Export current assets to live directory")) {
        bool ok = cl_assets_export(&a->assets, a->assets.live_dir);
        app_notice(a, ok ? "Assets exported to the live directory." : "Asset export failed.");
    }
    ui_label(a, F("Live asset directory: %s", a->assets.live_dir));
    back_button(a);
}

static void saves_menu(App *a) {
    char buf[512];
    ui_panel(a, "Save management");
    if (a->session) {
        OgWorld *w = og_session_world(a->session);
        if (w) ui_label(a, F("Current world: %s", w->name));
        if (ui_button(a, "Save now")) {
            if (app_save(a)) {
                const OgContribution *c = og_session_contribution(a->session);
                if (a->joined && c && !c->contribute_storage)
                    app_notice(a, "Local storage is disabled for this joined world.");
                else app_notice(a, "World saved.");
            }
        }
        ui_field(a, "Import / export file", a->transfer_path, sizeof(a->transfer_path), false);
        if (ui_button(a, "Export current world")) app_export_world(a, a->transfer_path);
        if (ui_button(a, "Create backup")) {
            char dir[CL_PATH], path[CL_PATH], name[160];
            bool ok = w && og_path(dir, sizeof(dir), a->data_dir, "backups") && og_mkdirs(dir);
            if (ok) {
                char id[33];
                og_hex_encode(w->id, 16, id);
                snprintf(name, sizeof(name), "%s-%llu.ogworld", id, (unsigned long long)og_unix_time());
                ok = og_path(path, sizeof(path), dir, name);
            }
            if (ok) {
                /* Avoid overwriting a backup created in the same second. */
                if (og_file_exists(path)) {
                    char original[CL_PATH];
                    og_copy(original, sizeof(original), path);
                    for (int i = 1; i < 1000 && og_file_exists(path); i++)
                        snprintf(path, sizeof(path), "%.750s.%d", original, i);
                }
                uint64_t used = 0;
                (void)used;
                OgWriter encoded;
                og_writer_init(&encoded, 16 * 1024 * 1024);
                ok = og_world_encode(w, &encoded);
                size_t needed = encoded.len;
                og_writer_free(&encoded);
                if (ok) {
                    if (needed > app_disk_remaining(a)) {
                        app_notice(a, "Backup would exceed the disk budget.");
                        ok = false;
                    } else ok = og_world_export(w, path);
                }
            }
            if (ok) {
                og_copy(a->transfer_path, sizeof(a->transfer_path), path);
                app_notice(a, "Backup created: %.150s", path);
            } else if (a->now > a->notice_until || !a->notice[0]) app_notice(a, "Backup failed.");
        }
        if (ui_button(a, "Restore previous checkpoint")) {
            confirm(a, CONFIRM_RESTORE_BACKUP, "Restore the previous checkpoint of this world? Later changes will be lost.");
            return;
        }
        if (ui_button(a, "Export conflicting local history")) {
            char path[CL_PATH];
            snprintf(path, sizeof(path), "%.740s.conflict", a->transfer_path);
            bool ok = og_session_export_conflict(a->session, path);
            app_notice(a, ok ? "Conflicting history exported." : "No conflicting history could be exported.");
        }
        ui_label(a, "Leave the current world to import or delete saved worlds.");
    } else {
        ui_field(a, "Import file", a->transfer_path, sizeof(a->transfer_path), false);
        if (ui_button(a, "Import world")) { app_import_world(a, a->transfer_path); return; }
        if (a->world_count) {
            a->selected_world = OG_CLAMP(a->selected_world, 0, a->world_count-1);
            int c = ui_choice(a, "Saved world", a->worlds[a->selected_world].name);
            if (c) a->selected_world = (a->selected_world + c + a->world_count) % a->world_count;
            if (ui_button(a, "Load selected world")) {
                char dir[96];
                og_copy(dir, sizeof(dir), a->worlds[a->selected_world].dir);
                app_load(a, dir);
                return;
            }
            if (ui_button(a, "Delete world")) {
                confirm(a, CONFIRM_DELETE, F("Delete world %.48s permanently?", a->worlds[a->selected_world].name));
                return;
            }
        } else ui_label(a, "No saved worlds.");
    }
    back_button(a);
}

static void identity_menu(App *a) {
    char buf[256], key[65];
    ui_panel(a, "Identity");
    ui_field(a, "Display name", a->player_name, sizeof(a->player_name), false);
    if (ui_button(a, "Save display name")) {
        if (!og_text_valid(a->player_name, sizeof(a->player_name), false))
            app_notice(a, "Enter a display name.");
        else {
            OgIdentity copy = a->identity;
            og_copy(copy.name, sizeof(copy.name), a->player_name);
            if (og_identity_save(&copy, a->identity_path)) {
                a->identity = copy;
                app_notice(a, "Display name saved. Existing worlds keep their recorded names until rejoined.");
            } else app_notice(a, "Could not save identity.");
            og_wipe(&copy, sizeof(copy));
        }
    }
    og_hex_encode(a->identity.public_key, 32, key);
    ui_label(a, F("Public key: %s", key));
    if (ui_button(a, "Copy public key")) og_clipboard_set(key);
    ui_field(a, "Encrypted backup file", a->identity_file, sizeof(a->identity_file), false);
    ui_field(a, "Backup passphrase (at least 8 characters)", a->passphrase, sizeof(a->passphrase), true);
    if (ui_button(a, "Back up identity")) {
        app_identity_backup(a, a->identity_file, a->passphrase);
        og_wipe(a->passphrase, sizeof(a->passphrase));
    }
    if (ui_button_enabled(a, "Restore identity", !a->session)) {
        confirm(a, CONFIRM_IDENTITY_RESTORE, "Replace your current identity with the identity from this backup?");
        return;
    }
    if (ui_button_enabled(a, "Rotate identity key", a->session && !a->rotation_pending)) {
        confirm(a, 6, "Rotate your identity key in this world? Create a new backup after rotation.");
        return;
    }
    char pending[CL_PATH];
    if (!a->session && og_path(pending, sizeof(pending), a->data_dir, "identity-rotation.key") &&
        og_file_exists(pending)) {
        ui_label(a, "An unfinished identity rotation was saved. Adopt the new key only if the world recognizes it.");
        if (ui_button(a, "Adopt pending rotated identity")) {
            OgIdentity id;
            memset(&id, 0, sizeof(id));
            if (og_identity_load(&id, pending, "Explorer") && og_identity_save(&id, a->identity_path)) {
                og_wipe(&a->identity, sizeof(a->identity));
                a->identity = id;
                og_file_remove(pending);
                a->rotation_pending = false;
                app_notice(a, "Pending identity adopted.");
            }
            og_wipe(&id, sizeof(id));
        }
        if (ui_button(a, "Discard pending rotation")) {
            og_file_remove(pending);
            a->rotation_pending = false;
            og_wipe(&a->pending_identity, sizeof(a->pending_identity));
        }
    }
    ui_label(a, "Keep your identity backup private. Without it, a lost identity cannot be recovered.");
    back_button(a);
}

static void confirm_menu(App *a) {
    ui_panel(a, "Confirm");
    ui_label(a, a->confirm_text);
    int kind = a->confirm;
    AppScreen previous = a->return_screen;
    if (ui_button(a, "Confirm")) {
        a->confirm = CONFIRM_NONE;
        app_screen(a, previous);
        switch (kind) {
        case CONFIRM_DELETE: app_delete_world(a, a->selected_world); break;
        case CONFIRM_RESTORE_BACKUP: app_restore_backup(a); break;
        case CONFIRM_BAN: {
            OgWorld *w = a->session ? og_session_world(a->session) : NULL;
            if (w && a->selected_member >= 0 && a->selected_member < w->member_count) {
                OgAction act;
                memset(&act, 0, sizeof(act));
                act.type = OG_ACT_BAN;
                memcpy(act.target, w->members[a->selected_member].key, 32);
                action(a, &act);
            }
            break;
        }
        case CONFIRM_IDENTITY_RESTORE:
            app_identity_restore(a, a->identity_file, a->passphrase, true);
            og_wipe(a->passphrase, sizeof(a->passphrase));
            break;
        case 5: app_join_public(a, a->public_address); break;
        case 6: app_rotate_identity(a); break;
        default: break;
        }
        return;
    }
    if (ui_button(a, "Cancel")) {
        og_wipe(a->passphrase, sizeof(a->passphrase));
        back(a);
    }
}

static void chat_menu(App *a) {
    ui_panel(a, "Chat");
    for (int i = 0; i < 8; i++) if (a->chat[i][0]) ui_label(a, a->chat[i]);
    ui_field(a, "Message", a->chat_input, sizeof(a->chat_input), false);
    bool send = ui_button(a, "Send");
    if (a->ui.keyboard_activate && a->ui.focus == 0) send = true;
    if (send) {
        if (a->chat_input[0] && a->session) {
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_CHAT;
            og_copy(act.text, sizeof(act.text), a->chat_input);
            if (action(a, &act)) a->chat_input[0] = 0;
        }
        app_screen(a, SCR_PLAY);
        return;
    }
    if (ui_button(a, "Cancel")) app_screen(a, SCR_PLAY);
}

static void diagnostics(App *a) {
    AppUI *u = &a->ui;
    ClRenderer *r = &a->renderer;
    OgMemStats mem = og_mem_stats();
    OgSessionStats ns;
    memset(&ns, 0, sizeof(ns));
    if (a->session) og_session_stats(a->session, &ns);
    char lines[24][192];
    int n = 0;
    snprintf(lines[n++], 192, "Frame %.2f ms (%.0f FPS)  Render %.2f ms", a->frame_ms,
             a->frame_ms > 0 ? 1000/a->frame_ms : 0, a->render_ms);
    snprintf(lines[n++], 192, "Simulation %.3f ms  Tick %d Hz", a->sim_ms, a->settings.tick_rate);
    if (r->gpu) snprintf(lines[n++], 192, "CPU %.1f%%  Graphics card %.2f ms", a->cpu_percent, (double)r->gpu_ms);
    else snprintf(lines[n++], 192, "CPU %.1f%%  Graphics card not used", a->cpu_percent);
    snprintf(lines[n++], 192, "RAM %.1f / %.1f MB  Process %.1f MB",
             (double)mem.current/1048576, (double)mem.limit/1048576,
             (double)a->hardware.process_ram/1048576);
    snprintf(lines[n++], 192, "Allocations %llu total, %llu live, %llu failed",
             (unsigned long long)mem.allocations,
             (unsigned long long)(mem.allocations-mem.frees), (unsigned long long)mem.failures);
    snprintf(lines[n++], 192, "Network up %.1f KB/s  down %.1f KB/s  peers %u",
             ns.upload_rate/1024, ns.download_rate/1024, ns.connected_peers);
    snprintf(lines[n++], 192, "Latency %.1f ms  Loss %.1f%%", ns.latency_ms, ns.loss_percent);
    unsigned loaded = 0;
    if (a->stream.chunks)
        for (int i = 0; i < CL_MAX_CHUNKS; i++)
            if (a->stream.chunks[i].used && a->stream.chunks[i].ready) loaded++;
    snprintf(lines[n++], 192, "Chunks %u loaded  %u pending  generation %.2f ms",
             loaded, a->stream.pending, a->stream.last_generation_ms);
    snprintf(lines[n++], 192, "Streaming %.2f ms  loaded %llu  unloaded %llu",
             a->stream.last_stream_ms, (unsigned long long)a->stream.loaded,
             (unsigned long long)a->stream.unloaded);
    snprintf(lines[n++], 192, "Tasks local %llu  remote %llu  failed %llu  %.2f ms",
             (unsigned long long)ns.tasks_local, (unsigned long long)ns.tasks_remote,
             (unsigned long long)ns.tasks_failed, ns.task_ms);
    snprintf(lines[n++], 192, "Save %.2f ms  Load %.2f ms", a->save_ms, a->load_ms);
    if (a->settings.detailed_diagnostics) {
        snprintf(lines[n++], 192, "3D %dx%d  triangles %llu  visible chunks %u  culled %u",
                 r->scene_width, r->scene_height, (unsigned long long)r->stats.drawn,
                 r->stats.chunks_visible, r->stats.chunks_culled);
        if (r->gpu)
            snprintf(lines[n++], 192, "%.64s  scale %.0f%%", r->gpu_name, (double)r->dynamic_scale * 100);
        snprintf(lines[n++], 192, "Mesh memory %.2f MB  allocations/s %llu",
                 (double)a->stream.mesh_bytes/1048576, (unsigned long long)a->allocations_per_second);
        snprintf(lines[n++], 192, "Terrain session %llu  fallback %llu  rejected tasks %llu",
                 (unsigned long long)a->stream.session_results,
                 (unsigned long long)a->stream.local_fallbacks,
                 (unsigned long long)ns.tasks_rejected);
        snprintf(lines[n++], 192, "Entities %u  asset cache hits %u  reloads %u",
                 a->entities.count, a->assets.cache_hits, a->assets.reloads);
        if (a->have_persistence)
            snprintf(lines[n++], 192, "Disk %.2f / %.2f MB  journal %llu",
                     (double)a->persistence.disk_bytes/1048576,
                     (double)a->persistence.disk_limit/1048576,
                     (unsigned long long)a->persistence.journal_records);
    }
    if (a->session && n < (int)OG_ARRAY_LEN(lines)) {
        OgWorld *world = og_session_world(a->session);
        if (world)
            snprintf(lines[n++], 192, "%s   %.0f, %.0f, %.0f", world->name,
                     a->body.position.x, a->body.position.y, a->body.position.z);
    }
    int width = 0;
    for (int i = 0; i < n; i++) width = OG_MAX(width, ui_text_width(u, lines[i], 1.25f));
    ui_rect(u, 8, 8, width + 16, n*15 + 12, 0x0d1d1b, u->high_contrast ? 256 : 210);
    for (int i = 0; i < n; i++) ui_text(u, 16, 14 + i*15, lines[i], 0xf4f5e9, 1.25f);
}

static void hud(App *a) {
    AppUI *u = &a->ui;
    int vw = (int)((float)a->renderer.width/u->scale);
    int vh = (int)((float)a->renderer.height/u->scale);
    if (!a->player_ready) {
        const char *s = a->session ? og_session_status(a->session) : "";
        ui_rect(u, vw/2-220, vh/2-40, 440, 80, 0x18332f, 235);
        ui_text(u, vw/2-204, vh/2-24, "Connecting to world...", 0xfff1cc, 2);
        ui_text(u, vw/2-204, vh/2+8, s ? s : "", 0xdce6d9, 1.25f);
        return;
    }

}

void ui_draw(App *a) {
    AppUI *u = &a->ui;
    ui_begin(a);
    switch (a->screen) {
    case SCR_MAIN: main_menu(a); break;
    case SCR_CREATE: create_menu(a); break;
    case SCR_LOAD: load_menu(a); break;
    case SCR_PLAY:
        if (!a->player_ready) hud(a);
        else {
            if (building_active(a)) building_hud(a);
            else city_hud(a);
            if (a->settings.diagnostics) diagnostics(a);
        }
        break;
    case SCR_MAP: case SCR_PHONE: case SCR_DIALOGUE: city_menu(a); break;
    case SCR_BUILDING: building_menu(a); break;
    case SCR_CIV: civ_menu(a); break;
    case SCR_PAUSE: pause_menu(a); break;
    case SCR_SETTINGS: settings_menu(a); break;
    case SCR_CONTROLS: controls_menu(a); break;
    case SCR_MULTIPLAYER: multiplayer_menu(a); break;
    case SCR_PLAYERS: players_menu(a); break;
    case SCR_RESOURCES: resources_menu(a); break;
    case SCR_UPDATES: updates_menu(a); break;
    case SCR_SAVES: saves_menu(a); break;
    case SCR_IDENTITY: identity_menu(a); break;
    case SCR_INVENTORY: a->screen = SCR_PHONE; a->city.phone_tab = 3; city_menu(a); break;
    case SCR_CHAT: chat_menu(a); break;
    case SCR_CONFIRM: confirm_menu(a); break;
    }
    if (a->screen != SCR_PLAY) {
        int visible = u->clip_bottom-u->clip_top;
        int max_scroll = OG_MAX(0, u->content_height-visible);
        u->scroll = OG_CLAMP(u->scroll, 0, max_scroll);
        if (max_scroll > 0) {
            int track = visible;
            int thumb = OG_MAX(20, track*visible/OG_MAX(1, u->content_height));
            int y = u->clip_top + (track-thumb)*u->scroll/max_scroll;
            ui_rect(u, u->panel_x+u->panel_w-10, y, 4, thumb, 0xe6bd70, 200);
        }
    }
    u->clip_top = u->clip_bottom = 0;
    if (a->notice[0] && a->now < a->notice_until) {
        int vw = (int)((float)a->renderer.width/u->scale);
        int width = OG_MIN(vw-20, ui_text_width(u, a->notice, 1.5f)+20);
        int x = (vw-width)/2;
        int vh = (int)((float)a->renderer.height/u->scale);
        int y = a->screen == SCR_PLAY ? 4 : vh-46;
        ui_rect(u, x, y, width, 26, 0x3c3020, 240);
        /* Long notices are wrapped by reducing the text size to fit. */
        float size = 1.5f;
        int natural = ui_text_width(u, a->notice, size);
        if (natural > width-12 && natural > 0) size *= (float)(width-12)/(float)natural;
        ui_text(u, x+6, y+7, a->notice, 0xfff1cc, size);
    }
    ui_end(a);
}
