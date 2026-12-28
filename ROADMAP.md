# Roadmap

| Milestone | Scope | Responsibility |
| --- | --- | --- |
| 0 | Architecture, platform boundaries, threat model, authority and compatibility decisions | Initial development |
| 1 | Native game, procedural terrain, first-person movement, streaming, saves, menus, diagnostics | Initial development |
| 2 | Authenticated multiplayer, movement and edit replication, invitations, reconnection | Initial development |
| 3 | Bounded distributed procedural generation and verification | Initial development |
| 4 | Replicated persistence, regional authority, host migration | Initial development |
| 5 | Signed updates, background downloads, rollback, asset hot-reloading, network separation, cross-version compatibility, and coordinated upgrades | Initial development |
| 6 | Vehicles, buildings, NPCs and social systems implemented for the city; further expansion and community worlds | Implemented foundation; further community work |
| 7 | Optional noncustodial wallet integration on test networks | Community |
| 8 | Large-scale testing, optimization, security review, hardware compatibility | Community |

See [docs/architecture/README.md](docs/architecture/README.md) for the current implementation status and known limits.

## Future compatibility and distribution work

- Publish signed official releases with a pinned release key so official multiplayer uses the signed network.
- Design a migration path for rotating the release signing key without splitting existing worlds.
- Resume relayed multiplayer connections automatically after a restart.
- Add new content versions behind the existing content negotiation as gameplay expands.
- Evaluate stronger anti-cheat measures that do not require a central authority.

## Future rendering work

The initial renderer is a single software backend. Future work may add a GPU backend behind the rendering boundary, occlusion culling, GPU instancing, shader caching, and scalable shadows. Add another backend only when measurements justify it.

## Future optional payments

Payments are not implemented. Any future payment module must remain separate from core gameplay and use noncustodial wallets. Evaluate Solana and the XRP Ledger as external networks. A payment-provider interface should cover address validation, external wallet connection, transaction construction, explicit approval, submission, status monitoring, confirmations, fee estimation, duplicate prevention, and network selection.

The game must never request or store a wallet seed phrase. Wallet signing must be isolated from simulation and untrusted multiplayer data. Before approval, show the recipient, amount, network, estimated fees, and irreversible consequences. Never send funds automatically. Use test networks during development. Mainnet payments require separate approval and a security review. The base game must remain fully playable without a wallet or blockchain service.
