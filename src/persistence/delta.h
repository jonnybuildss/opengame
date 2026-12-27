#ifndef OG_DELTA_H
#define OG_DELTA_H

#include "og/persistence.h"
#include "og/platform.h"

#define OG_WORLD_BYTES (512u * 1024u)
#define OG_DELTA_BYTES (768u * 1024u)

OgWorld *og_world_new(void);
void og_world_delete(OgWorld *w);

/* Incremental canonical difference. Returns true and writes a delta.
 * changed is false when the persistent states are identical. */
bool og_delta_encode(const OgWorld *before, const OgWorld *after, OgWriter *out, bool *changed);
/* Applies transactionally: target is unchanged on failure. */
bool og_delta_apply(OgWorld *target, const uint8_t *data, size_t len);

void og_member_encode(OgWriter *w, const OgMember *m);
void og_member_decode(OgReader *r, OgMember *m);
bool og_get_bool(OgReader *r);

#endif
