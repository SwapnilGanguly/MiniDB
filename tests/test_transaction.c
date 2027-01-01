/*
 * Tests BEGIN, COMMIT and ROLLBACK, statement-level atomicity and
 * failure handling. "Unchanged" is checked byte for byte on all pages.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "btree.h"
#include "catalog.h"
#include "database.h"
#include "disk.h"
#include "execution.h"
#include "tokenizer.h"
#include "transaction.h"

#define TEST_DB "data/transaction_test.db"
#define COPY_DB "data/transaction_copy.db"

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            printf("FAIL: line %d: %s\n", __LINE__, #condition);      \
            exit(1);                                                  \
        }                                                             \
    } while (0)

static Database db;

static int run(const char *sql) {
    static Token tokens[128];
    static SQLStatement statement;
    size_t count;
    char error[128];

    CHECK(tokenize(sql, tokens, 128, &count) == 0);
    CHECK(parse_tokens(
        tokens, count, &statement, error, sizeof(error)) == 0);

    return execute_statement(&db, &statement);
}

/* Row count and value sum of a table with integer columns (id, v). */
typedef struct {
    int rows;
    long long sum;
} Totals;

static int add_row(void *context, const SQLValue *values, size_t count) {
    Totals *totals = context;

    totals->rows++;
    totals->sum += values[count > 1 ? 1 : 0].data.integer_value;

    return 0;
}

static Totals totals_of(Database *database, const char *table) {
    static SelectStatement select;
    Totals totals = {0};

    select.select_all = 1;
    strcpy(select.table_name, table);
    CHECK(execute_select(database, &select, add_row, &totals) == 0);

    return totals;
}

static void check_index(const char *table) {
    TableMetadata metadata;

    CHECK(catalog_find_table(&db, table, &metadata) == 0);

    BTree tree = { .db = &db, .root_page_id = metadata.btree_root_page_id };

    CHECK(btree_context_validate(&tree) == 0);
}

/* ------------------------------------------------------------------
 * Snapshots of the complete logical database content
 * ------------------------------------------------------------------ */

typedef struct {
    uint32_t page_count;
    uint32_t free_list;
    uint32_t catalog_root;
    unsigned char *pages;
} Snapshot;

static Snapshot take_snapshot(void) {
    Snapshot snapshot = {
        .page_count = db.pager.page_count,
        .free_list = db.pager.free_list_page_id,
        .catalog_root = db.catalog_root_page_id,
        .pages = malloc((size_t)db.pager.page_count * MINIDB_PAGE_SIZE)
    };

    CHECK(snapshot.pages != NULL);

    for (uint32_t i = 0; i < snapshot.page_count; i++) {
        CHECK(pager_read_page(
            &db.pager, i,
            snapshot.pages + (size_t)i * MINIDB_PAGE_SIZE) == 0);
    }

    return snapshot;
}

static void check_unchanged(const Snapshot *before) {
    Snapshot now = take_snapshot();

    CHECK(now.page_count == before->page_count);
    CHECK(now.free_list == before->free_list);
    CHECK(now.catalog_root == before->catalog_root);
    CHECK(memcmp(now.pages, before->pages,
                 (size_t)now.page_count * MINIDB_PAGE_SIZE) == 0);
    free(now.pages);
}

/* ------------------------------------------------------------------ */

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

static void test_commit_and_rollback(void) {
    CHECK(transaction_state(&db) == TRANSACTION_NONE);

    /* Rolling back the very first table removes the catalog as well. */
    Snapshot empty = take_snapshot();
    CHECK(run("BEGIN;") == 0);
    CHECK(run("CREATE TABLE t (id INT PRIMARY KEY, v INT);") == 0);
    CHECK(run("INSERT INTO t VALUES (1, 10);") == 0);
    CHECK(run("ROLLBACK;") == 0);
    CHECK(transaction_state(&db) == TRANSACTION_ABORTED);
    check_unchanged(&empty);
    free(empty.pages);
    CHECK(run("SELECT * FROM t;") != 0);

    CHECK(run("CREATE TABLE t (id INT PRIMARY KEY, v INT);") == 0);
    CHECK(run("INSERT INTO t VALUES (1, 10);") == 0);

    uint64_t id = transaction_id(&db);

    CHECK(run("BEGIN TRANSACTION;") == 0);
    CHECK(transaction_id(&db) == id + 1);
    CHECK(run("INSERT INTO t VALUES (2, 20);") == 0);
    CHECK(run("UPDATE t SET v = 11 WHERE id = 1;") == 0);
    /* A transaction sees its own changes... */
    CHECK(totals_of(&db, "t").sum == 31);

    /* ...but they do not survive a crash before COMMIT. */
    Database other;
    open_copy(&other);
    CHECK(totals_of(&other, "t").sum == 10);
    CHECK(database_close(&other) == 0);

    CHECK(run("COMMIT;") == 0);
    CHECK(transaction_state(&db) == TRANSACTION_COMMITTED);
    open_copy(&other);
    CHECK(totals_of(&other, "t").sum == 31);
    CHECK(database_close(&other) == 0);

    Snapshot before = take_snapshot();
    CHECK(run("BEGIN;") == 0);
    CHECK(run("DELETE FROM t;") == 0);
    CHECK(run("INSERT INTO t VALUES (5, 5);") == 0);
    CHECK(run("CREATE TABLE u (id INT);") == 0);
    CHECK(run("ROLLBACK;") == 0);
    check_unchanged(&before);
    free(before.pages);

    /* Misuse. */
    CHECK(run("COMMIT;") != 0);
    CHECK(run("ROLLBACK;") != 0);
    CHECK(run("BEGIN;") == 0);
    CHECK(run("BEGIN;") != 0);
    CHECK(transaction_is_active(&db));
    CHECK(run("COMMIT;") == 0);

    printf("PASS: COMMIT and ROLLBACK\n");
}

static void test_close_rolls_back(void) {
    CHECK(run("BEGIN;") == 0);
    CHECK(run("INSERT INTO t VALUES (100, 1000);") == 0);
    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);
    CHECK(totals_of(&db, "t").sum == 31);
    printf("PASS: Closing rolls back an open transaction\n");
}

/* A page added by a rolled-back transaction must come back empty. */
static void test_removed_pages_are_forgotten(void) {
    unsigned char page[MINIDB_PAGE_SIZE];
    uint32_t first;
    uint32_t second;

    CHECK(db.pager.free_list_page_id == 0);
    CHECK(transaction_begin(&db) == 0);
    CHECK(pager_allocate_page(&db.pager, &first) == 0);
    memset(page, 0xAA, sizeof(page));
    CHECK(pager_write_page(&db.pager, first, page) == 0);
    CHECK(transaction_rollback(&db) == 0);
    CHECK(pager_read_page(&db.pager, first, page) != 0);

    CHECK(transaction_begin(&db) == 0);
    CHECK(pager_allocate_page(&db.pager, &second) == 0);
    CHECK(second == first);
    CHECK(pager_read_page(&db.pager, second, page) == 0);
    for (int i = 0; i < MINIDB_PAGE_SIZE; i++) {
        CHECK(page[i] == 0);
    }
    CHECK(transaction_rollback(&db) == 0);
    printf("PASS: Pages removed by a rollback are forgotten\n");
}

static void test_large_rollback(void) {
    char sql[128];

    /* Far more changed pages than frames, so many are evicted early. */
    CHECK(pager_set_pool_size(&db.pager, 8) == 0);
    CHECK(run("CREATE TABLE big (id INT PRIMARY KEY, v INT);") == 0);

    CHECK(run("BEGIN;") == 0);
    for (int i = 0; i < 5000; i++) {
        snprintf(sql, sizeof(sql),
                 "INSERT INTO big VALUES (%d, 1);", i * 37 % 5000);
        CHECK(run(sql) == 0);
    }
    CHECK(run("COMMIT;") == 0);
    check_index("big");

    Snapshot before = take_snapshot();

    CHECK(run("BEGIN;") == 0);
    CHECK(run("DELETE FROM big WHERE id >= 1000;") == 0);
    CHECK(run("UPDATE big SET v = 7;") == 0);
    for (int i = 5000; i < 9000; i++) {
        snprintf(sql, sizeof(sql), "INSERT INTO big VALUES (%d, 2);", i);
        CHECK(run(sql) == 0);
    }
    CHECK(totals_of(&db, "big").sum == 7 * 1000 + 2 * 4000);
    CHECK(run("ROLLBACK;") == 0);
    check_unchanged(&before);

    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);
    check_unchanged(&before);
    free(before.pages);
    check_index("big");

    /* Pages removed by the rollback can be allocated again. */
    for (int i = 5000; i < 7000; i++) {
        snprintf(sql, sizeof(sql), "INSERT INTO big VALUES (%d, 1);", i);
        CHECK(run(sql) == 0);
    }
    CHECK(totals_of(&db, "big").rows == 7000);
    check_index("big");
    printf("PASS: Rollback of a large transaction\n");
}

/* ------------------------------------------------------------------
 * Fault injection: make the Nth page change of a statement fail
 * ------------------------------------------------------------------ */

static PageChangeCallback real_callback;
static int changes_until_failure;

static int failing_callback(
    void *context,
    uint32_t page_id,
    const unsigned char *data
) {
    if (changes_until_failure-- == 0) {
        return -1;
    }

    return real_callback(context, page_id, data);
}

/*
 * Run `sql` repeatedly, failing at each possible page change in turn,
 * and check that every failure leaves the database untouched.
 * Returns the number of failure points.
 */
static int check_atomic(const char *sql) {
    Snapshot before = take_snapshot();
    int failure_points = 0;

    real_callback = db.pager.before_change;
    db.pager.before_change = failing_callback;

    while (1) {
        changes_until_failure = failure_points;

        if (run(sql) == 0) {
            break;
        }

        CHECK(changes_until_failure < 0);
        check_unchanged(&before);
        failure_points++;
    }

    db.pager.before_change = real_callback;
    free(before.pages);

    return failure_points;
}

static void test_statement_atomicity(void) {
    char sql[128];

    CHECK(run("CREATE TABLE a (id INT PRIMARY KEY, v INT);") == 0);

    /* One more row makes the root leaf split. */
    for (int i = 0; i < BTREE_MAX_LEAF_KEYS; i++) {
        snprintf(sql, sizeof(sql), "INSERT INTO a VALUES (%d, 1);", i);
        CHECK(run(sql) == 0);
    }

    CHECK(check_atomic("INSERT INTO a VALUES (1000, 1);") > 5);
    CHECK(check_atomic("UPDATE a SET v = 2 WHERE id < 20;") > 5);
    CHECK(check_atomic("UPDATE a SET id = 2000 WHERE id = 5;") > 2);
    CHECK(check_atomic("CREATE TABLE b (id INT);") > 2);
    check_index("a");

    /* Inside a transaction, only the failing statement is undone. */
    CHECK(run("BEGIN;") == 0);
    CHECK(run("UPDATE a SET v = 3 WHERE id = 1;") == 0);
    CHECK(run("INSERT INTO a VALUES (1, 1);") != 0);
    CHECK(check_atomic("DELETE FROM a WHERE id < 230;") > 100);
    CHECK(run("INSERT INTO a VALUES (1, 50);") == 0);
    CHECK(run("COMMIT;") == 0);

    Totals totals = totals_of(&db, "a");
    /* 409 rows, minus ids 0-229 except 5 (now 2000), plus the new row. */
    CHECK(totals.rows == 409 - 229 + 1);
    /* 178 untouched rows, id 1000, id 2000 (updated to 2), new row. */
    CHECK(totals.sum == 178 + 1 + 2 + 50);
    check_index("a");
    printf("PASS: Statements are atomic at every failure point\n");
}

/* Fails one kind of operation on the log, but not on the database. */
static int failing_operation;

static int fail_wal_operation(
    void *context,
    DiskOperation operation,
    int fd,
    uint64_t offset,
    const void *data,
    size_t length
) {
    (void)context;
    (void)offset;
    (void)data;
    (void)length;

    if ((int)operation == failing_operation &&
        fd != fileno(db.pager.file)) {
        return -1;
    }

    return operation == DISK_SYNC;
}

static void test_failed_commit(void) {
    Totals before = totals_of(&db, "t");

    /* The log cannot be written, for example because the disk is full. */
    failing_operation = DISK_WRITE;
    disk_set_observer(fail_wal_operation, NULL);

    CHECK(run("INSERT INTO t VALUES (77, 1);") != 0);
    CHECK(transaction_state(&db) == TRANSACTION_ABORTED);
    CHECK(totals_of(&db, "t").rows == before.rows);

    CHECK(run("BEGIN;") == 0);
    CHECK(run("UPDATE t SET v = 0;") == 0);
    CHECK(run("COMMIT;") != 0);
    CHECK(!transaction_is_active(&db));
    CHECK(totals_of(&db, "t").sum == before.sum);

    disk_set_observer(disk_skip_syncs, NULL);
    CHECK(run("INSERT INTO t VALUES (77, 1);") == 0);
    CHECK(totals_of(&db, "t").rows == before.rows + 1);
    printf("PASS: A failed commit is rolled back\n");

    /* The log cannot be synced: nothing may run until reopening. */
    failing_operation = DISK_SYNC;
    disk_set_observer(fail_wal_operation, NULL);
    CHECK(run("INSERT INTO t VALUES (78, 1);") != 0);
    CHECK(transaction_state(&db) == TRANSACTION_FAILED);
    CHECK(run("SELECT * FROM t;") != 0);
    CHECK(run("BEGIN;") != 0);
    CHECK(database_close(&db) != 0);

    disk_set_observer(disk_skip_syncs, NULL);
    CHECK(database_open(&db, TEST_DB) == 0);
    /* The commit was reported as failed, so either outcome is valid. */
    int rows = totals_of(&db, "t").rows;
    CHECK(rows == before.rows + 1 || rows == before.rows + 2);
    check_index("t");
    printf("PASS: A failed sync stops the database until reopening\n");
}

/* ------------------------------------------------------------------
 * Random transactions compared with an in-memory model
 * ------------------------------------------------------------------ */

#define MODEL_KEYS 600

static void test_random_transactions(void) {
    static int committed[MODEL_KEYS]; /* 0 = absent, otherwise value */
    static int working[MODEL_KEYS];
    char sql[128];

    srand(4242);
    CHECK(pager_set_pool_size(&db.pager, 6) == 0);
    CHECK(run("CREATE TABLE m (id INT PRIMARY KEY, v INT);") == 0);

    for (int round = 0; round < 400; round++) {
        int explicit_transaction = rand() % 4 != 0;

        memcpy(working, committed, sizeof(working));

        if (explicit_transaction) {
            CHECK(run("BEGIN;") == 0);
        }

        for (int step = rand() % 40; step >= 0; step--) {
            int id = rand() % MODEL_KEYS;
            int value = 1 + rand() % 1000;

            switch (rand() % 4) {
                case 0:
                case 1:
                    snprintf(sql, sizeof(sql),
                             "INSERT INTO m VALUES (%d, %d);", id, value);
                    CHECK((run(sql) == 0) == (working[id] == 0));
                    if (working[id] == 0) {
                        working[id] = value;
                    }
                    break;

                case 2:
                    snprintf(sql, sizeof(sql),
                             "UPDATE m SET v = %d WHERE id >= %d "
                             "AND id < %d;", value, id, id + 20);
                    CHECK(run(sql) == 0);
                    for (int i = id; i < id + 20 && i < MODEL_KEYS; i++) {
                        working[i] = working[i] ? value : 0;
                    }
                    break;

                default:
                    snprintf(sql, sizeof(sql),
                             "DELETE FROM m WHERE id >= %d AND id < %d;",
                             id, id + 5);
                    CHECK(run(sql) == 0);
                    for (int i = id; i < id + 5 && i < MODEL_KEYS; i++) {
                        working[i] = 0;
                    }
            }
        }

        if (explicit_transaction && rand() % 2) {
            CHECK(run("ROLLBACK;") == 0);
        } else {
            if (explicit_transaction) {
                CHECK(run("COMMIT;") == 0);
            }
            memcpy(committed, working, sizeof(committed));
        }

        if (round % 50 == 49) {
            CHECK(database_close(&db) == 0);
            CHECK(database_open(&db, TEST_DB) == 0);
            CHECK(pager_set_pool_size(&db.pager, 6) == 0);
        }

        Totals expected = {0};
        for (int i = 0; i < MODEL_KEYS; i++) {
            expected.rows += committed[i] != 0;
            expected.sum += committed[i];
        }

        Totals actual = totals_of(&db, "m");
        CHECK(actual.rows == expected.rows && actual.sum == expected.sum);
        check_index("m");
    }

    printf("PASS: Random transactions match the model\n");
}

int main(void) {
    /* Many commits; surviving a power failure is not tested here. */
    disk_set_observer(disk_skip_syncs, NULL);

    remove(TEST_DB);
    CHECK(database_create(&db, TEST_DB) == 0);

    test_commit_and_rollback();
    test_close_rolls_back();
    test_removed_pages_are_forgotten();
    test_large_rollback();
    test_statement_atomicity();
    test_failed_commit();
    test_random_transactions();

    CHECK(database_close(&db) == 0);
    remove(TEST_DB);
    remove(COPY_DB);
    printf("\nALL TRANSACTION TESTS PASSED!\n");

    return 0;
}
