#ifndef OG_CONTROLLER_H
#define OG_CONTROLLER_H
#include "og/platform.h"

/* ---------- The controller in the player's hands ---------- */

/* Buttons are named by their place, because every maker prints other names on them. */
enum {
    OG_PAD_SOUTH, OG_PAD_EAST, OG_PAD_WEST, OG_PAD_NORTH,
    OG_PAD_LEFT_SHOULDER, OG_PAD_RIGHT_SHOULDER,
    OG_PAD_BACK, OG_PAD_START,
    OG_PAD_LEFT_STICK, OG_PAD_RIGHT_STICK, /* pressed down */
    OG_PAD_UP, OG_PAD_DOWN, OG_PAD_LEFT, OG_PAD_RIGHT,
    /* og_pad_read reports these two as numbers, not in buttons. */
    OG_PAD_LEFT_TRIGGER, OG_PAD_RIGHT_TRIGGER,
    OG_PAD_BUTTONS
};
#define OG_PAD_BIT(button) (1u << (button))

/* Whose names are printed on the buttons. */
typedef enum { OG_PAD_XBOX, OG_PAD_PLAYSTATION, OG_PAD_NINTENDO } OgPadKind;

typedef struct {
    OgPadKind kind;
    uint32_t buttons;      /* OG_PAD_BIT of each button that is down */
    float left_x, left_y;  /* sticks from -1 to 1; right and up are positive */
    float right_x, right_y;
    float left_trigger, right_trigger; /* 0 to 1 */
} OgPad;

/* Read the controller that was used last. Returns false if there is none. Never
 * waits. Controllers can be connected and disconnected at any time. */
bool og_pad_read(OgPad *out);
/* Vibrate once, with a strength from 0 to 1. Does nothing where this is not possible. */
void og_pad_bump(float strength, float seconds);
void og_pad_close(void);
/* Systems do not notice that a controller is used, and would switch the screen off. */
void og_keep_awake(void);

/* ---------- What the game makes of it ---------- */

typedef enum { CL_PAD_WALK, CL_PAD_DRIVE, CL_PAD_BUILD, CL_PAD_MENU, CL_PAD_MAP, CL_PAD_TYPE } ClPadUse;

typedef struct {
    bool connected;
    bool active;                /* used more recently than keyboard and mouse */
    OgPadKind kind;
    float move_x, move_y;       /* walk to the right and forward, together up to 1 */
    float turn_x, turn_y;       /* radians to look right and up in this frame */
    float steer, gas, brake;    /* -1 to 1, 0 to 1 */
    float pointer_x, pointer_y; /* on the map, as part of the screen; negative at first */

    ClPadUse use;
    uint32_t held, ignored;     /* ignored buttons have to be released first */
    bool keys[OG_KEY_COUNT];    /* keys that the controller held down in the last frame */
    bool sprint;
    float scroll;
    int mouse_x, mouse_y;
} ClPad;

/* Add what the player does with the controller to the input of this frame. state is
 * NULL without a controller, keys are those of the settings (ClControl), and a
 * sensitivity of 1 is the usual speed of looking. */
void cl_pad_update(ClPad *p, const OgPad *state, ClPadUse use, const int *keys,
                   float sensitivity, double dt, OgInput *in);
/* The name that is printed on a button. */
const char *cl_pad_button(OgPadKind kind, int button);
/* What to press instead of a key such as "G" or "Esc" with the controller in use. */
const char *cl_pad_key(const ClPad *p, const char *key);
/* Translate a hint such as "E  Talk     F  Drive car" for the controller in use. */
const char *cl_pad_hint(const ClPad *p, const char *text, char *out, size_t cap);

#endif
