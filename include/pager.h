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
 * Allocates a new page in the database file.
 */
int pager_allocate_page(Pager *pager, uint32_t *page_id);

#endif