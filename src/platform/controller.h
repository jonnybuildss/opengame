#ifndef OG_PLATFORM_CONTROLLER_H
#define OG_PLATFORM_CONTROLLER_H

#include "internal.h"
#include "og/controller.h"

#define OGP_SONY 0x054c
#define OGP_NINTENDO 0x057e

/* Whether the player is doing something with it. */
bool ogp_pad_busy(const OgPad *pad);
void ogp_pad_set(OgPad *pad, int button, bool down);
/* Turn a value between the two ends of an axis into -1 to 1. */
float ogp_pad_axis(int value, int min, int max);
/* Read one report of a PlayStation 4 or 5 controller. usb tells how it is connected.
 * Returns false and changes nothing if this is another kind of report. */
bool ogp_pad_sony(const uint8_t *report, size_t len, bool dualsense, bool usb, OgPad *out);

#endif
