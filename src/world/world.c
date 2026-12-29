#include "og/world.h"
#include "og/building.h"
#include "og/city.h"
#include "og/civ.h"
#include "og/platform.h"

bool og_world_alloc(OgWorld *w) {
    memset(w, 0, sizeof(*w));
    w->edits = (OgEdit *)og_calloc(OG_MAX_EDITS, sizeof(OgEdit));
    w->index = (uint16_t *)og_calloc(OG_EDIT_HASH, sizeof(uint16_t));
    w->build = (OgBuild *)og_calloc(1, sizeof(OgBuild));
    w->civ = (OgCiv *)og_calloc(1, sizeof(OgCiv));
    if (!w->edits || !w->index || !w->build || !w->civ) {
        og_world_free(w);
        return false;
    }
    return true;
}

void og_world_free(OgWorld *w) {
    if (!w) return;
    og_free(w->edits);
    og_free(w->index);
    og_free(w->build);
    og_free(w->civ);
    memset(w, 0, sizeof(*w));
}

bool og_coord_valid(int32_t x, int32_t z) {
    return x >= -OG_WORLD_LIMIT && x <= OG_WORLD_LIMIT &&
           z >= -OG_WORLD_LIMIT && z <= OG_WORLD_LIMIT;
}

int32_t og_chunk_of(double coordinate) {
    return (int32_t)floor(coordinate / OG_CHUNK_SIZE);
}

int32_t og_region_of_chunk(int32_t chunk) {
    return og_floor_div(chunk, OG_REGION_CHUNKS);
}

int og_world_member(const OgWorld *w, const uint8_t key[32]) {
    for (int i = 0; i < w->member_count; i++)
        if (memcmp(w->members[i].key, key, 32) == 0) return i;
    return -1;
}

int og_world_add_member(OgWorld *w, const uint8_t key[32], const char *name, uint8_t role) {
    int existing = og_world_member(w, key);
    if (existing >= 0) return existing;
    if (w->member_count >= OG_MAX_MEMBERS || role > OG_ROLE_OWNER ||
        !og_text_valid(name, 32, false) || og_is_zero(key, 32)) return -1;
    int i = w->member_count++;
    OgMember *m = &w->members[i];
    memset(m, 0, sizeof(*m));
    memcpy(m->key, key, 32);
    og_copy(m->name, sizeof(m->name), name);
    m->role = role;
    OgVec3 p = og_world_spawn(w);
    m->x = p.x; m->y = p.y; m->z = p.z;
    m->inventory[OG_MAT_WOOD] = 32;
    m->inventory[OG_MAT_STONE] = 32;
    m->inventory[OG_MAT_BRICK] = 32;
    og_life_init(&m->life);
    if (w->build) og_build_reset_member(w->build, i);
    if (w->civ && w->civ->rng) og_civ_ensure_players(w);
    w->revision++;
    return i;
}

bool og_world_init(OgWorld *w, const char *name, uint64_t seed, const OgIdentity *owner) {
    if (!og_text_valid(name, 48, false) || !owner) return false;
    if (!og_world_alloc(w)) return false;
    if (!og_random(w->id, sizeof(w->id))) {
        og_world_free(w);
        return false;
    }
    og_copy(w->name, sizeof(w->name), name);
    w->seed = seed;
    memcpy(w->owner, owner->public_key, 32);
    memcpy(w->coordinator, owner->public_key, 32);
    w->epoch = 1;
    w->access = OG_ACCESS_INVITE;
    w->default_permissions = OG_PERM_BUILD | OG_PERM_COLLECT | OG_PERM_TRADE;
    w->replication = 3;
    w->quorum = false;
    og_build_init(w->build, seed);
    og_civ_init(w->civ, seed);
    if (og_world_add_member(w, owner->public_key, owner->name, OG_ROLE_OWNER) < 0) {
        og_world_free(w);
        return false;
    }
    return true;
}

bool og_world_copy(OgWorld *dst, const OgWorld *src) {
    if (dst == src) return true;
    if (!dst->edits || !dst->index || !src->edits || !src->index ||
        !dst->build || !src->build || !dst->civ || !src->civ) return false;
    OgEdit *edits = dst->edits;
    uint16_t *index = dst->index;
    OgBuild *build = dst->build;
    OgCiv *civ = dst->civ;
    memcpy(dst, src, sizeof(*dst));
    dst->edits = edits;
    dst->index = index;
    dst->build = build;
    dst->civ = civ;
    memcpy(build, src->build, sizeof(OgBuild));
    memcpy(civ, src->civ, sizeof(OgCiv));
    memcpy(edits, src->edits, src->edit_count * sizeof(OgEdit));
    memcpy(index, src->index, OG_EDIT_HASH * sizeof(uint16_t));
    return true;
}

static uint32_t edit_hash(uint8_t kind, int32_t x, int32_t y, int32_t z) {
    uint64_t h = og_mix64(((uint64_t)(uint32_t)x << 32) | (uint32_t)z);
    h = og_mix64(h ^ ((uint64_t)(uint32_t)y << 8) ^ kind);
    return (uint32_t)h & (OG_EDIT_HASH - 1);
}

static bool same_edit(const OgEdit *e, uint8_t kind, int32_t x, int32_t y, int32_t z) {
    return e->kind == kind && e->x == x && e->y == y && e->z == z;
}

const OgEdit *og_world_edit(const OgWorld *w, uint8_t kind, int32_t x, int32_t y, int32_t z) {
    if (!w || !w->index) return NULL;
    uint32_t h = edit_hash(kind, x, y, z);
    for (uint32_t n = 0; n < OG_EDIT_HASH; n++) {
        uint16_t slot = w->index[(h + n) & (OG_EDIT_HASH - 1)];
        if (!slot) return NULL;
        const OgEdit *e = &w->edits[slot - 1];
        if (same_edit(e, kind, x, y, z)) return e;
    }
    return NULL;
}

bool og_world_rebuild_index(OgWorld *w) {
    if (!w->index || w->edit_count > OG_MAX_EDITS) return false;
    memset(w->index, 0, OG_EDIT_HASH * sizeof(uint16_t));
    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        uint32_t h = edit_hash(e->kind, e->x, e->y, e->z);
        for (uint32_t n = 0; n < OG_EDIT_HASH; n++) {
            uint16_t *slot = &w->index[(h + n) & (OG_EDIT_HASH - 1)];
            if (!*slot) { *slot = (uint16_t)(i + 1); break; }
            const OgEdit *o = &w->edits[*slot - 1];
            if (same_edit(o, e->kind, e->x, e->y, e->z)) return false;
        }
    }
    return true;
}

bool og_world_set_edit(OgWorld *w, const OgEdit *edit) {
    if (!w->edits || !og_coord_valid(edit->x, edit->z)) return false;
    const OgEdit *old = og_world_edit(w, edit->kind, edit->x, edit->y, edit->z);
    if (old) {
        w->edits[old - w->edits] = *edit;
        w->revision++;
        return true;
    }
    if (w->edit_count >= OG_MAX_EDITS) return false;
    uint32_t i = w->edit_count++;
    w->edits[i] = *edit;
    uint32_t h = edit_hash(edit->kind, edit->x, edit->y, edit->z);
    while (w->index[h]) h = (h + 1) & (OG_EDIT_HASH - 1);
    w->index[h] = (uint16_t)(i + 1);
    w->revision++;
    return true;
}

bool og_world_validate(const OgWorld *w) {
    if (!w || !w->edits || !w->index) return false;
    if (!og_text_valid(w->name, sizeof(w->name), false) || og_is_zero(w->id, 16)) return false;
    if (w->access > OG_ACCESS_INVITE || (w->default_permissions & ~7u)) return false;
    if (w->replication < 1 || w->replication > OG_MAX_MEMBERS || w->epoch == 0) return false;
    if (w->member_count == 0 || w->member_count > OG_MAX_MEMBERS ||
        w->invite_count > OG_MAX_INVITES || w->region_count > OG_MAX_REGIONS ||
        w->edit_count > OG_MAX_EDITS) return false;
    int owner = og_world_member(w, w->owner);
    int coord = og_world_member(w, w->coordinator);
    if (owner < 0 || coord < 0) return false;
    if (w->members[owner].role != OG_ROLE_OWNER || w->members[owner].banned) return false;
    if (w->members[coord].banned) return false;
    for (int i = 0; i < w->member_count; i++) {
        const OgMember *m = &w->members[i];
        if (!og_text_valid(m->name, sizeof(m->name), false) || m->role > OG_ROLE_OWNER) return false;
        if (og_is_zero(m->key, 32)) return false;
        if ((m->role == OG_ROLE_OWNER) != (i == owner)) return false;
        if (!isfinite(m->x) || !isfinite(m->y) || !isfinite(m->z) ||
            fabs(m->x) > OG_WORLD_LIMIT || fabs(m->z) > OG_WORLD_LIMIT ||
            m->y < -1024 || m->y > 4096 || !isfinite(m->yaw) || !isfinite(m->pitch)) return false;
        for (int j = 0; j < i; j++)
            if (memcmp(m->key, w->members[j].key, 32) == 0) return false;
        for (int k = 0; k < OG_MAT_COUNT; k++)
            if (m->inventory[k] > 1000000) return false;
        if (!og_life_valid(&m->life)) return false;
        if (m->life.has_car) {
            for (int j = 0; j < i; j++) {
                const OgLife *o = &w->members[j].life;
                if (o->has_car && o->car_x == m->life.car_x && o->car_z == m->life.car_z &&
                    o->car_slot == m->life.car_slot) return false;
            }
        }
    }
    for (int i = 0; i < w->invite_count; i++) {
        const OgInvite *v = &w->invites[i];
        if (v->role < OG_ROLE_VISITOR || v->role > OG_ROLE_MEMBER ||
            v->uses > v->max_uses || v->max_uses == 0) return false;
    }
    for (int i = 0; i < w->region_count; i++) {
        int c = og_world_member(w, w->regions[i].coordinator);
        if (c < 0 || w->regions[i].epoch == 0) return false;
        for (int j = 0; j < i; j++)
            if (w->regions[j].rx == w->regions[i].rx && w->regions[j].rz == w->regions[i].rz)
                return false;
    }
    for (uint32_t i = 0; i < w->edit_count; i++) {
        const OgEdit *e = &w->edits[i];
        if (!og_coord_valid(e->x, e->z) || e->owner >= w->member_count) return false;
        switch (e->kind) {
        case OG_EDIT_BLOCK:
            if (e->y < -512 || e->y > 1024 || e->value >= OG_MAT_COUNT) return false;
            break;
        case OG_EDIT_TERRAIN:
            if (e->y != 0 || e->height < -256 || e->height > 512) return false;
            break;
        case OG_EDIT_OBJECT:
            if (e->y != 0 || e->value != 0) return false;
            break;
        case OG_EDIT_BUILD:
            if (e->y < -512 || e->y > 1024 || e->value >= OG_BLK_COUNT ||
                (uint16_t)e->height > OG_BLK_META_MAX) return false;
            break;
        default:
            return false;
        }
    }
    if (w->build && w->build->initialized && !og_build_validate(w->build, w->member_count))
        return false;
    if (w->civ && w->civ->rng && !og_civ_validate(w->civ, w->member_count)) return false;
    return true;
}

void og_edit_encode(OgWriter *w, const OgEdit *e) {
    og_put_i32(w, e->x);
    og_put_i32(w, e->y);
    og_put_i32(w, e->z);
    og_put_u16(w, (uint16_t)e->height);
    og_put_u8(w, e->kind);
    og_put_u8(w, e->value);
    og_put_u8(w, e->owner);
}

void og_edit_decode(OgReader *r, OgEdit *e) {
    e->x = og_get_i32(r);
    e->y = og_get_i32(r);
    e->z = og_get_i32(r);
    uint16_t h = og_get_u16(r);
    memcpy(&e->height, &h, 2);
    e->kind = og_get_u8(r);
    e->value = og_get_u8(r);
    e->owner = og_get_u8(r);
}

static bool get_bool(OgReader *r) {
    uint8_t v = og_get_u8(r);
    if (v > 1) r->ok = false;
    return v != 0;
}

#define EXT_CONTENT 1
#define EXT_CIV 2
#define EXT_BUILD 3
#define EXT_REQUIRED 0x8000u

uint16_t og_world_save_format(const OgWorld *w) {
    if (w->extension_len || w->content_version || (w->civ && w->civ->rng) ||
        (w->build && !og_build_is_default(w->build))) return OG_SAVE_EXTENDED;
    return OG_SAVE_VERSION;
}

bool og_world_encode(const OgWorld *w, OgWriter *o) {
    return og_world_encode_format(w, o, og_world_save_format(w));
}

bool og_world_encode_format(const OgWorld *w, OgWriter *o, uint16_t format) {
    if (format != OG_SAVE_VERSION && format != OG_SAVE_EXTENDED) return false;
    if (w->extension_len > sizeof(w->extensions)) return false;
    og_put(o, "OGWS", 4);
    og_put_u16(o, format);
    og_put(o, w->id, 16);
    og_put_str(o, w->name);
    og_put_u64(o, w->seed);
    og_put(o, w->owner, 32);
    og_put(o, w->coordinator, 32);
    og_put_u64(o, w->epoch);
    og_put_u64(o, w->sequence);
    og_put(o, w->head, 32);
    og_put_u64(o, w->tick);
    og_put_u8(o, w->access);
    og_put_u8(o, w->default_permissions);
    og_put_u8(o, w->replication);
    og_put_u8(o, w->quorum ? 1 : 0);
    og_put_u16(o, w->member_count);
    for (int i = 0; i < w->member_count; i++) {
        const OgMember *m = &w->members[i];
        og_put(o, m->key, 32);
        og_put_str(o, m->name);
        og_put_u8(o, m->role);
        og_put_u8(o, m->banned ? 1 : 0);
        og_put_u8(o, m->friend_ ? 1 : 0);
        for (int k = 0; k < OG_MAT_COUNT; k++) og_put_u32(o, m->inventory[k]);
        og_put_f64(o, m->x); og_put_f64(o, m->y); og_put_f64(o, m->z);
        og_put_f32(o, m->yaw); og_put_f32(o, m->pitch);
        og_put_u32(o, m->ip);
        og_put_u16(o, m->port);
        og_life_encode(o, &m->life);
    }
    og_put_u16(o, w->invite_count);
    for (int i = 0; i < w->invite_count; i++) {
        const OgInvite *v = &w->invites[i];
        og_put(o, v->token_hash, 32);
        og_put(o, v->bound_key, 32);
        og_put_u64(o, v->expires);
        og_put_u8(o, v->role);
        og_put_u8(o, v->revoked ? 1 : 0);
        og_put_u8(o, v->uses);
        og_put_u8(o, v->max_uses);
    }
    og_put_u16(o, w->region_count);
    for (int i = 0; i < w->region_count; i++) {
        const OgRegion *g = &w->regions[i];
        og_put_i32(o, g->rx); og_put_i32(o, g->rz);
        og_put(o, g->coordinator, 32);
        og_put_u64(o, g->epoch);
        og_put_u64(o, g->lease_tick);
    }
    og_put_u32(o, w->edit_count);
    for (uint32_t i = 0; i < w->edit_count; i++) og_edit_encode(o, &w->edits[i]);
    if (format == OG_SAVE_EXTENDED) {
        og_put_u16(o, EXT_CONTENT);
        og_put_u16(o, 4);
        og_put_u32(o, w->content_version ? w->content_version : OG_CONTENT_VERSION);
        if (w->civ && w->civ->rng) {
            OgWriter civ;
            og_writer_init(&civ, 65535);
            og_civ_encode(w->civ, &civ);
            if (!civ.ok) o->ok = false;
            og_put_u16(o, EXT_CIV);
            og_put_u16(o, (uint16_t)civ.len);
            og_put(o, civ.data, civ.len);
            og_writer_free(&civ);
        }
        if (w->build && w->build->initialized && !og_build_is_default(w->build)) {
            OgWriter bw;
            og_writer_init(&bw, 65535);
            if (!og_build_encode(w->build, &bw) || bw.len > 65535) o->ok = false;
            if (o->ok) {
                og_put_u16(o, EXT_BUILD);
                og_put_u16(o, (uint16_t)bw.len);
                og_put(o, bw.data, bw.len);
            }
            og_writer_free(&bw);
        }
        og_put(o, w->extensions, w->extension_len);
    }
    return o->ok;
}

/* Returns 1 ok, 0 malformed, -1 unsupported required extension. */
static int decode_extensions(OgWorld *t, OgReader *r) {
    bool content_seen = false, civ_seen = false, build_seen = false;
    while (r->ok && r->pos < r->len) {
        size_t start = r->pos;
        uint16_t tag = og_get_u16(r);
        uint16_t n = og_get_u16(r);
        if (!r->ok || n > r->len - r->pos) return 0;
        if (tag == EXT_CONTENT || tag == (EXT_CONTENT | EXT_REQUIRED)) {
            if (n != 4 || content_seen) return 0;
            content_seen = true;
            uint32_t c = og_get_u32(r);
            if (!c) return 0;
            if (c < OG_CONTENT_MIN || c > OG_CONTENT_VERSION) return -1;
            t->content_version = c;
        } else if (tag == EXT_CIV) {
            if (civ_seen) return 0;
            civ_seen = true;
            OgReader sub = og_reader(r->data + r->pos, n);
            if (!og_civ_decode(t->civ, &sub) || !og_reader_done(&sub) || !t->civ->rng) return 0;
            r->pos += n;
        } else if (tag == EXT_BUILD) {
            if (build_seen) return 0;
            build_seen = true;
            OgReader sub = og_reader(r->data + r->pos, n);
            if (n < 16 || !t->build || !og_build_decode(t->build, &sub) || !og_reader_done(&sub))
                return 0;
            r->pos += n;
        } else if (tag & EXT_REQUIRED) {
            return -1;
        } else {
            r->pos += n;
            size_t total = r->pos - start;
            if (total > sizeof(t->extensions) - t->extension_len) return -1;
            memcpy(t->extensions + t->extension_len, r->data + start, total);
            t->extension_len = (uint16_t)(t->extension_len + total);
        }
    }
    return r->ok ? 1 : 0;
}

static int decode_world(OgWorld *w, const uint8_t *data, size_t len);

bool og_world_decode(OgWorld *w, const uint8_t *data, size_t len) {
    return decode_world(w, data, len) == 1;
}

bool og_world_is_future(const uint8_t *data, size_t len) {
    if (!data || len < 6 || memcmp(data, "OGWS", 4)) return false;
    uint16_t version = (uint16_t)(data[4] | ((uint16_t)data[5] << 8));
    if (version > OG_SAVE_READ_MAX) return true;
    if (version != OG_SAVE_EXTENDED) return false;
    OgWorld *tmp = (OgWorld *)og_alloc(sizeof(OgWorld));
    if (!tmp) return false;
    bool future = false;
    if (og_world_alloc(tmp)) {
        future = decode_world(tmp, data, len) < 0;
        og_world_free(tmp);
    }
    og_free(tmp);
    return future;
}

static int decode_world(OgWorld *w, const uint8_t *data, size_t len) {
    int result = 0;
    OgWorld *t = (OgWorld *)og_alloc(sizeof(OgWorld));
    if (!t) return false;
    if (!og_world_alloc(t)) { og_free(t); return false; }
    OgReader r = og_reader(data, len);
    char magic[4];
    og_get(&r, magic, 4);
    uint16_t version = og_get_u16(&r);
    if (memcmp(magic, "OGWS", 4) != 0 || (version < 1 || version > OG_SAVE_READ_MAX)) goto fail;
    og_get(&r, t->id, 16);
    og_get_str(&r, t->name, sizeof(t->name));
    t->seed = og_get_u64(&r);
    og_get(&r, t->owner, 32);
    og_get(&r, t->coordinator, 32);
    t->epoch = og_get_u64(&r);
    t->sequence = og_get_u64(&r);
    og_get(&r, t->head, 32);
    t->tick = og_get_u64(&r);
    t->access = og_get_u8(&r);
    t->default_permissions = og_get_u8(&r);
    t->replication = og_get_u8(&r);
    t->quorum = version >= 2 ? get_bool(&r) : false;
    t->member_count = og_get_u16(&r);
    if (!r.ok || t->member_count > OG_MAX_MEMBERS) goto fail;
    for (int i = 0; i < t->member_count; i++) {
        OgMember *m = &t->members[i];
        og_get(&r, m->key, 32);
        og_get_str(&r, m->name, sizeof(m->name));
        m->role = og_get_u8(&r);
        m->banned = get_bool(&r);
        m->friend_ = get_bool(&r);
        for (int k = 0; k < OG_MAT_COUNT; k++) m->inventory[k] = og_get_u32(&r);
        m->x = og_get_f64(&r); m->y = og_get_f64(&r); m->z = og_get_f64(&r);
        m->yaw = og_get_f32(&r); m->pitch = og_get_f32(&r);
        m->ip = og_get_u32(&r);
        m->port = og_get_u16(&r);
        if (version >= 3) og_life_decode(&r, &m->life);
        else og_life_init(&m->life);
    }
    t->invite_count = og_get_u16(&r);
    if (!r.ok || t->invite_count > OG_MAX_INVITES) goto fail;
    for (int i = 0; i < t->invite_count; i++) {
        OgInvite *v = &t->invites[i];
        og_get(&r, v->token_hash, 32);
        og_get(&r, v->bound_key, 32);
        v->expires = og_get_u64(&r);
        v->role = og_get_u8(&r);
        v->revoked = get_bool(&r);
        v->uses = og_get_u8(&r);
        v->max_uses = og_get_u8(&r);
    }
    t->region_count = og_get_u16(&r);
    if (!r.ok || t->region_count > OG_MAX_REGIONS) goto fail;
    for (int i = 0; i < t->region_count; i++) {
        OgRegion *g = &t->regions[i];
        g->rx = og_get_i32(&r); g->rz = og_get_i32(&r);
        og_get(&r, g->coordinator, 32);
        g->epoch = og_get_u64(&r);
        g->lease_tick = og_get_u64(&r);
    }
    t->edit_count = og_get_u32(&r);
    if (!r.ok || t->edit_count > OG_MAX_EDITS || (size_t)t->edit_count * 17 > r.len - r.pos) goto fail;
    if (version < OG_SAVE_EXTENDED && (size_t)t->edit_count * 17 != r.len - r.pos) goto fail;
    for (uint32_t i = 0; i < t->edit_count; i++) og_edit_decode(&r, &t->edits[i]);
    if (version == OG_SAVE_EXTENDED) {
        int ext = decode_extensions(t, &r);
        if (ext <= 0) { result = ext; goto fail; }
    }
    if (t->build && !t->build->initialized) og_build_init(t->build, t->seed);
    if (!t->civ->rng) og_civ_init(t->civ, t->seed);
    og_civ_ensure_players(t);
    if (!og_reader_done(&r) || !og_world_validate(t) || !og_world_rebuild_index(t)) goto fail;
    t->revision = w->revision + 1;
    if (!og_world_copy(w, t)) goto fail;
    og_world_free(t);
    og_free(t);
    return 1;
fail:
    og_world_free(t);
    og_free(t);
    return result;
}
