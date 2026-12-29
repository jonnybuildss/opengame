#ifndef OG_ROUTER_H
#define OG_ROUTER_H

#include "og/platform.h"

/* Asks the router at home to pass one UDP port on to this computer, so that friends can
 * join over the internet. Never waits, so call og_router_poll often. */
typedef struct OgRouter OgRouter;

#define OG_ROUTER_WAIT 8.0 /* seconds that an invitation waits for an answer */

typedef enum {
    OG_ROUTER_OFF,     /* nobody asked for it */
    OG_ROUTER_ASKING,
    OG_ROUTER_OPEN,
    OG_ROUTER_SILENT,  /* no router answered */
    OG_ROUTER_REFUSED, /* a router answered, but did not open the port */
    OG_ROUTER_SHARED,  /* the router has no address of its own on the internet */
    OG_ROUTER_BLOCKED  /* this computer lets nothing out to the router */
} OgRouterState;

/* known is the port at which others already look for this computer from outside, or 0.
 * The router opens that one if it can. */
OgRouter *og_router_open(uint16_t port, uint16_t known);
void og_router_poll(OgRouter *r);
/* The address on the internet is known only while the port is open. */
OgRouterState og_router_state(const OgRouter *r, OgAddr *outside);
/* Closes the port in the router again, which may take up to half a second. */
void og_router_close(OgRouter *r);

#endif
