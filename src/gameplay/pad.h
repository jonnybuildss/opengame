#ifndef OG_CLIENT_PAD_H
#define OG_CLIENT_PAD_H

#include "app.h"

/* Add what the player does with the controller to the input of this frame. */
void app_controller(App *a, double dt);
/* Vibrate, if the player uses a controller and wants this. */
void app_bump(App *a, float strength, float seconds);
/* Draw the controller's pointer on the map. It appears at the given place. */
void app_pointer(App *a, int x, int y);
/* What the buttons do, for the settings and for the line at the bottom of the screen. */
void app_controller_help(App *a);
const char *app_controller_hint(const App *a, char *out, size_t cap);
/* Draw the keyboard for text fields, or what the buttons do in menus. */
void app_controller_menu(App *a);
#define APP_KEYBOARD_HEIGHT 206

#endif
