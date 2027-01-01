#ifndef WAL_H
#define WAL_H

#include <stdint.h>

#include "common.h"

/*
 * The write-ahead log (WAL): a file named "<database>-wal" that is
 * written before the database file.
 *
 * File header, 32 bytes (integers are little-endian):
 *   0   8 bytes  magic "MDBWAL01"
 *   8   u32      page size
 *   12  u32      unused
 *   16  u64      ID of the database the log belongs to
 *   24  u32      CRC-32 of bytes 0-23
 *   28  u32      unused
 *
 * Each record has a 32-byte header, followed by a page if it is a
 * WAL_PAGE_BEFORE or WAL_PAGE_AFTER record:
 *   0   u32      CRC-32 of the rest of the record, including the page
 *   4   u8       type, then 3 unused bytes
 *   8   u32      length of the data that follows (0 or the page size)
 *   12  u32      page ID
 *   16  u64      log sequence number (LSN), rising by one per record
 *   24  u64      transaction ID
 *
 * Reading stops at the first record that is incomplete, has a wrong
 * checksum or is out of sequence. Such a record was being written when
 * the program stopped and was therefore never relied upon.
 *
 * Functions return 0 on success and -1 on error, unless noted.
 */

#define WAL_MAGIC "MDBWAL01"
#define WAL_MAGIC_SIZE 8
#define WAL_HEADER_SIZE 32
#define WAL_RECORD_HEADER_SIZE 32

typedef enum {
    WAL_BEGIN = 1,
    WAL_PAGE_BEFORE, /* Page content before the transaction: for undo */
    WAL_PAGE_AFTER,  /* Page content at commit: for redo */
    WAL_COMMIT
} WalRecordType;

typedef struct {
    uint64_t lsn;
    uint64_t transaction_id;
    WalRecordType type;
    uint32_t page_id;
    unsigned char page[MINIDB_PAGE_SIZE]; /* Only for page records */
} WalRecord;

typedef struct Wal Wal;

/*
 * Start an empty log for a database. An existing log file is erased, so
 * recovery must have dealt with it first. Returns NULL on failure.
 */
Wal *wal_open(const char *database_filename, uint64_t database_id);

/* Close the log. A log that is no longer needed can be deleted. */
void wal_close(Wal *wal, int delete_file);

/* `page` is NULL for WAL_BEGIN and WAL_COMMIT. Not durable until synced. */
int wal_append(
    Wal *wal,
    WalRecordType type,
    uint64_t transaction_id,
    uint32_t page_id,
    const unsigned char *page
);

/*
 * Make all records durable. After a failure the state of the file is
 * unknown, so every later call fails as well.
 */
int wal_sync(Wal *wal);

/* Erase all records. The changes must be durable in the database file. */
int wal_reset(Wal *wal);

/* Size of the log file in bytes. */
uint64_t wal_size(const Wal *wal);

/* Name of the log file for a database. The caller frees the result. */
char *wal_filename(const char *database_filename);

/* ------------------------------------------------------------------
 * Reading, used by recovery
 * ------------------------------------------------------------------ */

/* Returns 0 if the header is valid, 1 if it is not, -1 on error. */
int wal_read_header(int fd, uint64_t *database_id);

/*
 * Read the record at *offset and advance *offset past it.
 * `previous_lsn` is 0 for the first record.
 * Returns 0 on success and 1 at the end of the valid records.
 */
int wal_read_record(
    int fd,
    uint64_t *offset,
    uint64_t previous_lsn,
    WalRecord *record
);

#endif
