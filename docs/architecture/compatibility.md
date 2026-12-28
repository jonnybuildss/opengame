# Networks, compatibility, and upgrades

`include/og/compat.h` defines network identity, release compatibility, security
policy, installed-release selection, world bindings, and restart tickets.
`src/networking/compat.c` applies these rules to multiplayer sessions, and
`src/gameplay/compat_client.c` connects them to the game client.

## Network identity

A network identifier is the BLAKE2b-256 hash of a domain label, the network
name, and the release signing public key. The official network uses the name
`opengame` and the key compiled in with `OG_UPDATE_PUBLIC_KEY`.

- A build without a release key uses a separate development network. It can
  play with other development builds but cannot enter a signed network.
- An independent fork sets `OG_NETWORK_NAME`, its own `OG_UPDATE_PUBLIC_KEY`,
  and optionally `OG_UPDATE_URL`. A fork that reuses the name `opengame` with a
  different key still receives a different identifier.
- Forks use a separate LAN discovery port and a separate default data
  directory. Discovery announcements include the network identifier, and
  announcements from other networks are ignored.
- Forks never fall back to the official update source.
- Each saved world records its network and content version in `og-network`.
  A world bound to another network is not opened or hosted.

## Release verification

Signed networks require every peer to present a release manifest signed by the
network's release key. The Hello packet carries the network identifier and the
peer's claimed release metadata. After the encrypted connection is established,
both sides exchange their manifests. No session message is sent or processed
until that exchange succeeds.

A peer is rejected when:

- its network identifier differs;
- its manifest is missing, has an invalid signature, belongs to another
  network, or has expired;
- the metadata it advertised differs from its signed manifest;
- the protocol or content ranges do not overlap;
- its security level is below the minimum required by either release or by the
  current security policy;
- its release has been revoked.

The local client also checks that its own executable on disk matches its
manifest. The manifest is read from the managed installation, from a trailer
appended by `og-release attach`, or from `release.ogm` beside the executable.
If this check fails on a signed network, single-player still works and
multiplayer is disabled.

A signed manifest shows that a peer possesses a genuine release manifest. It
does not prove which code that peer is running, because manifests are public
and can be replayed by a modified client. Every remote client is therefore
treated as potentially modified. The coordinator continues to validate
movement, actions, permissions, and world changes, and clients validate the
world state they receive.

## Security policy

The release key can sign a security policy containing a sequence number, a
minimum security level, a minimum protocol version, and up to 32 revoked
release hashes. Peers exchange policies when connecting and forward newer
policies to other connected peers. Older sequence numbers are ignored. When a
new policy excludes a connected peer, that connection is closed. The client
stores the newest policy in `security-policy.ogp` and also reads a copy placed
beside the executable.

## Cross-version play

| Version | Meaning |
| --- | --- |
| Protocol 2 | Legacy city protocol, accepted only on the unsigned development network |
| Protocol 3 | Network identity and release verification |
| Protocol 4 | Security policy forwarding and coordinated upgrades |

Each connection negotiates the highest protocol both peers support. Players on
different release versions can share a world whenever their protocol and
content ranges overlap and both meet the security minimum. Features introduced
in a newer protocol are used only on connections that negotiated that protocol.

Each world has one content version. A joining peer must support that version.
This build supports content version 2; the negotiation and storage paths accept
a range so later releases can add content versions.

## Saves

World encoding versions 1 through 4 are readable. The default written format
remains version 3, and network snapshots always use version 3 so that older
peers can read them. Version 4 appends tagged extension records. Unknown
optional records are preserved. Unknown required records, unsupported content
versions, and newer encodings are treated as future formats and are never
overwritten or replaced by an older backup.

Before a legacy save is migrated, its files are copied to
`backup-pre-migration`. If that backup cannot be written, the original files
are left unchanged.

## Updates

- Updates are checked and downloaded in the background. When automatic
  downloads are enabled, asset-only updates are installed and applied
  immediately. Runtime updates are installed automatically at the main menu or
  when marked as security updates, and otherwise the next time the game is opened.
- Managed assets are checked against their signed manifest before being
  hot-reloaded. A new managed release is hot-reloaded only when its runtime
  files are unchanged and its content is supported. Invalid assets leave the
  previous asset in place.
- Up to four installed releases are retained, plus any that a player has opened
  directly. In signed networks, if a host or a save is
  incompatible with the running release, the client selects the newest verified
  installed release that is compatible and restarts into it.
- Restarting from a multiplayer world saves progress and writes a short-lived
  resume ticket. A host hands coordination to another eligible player and then
  rejoins that player after restarting.
- For a coordinated upgrade, the host proposes a target version and each peer
  reports whether it has that release. Ready peers restart one at a time, and
  the host restarts last after handing off coordination. Peers that decline
  keep playing on their current compatible version.
- Before rolling back, the client converts saves that the previous release
  cannot read into a format it can read, after copying them to
  `backup-pre-rollback`. The converted save keeps the latest world progress.
  Rollback is refused if any save cannot be converted or if the previous
  release is below the minimum security level.

## Limitations

- Signed manifests do not attest runtime integrity. A modified client can
  present a genuine manifest. Protection against cheating relies on
  coordinator validation and on the trust players place in their coordinator.
- The local executable check detects accidental mismatches and tampering of the
  file on disk. It cannot protect against a user who modifies the running
  process.
- Network separation prevents accidental mixing of worlds. Anyone can build a
  client that claims any network identifier.
- Revocation reaches players only through peers or a policy file. An isolated
  player keeps the last policy it received.
- The release key is pinned at build time. Replacing it creates a new network
  identifier, and existing worlds would need an explicit migration.
- Builds produced without `OG_UPDATE_PUBLIC_KEY`, including the default CI
  builds and the public desktop downloads, run on the development network. The
  key in `OG_DESKTOP_UPDATE_PUBLIC_KEY` signs updates but not peers.
- The appended manifest trailer is unsuitable for executables that carry an
  operating-system code signature, such as signed macOS applications. Use
  `release.ogm` or a managed installation for those.
- Legacy protocol 2 peers cannot discover newer hosts through LAN discovery,
  although they can still connect by invitation or address on the development
  network.
- Automatic version selection can only choose among releases already installed
  on the computer. The incompatibility reply sent during the handshake carries
  only the host's protocol and content versions.
- Converting a version 4 save to version 3 drops optional extension records.
  Those records remain in the backup copy.
- Rollback conversion handles each world separately. If a later world fails to
  convert, earlier worlds stay converted to the compatible format, and their
  backups remain available.
- Resume tickets expire after five minutes. Rejoining depends on the recorded
  host address remaining reachable. Relayed connections are not resumed
  automatically.
- Coordinated upgrades are voluntary. A peer that does not return within 45
  seconds is skipped, and the upgrade continues.
- Runtime code cannot be replaced while the game is running.
