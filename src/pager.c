#include "pager.h"
#include "common.h"

#include <stdint.h>
#include <limits.h>
#include <string.h>

/*
 * Free pages form a linked list: the magic marks the page as free and
 * the following four bytes hold the next free page ID (0 = end).
 */
#define FREE_PAGE_MAGIC "FREEPAGE"
#define FREE_PAGE_MAGIC_SIZE 8
#define FREE_PAGE_NEXT_OFFSET 8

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

/*
 * Reads a specific page from the database file.
 */
int pager_read_page(Pager *pager,
                    uint32_t page_id,
                    unsigned char *buffer) {

    if (pager == NULL || pager->file == NULL || buffer == NULL) {
        return -1;
    }

    /*
     * Verify that the requested page exists.
     */
    if (page_id >= pager->page_count) {
        fprintf(stderr, "Invalid page ID: %u\n", page_id);
        return -1;
    }

    /*
     * Calculate the page's position in the file.
     */
    uint64_t offset = (uint64_t)page_id * MINIDB_PAGE_SIZE;

    if (offset > LONG_MAX) {
        return -1;
    }

    /*
     * Move the file pointer to the requested page.
     */
    if (fseek(pager->file, (long)offset, SEEK_SET) != 0) {
        perror("Page seek failed");
        return -1;
    }

    /*
     * Read exactly one page.
     */
    if (fread(buffer, 1, MINIDB_PAGE_SIZE, pager->file)
        != MINIDB_PAGE_SIZE) {

        perror("Page read failed");
        return -1;
    }

    return 0;
}

/*
 * Writes a specific page to the database file.
 */
int pager_write_page(Pager *pager,
                     uint32_t page_id,
                     const unsigned char *buffer) {

    if (pager == NULL || pager->file == NULL || buffer == NULL) {
        return -1;
    }

    /*
     * Verify that the requested page exists.
     */
    if (page_id >= pager->page_count) {
        fprintf(stderr, "Invalid page ID: %u\n", page_id);
        return -1;
    }

    uint64_t offset = (uint64_t)page_id * MINIDB_PAGE_SIZE;

    if (offset > LONG_MAX) {
        return -1;
    }

    /*
     * Move to the beginning of the requested page.
     */
    if (fseek(pager->file, (long)offset, SEEK_SET) != 0) {
        perror("Page seek failed");
        return -1;
    }

    /*
     * Write exactly one page.
     */
    if (fwrite(buffer, 1, MINIDB_PAGE_SIZE, pager->file)
        != MINIDB_PAGE_SIZE) {

        perror("Page write failed");
        return -1;
    }

    if (fflush(pager->file) != 0) {
        perror("Page flush failed");
        return -1;
    }

    return 0;
}

/*
 * Stores the head of the free list in the database header.
 */
static int set_free_list_head(Pager *pager, uint32_t page_id) {
    unsigned char header[MINIDB_PAGE_SIZE];

    if (pager_read_page(pager, 0, header) != 0) {
        return -1;
    }

    write_uint32(header + HEADER_FREE_LIST_PAGE_ID_OFFSET, page_id);

    if (pager_write_page(pager, 0, header) != 0) {
        return -1;
    }

    pager->free_list_page_id = page_id;

    return 0;
}

/*
 * Returns a page to the free list.
 */
int pager_free_page(Pager *pager, uint32_t page_id) {
    if (pager == NULL || pager->file == NULL ||
        page_id == 0 || page_id >= pager->page_count) {
        return -1;
    }

    unsigned char page[MINIDB_PAGE_SIZE] = {0};

    memcpy(page, FREE_PAGE_MAGIC, FREE_PAGE_MAGIC_SIZE);
    write_uint32(page + FREE_PAGE_NEXT_OFFSET, pager->free_list_page_id);

    if (pager_write_page(pager, page_id, page) != 0) {
        return -1;
    }

    return set_free_list_head(pager, page_id);
}

/*
 * Takes the first page off the free list and clears it.
 */
static int reuse_free_page(Pager *pager, uint32_t *page_id) {
    uint32_t reused_page_id = pager->free_list_page_id;
    unsigned char page[MINIDB_PAGE_SIZE];

    if (pager_read_page(pager, reused_page_id, page) != 0) {
        return -1;
    }

    uint32_t next_page_id = read_uint32(page + FREE_PAGE_NEXT_OFFSET);

    if (memcmp(page, FREE_PAGE_MAGIC, FREE_PAGE_MAGIC_SIZE) != 0 ||
        next_page_id >= pager->page_count) {
        fprintf(stderr, "Free page list is corrupt.\n");
        return -1;
    }

    if (set_free_list_head(pager, next_page_id) != 0) {
        return -1;
    }

    memset(page, 0, sizeof(page));

    if (pager_write_page(pager, reused_page_id, page) != 0) {
        return -1;
    }

    *page_id = reused_page_id;

    return 0;
}

/*
 * Allocates a page, reusing a free page when one is available.
 */
int pager_allocate_page(Pager *pager, uint32_t *page_id) {

    if (pager == NULL || pager->file == NULL || page_id == NULL) {
        return -1;
    }

    if (pager->free_list_page_id != 0) {
        return reuse_free_page(pager, page_id);
    }

    /*
     * Determine the ID of the next available page.
     */
    uint32_t new_page_id = pager->page_count;

    /*
     * Calculate the expected end position of the file.
     */
    uint64_t offset = (uint64_t)new_page_id * MINIDB_PAGE_SIZE;

    if (offset > LONG_MAX) {
        fprintf(stderr, "Database file is too large.\n");
        return -1;
    }

    /*
     * Move to the end of the database file.
     */
    if (fseek(pager->file, 0, SEEK_END) != 0) {
        perror("Failed to seek to end of database");
        return -1;
    }

    long file_size = ftell(pager->file);

    if (file_size < 0 || (uint64_t)file_size != offset) {
        fprintf(stderr, "Database file size is inconsistent.\n");
        return -1;
    }

    /*
     * Initialize the newly allocated page with zeros.
     */
    unsigned char new_page[MINIDB_PAGE_SIZE] = {0};

    if (fwrite(new_page, 1, MINIDB_PAGE_SIZE, pager->file)
        != MINIDB_PAGE_SIZE) {

        perror("Failed to allocate new page");
        return -1;
    }

    if (fflush(pager->file) != 0) {
        perror("Failed to flush new page");
        return -1;
    }

    /*
     * Update the page count in the database header.
     *
     * Page count is stored at byte offset 16.
     * It uses a 4-byte little-endian integer.
     */
    uint32_t updated_page_count = new_page_id + 1;

    unsigned char count_buffer[4];

    write_uint32(count_buffer, updated_page_count);

    if (fseek(pager->file, HEADER_PAGE_COUNT_OFFSET, SEEK_SET) != 0) {
        perror("Failed to update database header");
        return -1;
    }

    if (fwrite(count_buffer, 1, 4, pager->file) != 4) {
        perror("Failed to write updated page count");
        return -1;
    }

    if (fflush(pager->file) != 0) {
        perror("Failed to flush database header");
        return -1;
    }

    /*
     * Update in-memory metadata only after successful writes.
     */
    pager->page_count = updated_page_count;

    *page_id = new_page_id;

    return 0;
}
