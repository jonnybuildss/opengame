#ifndef OG_SESSION_EXT_H
#define OG_SESSION_EXT_H

#include "og/session.h"

/* Explicit trust-on-first-use connection to a public world.
 * The authenticated host key is pinned for the remainder of the session. */
OgSession *og_session_join_public(const char *address, const OgIdentity *identity,
                                  const char *replica_directory, const OgSessionConfig *config);

/* Create an invitation limited to a specific identity and/or number of uses.
 * bound_key may be NULL. uses must be between 1 and 255. */
bool og_session_invite_ex(OgSession *s, uint8_t role, unsigned valid_seconds,
                          const uint8_t *bound_key, uint8_t uses, char *out, size_t cap);

/* Replace this player's identity. Save replacement securely before calling.
 * For a client, the change completes asynchronously. */
bool og_session_rotate_identity(OgSession *s, const OgIdentity *replacement);

/* Enable or disable majority-based authority. Only the world owner may do so. */
bool og_session_set_quorum(OgSession *s, bool enabled);

/* Reconnect a session created from a saved world to surviving members.
 * If a newer coordinator is found, this session joins it. */
bool og_session_reconnect(OgSession *s);

/* Build a join string for a discovered public world. */
bool og_discovered_address(const OgDiscovered *world, char *out, size_t cap);

/* Use the voluntary relay operated by a connected world member.
 * Only the coordinator can select it. New invitations will include this relay. */
bool og_session_use_member_relay(OgSession *s, const uint8_t member[32]);

/* Export the local state preserved when conflicting world histories were detected. */
bool og_session_export_conflict(OgSession *s, const char *path);

#endif
