/*
 * Tests the readers-writer lock, sessions in several threads, and
 * protection against opening a database file twice.
 */
#define _POSIX_C_SOURCE 200809L

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "database.h"
#include "disk.h"
#include "lock.h"
#include "session.h"
#include "tokenizer.h"
#include "transaction.h"

#define TEST_DB "data/concurrency_test.db"

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            printf("FAIL: line %d: %s\n", __LINE__, #condition);      \
            fflush(stdout);                                           \
            _exit(1);                                                 \
        }                                                             \
    } while (0)

static Database db;

static void parse(const char *sql, SQLStatement *statement) {
    Token tokens[64];
    size_t count;
    char error[128];

    CHECK(tokenize(sql, tokens, 64, &count) == 0);
    CHECK(parse_tokens(
        tokens, count, statement, error, sizeof(error)) == 0);
}

static int run(Session *session, const char *sql) {
    SQLStatement statement;

    parse(sql, &statement);

    return session_execute(session, &statement);
}

static int add_value(void *context, const SQLValue *values, size_t count) {
    *(long long *)context += values[count - 1].data.integer_value;

    return 0;
}

/* Sum of the last selected column. Returns -1 if the SELECT failed. */
static int sum(Session *session, const char *sql, long long *total) {
    SQLStatement statement;

    parse(sql, &statement);
    *total = 0;

    return session_select(
        session, &statement.data.select, add_value, total
    );
}

static void sleep_ms(long milliseconds) {
    struct timespec time = { .tv_nsec = milliseconds * 1000000L };

    nanosleep(&time, NULL);
}

static pthread_t start(void *(*function)(void *), void *argument) {
    pthread_t thread;

    CHECK(pthread_create(&thread, NULL, function, argument) == 0);

    return thread;
}

/* ------------------------------------------------------------------ */

typedef struct {
    DatabaseLock *lock;
    atomic_int acquired;
} LockWaiter;

static void *wait_exclusive(void *argument) {
    LockWaiter *waiter = argument;

    CHECK(lock_acquire_exclusive(waiter->lock, 20000) == 0);
    atomic_store(&waiter->acquired, 1);
    lock_release_exclusive(waiter->lock);

    return NULL;
}

static void *give_up_exclusive(void *argument) {
    CHECK(lock_acquire_exclusive(argument, 300) == 1);

    return NULL;
}

/* When a waiting writer gives up, readers behind it must wake up. */
static void test_writer_timeout_wakes_readers(void) {
    DatabaseLock *lock = lock_create();
    struct timespec before;
    struct timespec after;

    CHECK(lock != NULL);
    CHECK(lock_acquire_shared(lock, 0) == 0);

    pthread_t thread = start(give_up_exclusive, lock);

    while (lock_acquire_shared(lock, 0) == 0) {
        lock_release_shared(lock); /* The writer is not waiting yet. */
        sleep_ms(1);
    }

    clock_gettime(CLOCK_MONOTONIC, &before);
    CHECK(lock_acquire_shared(lock, 8000) == 0);
    clock_gettime(CLOCK_MONOTONIC, &after);
    CHECK(after.tv_sec - before.tv_sec < 6);

    pthread_join(thread, NULL);
    lock_release_shared(lock);
    lock_release_shared(lock);
    lock_destroy(lock);
    printf("PASS: A writer's timeout wakes waiting readers\n");
}

static void test_lock(void) {
    DatabaseLock *lock = lock_create();
    CHECK(lock != NULL);

    CHECK(lock_acquire_shared(lock, 0) == 0);
    CHECK(lock_acquire_shared(lock, 0) == 0);
    CHECK(lock_acquire_exclusive(lock, 20) == 1);
    /* The writer that gave up must no longer hold back readers. */
    CHECK(lock_acquire_shared(lock, 0) == 0);

    /* A waiting writer goes before new readers. */
    LockWaiter waiter = { .lock = lock };
    pthread_t thread = start(wait_exclusive, &waiter);
    int result;

    while ((result = lock_acquire_shared(lock, 0)) == 0) {
        lock_release_shared(lock); /* The writer is not waiting yet. */
        sleep_ms(1);
    }

    CHECK(result == 1);
    CHECK(!atomic_load(&waiter.acquired));

    lock_release_shared(lock);
    lock_release_shared(lock);
    lock_release_shared(lock);
    pthread_join(thread, NULL);
    CHECK(atomic_load(&waiter.acquired));

    CHECK(lock_acquire_exclusive(lock, 0) == 0);
    CHECK(lock_acquire_exclusive(lock, 20) == 1);
    CHECK(lock_acquire_shared(lock, 20) == 1);
    lock_release_exclusive(lock);
    CHECK(lock_acquire_shared(lock, 0) == 0);
    lock_release_shared(lock);
    lock_destroy(lock);
    printf("PASS: Readers-writer lock\n");
}

static void test_isolation(void) {
    Session a;
    Session b;
    long long total;

    session_open(&a, &db);
    session_open(&b, &db);
    b.timeout_ms = 30;

    CHECK(run(&a, "CREATE TABLE t (id INT PRIMARY KEY, v INT);") == 0);
    CHECK(run(&a, "INSERT INTO t VALUES (1, 10);") == 0);

    CHECK(run(&a, "BEGIN;") == 0);
    CHECK(run(&a, "UPDATE t SET v = 99;") == 0);

    /* B sees no uncommitted data and cannot touch A's transaction. */
    CHECK(sum(&b, "SELECT v FROM t;", &total) != 0);
    CHECK(run(&b, "UPDATE t SET v = 5;") != 0);
    CHECK(run(&b, "BEGIN;") != 0);
    CHECK(run(&b, "COMMIT;") != 0);
    CHECK(run(&b, "ROLLBACK;") != 0);
    CHECK(!b.in_transaction);

    /* A failed statement does not end A's transaction or its lock. */
    CHECK(run(&a, "INSERT INTO t VALUES (1, 1);") != 0);
    CHECK(a.in_transaction);
    CHECK(sum(&b, "SELECT v FROM t;", &total) != 0);
    CHECK(sum(&a, "SELECT v FROM t;", &total) == 0 && total == 99);

    CHECK(run(&a, "ROLLBACK;") == 0);
    CHECK(sum(&b, "SELECT v FROM t;", &total) == 0 && total == 10);
    CHECK(run(&b, "COMMIT;") != 0);

    /* A failed statement outside a transaction releases the lock. */
    CHECK(run(&a, "INSERT INTO t VALUES (1, 1);") != 0);
    CHECK(run(&b, "UPDATE t SET v = 20;") == 0);

    /* Closing a session rolls back and lets others continue. */
    CHECK(run(&a, "BEGIN;") == 0);
    CHECK(run(&a, "DELETE FROM t;") == 0);
    CHECK(session_close(&a) == 0);
    CHECK(sum(&b, "SELECT v FROM t;", &total) == 0 && total == 20);
    CHECK(session_close(&b) == 0);
    printf("PASS: Sessions are isolated from each other\n");
}

/* ------------------------------------------------------------------
 * Two SELECTs that wait for each other can only finish if both run at
 * the same time.
 * ------------------------------------------------------------------ */

static atomic_int readers_inside;

static int meet_other_reader(
    void *context,
    const SQLValue *values,
    size_t count
) {
    (void)context;
    (void)values;
    (void)count;
    atomic_fetch_add(&readers_inside, 1);

    for (int i = 0; i < 20000; i++) {
        if (atomic_load(&readers_inside) == 2) {
            return 0;
        }
        sleep_ms(1);
    }

    return -1;
}

static void *parallel_reader(void *argument) {
    (void)argument;

    Session session;
    SQLStatement statement;

    session_open(&session, &db);
    parse("SELECT * FROM t WHERE id = 1;", &statement);
    CHECK(session_select(
        &session, &statement.data.select, meet_other_reader, NULL) == 0);
    CHECK(session_close(&session) == 0);

    return NULL;
}

static void test_parallel_readers(void) {
    pthread_t first = start(parallel_reader, NULL);
    pthread_t second = start(parallel_reader, NULL);

    pthread_join(first, NULL);
    pthread_join(second, NULL);
    printf("PASS: SELECT statements run in parallel\n");
}

/* ------------------------------------------------------------------
 * Bank transfers: the total never changes, and no update is lost
 * ------------------------------------------------------------------ */

#define ACCOUNTS 300
#define WRITERS 4
#define READERS 4
#define TRANSFERS 150

static atomic_int writers_running;
static atomic_int reads_done;

static void *transfer_money(void *argument) {
    unsigned int seed = (unsigned int)(size_t)argument;
    Session session;
    char sql[128];

    session_open(&session, &db);
    session.timeout_ms = 60000;

    for (int i = 0; i < TRANSFERS; i++) {
        int from = rand_r(&seed) % ACCOUNTS;
        int to = (from + 1 + rand_r(&seed) % (ACCOUNTS - 1)) % ACCOUNTS;
        int amount = rand_r(&seed) % 50;
        long long balance;

        CHECK(run(&session, "BEGIN;") == 0);

        for (int side = 0; side < 2; side++) {
            int id = side == 0 ? from : to;

            snprintf(sql, sizeof(sql),
                     "SELECT v FROM bank WHERE id = %d;", id);
            CHECK(sum(&session, sql, &balance) == 0);
            snprintf(sql, sizeof(sql),
                     "UPDATE bank SET v = %lld WHERE id = %d;",
                     balance + (side == 0 ? -amount : amount), id);
            CHECK(run(&session, sql) == 0);
        }

        /* Every transfer is counted, unless it is rolled back. */
        CHECK(sum(&session, "SELECT v FROM counter;", &balance) == 0);
        snprintf(sql, sizeof(sql), "UPDATE counter SET v = %lld;",
                 balance + 1);
        CHECK(run(&session, sql) == 0);

        CHECK(run(&session, i % 5 == 0 ? "ROLLBACK;" : "COMMIT;") == 0);
    }

    CHECK(session_close(&session) == 0);
    atomic_fetch_sub(&writers_running, 1);

    return NULL;
}

static void *audit_bank(void *argument) {
    (void)argument;

    Session session;
    long long total;

    session_open(&session, &db);
    session.timeout_ms = 60000;

    do {
        CHECK(sum(&session, "SELECT v FROM bank;", &total) == 0);
        CHECK(total == ACCOUNTS * 1000);
        atomic_fetch_add(&reads_done, 1);
    } while (atomic_load(&writers_running) > 0);

    CHECK(session_close(&session) == 0);

    return NULL;
}

static void test_bank(void) {
    Session session;
    pthread_t threads[WRITERS + READERS];
    char sql[128];
    long long total;

    /* Few frames, so that threads also compete for the buffer pool. */
    CHECK(pager_set_pool_size(&db.pager, READERS + 2) == 0);
    session_open(&session, &db);
    CHECK(run(&session,
              "CREATE TABLE bank (id INT PRIMARY KEY, v INT);") == 0);
    CHECK(run(&session, "CREATE TABLE counter (v INT);") == 0);
    CHECK(run(&session, "INSERT INTO counter VALUES (0);") == 0);
    CHECK(run(&session, "BEGIN;") == 0);
    for (int i = 0; i < ACCOUNTS; i++) {
        snprintf(sql, sizeof(sql), "INSERT INTO bank VALUES (%d, 1000);", i);
        CHECK(run(&session, sql) == 0);
    }
    CHECK(run(&session, "COMMIT;") == 0);

    atomic_store(&writers_running, WRITERS);

    for (int i = 0; i < WRITERS + READERS; i++) {
        threads[i] = i < WRITERS
            ? start(transfer_money, (void *)(size_t)(i + 1))
            : start(audit_bank, NULL);
    }

    for (int i = 0; i < WRITERS + READERS; i++) {
        pthread_join(threads[i], NULL);
    }

    CHECK(sum(&session, "SELECT v FROM bank;", &total) == 0);
    CHECK(total == ACCOUNTS * 1000);
    CHECK(sum(&session, "SELECT v FROM counter;", &total) == 0);
    CHECK(total == WRITERS * (TRANSFERS - TRANSFERS / 5));
    CHECK(session_close(&session) == 0);
    printf("PASS: %d transfers with %d concurrent audits\n",
           WRITERS * TRANSFERS, atomic_load(&reads_done));
}

static void test_file_lock(void) {
    Database other;
    int status;

    /* The same process, and then another one. */
    CHECK(database_open(&other, TEST_DB) != 0);
    fflush(stdout);

    pid_t child = fork();
    CHECK(child >= 0);

    if (child == 0) {
        _exit(database_open(&other, TEST_DB) != 0 ? 0 : 1);
    }

    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    /* Closing releases the file. */
    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);
    printf("PASS: A database file cannot be opened twice\n");
}

int main(void) {
    /* Many commits; surviving a power failure is not tested here. */
    disk_set_observer(disk_skip_syncs, NULL);

    remove(TEST_DB);
    CHECK(database_create(&db, TEST_DB) == 0);

    test_lock();
    test_writer_timeout_wakes_readers();
    test_isolation();
    test_parallel_readers();
    test_bank();
    test_file_lock();

    CHECK(database_close(&db) == 0);
    remove(TEST_DB);
    printf("\nALL CONCURRENCY TESTS PASSED!\n");

    return 0;
}
