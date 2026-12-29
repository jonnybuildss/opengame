#ifndef OG_CLIENT_APP_H
#define OG_CLIENT_APP_H

#include "og/controller.h"
#include "og/client.h"
#include "city_audio.h"
#include "city_game.h"

typedef enum {
    SCR_MAIN, SCR_CREATE, SCR_LOAD, SCR_PLAY, SCR_PAUSE, SCR_SETTINGS,
    SCR_CONTROLS, SCR_MULTIPLAYER, SCR_PLAYERS, SCR_RESOURCES, SCR_UPDATES,
    SCR_SAVES, SCR_IDENTITY, SCR_INVENTORY, SCR_CHAT, SCR_CONFIRM,
    SCR_MAP, SCR_PHONE, SCR_DIALOGUE, SCR_CIV, SCR_BUILDING
} AppScreen;

typedef struct {
    char data_dir[CL_PATH];
    char install_dir[CL_PATH];
    char create[48], load[96];
    char join[1024];
    char screenshot[CL_PATH];
    char seed[96];
    char name[32];
    char identity_backup[CL_PATH], identity_restore[CL_PATH];
    char export_assets[CL_PATH];
    char relay[64], internet_address[64];
    char managed_child[CL_PATH];
    bool headless, dedicated, host, help, version;
    bool no_updates, no_audio, no_cache, no_relaunch, loopback;
    bool low_spec, force_restore, print_invite, diagnostics;
    bool has_port, has_seed, has_frames, has_seconds;
    int port, width, height;
    long long frames;
    double seconds;
    int render_distance;
    float yaw, pitch;
    bool has_yaw, has_pitch;
    int screen; /* initial menu for screenshots */
    bool join_public, relay_server;
    int relay_clients, relay_bandwidth;
    char preview[24];
    float hour;
    int weather;
    bool has_hour, has_weather;
    bool resume;
} AppOptions;

#define UI_MAX_WIDGETS 160

typedef struct {
    ClRenderer *r;
    OgInput in;
    float scale;
    int focus, count, previous_count;
    int editing;
    bool keyboard_activate;
    int adjust;
    bool consumed_click;
    bool high_contrast;
    int language;
    int x, y, width;       /* current layout cursor in virtual pixels */
    int panel_x, panel_y, panel_w, panel_h;
    int scroll, content_height;
    int clip_top, clip_bottom;
    bool follow_focus;
    int binding;           /* control waiting for a key, or -1 */
    double repeat_time;
    int repeat_key;
    bool repeat;
    char *selected_field;
    bool field_focused;    /* a text field was chosen in the last frame */
    bool typing;           /* the keyboard on the screen is open */
    bool type_chosen, type_capitals;
    int type_row, type_column;
    char typed;            /* chosen there, for the next frame */
    struct {
        char key[64];
        char value[128];
    } translations[128];
    int translation_count;
} AppUI;

typedef struct {
    char dir[96];
    char name[48];
    uint64_t seed;
    bool valid;
} SavedWorld;

enum {
    P_HOME, P_PROFILE, P_BANK, P_MARKET, P_WORK, P_BUSINESS, P_STOCKS, P_COUNTRIES,
    P_GOVERNMENT, P_WAR, P_SPORTS, P_SOCIETY, P_PROPERTY, P_CRAFT, P_TRADE, P_NEWS,
    P_CAREER, P_FAMILY, P_LIFESTYLE, P_GUILD, P_REALTY, P_FINANCE, P_LEISURE, P_CRIME,
    P_STATE, P_GOALS, P_BUILD, P_POLITICS, P_ROUTES, P_MEDIA, P_WORLD, P_PLAYERS,
    P_STATS, P_GUIDE, P_AUCTION, P_COUNT
};

typedef struct {
    int page;
    int country, good, company, industry, team, quantity, player, choice;
    char name[24];
    int travel_to;
    double travel_since;
    OgVec3 travel_from;
    uint32_t seen_country;
    char seen_news[80];
    bool world_map;
    ClMesh flags[OG_COUNTRIES];
    ClMesh ball;
    ClMesh props[16];
    ClMesh builds[8];
    OgVec3 pet_pos, police_pos;
    float pet_yaw, police_yaw;
    bool pet_placed, police_active;
    double police_time;
    int activity;      /* 0 none, otherwise activity kind + 1 */
    int activity_step;
    double activity_end;
    OgVec3 activity_goal;
    ClMesh wildlife[2];
    bool battle;
    OgVec3 foes[6];
    int foe_hp[6];
    double battle_hit, foe_attack;
    bool soccer;
    OgVec3 soccer_ball, soccer_vel;
    bool meshes;
} CivUI;

enum { CONFIRM_NONE, CONFIRM_DELETE, CONFIRM_RESTORE_BACKUP, CONFIRM_BAN, CONFIRM_IDENTITY_RESTORE };

typedef struct {
    AppOptions opt;
    ClSettings settings;
    char data_dir[CL_PATH];
    char settings_path[CL_PATH];
    char identity_path[CL_PATH];
    char install_dir[CL_PATH];
    char active_exe[CL_PATH];
    char managed_config[CL_PATH];
    char managed_version[32];
    bool restart_requested, use_managed, restart_host;
    bool gpu_failed; /* until the player turns the setting off and on again */
    char restart_world[96];
    bool metadata_written;

    OgIdentity identity;
    OgWindow *window;
    OgWindow *launch_window; /* shows update progress until window exists */
    OgSession *session;
    OgDiscovery *discovery;
    OgUpdater *updater;
    bool hosting, joined, incompatible_reported;
    char current_world[96];
    bool captured, quit;
    int exit_code;

    ClAssets assets;
    ClStream stream;
    ClRenderer renderer;
    ClAudio audio;
    CityAudio sound;
    ClEntities entities;
    ClMesh character;
    AppUI ui;
    ClPad pad;
    double keep_awake;     /* time to tell the system again that someone is playing */
    AppScreen screen, return_screen;

    OgBody body;
    OgVec3 previous_position;
    float yaw, pitch;
    bool player_ready;
    double accumulator;
    uint64_t ticks;
    bool jump_queued;
    double step_distance;
    double action_cooldown;
    int selected;
    OgHit target;

    double now, last_save, last_update_check, last_reload, last_diag;
    double frame_ms, sim_ms, render_ms, save_ms, load_ms;
    double cpu_percent, dynamic_timer, slow_time;
    OgHardware hardware;
    uint64_t last_allocations, allocations_per_second;
    uint64_t config_fingerprints[3];

    OgUpdateStatus update;
    OgPersistenceStats persistence;
    bool have_persistence;
    OgPersistence *persistence_handle; /* borrowed; owned by session */

    SavedWorld worlds[128];
    int world_count, selected_world;
    char world_name[48], world_seed[96];
    char invitation[1024], generated_invite[1024];
    char transfer_path[CL_PATH];
    char chat_input[96];
    char passphrase[128], identity_file[CL_PATH];
    char player_name[32];
    int invite_role, create_access;
    int invite_uses;
    char invite_bound[65];
    double invite_limit;   /* a wanted invitation waits for the router until then */
    bool invite_everywhere; /* the invitation also works outside this home */
    OgRouterState internet_reported;
    char public_address[64];
    char friend_key[65];
    bool rotation_pending;
    OgIdentity pending_identity;
    int selected_member;
    int settings_tab;
    int confirm;
    char confirm_text[160];

    char chat[8][192];
    double chat_time[8];
    char notice[192];
    double notice_until;

    OgDiscovered discovered[OG_MAX_DISCOVERED];
    size_t discovered_count;
    CityGame city;
    CivUI civ;
    struct OgBuildUI *building;

    OgLocalRelease local;
    OgSessionCompat compat;
    /* Verifies releases stored on this computer. Desktop releases sign their
     * updates while compat.network, which other players see, stays unsigned. */
    OgNetwork releases;
    uint8_t policy_raw[OG_POLICY_MAX_BYTES];
    size_t policy_len;
    OgSecurityPolicy policy;
    char managed_id[64];
    char rejected_managed[64];
    char upgrade_answered[32];
    char auto_installed[32];
    bool resume_restart;
    bool upgrade_consented;
    char join_address[512];
    bool join_was_public;
} App;

void civ_menu(App *a);
void civ_tick(App *a, double dt);
void civ_hud(App *a);
bool civ_send(App *a, uint8_t op, int x, int y, uint32_t amount);
void civ_open(App *a, int page);
void civ_world_map(App *a);
void civ_render(App *a, OgVec3 feet);
void civ_free(App *a);

void app_init_compat(App *a);
void app_attach_asset_check(App *a);
void app_free_compat(App *a);
void app_compat_poll(App *a);
bool app_install_update(App *a);
bool app_install_at_launch(App *a);
bool app_rollback(App *a);
bool app_coordinate_upgrade(App *a);
bool app_resume_session(App *a);
bool app_select_release_for_save(App *a, const char *world, uint32_t format);
bool app_select_release_for_peer(App *a);
void app_store_policy(App *a);

/* City gameplay, ambient simulation and interfaces. */
void city_reset(App *a);
void city_free(App *a);
void city_start(App *a);
void city_tick(App *a, double dt);
void city_camera(App *a, OgVec3 feet, ClCamera *cam);
void city_render_entities(App *a, OgVec3 feet);
bool city_destination(App *a, OgVec3 *out, char *name, size_t cap);
void city_hud(App *a);
void city_menu(App *a);
bool city_input(App *a);
bool app_shortcut_available(const App *a, int key);
bool building_active(const App *a);
float city_hour(App *a);
OgMember *city_member(App *a);
void city_sound(App *a, double dt);
void city_sound_stop(App *a);
void city_radio(App *a, int direction);
void city_radio_hud(App *a, int right, int bottom);
bool app_quick_play(App *a);
void app_submit_position(App *a);

/* UI primitives */
const uint8_t *cl_font_glyph(unsigned c);
void cl_font_draw(uint32_t *pixels, int width, int height, int x, int y,
                  const char *text, size_t len, int scale, uint32_t color);
const char *ui_tr(AppUI *ui, const char *text);
void ui_rect(AppUI *ui, int x, int y, int w, int h, uint32_t color, unsigned alpha);
void ui_round(AppUI *ui, int x, int y, int w, int h, int radius, uint32_t color, unsigned alpha);
int ui_text_width(AppUI *ui, const char *text, float size);
void ui_text(AppUI *ui, int x, int y, const char *text, uint32_t color, float size);
void ui_begin(App *a);
void ui_end(App *a);
void ui_panel(App *a, const char *title);
bool ui_button(App *a, const char *label);
bool ui_button_enabled(App *a, const char *label, bool enabled);
void ui_label(App *a, const char *label);
void ui_label_color(App *a, const char *label, uint32_t color);
bool ui_field(App *a, const char *label, char *value, size_t cap, bool secret);
int ui_choice(App *a, const char *label, const char *value);
void ui_draw(App *a);
void ui_load_locale(App *a);

/* Application */
void app_notice(App *a, const char *fmt, ...);
void app_reload(App *a, bool force);
uint64_t app_disk_remaining(App *a);
void app_screen(App *a, AppScreen screen);

/* What the router says about friends on the internet, or "". forward becomes the port
 * that the player should forward by hand, or 0. */
const char *app_internet_text(const App *a, int *forward);
/* Whether that may change within seconds, so that an invitation should wait for it. */
bool app_internet_pending(const App *a);
/* For a host without a window: write it to the terminal when it changes. */
void app_report_internet(App *a);
bool app_create(App *a, const char *name, uint64_t seed);
bool app_load(App *a, const char *which);
bool app_join(App *a, const char *invitation);
bool app_join_public(App *a, const char *address);
bool app_rotate_identity(App *a);
void app_sync_identity(App *a);
bool app_close_world(App *a);
bool app_save(App *a);
bool app_host(App *a);
void app_refresh_worlds(App *a);
void app_apply_settings(App *a, bool persist);
void app_tick(App *a, double dt);
void app_render(App *a, double alpha);
bool app_interact(App *a, bool place);
void app_update_check(App *a, bool force);
bool app_restart_updated(App *a);
bool app_delete_world(App *a, int index);
bool app_restore_backup(App *a);
bool app_import_world(App *a, const char *path);
bool app_export_world(App *a, const char *path);
void app_respawn(App *a);
bool app_identity_backup(App *a, const char *path, const char *passphrase);
bool app_identity_restore(App *a, const char *path, const char *passphrase, bool force);

bool app_create_updater(App *a);
void app_init_updater(App *a);
void app_refresh_target(App *a);
void app_config_saved(App *a);
bool cli_parse(AppOptions *o, int argc, char **argv, char *error, size_t cap);
void cli_help(FILE *out);

#endif
