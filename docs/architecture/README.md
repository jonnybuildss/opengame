# Architecture overview

OpenGame is a modular C17 application. Public interfaces are in `include/og/`; implementations are grouped by subsystem under `src/`.

| Subsystem | Responsibility |
| --- | --- |
| `core`, `memory` | Checked serialization, compression, tracked allocations, arenas |
| `platform` | Windows, Linux, and macOS windows, input, audio, files, sockets, threads, timing, randomness, and HTTP |
| `world`, `procedural` | Seeded terrain, regions, procedural objects, persistent modifications |
| `physics`, `entities` | Character movement, collision, ray casting, data-oriented entities |
| `rendering`, `input`, `ui` | 3D rendering with OpenGL or the processor, streaming, settings, native interface. See [client](client.md) |
| `audio` | Synthesized music, radio stations, engines and city sounds, mixed on a separate thread. See [sound](sound.md) |
| `security`, `identity` | Cryptographic identities, signatures, encrypted identity backups |
| `persistence` | Checkpoints, journals, recovery, import and export |
| `networking`, `distributed` | Encrypted multiplayer, shared simulation sessions, regional authority, worker tasks |
| `updates` | Signed release discovery, downloading, installation, rollback, network identity and compatibility |
| `gameplay` | Application lifecycle and integration |

## Engineering principles

The project prioritizes correctness and security, low resource consumption, low latency, portability, privacy, and decentralization. Memory is tracked and bounded by configurable budgets. The world stores a seed and modifications rather than every generated object. Only nearby chunks are loaded.

## Simulation and authority

Single-player and multiplayer use the same session implementation. The coordinator validates and orders world changes. Player movement is simulated locally at a fixed timestep and checked by the authority.

| State | Authority |
| --- | --- |
| Generated terrain and objects | Deterministic generation from the world seed |
| Local character movement | Local prediction, validated by the coordinator |
| Blocks, terrain edits, collected resources | Regional coordinator validation followed by global coordinator validation |
| Inventory, cash, purchases, deliveries, vehicles and transfers | Global coordinator |
| Membership, roles, bans, access rules | World owner or authorized administrator, committed by the coordinator |
| Official software releases | Offline release-signing key pinned into the build |

See [distributed simulation](distributed.md) for replication, elections, and partitions.

## City simulation

`src/procedural/city.c` derives the city layout from the world seed. Buildings,
street furniture and parking spaces are generated on demand, and collision
geometry is cached per block. Chunk meshes are cached by the streaming system.
Rendering uses an additional palette that does not change the inventory material
format.

The coordinator grants vehicle movement speeds only to players who entered a car
through a validated action. It checks vehicle speed, turning and collisions.
Purchases and deliveries are also validated by the coordinator and stored in the
world state.

## Compatibility

OpenGame supports protocol versions 2 through 4, content version 2 and world
encodings 1 through 4. Saves are written in encoding 3 by default. Legacy
journal deltas remain readable. Players on different compatible releases can
share a world. Network identity, release verification, upgrades and their
limitations are described in [networks, compatibility, and upgrades](compatibility.md).

When a session
opens a world, players inside solid geometry, below the ground or unsupported by
the new terrain are moved to a nearby safe position.

Network messages, world states, save containers, assets, and release manifests carry explicit versions. Peers negotiate a mutually supported protocol version and reject incompatible content versions. The save reader accepts earlier world encodings. Unknown newer save versions are rejected and left untouched.

Data assets and compatible configuration can be reloaded during play. Executable updates are installed into a separate version directory and take effect after restart.

## Memory ownership

The caller generally owns objects returned by creation functions and releases them with the corresponding destroy, close, or free function. A session owns its persistence handle. Most game state is accessed only by the main thread; worker threads exchange bounded tasks through synchronized queues.

## Technical risks and current limits

- The implementation supports up to 32 members and 24,576 world modifications per world. Every connected player receives world modifications, while movement updates are limited by distance.
- Networking currently uses IPv4. Direct connections across restrictive NATs may require a community relay.
- A coordinator is trusted by participants. The system does not provide Byzantine fault tolerance.
- Signed release manifests identify a claimed release and do not prove the integrity of a remote client.
- Without a usable graphics card, the processor draws a simpler picture at moderate resolutions.
- The project has not undergone an independent security audit.
- Payments and large-scale optimization are reserved for community milestones 7–8. The city includes basic vehicles, ambient pedestrians and traffic, and everyday social activities.

## Decisions

- [0001: Portable C17](../decisions/0001-native-c17.md)
- [0002: Software rendering](../decisions/0002-software-rendering.md)
- [0003: World representation](../decisions/0003-world-representation.md)
- [0004: Public-domain dedication](../decisions/0004-public-domain.md)
- [0005: OpenGL next to the software renderer](../decisions/0005-opengl-rendering.md)
