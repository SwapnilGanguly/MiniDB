/*
 * Integration and edge-case tests.
 *
 * The first part runs the real minidb program, the way a user would.
 * The second part checks limits, and that damaged database files are
 * handled without a crash or an endless loop.
 */
#define _DEFAULT_SOURCE

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "btree.h"
#include "catalog.h"
#include "database.h"
#include "disk.h"
#include "execution.h"
#include "heap.h"
#include "tokenizer.h"

#define TEST_DB "data/integration_test.db"
#define TEST_WAL TEST_DB "-wal"
#define INPUT_FILE "data/integration_input.sql"
#define OUTPUT_FILE "data/integration_output.txt"

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            printf("FAIL: line %d: %s\n", __LINE__, #condition);      \
            fflush(stdout);                                           \
            exit(1);                                                  \
        }                                                             \
    } while (0)

static void remove_database(void) {
    remove(TEST_DB);
    remove(TEST_WAL);
}

/* ------------------------------------------------------------------
 * The minidb program
 * ------------------------------------------------------------------ */

static char output[1 << 20];

/* Run a shell command. Its output is stored; returns the exit code. */
static int run_program(const char *command) {
    fflush(stdout);

    int status = system(command);
    FILE *file = fopen(OUTPUT_FILE, "rb");

    CHECK(file != NULL);
    output[fread(output, 1, sizeof(output) - 1, file)] = '\0';
    fclose(file);
    CHECK(status != -1 && WIFEXITED(status));

    return WEXITSTATUS(status);
}

static int shell_bytes(const char *input, size_t length) {
    FILE *file = fopen(INPUT_FILE, "wb");

    CHECK(file != NULL && fwrite(input, 1, length, file) == length);
    CHECK(fclose(file) == 0);

    /* 124 is the exit code of `timeout` for a program that hangs. */
    int code = run_program("timeout 20 ./minidb " TEST_DB
                           " < " INPUT_FILE " > " OUTPUT_FILE " 2>&1");

    if (code != 0 && code != 1) {
        printf("FAIL: exit code %d, output:\n%s\n", code, output);
        exit(1);
    }

    return code;
}

/* Start minidb, run statements, leave. Returns 1 if any of them failed. */
static int shell(const char *input) {
    return shell_bytes(input, strlen(input));
}

static int printed(const char *text) {
    return strstr(output, text) != NULL;
}

/* The seven workflows of the project plan, each with restarts. */
static void test_workflows(void) {
    remove_database();

    /* 1: Basic operation */
    CHECK(shell("CREATE TABLE students (id INT, name TEXT);\n"
                "INSERT INTO students VALUES (1, 'Swapnil');\n"
                "SELECT * FROM students;\n") == 0);
    CHECK(printed("| 1  | Swapnil |") && printed("1 row returned."));

    /* 2: Multiple tables */
    CHECK(shell("CREATE TABLE employees (id INT, salary INT);\n"
                "INSERT INTO employees VALUES (1, 50000);\n"
                "SELECT * FROM students;\n"
                "SELECT * FROM employees;\n") == 0);
    CHECK(printed("| 1  | Swapnil |") && printed("| 1  | 50000  |"));

    /* 3: Persistence */
    CHECK(access(TEST_WAL, F_OK) != 0);
    CHECK(shell(".tables\nSELECT * FROM students;\n"
                "SELECT * FROM employees;\n") == 0);
    CHECK(printed("students\n") && printed("employees\n"));
    CHECK(printed("| 1  | Swapnil |") && printed("| 1  | 50000  |"));

    /* 4: UPDATE */
    CHECK(shell("UPDATE students SET name = 'Amit' WHERE id = 1;\n") == 0);
    CHECK(shell("SELECT * FROM students;\n") == 0);
    CHECK(printed("| 1  | Amit |") && !printed("Swapnil"));

    /* 5: DELETE */
    CHECK(shell("DELETE FROM students WHERE id = 1;\n") == 0);
    CHECK(shell("SELECT * FROM students;\n") == 0);
    CHECK(printed("0 rows returned.") && !printed("Amit"));

    /* 6: Rollback, both explicit and by leaving without COMMIT */
    CHECK(shell("BEGIN;\nINSERT INTO students VALUES (2, 'Rahul');\n"
                "SELECT * FROM students;\nROLLBACK;\n"
                "SELECT * FROM students;\n") == 0);
    CHECK(printed("Rahul") && printed("0 rows returned."));
    shell("BEGIN;\nINSERT INTO students VALUES (2, 'Rahul');\n");
    CHECK(shell("SELECT * FROM students;\n") == 0);
    CHECK(printed("0 rows returned."));

    printf("PASS: Workflows 1-6 through the minidb program\n");
}

/* Workflow 7: kill minidb in the middle of a transaction. */
static void test_crash_workflow(void) {
    int input[2];
    int result[2];

    CHECK(pipe(input) == 0 && pipe(result) == 0);
    fflush(stdout);

    pid_t child = fork();
    CHECK(child >= 0);

    if (child == 0) {
        dup2(input[0], STDIN_FILENO);
        dup2(result[1], STDOUT_FILENO);
        dup2(result[1], STDERR_FILENO);
        close(input[0]);
        close(input[1]);
        close(result[0]);
        close(result[1]);
        execl("./minidb", "minidb", TEST_DB, (char *)NULL);
        _exit(127);
    }

    close(input[0]);
    close(result[1]);

    /* The unknown command reports on unbuffered stderr: all has run. */
    const char *statements =
        "INSERT INTO students VALUES (3, 'Committed');\n"
        "BEGIN;\n"
        "INSERT INTO students VALUES (4, 'Uncommitted');\n"
        "UPDATE employees SET salary = 0;\n"
        ".marker\n";
    CHECK(write(input[1], statements, strlen(statements)) ==
          (ssize_t)strlen(statements));

    size_t length = 0;
    ssize_t count;

    alarm(30);
    output[0] = '\0';
    while (!printed("Unknown command: .marker") &&
           (count = read(result[0], output + length,
                         sizeof(output) - 1 - length)) > 0) {
        length += (size_t)count;
        output[length] = '\0';
    }
    alarm(0);
    CHECK(printed("Unknown command: .marker"));

    CHECK(kill(child, SIGKILL) == 0);
    CHECK(waitpid(child, NULL, 0) == child);
    close(input[1]);
    close(result[0]);

    CHECK(access(TEST_WAL, F_OK) == 0);
    CHECK(shell("SELECT * FROM students;\nSELECT * FROM employees;\n") == 0);
    CHECK(printed("not closed properly"));
    CHECK(printed("| 3  | Committed |") && !printed("Uncommitted"));
    CHECK(printed("| 1  | 50000  |"));

    CHECK(shell("SELECT * FROM students;\n") == 0);
    CHECK(!printed("not closed properly") && printed("Committed"));

    printf("PASS: Workflow 7: crash and recovery of the minidb program\n");
}

static void expect_error(const char *input, const char *message, int line) {
    if (shell(input) != 1 || !printed(message)) {
        printf("FAIL: line %d: expected \"%s\", got:\n%s\n",
               line, message, output);
        exit(1);
    }
}

#define EXPECT_ERROR(input, message) expect_error(input, message, __LINE__)

static void test_shell_input(void) {
    remove_database();
    CHECK(shell("CREATE TABLE t (id INT PRIMARY KEY, s TEXT);") == 0);

    /* Errors are reported, and the following statements still run. */
    EXPECT_ERROR("SELEC * FROM t;\nINSERT INTO t VALUES (1, 'one');",
                 "Syntax error");
    CHECK(printed("1 record inserted."));
    EXPECT_ERROR("INSERT INTO nonexistent VALUES (1);", "nonexistent");
    EXPECT_ERROR("SELECT * FROM nonexistent;", "nonexistent");
    EXPECT_ERROR("CREATE TABLE t (id INT);", "Could not create table");
    EXPECT_ERROR("INSERT INTO t VALUES ('wrong type', 'x');", "Error");
    EXPECT_ERROR("INSERT INTO t VALUES (5);", "Error");
    EXPECT_ERROR("INSERT INTO t VALUES (1, 'again');", "Duplicate");
    EXPECT_ERROR("SELECT * FROM t WHERE s = 'never closed;", "Error");
    EXPECT_ERROR("SELECT * FROM t WHERE id = ;", "Syntax error");
    EXPECT_ERROR("SELECT * FROM t WHERE id # 1;", "Error");
    EXPECT_ERROR("COMMIT;", "No transaction is active");
    EXPECT_ERROR("BEGIN; BEGIN; COMMIT;", "already active");
    EXPECT_ERROR(".nonsense", "Unknown command");
    EXPECT_ERROR(".schema nonexistent", "does not exist");

    /* Empty statements and empty input are fine. */
    CHECK(shell("") == 0);
    CHECK(shell(";;  ;\n\n ; \n") == 0);

    /* Layout: several statements per line, or one over several lines. */
    CHECK(shell("insert into t values (2, 'a;b'); SELECT\n*\nFROM t\n"
                "WHERE id = 2;") == 0);
    CHECK(printed("a;b"));
    CHECK(shell("INSERT INTO t VALUES (3, 'two\nlines');\r\n"
                "SELECT * FROM t WHERE s = 'two\nlines'") == 0);
    CHECK(printed("1 row returned."));
    CHECK(shell(".exit\nDELETE FROM t;\n") == 0);
    CHECK(shell("SELECT * FROM t;") == 0 && printed("3 rows returned."));

    /* A NUL byte must not silently hide what follows it. */
    const char with_nul[] = "SELECT * FROM t;\0 DELETE FROM t;\n"
                            "SELECT * FROM t WHERE id = 1;\n";
    CHECK(shell_bytes(with_nul, sizeof(with_nul) - 1) == 1);
    CHECK(printed("NUL byte") && printed("1 row returned."));

    /* Far too long a statement */
    size_t size = 300000;
    char *input = malloc(size);
    CHECK(input != NULL);
    memset(input, 'x', size);
    memcpy(input, "SELECT ", 7);
    input[size - 1] = ';';
    CHECK(shell_bytes(input, size) == 1);
    memset(input, '(', size - 1);
    CHECK(shell_bytes(input, size) == 1);
    free(input);

    printf("PASS: Shell input and error messages\n");
}

static void write_file(const char *name, const void *data, size_t size) {
    FILE *file = fopen(name, "wb");

    CHECK(file != NULL && fwrite(data, 1, size, file) == size);
    CHECK(fclose(file) == 0);
}

static void test_unusable_files(void) {
    static unsigned char page[2 * MINIDB_PAGE_SIZE];

    /* Files that are not a database must be refused and left alone. */
    for (size_t size = 0; size <= sizeof(page); size += 2048) {
        remove_database();
        memset(page, 'x', sizeof(page));
        write_file(TEST_DB, page, size);
        EXPECT_ERROR("CREATE TABLE t (id INT);", "Could not open database");

        FILE *file = fopen(TEST_DB, "rb");
        CHECK(file != NULL);
        size_t count = 0;
        for (int c; (c = fgetc(file)) != EOF; count++) {
            CHECK(c == 'x');
        }
        CHECK(count == size);
        fclose(file);
    }

    remove_database();
    CHECK(run_program("./minidb data > " OUTPUT_FILE " 2>&1 < /dev/null")
          == 1);
    CHECK(run_program("./minidb data/missing/x.db > " OUTPUT_FILE
                      " 2>&1 < /dev/null") == 1);
    CHECK(run_program("./minidb a b > " OUTPUT_FILE " 2>&1 < /dev/null")
          == 1);
    CHECK(printed("Usage"));

    printf("PASS: Files that are not a database\n");
}

/* ------------------------------------------------------------------
 * Limits
 * ------------------------------------------------------------------ */

static Database db;

/* Returns -1 if the statement is rejected at any stage. */
static int run(const char *sql) {
    static Token tokens[512];
    static SQLStatement statement;
    size_t count;
    char error[256];

    if (tokenize(sql, tokens, 512, &count) != 0 ||
        parse_tokens(
            tokens, count, &statement, error, sizeof(error)) != 0) {
        return -1;
    }

    return execute_statement(&db, &statement);
}

static int count_row(void *context, const SQLValue *values, size_t count) {
    (void)values;
    (void)count;
    (*(int *)context)++;

    return 0;
}

/* Returns -1 if the table cannot be read. */
static int count_rows(const char *table) {
    static SelectStatement select;
    int rows = 0;

    select.select_all = 1;
    strcpy(select.table_name, table);

    return execute_select(&db, &select, count_row, &rows) == 0 ? rows : -1;
}

static void reopen(void) {
    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);
}

static void create_with_columns(char *sql, const char *name, int columns) {
    sprintf(sql, "CREATE TABLE %s (c0 INT", name);

    for (int i = 1; i < columns; i++) {
        sprintf(sql + strlen(sql), ", c%d INT", i);
    }

    strcat(sql, ");");
}

static void test_limits(void) {
    char sql[2048];
    char name[SQL_MAX_NAME_LENGTH + 1];
    char text[SQL_MAX_VALUE_LENGTH + 1];

    remove_database();
    CHECK(database_create(&db, TEST_DB) == 0);

    create_with_columns(sql, "most", SQL_MAX_COLUMNS);
    CHECK(run(sql) == 0);
    create_with_columns(sql, "toomany", SQL_MAX_COLUMNS + 1);
    CHECK(run(sql) != 0);

    /* Names: 63 characters are allowed, 64 are not. */
    memset(name, 'n', sizeof(name));
    name[SQL_MAX_NAME_LENGTH] = '\0';
    sprintf(sql, "CREATE TABLE %s (id INT);", name);
    CHECK(run(sql) != 0);
    sprintf(sql, "CREATE TABLE ok (%s INT);", name);
    CHECK(run(sql) != 0);
    name[SQL_MAX_NAME_LENGTH - 1] = '\0';
    sprintf(sql, "CREATE TABLE %s (%s TEXT);", name, name);
    CHECK(run(sql) == 0);

    /* Strings: 255 characters are allowed, 256 are not. */
    memset(text, 't', sizeof(text));
    text[SQL_MAX_VALUE_LENGTH] = '\0';
    sprintf(sql, "INSERT INTO %s VALUES ('%s');", name, text);
    CHECK(run(sql) != 0);
    text[SQL_MAX_VALUE_LENGTH - 1] = '\0';
    sprintf(sql, "INSERT INTO %s VALUES ('%s');", name, text);
    CHECK(run(sql) == 0);

    /* WHERE: 8 conditions are allowed, 9 are not. */
    strcpy(sql, "DELETE FROM most WHERE c0 = 1");
    for (int i = 1; i < SQL_MAX_CONDITIONS; i++) {
        strcat(sql, " OR c0 = 1");
    }
    CHECK(run(strcat(sql, ";")) == 0);
    sql[strlen(sql) - 1] = '\0';
    CHECK(run(strcat(sql, " OR c0 = 1;")) != 0);

    /* More tables than fit on two catalog pages */
    int tables = 2 * CATALOG_MAX_TABLES_PER_PAGE + 5;
    for (int i = 0; i < tables; i++) {
        sprintf(sql, "CREATE TABLE table%d (id INT PRIMARY KEY);", i);
        CHECK(run(sql) == 0);
        for (int row = 0; row < i % 5; row++) {
            sprintf(sql, "INSERT INTO table%d VALUES (%d);", i, row);
            CHECK(run(sql) == 0);
        }
    }
    CHECK(run("CREATE TABLE table0 (id INT);") != 0);
    sprintf(sql, "CREATE TABLE table%d (id INT);", tables - 1);
    CHECK(run(sql) != 0);

    reopen();
    CHECK(count_rows(name) == 1 && count_rows("most") == 0);
    for (int i = 0; i < tables; i++) {
        sprintf(sql, "table%d", i);
        CHECK(count_rows(sql) == i % 5);
    }

    /* More record pages than one heap directory page can list */
    CHECK(run("CREATE TABLE big (id INT PRIMARY KEY, a TEXT, b TEXT, "
              "c TEXT, d TEXT, e TEXT, f TEXT, g TEXT, h TEXT, i TEXT);")
          == 0);
    int rows = HEAP_DIRECTORY_MAX_ENTRIES + 50; /* One row per page */
    char *insert = malloc(4096);
    CHECK(insert != NULL);
    CHECK(run("BEGIN;") == 0);
    for (int i = 0; i < rows; i++) {
        sprintf(insert, "INSERT INTO big VALUES (%d", i);
        for (int column = 0; column < 9; column++) {
            sprintf(insert + strlen(insert), ", '%s'", text);
        }
        CHECK(run(strcat(insert, ");")) == 0);
    }
    free(insert);
    CHECK(run("COMMIT;") == 0);
    reopen();
    CHECK(count_rows("big") == rows);
    uint32_t pages = db.pager.page_count;
    CHECK(pages > HEAP_DIRECTORY_MAX_ENTRIES);

    sprintf(sql, "UPDATE big SET a = 'short' WHERE id > %d;", rows - 20);
    CHECK(run(sql) == 0);
    sprintf(sql, "DELETE FROM big WHERE id < %d;", rows - 10);
    CHECK(run(sql) == 0);
    reopen();
    CHECK(count_rows("big") == 10);
    CHECK(database_close(&db) == 0);

    printf("PASS: Limits of names, values, columns and tables\n");
}

/* ------------------------------------------------------------------
 * Damaged database files
 * ------------------------------------------------------------------ */

static unsigned char *original;
static unsigned char *damaged;
static size_t file_size;

static void put_uint32(size_t offset, uint32_t value) {
    for (int i = 0; i < 4; i++) {
        damaged[offset + (size_t)i] = (unsigned char)(value >> (8 * i));
    }
}

static uint32_t get_uint32(size_t offset) {
    uint32_t value = 0;

    for (int i = 0; i < 4; i++) {
        value |= (uint32_t)original[offset + (size_t)i] << (8 * i);
    }

    return value;
}

static void build_original(void) {
    char sql[512];

    remove_database();
    CHECK(database_create(&db, TEST_DB) == 0);
    CHECK(run("CREATE TABLE a (id INT PRIMARY KEY, v INT, t TEXT);") == 0);
    CHECK(run("CREATE TABLE b (x INT, y TEXT);") == 0);
    CHECK(run("BEGIN;") == 0);
    for (int i = 0; i < 1200; i++) {
        sprintf(sql, "INSERT INTO a VALUES (%d, %d, '%0*d');",
                i * 37 % 1200, i, 1 + i % 90, 7);
        CHECK(run(sql) == 0);
    }
    for (int i = 0; i < 200; i++) {
        sprintf(sql, "INSERT INTO b VALUES (%d, '%0*d');", i, 1 + i, 7);
        CHECK(run(sql) == 0);
    }
    CHECK(run("DELETE FROM a WHERE id > 800;") == 0);
    CHECK(run("COMMIT;") == 0);
    CHECK(db.pager.free_list_page_id != 0);
    CHECK(database_close(&db) == 0);

    FILE *file = fopen(TEST_DB, "rb");
    CHECK(file != NULL && fseek(file, 0, SEEK_END) == 0);
    file_size = (size_t)ftell(file);
    rewind(file);
    original = malloc(file_size);
    damaged = malloc(file_size);
    CHECK(original != NULL && damaged != NULL);
    CHECK(fread(original, 1, file_size, file) == file_size);
    fclose(file);
}

/* Returns 0 if the damaged file can be opened. */
static int open_damaged(void) {
    remove_database();
    write_file(TEST_DB, damaged, file_size);
    memcpy(damaged, original, file_size);

    return database_open(&db, TEST_DB);
}

/* Use everything. Results do not matter, but it must come to an end. */
static void use_damaged(void) {
    static const char *statements[] = {
        "SELECT * FROM a WHERE id = 5;",
        "INSERT INTO a VALUES (5000, 1, 'q');",
        "INSERT INTO b VALUES (1, 'q');",
        "UPDATE a SET v = 1, t = 'a text that is longer' WHERE id < 200;",
        "DELETE FROM a WHERE id > 100;",
        "DELETE FROM b WHERE x > 10;",
        "CREATE TABLE c (id INT);",
        "INSERT INTO c VALUES (1);"
    };

    count_rows("a");
    count_rows("b");

    for (size_t i = 0; i < sizeof(statements) / sizeof(*statements); i++) {
        run(statements[i]);
    }

    database_close(&db);
}

static int ignore_table(const TableMetadata *metadata, void *context) {
    (void)metadata;
    (void)context;

    return 0;
}

static void test_damaged_links(void) {
    TableMetadata a;
    uint32_t directory;
    size_t page;

    /* An endless loop ends the test through SIGALRM. */
    alarm(30);

    memcpy(damaged, original, file_size);
    CHECK(open_damaged() == 0);
    CHECK(catalog_find_table(&db, "a", &a) == 0);
    CHECK(catalog_get_heap_directory(
              &db, a.schema_page_id, &directory) == 0);
    uint32_t catalog = db.catalog_root_page_id;
    uint32_t free_page = db.pager.free_list_page_id;
    uint32_t leaf = a.btree_root_page_id;
    CHECK(count_rows("a") == 801);
    CHECK(database_close(&db) == 0);

    /* Catalog page that links to itself: as it is, and when full */
    page = (size_t)catalog * MINIDB_PAGE_SIZE;
    for (int full = 0; full <= 1; full++) {
        put_uint32(page + 12, catalog);
        if (full) {
            put_uint32(page + 8, CATALOG_MAX_TABLES_PER_PAGE);
        }
        CHECK(open_damaged() == 0);
        CHECK(run("SELECT * FROM unknown;") != 0);
        CHECK(!full || run("CREATE TABLE c (id INT);") != 0);
        CHECK(catalog_list_tables(&db, ignore_table, NULL) != 0);
        CHECK(catalog_update_table_root(&db, "unknown", 1) != 0);
        use_damaged();
    }

    /* Heap directory that links to itself and lists no page */
    page = (size_t)directory * MINIDB_PAGE_SIZE;
    put_uint32(page + 8, 0);
    put_uint32(page + 12, directory);
    CHECK(open_damaged() == 0);
    CHECK(run("INSERT INTO a VALUES (5000, 1, 'q');") != 0);
    CHECK(run("DELETE FROM a WHERE id = 1;") != 0);
    CHECK(count_rows("a") == 801);
    use_damaged();

    /* Free page that links to itself: must not be handed out forever */
    put_uint32((size_t)free_page * MINIDB_PAGE_SIZE + 8, free_page);
    CHECK(open_damaged() == 0);
    use_damaged();

    /* First leaf of the index: swap two keys, then link it to itself */
    while (original[(size_t)leaf * MINIDB_PAGE_SIZE +
                    BTREE_NODE_TYPE_OFFSET] != BTREE_LEAF_NODE) {
        BTreeInternalNode node;
        CHECK(btree_internal_node_deserialize(
                  original + (size_t)leaf * MINIDB_PAGE_SIZE, &node) == 0);
        leaf = node.children[0];
    }

    BTreeLeafNode node;
    page = (size_t)leaf * MINIDB_PAGE_SIZE;
    CHECK(btree_leaf_node_deserialize(original + page, &node) == 0);
    uint32_t key = node.keys[3];
    node.keys[3] = node.keys[4];
    node.keys[4] = key;
    CHECK(btree_leaf_node_serialize(&node, damaged + page) == 0);
    CHECK(open_damaged() == 0);
    CHECK(count_rows("a") == -1);
    use_damaged();

    CHECK(btree_leaf_node_deserialize(original + page, &node) == 0);
    node.next_leaf_page_id = leaf;
    CHECK(btree_leaf_node_serialize(&node, damaged + page) == 0);
    CHECK(open_damaged() == 0);
    CHECK(count_rows("a") == -1);
    use_damaged();

    /* A table name and a column name without an end */
    page = (size_t)a.schema_page_id * MINIDB_PAGE_SIZE;
    for (size_t name = 12; name <= 76; name += 64) {
        memset(damaged + page + name, 'x', SQL_MAX_NAME_LENGTH);
        CHECK(open_damaged() == 0);
        CHECK(count_rows("a") == -1);
        use_damaged();
    }

    /* Header fields that point outside the file */
    static const int fields[] = {
        HEADER_VERSION_OFFSET, HEADER_PAGE_SIZE_OFFSET,
        HEADER_PAGE_COUNT_OFFSET, HEADER_ROOT_PAGE_ID_OFFSET,
        HEADER_CATALOG_ROOT_PAGE_ID_OFFSET, HEADER_FREE_LIST_PAGE_ID_OFFSET
    };

    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++) {
        put_uint32((size_t)fields[i], 0xFFFFFFFF);
        CHECK(open_damaged() != 0);
    }

    put_uint32(HEADER_PAGE_COUNT_OFFSET, 0);
    CHECK(open_damaged() != 0);

    size_t full_size = file_size;
    file_size -= 1;
    CHECK(open_damaged() != 0);
    file_size = full_size;

    alarm(0);
    printf("PASS: Damaged links are reported\n");
}

static void test_random_damage(void) {
    uint32_t pages = (uint32_t)(file_size / MINIDB_PAGE_SIZE);
    int opened = 0;
    int rounds = 250;

    CHECK(get_uint32(HEADER_PAGE_COUNT_OFFSET) <= pages);
    memcpy(damaged, original, file_size);
    srand(20270101);

    for (int round = 0; round < rounds; round++) {
        int changes = 1 + rand() % 3;

        while (changes-- > 0) {
            size_t page =
                (size_t)((uint32_t)rand() % pages) * MINIDB_PAGE_SIZE;
            size_t other =
                (size_t)((uint32_t)rand() % pages) * MINIDB_PAGE_SIZE;
            static const unsigned char bytes[] = { 0, 1, 127, 128, 255 };

            switch (rand() % 4) {
                case 0:
                    damaged[page + (size_t)(rand() % 64)] ^=
                        (unsigned char)(1 << rand() % 8);
                    break;
                case 1:
                    damaged[page + (size_t)(rand() % MINIDB_PAGE_SIZE)] =
                        bytes[rand() % 5];
                    break;
                case 2:
                    put_uint32(page + (size_t)(rand() % 16) * 4,
                               (uint32_t)rand() % (pages + 1));
                    break;
                default:
                    memcpy(damaged + page, original + other,
                           MINIDB_PAGE_SIZE);
            }
        }

        alarm(20);
        if (open_damaged() == 0) {
            opened++;
            use_damaged();
        }
        alarm(0);
    }

    CHECK(opened > rounds / 2);
    free(original);
    free(damaged);
    printf("PASS: %d randomly damaged files, %d of them opened\n",
           rounds, opened);
}

int main(void) {
    test_workflows();
    test_crash_workflow();
    test_shell_input();
    test_unusable_files();

    /* Many commits; power failures are covered by test_recovery. */
    disk_set_observer(disk_skip_syncs, NULL);
    test_limits();
    build_original();
    test_damaged_links();
    test_random_damage();

    remove_database();
    remove(INPUT_FILE);
    remove(OUTPUT_FILE);
    printf("\nALL INTEGRATION TESTS PASSED!\n");

    return 0;
}
