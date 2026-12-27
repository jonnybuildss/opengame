#ifndef OG_SESSION_UPDATES_H
#define OG_SESSION_UPDATES_H

#include "og/session.h"
#include "og/updates.h"

/* Bridge between a session owned by the main thread and a background updater.
 * All functions run on the main thread except the fetch callback returned by
 * og_session_updates_peers(), which may run on any background thread.
 *
 * Chunk hashes are BLAKE2b-256 (og_hash). Both peers must enable
 * OgContribution.peer_updates. The serving callback must return only chunks
 * belonging to a verified official release.
 */
typedef struct OgSessionUpdates OgSessionUpdates;

typedef bool (*OgSessionUpdateServe)(void *user, const uint8_t hash[32],
                                     uint8_t *out, size_t capacity, size_t *length);

/* One bridge per session. timeout_ms = 0 selects 5000 ms. */
OgSessionUpdates *og_session_updates_attach(OgSession *session, unsigned timeout_ms);

/* The serving callback is invoked on the main thread by og_session_update().
 * Pass NULL to stop serving. */
void og_session_updates_serve(OgSessionUpdates *bridge, OgSessionUpdateServe serve, void *user);

/* Pass the result to og_update_set_peers(). The callback queues a request and
 * waits until og_session_update() completes it, the timeout expires, or the
 * bridge is detached. Do not call this blocking callback on the main thread. */
OgUpdatePeers og_session_updates_peers(OgSessionUpdates *bridge);

/* Nonblocking request interface, also usable by the main thread. */
uint64_t og_session_updates_request(OgSessionUpdates *bridge, const uint8_t hash[32], size_t length);
/* Returns 1 when complete, 0 while pending, -1 on failure or unknown request.
 * Completed and failed requests are removed when their result is read. */
int og_session_updates_result(OgSessionUpdates *bridge, uint64_t request,
                              uint8_t *out, size_t capacity, size_t *length);
void og_session_updates_cancel(OgSessionUpdates *bridge, uint64_t request);

/* Detach before destroying the updater. Destroying the session also detaches
 * the bridge. The caller must release the bridge exactly once. Before release,
 * unregister the updater callbacks and stop any thread using this bridge. */
void og_session_updates_release(OgSessionUpdates *bridge);

#endif
