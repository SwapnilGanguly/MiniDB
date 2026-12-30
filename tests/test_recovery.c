/*
 * Tests the write-ahead log and crash recovery.
 *
 * The main test records every write, truncation and sync during a random
 * workload. For every point in that history it then builds the files
 * that a crash at that moment could leave behind, recovers, and checks
 * that exactly the committed transactions are there.
 */
#define _DEFAULT_SOURCE

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "btree.h"
#include "catalog.h"
#include "database.h"
#include "disk.h"
#include "execution.h"
#include "tokenizer.h"
#include "transaction.h"
#include "wal.h"

#define TEST_DB "data/recovery_test.db"
#define TEST_WAL TEST_DB "-wal"
#define CRASH_DB "data/recovery_crash.db"
#define CRASH_WAL CRASH_DB "-wal"

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            printf("FAIL: line %d: %s\n", __LINE__, #condition);      \
            fflush(stdout);                                           \
            _exit(1);                                                 \
        }                                                             \
    } while (0)

static int run(Database *db, const char *sql) {
    static Token tokens[64];
    static SQLStatement statement;
    size_t count;
    char error[128];

    CHECK(tokenize(sql, tokens, 64, &count) == 0);
    CHECK(parse_tokens(
        tokens, count, &statement, error, sizeof(error)) == 0);

    return execute_statement(db, &statement);
}

static int file_exists(const char *filename) {
    return access(filename, F_OK) == 0;
}

/* ------------------------------------------------------------------
 * Files in memory
 * ------------------------------------------------------------------ */

typedef struct {
    unsigned char *data;
    size_t size;
    size_t capacity;
} FileImage;

static void image_resize(FileImage *image, size_t size) {
    if (size > image->capacity) {
        image->capacity = size * 2;
        image->data = realloc(image->data, image->capacity);
        CHECK(image->data != NULL);
    }

    if (size > image->size) {
        memset(image->data + image->size, 0, size - image->size);
    }

    image->size = size;
}

static void image_write(
    FileImage *image,
    size_t offset,
    const unsigned char *data,
    size_t length
) {
    if (offset + length > image->size) {
        image_resize(image, offset + length);
    }

    memcpy(image->data + offset, data, length);
}

static void image_copy(FileImage *target, const FileImage *source) {
    image_resize(target, 0);
    image_resize(target, source->size);

    if (source->size > 0) {
        memcpy(target->data, source->data, source->size);
    }
}

static void image_load(FileImage *image, const char *filename) {
    FILE *file = fopen(filename, "rb");
    CHECK(file != NULL && fseek(file, 0, SEEK_END) == 0);
    long size = ftell(file);
    CHECK(size >= 0);
    image_resize(image, (size_t)size);
    rewind(file);
    CHECK(fread(image->data, 1, image->size, file) == image->size);
    fclose(file);
}

static void image_save(const FileImage *image, const char *filename) {
    FILE *file = fopen(filename, "wb");
    CHECK(file != NULL);
    CHECK(fwrite(image->data, 1, image->size, file) == image->size);
    CHECK(fclose(file) == 0);
}

/* ------------------------------------------------------------------
 * Recording of disk operations
 * ------------------------------------------------------------------ */

enum { DATABASE_FILE, WAL_FILE, FILE_COUNT };

typedef struct {
    DiskOperation operation;
    int file;
    size_t offset;
    size_t length;
    unsigned char *data;

    /* Commits finished before, and started before, this operation. */
    int finished;
    int started;
} Event;

static Event *events;
static size_t event_count;
static size_t event_capacity;
static int recording_fd;
static int commits_finished;
static int commits_started;

static int record_event(
    void *context,
    DiskOperation operation,
    int fd,
    uint64_t offset,
    const void *data,
    size_t length
) {
    (void)context;

    if (event_count == event_capacity) {
        event_capacity = event_capacity == 0 ? 1024 : event_capacity * 2;
        events = realloc(events, event_capacity * sizeof(*events));
        CHECK(events != NULL);
    }

    Event *event = &events[event_count++];

    event->operation = operation;
    event->file = fd == recording_fd ? DATABASE_FILE : WAL_FILE;
    event->offset = (size_t)offset;
    event->length = length;
    event->data = NULL;
    event->finished = commits_finished;
    event->started = commits_started;

    if (length > 0) {
        event->data = malloc(length);
        CHECK(event->data != NULL);
        memcpy(event->data, data, length);
    }

    return operation == DISK_SYNC;
}

/* ------------------------------------------------------------------
 * Workload with a model of the content after every commit
 * ------------------------------------------------------------------ */

#define KEYS 400
#define TRANSACTIONS 70

/* states[n] is the table after n commits; 0 means the row is absent. */
static short states[TRANSACTIONS + 1][KEYS];

/* The text is derived from the value and has a varying length. */
static void text_for(int value, char *text) {
    int length = value * 7 % 230;

    memset(text, 'a' + value % 26, (size_t)length);
    text[length] = '\0';
}

static void random_statement(Database *db, short *model) {
    int id = rand() % KEYS;
    int value = 1 + rand() % 5000;
    char text[256];
    char sql[512];

    text_for(value, text);

    switch (rand() % 5) {
        case 0:
            snprintf(sql, sizeof(sql),
                     "DELETE FROM r WHERE id >= %d AND id < %d;",
                     id, id + 10);
            CHECK(run(db, sql) == 0);
            for (int i = id; i < id + 10 && i < KEYS; i++) {
                model[i] = 0;
            }
            break;

        case 1:
            snprintf(sql, sizeof(sql),
                     "UPDATE r SET v = %d, t = '%s' "
                     "WHERE id >= %d AND id < %d;",
                     value, text, id, id + 15);
            CHECK(run(db, sql) == 0);
            for (int i = id; i < id + 15 && i < KEYS; i++) {
                model[i] = model[i] ? (short)value : 0;
            }
            break;

        default:
            snprintf(sql, sizeof(sql),
                     "INSERT INTO r VALUES (%d, %d, '%s');",
                     id, value, text);
            CHECK((run(db, sql) == 0) == (model[id] == 0));
            if (model[id] == 0) {
                model[id] = (short)value;
            }
    }
}

static void run_workload(Database *db) {
    short model[KEYS];
    int commits = 0;

    while (commits < TRANSACTIONS) {
        memcpy(model, states[commits], sizeof(model));

        int statements = 1 + rand() % 25;
        int roll_back = rand() % 4 == 0;

        CHECK(run(db, "BEGIN;") == 0);
        while (statements-- > 0) {
            random_statement(db, model);
        }

        if (roll_back) {
            CHECK(run(db, "ROLLBACK;") == 0);
            continue;
        }

        memcpy(states[commits + 1], model, sizeof(model));
        commits_started++;
        CHECK(run(db, "COMMIT;") == 0);
        commits_finished++;
        commits++;
    }
}

/* ------------------------------------------------------------------
 * Checking a recovered database
 * ------------------------------------------------------------------ */

static int collect_row(
    void *context,
    const SQLValue *values,
    size_t value_count
) {
    short *content = context;
    char text[256];
    int64_t id = values[0].data.integer_value;
    int value = (int)values[1].data.integer_value;

    CHECK(value_count == 3 && id >= 0 && id < KEYS);
    text_for(value, text);
    CHECK(strcmp(values[2].data.text_value, text) == 0);
    content[id] = (short)value;

    return 0;
}

static void read_content(Database *db, short *content) {
    static SelectStatement select;
    TableMetadata metadata;

    memset(content, 0, KEYS * sizeof(*content));
    select.select_all = 1;
    strcpy(select.table_name, "r");
    CHECK(execute_select(db, &select, collect_row, content) == 0);

    CHECK(catalog_find_table(db, "r", &metadata) == 0);
    BTree tree = { .db = db, .root_page_id = metadata.btree_root_page_id };
    CHECK(btree_context_validate(&tree) == 0);
}

/* Fails every operation once a number of them have been performed. */
static int operations_left;

static int crash_after_some(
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
    (void)length;

    if (operations_left-- <= 0) {
        return -1;
    }

    return operation == DISK_SYNC;
}

/*
 * Checks that the log is never erased while the database file still has
 * unsynced writes. The log would be the only durable copy of them.
 */
static int database_has_unsynced_writes;

static int check_order(
    void *context,
    DiskOperation operation,
    int fd,
    uint64_t offset,
    const void *data,
    size_t length
) {
    struct stat opened;
    struct stat database;

    (void)context;
    (void)offset;
    (void)data;
    (void)length;

    CHECK(fstat(fd, &opened) == 0 && stat(CRASH_DB, &database) == 0);

    if (opened.st_ino == database.st_ino) {
        database_has_unsynced_writes = operation != DISK_SYNC;
    } else if (operation == DISK_TRUNCATE) {
        CHECK(!database_has_unsynced_writes);
    }

    return operation == DISK_SYNC;
}

static uint64_t total_undone;

static void check_crash_state(const Event *event, int use_afterwards) {
    Database db;
    short content[KEYS];

    /* Sometimes crash again, one or more times, during recovery. */
    while (rand() % 4 == 0) {
        operations_left = rand() % 60;
        disk_set_observer(crash_after_some, NULL);

        if (database_open(&db, CRASH_DB) == 0) {
            database_close(&db);
        }
    }

    database_has_unsynced_writes = 0;
    disk_set_observer(check_order, NULL);
    CHECK(database_open(&db, CRASH_DB) == 0);
    total_undone += db.recovery.undone;
    read_content(&db, content);

    /*
     * Every finished commit must be there. A commit that was in progress
     * may be there completely or not at all.
     */
    int matches = 0;

    for (int n = event->finished; n <= event->started; n++) {
        matches |= memcmp(content, states[n], sizeof(content)) == 0;
    }

    if (!matches) {
        printf("FAIL: wrong content after a crash at event %zu of %zu\n",
               (size_t)(event - events), event_count);
        fflush(stdout);
        _exit(1);
    }

    if (use_afterwards) {
        for (int i = 0; i < 20; i++) {
            random_statement(&db, content);
        }

        short after[KEYS];
        CHECK(database_close(&db) == 0);
        CHECK(database_open(&db, CRASH_DB) == 0);
        read_content(&db, after);
        CHECK(memcmp(content, after, sizeof(after)) == 0);
    }

    CHECK(database_close(&db) == 0);
}

/* How much of the writes since the last sync has reached the disk. */
typedef enum {
    KEEP_ALL,    /* Only the program crashed */
    KEEP_NONE,
    KEEP_SOME,   /* Power failure: any subset, in any order */
    TEAR_SECTORS /* Power failure: each 512-byte sector on its own */
} CrashMode;

static void apply_event(
    FileImage *image,
    const Event *event,
    CrashMode mode
) {
    if (mode == KEEP_NONE || (mode == KEEP_SOME && rand() % 2)) {
        return;
    }

    if (event->operation == DISK_TRUNCATE) {
        if (mode != TEAR_SECTORS || rand() % 2) {
            image_resize(image, event->offset);
        }
        return;
    }

    if (mode != TEAR_SECTORS) {
        image_write(image, event->offset, event->data, event->length);
        return;
    }

    for (size_t start = 0; start < event->length;) {
        size_t length = 512 - (event->offset + start) % 512;

        if (length > event->length - start) {
            length = event->length - start;
        }

        if (rand() % 2) {
            image_write(image, event->offset + start,
                        event->data + start, length);
        }

        start += length;
    }
}

static void test_every_crash_point(void) {
    Database db;
    FileImage durable[FILE_COUNT] = {0}; /* Content at the last sync */
    size_t first_pending[FILE_COUNT] = {0};
    FileImage image = {0};
    const char *names[FILE_COUNT] = { CRASH_DB, CRASH_WAL };
    int checked = 0;

    remove(TEST_DB);
    disk_set_observer(disk_skip_syncs, NULL);
    CHECK(database_create(&db, TEST_DB) == 0);
    CHECK(run(&db, "CREATE TABLE r "
                   "(id INT PRIMARY KEY, v INT, t TEXT);") == 0);
    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);

    /* Few frames force uncommitted pages into the database file. */
    CHECK(pager_set_pool_size(&db.pager, 6) == 0);
    transaction_set_checkpoint_size(&db, 400 * 1024);

    image_load(&durable[DATABASE_FILE], TEST_DB);
    image_load(&durable[WAL_FILE], TEST_WAL);

    srand(20261230);
    recording_fd = fileno(db.pager.file);
    disk_set_observer(record_event, NULL);
    run_workload(&db);
    CHECK(database_close(&db) == 0);

    int checkpoints = 0;
    for (size_t i = 0; i < event_count; i++) {
        checkpoints += events[i].operation == DISK_TRUNCATE;
    }
    CHECK(checkpoints >= 5);

    for (size_t i = 0; i < event_count; i++) {
        for (int round = 0; round < 2; round++) {
            CrashMode mode = round == 0
                ? KEEP_ALL
                : (CrashMode)(KEEP_NONE + rand() % 3);

            /* Without a new write, the first round has been checked. */
            if (round == 0 && events[i].operation == DISK_SYNC) {
                continue;
            }

            for (int file = 0; file < FILE_COUNT; file++) {
                image_copy(&image, &durable[file]);

                for (size_t j = first_pending[file]; j <= i; j++) {
                    if (events[j].file == file &&
                        events[j].operation != DISK_SYNC) {
                        apply_event(&image, &events[j], mode);
                    }
                }

                image_save(&image, names[file]);
            }

            check_crash_state(&events[i], checked % 20 == 0);
            checked++;
        }

        /* A sync makes everything before it durable. */
        if (events[i].operation == DISK_SYNC) {
            int file = events[i].file;

            for (size_t j = first_pending[file]; j < i; j++) {
                if (events[j].file == file &&
                    events[j].operation != DISK_SYNC) {
                    apply_event(&durable[file], &events[j], KEEP_ALL);
                }
            }

            first_pending[file] = i + 1;
        }
    }

    /* Otherwise undoing uncommitted pages was never tested. */
    CHECK(total_undone > 100);

    for (size_t i = 0; i < event_count; i++) {
        free(events[i].data);
    }

    free(events);
    free(durable[DATABASE_FILE].data);
    free(durable[WAL_FILE].data);
    free(image.data);
    disk_set_observer(disk_skip_syncs, NULL);
    remove(TEST_DB);
    remove(CRASH_DB);
    printf("PASS: Recovery after %d simulated crashes "
           "(%d commits, %d checkpoints)\n",
           checked, TRANSACTIONS, checkpoints);
}

/* ------------------------------------------------------------------
 * A real process killed at random moments, with real syncs
 * ------------------------------------------------------------------ */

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

static void test_kill(void) {
    Database db;
    int rows = 0;

    disk_set_observer(NULL, NULL);
    remove(TEST_DB);
    CHECK(database_create(&db, TEST_DB) == 0);
    CHECK(run(&db, "CREATE TABLE k (id INT);") == 0);
    CHECK(database_close(&db) == 0);
    CHECK(!file_exists(TEST_WAL)); /* Not needed after a clean close. */

    for (int round = 0; round < 15; round++) {
        int channel[2];

        CHECK(pipe(channel) == 0);
        fflush(stdout);

        pid_t child = fork();
        CHECK(child >= 0);

        if (child == 0) {
            /* Two rows per transaction, reported after the commit. */
            CHECK(freopen("/dev/null", "w", stdout) != NULL);
            CHECK(database_open(&db, TEST_DB) == 0);

            while (1) {
                CHECK(run(&db, "BEGIN;") == 0);
                CHECK(run(&db, "INSERT INTO k VALUES (1);") == 0);
                CHECK(run(&db, "INSERT INTO k VALUES (2);") == 0);
                CHECK(run(&db, "COMMIT;") == 0);
                CHECK(write(channel[1], "x", 1) == 1);
            }
        }

        close(channel[1]);
        usleep((useconds_t)(20000 + round * 7000));
        CHECK(kill(child, SIGKILL) == 0);
        CHECK(waitpid(child, NULL, 0) == child);

        char byte;
        while (read(channel[0], &byte, 1) == 1) {
            rows += 2;
        }
        close(channel[0]);

        CHECK(database_open(&db, TEST_DB) == 0);
        int actual = count_rows(&db, "k");
        CHECK(database_close(&db) == 0);

        /* One more transaction may have committed but not reported it. */
        CHECK(actual == rows || actual == rows + 2);
        rows = actual;
    }

    CHECK(rows > 0);
    remove(TEST_DB);
    printf("PASS: Killed a process 15 times; all %d rows are there\n",
           rows);
}

/* ------------------------------------------------------------------
 * Damaged, foreign and left-over logs
 * ------------------------------------------------------------------ */

/* Leave a database behind as if the program had crashed after 3 commits. */
static void make_crashed_database(FileImage *database, FileImage *wal) {
    Database db;

    remove(TEST_DB);
    CHECK(database_create(&db, TEST_DB) == 0);
    CHECK(run(&db, "CREATE TABLE d (id INT);") == 0);
    CHECK(run(&db, "INSERT INTO d VALUES (1);") == 0);
    CHECK(run(&db, "INSERT INTO d VALUES (2);") == 0);
    image_load(database, TEST_DB);
    image_load(wal, TEST_WAL);
    CHECK(database_close(&db) == 0);
    remove(TEST_DB);
}

static void test_damaged_logs(void) {
    FileImage database = {0};
    FileImage wal = {0};
    FileImage other_database = {0};
    FileImage other_wal = {0};
    Database db;

    disk_set_observer(disk_skip_syncs, NULL);
    make_crashed_database(&database, &wal);
    make_crashed_database(&other_database, &other_wal);

    /* Nothing had reached the database file, so this uses only the log. */
    image_save(&database, CRASH_DB);
    image_save(&wal, CRASH_WAL);
    CHECK(database_open(&db, CRASH_DB) == 0);
    CHECK(db.recovery.committed == 3 && db.recovery.undone == 0);
    CHECK(count_rows(&db, "d") == 2);
    CHECK(database_close(&db) == 0);

    /* Garbage after the last record is ignored. */
    size_t size = wal.size;
    image_resize(&wal, size + 5000);
    memset(wal.data + size, 0x5A, 5000);
    image_save(&database, CRASH_DB);
    image_save(&wal, CRASH_WAL);
    CHECK(database_open(&db, CRASH_DB) == 0);
    CHECK(count_rows(&db, "d") == 2);
    CHECK(database_close(&db) == 0);

    /* A damaged last transaction is dropped, the others are kept. */
    image_resize(&wal, size);
    wal.data[size - 100] ^= 1;
    image_save(&database, CRASH_DB);
    image_save(&wal, CRASH_WAL);
    CHECK(database_open(&db, CRASH_DB) == 0);
    CHECK(count_rows(&db, "d") == 1);
    CHECK(database_close(&db) == 0);
    wal.data[size - 100] ^= 1;

    /* A log of another database must be neither applied nor erased. */
    image_save(&database, CRASH_DB);
    image_save(&other_wal, CRASH_WAL);
    CHECK(database_open(&db, CRASH_DB) != 0);
    CHECK(file_exists(CRASH_WAL));

    /* The same holds for a log with a damaged header. */
    wal.data[0] ^= 1;
    image_save(&wal, CRASH_WAL);
    CHECK(database_open(&db, CRASH_DB) != 0);
    wal.data[0] ^= 1;
    image_save(&wal, CRASH_WAL);
    CHECK(database_open(&db, CRASH_DB) == 0);
    CHECK(count_rows(&db, "d") == 2);
    CHECK(database_close(&db) == 0);

    /* Deleting only the database must not bring old data back. */
    remove(CRASH_DB);
    image_save(&wal, CRASH_WAL);
    CHECK(database_create(&db, CRASH_DB) == 0);
    CHECK(db.catalog_root_page_id == 0);
    image_load(&database, CRASH_DB);
    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, CRASH_DB) == 0);
    CHECK(db.recovery.committed == 0 && db.catalog_root_page_id == 0);
    CHECK(database_close(&db) == 0);
    remove(CRASH_DB);

    free(database.data);
    free(wal.data);
    free(other_database.data);
    free(other_wal.data);
    printf("PASS: Damaged, foreign and left-over logs\n");
}

int main(void) {
    remove(TEST_WAL);
    remove(CRASH_WAL);

    test_damaged_logs();
    test_every_crash_point();
    test_kill();

    printf("\nALL RECOVERY TESTS PASSED!\n");

    return 0;
}
