#include "app.h"
#include <errno.h>

typedef enum {
    O_HELP, O_VERSION, O_DATA, O_HEADLESS, O_DEDICATED, O_CREATE, O_LOAD,
    O_SEED, O_HOST, O_JOIN, O_PORT, O_SCREENSHOT, O_FRAMES, O_SECONDS,
    O_WIDTH, O_HEIGHT, O_NAME, O_ID_BACKUP, O_ID_RESTORE, O_FORCE,
    O_NO_UPDATES, O_NO_AUDIO, O_NO_CACHE, O_NO_RELAUNCH, O_INSTALL,
    O_LOOPBACK, O_LOW, O_DISTANCE, O_RELAY, O_INTERNET, O_EXPORT_ASSETS, O_INVITE,
    O_DIAG, O_YAW, O_PITCH, O_SCREEN,     O_JOIN_PUBLIC, O_RELAY_SERVER, O_RELAY_CLIENTS, O_RELAY_BANDWIDTH,
    O_PREVIEW, O_HOUR, O_WEATHER, O_MANAGED, O_RESUME, O_COUNT
} Option;

static const struct { const char *name; bool value; const char *help; } options[O_COUNT] = {
    {"--help", false, "Show this help"},
    {"--version", false, "Show version"},
    {"--data-dir", true, "Use PATH for settings, identity, worlds and live assets"},
    {"--headless", false, "Run without a window or audio"},
    {"--dedicated", false, "Run a headless community node and host the world"},
    {"--create", true, "Create a world named NAME"},
    {"--load", true, "Load a world by name or saved directory"},
    {"--seed", true, "Set the seed for a created world"},
    {"--host", false, "Host the created or loaded world"},
    {"--join", true, "Join using an invitation or pinned direct address"},
    {"--port", true, "Set hosting port (0 chooses an available port)"},
    {"--screenshot", true, "Render a .bmp or .ppm image and exit"},
    {"--frames", true, "Exit after N loop iterations"},
    {"--seconds", true, "Exit after N seconds"},
    {"--width", true, "Set initial window width"},
    {"--height", true, "Set initial window height"},
    {"--name", true, "Set the local player display name"},
    {"--identity-backup", true, "Write an encrypted identity backup; read passphrase from stdin"},
    {"--identity-restore", true, "Restore an encrypted identity; read passphrase from stdin"},
    {"--force", false, "Allow identity restoration to replace an existing identity"},
    {"--no-updates", false, "Disable update checks and update networking"},
    {"--no-audio", false, "Disable audio output"},
    {"--no-cache", false, "Disable the on-disk generated asset cache"},
    {"--no-relaunch", false, "Run this executable without forwarding to the active managed version"},
    {"--install-dir", true, "Set the managed update installation directory"},
    {"--loopback", false, "Bind multiplayer hosting to loopback only"},
    {"--low-spec", false, "Enable low-spec rendering for this run"},
    {"--render-distance", true, "Set render distance in chunks (1-8)"},
    {"--relay", true, "Use a community relay at numeric IPv4:port"},
    {"--internet-address", true, "Put this numeric IPv4:port into invitations, for a port you forward yourself"},
    {"--export-assets", true, "Export generated assets to PATH and exit"},
    {"--print-invite", false, "Print a hosting invitation to standard output"},
    {"--diagnostics", false, "Enable diagnostics and print a final summary"},
    {"--yaw", true, "Set initial camera yaw in degrees"},
    {"--pitch", true, "Set initial camera pitch in degrees"},
    {"--screen", true, "Open a menu: main, create, load, settings, controls, multiplayer, resources, updates, saves, identity"},
    {"--join-public", true, "Join a public world at numeric IPv4:port, trusting its key for this session"},
    {"--relay-server", false, "Run a dedicated community relay without a window"},
    {"--relay-clients", true, "Set maximum relay clients (1-256)"},
    {"--relay-bandwidth", true, "Set relay forwarding limit in kbit/s"},
    {"--preview", true, "Screenshot preview: street, interior, park, countryside, drive, map, phone"},
    {"--hour", true, "Set the displayed time of day for a screenshot (0-24)"},
    {"--weather", true, "Set the weather for a screenshot: clear, cloudy, rain, storm, heatwave, snow"},
    /* Copies that players downloaded earlier start newer versions with this option. */
    {"--managed-child", true, "Internal: indicate a forwarded managed launch"},
    {"--resume", false, "Internal: rejoin the world saved before a restart"}
};

void cli_help(FILE *out) {
    fprintf(out, "OpenGame %s\nUsage: opengame [options]\n\n", OG_VERSION);
    for (int i = 0; i < O_MANAGED; i++) {
        char label[40];
        snprintf(label, sizeof(label), "%s%s", options[i].name, options[i].value ? " VALUE" : "");
        fprintf(out, "  %-28s %s\n", label, options[i].help);
    }
}

static bool fail(char *error, size_t cap, const char *message, const char *arg) {
    snprintf(error, cap, "%s: %.160s", message, arg ? arg : "");
    return false;
}

static bool number(const char *s, double min, double max, double *out) {
    if (!s || !*s) return false;
    /* Accept plain decimal notation only. */
    bool digit = false, dot = false;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] >= '0' && s[i] <= '9') digit = true;
        else if (s[i] == '.' && !dot) dot = true;
        else if (s[i] == '-' && i == 0) continue;
        else return false;
    }
    if (!digit) return false;
    errno = 0;
    char *end;
    double v = strtod(s, &end);
    if (errno || *end || !isfinite(v) || v < min || v > max) return false;
    *out = v;
    return true;
}

bool cli_parse(AppOptions *o, int argc, char **argv, char *error, size_t cap) {
    memset(o, 0, sizeof(*o));
    o->width = 1280; o->height = 720;
    o->screen = -1;
    bool seen[O_COUNT] = {false};
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        int k;
        if (!strcmp(arg, "-h")) arg = "--help";
        for (k = 0; k < O_COUNT; k++) if (!strcmp(arg, options[k].name)) break;
        if (k == O_COUNT) return fail(error, cap, "Unknown argument", arg);
        if (seen[k]) return fail(error, cap, "Duplicate argument", arg);
        seen[k] = true;
        const char *v = NULL;
        if (options[k].value) {
            if (i + 1 >= argc) return fail(error, cap, "Missing value for", arg);
            v = argv[++i];
            if (!*v || !strncmp(v, "--", 2)) return fail(error, cap, "Missing value for", arg);
            if (!og_text_valid(v, 1024, false)) return fail(error, cap, "Invalid value for", arg);
        }
        char *dst = NULL; size_t size = 0;
        long long n = 0;
        double d = 0;
#define COPY(field) do { dst = o->field; size = sizeof(o->field); } while (0)
        switch (k) {
        case O_HELP: o->help = true; break;
        case O_VERSION: o->version = true; break;
        case O_DATA: COPY(data_dir); break;
        case O_HEADLESS: o->headless = true; break;
        case O_DEDICATED: o->dedicated = o->headless = o->host = true; break;
        case O_CREATE: COPY(create); break;
        case O_LOAD: COPY(load); break;
        case O_SEED: COPY(seed); o->has_seed = true; break;
        case O_HOST: o->host = true; break;
        case O_JOIN: COPY(join); break;
        case O_PORT:
            if (!cl_parse_int(v, 0, 65535, &n)) return fail(error, cap, "Invalid port", v);
            o->port = (int)n; o->has_port = true; break;
        case O_SCREENSHOT: {
            COPY(screenshot);
            const char *ext = strrchr(v, '.');
            if (!ext || (strcmp(ext, ".bmp") && strcmp(ext, ".ppm") &&
                         strcmp(ext, ".BMP") && strcmp(ext, ".PPM")))
                return fail(error, cap, "Screenshot must end in .bmp or .ppm", v);
            break;
        }
        case O_FRAMES:
            if (!cl_parse_int(v, 1, 1000000000, &n)) return fail(error, cap, "Invalid frame count", v);
            o->frames = n; o->has_frames = true; break;
        case O_SECONDS:
            if (!number(v, .001, 604800, &d)) return fail(error, cap, "Invalid duration", v);
            o->seconds = d; o->has_seconds = true; break;
        case O_WIDTH:
            if (!cl_parse_int(v, 320, 2560, &n)) return fail(error, cap, "Invalid width", v);
            o->width = (int)n; break;
        case O_HEIGHT:
            if (!cl_parse_int(v, 240, 1600, &n)) return fail(error, cap, "Invalid height", v);
            o->height = (int)n; break;
        case O_NAME: COPY(name); break;
        case O_ID_BACKUP: COPY(identity_backup); break;
        case O_ID_RESTORE: COPY(identity_restore); break;
        case O_FORCE: o->force_restore = true; break;
        case O_NO_UPDATES: o->no_updates = true; break;
        case O_NO_AUDIO: o->no_audio = true; break;
        case O_NO_CACHE: o->no_cache = true; break;
        case O_NO_RELAUNCH: o->no_relaunch = true; break;
        case O_INSTALL: COPY(install_dir); break;
        case O_LOOPBACK: o->loopback = true; break;
        case O_LOW: o->low_spec = true; break;
        case O_DISTANCE:
            if (!cl_parse_int(v, 1, CL_MAX_CHUNK_RADIUS, &n)) return fail(error, cap, "Invalid render distance", v);
            o->render_distance = (int)n; break;
        case O_RELAY: COPY(relay); break;
        case O_INTERNET: {
            OgAddr addr;
            if (!og_addr_parse(v, OG_DEFAULT_PORT, &addr) || !addr.ip || !addr.port)
                return fail(error, cap, "Invalid internet address", v);
            COPY(internet_address); break;
        }
        case O_EXPORT_ASSETS: COPY(export_assets); break;
        case O_INVITE: o->print_invite = true; break;
        case O_DIAG: o->diagnostics = true; break;
        case O_YAW:
            if (!number(v, -360, 360, &d)) return fail(error, cap, "Invalid yaw", v);
            o->yaw = (float)(d * 3.141592653589793 / 180); o->has_yaw = true; break;
        case O_PITCH:
            if (!number(v, -89, 89, &d)) return fail(error, cap, "Invalid pitch", v);
            o->pitch = (float)(d * 3.141592653589793 / 180); o->has_pitch = true; break;
        case O_SCREEN: {
            static const struct { const char *name; int screen; } screens[] = {
                {"main", SCR_MAIN}, {"create", SCR_CREATE}, {"load", SCR_LOAD},
                {"settings", SCR_SETTINGS}, {"controls", SCR_CONTROLS},
                {"multiplayer", SCR_MULTIPLAYER}, {"resources", SCR_RESOURCES},
                {"updates", SCR_UPDATES}, {"saves", SCR_SAVES}, {"identity", SCR_IDENTITY}
            };
            for (size_t j = 0; j < OG_ARRAY_LEN(screens); j++)
                if (!strcmp(v, screens[j].name)) o->screen = screens[j].screen;
            if (o->screen < 0) return fail(error, cap, "Unknown screen", v);
            break;
        }
        case O_JOIN_PUBLIC: COPY(join); o->join_public = true; break;
        case O_RELAY_SERVER: o->relay_server = o->headless = true; break;
        case O_RELAY_CLIENTS:
            if (!cl_parse_int(v, 1, 256, &n)) return fail(error, cap, "Invalid relay client limit", v);
            o->relay_clients = (int)n; break;
        case O_RELAY_BANDWIDTH:
            if (!cl_parse_int(v, 1, 1000000, &n)) return fail(error, cap, "Invalid relay bandwidth", v);
            o->relay_bandwidth = (int)n; break;
        case O_PREVIEW:
            if (strcmp(v,"street") && strcmp(v,"interior") && strcmp(v,"park") &&
                strcmp(v,"countryside") && strcmp(v,"drive") && strcmp(v,"map") && strcmp(v,"phone"))
                return fail(error,cap,"Unknown preview",v);
            COPY(preview); break;
        case O_HOUR:
            if (!number(v,0,24,&d)) return fail(error,cap,"Invalid hour",v);
            o->hour=(float)d; o->has_hour=true; break;
        case O_WEATHER: {
            static const char *const names[CL_WEATHER_COUNT] = {"clear", "cloudy", "rain", "storm", "heatwave", "snow"};
            for (int j = 0; j < CL_WEATHER_COUNT; j++)
                if (!strcmp(v, names[j])) { o->weather = j; o->has_weather = true; }
            if (!o->has_weather) return fail(error, cap, "Unknown weather", v);
            break;
        }
        case O_MANAGED: COPY(managed_child); break;
        case O_RESUME: o->resume = true; break;
        default: return fail(error, cap, "Unknown argument", arg);
        }
#undef COPY
        if (dst && !og_copy(dst, size, v)) return fail(error, cap, "Value too long for", arg);
    }
    if (seen[O_JOIN] && seen[O_JOIN_PUBLIC])
        return fail(error, cap, "Choose only one joining option", "");
    if ((seen[O_RELAY_CLIENTS] || seen[O_RELAY_BANDWIDTH]) && !o->relay_server)
        return fail(error, cap, "Relay limits require", "--relay-server");
    if (o->relay_server) {
        for (int k = 0; k < O_COUNT; k++) {
            if (!seen[k]) continue;
            switch (k) {
            case O_RELAY_SERVER: case O_RELAY_CLIENTS: case O_RELAY_BANDWIDTH:
            case O_PORT: case O_LOOPBACK: case O_FRAMES: case O_SECONDS:
            case O_DIAG: case O_DATA: case O_HEADLESS: case O_NO_RELAUNCH:
            case O_MANAGED: case O_INSTALL:
                break;
            default: return fail(error, cap, "Option cannot be combined with --relay-server", options[k].name);
            }
        }
        return true;
    }
    if (o->help || o->version) {
        if (argc != 2) return fail(error, cap, "Help and version cannot be combined with other arguments", "");
        return true;
    }
    int modes = (o->create[0] != 0) + (o->load[0] != 0) + (o->join[0] != 0);
    if (modes > 1) return fail(error, cap, "Choose only one of --create, --load and --join", "");
    if (o->host && !o->create[0] && !o->load[0])
        return fail(error, cap, "Hosting requires --create or --load", "");
    if (o->has_seed && !o->create[0]) return fail(error, cap, "--seed requires", "--create");
    if (o->has_seed) {
        uint64_t seed;
        if (!cl_parse_seed(o->seed, &seed)) return fail(error, cap, "Invalid seed", o->seed);
    }
    if (o->print_invite && !o->host) return fail(error, cap, "--print-invite requires", "--host");
    int utilities = (o->identity_backup[0] != 0) + (o->identity_restore[0] != 0) + (o->export_assets[0] != 0);
    if (utilities > 1 || (utilities && (modes || o->host || o->screenshot[0] || o->headless)))
        return fail(error, cap, "Utility commands cannot be combined with each other or a game session", "");
    if (o->force_restore && !o->identity_restore[0])
        return fail(error, cap, "--force requires", "--identity-restore");
    if (o->headless && !o->screenshot[0] && !modes)
        return fail(error, cap, "Headless mode requires --create, --load, --join or --screenshot", "");
    if ((seen[O_PREVIEW] || seen[O_HOUR]) && !o->screenshot[0])
        return fail(error, cap, "Preview options require", "--screenshot");
    return true;
}
