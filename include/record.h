#ifndef RECORD_H
#define RECORD_H

#include <stddef.h>
#include <stdint.h>

#include "catalog.h"
#include "parser.h"
#include "slotted_page.h"

/*
 * On-disk record format (all integers are little-endian):
 *
 *   u16  number of values
 *   then, for each column in schema order:
 *     u8   value type (COLUMN_TYPE_INTEGER or COLUMN_TYPE_TEXT)
 *     INTEGER:  8 bytes, two's complement
 *     TEXT:     u16 length, followed by that many bytes (no terminator)
 */

/* Largest record that fits in an otherwise empty slotted page. */
#define RECORD_MAX_SIZE (MINIDB_PAGE_SIZE - PAGE_HEADER_SIZE - SLOT_SIZE)

/*
 * Encode one row. The values must already match the schema.
 *
 * Returns:
 *  0  -> Success
 *  1  -> The record is larger than `capacity`
 * -1  -> Invalid input
 */
int record_serialize(
    const TableSchema *schema,
    const SQLValue *values,
    unsigned char *buffer,
    size_t capacity,
    uint16_t *record_length
);

/*
 * Decode one row into `values`, which must have room for
 * schema->column_count entries. Returns 0 on success and -1 if the
 * record is corrupt or does not match the schema.
 */
int record_deserialize(
    const TableSchema *schema,
    const unsigned char *buffer,
    uint16_t record_length,
    SQLValue *values
);

#endif
