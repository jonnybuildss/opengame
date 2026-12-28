#include "internal.h"

/* Desktop releases have a signing key of their own. OG_UPDATE_PUBLIC_KEY also
 * identifies the multiplayer network, so reusing it here would cut updated
 * players off from everyone still running an earlier build.
 *
 * This function has its own file so that a test can link a different key. */
bool og_update_trusted_key(uint8_t key[32]) {
    bool configured = false;
    bool ok = up_compiled_key(key, &configured);
    if (!configured)
        ok = og_hex_decode(OG_DESKTOP_UPDATE_PUBLIC_KEY, key, 32) && up_key_valid(key);
    if (!ok) memset(key, 0, 32);
    return ok;
}
