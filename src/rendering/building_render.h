#ifndef OG_BUILDING_RENDER_H
#define OG_BUILDING_RENDER_H

#include "og/client.h"
#include "og/building.h"

void og_build_block_mesh(ClMesh *m, int kind, uint16_t meta,
                         float x, float y, float z, unsigned face_mask);
void og_build_preview_mesh(ClMesh *m, int kind, uint16_t meta);
void og_build_blueprint_mesh(ClMesh *m, const OgBuildBlueprint *bp, int rotation);

#endif
