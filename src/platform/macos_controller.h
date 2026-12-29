#ifndef OG_MACOS_CONTROLLER_H
#define OG_MACOS_CONTROLLER_H

#include "controller.h"
#include <objc/message.h>
#include <objc/runtime.h>

/* Read a GCController. Returns false if it lacks the usual buttons and sticks. */
bool ogp_pad_apple(id controller, OgPad *out);

#endif
