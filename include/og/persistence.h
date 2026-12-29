#ifndef OG_PERSISTENCE_H
#define OG_PERSISTENCE_H
#include "og/world.h"

typedef struct OgPersistence OgPersistence;

typedef struct {
    uint64_t disk_bytes, disk_limit;
    uint64_t journal_records, checkpoints;
    double last_save_ms, last_load_ms;
    bool recovered;
    char status[160];
} OgPersistenceStats;

/* directory is a dedicated directory for one world. */
OgPersistence *og_persistence_create(const char *directory, const OgWorld *world, uint64_t disk_limit);
/* out must be allocated with og_world_alloc. */
OgPersistence *og_persistence_open(const char *directory, OgWorld *out, uint64_t disk_limit);
void og_persistence_close(OgPersistence *p);
/* Append incremental changes to the durable journal. */
bool og_persistence_record(OgPersistence *p, const OgWorld *world);
/* Write a compressed content-addressed checkpoint and compact the journal. */
bool og_persistence_checkpoint(OgPersistence *p, const OgWorld *world);
bool og_persistence_restore_backup(OgPersistence *p, OgWorld *out);
void og_persistence_stats(const OgPersistence *p, OgPersistenceStats *out);
void og_persistence_set_limit(OgPersistence *p, uint64_t disk_limit);

bool og_world_export(const OgWorld *world, const char *path);
bool og_world_import(OgWorld *out, const char *path); /* out allocated */
/* Keep another version of the world next to the save, in a file that
 * og_world_import reads. Old copies are removed as needed. */
bool og_persistence_set_aside(OgPersistence *p, const OgWorld *world);
/* Remove only files belonging to this world's persistence store. */
bool og_persistence_delete(const char *directory);

const char *og_persistence_directory(const OgPersistence *p);
/* Select the checkpoint format written by this store. */
bool og_persistence_set_format(OgPersistence *p, uint16_t format);
/* Inspect the current save format without modifying the store.
 * Returns 0 if unreadable. */
uint16_t og_persistence_format(const char *directory);
/* Rewrite a store in another format, keeping its latest progress. */
bool og_persistence_convert(const char *directory, uint16_t format);
/* Copy the store's files into a backup subdirectory. */
bool og_persistence_backup_files(const char *directory, const char *label);

#endif
