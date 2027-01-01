#ifndef DISK_H
#define DISK_H

#include <stddef.h>
#include <stdint.h>

/*
 * The only functions that modify the database file and the write-ahead
 * log. Having a single place for this lets tests observe every change,
 * make operations fail, and simulate crashes.
 *
 * All functions return 0 on success and -1 on failure.
 */

/* Write all bytes at the given position. Not durable until synced. */
int disk_write(int fd, uint64_t offset, const void *data, size_t length);

/* Read exactly `length` bytes. Reaching the end of the file is an error. */
int disk_read(int fd, uint64_t offset, void *data, size_t length);

int disk_truncate(int fd, uint64_t length);

/* Force everything written so far onto the storage device. */
int disk_sync(int fd);

/* Make the creation or removal of a file durable. */
int disk_sync_directory_of(const char *filename);

int disk_file_size(int fd, uint64_t *size);

/* ------------------------------------------------------------------
 * Test support
 * ------------------------------------------------------------------ */

typedef enum {
    DISK_WRITE,
    DISK_TRUNCATE, /* `offset` is the new length */
    DISK_SYNC
} DiskOperation;

/*
 * Called before each operation. Returns 0 to perform it, a positive
 * value to skip it but report success, or a negative value to fail.
 */
typedef int (*DiskObserver)(
    void *context,
    DiskOperation operation,
    int fd,
    uint64_t offset,
    const void *data,
    size_t length
);

/* Pass NULL to remove the observer. Not to be called while in use. */
void disk_set_observer(DiskObserver observer, void *context);

/*
 * An observer that skips syncs. It makes tests with many commits fast,
 * at the price of safety against power failures.
 */
int disk_skip_syncs(
    void *context,
    DiskOperation operation,
    int fd,
    uint64_t offset,
    const void *data,
    size_t length
);

#endif
