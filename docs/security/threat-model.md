# Security threat model

## Assets

The system protects player identity keys, world contents, inventories,
ownership, access rules, and the integrity of official updates.

## Adversaries

An adversary may modify a game client, send malformed or replayed packets,
return incorrect computation results, disconnect deliberately, flood a node
with traffic, or modify saved files.

## Protections

| Threat | Protection |
| --- | --- |
| Eavesdropping and packet modification | Ephemeral X25519 key exchange, Ed25519 authentication, and XChaCha20-Poly1305 encryption |
| Replay | Per-packet counters and a sliding replay window |
| Unauthorized joining | Pinned host keys, access modes, invitation tokens, bans |
| Reflected handshake traffic | Address-verification cookies and rate limits |
| Excessive resource use | Bounded messages, queues, caches, worker counts, and bandwidth |
| Taking over a running world | Authenticated statements of all players decide between two coordinators; the owner's game never accepts losing the ownership |
| Invalid gameplay | Coordinator validation of permissions, reach, movement, collisions, and inventories |
| Working out the luck in the economy beforehand | The host adds new random numbers to every action and every day |
| Incorrect distributed results | Redundant computation and local recomputation |
| Corrupted saves | Checksums, journal chains, and backup checkpoints |
| Malicious updates | Hash verification; the updater must verify official signed manifests |
| Devices at home that pose as the router | Only the router's address counts, requests go only back to it, and its text cannot add anything to a request |

## Trust assumptions

Players trust the current coordinator to apply world rules. A malicious
coordinator can alter world state or inventories. Regional validation and
replicated history detect some errors, but neither provides Byzantine consensus.

In quorum mode, a majority of eligible members must remain available. Quorums
reduce the chance of conflicting coordinators; they do not prevent colluding
players from cheating.

Private, friends-only, and invite-only worlds are not announced on the LAN.
Every admitted player can nevertheless copy the world data sent to them.

## Identity and bans

Game identities are independent Ed25519 keys. A player can back up an identity
with an encrypted backup. There is no central recovery service: losing both the
identity and its backups loses that identity.

A ban applies to one public key. A banned player can create another identity.
Restricting access with invitations or friends lists limits this possibility.

## Storage

Local save checksums detect corruption but do not encrypt saves. Use operating
system protections for save directories. Replicated data can be lost if all
replicas fail or if a coordinator fails before replication completes.

## Remaining risks

- Signed release manifests are public and can be replayed by a modified
  client. They identify a claimed release and do not prove runtime integrity,
  so every remote client is treated as potentially modified.

- A direct numeric address without a pinned key trusts the first responding host.
- A malicious coordinator can disclose private-world data.
- While a world has no running coordinator, any member with a role of at least Member
  can win or delay the election and then alter the world, except for its ownership.
- An owner who returns, or who is alone and inactive, joins the version of a member
  who claims to have gone on. A modified game can use that to replace the world. The
  owner's previous version remains next to the save.
- Members who outnumber the other players decide which version goes on.
- Redundant verification can accept an incorrect result if independent workers
  collude, unless a local audit detects it.
- Network denial of service remains possible.
- The relay forwards traffic for any registered endpoint and therefore depends
  on its own rate and bandwidth limits.
- A host whose router opened the port can be reached by anyone on the internet who
  finds it. Only a public world admits strangers this way; the other access modes
  still require an invitation, a friend entry, or an administrative role.
- An invitation contains the host's internet address, which reveals the provider
  and the approximate location. It should be sent only to people the host trusts.
- Members of a world know each other's internet addresses, because everybody must be
  able to find the others if the host disappears.
- NAT-PMP and UPnP have no passwords. Any device at home can change the router's
  entries, with or without the game. It can cut the connection this way, but not
  take the host's place, because joining players check the pinned key.
