/* For open() and close(). */
#define _DEFAULT_SOURCE

#include "recovery.h"

#include "disk.h"
#include "wal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* IDs of committed transactions, in log order and thus ascending. */
typedef struct {
    uint64_t *ids;
    size_t count;
    size_t capacity;
} CommittedList;

static int add_committed(CommittedList *list, uint64_t id) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 64 : list->capacity * 2;
        uint64_t *ids = realloc(list->ids, capacity * sizeof(*ids));

        if (ids == NULL) {
            return -1;
        }

        list->ids = ids;
        list->capacity = capacity;
    }

    list->ids[list->count++] = id;

    return 0;
}

static int replay(
    int database_fd,
    int wal_fd,
    CommittedList *committed,
    RecoveryResult *result
) {
    WalRecord record;
    uint64_t offset = WAL_HEADER_SIZE;
    uint64_t lsn = 0;

    /* Analysis. */
    while (wal_read_record(wal_fd, &offset, lsn, &record) == 0) {
        lsn = record.lsn;

        if (record.type == WAL_COMMIT &&
            add_committed(committed, record.transaction_id) != 0) {
            return -1;
        }
    }

    uint64_t end = offset;
    size_t next = 0;

    offset = WAL_HEADER_SIZE;
    lsn = 0;

    /* Redo and undo. */
    while (offset < end) {
        if (wal_read_record(wal_fd, &offset, lsn, &record) != 0) {
            return -1;
        }

        lsn = record.lsn;

        while (next < committed->count &&
               committed->ids[next] < record.transaction_id) {
            next++;
        }

        int is_committed = next < committed->count &&
                           committed->ids[next] == record.transaction_id;

        if (record.type == WAL_BEGIN) {
            if (is_committed) {
                result->committed++;
            } else {
                result->undone++;
            }
        }

        WalRecordType wanted =
            is_committed ? WAL_PAGE_AFTER : WAL_PAGE_BEFORE;

        if (record.type == wanted &&
            disk_write(
                database_fd,
                (uint64_t)record.page_id * MINIDB_PAGE_SIZE,
                record.page, MINIDB_PAGE_SIZE) != 0) {
            return -1;
        }
    }

    /* The log may be erased only once the database file is durable. */
    if (disk_sync(database_fd) != 0 ||
        disk_truncate(wal_fd, 0) != 0 ||
        disk_sync(wal_fd) != 0) {
        return -1;
    }

    return 0;
}

int recovery_run(
    int database_fd,
    const char *database_filename,
    uint64_t database_id,
    RecoveryResult *result
) {
    result->committed = 0;
    result->undone = 0;

    char *filename = wal_filename(database_filename);

    if (filename == NULL) {
        return -1;
    }

    int wal_fd = open(filename, O_RDWR | O_CLOEXEC);
    int open_error = errno;

    free(filename);

    if (wal_fd < 0) {
        if (open_error == ENOENT) {
            return 0;
        }

        fprintf(stderr, "Could not open the write-ahead log\n");
        return -1;
    }

    uint64_t size;
    uint64_t wal_database_id;
    int status = disk_file_size(wal_fd, &size);

    /*
     * The header is durable before the first record is written. A log
     * with nothing after the header therefore needs no recovery, even
     * if the header itself is damaged.
     */
    if (status == 0 && size > WAL_HEADER_SIZE) {
        status = wal_read_header(wal_fd, &wal_database_id);

        if (status != 0) {
            fprintf(stderr, "The write-ahead log is damaged\n");
            status = -1;
        } else if (wal_database_id != database_id) {
            fprintf(stderr, "The write-ahead log belongs to a "
                            "different database\n");
            status = -1;
        } else {
            CommittedList committed = {0};

            status = replay(database_fd, wal_fd, &committed, result);
            free(committed.ids);

            if (status != 0) {
                fprintf(stderr, "Crash recovery failed\n");
            }
        }
    }

    close(wal_fd);

    return status;
}
