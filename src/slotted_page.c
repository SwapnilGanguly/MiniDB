#include "slotted_page.h"
#include <stdio.h>
#include <string.h>

/*
 * Initializes an empty slotted page.
 */
void slotted_page_init(SlottedPage *page) {

    if (page == NULL) {
        return;
    }

    /* Clear the entire page */
    memset(page->data, 0, MINIDB_PAGE_SIZE);

    /* Initialize page header */

    /* Number of slots = 0 */
    page->data[0] = 0;
    page->data[1] = 0;

    /* Free space starts immediately after the header */
    page->data[2] = PAGE_HEADER_SIZE;
    page->data[3] = 0;

    /* Free space ends at the end of the page */
    page->data[4] = 0;
    page->data[5] = 0x10;  /* 4096 in little-endian */

    /* Reserved bytes = 0 */
    page->data[6] = 0;
    page->data[7] = 0;
}

/*
 * Reads a 16-bit little-endian value from the page.
 */
static uint16_t read_uint16(const unsigned char *data) {

    return (uint16_t)data[0] |
           ((uint16_t)data[1] << 8);
}

/*
 * Writes a 16-bit value in little-endian format.
 */
static void write_uint16(unsigned char *data, uint16_t value) {

    data[0] = (unsigned char)(value & 0xFF);
    data[1] = (unsigned char)(value >> 8);
}

/*
 * Returns the number of slots.
 */
uint16_t slotted_page_get_num_slots(const SlottedPage *page) {

    if (page == NULL) {
        return 0;
    }

    return read_uint16(&page->data[0]);
}

/*
 * Returns the beginning of free space.
 */
uint16_t slotted_page_get_free_space_start(const SlottedPage *page) {

    if (page == NULL) {
        return 0;
    }

    return read_uint16(&page->data[2]);
}

/*
 * Returns the end of free space.
 */
uint16_t slotted_page_get_free_space_end(const SlottedPage *page) {

    if (page == NULL) {
        return 0;
    }

    return read_uint16(&page->data[4]);
}

/*
 * Updates the page header.
 */
void slotted_page_set_header(
    SlottedPage *page,
    uint16_t num_slots,
    uint16_t free_space_start,
    uint16_t free_space_end
) {

    if (page == NULL) {
        return;
    }

    write_uint16(&page->data[0], num_slots);
    write_uint16(&page->data[2], free_space_start);
    write_uint16(&page->data[4], free_space_end);
}

/*
 * Reads a slot entry from the slot directory.
 */
int slotted_page_get_slot(
    const SlottedPage *page,
    uint16_t slot_id,
    Slot *slot
) {

    if (page == NULL || slot == NULL) {
        return -1;
    }

    uint16_t num_slots = slotted_page_get_num_slots(page);

    if (slot_id >= num_slots) {
        return -1;
    }

    /* Calculate the slot's position */
    uint16_t slot_offset =
        PAGE_HEADER_SIZE + (slot_id * SLOT_SIZE);

    /* Read offset and length */
    slot->offset = read_uint16(&page->data[slot_offset]);

    slot->length = read_uint16(&page->data[slot_offset + 2]);

    return 0;
}


/*
 * Writes a slot entry into the slot directory.
 */
int slotted_page_set_slot(
    SlottedPage *page,
    uint16_t slot_id,
    const Slot *slot
) {

    if (page == NULL || slot == NULL) {
        return -1;
    }

    uint16_t num_slots = slotted_page_get_num_slots(page);

    if (slot_id >= num_slots) {
        return -1;
    }

    /* Calculate the slot's position */
    uint16_t slot_offset =
        PAGE_HEADER_SIZE + (slot_id * SLOT_SIZE);

    /* Write offset and length */
    write_uint16(&page->data[slot_offset], slot->offset);

    write_uint16(&page->data[slot_offset + 2], slot->length);

    return 0;
}

/*
 * Inserts a record into the slotted page.
 * Returns the assigned slot ID, or -1 on failure.
 */
int slotted_page_insert(
    SlottedPage *page,
    const unsigned char *record,
    uint16_t record_length
) {

    /* Validate input */
    if (page == NULL || record == NULL || record_length == 0) {
        return -1;
    }

    /* Read current page metadata */
    uint16_t num_slots = slotted_page_get_num_slots(page);

    uint16_t free_start =
        slotted_page_get_free_space_start(page);

    uint16_t free_end =
        slotted_page_get_free_space_end(page);

    /* Check whether the page metadata is valid */
    if (free_start < PAGE_HEADER_SIZE ||
        free_end > MINIDB_PAGE_SIZE ||
        free_start > free_end) {
        return -1;
    }

    /*
     * Calculate the space required:
     * Record length + one new slot entry.
     */
    uint32_t required_space = (uint32_t)record_length + SLOT_SIZE;

    uint32_t available_space = free_end - free_start;

    if (required_space > available_space) {
        printf("Not enough space in the page.\n");
        return -1;
    }

    /* Calculate where the record will be stored */
    uint16_t new_record_offset = free_end - record_length;

    /* Copy record into the page */
    memcpy(
        &page->data[new_record_offset],
        record,
        record_length
    );

    /* Create a new slot entry */
    Slot new_slot;

    new_slot.offset = new_record_offset;
    new_slot.length = record_length;

    /* Store the slot in the directory */
    uint16_t slot_id = num_slots;

    uint16_t slot_offset =
        PAGE_HEADER_SIZE + (slot_id * SLOT_SIZE);

    write_uint16(&page->data[slot_offset], new_slot.offset);

    write_uint16(&page->data[slot_offset + 2], new_slot.length);

    /* Update page header */
    slotted_page_set_header(
        page,
        num_slots + 1,
        free_start + SLOT_SIZE,
        new_record_offset
    );

    printf("Record inserted successfully. Slot ID: %u\n", slot_id);

    return slot_id;
}

int slotted_page_get_record(
    const SlottedPage *page,
    uint16_t slot_id,
    unsigned char *buffer,
    uint16_t buffer_capacity,
    uint16_t *record_length
) {
    /* Validate input pointers */
    if (page == NULL || buffer == NULL || record_length == NULL) {
        return -1;
    }

    /* Retrieve the slot metadata */
    Slot slot;

    if (slotted_page_get_slot(page, slot_id, &slot) != 0) {
        return -1;
    }

    /* Validate the record boundaries */
    uint32_t record_end = (uint32_t)slot.offset + slot.length;

    if (slot.length == 0 ||
        slot.offset < slotted_page_get_free_space_end(page) ||
        record_end > MINIDB_PAGE_SIZE) {
        return -1;
    }

    /* Ensure the destination buffer is large enough */
    if (buffer_capacity < slot.length) {
        return -1;
    }

    /* Copy the record into the caller's buffer */
    memcpy(buffer, &page->data[slot.offset], slot.length);

    *record_length = slot.length;

    return 0;
}