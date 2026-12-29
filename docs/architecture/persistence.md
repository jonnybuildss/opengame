# World persistence

Each world uses a dedicated directory. The persistence layer stores compressed,
content-addressed checkpoints and an append-only journal of incremental changes.
All integers are little-endian. Integrity checks use BLAKE2b-256.

## Files

| File | Contents |
| --- | --- |
| `og-manifest-0`, `og-manifest-1` | Alternating, checksummed manifests. Each names the current checkpoint and journal and the previous backup checkpoint and journal. |
| `og-cp-<hash>.bin` | Checkpoint object. The hash is BLAKE2b-256 of the complete stored object. |
| `og-j-<id>.log` | Journal associated with one checkpoint. |
| `og-damaged.log` | Copy of a damaged journal retained during recovery, if storage space permits. |

A checkpoint contains a container version, compression flag, raw and stored
lengths, the hash of the uncompressed world, and the stored bytes. The existing
LZ compressor is used when it reduces size. Identical checkpoint objects are
stored once.

Each journal record contains a length, a record number, a delta, and a checksum
chained to the preceding record. A delta stores only changed metadata, members,
invitations, regions, and edits.

## Writing

`og_persistence_record` compares the supplied world with the last durable state
and appends one journal record. The record is flushed to stable storage before
the function returns. If nothing changed, nothing is written.

A checkpoint is created automatically after 128 journal records or when the
journal reaches 1 MiB. Creating a checkpoint:

1. Writes the checkpoint object, unless the same object already exists.
2. Creates a new, empty journal.
3. Atomically writes the next manifest to the alternate manifest slot.
4. Removes checkpoint and journal files no longer referenced by that manifest.

The previous checkpoint and its journal remain as a backup. A crash before step 3
leaves the previous manifest active.

## Session saving

The session records every committed world change in the journal. Player movement
is saved at most every five seconds, and the session checkpoints every 60 seconds
when the journal contains records. Closing a session saves outstanding changes.
Ticks themselves do not write the world.

## Recovery

Opening a store selects the newest valid manifest and loads its current state.
If that checkpoint is missing or corrupt, the backup is loaded. If neither
manifest is usable, the store scans remaining checkpoint objects.

A damaged journal is replayed up to the last valid record. Damage to its header
alone loses nothing, because the first record's checksum covers the expected
header. The recovered state is written as a new checkpoint. If possible, the
damaged journal is retained in `og-damaged.log`.

`test_hostile_data` damages one file of a store at a time and expects the store
to open every time.

`og_persistence_restore_backup` restores the previous checkpoint together with
its journal.

## Limits and failures

A disk limit of zero selects the default limit of 256 MiB. The limit includes
temporary space needed for atomic writes. If a write would exceed the limit,
unreferenced files are removed first, followed by versions that were set aside. As
a last resort, the older backup may be removed while retaining the current valid
state. If the write still does not fit,
the operation fails and the previous durable state remains.

## Versions that were set aside

When a player follows another player's version of a world, the session keeps its
own version next to the save with `og_persistence_set_aside`. The file is called
`og-conflict-<time>.ogworld`, and the import in the menu opens it as a new world.

At most eight such files are kept, and they use at most a quarter of the disk
limit. Files older than three days are replaced first. Otherwise the newest one is
replaced, because the first of several conflicts in a row usually replaced the
version that matters. Update backups do not include these files.

## Export, import, and migration

`og_world_export` writes a single compressed, checksummed file.
`og_world_import` validates the entire file and leaves the destination unchanged
if validation fails. Exports contain world membership, inventories, and invitation
hashes, so they should be shared only with trusted recipients.

Version 1 checkpoint, journal, and manifest containers are readable. The world
decoder also reads version 1 world encodings. Opening a legacy store rewrites it
in the current format after copying its files to `backup-pre-migration`. A store
written by a newer manifest, checkpoint, world encoding, or journal version is
rejected without being overwritten. Every version of the manifest, and every
version of the 78-byte journal header, must therefore end with a BLAKE2b-256
checksum: a high version number without a matching checksum counts as damage.

World encoding 4 adds tagged extension records. `og_persistence_convert`
rewrites a store in encoding 3 or 4 while keeping its latest progress.
`og-network` records the world's network and content version.

## Deletion

`og_persistence_delete` removes only files whose names belong to the persistence
store. It leaves unrelated files and the directory itself in place.

## Durability limits

Durability depends on the operating system and storage device honoring flush and
atomic replacement operations. Checksums detect accidental corruption; they do
not authenticate a save against someone who can rewrite the files. The store does
not provide interprocess locking, so only one process should open a world store
at a time.
