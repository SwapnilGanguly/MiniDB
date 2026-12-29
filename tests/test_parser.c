#include <stdio.h>
#include <string.h>

#include "tokenizer.h"
#include "parser.h"

/*
 * Test a single SQL query.
 */
static int run_test(const char *query) {

    Token tokens[128];

    size_t token_count = 0;

    SQLStatement statement;

    char error[256];

    printf("\nTesting: %s\n", query);

    /* Step 1: Tokenize. */
    if (tokenize(
            query,
            tokens,
            128,
            &token_count
        ) != 0) {

        printf("FAIL: Tokenization failed\n");

        return -1;
    }

    /* Step 2: Parse. */
    if (parse_tokens(
            tokens,
            token_count,
            &statement,
            error,
            sizeof(error)
        ) != 0) {

        printf("FAIL: %s\n", error);

        return -1;
    }

    printf("PASS: Parsing successful\n");

    /* Step 3: Inspect the parsed statement. */

    switch (statement.type) {

        case STATEMENT_CREATE_TABLE: {

            CreateTableStatement *create =
                &statement.data.create_table;

            printf("Statement: CREATE TABLE\n");

            printf("Table: %s\n", create->table_name);

            for (size_t i = 0; i < create->column_count; i++) {

                printf(
                    "Column: %s, Type: %s, Primary Key: %s\n",
                    create->columns[i].name,

                    create->columns[i].type == COLUMN_TYPE_INTEGER
                        ? "INTEGER"
                        : "TEXT",

                    create->columns[i].is_primary_key
                        ? "YES"
                        : "NO"
                );
            }

            break;
        }

        case STATEMENT_INSERT: {

            InsertStatement *insert =
                &statement.data.insert;

            printf("Statement: INSERT\n");

            printf("Table: %s\n", insert->table_name);

            printf("Values: %zu\n", insert->value_count);

            for (size_t i = 0; i < insert->value_count; i++) {

                SQLValue *value = &insert->values[i];

                if (value->type == COLUMN_TYPE_INTEGER) {

                    printf(
                        "INTEGER: %lld\n",
                        (long long)value->data.integer_value
                    );

                } else {

                    printf(
                        "TEXT: %s\n",
                        value->data.text_value
                    );
                }
            }

            break;
        }

        case STATEMENT_SELECT: {

            SelectStatement *select =
                &statement.data.select;

            printf("Statement: SELECT\n");

            printf("Table: %s\n", select->table_name);

            if (select->select_all) {

                printf("Columns: *\n");

            } else {

                printf("Columns: ");

                for (size_t i = 0; i < select->column_count; i++) {

                    printf(
                        "%s ",
                        select->columns[i]
                    );
                }

                printf("\n");
            }

            if (select->where.condition_count > 0) {

                printf(
                    "WHERE: %s %s ",
                    select->where.conditions[0].column,
                    token_type_to_string(
                        select->where.conditions[0].operator
                    )
                );

                if (select->where.conditions[0].value.type == COLUMN_TYPE_INTEGER) {

                    printf(
                        "%lld\n",
                        (long long)select->where.conditions[0].value.data.integer_value
                    );

                } else {

                    printf(
                        "%s\n",
                        select->where.conditions[0].value.data.text_value
                    );
                }
            }

            break;
        }

        case STATEMENT_UPDATE:

            printf("Statement: UPDATE\n");
            printf("Table: %s\n", statement.data.update.table_name);
            printf("Assignments: %zu\n",
                   statement.data.update.assignment_count);
            break;

        case STATEMENT_DELETE:

            printf("Statement: DELETE\n");
            printf("Table: %s\n",
                   statement.data.delete_from.table_name);
            break;

        case STATEMENT_BEGIN:
        case STATEMENT_COMMIT:
        case STATEMENT_ROLLBACK:

            printf("Statement: transaction control\n");
            break;
    }

    return 0;
}


int main(void) {

    int failures = 0;

    printf("========== MINIDB PARSER TESTS ==========\n");

    /* Test 1: CREATE TABLE */
    if (run_test(
        "CREATE TABLE users ("
        "id INTEGER PRIMARY KEY, "
        "name TEXT, "
        "age INTEGER"
        ");"
    ) != 0) {
        failures++;
    }

    /* Test 2: INSERT */
    if (run_test(
        "INSERT INTO users VALUES "
        "(1, 'Swapnil', 24);"
    ) != 0) {
        failures++;
    }

    /* Test 3: SELECT ALL */
    if (run_test(
        "SELECT * FROM users;"
    ) != 0) {
        failures++;
    }

    /* Test 4: SELECT specific columns */
    if (run_test(
        "SELECT id, name FROM users;"
    ) != 0) {
        failures++;
    }

    /* Test 5: SELECT with WHERE */
    if (run_test(
        "SELECT * FROM users WHERE id = 10;"
    ) != 0) {
        failures++;
    }

    /* Test 6: SELECT with string condition */
    if (run_test(
        "SELECT * FROM users WHERE name = 'Swapnil';"
    ) != 0) {
        failures++;
    }

    /* Test 7: Statements that must be accepted */
    const char *valid[] = {
        "CREATE TABLE t (id INT)",
        "INSERT INTO t VALUES (-5, 'it''s');",
        "UPDATE t SET age = 25, name = 'Amit' WHERE id = 1;",
        "UPDATE t SET age = 25;",
        "DELETE FROM t WHERE id = 1;",
        "DELETE FROM t;",
        "BEGIN;",
        "begin transaction;",
        "COMMIT;",
        "ROLLBACK TRANSACTION;",
        "SELECT transaction FROM transaction;",
        "SELECT * FROM t WHERE a >= 1 AND b < 2 OR c <> 'x';"
    };

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        if (run_test(valid[i]) != 0) {
            failures++;
        }
    }

    /* Test 8: Statements that must be rejected */
    const char *invalid[] = {
        ";",
        "CREATE TABLE t ();",
        "CREATE TABLE t (id INT,);",
        "CREATE TABLE t (id FLOAT);",
        "INSERT INTO t VALUES ();",
        "INSERT INTO t VALUES (1,);",
        "INSERT INTO t VALUES (1) 2;",
        "INSERT INTO t VALUES (99999999999999999999);",
        "SELECT FROM t;",
        "SELECT * FROM t WHERE;",
        "SELECT * FROM t WHERE a = 1 AND;",
        "SELECT * FROM t WHERE a 1;",
        "UPDATE t WHERE id = 1;",
        "UPDATE t SET a > 1;",
        "UPDATE t SET a = 1,;",
        "DELETE t;",
        "BEGIN 1;",
        "COMMIT students;"
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        if (run_test(invalid[i]) == 0) {
            printf("FAIL: Invalid SQL was accepted: %s\n", invalid[i]);
            failures++;
        }
    }

    /* Test 9: AND/OR and negative numbers keep their meaning */
    {
        Token tokens[64];
        size_t count;
        SQLStatement statement;
        char error[256];

        if (tokenize(
                "DELETE FROM t WHERE a = -1 AND b = 2 OR c = 3;",
                tokens, 64, &count) != 0 ||
            parse_tokens(
                tokens, count, &statement, error, sizeof(error)) != 0 ||
            statement.type != STATEMENT_DELETE ||
            statement.data.delete_from.where.condition_count != 3 ||
            statement.data.delete_from.where.connectors[0] != TOKEN_AND ||
            statement.data.delete_from.where.connectors[1] != TOKEN_OR ||
            statement.data.delete_from.where.conditions[0]
                .value.data.integer_value != -1) {
            printf("FAIL: WHERE clause was parsed incorrectly.\n");
            failures++;
        }
    }

    printf("\n=========================================\n");

    if (failures == 0) {

        printf("ALL PARSER TESTS PASSED!\n");

    } else {

        printf("%d TEST(S) FAILED!\n", failures);
    }

    return failures == 0 ? 0 : 1;
}
