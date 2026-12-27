#ifndef OG_CLIENT_UPDATES_H
#define OG_CLIENT_UPDATES_H
#include "og/session.h"
#include "og/updates.h"

/* Adapter boundary for connecting session transport to the updater.
 * Register before the client starts, or replace the implementation of
 * cl_peer_bridge_default in src/gameplay/peer_updates.c.
 *
 * attach may install an updater callback with og_update_set_peers.
 * detach must stop worker access before the session or updater is destroyed.
 * All functions are called on the main thread. */
typedef struct {
    void *user;
    bool (*attach)(void *user, OgSession *session, OgUpdater *updater);
    void (*poll)(void *user);
    void (*detach)(void *user);
} ClPeerBridge;

void cl_peer_bridge_register(const ClPeerBridge *bridge);
void cl_peer_bridge_attach(OgSession *session, OgUpdater *updater);
void cl_peer_bridge_poll(void);
void cl_peer_bridge_detach(void);

#endif
