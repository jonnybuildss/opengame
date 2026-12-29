#ifndef OG_CLIENT_RUNTIME_H
#define OG_CLIENT_RUNTIME_H
#include "app.h"
#include "og/client_updates.h"
#include <signal.h>

extern volatile sig_atomic_t cl_interrupted;
void cl_on_signal(int sig);
bool same_path(const char *a, const char *b);
bool detect_installation(App *a, char *exe, size_t cap);
bool spawn_managed(App *a, const char *exe, int argc, char **argv, bool restart);
void config_paths(App *a, char paths[3][CL_PATH]);
void apply_command_overrides(App *a);
void load_config_layer(App *a, int layer, const char *path);
void process_input(App *a);
void poll_messages(App *a);
void sample_diagnostics(App *a);
bool read_passphrase(char *out, size_t cap);
int run_relay(App *a);
bool resize_renderer(App *a);
void lower_quality(App *a);
bool active_release(App *a, OgUpdateRelease *release);
void app_reload(App *a, bool force);

typedef enum {
    LAUNCH_CONTINUE, /* run the version that is already here */
    LAUNCH_UPDATED,  /* a newer version is now the active one */
    LAUNCH_QUIT      /* the player closed the window */
} LaunchUpdate;
LaunchUpdate app_launch_update(App *a);
void app_close_launch_window(App *a);

#endif
