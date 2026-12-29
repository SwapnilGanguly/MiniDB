#include "slotted_page.h"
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
 * Reuses deleted slots whenever possible.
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

    /* Validate page metadata */
    if (free_start < PAGE_HEADER_SIZE ||
        free_end > MINIDB_PAGE_SIZE ||
        free_start > free_end ||
        free_start != PAGE_HEADER_SIZE + num_slots * SLOT_SIZE) {
        return -1;
    }

    /*
     * STEP 1:
     * Search for a deleted slot.
     */
    int reusable_slot_id = -1;

    for (uint16_t i = 0; i < num_slots; i++) {

        Slot slot;

        if (slotted_page_get_slot(page, i, &slot) != 0) {
            return -1;
        }

        if (slot.length == 0) {
            reusable_slot_id = i;
            break;
        }
    }

    /*
     * STEP 2:
     * Calculate required space.
     */
    uint32_t required_space = record_length;

    if (reusable_slot_id == -1) {
        required_space += SLOT_SIZE;
    }

    uint32_t available_space = free_end - free_start;

    if (required_space > available_space) {
        return -1;
    }

    /*
     * STEP 3:
     * Calculate record position.
     */
    uint16_t new_record_offset = free_end - record_length;

    /*
     * STEP 4:
     * Copy record into the page.
     */
    memcpy(
        &page->data[new_record_offset],
        record,
        record_length
    );

    /*
     * STEP 5:
     * Create slot metadata.
     */
    Slot new_slot;

    new_slot.offset = new_record_offset;
    new_slot.length = record_length;

    uint16_t slot_id;

    if (reusable_slot_id != -1) {

        /*
         * CASE 1:
         * Reuse an existing deleted slot.
         */
        slot_id = (uint16_t)reusable_slot_id;

        if (slotted_page_set_slot(
                page,
                slot_id,
                &new_slot
            ) != 0) {
            return -1;
        }

        /*
         * Slot count and directory boundary
         * remain unchanged.
         */
        slotted_page_set_header(
            page,
            num_slots,
            free_start,
            new_record_offset
        );

    } else {

        /*
         * CASE 2:
         * Allocate a completely new slot.
         */
        slot_id = num_slots;

        uint16_t slot_offset =
            PAGE_HEADER_SIZE + slot_id * SLOT_SIZE;

        /*
         * IMPORTANT:
         * Write directly into the next directory position.
         *
         * slotted_page_set_slot() only updates
         * existing slots, so it cannot be used here.
         */
        write_uint16(
            &page->data[slot_offset],
            new_slot.offset
        );

        write_uint16(
            &page->data[slot_offset + 2],
            new_slot.length
        );

        /*
         * Increase slot count and directory boundary.
         */
        slotted_page_set_header(
            page,
            num_slots + 1,
            free_start + SLOT_SIZE,
            new_record_offset
        );
    }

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

/*
 * Deletes a record using its slot ID.
 */
int slotted_page_delete(
    SlottedPage *page,
    uint16_t slot_id
) {

    /* Validate input */
    if (page == NULL) {
        return -1;
    }

    /* Retrieve the slot metadata */
    Slot slot;

    if (slotted_page_get_slot(page, slot_id, &slot) != 0) {
        return -1;
    }

    /* Check whether the slot is already deleted */
    if (slot.length == 0) {
        return -1;
    }

    /*
     * Mark the slot as deleted.
     * We use length = 0 as the deletion marker.
     */
    slot.offset = 0;
    slot.length = 0;

    /* Update the slot directory */
    if (slotted_page_set_slot(page, slot_id, &slot) != 0) {
        return -1;
    }

    return 0;
}

int slotted_page_compact(SlottedPage *page) {
    if (page == NULL) {
        return -1;
    }

    uint16_t num_slots = slotted_page_get_num_slots(page);
    uint16_t free_start = slotted_page_get_free_space_start(page);
    uint16_t old_free_end = slotted_page_get_free_space_end(page);

    // Validate the page boundaries and slot directory.
    if (free_start < PAGE_HEADER_SIZE ||
        free_start > old_free_end ||
        old_free_end > MINIDB_PAGE_SIZE ||
        free_start != PAGE_HEADER_SIZE + num_slots * SLOT_SIZE) {
        return -1;
    }

    // Calculate the total space occupied by active records.
    uint32_t total_record_bytes = 0;

    for (uint16_t i = 0; i < num_slots; i++) {
        Slot slot;

        if (slotted_page_get_slot(page, i, &slot) != 0) {
            return -1;
        }

        // A zero-length record represents a deleted slot.
        if (slot.length == 0) {
            continue;
        }

        // Validate the record's location.
        if (slot.offset < old_free_end ||
            (uint32_t)slot.offset + slot.length > MINIDB_PAGE_SIZE) {
            return -1;
        }

        total_record_bytes += slot.length;
    }

    // Ensure all active records can fit in the page.
    if (total_record_bytes >
        (uint32_t)(MINIDB_PAGE_SIZE - free_start)) {
        return -1;
    }

    // Preserve the original page to avoid overwriting records
    // that have not yet been moved.
    unsigned char original[MINIDB_PAGE_SIZE];
    memcpy(original, page->data, MINIDB_PAGE_SIZE);

    uint16_t new_free_end = MINIDB_PAGE_SIZE;

    // Move all active records toward the end of the page.
    for (uint16_t i = 0; i < num_slots; i++) {
        Slot slot;

        if (slotted_page_get_slot(page, i, &slot) != 0) {
            return -1;
        }

        // Skip deleted records.
        if (slot.length == 0) {
            continue;
        }

        new_free_end -= slot.length;

        // Copy the record from the original page.
        memcpy(
            &page->data[new_free_end],
            &original[slot.offset],
            slot.length
        );

        // Update the slot with its new offset.
        slot.offset = new_free_end;

        if (slotted_page_set_slot(page, i, &slot) != 0) {
            return -1;
        }
    }

    // Update page metadata.
    // The number of slots and slot directory size remain unchanged.
    slotted_page_set_header(
        page,
        num_slots,
        free_start,
        new_free_end
    );

    return 0;
}

/*
 * Returns the number of bytes a page can offer once it is compacted.
 *
 * Deleted records leave holes in the record area, so this can be larger
 * than the contiguous gap between the slot directory and the records.
 */
int slotted_page_total_free_space(const SlottedPage *page) {
    if (page == NULL) {
        return -1;
    }

    uint16_t num_slots = slotted_page_get_num_slots(page);
    int32_t free_space =
        (int32_t)MINIDB_PAGE_SIZE - PAGE_HEADER_SIZE -
        (int32_t)num_slots * SLOT_SIZE;

    if (free_space < 0) {
        return -1;
    }

    for (uint16_t i = 0; i < num_slots; i++) {
        Slot slot;

        if (slotted_page_get_slot(page, i, &slot) != 0) {
            return -1;
        }

        free_space -= slot.length;
    }

    return free_space < 0 ? -1 : (int)free_space;
}

/*
 * Replaces a record while keeping its slot ID, so index entries that
 * refer to the slot remain correct.
 *
 * Returns:
 *  0  -> Record replaced
 *  1  -> The new record does not fit; the page is unchanged
 * -1  -> Invalid input or corrupt page
 */
int slotted_page_update(
    SlottedPage *page,
    uint16_t slot_id,
    const unsigned char *record,
    uint16_t record_length
) {
    Slot slot;

    if (page == NULL || record == NULL || record_length == 0 ||
        slotted_page_get_slot(page, slot_id, &slot) != 0 ||
        slot.length == 0) {
        return -1;
    }

    int free_space = slotted_page_total_free_space(page);

    if (free_space < 0) {
        return -1;
    }

    if (record_length > free_space + slot.length) {
        return 1;
    }

    /* Work on a copy so that a failure cannot damage the page. */
    SlottedPage updated = *page;
    Slot empty = { .offset = 0, .length = 0 };

    if (slotted_page_set_slot(&updated, slot_id, &empty) != 0 ||
        slotted_page_compact(&updated) != 0) {
        return -1;
    }

    uint16_t new_offset = (uint16_t)(
        slotted_page_get_free_space_end(&updated) - record_length
    );

    memcpy(&updated.data[new_offset], record, record_length);

    slot.offset = new_offset;
    slot.length = record_length;

    if (slotted_page_set_slot(&updated, slot_id, &slot) != 0) {
        return -1;
    }

    slotted_page_set_header(
        &updated,
        slotted_page_get_num_slots(&updated),
        slotted_page_get_free_space_start(&updated),
        new_offset
    );

    *page = updated;

    return 0;
}

/*
 * Validates the structure and contents of a slotted page.
 *
 * Returns:
 *  0  -> Page is valid
 * -1  -> Page is corrupted or invalid
 */
int slotted_page_validate(const SlottedPage *page) {

    // Step 1: Check whether the page pointer is valid.
    if (page == NULL) {
        return -1;
    }

    // Step 2: Read page metadata.
    uint16_t num_slots =
        slotted_page_get_num_slots(page);

    uint16_t free_start =
        slotted_page_get_free_space_start(page);

    uint16_t free_end =
        slotted_page_get_free_space_end(page);

    // Step 3: Validate free-space boundaries.
    if (free_start < PAGE_HEADER_SIZE ||
        free_start > free_end ||
        free_end > MINIDB_PAGE_SIZE) {
        return -1;
    }

    // Step 4: Validate slot directory size.
    uint32_t expected_free_start =
        PAGE_HEADER_SIZE + (uint32_t)num_slots * SLOT_SIZE;

    if (free_start != expected_free_start) {
        return -1;
    }

    // Step 5: Validate individual slots and records.
    for (uint16_t i = 0; i < num_slots; i++) {

        Slot current;

        if (slotted_page_get_slot(page, i, &current) != 0) {
            return -1;
        }

        // Deleted slots must have both offset and length zero.
        if (current.length == 0) {

            if (current.offset != 0) {
                return -1;
            }

            continue;
        }

        // Step 6: Validate active record boundaries.
        uint32_t record_start = current.offset;
        uint32_t record_end =
            record_start + current.length;

        if (record_start < free_end ||
            record_end > MINIDB_PAGE_SIZE) {
            return -1;
        }

        // Step 7: Check for overlapping records.
        for (uint16_t j = i + 1; j < num_slots; j++) {

            Slot other;

            if (slotted_page_get_slot(page, j, &other) != 0) {
                return -1;
            }

            // Ignore deleted slots.
            if (other.length == 0) {
                continue;
            }

            uint32_t other_start = other.offset;
            uint32_t other_end =
                other_start + other.length;

            // Two intervals overlap if:
            // start1 < end2 AND start2 < end1
            if (record_start < other_end &&
                other_start < record_end) {
                return -1;
            }
        }
    }

    return 0;
}
