#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog.h"
#include "btree.h"

#define TEST_DB "data/catalog_test.db"

int main(void) {
    Database db;

    remove(TEST_DB);

    /* Create database. */
    if (database_create(&db, TEST_DB) != 0) {
        printf("FAIL: Database creation\n");
        return 1;
    }

    /* Initialize catalog. */
    if (catalog_initialize(&db) != 0) {
        printf("FAIL: Catalog initialization\n");
        database_close(&db);
        return 1;
    }

    /* --------------------------------------------------
     * Create students table.
     * -------------------------------------------------- */

    CreateTableStatement students = {0};

    strcpy(students.table_name, "students");

    students.column_count = 2;

    strcpy(students.columns[0].name, "id");
    students.columns[0].type = COLUMN_TYPE_INTEGER;
    students.columns[0].is_primary_key = 1;

    strcpy(students.columns[1].name, "name");
    students.columns[1].type = COLUMN_TYPE_TEXT;
    students.columns[1].is_primary_key = 0;

    if (catalog_create_table(&db, &students) != 0) {
        printf("FAIL: Creating students table\n");
        database_close(&db);
        return 1;
    }

    /* --------------------------------------------------
     * Create employees table.
     * -------------------------------------------------- */

    CreateTableStatement employees = {0};

    strcpy(employees.table_name, "employees");

    employees.column_count = 2;

    strcpy(employees.columns[0].name, "id");
    employees.columns[0].type = COLUMN_TYPE_INTEGER;
    employees.columns[0].is_primary_key = 1;

    strcpy(employees.columns[1].name, "salary");
    employees.columns[1].type = COLUMN_TYPE_INTEGER;
    employees.columns[1].is_primary_key = 0;

    if (catalog_create_table(&db, &employees) != 0) {
        printf("FAIL: Creating employees table\n");
        database_close(&db);
        return 1;
    }

    /* --------------------------------------------------
     * Verify table lookup.
     * -------------------------------------------------- */

    TableMetadata student_metadata;
    TableMetadata employee_metadata;

    if (catalog_find_table(
            &db, "students", &student_metadata) != 0) {
        printf("FAIL: Finding students\n");
        database_close(&db);
        return 1;
    }

    if (catalog_find_table(
            &db, "employees", &employee_metadata) != 0) {
        printf("FAIL: Finding employees\n");
        database_close(&db);
        return 1;
    }

    if (student_metadata.btree_root_page_id ==
        employee_metadata.btree_root_page_id) {
        printf("FAIL: B+ Tree roots are not independent\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Independent B+ Tree roots verified\n");

    /* --------------------------------------------------
     * Verify schema retrieval.
     * -------------------------------------------------- */

    TableSchema schema;

    if (catalog_get_schema(
            &db,
            student_metadata.schema_page_id,
            &schema) != 0) {
        printf("FAIL: Retrieving students schema\n");
        database_close(&db);
        return 1;
    }

    if (strcmp(schema.table_name, "students") != 0 ||
        schema.column_count != 2 ||
        strcmp(schema.columns[0].name, "id") != 0 ||
        schema.columns[0].type != COLUMN_TYPE_INTEGER ||
        schema.columns[0].is_primary_key != 1 ||
        strcmp(schema.columns[1].name, "name") != 0 ||
        schema.columns[1].type != COLUMN_TYPE_TEXT) {
        printf("FAIL: Schema contents are incorrect\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Schema retrieval verified\n");

    /* --------------------------------------------------
     * Verify duplicate table rejection.
     * -------------------------------------------------- */

    if (catalog_create_table(&db, &students) == 0) {
        printf("FAIL: Duplicate table was accepted\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Duplicate table rejected\n");

    /* Save root IDs before closing. */
    uint32_t student_root =
        student_metadata.btree_root_page_id;

    uint32_t employee_root =
        employee_metadata.btree_root_page_id;

    /* Close database. */
    if (database_close(&db) != 0) {
        printf("FAIL: Database closing\n");
        return 1;
    }

    /* --------------------------------------------------
     * Reopen database and verify persistence.
     * -------------------------------------------------- */

    if (database_open(&db, TEST_DB) != 0) {
        printf("FAIL: Database reopening\n");
        return 1;
    }

    if (catalog_find_table(
            &db, "students", &student_metadata) != 0 ||
        catalog_find_table(
            &db, "employees", &employee_metadata) != 0) {
        printf("FAIL: Tables not found after reopening\n");
        database_close(&db);
        return 1;
    }

    if (student_metadata.btree_root_page_id != student_root ||
        employee_metadata.btree_root_page_id != employee_root) {
        printf("FAIL: B+ Tree roots changed after reopening\n");
        database_close(&db);
        return 1;
    }

    if (catalog_get_schema(
            &db,
            student_metadata.schema_page_id,
            &schema) != 0) {
        printf("FAIL: Schema not persisted\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Catalog persistence verified\n");

    database_close(&db);

    remove(TEST_DB);

    printf("\nALL CATALOG TESTS PASSED!\n");

    return 0;
}
