#ifndef PAGER_H
#define PAGER_H

#include <stdio.h>
#include <stdint.h>

/*
 * Represents the storage interface for a database.
 */
typedef struct {
    FILE *file;
    uint32_t page_count;

    /* First page of the free-page list, or 0 when the list is empty. */
    uint32_t free_list_page_id;
} Pager;

/*
 * Reads a page from the database file.
 */
int pager_read_page(Pager *pager,
                    uint32_t page_id,
                    unsigned char *buffer);

/*
 * Writes a page to the database file.
 */
int pager_write_page(Pager *pager,
                     uint32_t page_id,
                     const unsigned char *buffer);

/*
 * Allocates a zero-filled page. Pages released with pager_free_page()
 * are reused before the database file is extended.
 */
int pager_allocate_page(Pager *pager, uint32_t *page_id);

/*
 * Returns a page to the free list so that it can be reused.
 * The caller must not keep any reference to the page.
 */
int pager_free_page(Pager *pager, uint32_t page_id);

#endif
