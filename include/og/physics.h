#ifndef OG_PHYSICS_H
#define OG_PHYSICS_H
#include "og/world.h"

typedef struct {
    OgVec3 position; /* feet */
    OgVec3 velocity;
    double radius;
    double height;
    bool grounded;
} OgBody;

typedef struct {
    bool hit;
    OgVec3 point;
    int32_t x, y, z;
    int32_t nx, ny, nz;
    double distance;
    uint8_t kind; /* OgEditKind: block, terrain, or object */
    uint8_t material;
    OgObject object;
} OgHit;

void og_body_init(OgBody *b, OgVec3 position);
void og_body_step(const OgWorld *w, OgBody *b, double move_x, double move_z, bool jump, double dt);
bool og_body_blocked(const OgWorld *w, OgVec3 position, double radius, double height);
double og_ground_height(const OgWorld *w, OgVec3 position, double radius);
OgHit og_world_raycast(const OgWorld *w, OgVec3 origin, OgVec3 direction, double max_distance);
bool og_aabb_intersect(OgAABB a, OgAABB b);
bool og_ray_aabb(OgVec3 origin, OgVec3 direction, OgAABB box, double max_distance, double *distance, int normal[3]);

/* Collision boxes for procedural objects. Returns number of boxes written. */
int og_object_boxes(const OgObject *o, OgAABB out[8]);
/* Find a procedural object by its anchor. */
bool og_find_object(const OgWorld *w, int32_t x, int32_t z, OgObject *out);

#endif
