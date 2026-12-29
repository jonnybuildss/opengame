#include "og/client.h"
#include <errno.h>
#include <ctype.h>

#define SI(field, lo, hi) {#field, CL_SET_INT, offsetof(ClSettings, field), sizeof(int), lo, hi}
#define SB(field) {#field, CL_SET_BOOL, offsetof(ClSettings, field), sizeof(int), 0, 1}
#define SS(field) {#field, CL_SET_STRING, offsetof(ClSettings, field), sizeof(((ClSettings *)0)->field), 0, 0}
#define SK(field, index) {field, CL_SET_KEY, offsetof(ClSettings, keys) + (index) * sizeof(int), sizeof(int), 1, OG_KEY_COUNT - 1}

static const ClSettingDef defs[] = {
    SI(render_distance, 1, CL_MAX_CHUNK_RADIUS),
    SI(resolution, 25, 100),
    SB(dynamic_resolution), SB(low_spec),
    SI(fps_limit, 15, 240), SI(fov, 50, 110),
    SI(sensitivity, 1, 100), SB(invert_y), SB(textures), SB(fullscreen),
    SI(volume, 0, 100), SI(effects_volume, 0, 100), SI(music_volume, 0, 100),
    SI(ambient_volume, 0, 100), SI(radio_station, 0, 99),
    SI(ui_scale, 75, 200), SI(language, 0, 2), SB(high_contrast),
    SB(diagnostics), SB(detailed_diagnostics), SB(head_bob),
    SI(pad_sensitivity, 1, 100), SB(vibration),
    SI(ram_mb, 64, 4096), SI(disk_mb, 16, 65536),
    SI(autosave_seconds, 10, 3600), SI(tick_rate, 20, 120),
    SI(port, 1, 65535), SB(discovery), SB(loopback_only), SB(internet),
    SB(contribute_compute), SB(contribute_storage), SB(relay),
    SI(cpu_percent, 1, 100), SI(contribution_memory, 1, 2048),
    SI(contribution_storage, 1, 65536),
    SI(upload_kbps, 1, 100000), SI(download_kbps, 1, 100000),
    SI(worker_threads, 0, 16),
    SB(auto_update), SB(auto_download), SB(peer_updates),
    SI(update_poll, 300, 86400),
    SI(graphics_quality, 0, CL_QUALITY_COUNT - 1),
    SB(use_opengl),
    SK("key_forward", CL_ACT_FORWARD), SK("key_back", CL_ACT_BACK),
    SK("key_left", CL_ACT_LEFT), SK("key_right", CL_ACT_RIGHT),
    SK("key_jump", CL_ACT_JUMP), SK("key_sprint", CL_ACT_SPRINT),
    SK("key_remove", CL_ACT_REMOVE), SK("key_place", CL_ACT_PLACE),
    SK("key_chat", CL_ACT_CHAT), SK("key_inventory", CL_ACT_INVENTORY),
    SK("key_diagnostics", CL_ACT_DIAGNOSTICS), SK("key_pause", CL_ACT_PAUSE),
    SK("key_previous", CL_ACT_PREVIOUS), SK("key_next", CL_ACT_NEXT),
    SK("key_pick", CL_ACT_PICK), SK("key_respawn", CL_ACT_RESPAWN),
    SK("key_fullscreen", CL_ACT_FULLSCREEN),
    SS(update_source), SS(update_mirror), SS(relay_address), SS(internet_address)
};

const ClSettingDef *cl_setting_defs(size_t *count) {
    *count = OG_ARRAY_LEN(defs);
    return defs;
}

void cl_settings_defaults(ClSettings *s) {
    memset(s, 0, sizeof(*s));
    s->render_distance = 6;
    s->resolution = 75;
    s->dynamic_resolution = 1;
    s->fps_limit = 60;
    s->fov = 75;
    s->sensitivity = 50;
    s->textures = 1;
    s->volume = 70;
    s->effects_volume = 100;
    s->music_volume = 80;
    s->radio_station = 1;
    s->ambient_volume = 45;
    s->ui_scale = 100;
    s->head_bob = 1;
    s->pad_sensitivity = 50;
    s->vibration = 1;
    s->ram_mb = 512;
    s->disk_mb = 1024;
    s->autosave_seconds = 60;
    s->tick_rate = 60;
    s->port = OG_DEFAULT_PORT;
    s->discovery = 1;
    s->internet = 1;
    /* Contributions require explicit consent. */
    s->cpu_percent = 25;
    s->contribution_memory = 64;
    s->contribution_storage = 128;
    s->upload_kbps = 256;
    s->download_kbps = 1024;
    s->worker_threads = 1;
    s->auto_update = 1;
    s->auto_download = 1;
    s->update_poll = 3600;
    s->graphics_quality = CL_QUALITY_HIGH;
    s->use_opengl = 1;
    static const int keys[CL_ACT_COUNT] = {
        'W', 'S', 'A', 'D', OG_KEY_SPACE, OG_KEY_SHIFT,
        'F', 'G', 'T', 'E', OG_KEY_F3, OG_KEY_ESCAPE,
        'Q', 'R', 'C', 'H', OG_KEY_F11
    };
    memcpy(s->keys, keys, sizeof(keys));
}

bool cl_parse_int(const char *s, long long min, long long max, long long *out) {
    if (!s || !*s) return false;
    const char *p = s;
    if (*p == '-') p++;
    if (!*p) return false;
    for (; *p; p++) if (*p < '0' || *p > '9') return false;
    errno = 0;
    char *end = NULL;
    long long v = strtoll(s, &end, 10);
    if (errno || !end || *end || v < min || v > max) return false;
    *out = v;
    return true;
}

bool cl_parse_seed(const char *s, uint64_t *out) {
    if (!s) return false;
    if (!*s) {
        uint64_t v;
        if (!og_random(&v, sizeof(v))) return false;
        *out = v;
        return true;
    }
    bool digits = true;
    for (const char *p = s; *p; p++) if (*p < '0' || *p > '9') digits = false;
    if (digits) {
        errno = 0;
        char *end;
        unsigned long long v = strtoull(s, &end, 10);
        if (errno || *end) return false;
        *out = (uint64_t)v;
        return true;
    }
    uint64_t h = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p;
        h *= 1099511628211ULL;
    }
    *out = h;
    return true;
}

static const struct { int key; const char *name; } special_keys[] = {
    {OG_KEY_SPACE, "Space"}, {OG_KEY_ESCAPE, "Escape"}, {OG_KEY_ENTER, "Enter"},
    {OG_KEY_BACKSPACE, "Backspace"}, {OG_KEY_TAB, "Tab"}, {OG_KEY_SHIFT, "Shift"},
    {OG_KEY_CTRL, "Ctrl"}, {OG_KEY_LEFT, "Left"}, {OG_KEY_RIGHT, "Right"},
    {OG_KEY_UP, "Up"}, {OG_KEY_DOWN, "Down"}, {OG_KEY_DELETE, "Delete"},
    {OG_KEY_HOME, "Home"}, {OG_KEY_END, "End"},
    {OG_KEY_F1, "F1"}, {OG_KEY_F2, "F2"}, {OG_KEY_F3, "F3"}, {OG_KEY_F4, "F4"},
    {OG_KEY_F5, "F5"}, {OG_KEY_F6, "F6"}, {OG_KEY_F7, "F7"}, {OG_KEY_F8, "F8"},
    {OG_KEY_F9, "F9"}, {OG_KEY_F10, "F10"}, {OG_KEY_F11, "F11"}, {OG_KEY_F12, "F12"}
};

const char *cl_key_name(int key, char *out, size_t cap) {
    for (size_t i = 0; i < OG_ARRAY_LEN(special_keys); i++) {
        if (special_keys[i].key == key) {
            og_copy(out, cap, special_keys[i].name);
            return out;
        }
    }
    if (cap >= 2 && ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))) {
        out[0] = (char)key; out[1] = 0;
    } else snprintf(out, cap, "Key%d", key);
    return out;
}

static bool valid_key(int key) {
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return true;
    for (size_t i = 0; i < OG_ARRAY_LEN(special_keys); i++)
        if (special_keys[i].key == key) return true;
    return false;
}

bool cl_bind_key(ClSettings *s, ClControl control, int key) {
    if (control < 0 || control >= CL_ACT_COUNT || !valid_key(key)) return false;
    /* Number keys select inventory slots. */
    if (key >= '1' && key <= '9') return false;
    for (int i = 0; i < CL_ACT_COUNT; i++) {
        if (i != (int)control && s->keys[i] == key) {
            s->keys[i] = s->keys[control];
            break;
        }
    }
    s->keys[control] = key;
    return true;
}

bool cl_settings_validate(const ClSettings *s) {
    for (size_t i = 0; i < OG_ARRAY_LEN(defs); i++) {
        const ClSettingDef *d = &defs[i];
        const char *p = (const char *)s + d->offset;
        if (d->type == CL_SET_STRING) {
            if (!og_text_valid(p, d->size, true)) return false;
        } else {
            int v;
            memcpy(&v, p, sizeof(v));
            if (v < d->min || v > d->max) return false;
        }
    }
    for (int i = 0; i < CL_ACT_COUNT; i++) {
        if (!valid_key(s->keys[i]) || (s->keys[i] >= '1' && s->keys[i] <= '9')) return false;
        for (int j = 0; j < i; j++) if (s->keys[i] == s->keys[j]) return false;
    }
    if ((uint32_t)s->contribution_memory > (uint32_t)s->ram_mb) return false;
    if (s->relay_address[0]) {
        OgAddr addr;
        if (!og_addr_parse(s->relay_address, OG_DEFAULT_PORT, &addr)) return false;
    }
    return true;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    size_t n = strlen(s);
    while (n && (s[n-1] == ' ' || s[n-1] == '\t' || s[n-1] == '\r')) s[--n] = 0;
    return s;
}

/* Apply one line of a settings file. The line is modified. */
static bool parse_line(ClSettings *s, char *line, bool *seen, bool *version) {
    char *p = trim(line);
    if (!*p || *p == '#' || *p == ';') return true;
    char *eq = strchr(p, '=');
    if (!eq) return false;
    *eq = 0;
    const char *key = trim(p), *value = trim(eq + 1);
    if (!strcmp(key, "version")) {
        if (*version || strcmp(value, "1")) return false;
        *version = true;
        return true;
    }
    size_t i;
    for (i = 0; i < OG_ARRAY_LEN(defs); i++)
        if (!strcmp(defs[i].name, key)) break;
    if (i == OG_ARRAY_LEN(defs) || seen[i]) return false;
    const ClSettingDef *d = &defs[i];
    char *dst = (char *)s + d->offset;
    if (d->type == CL_SET_STRING) {
        if (!og_text_valid(value, d->size, true) || !og_copy(dst, d->size, value)) return false;
    } else {
        long long v;
        if (d->type == CL_SET_BOOL && (!strcmp(value, "true") || !strcmp(value, "false")))
            v = !strcmp(value, "true");
        else if (!cl_parse_int(value, d->min, d->max, &v)) return false;
        int n = (int)v;
        memcpy(dst, &n, sizeof(n));
    }
    seen[i] = true;
    return true;
}

/* With skip, a line that this version cannot use is reported but does not
 * reject the rest of the file. */
static bool parse(ClSettings *s, const char *text, size_t len, bool skip, char *error, size_t cap) {
    if (error && cap) error[0] = 0;
    if (len > 65536 || memchr(text, 0, len)) {
        if (error) snprintf(error, cap, "Configuration is too large or contains NUL bytes");
        return false;
    }
    ClSettings t = *s;
    bool seen[OG_ARRAY_LEN(defs)] = {false};
    bool version = false;
    size_t pos = 0;
    unsigned line = 0, bad = 0;
    while (pos < len && (skip || !bad)) {
        size_t end = pos;
        while (end < len && text[end] != '\n') end++;
        line++;
        char buf[1024];
        bool ok = end - pos < sizeof(buf);
        if (ok) {
            memcpy(buf, text + pos, end - pos);
            buf[end - pos] = 0;
            ok = parse_line(&t, buf, seen, &version);
        }
        if (!ok && !bad) bad = line;
        pos = end + 1;
    }
    if (bad || !version) {
        if (error) snprintf(error, cap, "Invalid configuration at line %u", bad ? bad : line);
        if (!skip) return false;
    }
    if (!cl_settings_validate(&t)) {
        if (error) snprintf(error, cap, "Configuration contains conflicting controls or invalid resource limits");
        if (!skip) return false;
        /* Keep the previous values of all settings that can conflict. */
        memcpy(t.keys, s->keys, sizeof(t.keys));
        memcpy(t.relay_address, s->relay_address, sizeof(t.relay_address));
        t.ram_mb = s->ram_mb;
        t.contribution_memory = s->contribution_memory;
        if (!cl_settings_validate(&t)) return false;
    }
    *s = t;
    return true;
}

static bool load(ClSettings *s, const char *path, bool skip, char *error, size_t cap) {
    uint8_t *data = NULL; size_t len = 0;
    if (!og_file_read(path, &data, &len, 65536)) {
        if (error) snprintf(error, cap, "Could not read configuration");
        return false;
    }
    bool ok = parse(s, (const char *)data, len, skip, error, cap);
    og_free(data);
    return ok;
}

bool cl_settings_parse(ClSettings *s, const char *text, size_t len, char *error, size_t cap) {
    return parse(s, text, len, false, error, cap);
}

bool cl_settings_load(ClSettings *s, const char *path, char *error, size_t cap) {
    return load(s, path, false, error, cap);
}

bool cl_settings_load_saved(ClSettings *s, const char *path, char *error, size_t cap) {
    return load(s, path, true, error, cap);
}

bool cl_settings_save(const ClSettings *s, const char *path) {
    if (!cl_settings_validate(s)) return false;
    char buf[16384];
    size_t used = (size_t)snprintf(buf, sizeof(buf), "# OpenGame client settings\nversion=1\n");
    for (size_t i = 0; i < OG_ARRAY_LEN(defs); i++) {
        const ClSettingDef *d = &defs[i];
        const char *p = (const char *)s + d->offset;
        int n;
        if (d->type == CL_SET_STRING)
            n = snprintf(buf + used, sizeof(buf) - used, "%s=%s\n", d->name, p);
        else {
            int v; memcpy(&v, p, sizeof(v));
            n = snprintf(buf + used, sizeof(buf) - used, "%s=%d\n", d->name, v);
        }
        if (n < 0 || (size_t)n >= sizeof(buf) - used) return false;
        used += (size_t)n;
    }
    return og_file_write_atomic(path, buf, used, false);
}
