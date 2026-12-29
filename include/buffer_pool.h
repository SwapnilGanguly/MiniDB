#ifndef BUFFER_POOL_H
#define BUFFER_POOL_H

#include <stddef.h>
#include <stdint.h>

#include "common.h"

/*
 * A buffer pool keeps recently used pages in a fixed number of
 * in-memory frames.
 *
 * - A fetched page is pinned: it stays in its frame, and the returned
 *   pointer stays valid, until every fetch is matched by an unpin.
 * - A page unpinned as dirty is written back when it is evicted or
 *   flushed, not immediately.
 * - When a frame is needed, the least recently used unpinned page is
 *   evicted.
 *
 * The functions may be called from several threads at once. The caller
 * must make sure that a page is not modified while others use it.
 *
 * The pool knows nothing about files. It loads and stores pages through
 * the two functions supplied to buffer_pool_create().
 */

#define BUFFER_POOL_DEFAULT_FRAMES 256

/* Both return 0 on success and -1 on failure. */
typedef int (*PageReadFunction)(
    void *context,
    uint32_t page_id,
    unsigned char *data
);

typedef int (*PageWriteFunction)(
    void *context,
    uint32_t page_id,
    const unsigned char *data
);

typedef struct {
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    uint64_t disk_reads;
    uint64_t disk_writes;
} BufferPoolStats;

typedef struct BufferPool BufferPool;

/* Returns NULL if frame_count is 0 or memory runs out. */
BufferPool *buffer_pool_create(
    size_t frame_count,
    PageReadFunction read_page,
    PageWriteFunction write_page,
    void *context
);

/* Frees the pool WITHOUT writing dirty pages. Flush first to keep them. */
void buffer_pool_destroy(BufferPool *pool);

/*
 * Pin a page and return its data, reading it from disk if necessary.
 * Returns NULL if every frame is pinned or an I/O error occurs.
 */
unsigned char *buffer_pool_fetch(BufferPool *pool, uint32_t page_id);

/*
 * Release one pin. `dirty` must be nonzero if the page was modified.
 * Returns -1 if the page is not pinned.
 */
int buffer_pool_unpin(BufferPool *pool, uint32_t page_id, int dirty);

/*
 * Write back every dirty page, page 0 last. Pages stay cached. Pages
 * that could not be written stay dirty, and -1 is returned.
 */
int buffer_pool_flush(BufferPool *pool);

/*
 * Drop every page with an ID of first_page_id or higher without writing
 * it. Returns -1 if one of them is pinned.
 */
int buffer_pool_discard_from(BufferPool *pool, uint32_t first_page_id);

void buffer_pool_get_stats(BufferPool *pool, BufferPoolStats *stats);

size_t buffer_pool_frame_count(const BufferPool *pool);

#endif
