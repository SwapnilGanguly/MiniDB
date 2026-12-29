#ifndef PARSER_H
#define PARSER_H

#include <stddef.h>
#include <stdint.h>

#include "tokenizer.h"

#define SQL_MAX_COLUMNS 16
#define SQL_MAX_VALUES 16
#define SQL_MAX_NAME_LENGTH 64
#define SQL_MAX_VALUE_LENGTH 256
#define SQL_MAX_CONDITIONS 8

/* Supported SQL statement types. */
typedef enum {
    STATEMENT_CREATE_TABLE,
    STATEMENT_INSERT,
    STATEMENT_SELECT,
    STATEMENT_UPDATE,
    STATEMENT_DELETE,
    STATEMENT_BEGIN,
    STATEMENT_COMMIT,
    STATEMENT_ROLLBACK
} StatementType;

/* Supported column data types. */
typedef enum {
    COLUMN_TYPE_INTEGER,
    COLUMN_TYPE_TEXT
} ColumnType;

/* Represents a column in a table definition. */
typedef struct {
    char name[SQL_MAX_NAME_LENGTH];
    ColumnType type;
    int is_primary_key;
} ColumnDefinition;

/* Represents an SQL value. */
typedef struct {
    ColumnType type;

    union {
        int64_t integer_value;
        char text_value[SQL_MAX_VALUE_LENGTH];
    } data;

} SQLValue;

/* Represents a single comparison in a WHERE clause. */
typedef struct {
    char column[SQL_MAX_NAME_LENGTH];
    TokenType operator;
    SQLValue value;
} WhereCondition;

/*
 * Represents a complete WHERE clause.
 *
 * connectors[i] is TOKEN_AND or TOKEN_OR and joins conditions[i] with
 * conditions[i + 1]. AND binds more tightly than OR. A clause with no
 * conditions matches every row.
 */
typedef struct {
    WhereCondition conditions[SQL_MAX_CONDITIONS];
    TokenType connectors[SQL_MAX_CONDITIONS];
    size_t condition_count;
} WhereClause;

/* CREATE TABLE statement. */
typedef struct {
    char table_name[SQL_MAX_NAME_LENGTH];

    ColumnDefinition columns[SQL_MAX_COLUMNS];

    size_t column_count;
} CreateTableStatement;

/* INSERT statement. */
typedef struct {
    char table_name[SQL_MAX_NAME_LENGTH];

    SQLValue values[SQL_MAX_VALUES];

    size_t value_count;
} InsertStatement;

/* SELECT statement. */
typedef struct {
    char table_name[SQL_MAX_NAME_LENGTH];

    char columns[SQL_MAX_COLUMNS][SQL_MAX_NAME_LENGTH];

    size_t column_count;

    int select_all;

    WhereClause where;
} SelectStatement;

/* A "column = value" pair in an UPDATE statement. */
typedef struct {
    char column[SQL_MAX_NAME_LENGTH];
    SQLValue value;
} Assignment;

/* UPDATE statement. */
typedef struct {
    char table_name[SQL_MAX_NAME_LENGTH];

    Assignment assignments[SQL_MAX_COLUMNS];

    size_t assignment_count;

    WhereClause where;
} UpdateStatement;

/* DELETE statement. */
typedef struct {
    char table_name[SQL_MAX_NAME_LENGTH];

    WhereClause where;
} DeleteStatement;

/* Complete SQL statement representation. */
typedef struct {
    StatementType type;

    union {
        CreateTableStatement create_table;
        InsertStatement insert;
        SelectStatement select;
        UpdateStatement update;
        DeleteStatement delete_from;
    } data;

} SQLStatement;

/*
 * Parse a token array into an SQL statement.
 *
 * Returns:
 *  0 -> Success
 * -1 -> Syntax error or unsupported statement
 */
int parse_tokens(
    const Token *tokens,
    size_t token_count,
    SQLStatement *statement,
    char *error_message,
    size_t error_capacity
);

#endif
