#ifndef OG_ROUTER_INTERNAL_H
#define OG_ROUTER_INTERNAL_H

#include "og/router.h"

/* Where the router listens. Tests take the place of a router with other ports. */
typedef struct {
    uint32_t gateway, local;
    OgAddr mapping;   /* NAT-PMP */
    OgAddr search[2]; /* UPnP */
} RouterPlace;

OgRouter *router_open_at(uint16_t port, uint16_t known, const RouterPlace *place);

#endif
