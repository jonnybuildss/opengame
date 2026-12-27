# Architecture overview

OpenGame is a modular C17 application. Public interfaces are in `include/og/`; implementations are grouped by subsystem under `src/`.

| Subsystem | Responsibility |
| --- | --- |
| `core`, `memory` | Checked serialization, compression, tracked allocations, arenas |
| `platform` | Windows, Linux, and macOS windows, input, audio, files, sockets, threads, timing, randomness, and HTTP |
| `world`, `procedural` | Seeded terrain, regions, procedural objects, persistent modifications |
| `physics`, `entities` | Character movement, collision, ray casting, data-oriented entities |
| `rendering`, `audio`, `input`, `ui` | Software 3D rendering, streaming, audio mixing, settings, native interface |
| `security`, `identity` | Cryptographic identities, signatures, encrypted identity backups |
| `persistence` | Checkpoints, journals, recovery, import and export |
| `networking`, `distributed` | Encrypted multiplayer, shared simulation sessions, regional authority, worker tasks |
| `updates` | Signed release discovery, downloading, installation, rollback |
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
| Inventory and transfers | Global coordinator |
| Membership, roles, bans, access rules | World owner or authorized administrator, committed by the coordinator |
| Official software releases | Offline release-signing key pinned into the build |

See [distributed simulation](distributed.md) for replication, elections, and partitions.

## Compatibility

Network messages, world states, save containers, assets, and release manifests carry explicit versions. Peers negotiate a mutually supported protocol version and reject incompatible content versions. The save reader accepts the previous world encoding and writes the current version. Unknown newer save versions are rejected.

Data assets and compatible configuration can be reloaded during play. Executable updates are installed into a separate version directory and take effect after restart.

## Memory ownership

The caller generally owns objects returned by creation functions and releases them with the corresponding destroy, close, or free function. A session owns its persistence handle. Most game state is accessed only by the main thread; worker threads exchange bounded tasks through synchronized queues.

## Technical risks and current limits

- The initial implementation supports up to 32 members and 8,192 world modifications per world. Every connected player receives world modifications, while movement updates are limited by distance.
- Networking currently uses IPv4. Direct connections across restrictive NATs may require a community relay.
- A coordinator is trusted by participants. The system does not provide Byzantine fault tolerance.
- Software rendering uses the CPU and is intended for stylized graphics at moderate resolutions.
- The project has not undergone an independent security audit.
- Vehicles as controllable gameplay, NPCs, expanded social systems, payments, and large-scale optimization are reserved for community milestones 6–8.

## Decisions

- [0001: Portable C17](../decisions/0001-native-c17.md)
- [0002: Software rendering](../decisions/0002-software-rendering.md)
- [0003: World representation](../decisions/0003-world-representation.md)
- [0004: Public-domain dedication](../decisions/0004-public-domain.md)
