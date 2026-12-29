#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "database.h"
#include "tokenizer.h"
#include "parser.h"
#include "execution.h"
#include "catalog.h"

#define MAX_TOKENS 256

/*
 * Converts SQL into tokens, parses it, and executes the statement.
 *
 * Returns:
 *  0 -> Success
 * -1 -> Failure
 */
static int run_sql(Database *db, const char *query) {

    Token tokens[MAX_TOKENS];
    size_t token_count = 0;

    SQLStatement statement;
    char error_message[256];

    printf("\nSQL> %s\n", query);

    /* Step 1: Tokenize the SQL query. */
    if (tokenize(query, tokens, MAX_TOKENS, &token_count) != 0) {
        printf("Tokenization failed.\n");
        return -1;
    }

    /* Step 2: Parse the generated tokens. */
    if (parse_tokens(
            tokens,
            token_count,
            &statement,
            error_message,
            sizeof(error_message)
        ) != 0) {

        printf("Parsing failed: %s\n", error_message);
        return -1;
    }

    /* Step 3: Execute the parsed SQL statement. */
    return execute_statement(db, &statement);
}


int main(void) {

    const char *filename = "data/execution_test.db";

    Database db;

    remove(filename);

    printf("====================================\n");
    printf("       MINIDB EXECUTION TEST\n");
    printf("====================================\n");

    /* Create a fresh database. */
    if (database_create(&db, filename) != 0) {
        printf("Database creation failed.\n");
        return 1;
    }

    printf("\nPASS: Database created.\n");


    /* -------------------------------- */
    /* TEST 1: CREATE TABLE students    */
    /* -------------------------------- */

    if (run_sql(
            &db,
            "CREATE TABLE students ("
            "id INTEGER PRIMARY KEY, "
            "name TEXT, "
            "age INTEGER"
            ");"
        ) != 0) {

        printf("FAIL: CREATE TABLE students.\n");
        database_close(&db);
        return 1;
    }

    TableMetadata students;

    if (catalog_find_table(
            &db,
            "students",
            &students
        ) != 0) {

        printf("FAIL: students table not found in catalog.\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: students table found in catalog.\n");


    /* -------------------------------- */
    /* TEST 2: VERIFY TABLE SCHEMA      */
    /* -------------------------------- */

    TableSchema schema;

    if (catalog_get_schema(
            &db,
            students.schema_page_id,
            &schema
        ) != 0) {

        printf("FAIL: Could not retrieve students schema.\n");
        database_close(&db);
        return 1;
    }

    if (schema.column_count != 3 ||
        strcmp(schema.columns[0].name, "id") != 0 ||
        strcmp(schema.columns[1].name, "name") != 0 ||
        strcmp(schema.columns[2].name, "age") != 0 ||
        schema.columns[0].type != COLUMN_TYPE_INTEGER ||
        schema.columns[1].type != COLUMN_TYPE_TEXT ||
        schema.columns[2].type != COLUMN_TYPE_INTEGER ||
        schema.columns[0].is_primary_key != 1) {

        printf("FAIL: Incorrect students schema.\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Table schema verified.\n");


    /* -------------------------------- */
    /* TEST 3: REJECT DUPLICATE TABLE   */
    /* -------------------------------- */

    if (run_sql(
            &db,
            "CREATE TABLE students (id INTEGER);"
        ) == 0) {

        printf("FAIL: Duplicate table was accepted.\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Duplicate table rejected.\n");


    /* -------------------------------- */
    /* TEST 4: CREATE ANOTHER TABLE    */
    /* -------------------------------- */

    if (run_sql(
            &db,
            "CREATE TABLE employees ("
            "id INTEGER PRIMARY KEY, "
            "name TEXT"
            ");"
        ) != 0) {

        printf("FAIL: CREATE TABLE employees.\n");
        database_close(&db);
        return 1;
    }

    TableMetadata employees;

    if (catalog_find_table(
            &db,
            "employees",
            &employees
        ) != 0) {

        printf("FAIL: employees table not found.\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: employees table found in catalog.\n");


    /* -------------------------------- */
    /* TEST 5: VERIFY INDEPENDENT TREES */
    /* -------------------------------- */

    if (students.btree_root_page_id == 0 ||
        employees.btree_root_page_id == 0 ||
        students.btree_root_page_id ==
            employees.btree_root_page_id) {

        printf("FAIL: B+ Tree roots are not independent.\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Independent B+ Tree roots verified.\n");


    /* -------------------------------- */
    /* TEST 6: DATABASE PERSISTENCE     */
    /* -------------------------------- */

    if (database_close(&db) != 0) {
        printf("FAIL: Database close failed.\n");
        return 1;
    }

    printf("\nDatabase closed.\n");

    if (database_open(&db, filename) != 0) {
        printf("FAIL: Database reopen failed.\n");
        return 1;
    }

    printf("Database reopened.\n");

    TableMetadata restored_students;
    TableMetadata restored_employees;

    if (catalog_find_table(
            &db,
            "students",
            &restored_students
        ) != 0 ||
        catalog_find_table(
            &db,
            "employees",
            &restored_employees
        ) != 0) {

        printf("FAIL: Tables were not restored after reopening.\n");
        database_close(&db);
        return 1;
    }

    if (restored_students.btree_root_page_id !=
            students.btree_root_page_id ||
        restored_employees.btree_root_page_id !=
            employees.btree_root_page_id) {

        printf("FAIL: Restored B+ Tree roots do not match.\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Catalog persistence verified.\n");


    /* Close database. */
    if (database_close(&db) != 0) {
        printf("Database close failed.\n");
        return 1;
    }

    printf("\n====================================\n");
    printf(" ALL EXECUTION TESTS PASSED!\n");
    printf("====================================\n");

    return 0;
}
