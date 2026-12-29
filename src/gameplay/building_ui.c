#include "building_ui.h"
#include "og/building.h"
#include "../rendering/building_render.h"

#define BG_UNDO_MAX 32
#define BG_HOTBAR 9

typedef struct {
    int32_t x, y, z;
    uint8_t kind;
    uint16_t meta;
    bool existed;
} BuildUndo;

typedef struct OgBuildUI {
    bool active;
    int selected_kind;
    int rotation;
    int hot_index;
    int menu_page;
    BuildUndo undo[BG_UNDO_MAX];
    int undo_count;
    bool have_preview;
    bool preview_valid;
    int32_t px, py, pz;
    uint16_t pmeta;
    char why[96];
    ClMesh preview;
    int preview_kind;
    uint16_t preview_meta;
    bool preview_built;
    ClMaterials ghost;
    uint32_t ghost_generation;
    bool ghost_ready;
    int32_t chest_x, chest_y, chest_z;
    bool have_chest;
    int bp_mode; /* blueprint slot being previewed, or -1 */
    int bp_mesh_rot;
    bool bp_mesh_ready;
    char bp_name[32];
    char bp_path[CL_PATH];
    int bp_w, bp_h, bp_d;
    bool bp_path_set;
} OgBuildUI;

static const int hotbar_blocks[BG_HOTBAR] = {
    OG_BLK_WALL, OG_BLK_FLOOR, OG_BLK_STAIRS, OG_BLK_ROOF, OG_BLK_DOOR,
    OG_BLK_WINDOW, OG_BLK_LIGHT, OG_BLK_CHEST, OG_BLK_WORKBENCH
};

static const char *const hotbar_names[BG_HOTBAR] = {
    "Wall", "Floor", "Stairs", "Roof", "Door", "Window", "Light", "Chest", "Bench"
};

static OgBuildUI *bstate(App *a) {
    if (!a->building) {
        a->building = (OgBuildUI *)og_calloc(1, sizeof(OgBuildUI));
        if (a->building) {
            a->building->selected_kind = OG_BLK_WALL;
            a->building->bp_mode = -1;
            a->building->bp_w = 8;
            a->building->bp_h = 6;
            a->building->bp_d = 8;
            og_copy(a->building->bp_name, sizeof(a->building->bp_name), "My building");
        }
    }
    return a->building;
}

static void clear_preview(OgBuildUI *b) {
    b->have_preview = false;
    b->preview_valid = false;
    b->why[0] = 0;
}

void building_reset(App *a) {
    OgBuildUI *b = a->building;
    if (!b) return;
    b->active = false;
    b->selected_kind = OG_BLK_WALL;
    b->rotation = 0;
    b->hot_index = 0;
    b->menu_page = 0;
    b->undo_count = 0;
    b->have_chest = false;
    b->bp_mode = -1;
    b->bp_mesh_ready = false;
    b->preview_built = false;
    clear_preview(b);
}

void building_free(App *a) {
    OgBuildUI *b = a->building;
    if (!b) return;
    cl_mesh_free(&b->preview);
    og_free(b);
    a->building = NULL;
}

static int actor_index(const OgWorld *w, const OgMember *m) {
    if (!w || !m) return -1;
    if (m < w->members || m >= w->members + w->member_count) return -1;
    return (int)(m - w->members);
}

bool building_flying(const App *a) {
    if (!a || !a->building || !a->building->active || !a->session ||
        !a->player_ready || a->opt.dedicated || a->screen != SCR_PLAY ||
        a->city.driving) return false;
    OgWorld *w = og_session_world(a->session);
    OgMember *m = city_member((App *)a);
    int actor = actor_index(w, m);
    if (!w || !w->build || actor < 0 || m->life.driving) return false;
    return og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE;
}

static bool build_action(App *a, OgAction *act, ClSoundId sound) {
    if (!a->session) return false;
    app_submit_position(a);
    bool ok = og_session_action(a->session, act);
    if (ok) {
        cl_audio_play(&a->audio, sound, .65f, 0);
    } else {
        const char *status = og_session_status(a->session);
        app_notice(a, "Action failed%s%.120s", status && *status ? ": " : ".",
                   status && *status ? status : "");
        cl_audio_play(&a->audio, CL_SND_ERROR, .45f, 0);
    }
    return ok;
}

static void place_cell(App *a, const OgWorld *w, const OgHit *h,
                       int32_t *x, int32_t *y, int32_t *z) {
    (void)a;
    *x = *y = *z = 0;
    if (!h || !h->hit) return;
    if (h->kind == OG_EDIT_TERRAIN) {
        *x = (int32_t)floor(h->point.x);
        *z = (int32_t)floor(h->point.z);
        double ground = og_world_height(w, *x + .5, *z + .5);
        *y = (int32_t)floor(ground + .5);
        if (*y + 1 <= ground) (*y)++;
    } else if (h->kind == OG_EDIT_OBJECT) {
        *x = (int32_t)floor(h->point.x + h->nx * .51);
        *y = (int32_t)floor(h->point.y + h->ny * .51);
        *z = (int32_t)floor(h->point.z + h->nz * .51);
        if (h->ny > 0) *y = (int32_t)ceil(h->point.y - .001);
        if (h->ny < 0) *y = (int32_t)floor(h->point.y + .001) - 1;
    } else {
        *x = h->x + h->nx;
        *y = h->y + h->ny;
        *z = h->z + h->nz;
    }
}

static void ensure_bp_path(App *a, OgBuildUI *b) {
    if (b->bp_path_set) return;
    char dir[CL_PATH];
    if (og_path(dir, sizeof(dir), a->data_dir, "blueprints") && og_mkdirs(dir) &&
        og_path(b->bp_path, sizeof(b->bp_path), dir, "blueprint.ogbp"))
        b->bp_path_set = true;
    else og_copy(b->bp_path, sizeof(b->bp_path), "blueprint.ogbp");
}

static void push_undo(OgBuildUI *b, int32_t x, int32_t y, int32_t z,
                      int kind, uint16_t meta, bool existed) {
    if (b->undo_count >= BG_UNDO_MAX) {
        memmove(&b->undo[0], &b->undo[1], sizeof(b->undo[0]) * (BG_UNDO_MAX - 1));
        b->undo_count = BG_UNDO_MAX - 1;
    }
    BuildUndo *u = &b->undo[b->undo_count++];
    u->x = x; u->y = y; u->z = z;
    u->kind = (uint8_t)kind;
    u->meta = meta;
    u->existed = existed;
}

static bool use_kind(int kind) {
    switch (kind) {
    case OG_BLK_DOOR:
    case OG_BLK_TRAPDOOR:
    case OG_BLK_BED:
    case OG_BLK_SWITCH:
    case OG_BLK_CHEST:
    case OG_BLK_WORKBENCH:
    case OG_BLK_FURNITURE:
    case OG_BLK_TABLE:
    case OG_BLK_CHAIR:
    case OG_BLK_LIGHT:
    case OG_BLK_WINDOW:
    case OG_BLK_FENCE:
    case OG_BLK_PATH:
    case OG_BLK_LIFT:
    case OG_BLK_MACHINE:
    case OG_BLK_CHASSIS:
        return true;
    default:
        return false;
    }
}

bool building_active(const App *a) {
    return a->building && a->building->active && !a->city.driving;
}

/* What the player presses: the key, or a button of the controller. */
static const char *key_name(const App *a, const char *key) { return cl_pad_key(&a->pad, key); }

static bool build_key(App *a, int key) {
    if (!a->ui.in.pressed[key] || !app_shortcut_available(a, key)) return false;
    a->ui.in.pressed[key] = false;
    return true;
}

bool building_input(App *a) {
    if (!a->session) return false;
    OgInput *in = &a->ui.in;
    OgBuildUI *b = bstate(a);
    if (!b) return false;

    if (a->screen == SCR_BUILDING) {
        /* The Blueprints page accepts names and paths containing C. */
        if (in->pressed[OG_KEY_ESCAPE] || (b->menu_page != 5 && build_key(a, 'C'))) {
            in->pressed[OG_KEY_ESCAPE] = false;
            app_screen(a, SCR_PLAY);
            return true;
        }
        return false;
    }
    if (a->screen != SCR_PLAY || !a->player_ready || a->opt.dedicated) return false;
    OgWorld *w = og_session_world(a->session);
    OgMember *m = city_member(a);
    int actor = actor_index(w, m);
    if (!w || !w->build || actor < 0) return false;
    bool driving = a->city.driving || m->life.driving;

    if (build_key(a, 'B')) {
        if (driving) {
            app_notice(a, "Get out of the vehicle to build.");
            return true;
        }
        b->active = !b->active;
        b->rotation = 0;
        b->bp_mode = -1;
        b->bp_mesh_ready = false;
        b->preview_built = false;
        clear_preview(b);
        if (b->active)
            app_notice(a, "Build mode on: %s place/use, %s break, %s rotate, %s undo, %s menu.",
                       key_name(a, "G"), key_name(a, "X"), key_name(a, "R"), key_name(a, "Z"), key_name(a, "C"));
        else app_notice(a, "Build mode off.");
        cl_audio_play(&a->audio, CL_SND_CLICK, .4f, 0);
        return true;
    }
    if (driving) return false;

    if (build_key(a, 'C')) {
        b->menu_page = 0;
        b->have_chest = false;
        b->bp_mode = -1;
        b->bp_mesh_ready = false;
        b->preview_built = false;
        clear_preview(b);
        app_screen(a, SCR_BUILDING);
        return true;
    }

    /* Breaking, digging and collecting work on foot whether or not build mode
     * is on, so the existing world interaction is always reachable. */
    if (build_key(a, 'X')) {
        app_refresh_target(a);
        OgHit *h = &a->target;
        if (h->hit && h->kind == OG_EDIT_BUILD) {
            const OgEdit *e = og_world_edit(w, OG_EDIT_BUILD, h->x, h->y, h->z);
            if (!e || e->value == OG_BLK_AIR) return true;
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_REMOVE;
            act.x = h->x; act.y = h->y; act.z = h->z;
            int kind = e->value;
            uint16_t meta = (uint16_t)(e->height & OG_BLK_META_MAX);
            if (build_action(a, &act, CL_SND_PLACE))
                push_undo(b, h->x, h->y, h->z, kind, meta, true);
        } else {
            app_interact(a, false);
        }
        return true;
    }

    if (build_key(a, 'G')) {
        app_refresh_target(a);
        OgHit *h = &a->target;
        if (!b->active) {
            app_interact(a, true);
            return true;
        }
        if (b->bp_mode >= 0) {
            if (!b->have_preview || !b->preview_valid) {
                app_notice(a, "Cannot place blueprint: %.100s",
                           b->have_preview && b->why[0] ? b->why : "no valid position");
                cl_audio_play(&a->audio, CL_SND_ERROR, .45f, 0);
                return true;
            }
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BLUEPRINT_PLACE;
            act.x = b->px; act.y = b->py; act.z = b->pz;
            act.material = (uint8_t)b->bp_mode;
            act.amount = (uint32_t)(b->rotation & 3);
            if (build_action(a, &act, CL_SND_PLACE)) {
                app_notice(a, "Blueprint placed.");
                b->bp_mode = -1;
                b->bp_mesh_ready = false;
                b->preview_built = false;
                clear_preview(b);
            }
            return true;
        }
        if (!h->hit) {
            app_notice(a, "Look at a surface or block to build.");
            return true;
        }
        const OgEdit *target_build = og_world_edit(w, OG_EDIT_BUILD, h->x, h->y, h->z);
        if (h->kind == OG_EDIT_BUILD && target_build && target_build->value != OG_BLK_AIR &&
            use_kind(target_build->value)) {
            int kind = target_build->value;
            int32_t ux = h->x, uy = h->y, uz = h->z;
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BUILD_USE;
            act.x = ux; act.y = uy; act.z = uz;
            if (build_action(a, &act, CL_SND_CLICK)) {
                if (kind == OG_BLK_CHEST) {
                    b->chest_x = ux; b->chest_y = uy; b->chest_z = uz;
                    b->have_chest = true;
                    b->menu_page = 3;
                    app_screen(a, SCR_BUILDING);
                } else if (kind == OG_BLK_WORKBENCH) {
                    b->menu_page = 1;
                    app_screen(a, SCR_BUILDING);
                }
            }
            return true;
        }
        if (!b->have_preview || !b->preview_valid) {
            app_notice(a, "Cannot place: %.100s",
                       b->have_preview && b->why[0] ? b->why : "no valid position");
            cl_audio_play(&a->audio, CL_SND_ERROR, .45f, 0);
            return true;
        }
        OgAction act;
        memset(&act, 0, sizeof(act));
        act.type = OG_ACT_BUILD_PLACE;
        act.x = b->px; act.y = b->py; act.z = b->pz;
        act.material = (uint8_t)b->selected_kind;
        act.amount = b->pmeta;
        if (build_action(a, &act, CL_SND_PLACE))
            push_undo(b, b->px, b->py, b->pz, b->selected_kind, b->pmeta, false);
        return true;
    }

    if (build_key(a, 'Z')) {
        if (!b->undo_count) {
            app_notice(a, "Nothing to undo.");
            return true;
        }
        BuildUndo *u = &b->undo[b->undo_count - 1];
        OgAction act;
        memset(&act, 0, sizeof(act));
        if (u->existed) {
            act.type = OG_ACT_BUILD_PLACE;
            act.x = u->x; act.y = u->y; act.z = u->z;
            act.material = u->kind;
            act.amount = u->meta;
        } else {
            act.type = OG_ACT_REMOVE;
            act.x = u->x; act.y = u->y; act.z = u->z;
        }
        if (build_action(a, &act, CL_SND_CLICK)) {
            b->undo_count--;
            app_notice(a, "Undone.");
        }
        return true;
    }

    if (build_key(a, 'R')) {
        if (b->active) {
            b->rotation = (b->rotation + 1) & 3;
            b->preview_built = false;
            b->bp_mesh_ready = false;
        }
        return true;
    }

    if (b->active) {
        for (int i = 0; i < 9; i++) {
            if (build_key(a, '1' + i)) {
                b->hot_index = i;
                b->selected_kind = hotbar_blocks[i];
                b->preview_built = false;
                return true;
            }
        }
        if (in->wheel != 0) {
            int dir = in->wheel > 0 ? 1 : -1;
            in->wheel = 0;
            int count = OG_BLK_COUNT - 1;
            b->selected_kind = ((b->selected_kind - 1 + dir + count) % count) + 1;
            b->preview_built = false;
            return true;
        }
        if (build_key(a, 'Q')) {
            app_refresh_target(a);
            const OgHit *h = &a->target;
            const OgEdit *e = h->hit ? og_world_edit(w, OG_EDIT_BUILD, h->x, h->y, h->z) : NULL;
            if (e && e->value > OG_BLK_AIR && e->value < OG_BLK_COUNT) {
                b->selected_kind = e->value;
                b->preview_built = false;
                app_notice(a, "Selected %s.", og_build_block_name(e->value));
            } else {
                app_notice(a, "Look at a placed building block to pick it.");
            }
            return true;
        }
    }

    if (in->pressed[OG_KEY_ESCAPE] && b->active) {
        in->pressed[OG_KEY_ESCAPE] = false;
        if (b->bp_mode >= 0) {
            b->bp_mode = -1;
            b->bp_mesh_ready = false;
            b->preview_built = false;
            clear_preview(b);
            app_notice(a, "Blueprint preview cancelled.");
            return true;
        }
        b->active = false;
        clear_preview(b);
        app_notice(a, "Build mode off.");
        return true;
    }
    return false;
}

void building_tick(App *a, double dt) {
    (void)dt;
    OgBuildUI *b = a->building;
    if (!b || (!b->active && b->bp_mode < 0) || !a->session || !a->player_ready ||
        a->opt.dedicated || a->screen != SCR_PLAY || a->city.driving) {
        if (b) clear_preview(b);
        return;
    }
    OgWorld *w = og_session_world(a->session);
    OgMember *m = city_member(a);
    int actor = actor_index(w, m);
    if (!w || !w->build || actor < 0) { clear_preview(b); return; }
    if (m->life.driving) { clear_preview(b); return; }
    app_refresh_target(a);
    OgHit *h = &a->target;
    if (!h->hit) { clear_preview(b); return; }
    int32_t x, y, z;
    place_cell(a, w, h, &x, &y, &z);
    if (b->bp_mode >= 0) {
        if (b->bp_mode >= OG_BUILD_BLUEPRINTS || !w->build->blueprints[b->bp_mode].used) {
            b->bp_mode = -1;
            b->preview_built = false;
            clear_preview(b);
            return;
        }
        OgAction act;
        memset(&act, 0, sizeof(act));
        act.type = OG_ACT_BLUEPRINT_PLACE;
        act.x = x; act.y = y; act.z = z;
        act.material = (uint8_t)b->bp_mode;
        act.amount = (uint32_t)(b->rotation & 3);
        const char *why = "";
        bool valid = og_build_validate_action(w, actor, &act, &why);
        b->have_preview = true;
        b->preview_valid = valid;
        b->px = x; b->py = y; b->pz = z; b->pmeta = 0;
        og_copy(b->why, sizeof(b->why), why ? why : "");
        if (valid && (!b->bp_mesh_ready || b->bp_mesh_rot != b->rotation ||
                      !b->preview_built)) {
            og_build_blueprint_mesh(&b->preview, &w->build->blueprints[b->bp_mode],
                                    b->rotation);
            b->bp_mesh_rot = b->rotation;
            b->bp_mesh_ready = true;
            b->preview_built = true;
        }
        return;
    }
    uint16_t meta = 0;
    if (!og_build_meta_for(w, m, b->selected_kind, a->yaw, x, y, z, &meta)) {
        clear_preview(b);
        return;
    }
    meta = (uint16_t)((meta & ~OG_BLK_META_ROT_MASK) | (uint16_t)(b->rotation & 3));
    const char *why = "";
    bool valid = og_build_preview(w, m, b->selected_kind, x, y, z, meta, &why);
    b->have_preview = true;
    b->preview_valid = valid;
    b->px = x; b->py = y; b->pz = z; b->pmeta = meta;
    og_copy(b->why, sizeof(b->why), why ? why : "");
    if (valid && (!b->preview_built || b->preview_kind != b->selected_kind ||
                  b->preview_meta != meta)) {
        og_build_preview_mesh(&b->preview, b->selected_kind, meta);
        b->preview_kind = b->selected_kind;
        b->preview_meta = meta;
        b->preview_built = true;
    }
}

void building_render(App *a, bool water_pass) {
    if (!water_pass) return;
    OgBuildUI *b = a->building;
    if (!b || !b->active || !b->preview_valid || !b->preview_built ||
        !b->preview.tri_count) return;
    if (!b->ghost_ready || b->ghost_generation != a->assets.generation) {
        b->ghost = a->assets.materials;
        for (int i = 0; i < CL_RENDER_MAT_COUNT; i++) b->ghost.items[i].opacity = 105;
        b->ghost_generation = a->assets.generation;
        b->ghost_ready = true;
    }
    OgVec3 offset = {(double)b->px, (double)b->py, (double)b->pz};
    cl_renderer_mesh(&a->renderer, &b->preview, offset, 0, &b->ghost, true);
}

static void cost_text(int kind, char *out, size_t cap) {
    OgBuildCost c;
    if (!og_build_block_cost(kind, &c)) { og_copy(out, cap, ""); return; }
    size_t used = 0;
    out[0] = 0;
    if (c.mat) {
        int n = snprintf(out, cap, "%s x%u", cl_material_name(c.mat), c.mat_count);
        if (n > 0) used = (size_t)n < cap ? (size_t)n : cap - 1;
    }
    if (c.item) {
        if (used && used + 1 < cap) {
            snprintf(out + used, cap - used, ", %s x%u", og_build_item_name(c.item), c.item_count);
        } else {
            snprintf(out, cap, "%s x%u", og_build_item_name(c.item), c.item_count);
        }
    }
    if (!out[0]) og_copy(out, cap, "free");
}

void building_hud(App *a) {
    AppUI *u = &a->ui;
    if (!a->session || !a->player_ready || !building_active(a)) return;
    OgWorld *w = og_session_world(a->session);
    OgMember *m = city_member(a);
    int actor = actor_index(w, m);
    if (!w || !w->build || actor < 0) return;
    OgBuildUI *b = a->building;
    int vw = (int)((float)a->renderer.width / u->scale);
    int vh = (int)((float)a->renderer.height / u->scale);
    const OgBuildMember *bm = &w->build->members[actor];
    char buf[512];

    /* Inventory summary, top-left. */
    snprintf(buf, sizeof(buf),
             "Wood %u  Stone %u  Brick %u  Sand %u  Crystal %u  Cloth %u  Roof %u",
             m->inventory[OG_MAT_WOOD], m->inventory[OG_MAT_STONE],
             m->inventory[OG_MAT_BRICK], m->inventory[OG_MAT_SAND],
             m->inventory[OG_MAT_CRYSTAL], m->inventory[OG_MAT_CLOTH],
             m->inventory[OG_MAT_ROOF]);
    char items[256];
    snprintf(items, sizeof(items),
             "Ore %u  Plant %u  Iron %u  Glass %u  Lamp %u  Switch %u  Gear %u  Axe %u  Pick %u  Shovel %u",
             bm->items[OG_BITEM_ORE], bm->items[OG_BITEM_PLANT],
             bm->items[OG_BITEM_IRON], bm->items[OG_BITEM_GLASS],
             bm->items[OG_BITEM_LAMP], bm->items[OG_BITEM_SWITCH],
             bm->items[OG_BITEM_GEAR], bm->items[OG_BITEM_AXE],
             bm->items[OG_BITEM_PICK], bm->items[OG_BITEM_SHOVEL]);
    /* Messages appear at the top. */
    int top = a->notice[0] && a->now < a->notice_until ? 38 : 8;
    int wide = OG_MAX(ui_text_width(u, buf, 1.05f), ui_text_width(u, items, 1.0f));
    ui_rect(u, 8, top, OG_MIN(vw - 16, wide + 12), 38, 0x10231f, 175);
    ui_text(u, 14, top + 4, buf, 0xf2f4e6, 1.05f);
    ui_text(u, 14, top + 20, items, 0xe2d7b8, 1.0f);

    /* Crosshair. */
    ui_rect(u, vw / 2 - 1, vh / 2 - 6, 2, 12, 0xfff4cf, 230);
    ui_rect(u, vw / 2 - 6, vh / 2 - 1, 12, 2, 0xfff4cf, 230);

    /* Hotbar. */
    int slot_w = 50, slot_h = 46, total = BG_HOTBAR * slot_w;
    int x0 = (vw - total) / 2, y0 = vh - slot_h - 12;
    for (int i = 0; i < BG_HOTBAR; i++) {
        bool chosen = hotbar_blocks[i] == b->selected_kind;
        ui_rect(u, x0 + i * slot_w, y0, slot_w - 3, slot_h,
                chosen ? 0x6a5624 : 0x172b28, chosen ? 235 : 190);
        if (chosen) ui_rect(u, x0 + i * slot_w, y0, slot_w - 3, 3, 0xffdf88, 255);
        snprintf(buf, sizeof(buf), "%d", i + 1);
        ui_text(u, x0 + i * slot_w + 4, y0 + 4, buf, 0xffe6a8, 1.0f);
        ui_text(u, x0 + i * slot_w + 5, y0 + 24, hotbar_names[i], 0xf4f5e9, 1.0f);
    }

    /* Status and controls. */
    int cy = y0 - 46;
    int kind = b->selected_kind;
    const char *mode = og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE ?
                       "Creative (unlimited)" : "Survival (gathered materials)";
    char cost[64];
    cost_text(kind, cost, sizeof(cost));
    const char *state = b->bp_mode >= 0 ? "BLUEPRINT" : "BUILD MODE";
    snprintf(buf, sizeof(buf), "%s  |  %s  |  %s (%s)  |  %s rotate %d  |  Undo %d",
             state, mode,
             og_build_block_name(kind), cost, key_name(a, "R"), b->rotation, b->undo_count);
    int bw = OG_MIN(vw - 16, ui_text_width(u, buf, 1.1f) + 16);
    ui_rect(u, (vw - bw) / 2, cy, bw, 20, 0x10231f, 195);
    ui_text(u, (vw - bw) / 2 + 8, cy + 4, buf, 0xffe6a8, 1.1f);

    const char *prompt = NULL;
    char pbuf[160];
    if (b->bp_mode >= 0 && b->have_preview) {
        if (b->preview_valid)
            snprintf(pbuf, sizeof(pbuf), "Blueprint %.24s: %s place   %s rotate   %s cancel",
                     w->build->blueprints[b->bp_mode].name,
                     key_name(a, "G"), key_name(a, "R"), key_name(a, "Esc"));
        else
            snprintf(pbuf, sizeof(pbuf), "Cannot place blueprint: %.90s",
                     b->why[0] ? b->why : "blocked");
        prompt = pbuf;
    } else if (b->have_preview) {
        if (b->preview_valid)
            snprintf(pbuf, sizeof(pbuf), "%s: Place %s   %s: Break   %s: Undo   %s: Leave build mode",
                     key_name(a, "G"), og_build_block_name(b->selected_kind),
                     key_name(a, "X"), key_name(a, "Z"), key_name(a, "Esc"));
        else
            snprintf(pbuf, sizeof(pbuf), "Cannot place: %.100s", b->why[0] ? b->why : "blocked");
        prompt = pbuf;
    } else if (a->target.hit && a->target.kind == OG_EDIT_BUILD) {
        const OgEdit *e = og_world_edit(w, OG_EDIT_BUILD, a->target.x, a->target.y, a->target.z);
        if (e && e->value != OG_BLK_AIR) {
            if (use_kind(e->value))
                snprintf(pbuf, sizeof(pbuf), "Target: %s   %s: Use   %s: Break",
                         og_build_block_name(e->value), key_name(a, "G"), key_name(a, "X"));
            else
                snprintf(pbuf, sizeof(pbuf), "Target: %s   %s: Break",
                         og_build_block_name(e->value), key_name(a, "X"));
            prompt = pbuf;
        }
    } else if (a->target.hit) {
        snprintf(pbuf, sizeof(pbuf), "%s: %s   %s: Place selected material", key_name(a, "X"),
                 a->target.kind == OG_EDIT_OBJECT ? "Collect" : "Dig", key_name(a, "G"));
        prompt = pbuf;
    }
    if (prompt) {
        int pw = OG_MIN(vw - 16, ui_text_width(u, prompt, 1.15f) + 16);
        ui_rect(u, (vw - pw) / 2, cy - 24, pw, 20, 0x172b28, 200);
        ui_text(u, (vw - pw) / 2 + 8, cy - 20, prompt, 0xf4f5e9, 1.15f);
    }
    char help[224];
    snprintf(help, sizeof(help), "%s build | %s place/use | %s break | %s%s rotate | %s undo | %s pick | %s menu | "
             "Creative: %s up, %s down", key_name(a, "B"), key_name(a, "G"), key_name(a, "X"),
             a->pad.active ? "D-pad block | " : "", key_name(a, "R"), key_name(a, "Z"), key_name(a, "Q"),
             key_name(a, "C"), key_name(a, "Space"), key_name(a, "Shift"));
    int hw = OG_MIN(vw - 16, ui_text_width(u, help, 1.0f) + 12);
    ui_rect(u, (vw - hw) / 2, y0 - 94, hw, 18, 0x10231f, 160);
    ui_text(u, (vw - hw) / 2 + 6, y0 - 91, help, 0xdce6d9, 1.0f);
}

static void menu_header(App *a, const char *title) {
    ui_label_color(a, title, 0xffe6a8);
}

static void menu_mode(App *a, OgWorld *w, int actor) {
    char buf[128];
    bool creative = og_build_mode(w, actor) == OG_BUILD_MODE_CREATIVE;
    snprintf(buf, sizeof(buf), "Mode: %s", creative ? "Creative" : "Survival");
    ui_label(a, buf);
    if (ui_button(a, creative ? "Switch to survival mode" : "Switch to creative mode")) {
        OgAction act;
        memset(&act, 0, sizeof(act));
        act.type = OG_ACT_BUILD_MODE;
        act.amount = creative ? OG_BUILD_MODE_SURVIVAL : OG_BUILD_MODE_CREATIVE;
        build_action(a, &act, CL_SND_CLICK);
    }
}

static void menu_blocks(App *a, OgBuildUI *b) {
    menu_header(a, "Blocks (hotbar 1-9 or cycle here)");
    char buf[128];
    for (int k = 1; k < OG_BLK_COUNT; k++) {
        char cost[64];
        cost_text(k, cost, sizeof(cost));
        snprintf(buf, sizeof(buf), "%s%s - %s", k == b->selected_kind ? "> " : "  ",
                 og_build_block_name(k), cost);
        if (ui_button(a, buf)) {
            b->selected_kind = k;
            b->preview_built = false;
        }
    }
}

static void menu_craft(App *a, OgWorld *w, int actor) {
    menu_header(a, "Crafting (stand near a workbench for advanced recipes)");
    OgMember *m = &w->members[actor];
    bool near = og_build_workbench_near(w, m);
    char buf[160];
    for (int i = 0; i < og_build_recipe_count(); i++) {
        const OgBuildRecipe *r = og_build_recipe(i);
        if (!r) continue;
        bool able = !r->need_workbench || near;
        if (og_build_mode(w, actor) != OG_BUILD_MODE_CREATIVE && able) {
            for (int j = 0; j < r->input_count; j++) {
                uint32_t have = og_build_stock_count(w, actor, r->input[j].kind,
                                                      r->input[j].id);
                if (have < r->input[j].count) { able = false; break; }
            }
        }
        snprintf(buf, sizeof(buf), "Craft %s x%u%s", og_build_recipe_name(i),
                 r->result_count, r->need_workbench && !near ? " (needs workbench)" : "");
        if (ui_button_enabled(a, buf, able)) {
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BUILD_CRAFT;
            act.material = (uint8_t)i;
            act.amount = 1;
            build_action(a, &act, CL_SND_COLLECT);
        }
    }
}

static const struct { int kind, id; const char *name; } stock_items[] = {
    {0, OG_MAT_WOOD, "Wood"}, {0, OG_MAT_STONE, "Stone"}, {0, OG_MAT_BRICK, "Brick"},
    {0, OG_MAT_SAND, "Sand"}, {0, OG_MAT_CRYSTAL, "Crystal"}, {0, OG_MAT_CLOTH, "Cloth"},
    {0, OG_MAT_ROOF, "Roof"}, {0, OG_MAT_LEAVES, "Leaves"}, {0, OG_MAT_FLOWER, "Flowers"},
    {1, OG_BITEM_ORE, "Ore"}, {1, OG_BITEM_PLANT, "Plant fiber"},
    {1, OG_BITEM_GLASS, "Glass"}, {1, OG_BITEM_IRON, "Iron"},
    {1, OG_BITEM_LAMP, "Lamp"}, {1, OG_BITEM_SWITCH, "Switch"},
    {1, OG_BITEM_GEAR, "Gear"}, {1, OG_BITEM_AXE, "Axe"},
    {1, OG_BITEM_PICK, "Pickaxe"}, {1, OG_BITEM_SHOVEL, "Shovel"}
};

static void menu_chest(App *a, OgWorld *w, int actor, OgBuildUI *b) {
    menu_header(a, "Storage chest");
    if (!b->have_chest) {
        char text[64];
        snprintf(text, sizeof(text), "Look at a chest and press %s to open it.", key_name(a, "G"));
        ui_label(a, text);
        return;
    }
    int ci = -1;
    for (int i = 0; i < w->build->chest_count; i++) {
        const OgBuildChest *c = &w->build->chests[i];
        if (c->used && c->x == b->chest_x && c->y == b->chest_y && c->z == b->chest_z) {
            ci = i; break;
        }
    }
    if (ci < 0) { ui_label(a, "This chest is empty."); return; }
    const OgBuildChestData *d = &w->build->chests[ci].chest;
    char buf[192];
    snprintf(buf, sizeof(buf), "Chest at %d, %d, %d", b->chest_x, b->chest_y, b->chest_z);
    ui_label(a, buf);
    int shown = 0;
    for (int i = 0; i < OG_BUILD_CHEST_SLOTS; i++) {
        if (!d->slot_type[i]) continue;
        int kind = d->slot_type[i] - 1;
        int id = d->slot_id[i];
        const char *name = "Item";
        for (size_t k = 0; k < OG_ARRAY_LEN(stock_items); k++)
            if (stock_items[k].kind == kind && stock_items[k].id == id) name = stock_items[k].name;
        snprintf(buf, sizeof(buf), "Stored: %s x%u", name, d->slot_count[i]);
        ui_label(a, buf);
        shown++;
    }
    if (!shown) ui_label(a, "The chest is empty.");
    for (size_t k = 0; k < OG_ARRAY_LEN(stock_items); k++) {
        int st = stock_items[k].kind, id = stock_items[k].id;
        uint32_t have = og_build_stock_count(w, actor, st, id);
        uint32_t in_chest = 0;
        for (int i = 0; i < OG_BUILD_CHEST_SLOTS; i++)
            if (d->slot_type[i] == st + 1 && d->slot_id[i] == id) in_chest = d->slot_count[i];
        if (!have && !in_chest) continue;
        snprintf(buf, sizeof(buf), "%s: carry %u, chest %u", stock_items[k].name, have, in_chest);
        ui_label(a, buf);
        uint8_t material = (uint8_t)(st == 0 ? id : OG_MAT_COUNT + id);
        if (ui_button_enabled(a, "  Store 1", have > 0)) {
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BUILD_DEPOSIT;
            act.x = b->chest_x; act.y = b->chest_y; act.z = b->chest_z;
            act.material = material; act.amount = 1;
            build_action(a, &act, CL_SND_CLICK);
        }
        if (ui_button_enabled(a, "  Store all", have > 1)) {
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BUILD_DEPOSIT;
            act.x = b->chest_x; act.y = b->chest_y; act.z = b->chest_z;
            act.material = material; act.amount = have;
            build_action(a, &act, CL_SND_CLICK);
        }
        if (ui_button_enabled(a, "  Take 1", in_chest > 0)) {
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BUILD_WITHDRAW;
            act.x = b->chest_x; act.y = b->chest_y; act.z = b->chest_z;
            act.material = material; act.amount = 1;
            build_action(a, &act, CL_SND_CLICK);
        }
        if (ui_button_enabled(a, "  Take all", in_chest > 1)) {
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BUILD_WITHDRAW;
            act.x = b->chest_x; act.y = b->chest_y; act.z = b->chest_z;
            act.material = material; act.amount = in_chest;
            build_action(a, &act, CL_SND_CLICK);
        }
    }
}

static void menu_claims(App *a, OgWorld *w, OgMember *m, int actor) {
    menu_header(a, "Build protection and claims");
    char buf[160];
    snprintf(buf, sizeof(buf), "Claims used: %u / %d", w->build->claim_count, OG_BUILD_MAX_CLAIMS);
    ui_label(a, buf);
    ui_label(a, "Claimed areas stop other players from breaking your builds.");
    int32_t x = (int32_t)floor(m->x), y = (int32_t)floor(m->y), z = (int32_t)floor(m->z);
    if (ui_button(a, "Claim 8 block area around me")) {
        OgAction act;
        memset(&act, 0, sizeof(act));
        act.type = OG_ACT_BUILD_CLAIM;
        act.x = x; act.y = y; act.z = z; act.amount = 8;
        build_action(a, &act, CL_SND_CLICK);
    }
    if (ui_button(a, "Claim 16 block area around me")) {
        OgAction act;
        memset(&act, 0, sizeof(act));
        act.type = OG_ACT_BUILD_CLAIM;
        act.x = x; act.y = y; act.z = z; act.amount = 16;
        build_action(a, &act, CL_SND_CLICK);
    }
    if (ui_button(a, "Remove claim at my position")) {
        OgAction act;
        memset(&act, 0, sizeof(act));
        act.type = OG_ACT_BUILD_UNCLAIM;
        act.x = x; act.y = y; act.z = z;
        build_action(a, &act, CL_SND_CLICK);
    }
    int ci = og_build_claim_at(w, x, y, z);
    if (ci >= 0) {
        const OgBuildClaim *c = &w->build->claims[ci];
        snprintf(buf, sizeof(buf), "Here: %s claim, x %d..%d, y %d..%d, z %d..%d",
                 c->owner == actor ? "your" : "another player's",
                 c->x0, c->x1, c->y0, c->y1, c->z0, c->z1);
    } else og_copy(buf, sizeof(buf), "No claim covers your current position.");
    ui_label(a, buf);
}

static void menu_blueprints(App *a, OgWorld *w, OgMember *m, OgBuildUI *b) {
    menu_header(a, "Blueprints (save, place and share builds)");
    ensure_bp_path(a, b);
    ui_field(a, "Blueprint name", b->bp_name, sizeof(b->bp_name), false);
    ui_field(a, "Blueprint .ogbp file", b->bp_path, sizeof(b->bp_path), false);
    char buf[160];
    snprintf(buf, sizeof(buf), "Selection: %d wide, %d high, %d deep (max 32, max 256 blocks)",
             b->bp_w, b->bp_h, b->bp_d);
    ui_label(a, buf);
    if (ui_button(a, "Width -")) { if (b->bp_w > 1) b->bp_w--; }
    if (ui_button(a, "Width +")) { if (b->bp_w < 32) b->bp_w++; }
    if (ui_button(a, "Height -")) { if (b->bp_h > 1) b->bp_h--; }
    if (ui_button(a, "Height +")) { if (b->bp_h < 32) b->bp_h++; }
    if (ui_button(a, "Depth -")) { if (b->bp_d > 1) b->bp_d--; }
    if (ui_button(a, "Depth +")) { if (b->bp_d < 32) b->bp_d++; }
    if (ui_button(a, "Save selection at my feet as blueprint")) {
        OgAction act;
        memset(&act, 0, sizeof(act));
        act.type = OG_ACT_BLUEPRINT_SAVE;
        act.x = (int32_t)floor(m->x);
        act.y = (int32_t)floor(m->y);
        act.z = (int32_t)floor(m->z);
        act.amount = (uint32_t)b->bp_w | ((uint32_t)b->bp_h << 8) |
                     ((uint32_t)b->bp_d << 16);
        og_copy(act.text, sizeof(act.text), b->bp_name);
        if (build_action(a, &act, CL_SND_COLLECT))
            app_notice(a, "Blueprint saved.");
    }
    bool can_import = !a->joined || a->hosting;
    if (ui_button_enabled(a, "Import blueprint from file", can_import)) {
        const char *why = "";
        int slot = og_build_blueprint_import(w, b->bp_path, &why);
        if (slot >= 0) app_notice(a, "Imported blueprint into slot %d.", slot + 1);
        else app_notice(a, "Import failed: %.110s", why && *why ? why : "invalid file");
    }
    if (!can_import) ui_label(a, "Only the host can import blueprints into a joined world.");
    for (int i = 0; i < OG_BUILD_BLUEPRINTS; i++) {
        const OgBuildBlueprint *bp = &w->build->blueprints[i];
        if (!bp->used) {
            snprintf(buf, sizeof(buf), "Slot %d: empty", i + 1);
            ui_label(a, buf);
            continue;
        }
        snprintf(buf, sizeof(buf), "Slot %d: %.24s (%u blocks)", i + 1, bp->name, bp->count);
        ui_label(a, buf);
        snprintf(buf, sizeof(buf), "Preview %.24s at crosshair", bp->name);
        if (ui_button(a, buf)) {
            b->bp_mode = i;
            b->rotation = 0;
            b->bp_mesh_ready = false;
            b->preview_built = false;
            b->active = true;
            clear_preview(b);
            app_screen(a, SCR_PLAY);
            app_notice(a, "Blueprint preview: look at a spot, %s place, %s rotate, %s cancel.",
                       key_name(a, "G"), key_name(a, "R"), key_name(a, "Esc"));
            return;
        }
        snprintf(buf, sizeof(buf), "Place %.24s in front of me", bp->name);
        if (ui_button(a, buf)) {
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BLUEPRINT_PLACE;
            act.x = (int32_t)floor(m->x + sin(a->yaw) * 3.0);
            act.y = (int32_t)floor(m->y);
            act.z = (int32_t)floor(m->z + cos(a->yaw) * 3.0);
            act.material = (uint8_t)i;
            act.amount = (uint32_t)(b->rotation & 3);
            if (build_action(a, &act, CL_SND_PLACE))
                app_notice(a, "Blueprint placed.");
        }
        if (ui_button(a, "  Export slot to file")) {
            if (og_build_blueprint_export(w, i, b->bp_path))
                app_notice(a, "Blueprint exported to %.120s", b->bp_path);
            else app_notice(a, "Could not export blueprint to that path.");
        }
        if (ui_button(a, "  Delete blueprint")) {
            OgAction act;
            memset(&act, 0, sizeof(act));
            act.type = OG_ACT_BLUEPRINT_DELETE;
            act.material = (uint8_t)i;
            if (build_action(a, &act, CL_SND_CLICK)) app_notice(a, "Blueprint deleted.");
        }
    }
}

void building_menu(App *a) {
    OgBuildUI *b = bstate(a);
    if (!b) return;
    if (!a->session) { app_screen(a, SCR_MAIN); return; }
    OgWorld *w = og_session_world(a->session);
    OgMember *m = city_member(a);
    int actor = actor_index(w, m);
    if (!w || !w->build || actor < 0) {
        ui_panel(a, "Building & crafting");
        ui_label(a, "Waiting for world data...");
        if (ui_button(a, "Close")) app_screen(a, SCR_PLAY);
        return;
    }
    ui_panel(a, "Building & crafting");
    if (ui_button(a, a->pad.active ? "Close" : "Close (Esc)")) { app_screen(a, SCR_PLAY); return; }
    static const char *const pages[] = {"Blocks", "Craft", "Mode", "Chest", "Claims", "Blueprints"};
    for (int i = 0; i < 6; i++) {
        char label[64];
        snprintf(label, sizeof(label), "%s%s", b->menu_page == i ? "> " : "  ", pages[i]);
        if (ui_button(a, label)) b->menu_page = i;
    }
    switch (b->menu_page) {
    case 0: menu_blocks(a, b); break;
    case 1: menu_craft(a, w, actor); break;
    case 2: menu_mode(a, w, actor); break;
    case 3: menu_chest(a, w, actor, b); break;
    case 4: menu_claims(a, w, m, actor); break;
    case 5: menu_blueprints(a, w, m, b); break;
    default: break;
    }
}
