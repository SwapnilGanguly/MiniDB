#include "buffer_pool.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* Marks the end of a linked list of frames. */
#define NO_FRAME SIZE_MAX

typedef struct {
    uint32_t page_id;
    uint32_t pin_count;
    int valid; /* The frame holds a page */
    int dirty;

    size_t next_in_bucket;

    /* Position in the LRU list. Only unpinned frames are in the list. */
    size_t lru_previous;
    size_t lru_next;

    unsigned char data[MINIDB_PAGE_SIZE];
} Frame;

struct BufferPool {
    /*
     * Protects all fields below, and the file position used by the
     * read and write functions. The content of a pinned page is not
     * covered: the database lock ensures that pages change only while
     * nobody else is using them.
     */
    pthread_mutex_t mutex;

    Frame *frames;
    size_t frame_count;

    /* Hash table from page ID to frame, with chaining. */
    size_t *buckets;

    size_t lru_head; /* Least recently used: evicted first */
    size_t lru_tail; /* Most recently used */

    PageReadFunction read_page;
    PageWriteFunction write_page;
    void *context;

    BufferPoolStats stats;
};

/* ============================================================
 * LRU LIST
 * ============================================================ */

static void lru_append(BufferPool *pool, size_t index) {
    Frame *frame = &pool->frames[index];

    frame->lru_previous = pool->lru_tail;
    frame->lru_next = NO_FRAME;

    if (pool->lru_tail == NO_FRAME) {
        pool->lru_head = index;
    } else {
        pool->frames[pool->lru_tail].lru_next = index;
    }

    pool->lru_tail = index;
}

static void lru_remove(BufferPool *pool, size_t index) {
    Frame *frame = &pool->frames[index];

    if (frame->lru_previous == NO_FRAME) {
        pool->lru_head = frame->lru_next;
    } else {
        pool->frames[frame->lru_previous].lru_next = frame->lru_next;
    }

    if (frame->lru_next == NO_FRAME) {
        pool->lru_tail = frame->lru_previous;
    } else {
        pool->frames[frame->lru_next].lru_previous = frame->lru_previous;
    }
}

/* ============================================================
 * PAGE TABLE
 * ============================================================ */

static size_t *bucket_for(const BufferPool *pool, uint32_t page_id) {
    /* Page IDs are assigned sequentially, so they spread evenly. */
    return &pool->buckets[page_id % pool->frame_count];
}

static size_t find_frame(const BufferPool *pool, uint32_t page_id) {
    size_t index = *bucket_for(pool, page_id);

    while (index != NO_FRAME && pool->frames[index].page_id != page_id) {
        index = pool->frames[index].next_in_bucket;
    }

    return index;
}

static void table_insert(BufferPool *pool, size_t index) {
    size_t *bucket = bucket_for(pool, pool->frames[index].page_id);

    pool->frames[index].next_in_bucket = *bucket;
    *bucket = index;
}

static void table_remove(BufferPool *pool, size_t index) {
    size_t *link = bucket_for(pool, pool->frames[index].page_id);

    while (*link != index) {
        link = &pool->frames[*link].next_in_bucket;
    }

    *link = pool->frames[index].next_in_bucket;
}

/* ============================================================
 * LIFECYCLE
 * ============================================================ */

BufferPool *buffer_pool_create(
    size_t frame_count,
    PageReadFunction read_page,
    PageWriteFunction write_page,
    void *context
) {
    if (frame_count == 0 || read_page == NULL || write_page == NULL) {
        return NULL;
    }

    BufferPool *pool = calloc(1, sizeof(*pool));

    if (pool == NULL) {
        return NULL;
    }

    if (pthread_mutex_init(&pool->mutex, NULL) != 0) {
        free(pool);
        return NULL;
    }

    pool->frames = calloc(frame_count, sizeof(*pool->frames));
    pool->buckets = calloc(frame_count, sizeof(*pool->buckets));

    if (pool->frames == NULL || pool->buckets == NULL) {
        buffer_pool_destroy(pool);
        return NULL;
    }

    pool->frame_count = frame_count;
    pool->read_page = read_page;
    pool->write_page = write_page;
    pool->context = context;
    pool->lru_head = NO_FRAME;
    pool->lru_tail = NO_FRAME;

    /* Empty frames start in the LRU list, so they are used first. */
    for (size_t i = 0; i < frame_count; i++) {
        pool->buckets[i] = NO_FRAME;
        lru_append(pool, i);
    }

    return pool;
}

void buffer_pool_destroy(BufferPool *pool) {
    if (pool == NULL) {
        return;
    }

    pthread_mutex_destroy(&pool->mutex);
    free(pool->frames);
    free(pool->buckets);
    free(pool);
}

/* ============================================================
 * PAGE ACCESS
 * ============================================================ */

static int write_back(BufferPool *pool, Frame *frame) {
    if (!frame->valid || !frame->dirty) {
        return 0;
    }

    if (pool->write_page(
            pool->context, frame->page_id, frame->data) != 0) {
        return -1;
    }

    pool->stats.disk_writes++;
    frame->dirty = 0;

    return 0;
}

/* The functions below expect the mutex to be held. */

static unsigned char *fetch_page(BufferPool *pool, uint32_t page_id) {
    size_t index = find_frame(pool, page_id);

    if (index != NO_FRAME) {
        Frame *frame = &pool->frames[index];

        if (frame->pin_count == 0) {
            lru_remove(pool, index);
        }

        frame->pin_count++;
        pool->stats.hits++;

        return frame->data;
    }

    pool->stats.misses++;

    index = pool->lru_head;

    if (index == NO_FRAME) {
        return NULL; /* Every frame is pinned. */
    }

    Frame *frame = &pool->frames[index];

    /* If this fails, the page simply stays cached and dirty. */
    if (write_back(pool, frame) != 0) {
        return NULL;
    }

    if (frame->valid) {
        table_remove(pool, index);
        frame->valid = 0;
        pool->stats.evictions++;
    }

    /* On failure the frame is left empty, at the head of the list. */
    if (pool->read_page(pool->context, page_id, frame->data) != 0) {
        return NULL;
    }

    pool->stats.disk_reads++;
    lru_remove(pool, index);

    frame->page_id = page_id;
    frame->pin_count = 1;
    frame->valid = 1;
    frame->dirty = 0;
    table_insert(pool, index);

    return frame->data;
}

static int unpin_page(BufferPool *pool, uint32_t page_id, int dirty) {
    size_t index = find_frame(pool, page_id);

    if (index == NO_FRAME || pool->frames[index].pin_count == 0) {
        return -1;
    }

    Frame *frame = &pool->frames[index];

    if (dirty) {
        frame->dirty = 1;
    }

    if (--frame->pin_count == 0) {
        lru_append(pool, index);
    }

    return 0;
}

static int flush_pages(BufferPool *pool) {
    int result = 0;

    /*
     * Page 0 is the database header, which refers to other pages. It is
     * skipped here and written once the pages it refers to are on disk.
     */
    for (size_t i = 0; i < pool->frame_count; i++) {
        if (pool->frames[i].page_id != 0 &&
            write_back(pool, &pool->frames[i]) != 0) {
            result = -1;
        }
    }

    size_t header = find_frame(pool, 0);

    if (result == 0 && header != NO_FRAME) {
        result = write_back(pool, &pool->frames[header]);
    }

    return result;
}

static int discard_pages(BufferPool *pool, uint32_t first_page_id) {
    int result = 0;

    for (size_t i = 0; i < pool->frame_count; i++) {
        Frame *frame = &pool->frames[i];

        if (!frame->valid || frame->page_id < first_page_id) {
            continue;
        }

        if (frame->pin_count > 0) {
            result = -1;
            continue;
        }

        table_remove(pool, i);
        frame->valid = 0;
        frame->dirty = 0;
    }

    return result;
}

/* ============================================================
 * PUBLIC INTERFACE
 * ============================================================ */

unsigned char *buffer_pool_fetch(BufferPool *pool, uint32_t page_id) {
    if (pool == NULL) {
        return NULL;
    }

    pthread_mutex_lock(&pool->mutex);
    unsigned char *data = fetch_page(pool, page_id);
    pthread_mutex_unlock(&pool->mutex);

    return data;
}

int buffer_pool_unpin(BufferPool *pool, uint32_t page_id, int dirty) {
    if (pool == NULL) {
        return -1;
    }

    pthread_mutex_lock(&pool->mutex);
    int result = unpin_page(pool, page_id, dirty);
    pthread_mutex_unlock(&pool->mutex);

    return result;
}

int buffer_pool_flush(BufferPool *pool) {
    if (pool == NULL) {
        return -1;
    }

    pthread_mutex_lock(&pool->mutex);
    int result = flush_pages(pool);
    pthread_mutex_unlock(&pool->mutex);

    return result;
}

int buffer_pool_discard_from(BufferPool *pool, uint32_t first_page_id) {
    if (pool == NULL) {
        return -1;
    }

    pthread_mutex_lock(&pool->mutex);
    int result = discard_pages(pool, first_page_id);
    pthread_mutex_unlock(&pool->mutex);

    return result;
}

void buffer_pool_get_stats(BufferPool *pool, BufferPoolStats *stats) {
    if (stats == NULL) {
        return;
    }

    memset(stats, 0, sizeof(*stats));

    if (pool != NULL) {
        pthread_mutex_lock(&pool->mutex);
        *stats = pool->stats;
        pthread_mutex_unlock(&pool->mutex);
    }
}

size_t buffer_pool_frame_count(const BufferPool *pool) {
    return pool == NULL ? 0 : pool->frame_count;
}
