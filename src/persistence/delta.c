#include "delta.h"
#include "og/building.h"
#include "og/city.h"
#include "og/civ.h"

OgWorld *og_world_new(void) {
    OgWorld *w = (OgWorld *)og_alloc(sizeof(OgWorld));
    if (!w) return NULL;
    if (!og_world_alloc(w)) { og_free(w); return NULL; }
    return w;
}

void og_world_delete(OgWorld *w) {
    if (!w) return;
    og_world_free(w);
    og_free(w);
}

bool og_get_bool(OgReader *r) {
    uint8_t v = og_get_u8(r);
    if (v > 1) r->ok = false;
    return v == 1;
}

void og_member_encode(OgWriter *w, const OgMember *m) {
    og_put(w, m->key, 32);
    og_put_str(w, m->name);
    og_put_u8(w, m->role);
    og_put_u8(w, m->banned ? 1 : 0);
    og_put_u8(w, m->friend_ ? 1 : 0);
    for (int k = 0; k < OG_MAT_COUNT; k++) og_put_u32(w, m->inventory[k]);
    og_put_f64(w, m->x); og_put_f64(w, m->y); og_put_f64(w, m->z);
    og_put_f32(w, m->yaw); og_put_f32(w, m->pitch);
    og_put_u32(w, m->ip);
    og_put_u16(w, m->port);
    og_life_encode(w, &m->life);
}

static void og_member_decode_legacy(OgReader *r, OgMember *m) {
    memset(m, 0, sizeof(*m));
    og_get(r, m->key, 32);
    og_get_str(r, m->name, sizeof(m->name));
    m->role = og_get_u8(r);
    m->banned = og_get_bool(r);
    m->friend_ = og_get_bool(r);
    for (int k = 0; k < OG_MAT_COUNT; k++) m->inventory[k] = og_get_u32(r);
    m->x = og_get_f64(r); m->y = og_get_f64(r); m->z = og_get_f64(r);
    m->yaw = og_get_f32(r); m->pitch = og_get_f32(r);
    m->ip = og_get_u32(r);
    m->port = og_get_u16(r);
    og_life_init(&m->life);
}

void og_member_decode(OgReader *r, OgMember *m) {
    og_member_decode_legacy(r, m);
    og_life_decode(r, &m->life);
}

static bool same_member(const OgMember *a, const OgMember *b) {
    if (memcmp(a->key, b->key, 32) || strcmp(a->name, b->name) ||
        a->role != b->role || a->banned != b->banned || a->friend_ != b->friend_ ||
        a->x != b->x || a->y != b->y || a->z != b->z ||
        a->yaw != b->yaw || a->pitch != b->pitch || a->ip != b->ip || a->port != b->port)
        return false;
    return memcmp(a->inventory, b->inventory, sizeof(a->inventory)) == 0 &&
           og_life_equal(&a->life, &b->life);
}

static bool same_edit(const OgEdit *a, const OgEdit *b) {
    return a->x == b->x && a->y == b->y && a->z == b->z && a->height == b->height &&
           a->kind == b->kind && a->value == b->value && a->owner == b->owner;
}

static bool same_invite(const OgInvite *a, const OgInvite *b) {
    return !memcmp(a->token_hash, b->token_hash, 32) && !memcmp(a->bound_key, b->bound_key, 32) &&
           a->expires == b->expires && a->role == b->role && a->revoked == b->revoked &&
           a->uses == b->uses && a->max_uses == b->max_uses;
}

static bool same_region(const OgRegion *a, const OgRegion *b) {
    return a->rx == b->rx && a->rz == b->rz && !memcmp(a->coordinator, b->coordinator, 32) &&
           a->epoch == b->epoch && a->lease_tick == b->lease_tick;
}

enum {
    D_ID = 1, D_AUTHORITY = 2, D_SEQUENCE = 4, D_TICK = 8, D_SETTINGS = 16,
    D_MEMBERS = 32, D_INVITES = 64, D_REGIONS = 128, D_EDITS = 256, D_CIV = 512, D_BUILD = 1024
};

bool og_delta_encode(const OgWorld *a, const OgWorld *b, OgWriter *out, bool *changed) {
    if (!a || !b || !out || b->member_count > OG_MAX_MEMBERS || b->edit_count > OG_MAX_EDITS ||
        b->invite_count > OG_MAX_INVITES || b->region_count > OG_MAX_REGIONS) return false;
    uint16_t flags = 0;
    if (memcmp(a->id, b->id, 16) || strcmp(a->name, b->name) || a->seed != b->seed) flags |= D_ID;
    if (memcmp(a->owner, b->owner, 32) || memcmp(a->coordinator, b->coordinator, 32) ||
        a->epoch != b->epoch) flags |= D_AUTHORITY;
    if (a->sequence != b->sequence || memcmp(a->head, b->head, 32)) flags |= D_SEQUENCE;
    if (a->tick != b->tick) flags |= D_TICK;
    if (a->access != b->access || a->default_permissions != b->default_permissions ||
        a->replication != b->replication || a->quorum != b->quorum) flags |= D_SETTINGS;

    uint32_t mask = 0;
    for (int i = 0; i < b->member_count; i++)
        if (i >= a->member_count || !same_member(&a->members[i], &b->members[i]))
            mask |= 1u << i;
    if (mask || a->member_count != b->member_count) flags |= D_MEMBERS;

    if (a->invite_count != b->invite_count) flags |= D_INVITES;
    else for (int i = 0; i < b->invite_count; i++)
        if (!same_invite(&a->invites[i], &b->invites[i])) { flags |= D_INVITES; break; }

    if (a->region_count != b->region_count) flags |= D_REGIONS;
    else for (int i = 0; i < b->region_count; i++)
        if (!same_region(&a->regions[i], &b->regions[i])) { flags |= D_REGIONS; break; }

    uint32_t edits = 0;
    for (uint32_t i = 0; i < b->edit_count; i++)
        if (i >= a->edit_count || !same_edit(&a->edits[i], &b->edits[i])) edits++;
    if (edits || a->edit_count != b->edit_count) flags |= D_EDITS;

    if (a->civ && b->civ && b->civ->rng && memcmp(a->civ, b->civ, sizeof(OgCiv))) flags |= D_CIV;
    if (a->build && b->build && memcmp(a->build, b->build, sizeof(OgBuild))) flags |= D_BUILD;

    if (changed) *changed = flags != 0;
    og_put_u8(out, (flags & D_BUILD) ? 4 : (flags & D_CIV) ? 3 : 2);
    og_put_u16(out, flags);
    if (flags & D_ID) {
        og_put(out, b->id, 16); og_put_str(out, b->name); og_put_u64(out, b->seed);
    }
    if (flags & D_AUTHORITY) {
        og_put(out, b->owner, 32); og_put(out, b->coordinator, 32); og_put_u64(out, b->epoch);
    }
    if (flags & D_SEQUENCE) {
        og_put_u64(out, b->sequence); og_put(out, b->head, 32);
    }
    if (flags & D_TICK) og_put_u64(out, b->tick);
    if (flags & D_SETTINGS) {
        og_put_u8(out, b->access); og_put_u8(out, b->default_permissions);
        og_put_u8(out, b->replication); og_put_u8(out, b->quorum ? 1 : 0);
    }
    if (flags & D_MEMBERS) {
        og_put_u16(out, b->member_count);
        og_put_u32(out, mask);
        for (int i = 0; i < b->member_count; i++)
            if (mask & (1u << i)) og_member_encode(out, &b->members[i]);
    }
    if (flags & D_INVITES) {
        og_put_u16(out, b->invite_count);
        for (int i = 0; i < b->invite_count; i++) {
            const OgInvite *v = &b->invites[i];
            og_put(out, v->token_hash, 32); og_put(out, v->bound_key, 32);
            og_put_u64(out, v->expires); og_put_u8(out, v->role);
            og_put_u8(out, v->revoked ? 1 : 0); og_put_u8(out, v->uses);
            og_put_u8(out, v->max_uses);
        }
    }
    if (flags & D_REGIONS) {
        og_put_u16(out, b->region_count);
        for (int i = 0; i < b->region_count; i++) {
            const OgRegion *g = &b->regions[i];
            og_put_i32(out, g->rx); og_put_i32(out, g->rz);
            og_put(out, g->coordinator, 32);
            og_put_u64(out, g->epoch); og_put_u64(out, g->lease_tick);
        }
    }
    if (flags & D_CIV) og_civ_encode(b->civ, out);
    if (flags & D_BUILD) {
        if (!b->build || !og_build_encode(b->build, out)) return false;
    }
    if (flags & D_EDITS) {
        og_put_u32(out, b->edit_count);
        og_put_u32(out, edits);
        for (uint32_t i = 0; i < b->edit_count; i++) {
            if (i >= a->edit_count || !same_edit(&a->edits[i], &b->edits[i])) {
                og_put_u16(out, (uint16_t)i);
                og_edit_encode(out, &b->edits[i]);
            }
        }
    }
    return out->ok;
}

static bool edit_valid(const OgWorld *w, const OgEdit *e) {
    if (!og_coord_valid(e->x, e->z) || e->owner >= w->member_count) return false;
    switch (e->kind) {
    case OG_EDIT_BLOCK:
        return e->y >= -512 && e->y <= 1024 && e->value < OG_MAT_COUNT;
    case OG_EDIT_TERRAIN:
        return e->y == 0 && e->height >= -256 && e->height <= 512;
    case OG_EDIT_OBJECT:
        return e->y == 0 && e->value == 0;
    case OG_EDIT_BUILD:
        return e->y >= -512 && e->y <= 1024 && e->value < OG_BLK_COUNT &&
               (uint16_t)e->height <= OG_BLK_META_MAX;
    default:
        return false;
    }
}

/* Undo log keeps transactional application proportional to the changed data. */
typedef struct {
    uint16_t index;
    OgEdit old;
} UndoEdit;

bool og_delta_apply(OgWorld *w, const uint8_t *data, size_t len) {
    if (!w || !data || len < 3 || len > OG_DELTA_BYTES) return false;

    /* Save metadata without copying the edit arrays. */
    OgWorld *before = (OgWorld *)og_alloc(sizeof(OgWorld));
    if (!before) return false;
    memcpy(before, w, sizeof(*w));

    OgReader r = og_reader(data, len);
    uint8_t version = og_get_u8(&r);
    uint16_t flags = og_get_u16(&r);
    UndoEdit *undo = NULL;
    uint32_t undone = 0;
    OgEdit *removed = NULL;
    uint32_t removed_count = 0;
    bool rebuild = false;
    OgCiv *old_civ = NULL;
    OgBuild *old_build = NULL;

    if (version < 1 || version > 4) goto fail;
    uint16_t allowed = D_ID | D_AUTHORITY | D_SEQUENCE | D_TICK | D_SETTINGS |
                       D_MEMBERS | D_INVITES | D_REGIONS | D_EDITS;
    if (version >= 3) allowed |= D_CIV;
    if (version >= 4) allowed |= D_BUILD;
    if (flags & ~allowed) goto fail;
    if (flags & D_ID) {
        og_get(&r, w->id, 16); og_get_str(&r, w->name, sizeof(w->name)); w->seed = og_get_u64(&r);
    }
    if (flags & D_AUTHORITY) {
        og_get(&r, w->owner, 32); og_get(&r, w->coordinator, 32); w->epoch = og_get_u64(&r);
    }
    if (flags & D_SEQUENCE) {
        w->sequence = og_get_u64(&r); og_get(&r, w->head, 32);
    }
    if (flags & D_TICK) w->tick = og_get_u64(&r);
    if (flags & D_SETTINGS) {
        w->access = og_get_u8(&r); w->default_permissions = og_get_u8(&r);
        w->replication = og_get_u8(&r); w->quorum = og_get_bool(&r);
    }
    if (flags & D_MEMBERS) {
        uint16_t count = og_get_u16(&r);
        uint32_t mask = og_get_u32(&r);
        if (count == 0 || count > OG_MAX_MEMBERS) goto fail;
        if (count < 32 && (mask >> count)) goto fail;
        for (int i = before->member_count; i < count; i++)
            if (!(mask & (1u << i))) goto fail;
        for (int i = 0; i < count; i++)
            if (mask & (1u << i)) {
                if (version == 1) og_member_decode_legacy(&r, &w->members[i]);
                else og_member_decode(&r, &w->members[i]);
            }
        w->member_count = count;
    }
    if (flags & D_INVITES) {
        uint16_t count = og_get_u16(&r);
        if (count > OG_MAX_INVITES) goto fail;
        for (int i = 0; i < count; i++) {
            OgInvite *v = &w->invites[i];
            memset(v, 0, sizeof(*v));
            og_get(&r, v->token_hash, 32); og_get(&r, v->bound_key, 32);
            v->expires = og_get_u64(&r); v->role = og_get_u8(&r);
            v->revoked = og_get_bool(&r); v->uses = og_get_u8(&r);
            v->max_uses = og_get_u8(&r);
        }
        w->invite_count = count;
    }
    if (flags & D_REGIONS) {
        uint16_t count = og_get_u16(&r);
        if (count > OG_MAX_REGIONS) goto fail;
        for (int i = 0; i < count; i++) {
            OgRegion *g = &w->regions[i];
            g->rx = og_get_i32(&r); g->rz = og_get_i32(&r);
            og_get(&r, g->coordinator, 32);
            g->epoch = og_get_u64(&r); g->lease_tick = og_get_u64(&r);
        }
        w->region_count = count;
    }
    if (flags & D_CIV) {
        if (!w->civ) goto fail;
        old_civ = (OgCiv *)og_alloc(sizeof(OgCiv));
        if (!old_civ) goto fail;
        memcpy(old_civ, w->civ, sizeof(OgCiv));
        if (!og_civ_decode(w->civ, &r) || !og_civ_validate(w->civ, w->member_count)) goto fail;
    }
    if (flags & D_BUILD) {
        if (!w->build) goto fail;
        old_build = (OgBuild *)og_alloc(sizeof(OgBuild));
        if (!old_build) goto fail;
        memcpy(old_build, w->build, sizeof(OgBuild));
        if (!og_build_decode(w->build, &r) || !og_build_validate(w->build, w->member_count)) goto fail;
    }
    if (flags & D_EDITS) {
        uint32_t count = og_get_u32(&r);
        uint32_t n = og_get_u32(&r);
        if (!r.ok || count > OG_MAX_EDITS || n > count || (size_t)n * 19 != r.len - r.pos) goto fail;
        if (n) {
            undo = (UndoEdit *)og_alloc((size_t)n * sizeof(UndoEdit));
            if (!undo) goto fail;
        }
        if (count < before->edit_count) {
            removed_count = before->edit_count - count;
            removed = (OgEdit *)og_alloc((size_t)removed_count * sizeof(OgEdit));
            if (!removed) goto fail;
            memcpy(removed, w->edits + count, (size_t)removed_count * sizeof(OgEdit));
            rebuild = true;
        }
        int32_t previous = -1;
        uint32_t appended = before->edit_count;
        for (uint32_t j = 0; j < n; j++) {
            uint16_t index = og_get_u16(&r);
            OgEdit e;
            memset(&e, 0, sizeof(e));
            og_edit_decode(&r, &e);
            if (!r.ok || index >= count || (int32_t)index <= previous) goto fail;
            previous = index;
            if (index >= before->edit_count) {
                if (index != appended) goto fail;
                appended++;
            } else {
                undo[undone].index = index;
                undo[undone].old = w->edits[index];
                undone++;
                const OgEdit *o = &w->edits[index];
                if (o->kind != e.kind || o->x != e.x || o->y != e.y || o->z != e.z) rebuild = true;
            }
            w->edits[index] = e;
        }
        if (count > appended) goto fail;
        w->edit_count = count;

        if (!rebuild) {
            if (count > before->edit_count) rebuild = true;
        }
        if (rebuild && !og_world_rebuild_index(w)) goto fail;
    }
    if (!og_reader_done(&r)) goto fail;

    if (flags & (D_ID | D_AUTHORITY | D_SETTINGS | D_MEMBERS | D_INVITES | D_REGIONS)) {
        if (!og_world_validate(w)) goto fail;
    } else if (flags & D_EDITS) {
        for (uint32_t j = 0; j < undone; j++)
            if (!edit_valid(w, &w->edits[undo[j].index])) goto fail;
        for (uint32_t i = before->edit_count; i < w->edit_count; i++)
            if (!edit_valid(w, &w->edits[i])) goto fail;
    }
    /* Older journals add members without a civilization record. Wait until
     * validation succeeds so a rejected delta never changes player state. */
    if (flags & D_MEMBERS) og_civ_ensure_players(w);
    if (flags) w->revision = before->revision + 1;
    og_free(old_build);
    og_free(old_civ);
    og_free(undo); og_free(removed); og_free(before);
    return true;

fail:
    for (uint32_t j = 0; j < undone; j++) w->edits[undo[j].index] = undo[j].old;
    if (removed) memcpy(w->edits + (before->edit_count - removed_count), removed,
                        (size_t)removed_count * sizeof(OgEdit));
    memcpy(w, before, sizeof(*w));
    if (old_build) memcpy(w->build, old_build, sizeof(OgBuild));
    if (old_civ) memcpy(w->civ, old_civ, sizeof(OgCiv));
    og_free(old_build);
    og_free(old_civ);
    if (flags & D_EDITS) og_world_rebuild_index(w);
    og_free(undo); og_free(removed); og_free(before);
    return false;
}
