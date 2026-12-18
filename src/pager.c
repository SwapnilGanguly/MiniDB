#include "pager.h"
#include "common.h"

#include <stdint.h>
#include <limits.h>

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
 * Allocates a new page in the database file.
 */
int pager_allocate_page(Pager *pager, uint32_t *page_id) {

    if (pager == NULL || pager->file == NULL || page_id == NULL) {
        return -1;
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

    count_buffer[0] = (unsigned char)updated_page_count;
    count_buffer[1] = (unsigned char)(updated_page_count >> 8);
    count_buffer[2] = (unsigned char)(updated_page_count >> 16);
    count_buffer[3] = (unsigned char)(updated_page_count >> 24);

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

    printf("Page %u allocated successfully.\n", new_page_id);

    return 0;
}