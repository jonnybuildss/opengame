#include "../gameplay/app.h"
#include <stdarg.h>

static const struct { const char *en, *es, *fr; } translations[] = {
    {"Create world", "Crear mundo", "Créer un monde"},
    {"Load world", "Cargar mundo", "Charger un monde"},
    {"Multiplayer", "Multijugador", "Multijoueur"},
    {"Settings", "Ajustes", "Paramètres"},
    {"Updates", "Actualizaciones", "Mises à jour"},
    {"Exit", "Salir", "Quitter"},
    {"Back", "Volver", "Retour"},
    {"Resume", "Continuar", "Reprendre"},
    {"Save and return to main menu", "Guardar y volver al menú", "Enregistrer et quitter le monde"},
    {"Inventory", "Inventario", "Inventaire"},
    {"Controls", "Controles", "Commandes"},
    {"Identity", "Identidad", "Identité"},
    {"Resource contribution", "Contribución de recursos", "Contribution de ressources"},
    {"Save management", "Gestión de partidas", "Gestion des sauvegardes"},
    {"Player management", "Gestión de jugadores", "Gestion des joueurs"},
    {"World name", "Nombre del mundo", "Nom du monde"},
    {"Seed", "Semilla", "Graine"},
    {"Create", "Crear", "Créer"},
    {"Cancel", "Cancelar", "Annuler"},
    {"Confirm", "Confirmar", "Confirmer"},
    {"On", "Sí", "Oui"},
    {"Off", "No", "Non"},
    {"Paused", "En pausa", "En pause"},
    {"Host this world", "Alojar este mundo", "Héberger ce monde"},
    {"Join", "Unirse", "Rejoindre"},
    {"Create invitation", "Crear invitación", "Créer une invitation"},
    {"Copy invitation", "Copiar invitación", "Copier l'invitation"},
    {"Paste invitation", "Pegar invitación", "Coller l'invitation"},
    {"Save now", "Guardar ahora", "Enregistrer maintenant"},
    {"Graphics", "Gráficos", "Graphismes"},
    {"Audio and interface", "Audio e interfaz", "Audio et interface"},
    {"Resources and network", "Recursos y red", "Ressources et réseau"},
    {"Send", "Enviar", "Envoyer"},
    {"Chat", "Chat", "Discussion"},
    {"Check for updates", "Buscar actualizaciones", "Rechercher des mises à jour"},
    {"Delete world", "Eliminar mundo", "Supprimer le monde"},
    {"Explore. Gather. Build together.", "Explora. Recolecta. Construye en equipo.", "Explorez. Récoltez. Construisez ensemble."},
    {"Grass", "Hierba", "Herbe"}, {"Soil", "Tierra", "Terre"},
    {"Stone", "Piedra", "Pierre"}, {"Sand", "Arena", "Sable"},
    {"Wood", "Madera", "Bois"}, {"Leaves", "Hojas", "Feuilles"},
    {"Snow", "Nieve", "Neige"}, {"Water", "Agua", "Eau"},
    {"Brick", "Ladrillo", "Brique"}, {"Roof", "Techo", "Toit"},
    {"Road", "Camino", "Route"}, {"Flower", "Flor", "Fleur"},
    {"Cloth", "Tela", "Tissu"}, {"Crystal", "Cristal", "Cristal"},
    {"Air", "Aire", "Air"}
};

const char *ui_tr(AppUI *ui, const char *text) {
    for (int i = 0; i < ui->translation_count; i++)
        if (!strcmp(ui->translations[i].key, text)) return ui->translations[i].value;
    if (ui->language) {
        for (size_t i = 0; i < OG_ARRAY_LEN(translations); i++)
            if (!strcmp(translations[i].en, text))
                return ui->language == 1 ? translations[i].es : translations[i].fr;
    }
    return text;
}

void ui_load_locale(App *a) {
    AppUI *ui = &a->ui;
    ui->language = a->settings.language;
    ui->translation_count = 0;
    static const char *codes[] = {"en", "es", "fr"};
    char name[32], path[CL_PATH];
    snprintf(name, sizeof(name), "locale-%s.txt", codes[OG_CLAMP(ui->language, 0, 2)]);
    const char *dirs[2] = {a->assets.managed_dir, a->assets.live_dir};
    for (int d = 0; d < 2; d++) {
        if (!dirs[d][0] || !og_path(path, sizeof(path), dirs[d], name)) continue;
        uint8_t *data = NULL; size_t len = 0;
        if (!og_file_read(path, &data, &len, 32768)) continue;
        size_t pos = 0;
        while (pos < len) {
            size_t end = pos;
            while (end < len && data[end] != '\n') end++;
            char line[256];
            size_t n = end - pos;
            if (n && data[end-1] == '\r') n--;
            if (n < sizeof(line)) {
                memcpy(line, data + pos, n); line[n] = 0;
                char *eq = memchr(line, '=', n);
                if (eq && line[0] != '#') {
                    *eq = 0;
                    const char *value = eq + 1;
                    if (og_text_valid(line, 64, false) && og_text_valid(value, 128, true)) {
                        int index = -1;
                        for (int i = 0; i < ui->translation_count; i++)
                            if (!strcmp(ui->translations[i].key, line)) index = i;
                        if (index < 0 && ui->translation_count < 128) index = ui->translation_count++;
                        if (index >= 0) {
                            og_copy(ui->translations[index].key, 64, line);
                            og_copy(ui->translations[index].value, 128, value);
                        }
                    }
                }
            }
            pos = end + 1;
        }
        og_free(data);
    }
}

static int sx(const AppUI *ui, int x) { return (int)lroundf((float)x * ui->scale); }

void ui_rect(AppUI *ui, int x, int y, int w, int h, uint32_t color, unsigned alpha) {
    ClRenderer *r = ui->r;
    if (!r || !r->pixels || w <= 0 || h <= 0) return;
    int x0 = OG_MAX(0, sx(ui, x)), y0 = OG_MAX(0, sx(ui, y));
    int x1 = OG_MIN(r->width, sx(ui, x+w)), y1 = OG_MIN(r->height, sx(ui, y+h));
    if (ui->clip_bottom > ui->clip_top) {
        y0 = OG_MAX(y0, sx(ui, ui->clip_top));
        y1 = OG_MIN(y1, sx(ui, ui->clip_bottom));
    }
    if (alpha > 256) alpha = 256;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = r->pixels + (size_t)yy * (size_t)r->width;
        for (int xx = x0; xx < x1; xx++) {
            if (alpha == 256) row[xx] = color;
            else {
                uint32_t p = row[xx];
                unsigned inv = 256 - alpha;
                uint32_t rb = (((p & 0xff00ff)*inv + (color & 0xff00ff)*alpha) >> 8) & 0xff00ff;
                uint32_t g = (((p & 0x00ff00)*inv + (color & 0x00ff00)*alpha) >> 8) & 0xff00;
                row[xx] = rb | g;
            }
        }
    }
}

static unsigned next_char(const unsigned char **p) {
    unsigned c = **p;
    (*p)++;
    if (c < 128) return c;
    int extra = (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 0;
    if (!extra) return '?';
    unsigned value = c & (unsigned)(0x3f >> extra);
    for (int i = 0; i < extra; i++) {
        if ((**p & 0xc0) != 0x80) return '?';
        value = (value << 6) | (**p & 0x3f);
        (*p)++;
    }
    return value;
}

int ui_text_width(AppUI *ui, const char *text, float size) {
    (void)ui;
    int count = 0, max = 0;
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        unsigned c = next_char(&p);
        if (c == '\n') { max = OG_MAX(max, count); count = 0; }
        else count++;
    }
    max = OG_MAX(max, count);
    return (int)ceilf((float)max * 6 * size);
}

void ui_text(AppUI *ui, int x, int y, const char *text, uint32_t color, float size) {
    ClRenderer *r = ui->r;
    if (!r || !r->pixels || !text) return;
    float pixel = size * ui->scale;
    float origin_x = (float)x * ui->scale, origin_y = (float)y * ui->scale;
    float cx = origin_x, cy = origin_y;
    const unsigned char *p = (const unsigned char *)text;
    int clip0 = 0, clip1 = r->height;
    if (ui->clip_bottom > ui->clip_top) {
        clip0 = OG_MAX(0, sx(ui, ui->clip_top));
        clip1 = OG_MIN(r->height, sx(ui, ui->clip_bottom));
    }
    while (*p) {
        unsigned c = next_char(&p);
        if (c == '\n') { cx = origin_x; cy += 10 * pixel; continue; }
        const uint8_t *g = cl_font_glyph(c);
        for (int row = 0; row < 7; row++) {
            if (!g[row]) continue;
            int y0 = (int)lroundf(cy + (float)row * pixel);
            int y1 = (int)lroundf(cy + (float)(row+1) * pixel);
            y0 = OG_MAX(y0, clip0); y1 = OG_MIN(y1, clip1);
            for (int col = 0; col < 5; col++) {
                if (!(g[row] & (1u << (4-col)))) continue;
                int x0 = (int)lroundf(cx + (float)col * pixel);
                int x1 = (int)lroundf(cx + (float)(col+1) * pixel);
                x0 = OG_MAX(x0, 0); x1 = OG_MIN(x1, r->width);
                for (int yy = y0; yy < y1; yy++)
                    for (int xx = x0; xx < x1; xx++)
                        r->pixels[(size_t)yy * (size_t)r->width + (size_t)xx] = color;
            }
        }
        cx += 6 * pixel;
    }
}

static bool nav(AppUI *ui, int key) {
    return ui->in.pressed[key] || (ui->repeat && ui->repeat_key == key);
}

void ui_begin(App *a) {
    AppUI *u = &a->ui;
    u->r = &a->renderer;
    u->scale = (float)a->settings.ui_scale / 100.0f;
    u->high_contrast = a->settings.high_contrast != 0;
    u->language = a->settings.language;
    u->previous_count = u->count;
    u->count = 0;
    u->clip_top = u->clip_bottom = 0;
    u->consumed_click = false;
    u->adjust = 0;
    u->keyboard_activate = false;

    /* Generate repeats for navigation and text deletion. */
    int held = 0;
    static const int repeatable[] = {OG_KEY_UP, OG_KEY_DOWN, OG_KEY_LEFT, OG_KEY_RIGHT,
                                    OG_KEY_BACKSPACE, OG_KEY_TAB};
    for (size_t i = 0; i < OG_ARRAY_LEN(repeatable); i++)
        if (u->in.down[repeatable[i]]) { held = repeatable[i]; break; }
    u->repeat = false;
    if (!held) u->repeat_key = 0;
    else if (held != u->repeat_key) {
        u->repeat_key = held;
        u->repeat_time = a->now + .4;
    } else if (a->now >= u->repeat_time) {
        u->repeat = true;
        u->repeat_time = a->now + .07;
    }

    if (a->screen != SCR_PLAY && u->binding < 0) {
        int n = u->previous_count;
        if (n > 0) {
            bool back = nav(u, OG_KEY_UP) || (nav(u, OG_KEY_TAB) && u->in.down[OG_KEY_SHIFT]);
            bool forward = nav(u, OG_KEY_DOWN) || (nav(u, OG_KEY_TAB) && !u->in.down[OG_KEY_SHIFT]);
            if (back) { u->focus = (u->focus + n - 1) % n; u->follow_focus = true; }
            if (forward) { u->focus = (u->focus + 1) % n; u->follow_focus = true; }
        }
        u->keyboard_activate = u->in.pressed[OG_KEY_ENTER];
        if (nav(u, OG_KEY_LEFT)) u->adjust = -1;
        if (nav(u, OG_KEY_RIGHT)) u->adjust = 1;
    }
}

void ui_end(App *a) {
    AppUI *u = &a->ui;
    u->clip_top = u->clip_bottom = 0;
    if (u->count > 0 && u->focus >= u->count) u->focus = u->count - 1;
    if (u->focus < 0) u->focus = 0;
}

void ui_panel(App *a, const char *title) {
    AppUI *u = &a->ui;
    int vw = (int)((float)a->renderer.width / u->scale);
    int vh = (int)((float)a->renderer.height / u->scale);
    int w = OG_MIN(680, vw - 24);
    int h = vh - 32;
    if (a->screen == SCR_MAIN) {
        w = OG_MIN(440, vw - 24);
        h = OG_MIN(510, vh - 32);
    }
    u->panel_w = w; u->panel_h = h;
    u->panel_x = a->screen == SCR_MAIN ? OG_MAX(12, vw / 14) : (vw - w) / 2;
    u->panel_y = (vh - h) / 2;
    ui_rect(u, u->panel_x + 5, u->panel_y + 6, w, h, 0x10221f, 90);
    ui_rect(u, u->panel_x, u->panel_y, w, h, u->high_contrast ? 0x000000 : 0x18332f,
            u->high_contrast ? 256 : 232);
    ui_rect(u, u->panel_x, u->panel_y, w, 4, 0xe6bd70, 256);
    u->x = u->panel_x + 20;
    u->width = w - 40;
    if (a->screen == SCR_MAIN) {
        ui_text(u, u->x, u->panel_y + 24, "OPENGAME", 0xfff1cc, 5);
        ui_text(u, u->x, u->panel_y + 70, ui_tr(u, "Explore. Gather. Build together."), 0xc5d9c9, 1.5f);
        u->y = u->panel_y + 108;
    } else {
        ui_text(u, u->x, u->panel_y + 20, ui_tr(u, title), 0xfff1cc, 3);
        u->y = u->panel_y + 62;
    }
    u->clip_top = u->y;
    u->clip_bottom = u->panel_y + h - 12;
    if (a->screen != SCR_PLAY && a->notice[0] && a->now < a->notice_until)
        u->clip_bottom = OG_MIN(u->clip_bottom, vh - 48);
    if (u->in.wheel) {
        u->scroll -= u->in.wheel * 48;
        u->follow_focus = false;
    }
    u->y -= u->scroll;
    u->content_height = 0;
}

typedef struct { int x, y, w, h; bool focused, hover, clicked; int id; } Widget;

static Widget widget(App *a, int height, bool enabled) {
    AppUI *u = &a->ui;
    Widget w = {u->x, u->y, u->width, height, false, false, false, u->count++};
    u->y += height + 6;
    int content_bottom = u->y + u->scroll - u->clip_top;
    u->content_height = OG_MAX(u->content_height, content_bottom);

    float mx = (float)u->in.mouse_x / u->scale, my = (float)u->in.mouse_y / u->scale;
    w.hover = enabled && mx >= (float)w.x && mx < (float)(w.x+w.w) &&
              my >= (float)w.y && my < (float)(w.y+w.h) &&
              my >= (float)u->clip_top && my < (float)u->clip_bottom;
    if (w.hover && u->in.mouse_pressed[0] && !u->consumed_click) {
        u->focus = w.id;
        u->consumed_click = true;
        w.clicked = true;
    }
    w.focused = u->focus == w.id;
    if (w.focused && u->follow_focus) {
        if (w.y < u->clip_top) u->scroll -= u->clip_top - w.y;
        else if (w.y + w.h > u->clip_bottom) u->scroll += w.y + w.h - u->clip_bottom;
        u->follow_focus = false;
    }
    return w;
}

static void fit_text(AppUI *u, const char *text, char *out, size_t cap, int width, float size) {
    text = ui_tr(u, text);
    size_t n = strlen(text);
    if (n >= cap) n = cap - 1;
    memcpy(out, text, n); out[n] = 0;
    if (ui_text_width(u, out, size) <= width) return;
    while (n > 0) {
        do { n--; } while (n > 0 && ((unsigned char)out[n] & 0xc0) == 0x80);
        out[n] = 0;
        if (ui_text_width(u, out, size) + (int)(18 * size) <= width) break;
    }
    if (n + 3 < cap) memcpy(out + n, "...", 4);
}

static void frame(AppUI *u, Widget w, uint32_t color) {
    ui_rect(u, w.x, w.y, w.w, 2, color, 256);
    ui_rect(u, w.x, w.y+w.h-2, w.w, 2, color, 256);
    ui_rect(u, w.x, w.y, 2, w.h, color, 256);
    ui_rect(u, w.x+w.w-2, w.y, 2, 2, color, 256);
    ui_rect(u, w.x+w.w-2, w.y, 2, w.h, color, 256);
}

bool ui_button_enabled(App *a, const char *label, bool enabled) {
    AppUI *u = &a->ui;
    Widget w = widget(a, 34, enabled);
    uint32_t bg = !enabled ? 0x263d38 : w.hover ? 0x477b69 : 0x2d5148;
    if (enabled && w.focused) bg = u->high_contrast ? 0x174c78 : 0x3d6d5d;
    ui_rect(u, w.x, w.y, w.w, w.h, bg, 256);
    if (w.focused) frame(u, w, u->high_contrast ? 0xffffff : 0xe6bd70);
    char text[256];
    fit_text(u, label, text, sizeof(text), w.w - 24, 2);
    ui_text(u, w.x + 12, w.y + 10, text, enabled ? 0xfff8e8 : 0x81948b, 2);
    bool activated = enabled && (w.clicked || (w.focused && u->keyboard_activate));
    if (activated) {
        u->keyboard_activate = false;
        cl_audio_play(&a->audio, CL_SND_CLICK, .35f, 0);
    }
    return activated;
}

bool ui_button(App *a, const char *label) {
    return ui_button_enabled(a, label, true);
}

void ui_label_color(App *a, const char *label, uint32_t color) {
    AppUI *u = &a->ui;
    label = ui_tr(u, label);
    float size = 1.5f;
    int maxchars = (int)((float)u->width / (6 * size));
    if (maxchars < 8) maxchars = 8;
    const char *p = label;
    do {
        char line[512];
        size_t len = 0;
        int chars = 0;
        size_t last_space = 0;
        while (p[len] && p[len] != '\n' && chars < maxchars && len < sizeof(line)-5) {
            unsigned char c = (unsigned char)p[len];
            line[len] = (char)c;
            if (c == ' ') last_space = len;
            len++;
            while (((unsigned char)p[len] & 0xc0) == 0x80 && len < sizeof(line)-1) {
                line[len] = p[len]; len++;
            }
            chars++;
        }
        size_t consumed = len;
        if (p[len] && p[len] != '\n' && last_space > 0) {
            len = last_space;
            consumed = last_space + 1;
        }
        line[len] = 0;
        ui_text(u, u->x, u->y + 2, line, color, size);
        u->y += 19;
        u->content_height = OG_MAX(u->content_height, u->y + u->scroll - u->clip_top);
        p += consumed;
        if (*p == '\n') p++;
    } while (*p);
    u->y += 3;
}

void ui_label(App *a, const char *label) {
    ui_label_color(a, label, a->ui.high_contrast ? 0xffffff : 0xdce6d9);
}

static void erase_last(char *s) {
    size_t n = strlen(s);
    if (!n) return;
    do { n--; } while (n && ((unsigned char)s[n] & 0xc0) == 0x80);
    s[n] = 0;
}

static void append_text(char *dst, size_t cap, const char *src, size_t len) {
    size_t used = strlen(dst);
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 32 || c == 127) continue;
        if (used + 1 >= cap) break;
        dst[used++] = (char)c;
    }
    /* Avoid leaving a partial UTF-8 sequence at the end. */
    if (used) {
        size_t start = used - 1;
        while (start > 0 && ((unsigned char)dst[start] & 0xc0) == 0x80) start--;
        unsigned char c = (unsigned char)dst[start];
        size_t expected = c < 128 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 1;
        if (used - start < expected) used = start;
    }
    dst[used] = 0;
}

bool ui_field(App *a, const char *label, char *value, size_t cap, bool secret) {
    AppUI *u = &a->ui;
    Widget w = widget(a, 54, true);
    ui_text(u, w.x, w.y, ui_tr(u, label), 0xdce6d9, 1.5f);
    Widget box = w; box.y += 18; box.h = 34;
    ui_rect(u, box.x, box.y, box.w, box.h, 0x0f211e, 256);
    frame(u, box, w.focused ? 0xe6bd70 : 0x527066);
    bool changed = false;
    if (w.focused && u->binding < 0) {
        bool ctrl = u->in.down[OG_KEY_CTRL];
        if (ctrl && u->in.pressed['A']) u->selected_field = value;
        else if (w.clicked || u->in.pressed[OG_KEY_LEFT] || u->in.pressed[OG_KEY_RIGHT] ||
                 u->in.pressed[OG_KEY_HOME] || u->in.pressed[OG_KEY_END]) {
            if (u->selected_field == value) u->selected_field = NULL;
        }
        bool selected = u->selected_field == value;
        if (selected) ui_rect(u, box.x+4, box.y+4, box.w-8, box.h-8, 0x315f78, 256);
        if (ctrl && u->in.pressed['V']) {
            char paste[2048];
            if (og_clipboard_get(paste, sizeof(paste))) {
                if (selected) { og_wipe(value, cap); u->selected_field = NULL; }
                append_text(value, cap, paste, strlen(paste));
                changed = true;
            }
            og_wipe(paste, sizeof(paste));
        } else if (ctrl && (u->in.pressed['C'] || u->in.pressed['X'])) {
            if (!secret) {
                og_clipboard_set(value);
                if (u->in.pressed['X']) { value[0] = 0; changed = true; u->selected_field = NULL; }
            }
        } else if (!ctrl) {
            size_t n = OG_MIN(u->in.text_len, sizeof(u->in.text));
            if (n) {
                if (selected) { og_wipe(value, cap); u->selected_field = NULL; }
                append_text(value, cap, u->in.text, n);
                changed = true;
            }
        }
        if (nav(u, OG_KEY_BACKSPACE)) {
            if (u->selected_field == value) { og_wipe(value, cap); u->selected_field = NULL; }
            else erase_last(value);
            changed = true;
        }
        if (u->in.pressed[OG_KEY_DELETE]) { memset(value, 0, cap); changed = true; u->selected_field = NULL; }
    } else if (u->selected_field == value) {
        u->selected_field = NULL;
    }
    char shown[2048];
    size_t n = OG_MIN(strlen(value), sizeof(shown)-1);
    if (secret) memset(shown, '*', n);
    else memcpy(shown, value, n);
    shown[n] = 0;
    const char *display = shown;
    while (*display && ui_text_width(u, display, 2) > box.w - 28) {
        display++;
        while (((unsigned char)*display & 0xc0) == 0x80) display++;
    }
    ui_text(u, box.x + 10, box.y + 10, display, 0xffffff, 2);
    if (w.focused) {
        int cursor = box.x + 10 + ui_text_width(u, display, 2);
        ui_rect(u, cursor, box.y + 8, 2, 18, 0xe6bd70, 256);
    }
    og_wipe(shown, sizeof(shown));
    return changed;
}

int ui_choice(App *a, const char *label, const char *value) {
    AppUI *u = &a->ui;
    Widget w = widget(a, 34, true);
    ui_rect(u, w.x, w.y, w.w, w.h, w.hover ? 0x3b6558 : 0x29483f, 256);
    if (w.focused) frame(u, w, u->high_contrast ? 0xffffff : 0xe6bd70);
    char left[160], right[160];
    fit_text(u, label, left, sizeof(left), w.w / 2 - 12, 1.5f);
    const char *translated = ui_tr(u, value);
    snprintf(right, sizeof(right), "< %s >", translated);
    char fitted[160];
    fit_text(u, right, fitted, sizeof(fitted), w.w / 2 - 12, 1.5f);
    ui_text(u, w.x + 12, w.y + 11, left, 0xfff8e8, 1.5f);
    int rw = ui_text_width(u, fitted, 1.5f);
    ui_text(u, w.x + w.w - rw - 12, w.y + 11, fitted, 0xffe0a0, 1.5f);
    int result = 0;
    if (w.clicked) {
        float mx = (float)u->in.mouse_x / u->scale;
        result = mx < (float)(w.x + w.w - rw - 12 + 18) && mx > (float)(w.x + w.w/2) ? -1 : 1;
    } else if (w.focused) {
        if (u->adjust) result = u->adjust;
        else if (u->keyboard_activate) result = 1;
    }
    if (result) {
        u->keyboard_activate = false;
        u->adjust = 0;
        cl_audio_play(&a->audio, CL_SND_CLICK, .3f, 0);
    }
    return result;
}
