/*
 * End-to-end SQL tests: every statement goes through the tokenizer,
 * parser and execution engine, and results are read back with SELECT.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "btree.h"
#include "catalog.h"
#include "database.h"
#include "disk.h"
#include "execution.h"
#include "parser.h"
#include "tokenizer.h"

#define TEST_DB "data/sql_test.db"
#define MAX_TOKENS 256

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            printf("FAIL: line %d: %s\n", __LINE__, #condition);      \
            exit(1);                                                  \
        }                                                             \
    } while (0)

static Database db;

static void parse(const char *sql, SQLStatement *statement) {
    static Token tokens[MAX_TOKENS];
    size_t count;
    char error[256];

    if (tokenize(sql, tokens, MAX_TOKENS, &count) != 0 ||
        parse_tokens(
            tokens, count, statement, error, sizeof(error)) != 0) {
        printf("FAIL: Could not parse: %s\n", sql);
        exit(1);
    }
}

static int run(const char *sql) {
    static SQLStatement statement;

    printf("SQL> %.100s\n", sql);
    parse(sql, &statement);

    return execute_statement(&db, &statement);
}

/* Collects rows as "a,b;c,d;". */
static int append_row(
    void *context,
    const SQLValue *values,
    size_t value_count
) {
    char *output = context;

    for (size_t i = 0; i < value_count; i++) {
        char *end = output + strlen(output);

        if (values[i].type == COLUMN_TYPE_INTEGER) {
            sprintf(end, "%lld", (long long)values[i].data.integer_value);
        } else {
            strcpy(end, values[i].data.text_value);
        }

        strcat(output, i + 1 < value_count ? "," : ";");
    }

    return 0;
}

static void expect_rows(const char *sql, const char *expected, int line) {
    static SQLStatement statement;
    static char output[65536];

    output[0] = '\0';
    parse(sql, &statement);

    if (execute_select(
            &db, &statement.data.select, append_row, output) != 0 ||
        strcmp(output, expected) != 0) {
        printf("FAIL: line %d: %s\n  expected: %s\n  actual:   %s\n",
               line, sql, expected, output);
        exit(1);
    }
}

#define EXPECT_ROWS(sql, expected) expect_rows(sql, expected, __LINE__)

static void reopen(void) {
    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);
}

static void check_table_index(const char *name) {
    TableMetadata metadata;

    CHECK(catalog_find_table(&db, name, &metadata) == 0);

    BTree tree = { .db = &db, .root_page_id = metadata.btree_root_page_id };

    CHECK(btree_context_validate(&tree) == 0);
}

static void test_basic_workflow(void) {
    /* Queries before any table exists. */
    CHECK(run("SELECT * FROM students;") != 0);
    CHECK(run("INSERT INTO students VALUES (1);") != 0);

    CHECK(run("CREATE TABLE students "
              "(id INT PRIMARY KEY, name TEXT, age INT);") == 0);
    CHECK(run("CREATE TABLE employees (id INT, salary INT);") == 0);

    EXPECT_ROWS("SELECT * FROM students;", "");
    CHECK(run("SELECT * FROM students;") == 0);

    CHECK(run("INSERT INTO students VALUES (2, 'Rahul', 23);") == 0);
    CHECK(run("INSERT INTO students VALUES (1, 'Swapnil', 24);") == 0);
    CHECK(run("INSERT INTO students VALUES (-3, 'It''s', 30);") == 0);
    CHECK(run("INSERT INTO employees VALUES (1, 50000);") == 0);
    CHECK(run("INSERT INTO employees VALUES (1, 60000);") == 0);

    reopen();

    EXPECT_ROWS("SELECT * FROM students;",
                "-3,It's,30;1,Swapnil,24;2,Rahul,23;");
    EXPECT_ROWS("SELECT age, name FROM students WHERE id = 1;",
                "24,Swapnil;");
    /* Without a primary key, duplicates are allowed. */
    EXPECT_ROWS("SELECT * FROM employees;", "1,50000;1,60000;");
    CHECK(run("SELECT * FROM students;") == 0);

    printf("PASS: CREATE, INSERT, SELECT and persistence\n");
}

static void test_where(void) {
    CHECK(run("CREATE TABLE n (id INT PRIMARY KEY, v INT, s TEXT);") == 0);

    for (int i = 1; i <= 10; i++) {
        char sql[128];

        snprintf(sql, sizeof(sql),
                 "INSERT INTO n VALUES (%d, %d, '%c');",
                 i, i % 3, 'a' + i);
        CHECK(run(sql) == 0);
    }

    /* Primary key conditions use the index range. */
    EXPECT_ROWS("SELECT id FROM n WHERE id = 5;", "5;");
    EXPECT_ROWS("SELECT id FROM n WHERE id = 11;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id < 3;", "1;2;");
    EXPECT_ROWS("SELECT id FROM n WHERE id <= 3;", "1;2;3;");
    EXPECT_ROWS("SELECT id FROM n WHERE id > 8;", "9;10;");
    EXPECT_ROWS("SELECT id FROM n WHERE id >= 8;", "8;9;10;");
    EXPECT_ROWS("SELECT id FROM n WHERE id > 3 AND id < 6;", "4;5;");
    EXPECT_ROWS("SELECT id FROM n WHERE id > 5 AND id < 5;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id > 5 AND id < 6;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id = 3 AND id = 4;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id >= 3 AND id != 4 AND id <= 5;",
                "3;5;");

    /* Bounds at and beyond the key range. */
    EXPECT_ROWS("SELECT id FROM n WHERE id > 2147483647;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id < -2147483648;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id > 9223372036854775807;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id < -9223372036854775808;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id = 4294967301;", "");
    EXPECT_ROWS("SELECT id FROM n WHERE id < 9223372036854775807 "
                "AND id > -9223372036854775808 AND id < 2;", "1;");

    /* Other columns, and AND/OR precedence. */
    EXPECT_ROWS("SELECT id FROM n WHERE v = 0;", "3;6;9;");
    EXPECT_ROWS("SELECT id FROM n WHERE v <> 0 AND id < 5;", "1;2;4;");
    EXPECT_ROWS("SELECT id FROM n WHERE s >= 'j';", "9;10;");
    EXPECT_ROWS("SELECT id FROM n WHERE id = 1 OR id = 9;", "1;9;");
    EXPECT_ROWS("SELECT id FROM n WHERE id = 1 OR v = 0 AND id > 5;",
                "1;6;9;");

    printf("PASS: WHERE conditions\n");
}

static void test_update_and_delete(void) {
    CHECK(run("UPDATE students SET age = 25 WHERE id = 1;") == 0);
    CHECK(run("UPDATE students SET name = 'A much longer name than before', "
              "age = 26 WHERE id = 2;") == 0);
    CHECK(run("UPDATE students SET age = 1 WHERE id = 999;") == 0);
    reopen();
    EXPECT_ROWS("SELECT * FROM students;",
                "-3,It's,30;1,Swapnil,25;"
                "2,A much longer name than before,26;");

    /* Changing the primary key moves the index entry. */
    CHECK(run("UPDATE students SET id = 10 WHERE id = 1;") == 0);
    EXPECT_ROWS("SELECT id FROM students;", "-3;2;10;");
    EXPECT_ROWS("SELECT name FROM students WHERE id = 10;", "Swapnil;");
    EXPECT_ROWS("SELECT name FROM students WHERE id = 1;", "");
    CHECK(run("UPDATE students SET id = 10, age = 27 WHERE id = 10;") == 0);
    CHECK(run("UPDATE students SET id = 2 WHERE id = 10;") != 0);
    CHECK(run("UPDATE students SET id = 50;") != 0);
    EXPECT_ROWS("SELECT id, age FROM students;", "-3,30;2,26;10,27;");

    /* Updating every row of a table without a primary key. */
    CHECK(run("UPDATE employees SET id = 7;") == 0);
    EXPECT_ROWS("SELECT * FROM employees;", "7,50000;7,60000;");

    CHECK(run("DELETE FROM students WHERE id = 2;") == 0);
    CHECK(run("DELETE FROM students WHERE id = 2;") == 0);
    reopen();
    EXPECT_ROWS("SELECT id FROM students;", "-3;10;");
    CHECK(run("DELETE FROM students;") == 0);
    EXPECT_ROWS("SELECT * FROM students;", "");

    /* Other tables are unaffected, and the table remains usable. */
    EXPECT_ROWS("SELECT * FROM employees;", "7,50000;7,60000;");
    CHECK(run("INSERT INTO students VALUES (10, 'Again', 1);") == 0);
    EXPECT_ROWS("SELECT * FROM students;", "10,Again,1;");

    printf("PASS: UPDATE and DELETE\n");
}

static void test_errors(void) {
    CHECK(run("CREATE TABLE students (id INT);") != 0);
    CHECK(run("CREATE TABLE bad (id INT, id TEXT);") != 0);
    CHECK(run("CREATE TABLE bad (id TEXT PRIMARY KEY);") != 0);
    CHECK(run("CREATE TABLE bad "
              "(a INT PRIMARY KEY, b INT PRIMARY KEY);") != 0);
    CHECK(run("SELECT * FROM bad;") != 0);

    CHECK(run("INSERT INTO students VALUES (1, 'x');") != 0);
    CHECK(run("INSERT INTO students VALUES (1, 'x', 2, 3);") != 0);
    CHECK(run("INSERT INTO students VALUES ('1', 'x', 2);") != 0);
    CHECK(run("INSERT INTO students VALUES (1, 5, 2);") != 0);
    CHECK(run("INSERT INTO students VALUES (10, 'dup', 2);") != 0);
    CHECK(run("INSERT INTO students VALUES (2147483648, 'x', 2);") != 0);

    CHECK(run("SELECT missing FROM students;") != 0);
    CHECK(run("SELECT * FROM students WHERE missing = 1;") != 0);
    CHECK(run("SELECT * FROM students WHERE name = 1;") != 0);
    CHECK(run("UPDATE missing SET a = 1;") != 0);
    CHECK(run("UPDATE students SET missing = 1;") != 0);
    CHECK(run("UPDATE students SET age = 'x';") != 0);
    CHECK(run("UPDATE students SET age = 1, age = 2;") != 0);
    CHECK(run("UPDATE students SET id = 2147483648;") != 0);
    CHECK(run("DELETE FROM missing;") != 0);
    CHECK(run("DELETE FROM students WHERE missing = 1;") != 0);

    EXPECT_ROWS("SELECT * FROM students;", "10,Again,1;");

    /* Extreme values. */
    CHECK(run("INSERT INTO students VALUES "
              "(2147483647, '', -9223372036854775808);") == 0);
    CHECK(run("INSERT INTO students VALUES "
              "(-2147483648, '', 9223372036854775807);") == 0);
    EXPECT_ROWS("SELECT * FROM students;",
                "-2147483648,,9223372036854775807;10,Again,1;"
                "2147483647,,-9223372036854775808;");

    printf("PASS: Invalid statements are rejected\n");
}

static void test_large_rows(void) {
    char text[256];
    char sql[8192];

    /* 16 maximum-length strings exceed a page; 15 do not. */
    strcpy(sql, "CREATE TABLE wide (c0 TEXT");
    for (int i = 1; i < 16; i++) {
        sprintf(sql + strlen(sql), ", c%d TEXT", i);
    }
    strcat(sql, ");");
    CHECK(run(sql) == 0);

    memset(text, 'x', 255);
    text[255] = '\0';

    for (int full = 15; full <= 16; full++) {
        strcpy(sql, "INSERT INTO wide VALUES (");
        for (int i = 0; i < 16; i++) {
            sprintf(sql + strlen(sql), "%s'%s'",
                    i ? "," : "", i < full ? text : "");
        }
        strcat(sql, ");");
        CHECK((run(sql) == 0) == (full == 15));
    }

    CHECK(run("INSERT INTO wide VALUES "
              "('a','','','','','','','','','','','','','','','');") == 0);

    /* An oversized row must stop the UPDATE before any row changes. */
    sprintf(sql, "UPDATE wide SET c15 = '%s';", text);
    CHECK(run(sql) != 0);
    EXPECT_ROWS("SELECT c15 FROM wide;", ";;");

    printf("PASS: Large rows\n");
}

/* ------------------------------------------------------------------
 * Random operations compared with a simple in-memory model
 * ------------------------------------------------------------------ */

#define MODEL_KEYS 3000

static struct {
    int present;
    int value;
    int length;
} model[MODEL_KEYS];

static size_t model_rows_seen;

static int check_model_row(
    void *context,
    const SQLValue *values,
    size_t value_count
) {
    (void)context;
    CHECK(value_count == 3);

    int64_t id = values[0].data.integer_value;

    CHECK(id >= 0 && id < MODEL_KEYS && model[id].present);
    CHECK(values[1].data.integer_value == model[id].value);
    CHECK((int)strlen(values[2].data.text_value) == model[id].length);

    for (const char *c = values[2].data.text_value; *c; c++) {
        CHECK(*c == 'a' + id % 26);
    }

    model_rows_seen++;

    return 0;
}

static void check_model(void) {
    SQLStatement statement;
    size_t expected = 0;

    for (int i = 0; i < MODEL_KEYS; i++) {
        expected += (size_t)model[i].present;
    }

    model_rows_seen = 0;
    parse("SELECT * FROM model;", &statement);
    CHECK(execute_select(
        &db, &statement.data.select, check_model_row, NULL) == 0);
    CHECK(model_rows_seen == expected);
    check_table_index("model");
}

static void test_random_operations(void) {
    static SQLStatement statement;
    char text[256];
    char sql[512];
    uint32_t pages_after_warmup = 0;

    srand(12345);
    CHECK(run("CREATE TABLE model "
              "(id INT PRIMARY KEY, v INT, t TEXT);") == 0);

    for (int step = 0; step < 40000; step++) {
        int id = rand() % MODEL_KEYS;
        int value = rand() % 1000;
        int length = rand() % 256;
        int operation = rand() % 3;
        int should_succeed = 1;

        memset(text, 'a' + id % 26, (size_t)length);
        text[length] = '\0';

        if (operation == 0) {
            snprintf(sql, sizeof(sql),
                     "INSERT INTO model VALUES (%d, %d, '%s');",
                     id, value, text);
            should_succeed = !model[id].present;
        } else if (operation == 1) {
            snprintf(sql, sizeof(sql),
                     "UPDATE model SET v = %d, t = '%s' WHERE id = %d;",
                     value, text, id);
        } else {
            snprintf(sql, sizeof(sql),
                     "DELETE FROM model WHERE id = %d;", id);
        }

        parse(sql, &statement);
        CHECK((execute_statement(&db, &statement) == 0) == should_succeed);

        if (operation == 2) {
            model[id].present = 0;
        } else if (operation == 1 ? model[id].present : should_succeed) {
            model[id].present = 1;
            model[id].value = value;
            model[id].length = length;
        }

        if (step % 4000 == 3999) {
            reopen();
            check_model();
        }

        if (step == 19999) {
            pages_after_warmup = db.pager.page_count;
        }
    }

    /* Freed space is reused, so the file must stop growing. */
    CHECK(db.pager.page_count <= pages_after_warmup + 10);
    printf("PASS: 40000 random operations match the model\n");
}

int main(void) {
    /* Many commits; surviving a power failure is not tested here. */
    disk_set_observer(disk_skip_syncs, NULL);

    remove(TEST_DB);
    CHECK(database_create(&db, TEST_DB) == 0);

    test_basic_workflow();
    test_where();
    test_update_and_delete();
    test_errors();
    test_large_rows();
    test_random_operations();

    CHECK(database_close(&db) == 0);
    remove(TEST_DB);
    printf("\nALL SQL TESTS PASSED!\n");

    return 0;
}
