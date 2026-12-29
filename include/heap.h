#ifndef HEAP_H
#define HEAP_H

#include <stdint.h>

#include "btree.h"
#include "database.h"

/*
 * A table's records live in slotted pages ("heap pages"). The heap
 * directory is a linked list of pages that records every heap page of
 * the table together with its free space, so that space released by
 * DELETE and UPDATE is found again by later inserts.
 *
 * Directory page layout (little-endian):
 *   0   8 bytes  magic "HEAPDIR1"
 *   8   u32      number of entries
 *   12  u32      next directory page ID (0 = end)
 *   16  entries: u32 heap page ID, u16 free bytes
 *
 * The first directory page ID is stored in the table's schema page.
 * Heap functions therefore identify a table by its schema page ID.
 *
 * All functions return 0 on success and -1 on error.
 */

#define HEAP_DIRECTORY_MAGIC "HEAPDIR1"
#define HEAP_DIRECTORY_MAGIC_SIZE 8
#define HEAP_DIRECTORY_HEADER_SIZE 16
#define HEAP_DIRECTORY_ENTRY_SIZE 6
#define HEAP_DIRECTORY_MAX_ENTRIES 680

int heap_insert(
    Database *db,
    uint32_t schema_page_id,
    const unsigned char *record,
    uint16_t record_length,
    RecordLocation *location
);

int heap_read(
    Database *db,
    RecordLocation location,
    unsigned char *buffer,
    uint16_t capacity,
    uint16_t *record_length
);

/*
 * Replace a record. The record keeps its location if it still fits in
 * its page; otherwise it moves and `location` is updated.
 */
int heap_update(
    Database *db,
    uint32_t schema_page_id,
    RecordLocation *location,
    const unsigned char *record,
    uint16_t record_length
);

int heap_delete(
    Database *db,
    uint32_t schema_page_id,
    RecordLocation location
);

#endif
