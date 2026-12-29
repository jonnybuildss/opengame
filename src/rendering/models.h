#ifndef OG_MODELS_H
#define OG_MODELS_H

#include "og/client.h"

void cl_model_build_car(ClMesh *m, unsigned color);
void cl_model_build_character(ClMesh *m, uint32_t variant, float animation);
void cl_model_build_tree(ClMesh *m, const ClAssets *assets, float x, float y, float z, uint8_t variant);

#endif
