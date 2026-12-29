# Update manager

The update manager checks for signed releases, downloads them in a background
thread, and installs each release into a separate directory. GitHub Releases,
mirrors, and peers are untrusted sources: every release must carry a valid
Ed25519 signature from the trusted release key.

## Managed installation layout

```text
<install>/
  active                         atomic record of current, previous, and highest versions
  update.lock                    operating-system lock shared by updater processes
  versions/
    <version>-<16 hex chars>/
      manifest.ogm               signed release manifest
      keep                       present if a player has opened this version directly
      files/
        opengame.exe             or opengame on Linux and macOS
        assets/...
        shaders/...
        config/...
        data/...
  staging/
    manifest.ogm                 signed manifest of the pending release
    files/...                    partially or completely downloaded files
  cache/
    check                        cached signed manifest and retry information
```

The directory suffix is the first 16 hexadecimal characters of the BLAKE2b-256
hash of the signed manifest. `active` is replaced with a single atomic write and
stores the current and previous directory identifiers, their full manifest
hashes, and the highest version ever installed.

The game resolves the active release with `og_update_active_release()` or
`og_update_active_executable()`. The former returns the payload directory,
executable, `assets`, `shaders`, and `config` directories, plus compatibility
and migration metadata. Both fail unless every program file is present with the
size that the manifest states. The updater itself never launches release files. The
client does so when the game is opened; see
[updates and managed launching](client.md#updates-and-managed-launching).

Keep player saves, identities, and user settings in the separate platform data
directory. Files under `config/` are release defaults.

## Trust and manifest format

Build official binaries with the release public key:

```sh
cmake -S . -B build -DOG_UPDATE_PUBLIC_KEY=<64-hex-character-public-key>
```

The key also becomes part of the network identity. Public desktop downloads set
`OG_DESKTOP_UPDATE_PUBLIC_KEY` instead, which verifies updates and leaves the
network unsigned, so they can still play with builds that lack the key.
`og_update_trusted_key()` returns whichever of the two is compiled in.

When `OG_UPDATE_PUBLIC_KEY` is set, a different runtime key is rejected. If that
option is empty, the key supplied in `OgUpdateConfig` when creating the updater
is pinned for that updater's lifetime. If neither provides a key, the updater
is disabled. Reconfiguration can disable updates but cannot substitute another
key. `og_update_active_executable()` uses the trusted key; use
`og_update_active_release()` to resolve an installation with a runtime key.

A signed manifest consists of a binary payload followed by a 64-byte Ed25519
signature. The signature uses `og_sign()` with domain
`opengame-release-manifest-v1`, which separates release signatures from other
protocol signatures. The updater verifies the signature before decoding any
metadata.

Integers are little-endian. Strings are a 16-bit byte length followed by bytes.
The payload contains:

| Field | Encoding |
| --- | --- |
| Magic | 8 bytes, `OGREL001` |
| Format | 16-bit, 1 or 2 |
| Hash algorithm | 8-bit, 1 = BLAKE2b-256 |
| Chunk size | 32-bit, 65536 |
| Version, platform, executable | strings |
| Protocol minimum and maximum | two 16-bit values |
| Upgrade protocol minimum and maximum | two 16-bit values |
| Content version | 32-bit |
| Save read minimum, save read maximum, save write version | three 32-bit values |
| Migration | 8-bit: 0 = none, 1 = back up saves before migration |
| Security update | 8-bit: 0 or 1 |
| Expiration | 64-bit Unix time; 0 = no expiration |
| Total payload size | 64-bit |
| File count | 16-bit |

Each file entry contains its relative path, an 8-bit kind (runtime, asset,
configuration, or gameplay data), a 64-bit size, a 32-byte file hash, a 32-bit
chunk count, and one 32-byte hash per chunk. A release is limited to 32 files
and 128 MiB in total; a manifest is limited to 256 KiB.

Format 2 appends the network name and four 32-bit values after the file
entries: security level, minimum accepted security level, oldest supported
content version, and oldest writable save version. Format 1 manifests remain
readable and are treated as `opengame` releases at security level 1.

BLAKE2b-256 and Ed25519 come from the existing Monocypher dependency, so the
updater adds no third-party library.

Paths must be relative and use forward slashes. Only ASCII letters, digits,
`.`, `_`, and `-` are accepted. Traversal components, absolute paths, Windows
device names, trailing dots, case-insensitive duplicates, and conflicts between
files and directories are rejected. The updater also refuses symbolic links and
Windows reparse points within the managed directories it accesses. Files with
executable or script extensions cannot be classified as hot-reloadable data.

## Compatibility

A new release must match the current platform and be able to read the save
version written by the installed release. If it writes a different save
version, the signed manifest must declare `OG_MIGRATION_BACKUP`. Before launching
such a release, the game must back up existing saves; the new release performs
the migration itself.

The candidate's upgrade protocol range must overlap the installed release's
protocol range. By default, the release tool sets the upgrade range to the
protocols supported by the new release. A maintainer can use
`--upgrade-protocol` to authorize a transition to a different protocol. A copy
that rejects a release stays on its version, so public releases accept every
earlier protocol and always declare `OG_MIGRATION_BACKUP`.

Rollback requires the previous release to read a save version the current
release can write, to meet the current minimum security level, and to have
overlapping protocol compatibility. The client backs up and converts saves
before switching. If a save cannot be converted, rollback is refused.

### What older copies rely on

The copy that a player downloaded stays their launcher: it looks for updates and
starts the newest installed version for as long as the player keeps it. It can
no longer be changed, so every new version must keep:

- the names of the release downloads and the manifest format, including its
  limits of 32 files and 128 MiB per release;
- the layout of the managed installation and the format of `active`;
- the `--managed-child` option, which older copies use to start newer versions;
- the names and meaning of the update settings in `settings.cfg`. Older copies
  skip settings that they do not know, so new ones can be added freely.

## Discovery, caching, and scheduling

The default source is:

```text
https://api.github.com/repos/jonnybuildss/opengame/releases/latest
```

From 0.3.0 onward the game requests the last 65,535 bytes of the matching
download (`opengame.exe`, `OpenGame-macos.zip` or `OpenGame-linux.zip`). The
release tag must match the signed version. If the API fails the game tries
the configured mirror, then the same download under
`https://github.com/jonnybuildss/opengame/releases/latest/download/`.
When the size is unknown or a server ignores ranges, the game reads the
response with a bounded rolling buffer.

`og-release bundle` appends an index to the Windows executable or puts it
in the comment of a ZIP containing stored files. It reads back each index
and verifies the bytes of every file against its signed hash before writing
the download. The last 12 bytes are four hex digits encoding the little-endian
16-bit index length in bytes, followed by `OGPKG001`. The preceding index
is hex encoded, with a one-byte count and one or two records. Each record
has a 32-bit manifest length, the signed manifest and a 32-bit byte offset
for each file in manifest order. A single Mac ZIP has both architectures.
The packager fails if the index cannot fit in a ZIP comment.

Offsets are untrusted hints, just like mirror URLs. The game reads ranges
directly, validates each chunk and the complete staged files, and obtains
all paths, file sizes and permissions from the verified manifest. No archive
reader runs in the game. The cache also saves the range offsets so a partial
download can resume after a restart. The installation format is unchanged.

The 0.2.1 launcher requires a separate `opengame-<platform>.manifest` and
content files on the latest release. Keep these assets available even when
the release page links directly to the three player downloads. Newer clients
can also read the separate manifests as a fallback.

`source_url` can also be a direct URL ending in `.manifest` or a base URL.
`mirror_url` is a base URL or a direct manifest URL. A mirror serves the same
flat set of files as a GitHub release:

```text
opengame-<platform>.manifest
og-<64-hex-file-hash>.bin
```

Each nonempty file is stored under the hash of its contents, which deduplicates
identical files across a release. Empty files are created locally.

HTTPS is required except for HTTP on loopback addresses, which permits local
testing and development mirrors.

The first `og_update_poll()` starts a check when `automatic` is enabled.
Subsequent polls check approximately every `poll_seconds` (3600 by default),
with ±10% random variation. `og_update_check(u, false)` reuses a cached manifest
while it is younger than one polling interval; `og_update_check(u, true)`
bypasses the cache and retry backoff. The game can issue a manual check before
connecting to an incompatible multiplayer session.

Failed checks use exponential backoff starting at 60 seconds, capped at the
polling interval or 60 seconds, whichever is larger. Backoff is persisted in
the cache. Cached manifests are verified again whenever they are read.

Checks and downloads return immediately after starting a worker.
`og_update_busy()` reports whether an operation is still running. Installation
and rollback are synchronous and fail if another operation is running.
Destroying the updater cancels and joins its worker. A request on a dead
connection can delay that for up to two minutes, so the client ends its process
instead if the worker does not stop within half a second. Everything the updater
stores is verified before use, so this is safe.

## Download and recovery

For each file, the updater first checks previously staged chunks, then reuses
unchanged files and matching chunks from the current and previous releases.
Remaining chunks are requested from peers, if a peer callback is registered,
and finally downloaded over HTTP. Contiguous missing chunks are fetched in one
range request. Every received chunk is checked against the signed manifest,
and each completed file is checked against its full hash.

Completed chunks remain in `staging/` after interruption, cancellation, or
process exit. Recreating the updater restores a valid pending candidate.
An incomplete chunk is downloaded again from the beginning of that chunk.

Bandwidth limits are in KiB/s. Defaults are 2048 KiB/s download and 128 KiB/s
upload. Zero means unlimited. Download throttling can be cancelled and responds
to configuration changes.

## Installation, restart, and rollback

Installation verifies the staged manifest, version, compatibility, and all
files again. It then moves the staging directory into `versions/` and atomically
switches `active`. If a step fails before that switch, the previous active
release remains selected.

No installed release file is overwritten. If runtime code or compatibility
metadata changes, `restart_required` is set and remains set for the current
updater instance. If only assets, configuration, or compatible gameplay data
change, the game can load those files from the new active directory at a safe
point during gameplay.

Cleanup retains the current release, the previous release, two further recent
releases for automatic version selection, and releases used during the current
updater instance, including the directory containing the running executable.
It also retains any release that a player has opened directly, because a Dock or
taskbar shortcut may point to it.

Normal updates must be newer than both the installed version and the highest
version previously installed. An unmanaged installation uses `OG_VERSION` as
its baseline. `og_update_rollback()` is an explicit user action that switches
to the retained previous release. It does not reduce the highest recorded
version, so automatic checks will not reinstall the release that was rolled
back. Only a still newer release is offered afterward.

If `active`, the manifest of the active release, or one of its program files is
damaged or missing, the updater treats the installation as unmanaged. The copy that
was opened runs, and the next check downloads the newest release again and replaces
what was damaged. This also forgets the highest recorded version, so a release that
was rolled back can return.

## Optional peer sharing

Sharing is disabled by default. When enabled,
`og_update_get_chunk()` serves only chunks listed in the verified manifest of
the active release and rechecks each chunk before returning it. An upload token
bucket limits sharing; requests exceeding the available budget return false.
Disabling sharing takes effect for subsequent requests. The updater does not
open a listening socket itself; the multiplayer layer transports chunks through
`OgUpdatePeers`.

## Release tool

```sh
og-release keygen /secure/opengame-release.key /secure/opengame-release.pub

og-release create --source ./payload --out ./dist --version 1.0.0 \
  --key /secure/opengame-release.key

og-release verify --manifest ./dist/opengame-linux-x86_64.manifest \
  --key /secure/opengame-release.pub --dist ./dist

og-release init --install /path/to/install --source ./payload \
  --manifest ./dist/opengame-linux-x86_64.manifest \
  --key /secure/opengame-release.pub
```

The private key is stored in the existing binary identity format with private
file permissions. The tool refuses to overwrite existing keys or create a
private key inside a Git working tree. Store the private key separately from
the repository and back it up securely.

Omitting `--key` from `create` writes an unsigned manifest, which can be signed
later on an offline machine:

```sh
og-release sign --manifest ./dist/opengame-linux-x86_64.manifest \
  --key /secure/opengame-release.key
```

`create` accepts `--platform`, `--executable`, `--protocol min:max`,
`--upgrade-protocol min:max`, `--content version`,
`--save read-min:read-max:write`, `--migration none|backup`,
`--expires unix-seconds`, `--security`, `--network name`,
`--security-level level:min`, `--content-min version`, and
`--save-write-min version`. Files under `assets/` and `shaders/`
are assets, files under `config/` are configuration, files under `data/` are
gameplay data, and all other files are runtime files.

`attach` appends a signed manifest to a standalone executable, and `policy`
signs a security policy:

```sh
og-release attach --executable ./payload/opengame \
  --manifest ./dist/opengame-linux-x86_64.manifest \
  --key /secure/opengame-release.pub --out ./opengame-standalone

og-release policy --key /secure/opengame-release.key --sequence 1 \
  --min-security 2 --out ./security-policy.ogp
```

Pushing a `v*` tag runs the release workflow. It calls `tools/create-updates.sh`
to create signed manifests from the same files that players download, and
publishes both together. See
[publish a desktop release](../BUILDING.md#publish-a-desktop-release).

A fork can publish manually by uploading every file in the distribution directory
to a GitHub release tagged `v<version>` or `<version>`.

## Limitations

- The updater does not perform live replacement of runtime code. Save
  conversion for rollback is handled by the client; see
  [networks, compatibility, and upgrades](compatibility.md).
- Peer discovery and transport are provided by the multiplayer integration.
- The platform HTTP interface does not expose response headers, so the updater
  cannot inspect `Content-Range`; cryptographic hashes detect incorrect data.
- Cancellation of a blocked network request depends on the platform HTTP
  timeout if no data arrives.
- A local attacker who can modify the installation can still damage files.
  The checks reduce accidental and path-based attacks but do not eliminate
  races against another process running as the same user.
- Without a manifest expiration time, an attacker controlling distribution can
  withhold newer releases. Set `--expires` to limit this exposure.
- There is no automatic release-key rotation. Changing the pinned key requires
  distributing a build through a separately trusted process.
- Cleanup preserves releases used by the current process, but another running
  process may still use an older release.
- Durability depends on the operating system, filesystem, and storage device.
