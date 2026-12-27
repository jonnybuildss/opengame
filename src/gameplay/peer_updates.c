#include "og/client_updates.h"
#include "og/session_updates.h"

static ClPeerBridge bridge;
static OgUpdater *attached_updater;
static bool attached;

typedef struct {
    OgSessionUpdates *session_updates;
    OgUpdater *updater;
} DefaultBridge;
static DefaultBridge default_bridge;

static bool serve(void *user, const uint8_t hash[32], uint8_t *out, size_t capacity, size_t *length) {
    DefaultBridge *b = (DefaultBridge *)user;
    return og_update_get_chunk(b->updater, hash, out, capacity, length);
}

static bool default_attach(void *user, OgSession *session, OgUpdater *updater) {
    DefaultBridge *b = (DefaultBridge *)user;
    b->updater = updater;
    b->session_updates = og_session_updates_attach(session, 1500);
    if (!b->session_updates) {
        b->updater = NULL;
        return false;
    }
    og_session_updates_serve(b->session_updates, serve, b);
    OgUpdatePeers peers = og_session_updates_peers(b->session_updates);
    og_update_set_peers(updater, &peers);
    return true;
}

static void default_detach(void *user) {
    DefaultBridge *b = (DefaultBridge *)user;
    if (b->session_updates) {
        og_session_updates_serve(b->session_updates, NULL, NULL);
        og_session_updates_release(b->session_updates);
    }
    memset(b, 0, sizeof(*b));
}

void cl_peer_bridge_register(const ClPeerBridge *b) {
    cl_peer_bridge_detach();
    if (b) bridge = *b;
    else memset(&bridge, 0, sizeof(bridge));
}

void cl_peer_bridge_attach(OgSession *s, OgUpdater *u) {
    cl_peer_bridge_detach();
    if (!s || !u) return;
    if (!bridge.attach) {
        bridge.user = &default_bridge;
        bridge.attach = default_attach;
        bridge.detach = default_detach;
    }
    attached_updater = u;
    attached = bridge.attach(bridge.user, s, u);
    if (!attached) {
        og_update_set_peers(u, NULL);
        attached_updater = NULL;
    }
}

void cl_peer_bridge_poll(void) {
    if (attached && bridge.poll) bridge.poll(bridge.user);
}

void cl_peer_bridge_detach(void) {
    if (!attached) return;
    /* The updater holds this lock throughout a fetch, so clearing the callback
     * waits for any outstanding request before the bridge is released. */
    og_update_set_peers(attached_updater, NULL);
    if (bridge.detach) bridge.detach(bridge.user);
    attached = false;
    attached_updater = NULL;
}
