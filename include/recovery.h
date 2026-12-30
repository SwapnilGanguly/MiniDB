#ifndef RECOVERY_H
#define RECOVERY_H

#include <stdint.h>

/*
 * Brings a database file into a consistent state after a crash.
 *
 * 1. Analysis: read the log and note which transactions committed.
 * 2. Redo and undo: go through the log again in order. For a committed
 *    transaction, write its after-images. For any other transaction,
 *    write its before-images, because some of its changes may already
 *    have reached the database file.
 * 3. Force the database file to disk, and only then erase the log.
 *
 * Handling both kinds in one pass is correct because transactions never
 * overlap: the last image of a page in the log is its right content.
 *
 * Recovery can be interrupted at any point and simply started again.
 */

typedef struct {
    uint64_t committed; /* Transactions that were redone */
    uint64_t undone;    /* Transactions that were undone */
} RecoveryResult;

/*
 * Must be called with the database file locked and before anything
 * except the header is read from it. Does nothing if there is no log.
 * Returns 0 on success and -1 on error, leaving the log untouched.
 */
int recovery_run(
    int database_fd,
    const char *database_filename,
    uint64_t database_id,
    RecoveryResult *result
);

#endif
