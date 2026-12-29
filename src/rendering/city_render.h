#ifndef OG_CITY_RENDER_H
#define OG_CITY_RENDER_H
#include "og/client.h"
#include "og/city.h"

void cl_city_chunk(ClMesh *m, const OgWorld *w, const OgTerrain *t, const ClAssets *assets, bool low);
void cl_city_ground(ClMesh *m, const OgWorld *w, const OgTerrain *t);
/* The colors of a building, which its distant form shares. */
uint8_t cl_city_wall(const OgBuilding *b);
uint8_t cl_city_glass(const OgBuilding *b);
void cl_build_car(ClMesh *m, unsigned color);
void cl_build_rock(ClMesh *m, float x, float y, float z, uint8_t variant);
void cl_build_tree(ClMesh *m, const ClAssets *assets, float x, float y, float z, uint8_t variant);
#endif
