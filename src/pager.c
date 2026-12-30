/* For fileno(). */
#define _DEFAULT_SOURCE

#include "pager.h"
#include "common.h"
#include "disk.h"

#include <stdint.h>
#include <stdlib.h>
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

/* ============================================================
 * FILE ACCESS
 *
 * Only the buffer pool and page allocation use these functions.
 * ============================================================ */

static int store_read_page(
    void *context,
    uint32_t page_id,
    unsigned char *data
) {
    const PageStore *store = context;

    if (disk_read(
            store->fd, (uint64_t)page_id * MINIDB_PAGE_SIZE,
            data, MINIDB_PAGE_SIZE) != 0) {
        fprintf(stderr, "Page read failed: %u\n", page_id);
        return -1;
    }

    return 0;
}

static int store_write_page(
    void *context,
    uint32_t page_id,
    const unsigned char *data
) {
    const PageStore *store = context;

    /* The write-ahead rule: the log comes first. */
    if (store->before_write_back != NULL &&
        store->before_write_back(store->context, page_id) != 0) {
        return -1;
    }

    return disk_write(
        store->fd, (uint64_t)page_id * MINIDB_PAGE_SIZE,
        data, MINIDB_PAGE_SIZE
    );
}

/* ============================================================
 * BUFFER POOL
 * ============================================================ */

int pager_set_pool_size(Pager *pager, size_t frame_count) {
    if (pager == NULL || pager->file == NULL) {
        return -1;
    }

    if (pager->store == NULL) {
        pager->store = calloc(1, sizeof(*pager->store));

        if (pager->store == NULL) {
            return -1;
        }

        pager->store->fd = fileno(pager->file);
    }

    if (pager->pool != NULL && pager_flush(pager) != 0) {
        return -1;
    }

    BufferPool *pool = buffer_pool_create(
        frame_count, store_read_page, store_write_page, pager->store
    );

    if (pool == NULL) {
        return -1;
    }

    buffer_pool_destroy(pager->pool);
    pager->pool = pool;

    return 0;
}

void pager_destroy_pool(Pager *pager) {
    buffer_pool_destroy(pager->pool);
    free(pager->store);
    pager->pool = NULL;
    pager->store = NULL;
}

int pager_flush(Pager *pager) {
    if (pager == NULL || pager->file == NULL) {
        return -1;
    }

    return buffer_pool_flush(pager->pool);
}

/*
 * Verify that a page exists before touching the buffer pool.
 */
static int page_is_accessible(const Pager *pager, uint32_t page_id) {
    if (pager == NULL || pager->file == NULL || pager->pool == NULL) {
        return 0;
    }

    if (page_id >= pager->page_count) {
        fprintf(stderr, "Invalid page ID: %u\n", page_id);
        return 0;
    }

    return 1;
}

const unsigned char *pager_pin_page(Pager *pager, uint32_t page_id) {
    if (!page_is_accessible(pager, page_id)) {
        return NULL;
    }

    return buffer_pool_fetch(pager->pool, page_id);
}

int pager_unpin_page(Pager *pager, uint32_t page_id) {
    return pager == NULL
        ? -1
        : buffer_pool_unpin(pager->pool, page_id, 0);
}

int pager_read_page(Pager *pager,
                    uint32_t page_id,
                    unsigned char *buffer) {

    if (buffer == NULL) {
        return -1;
    }

    const unsigned char *data = pager_pin_page(pager, page_id);

    if (data == NULL) {
        return -1;
    }

    memcpy(buffer, data, MINIDB_PAGE_SIZE);

    return pager_unpin_page(pager, page_id);
}

/*
 * Pin a page in order to change it, after giving the transaction
 * manager the chance to save its current content.
 */
static unsigned char *pin_for_change(Pager *pager, uint32_t page_id) {
    if (!page_is_accessible(pager, page_id)) {
        return NULL;
    }

    unsigned char *data = buffer_pool_fetch(pager->pool, page_id);

    if (data != NULL && pager->before_change != NULL &&
        pager->before_change(
            pager->before_change_context, page_id, data) != 0) {
        buffer_pool_unpin(pager->pool, page_id, 0);
        return NULL;
    }

    return data;
}

int pager_write_page(Pager *pager,
                     uint32_t page_id,
                     const unsigned char *buffer) {

    if (buffer == NULL) {
        return -1;
    }

    unsigned char *data = pin_for_change(pager, page_id);

    if (data == NULL) {
        return -1;
    }

    memcpy(data, buffer, MINIDB_PAGE_SIZE);

    return buffer_pool_unpin(pager->pool, page_id, 1);
}

int pager_write_header_field(Pager *pager, size_t offset, uint32_t value) {
    if (offset > MINIDB_PAGE_SIZE - sizeof(value)) {
        return -1;
    }

    unsigned char *header = pin_for_change(pager, 0);

    if (header == NULL) {
        return -1;
    }

    write_uint32(header + offset, value);

    return buffer_pool_unpin(pager->pool, 0, 1);
}

/* ============================================================
 * PAGE ALLOCATION
 * ============================================================ */

/*
 * Stores the head of the free list in the database header.
 */
static int set_free_list_head(Pager *pager, uint32_t page_id) {
    if (pager_write_header_field(
            pager, HEADER_FREE_LIST_PAGE_ID_OFFSET, page_id) != 0) {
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

    if (pager == NULL || pager->file == NULL ||
        pager->store == NULL || page_id == NULL) {
        return -1;
    }

    if (pager->free_list_page_id != 0) {
        return reuse_free_page(pager, page_id);
    }

    uint32_t new_page_id = pager->page_count;

    if (new_page_id == UINT32_MAX) {
        fprintf(stderr, "Database file is too large.\n");
        return -1;
    }

    /*
     * Extend the file right away, before the header can count the new
     * page. The file is therefore never shorter than the header says,
     * whatever order pages are later evicted in. A crash can leave
     * uncounted pages at the end, which are simply overwritten here.
     */
    const unsigned char new_page[MINIDB_PAGE_SIZE] = {0};

    if (disk_write(
            pager->store->fd,
            (uint64_t)new_page_id * MINIDB_PAGE_SIZE,
            new_page, MINIDB_PAGE_SIZE) != 0) {
        return -1;
    }

    if (pager_write_header_field(
            pager, HEADER_PAGE_COUNT_OFFSET, new_page_id + 1) != 0) {
        return -1;
    }

    pager->page_count = new_page_id + 1;
    *page_id = new_page_id;

    return 0;
}
