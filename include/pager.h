#ifndef PAGER_H
#define PAGER_H

#include <stdio.h>
#include <stdint.h>

#include "buffer_pool.h"

/*
 * Called with a page's current content just before it is changed.
 * A nonzero return value prevents the change.
 */
typedef int (*PageChangeCallback)(
    void *context,
    uint32_t page_id,
    const unsigned char *data
);

/*
 * Called just before a modified page is written to the database file.
 * A nonzero return value prevents the write.
 */
typedef int (*PageWriteBackCallback)(void *context, uint32_t page_id);

/* What the buffer pool needs to access the file. */
typedef struct {
    int fd;
    PageWriteBackCallback before_write_back; /* May be NULL */
    void *context;
} PageStore;

/*
 * Represents the storage interface for a database.
 *
 * All page access goes through the buffer pool. Changes reach the file
 * when a page is evicted or when pager_flush() is called.
 */
typedef struct {
    FILE *file;
    BufferPool *pool;
    PageStore *store;
    uint32_t page_count;

    /* First page of the free-page list, or 0 when the list is empty. */
    uint32_t free_list_page_id;

    /* Lets the transaction manager save before-images. May be NULL. */
    PageChangeCallback before_change;
    void *before_change_context;
} Pager;

/*
 * Creates the buffer pool. If the pager already has one, its pages are
 * flushed and it is replaced, which also resets the statistics.
 */
int pager_set_pool_size(Pager *pager, size_t frame_count);

/*
 * Frees the buffer pool without writing modified pages.
 */
void pager_destroy_pool(Pager *pager);

/*
 * Writes all modified pages to the database file. They are not durable
 * until the file is synced.
 */
int pager_flush(Pager *pager);

/*
 * Gives read-only access to a cached page without copying it. The
 * pointer stays valid until the matching pager_unpin_page() call.
 * Returns NULL on failure.
 */
const unsigned char *pager_pin_page(Pager *pager, uint32_t page_id);

int pager_unpin_page(Pager *pager, uint32_t page_id);

/*
 * Sets one 32-bit field of the database header (page 0).
 */
int pager_write_header_field(Pager *pager, size_t offset, uint32_t value);

/*
 * Copies a page into `buffer`.
 */
int pager_read_page(Pager *pager,
                    uint32_t page_id,
                    unsigned char *buffer);

/*
 * Replaces the content of a page.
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
