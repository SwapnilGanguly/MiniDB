#ifndef SLOTTED_PAGE_H
#define SLOTTED_PAGE_H

#include <stdint.h>
#include "common.h"

/* Size of the slotted page header */
#define PAGE_HEADER_SIZE 8

/* Size of each slot directory entry */
#define SLOT_SIZE 4

/*
 * Represents a slot in the slot directory.
 */
typedef struct {
    uint16_t offset;
    uint16_t length;
} Slot;

/*
 * Represents a slotted page.
 */
typedef struct {
    unsigned char data[MINIDB_PAGE_SIZE];
} SlottedPage;

/*
 * Initializes an empty slotted page.
 */
void slotted_page_init(SlottedPage *page);

uint16_t slotted_page_get_num_slots(const SlottedPage *page);

uint16_t slotted_page_get_free_space_start(const SlottedPage *page);

uint16_t slotted_page_get_free_space_end(const SlottedPage *page);

void slotted_page_set_header(
    SlottedPage *page,
    uint16_t num_slots,
    uint16_t free_space_start,
    uint16_t free_space_end
);

/*
 * Reads a slot entry.
 */
int slotted_page_get_slot(
    const SlottedPage *page,
    uint16_t slot_id,
    Slot *slot
);

/*
 * Writes a slot entry.
 */
int slotted_page_set_slot(
    SlottedPage *page,
    uint16_t slot_id,
    const Slot *slot
);

/*
 * Inserts a record into the slotted page.
 * Returns the assigned slot ID, or -1 on failure.
 */
int slotted_page_insert(
    SlottedPage *page,
    const unsigned char *record,
    uint16_t record_length
);

/*
 * Retrieves a record using its slot ID.
 * Returns 0 on success, or -1 on failure.
 */
int slotted_page_get_record(
    const SlottedPage *page,
    uint16_t slot_id,
    unsigned char *buffer,
    uint16_t buffer_capacity,
    uint16_t *record_length
);

/*
 * Deletes a record using its slot ID.
 * Returns 0 on success, or -1 on failure.
 */
int slotted_page_delete(
    SlottedPage *page,
    uint16_t slot_id
);

int slotted_page_compact(SlottedPage *page);

int slotted_page_validate(const SlottedPage *page);

/* Free bytes available after compaction, or -1 if the page is corrupt. */
int slotted_page_total_free_space(const SlottedPage *page);

/*
 * Replaces a record in place, keeping its slot ID.
 * Returns 0 on success, 1 if it does not fit, -1 on error.
 */
int slotted_page_update(
    SlottedPage *page,
    uint16_t slot_id,
    const unsigned char *record,
    uint16_t record_length
);

#endif
