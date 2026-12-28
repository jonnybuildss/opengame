#ifndef OG_BUILDING_UI_H
#define OG_BUILDING_UI_H

#include "app.h"

typedef struct OgBuildUI OgBuildUI;

bool building_input(App *a);
bool building_flying(const App *a);
void building_tick(App *a, double dt);
void building_render(App *a, bool water_pass);
void building_hud(App *a);
void building_menu(App *a);
void building_reset(App *a);
void building_free(App *a);

#endif
