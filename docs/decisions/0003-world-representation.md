# ADR 0003: Seeded world representation and coordinates

## Decision

Divide the world into 16 by 16 meter chunks. A region contains 8 by 8 chunks. Terrain and procedural objects are generated from a 64-bit seed using integer arithmetic. Only modifications are stored.

Persistent positions use double-precision coordinates limited to 100,000,000 meters from the origin on the horizontal axes. Rendering subtracts the camera position before converting to floating point.

World modifications are stored in a bounded array with a hash index. The limit is 24,576 modifications and 32 members per world. Hand-built blocks use edit kind 4 with metadata in the height field; building inventories, chests, claims and blueprints live in an optional extension record (tag 3) of the extensible save format and a delta flag.

## Rationale

Deterministic integer generation allows peers to reproduce and verify terrain. Storing seeds and modifications keeps saves small. Double precision provides submillimeter precision throughout the supported coordinate range.

## Consequences

The bounded world state makes validation and replication straightforward for small groups. Larger worlds will need per-region persistence and replication. Inactive regions do not run continuous simulation; their procedural content is regenerated when loaded.
