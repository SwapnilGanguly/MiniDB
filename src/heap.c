#include "heap.h"

#include "catalog.h"
#include "slotted_page.h"

#include <string.h>

#define DIRECTORY_COUNT_OFFSET 8
#define DIRECTORY_NEXT_OFFSET 12
#define DIRECTORY_ENTRY_FREE_OFFSET 4

static void write_uint16(unsigned char *buffer, uint16_t value) {
    buffer[0] = (unsigned char)value;
    buffer[1] = (unsigned char)(value >> 8);
}

static uint16_t read_uint16(const unsigned char *buffer) {
    return (uint16_t)(buffer[0] | ((uint16_t)buffer[1] << 8));
}

static void write_uint32(unsigned char *buffer, uint32_t value) {
    buffer[0] = (unsigned char)value;
    buffer[1] = (unsigned char)(value >> 8);
    buffer[2] = (unsigned char)(value >> 16);
    buffer[3] = (unsigned char)(value >> 24);
}

static uint32_t read_uint32(const unsigned char *buffer) {
    return (uint32_t)buffer[0]
         | ((uint32_t)buffer[1] << 8)
         | ((uint32_t)buffer[2] << 16)
         | ((uint32_t)buffer[3] << 24);
}

static unsigned char *directory_entry(unsigned char *page, uint32_t index) {
    return page + HEAP_DIRECTORY_HEADER_SIZE +
           (size_t)index * HEAP_DIRECTORY_ENTRY_SIZE;
}

static int read_directory_page(
    Database *db,
    uint32_t page_id,
    unsigned char *page
) {
    if (pager_read_page(&db->pager, page_id, page) != 0 ||
        memcmp(page, HEAP_DIRECTORY_MAGIC,
               HEAP_DIRECTORY_MAGIC_SIZE) != 0 ||
        read_uint32(page + DIRECTORY_COUNT_OFFSET) >
            HEAP_DIRECTORY_MAX_ENTRIES) {
        return -1;
    }

    return 0;
}

static int create_directory_page(Database *db, uint32_t *page_id) {
    unsigned char page[MINIDB_PAGE_SIZE] = {0};

    memcpy(page, HEAP_DIRECTORY_MAGIC, HEAP_DIRECTORY_MAGIC_SIZE);

    if (pager_allocate_page(&db->pager, page_id) != 0) {
        return -1;
    }

    return pager_write_page(&db->pager, *page_id, page);
}

/*
 * Write a heap page and record its free space in the directory entry.
 */
static int write_heap_page(
    Database *db,
    uint32_t page_id,
    const SlottedPage *page,
    uint32_t directory_page_id,
    unsigned char *directory,
    uint32_t entry_index
) {
    int free_space = slotted_page_total_free_space(page);

    if (free_space < 0 ||
        pager_write_page(&db->pager, page_id, page->data) != 0) {
        return -1;
    }

    write_uint16(
        directory_entry(directory, entry_index) +
            DIRECTORY_ENTRY_FREE_OFFSET,
        (uint16_t)free_space
    );

    return pager_write_page(&db->pager, directory_page_id, directory);
}

/*
 * Find the directory entry that describes a heap page. Finding it also
 * proves that the page belongs to this table.
 */
static int find_directory_entry(
    Database *db,
    uint32_t schema_page_id,
    uint32_t heap_page_id,
    uint32_t *directory_page_id,
    unsigned char *directory,
    uint32_t *entry_index
) {
    uint32_t page_id;

    if (catalog_get_heap_directory(db, schema_page_id, &page_id) != 0) {
        return -1;
    }

    /* A chain longer than the file is a cycle in a damaged file. */
    uint32_t visited = 0;

    while (page_id != 0) {
        if (visited++ >= db->pager.page_count ||
            read_directory_page(db, page_id, directory) != 0) {
            return -1;
        }

        uint32_t count = read_uint32(directory + DIRECTORY_COUNT_OFFSET);

        for (uint32_t i = 0; i < count; i++) {
            if (read_uint32(directory_entry(directory, i)) ==
                heap_page_id) {
                *directory_page_id = page_id;
                *entry_index = i;
                return 0;
            }
        }

        page_id = read_uint32(directory + DIRECTORY_NEXT_OFFSET);
    }

    return -1;
}

int heap_insert(
    Database *db,
    uint32_t schema_page_id,
    const unsigned char *record,
    uint16_t record_length,
    RecordLocation *location
) {
    if (db == NULL || record == NULL || location == NULL ||
        record_length == 0) {
        return -1;
    }

    /* A new slot may be needed as well as the record itself. */
    uint32_t required = (uint32_t)record_length + SLOT_SIZE;

    if (required > MINIDB_PAGE_SIZE - PAGE_HEADER_SIZE) {
        return -1;
    }

    uint32_t directory_page_id;

    if (catalog_get_heap_directory(
            db, schema_page_id, &directory_page_id) != 0) {
        return -1;
    }

    /* The first insert into a table creates its directory. */
    if (directory_page_id == 0) {
        if (create_directory_page(db, &directory_page_id) != 0 ||
            catalog_set_heap_directory(
                db, schema_page_id, directory_page_id) != 0) {
            return -1;
        }
    }

    unsigned char directory[MINIDB_PAGE_SIZE];
    SlottedPage page;
    uint32_t visited = 0;

    while (1) {
        if (visited++ >= db->pager.page_count ||
            read_directory_page(db, directory_page_id, directory) != 0) {
            return -1;
        }

        uint32_t count = read_uint32(directory + DIRECTORY_COUNT_OFFSET);

        for (uint32_t i = 0; i < count; i++) {
            unsigned char *entry = directory_entry(directory, i);

            if (read_uint16(entry + DIRECTORY_ENTRY_FREE_OFFSET) <
                required) {
                continue;
            }

            uint32_t page_id = read_uint32(entry);

            if (pager_read_page(&db->pager, page_id, page.data) != 0) {
                return -1;
            }

            int slot_id = slotted_page_insert(&page, record, record_length);

            /* The free space may be fragmented. */
            if (slot_id < 0) {
                if (slotted_page_compact(&page) != 0) {
                    return -1;
                }

                slot_id = slotted_page_insert(&page, record, record_length);
            }

            if (slot_id < 0) {
                return -1;
            }

            location->page_id = page_id;
            location->slot_id = (uint16_t)slot_id;

            return write_heap_page(
                db, page_id, &page, directory_page_id, directory, i
            );
        }

        uint32_t next_page_id =
            read_uint32(directory + DIRECTORY_NEXT_OFFSET);

        if (next_page_id != 0) {
            directory_page_id = next_page_id;
            continue;
        }

        if (count < HEAP_DIRECTORY_MAX_ENTRIES) {
            break;
        }

        /* The last directory page is full: extend the chain. */
        if (create_directory_page(db, &next_page_id) != 0) {
            return -1;
        }

        write_uint32(directory + DIRECTORY_NEXT_OFFSET, next_page_id);

        if (pager_write_page(
                &db->pager, directory_page_id, directory) != 0) {
            return -1;
        }

        directory_page_id = next_page_id;
    }

    /* No existing page has room: add a heap page. */
    uint32_t page_id;

    if (pager_allocate_page(&db->pager, &page_id) != 0) {
        return -1;
    }

    slotted_page_init(&page);

    int slot_id = slotted_page_insert(&page, record, record_length);

    if (slot_id < 0) {
        return -1;
    }

    uint32_t count = read_uint32(directory + DIRECTORY_COUNT_OFFSET);

    write_uint32(directory_entry(directory, count), page_id);
    write_uint32(directory + DIRECTORY_COUNT_OFFSET, count + 1);

    location->page_id = page_id;
    location->slot_id = (uint16_t)slot_id;

    return write_heap_page(
        db, page_id, &page, directory_page_id, directory, count
    );
}

int heap_read(
    Database *db,
    RecordLocation location,
    unsigned char *buffer,
    uint16_t capacity,
    uint16_t *record_length
) {
    if (db == NULL || location.page_id == 0) {
        return -1;
    }

    const unsigned char *data =
        pager_pin_page(&db->pager, location.page_id);

    if (data == NULL) {
        return -1;
    }

    /* A SlottedPage is nothing but the bytes of its page. */
    int result = slotted_page_get_record(
        (const SlottedPage *)data, location.slot_id,
        buffer, capacity, record_length
    );

    if (pager_unpin_page(&db->pager, location.page_id) != 0) {
        return -1;
    }

    return result;
}

int heap_update(
    Database *db,
    uint32_t schema_page_id,
    RecordLocation *location,
    const unsigned char *record,
    uint16_t record_length
) {
    if (db == NULL || location == NULL) {
        return -1;
    }

    unsigned char directory[MINIDB_PAGE_SIZE];
    uint32_t directory_page_id;
    uint32_t entry_index;
    SlottedPage page;

    if (find_directory_entry(
            db, schema_page_id, location->page_id,
            &directory_page_id, directory, &entry_index) != 0 ||
        pager_read_page(
            &db->pager, location->page_id, page.data) != 0) {
        return -1;
    }

    int result = slotted_page_update(
        &page, location->slot_id, record, record_length
    );

    if (result < 0) {
        return -1;
    }

    if (result == 0) {
        return write_heap_page(
            db, location->page_id, &page,
            directory_page_id, directory, entry_index
        );
    }

    /* The record has outgrown its page. */
    RecordLocation new_location;

    if (heap_insert(
            db, schema_page_id, record, record_length,
            &new_location) != 0 ||
        heap_delete(db, schema_page_id, *location) != 0) {
        return -1;
    }

    *location = new_location;

    return 0;
}

int heap_delete(
    Database *db,
    uint32_t schema_page_id,
    RecordLocation location
) {
    if (db == NULL) {
        return -1;
    }

    unsigned char directory[MINIDB_PAGE_SIZE];
    uint32_t directory_page_id;
    uint32_t entry_index;
    SlottedPage page;

    if (find_directory_entry(
            db, schema_page_id, location.page_id,
            &directory_page_id, directory, &entry_index) != 0 ||
        pager_read_page(&db->pager, location.page_id, page.data) != 0 ||
        slotted_page_delete(&page, location.slot_id) != 0) {
        return -1;
    }

    return write_heap_page(
        db, location.page_id, &page,
        directory_page_id, directory, entry_index
    );
}
