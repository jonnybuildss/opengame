#include "og/client.h"

void cl_entities_clear(ClEntities *e) {
    memset(e, 0, sizeof(*e));
    e->next_id = 1;
}

int cl_entity_find(const ClEntities *e, uint64_t id) {
    if (!id) return -1;
    for (uint32_t i = 0; i < e->count; i++)
        if (e->id[i] == id) return (int)i;
    return -1;
}

uint64_t cl_entity_create(ClEntities *e, uint64_t stable_id) {
    if (e->count >= CL_MAX_ENTITIES) return 0;
    if (stable_id) {
        if (cl_entity_find(e, stable_id) >= 0) return 0;
    } else {
        do {
            stable_id = e->next_id++;
        } while (!stable_id || cl_entity_find(e, stable_id) >= 0);
    }
    uint32_t i = e->count++;
    e->id[i] = stable_id;
    e->mask[i] = 0;
    memset(&e->position[i], 0, sizeof(OgVec3));
    memset(&e->target[i], 0, sizeof(OgVec3));
    e->yaw[i] = 0;
    e->animation[i] = 0;
    e->kind[i] = 0;
    memset(e->owner[i], 0, 32);
    memset(e->name[i], 0, 32);
    return stable_id;
}

bool cl_entity_destroy(ClEntities *e, uint64_t id) {
    int found = cl_entity_find(e, id);
    if (found < 0) return false;
    uint32_t i = (uint32_t)found, last = --e->count;
    if (i != last) {
        e->id[i] = e->id[last];
        e->mask[i] = e->mask[last];
        e->position[i] = e->position[last];
        e->target[i] = e->target[last];
        e->yaw[i] = e->yaw[last];
        e->animation[i] = e->animation[last];
        e->kind[i] = e->kind[last];
        memcpy(e->owner[i], e->owner[last], 32);
        memcpy(e->name[i], e->name[last], 32);
    }
    e->id[last] = 0;
    e->mask[last] = 0;
    return true;
}

bool cl_entity_set_transform(ClEntities *e, uint64_t id, OgVec3 p, float yaw) {
    int i = cl_entity_find(e, id);
    if (i < 0 || !isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) || !isfinite(yaw)) return false;
    if (!(e->mask[i] & CL_COMP_TRANSFORM)) e->position[i] = p;
    e->target[i] = p;
    e->yaw[i] = yaw;
    e->mask[i] |= CL_COMP_TRANSFORM;
    return true;
}

void cl_entity_remove_components(ClEntities *e, uint64_t id, uint32_t mask) {
    int i = cl_entity_find(e, id);
    if (i < 0) return;
    e->mask[i] &= ~mask;
    if (mask & CL_COMP_OWNER) memset(e->owner[i], 0, 32);
}

size_t cl_entities_query(const ClEntities *e, OgVec3 center, double radius, uint32_t mask,
                         uint64_t *out, size_t cap) {
    size_t n = 0;
    if (!(radius >= 0)) return 0;
    double rr = radius * radius;
    for (uint32_t i = 0; i < e->count && n < cap; i++) {
        uint32_t required = mask | CL_COMP_TRANSFORM;
        if ((e->mask[i] & required) != required) continue;
        double dx = e->position[i].x - center.x;
        double dy = e->position[i].y - center.y;
        double dz = e->position[i].z - center.z;
        if (dx*dx + dy*dy + dz*dz <= rr) out[n++] = e->id[i];
    }
    return n;
}

bool cl_entities_encode(const ClEntities *e, OgWriter *w) {
    og_put(w, "OGEN", 4);
    og_put_u16(w, 1);
    og_put_u32(w, e->count);
    og_put_u64(w, e->next_id);
    for (uint32_t i = 0; i < e->count; i++) {
        og_put_u64(w, e->id[i]);
        og_put_u32(w, e->mask[i]);
        if (e->mask[i] & CL_COMP_TRANSFORM) {
            og_put_f64(w, e->position[i].x);
            og_put_f64(w, e->position[i].y);
            og_put_f64(w, e->position[i].z);
            og_put_f32(w, e->yaw[i]);
        }
        if (e->mask[i] & (CL_COMP_CHARACTER | CL_COMP_OBJECT)) {
            og_put_u8(w, e->kind[i]);
            og_put_str(w, e->name[i]);
        }
        if (e->mask[i] & CL_COMP_OWNER) og_put(w, e->owner[i], 32);
    }
    return w->ok;
}

bool cl_entities_decode(ClEntities *out, const uint8_t *data, size_t len) {
    OgReader r = og_reader(data, len);
    char magic[4];
    og_get(&r, magic, 4);
    uint16_t version = og_get_u16(&r);
    uint32_t count = og_get_u32(&r);
    uint64_t next = og_get_u64(&r);
    if (!r.ok || memcmp(magic, "OGEN", 4) || version != 1 || count > CL_MAX_ENTITIES) return false;
    ClEntities *e = (ClEntities *)og_alloc(sizeof(*e));
    if (!e) return false;
    cl_entities_clear(e);
    bool ok = true;
    for (uint32_t i = 0; i < count && ok; i++) {
        uint64_t id = og_get_u64(&r);
        uint32_t mask = og_get_u32(&r);
        if (!id || (mask & ~15u) || !cl_entity_create(e, id)) { ok = false; break; }
        if (mask & CL_COMP_TRANSFORM) {
            OgVec3 p;
            p.x = og_get_f64(&r); p.y = og_get_f64(&r); p.z = og_get_f64(&r);
            float yaw = og_get_f32(&r);
            if (fabs(p.x) > OG_WORLD_LIMIT || fabs(p.z) > OG_WORLD_LIMIT ||
                p.y < -1024 || p.y > 4096 || !cl_entity_set_transform(e, id, p, yaw)) ok = false;
        }
        if (mask & (CL_COMP_CHARACTER | CL_COMP_OBJECT)) {
            e->kind[i] = og_get_u8(&r);
            og_get_str(&r, e->name[i], sizeof(e->name[i]));
        }
        if (mask & CL_COMP_OWNER) og_get(&r, e->owner[i], 32);
        e->mask[i] = mask;
        if (!r.ok) ok = false;
    }
    ok = ok && og_reader_done(&r);
    if (ok) {
        e->next_id = next ? next : 1;
        memcpy(out, e, sizeof(*e));
    }
    og_free(e);
    return ok;
}
