/*
 * Measures the performance of MiniDB. Run it with `make bench`.
 *
 * Every operation is an SQL statement that goes through the tokenizer,
 * parser and execution engine, and commits are forced to disk as in
 * normal use. Each workload also checks its result, so that a fast but
 * wrong answer cannot go unnoticed.
 *
 * The output is a Markdown table with the median time of all rounds.
 */
#define _DEFAULT_SOURCE

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "buffer_pool.h"
#include "database.h"
#include "disk.h"
#include "execution.h"
#include "tokenizer.h"
#include "transaction.h"

#define BENCH_DB "data/benchmark.db"
#define BENCH_WAL BENCH_DB "-wal"

#define DEFAULT_ROUNDS 5
#define MAX_ROUNDS 25
#define MAX_RESULTS 32
#define SMALL_POOL 8

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            fprintf(stderr, "Benchmark failed: line %d: %s\n",        \
                    __LINE__, #condition);                            \
            exit(1);                                                  \
        }                                                             \
    } while (0)

/* ------------------------------------------------------------------
 * Measuring
 * ------------------------------------------------------------------ */

typedef struct {
    const char *name;
    int rows;
    int operations;
    double milliseconds[MAX_ROUNDS];

    /* These hardly differ between rounds; the last one is reported. */
    int has_pool_stats;
    uint64_t page_accesses;
    uint64_t pages_read;
    uint64_t writes;
    uint64_t bytes_written;
    uint64_t syncs;
    double peak_memory;
} Result;

static Result results[MAX_RESULTS];
static int result_count;  /* Results so far in the current round */
static int current_round;

static Database db;
static uint64_t writes;
static uint64_t bytes_written;
static uint64_t syncs;
static BufferPoolStats stats_before;
static struct timespec start_time;

static int count_operation(
    void *context,
    DiskOperation operation,
    int fd,
    uint64_t offset,
    const void *data,
    size_t length
) {
    (void)context;
    (void)fd;
    (void)offset;
    (void)data;

    if (operation == DISK_WRITE) {
        writes++;
        bytes_written += length;
    } else if (operation == DISK_SYNC) {
        syncs++;
    }

    return 0;
}

/* Linux only: lets the kernel measure peak memory from now on. */
static void reset_peak_memory(void) {
    FILE *file = fopen("/proc/self/clear_refs", "w");

    if (file != NULL) {
        fputs("5", file);
        fclose(file);
    }
}

/* In megabytes; 0 if unknown. */
static double peak_memory(void) {
    FILE *file = fopen("/proc/self/status", "r");
    char line[256];
    long kilobytes = 0;

    while (file != NULL && fgets(line, sizeof(line), file) != NULL) {
        if (sscanf(line, "VmHWM: %ld", &kilobytes) == 1) {
            break;
        }
    }

    if (file != NULL) {
        fclose(file);
    }

    return (double)kilobytes / 1024;
}

static double milliseconds_since(const struct timespec *begin) {
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);

    return (double)(now.tv_sec - begin->tv_sec) * 1e3 +
           (double)(now.tv_nsec - begin->tv_nsec) / 1e6;
}

/*
 * Processors slow down while a program waits for the disk. Keep this
 * one busy for a moment, so that short workloads run at full speed.
 */
static void warm_up(void) {
    struct timespec begin;

    clock_gettime(CLOCK_MONOTONIC, &begin);
    while (milliseconds_since(&begin) < 50) {
    }
}

static void start(void) {
    warm_up();
    memset(&stats_before, 0, sizeof(stats_before));

    if (db.pager.pool != NULL) {
        buffer_pool_get_stats(db.pager.pool, &stats_before);
    }

    reset_peak_memory();
    writes = 0;
    bytes_written = 0;
    syncs = 0;
    clock_gettime(CLOCK_MONOTONIC, &start_time);
}

static void stop(const char *name, int rows, int operations) {
    double elapsed = milliseconds_since(&start_time);

    CHECK(result_count < MAX_RESULTS);

    Result *result = &results[result_count++];

    result->name = name;
    result->rows = rows;
    result->operations = operations;
    result->milliseconds[current_round] = elapsed;
    result->writes = writes;
    result->bytes_written = bytes_written;
    result->syncs = syncs;
    result->peak_memory = peak_memory();
    result->has_pool_stats = db.pager.pool != NULL;

    if (result->has_pool_stats) {
        BufferPoolStats stats;

        buffer_pool_get_stats(db.pager.pool, &stats);
        result->page_accesses = stats.hits + stats.misses -
                                stats_before.hits - stats_before.misses;
        result->pages_read = stats.disk_reads - stats_before.disk_reads;
    }
}

static int compare_doubles(const void *a, const void *b) {
    double x = *(const double *)a;
    double y = *(const double *)b;

    return (x > y) - (x < y);
}

static void print_results(FILE *out, int rounds) {
    fprintf(out,
            "| Rows | Workload | Operations | Time (ms) | Min-max (ms) "
            "| Per operation (us) | Page accesses | Pages read "
            "| Disk writes | KB written | Syncs | Peak memory (MB) |\n"
            "|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n");

    for (int i = 0; i < result_count; i++) {
        Result *result = &results[i];
        double *times = result->milliseconds;

        qsort(times, (size_t)rounds, sizeof(*times), compare_doubles);

        double median = (times[(rounds - 1) / 2] + times[rounds / 2]) / 2;

        fprintf(out, "| %d | %s | %d | %.2f | %.2f-%.2f | %.1f | ",
                result->rows, result->name, result->operations,
                median, times[0], times[rounds - 1],
                median * 1000 / result->operations);

        if (result->has_pool_stats) {
            fprintf(out, "%" PRIu64 " | %" PRIu64,
                    result->page_accesses, result->pages_read);
        } else {
            fprintf(out, "- | -");
        }

        fprintf(out,
                " | %" PRIu64 " | %" PRIu64 " | %" PRIu64 " | %.1f |\n",
                result->writes, result->bytes_written / 1024,
                result->syncs, result->peak_memory);
    }
}

/* ------------------------------------------------------------------
 * SQL
 * ------------------------------------------------------------------ */

static const SQLStatement *parse(const char *sql) {
    static Token tokens[64];
    static SQLStatement statement;
    size_t count;
    char error[256];

    CHECK(tokenize(sql, tokens, 64, &count) == 0);
    CHECK(parse_tokens(
        tokens, count, &statement, error, sizeof(error)) == 0);

    return &statement;
}

static void run(const char *sql) {
    CHECK(execute_statement(&db, parse(sql)) == 0);
}

static int count_row(void *context, const SQLValue *values, size_t count) {
    (void)values;
    (void)count;
    (*(int *)context)++;

    return 0;
}

static int select_rows(const char *sql) {
    int rows = 0;

    CHECK(execute_select(
        &db, &parse(sql)->data.select, count_row, &rows) == 0);

    return rows;
}

/* ------------------------------------------------------------------
 * Workloads
 *
 * Rows have the even IDs 0, 2, 4, ..., so odd IDs are missing.
 * ------------------------------------------------------------------ */

static void create_database(void) {
    remove(BENCH_DB);
    remove(BENCH_WAL);
    CHECK(database_create(&db, BENCH_DB) == 0);
    run("CREATE TABLE t (id INT PRIMARY KEY, n INT, name TEXT);");
}

static void insert_rows(int rows) {
    char sql[128];

    for (int i = 0; i < rows; i++) {
        snprintf(sql, sizeof(sql),
                 "INSERT INTO t VALUES (%d, %d, 'customer number %d');",
                 2 * i, i, i);
        run(sql);
    }
}

/* Look up every row once, in an order that jumps around the table. */
static int look_up_rows(int rows, int offset) {
    char sql[128];
    int found = 0;

    for (int i = 0; i < rows; i++) {
        snprintf(sql, sizeof(sql), "SELECT * FROM t WHERE id = %d;",
                 (int)((int64_t)i * 7919 % rows) * 2 + offset);
        found += select_rows(sql);
    }

    return found;
}

static void benchmark_autocommit(int rows) {
    create_database();
    start();
    insert_rows(rows);
    stop("Insert, one commit per row", rows, rows);
    CHECK(select_rows("SELECT * FROM t;") == rows);
    CHECK(database_close(&db) == 0);
}

static void benchmark_main(int rows) {
    char sql[128];
    int found = 0;

    create_database();

    start();
    run("BEGIN;");
    insert_rows(rows);
    run("COMMIT;");
    stop("Insert, one transaction", rows, rows);

    start();
    CHECK(database_close(&db) == 0);
    stop("Close (checkpoint)", rows, 1);

    start();
    CHECK(database_open(&db, BENCH_DB) == 0);
    stop("Open after a clean close", rows, 1);

    start();
    CHECK(look_up_rows(rows, 0) == rows);
    stop("Look up existing keys", rows, rows);

    start();
    CHECK(look_up_rows(rows, 1) == 0);
    stop("Look up missing keys", rows, rows);

    CHECK(pager_set_pool_size(&db.pager, SMALL_POOL) == 0);
    start();
    CHECK(look_up_rows(rows, 0) == rows);
    stop("Look up existing keys, 8-page buffer pool", rows, rows);
    CHECK(pager_set_pool_size(
        &db.pager, BUFFER_POOL_DEFAULT_FRAMES) == 0);

    /* Without an index on n, each of these reads the whole table. */
    start();
    for (int i = 0; i < 20; i++) {
        snprintf(sql, sizeof(sql), "SELECT * FROM t WHERE n = %d;",
                 i * (rows / 20));
        found += select_rows(sql);
    }
    stop("Look up by a column without an index", rows, 20);
    CHECK(found == 20);

    start();
    for (int i = 0; i < 20; i++) {
        CHECK(select_rows("SELECT * FROM t;") == rows);
    }
    stop("Full table scan", rows, 20);

    start();
    run("BEGIN;");
    for (int i = 0; i < rows; i++) {
        snprintf(sql, sizeof(sql), "UPDATE t SET n = %d WHERE id = %d;",
                 -i - 1, 2 * i);
        run(sql);
    }
    run("COMMIT;");
    stop("Update by key, one transaction", rows, rows);
    CHECK(select_rows("SELECT id FROM t WHERE n < 0;") == rows);

    start();
    run("BEGIN;");
    for (int i = 0; i < rows; i++) {
        snprintf(sql, sizeof(sql), "DELETE FROM t WHERE id = %d;", 2 * i);
        run(sql);
    }
    run("COMMIT;");
    stop("Delete by key, one transaction", rows, rows);
    CHECK(select_rows("SELECT * FROM t;") == 0);

    CHECK(database_close(&db) == 0);
}

/* A process commits and then stops without closing the database. */
static void benchmark_recovery(int rows) {
    fflush(stdout);

    pid_t child = fork();
    int status;

    CHECK(child >= 0);

    if (child == 0) {
        create_database();
        transaction_set_checkpoint_size(&db, UINT64_MAX);
        run("BEGIN;");
        insert_rows(rows);
        run("COMMIT;");
        _exit(0);
    }

    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    start();
    CHECK(database_open(&db, BENCH_DB) == 0);
    stop("Open after a crash (recovery)", rows, 1);
    CHECK(db.recovery.committed == 2);
    CHECK(select_rows("SELECT * FROM t;") == rows);
    CHECK(database_close(&db) == 0);
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : DEFAULT_ROUNDS;

    if (argc > 2 || rounds < 1 || rounds > MAX_ROUNDS) {
        fprintf(stderr, "Usage: %s [rounds, 1-%d]\n", argv[0], MAX_ROUNDS);
        return 1;
    }

    /* Statements report to stdout, which would distort the results. */
    FILE *out = fdopen(dup(STDOUT_FILENO), "w");
    CHECK(out != NULL && freopen("/dev/null", "w", stdout) != NULL);

    disk_set_observer(count_operation, NULL);

    for (current_round = 0; current_round < rounds; current_round++) {
        fprintf(stderr, "Round %d of %d\n", current_round + 1, rounds);
        result_count = 0;

        benchmark_autocommit(1000);

        for (int rows = 1000; rows <= 10000; rows *= 10) {
            benchmark_main(rows);
            benchmark_recovery(rows);
        }
    }

    print_results(out, rounds);
    fclose(out);
    remove(BENCH_DB);
    remove(BENCH_WAL);

    return 0;
}
