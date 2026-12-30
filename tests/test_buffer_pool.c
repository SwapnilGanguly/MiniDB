/*
 * Tests the buffer pool on its own, using a fake in-memory disk, and
 * then underneath a real database with very few frames.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "btree.h"
#include "buffer_pool.h"
#include "database.h"
#include "disk.h"
#include "execution.h"
#include "tokenizer.h"

#define TEST_DB "data/buffer_pool_test.db"
#define COPY_DB "data/buffer_pool_copy.db"
#define DISK_PAGES 64

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            printf("FAIL: line %d: %s\n", __LINE__, #condition);      \
            exit(1);                                                  \
        }                                                             \
    } while (0)

/* A disk whose operations can be made to fail. */
typedef struct {
    unsigned char pages[DISK_PAGES][MINIDB_PAGE_SIZE];
    int reads;
    int writes;
    int fail_reads;
    int fail_writes;
    uint32_t last_written;
} FakeDisk;

static FakeDisk disk;

static int fake_read(void *context, uint32_t page_id, unsigned char *data) {
    FakeDisk *fake = context;

    if (fake->fail_reads || page_id >= DISK_PAGES) {
        return -1;
    }

    fake->reads++;
    memcpy(data, fake->pages[page_id], MINIDB_PAGE_SIZE);

    return 0;
}

static int fake_write(
    void *context,
    uint32_t page_id,
    const unsigned char *data
) {
    FakeDisk *fake = context;

    if (fake->fail_writes) {
        return -1;
    }

    fake->writes++;
    fake->last_written = page_id;
    memcpy(fake->pages[page_id], data, MINIDB_PAGE_SIZE);

    return 0;
}

static BufferPool *new_pool(size_t frames) {
    memset(&disk, 0, sizeof(disk));

    for (int i = 0; i < DISK_PAGES; i++) {
        disk.pages[i][0] = (unsigned char)i;
    }

    BufferPool *pool =
        buffer_pool_create(frames, fake_read, fake_write, &disk);

    CHECK(pool != NULL);

    return pool;
}

/* Fetch and immediately release a page. */
static void touch(BufferPool *pool, uint32_t page_id) {
    unsigned char *data = buffer_pool_fetch(pool, page_id);

    CHECK(data != NULL && data[0] == page_id);
    CHECK(buffer_pool_unpin(pool, page_id, 0) == 0);
}

static void test_caching_and_lru(void) {
    BufferPool *pool = new_pool(3);
    BufferPoolStats stats;

    touch(pool, 1);
    touch(pool, 2);
    touch(pool, 3);
    touch(pool, 1); /* Page 2 is now the least recently used. */
    CHECK(disk.reads == 3);

    touch(pool, 4); /* Evicts page 2. */
    CHECK(disk.reads == 4);
    touch(pool, 1);
    touch(pool, 3);
    CHECK(disk.reads == 4);
    touch(pool, 2);
    CHECK(disk.reads == 5);

    /* Clean pages are never written. */
    CHECK(disk.writes == 0);

    buffer_pool_get_stats(pool, &stats);
    CHECK(stats.hits == 3 && stats.misses == 5);
    CHECK(stats.evictions == 2 && stats.disk_reads == 5);

    buffer_pool_destroy(pool);
    CHECK(buffer_pool_create(0, fake_read, fake_write, &disk) == NULL);
    printf("PASS: Caching and LRU eviction\n");
}

static void test_pinning(void) {
    BufferPool *pool = new_pool(2);

    unsigned char *one = buffer_pool_fetch(pool, 1);
    CHECK(one != NULL);
    CHECK(buffer_pool_fetch(pool, 1) == one); /* Second pin. */

    /* Only one frame is free, so page 1 must survive this. */
    for (uint32_t id = 2; id < 10; id++) {
        touch(pool, id);
    }
    CHECK(one[0] == 1);

    CHECK(buffer_pool_fetch(pool, 2) != NULL);
    CHECK(buffer_pool_fetch(pool, 3) == NULL); /* Everything is pinned. */

    /* One of two pins released: still not evictable. */
    CHECK(buffer_pool_unpin(pool, 1, 0) == 0);
    CHECK(buffer_pool_fetch(pool, 3) == NULL);
    CHECK(buffer_pool_unpin(pool, 1, 0) == 0);
    touch(pool, 3);

    CHECK(buffer_pool_unpin(pool, 3, 0) == -1);  /* Not pinned */
    CHECK(buffer_pool_unpin(pool, 50, 0) == -1); /* Not cached */

    buffer_pool_destroy(pool);
    printf("PASS: Pinned pages are never evicted\n");
}

static void test_dirty_pages(void) {
    BufferPool *pool = new_pool(2);

    unsigned char *data = buffer_pool_fetch(pool, 1);
    data[1] = 0xAB;
    CHECK(buffer_pool_unpin(pool, 1, 1) == 0);
    CHECK(disk.writes == 0 && disk.pages[1][1] == 0);

    /* A later clean unpin must not clear the dirty flag. */
    touch(pool, 1);
    touch(pool, 2);
    touch(pool, 3); /* Evicts page 1. */
    CHECK(disk.writes == 1 && disk.pages[1][1] == 0xAB);

    /* Flush writes each dirty page once, with the header last. */
    data = buffer_pool_fetch(pool, 0);
    data[1] = 1;
    CHECK(buffer_pool_unpin(pool, 0, 1) == 0);
    data = buffer_pool_fetch(pool, 5);
    data[1] = 2;
    CHECK(buffer_pool_unpin(pool, 5, 1) == 0);
    CHECK(buffer_pool_flush(pool) == 0);
    CHECK(disk.writes == 3 && disk.last_written == 0);
    CHECK(disk.pages[0][1] == 1 && disk.pages[5][1] == 2);
    CHECK(buffer_pool_flush(pool) == 0);
    CHECK(disk.writes == 3);

    buffer_pool_destroy(pool);
    printf("PASS: Dirty pages are written back\n");
}

static void test_io_errors(void) {
    BufferPool *pool = new_pool(1);

    unsigned char *data = buffer_pool_fetch(pool, 1);
    data[1] = 7;
    CHECK(buffer_pool_unpin(pool, 1, 1) == 0);

    /* A failed write-back must not lose the page. */
    disk.fail_writes = 1;
    CHECK(buffer_pool_fetch(pool, 2) == NULL);
    CHECK(buffer_pool_flush(pool) == -1);
    data = buffer_pool_fetch(pool, 1);
    CHECK(data != NULL && data[1] == 7);
    CHECK(buffer_pool_unpin(pool, 1, 0) == 0);
    disk.fail_writes = 0;
    CHECK(buffer_pool_flush(pool) == 0);
    CHECK(disk.pages[1][1] == 7);

    /* A failed read must leave the frame usable. */
    disk.fail_reads = 1;
    CHECK(buffer_pool_fetch(pool, 2) == NULL);
    disk.fail_reads = 0;
    touch(pool, 2);
    touch(pool, 3);

    buffer_pool_destroy(pool);
    printf("PASS: I/O errors do not lose data\n");
}

static void test_random_access(void) {
    BufferPool *pool = new_pool(7);
    static unsigned char expected[DISK_PAGES];

    srand(99);

    for (int step = 0; step < 200000; step++) {
        uint32_t id = (uint32_t)(rand() % DISK_PAGES);
        unsigned char *data = buffer_pool_fetch(pool, id);
        int modify = rand() % 2;

        CHECK(data != NULL && data[0] == id && data[4000] == expected[id]);

        if (modify) {
            data[4000] = expected[id] = (unsigned char)rand();
        }

        CHECK(buffer_pool_unpin(pool, id, modify) == 0);
    }

    CHECK(buffer_pool_flush(pool) == 0);

    for (int i = 0; i < DISK_PAGES; i++) {
        CHECK(disk.pages[i][4000] == expected[i]);
    }

    buffer_pool_destroy(pool);
    printf("PASS: Random access matches the model\n");
}

static void run_sql(Database *db, const char *sql) {
    static Token tokens[64];
    static SQLStatement statement;
    size_t count;
    char error[128];

    CHECK(tokenize(sql, tokens, 64, &count) == 0);
    CHECK(parse_tokens(
        tokens, count, &statement, error, sizeof(error)) == 0);
    CHECK(execute_statement(db, &statement) == 0);
}

static int count_row(void *context, const SQLValue *values, size_t count) {
    (void)values;
    (void)count;
    (*(int *)context)++;

    return 0;
}

static int count_rows(Database *db, const char *table) {
    static SelectStatement select;
    int rows = 0;

    select.select_all = 1;
    strcpy(select.table_name, table);
    CHECK(execute_select(db, &select, count_row, &rows) == 0);

    return rows;
}

static void copy_file(const char *from, const char *to) {
    FILE *source = fopen(from, "rb");
    FILE *target = fopen(to, "wb");
    char buffer[4096];
    size_t length;

    CHECK(source != NULL && target != NULL);

    while ((length = fread(buffer, 1, sizeof(buffer), source)) > 0) {
        CHECK(fwrite(buffer, 1, length, target) == length);
    }

    CHECK(fclose(source) == 0 && fclose(target) == 0);
}

/*
 * Copy the database and its log as they are on disk right now and open
 * the copy. This is what a restart after a crash would find.
 */
static void open_copy(Database *copy) {
    copy_file(TEST_DB, COPY_DB);
    copy_file(TEST_DB "-wal", COPY_DB "-wal");
    CHECK(database_open(copy, COPY_DB) == 0);
}

static void test_database_with_few_frames(void) {
    Database db;
    BTree tree;
    BufferPoolStats stats;
    RecordLocation location = { .page_id = 1, .slot_id = 1 };
    const uint32_t keys = 30000;

    remove(TEST_DB);
    CHECK(database_create(&db, TEST_DB) == 0);
    CHECK(pager_set_pool_size(&db.pager, 2) == 0);
    CHECK(btree_context_initialize(&tree, &db) == 1);

    /* 7919 is coprime to 30000, so this visits every key once. */
    for (uint32_t i = 0; i < keys; i++) {
        CHECK(btree_context_insert(
            &tree, (uint32_t)((uint64_t)i * 7919 % keys), location) == 1);
    }

    for (uint32_t key = 0; key < keys; key += 2) {
        CHECK(btree_context_delete(&tree, key) == 1);
    }

    CHECK(btree_context_validate(&tree) == 0);
    buffer_pool_get_stats(db.pager.pool, &stats);
    CHECK(stats.evictions > 1000);

    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);
    tree.db = &db;
    CHECK(btree_context_validate(&tree) == 0);

    for (uint32_t key = 0; key < keys; key++) {
        CHECK(btree_context_search(&tree, key, &location) ==
              (key % 2 == 0 ? 1 : 0));
    }

    printf("PASS: A database works with only two frames\n");

    /* A repeated query must be answered entirely from memory. */
    run_sql(&db, "CREATE TABLE t (id INT PRIMARY KEY, name TEXT);");
    run_sql(&db, "INSERT INTO t VALUES (1, 'one');");
    CHECK(count_rows(&db, "t") == 1);
    BufferPoolStats before;
    buffer_pool_get_stats(db.pager.pool, &before);
    CHECK(count_rows(&db, "t") == 1);
    buffer_pool_get_stats(db.pager.pool, &stats);
    CHECK(stats.disk_reads == before.disk_reads);
    CHECK(stats.hits > before.hits);

    /*
     * A finished statement must already be on disk: a copy of the
     * files contains it although the database is still open.
     */
    Database other;
    open_copy(&other);
    CHECK(count_rows(&other, "t") == 1);
    CHECK(database_close(&other) == 0);
    CHECK(database_close(&db) == 0);
    printf("PASS: Cached reads and per-statement durability\n");

    /* Uncounted pages at the end are accepted; missing ones are not. */
    FILE *file = fopen(TEST_DB, "ab");
    CHECK(file != NULL && fputc('x', file) == 'x' && fclose(file) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);
    run_sql(&db, "INSERT INTO t VALUES (2, 'two');");
    CHECK(count_rows(&db, "t") == 2);
    CHECK(database_close(&db) == 0);

    unsigned char header[MINIDB_PAGE_SIZE];
    file = fopen(TEST_DB, "rb");
    CHECK(file != NULL && fread(header, 1, sizeof(header), file) ==
                              sizeof(header));
    fclose(file);
    file = fopen(TEST_DB, "wb");
    CHECK(file != NULL && fwrite(header, 1, sizeof(header), file) ==
                              sizeof(header));
    fclose(file);
    CHECK(database_open(&db, TEST_DB) != 0);
    remove(TEST_DB);
    remove(COPY_DB);
    printf("PASS: File size checks\n");
}

int main(void) {
    /* Many commits; surviving a power failure is not tested here. */
    disk_set_observer(disk_skip_syncs, NULL);

    test_caching_and_lru();
    test_pinning();
    test_dirty_pages();
    test_io_errors();
    test_random_access();
    test_database_with_few_frames();
    printf("\nALL BUFFER POOL TESTS PASSED!\n");

    return 0;
}
