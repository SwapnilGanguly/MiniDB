#include "parser.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>

/*
 * Parser state.
 *
 * Keeps track of:
 * - Token array
 * - Current token position
 * - Error message
 */
typedef struct {
    const Token *tokens;

    size_t token_count;

    size_t position;

    char *error_message;

    size_t error_capacity;

} Parser;


/* Return the current token. */
static const Token *current_token(Parser *parser) {

    if (parser->position >= parser->token_count) {
        return NULL;
    }

    return &parser->tokens[parser->position];
}


/* Move to the next token. */
static void advance(Parser *parser) {

    if (parser->position < parser->token_count) {
        parser->position++;
    }
}


/* Check whether the current token has a particular type. */
static int check(Parser *parser, TokenType type) {

    const Token *token = current_token(parser);

    return token != NULL && token->type == type;
}


/*
 * Record a parser error.
 */
static int parser_error(Parser *parser, const char *message) {

    if (parser->error_message != NULL &&
        parser->error_capacity > 0) {

        snprintf(
            parser->error_message,
            parser->error_capacity,
            "%s",
            message
        );
    }

    return -1;
}


/*
 * Require a particular token.
 *
 * Returns -1 if the expected token is missing.
 */
static int expect(
    Parser *parser,
    TokenType type,
    const char *message
) {

    if (!check(parser, type)) {
        return parser_error(parser, message);
    }

    advance(parser);

    return 0;
}


/*
 * Copy an identifier into a destination buffer.
 */
static int parse_identifier(
    Parser *parser,
    char *destination,
    size_t capacity
) {

    const Token *token = current_token(parser);

    if (token == NULL || token->type != TOKEN_IDENTIFIER) {
        return parser_error(parser, "Expected identifier");
    }

    size_t length = strlen(token->value);

    if (length >= capacity) {
        return parser_error(parser, "Identifier is too long");
    }

    memcpy(destination, token->value, length + 1);

    advance(parser);

    return 0;
}


/*
 * Parse an SQL literal.
 *
 * Currently supports:
 * - INTEGER
 * - TEXT
 */
static int parse_value(Parser *parser, SQLValue *value) {

    const Token *token = current_token(parser);

    if (token == NULL) {
        return parser_error(parser, "Expected value");
    }

    if (token->type == TOKEN_NUMBER) {

        errno = 0;

        char *end = NULL;

        long long number = strtoll(token->value, &end, 10);

        if (errno == ERANGE ||
            end == token->value ||
            *end != '\0') {

            return parser_error(parser, "Invalid integer value");
        }

        value->type = COLUMN_TYPE_INTEGER;

        value->data.integer_value = (int64_t)number;

        advance(parser);

        return 0;
    }

    if (token->type == TOKEN_STRING) {

        size_t length = strlen(token->value);

        if (length >= SQL_MAX_VALUE_LENGTH) {
            return parser_error(parser, "String value is too long");
        }

        value->type = COLUMN_TYPE_TEXT;

        memcpy(
            value->data.text_value,
            token->value,
            length + 1
        );

        advance(parser);

        return 0;
    }

    return parser_error(parser, "Expected integer or string value");
}


/*
 * Parse an optional WHERE clause.
 *
 * Examples:
 *
 * WHERE id = 10
 * WHERE age >= 18 AND age < 30 OR name = 'Swapnil'
 */
static int parse_where(Parser *parser, WhereClause *where) {

    if (!check(parser, TOKEN_WHERE)) {
        return 0;
    }

    advance(parser); /* WHERE */

    while (1) {

        if (where->condition_count >= SQL_MAX_CONDITIONS) {
            return parser_error(parser, "Too many WHERE conditions");
        }

        WhereCondition *condition =
            &where->conditions[where->condition_count];

        if (parse_identifier(
                parser,
                condition->column,
                sizeof(condition->column)
            ) != 0) {
            return -1;
        }

        if (!check(parser, TOKEN_EQUAL) &&
            !check(parser, TOKEN_NOT_EQUAL) &&
            !check(parser, TOKEN_LESS) &&
            !check(parser, TOKEN_GREATER) &&
            !check(parser, TOKEN_LESS_EQUAL) &&
            !check(parser, TOKEN_GREATER_EQUAL)) {

            return parser_error(parser, "Expected comparison operator");
        }

        condition->operator = current_token(parser)->type;

        advance(parser);

        if (parse_value(parser, &condition->value) != 0) {
            return -1;
        }

        where->condition_count++;

        if (!check(parser, TOKEN_AND) && !check(parser, TOKEN_OR)) {
            return 0;
        }

        where->connectors[where->condition_count - 1] =
            current_token(parser)->type;

        advance(parser);
    }
}


/*
 * Parse CREATE TABLE.
 *
 * Example:
 *
 * CREATE TABLE users (
 *     id INTEGER PRIMARY KEY,
 *     name TEXT,
 *     age INTEGER
 * );
 */
static int parse_create_table(
    Parser *parser,
    SQLStatement *statement
) {

    statement->type = STATEMENT_CREATE_TABLE;

    CreateTableStatement *create =
        &statement->data.create_table;

    advance(parser); /* CREATE */

    if (expect(
            parser,
            TOKEN_TABLE,
            "Expected TABLE after CREATE"
        ) != 0) {
        return -1;
    }

    if (parse_identifier(
            parser,
            create->table_name,
            sizeof(create->table_name)
        ) != 0) {
        return -1;
    }

    if (expect(
            parser,
            TOKEN_LPAREN,
            "Expected '(' after table name"
        ) != 0) {
        return -1;
    }

    while (!check(parser, TOKEN_RPAREN)) {

        if (create->column_count >= SQL_MAX_COLUMNS) {
            return parser_error(parser, "Too many columns");
        }

        ColumnDefinition *column =
            &create->columns[create->column_count];

        column->is_primary_key = 0;

        if (parse_identifier(
                parser,
                column->name,
                sizeof(column->name)
            ) != 0) {
            return -1;
        }

        if (check(parser, TOKEN_INTEGER_TYPE)) {

            column->type = COLUMN_TYPE_INTEGER;

            advance(parser);

        } else if (check(parser, TOKEN_TEXT_TYPE)) {

            column->type = COLUMN_TYPE_TEXT;

            advance(parser);

        } else {

            return parser_error(
                parser,
                "Expected INTEGER or TEXT column type"
            );
        }

        /* Optional PRIMARY KEY declaration. */
        if (check(parser, TOKEN_PRIMARY)) {

            advance(parser);

            if (expect(
                    parser,
                    TOKEN_KEY,
                    "Expected KEY after PRIMARY"
                ) != 0) {
                return -1;
            }

            column->is_primary_key = 1;
        }

        create->column_count++;

        if (check(parser, TOKEN_COMMA)) {

            advance(parser);

            if (check(parser, TOKEN_RPAREN)) {
                return parser_error(
                    parser,
                    "Expected column definition after ','"
                );
            }

            continue;
        }

        if (!check(parser, TOKEN_RPAREN)) {

            return parser_error(
                parser,
                "Expected ',' or ')' after column definition"
            );
        }
    }

    if (create->column_count == 0) {
        return parser_error(parser, "Table must have at least one column");
    }

    advance(parser); /* ')' */

    return 0;
}


/*
 * Parse INSERT.
 *
 * Example:
 *
 * INSERT INTO users VALUES (1, 'Swapnil', 24);
 */
static int parse_insert(
    Parser *parser,
    SQLStatement *statement
) {

    statement->type = STATEMENT_INSERT;

    InsertStatement *insert =
        &statement->data.insert;

    advance(parser); /* INSERT */

    if (expect(
            parser,
            TOKEN_INTO,
            "Expected INTO after INSERT"
        ) != 0) {
        return -1;
    }

    if (parse_identifier(
            parser,
            insert->table_name,
            sizeof(insert->table_name)
        ) != 0) {
        return -1;
    }

    if (expect(
            parser,
            TOKEN_VALUES,
            "Expected VALUES after table name"
        ) != 0) {
        return -1;
    }

    if (expect(
            parser,
            TOKEN_LPAREN,
            "Expected '(' before values"
        ) != 0) {
        return -1;
    }

    while (!check(parser, TOKEN_RPAREN)) {

        if (insert->value_count >= SQL_MAX_VALUES) {
            return parser_error(parser, "Too many values");
        }

        if (parse_value(
                parser,
                &insert->values[insert->value_count]
            ) != 0) {
            return -1;
        }

        insert->value_count++;

        if (check(parser, TOKEN_COMMA)) {

            advance(parser);

            if (check(parser, TOKEN_RPAREN)) {
                return parser_error(parser, "Expected value after ','");
            }

            continue;
        }

        if (!check(parser, TOKEN_RPAREN)) {

            return parser_error(
                parser,
                "Expected ',' or ')' after value"
            );
        }
    }

    if (insert->value_count == 0) {
        return parser_error(parser, "INSERT requires at least one value");
    }

    advance(parser); /* ')' */

    return 0;
}


/*
 * Parse SELECT.
 *
 * Examples:
 *
 * SELECT * FROM users;
 *
 * SELECT id, name FROM users;
 *
 * SELECT * FROM users WHERE id = 10;
 */
static int parse_select(
    Parser *parser,
    SQLStatement *statement
) {

    statement->type = STATEMENT_SELECT;

    SelectStatement *select =
        &statement->data.select;

    advance(parser); /* SELECT */

    /* SELECT * */
    if (check(parser, TOKEN_ASTERISK)) {

        select->select_all = 1;

        advance(parser);

    } else {

        /* SELECT id, name */
        while (1) {

            if (select->column_count >= SQL_MAX_COLUMNS) {
                return parser_error(parser, "Too many selected columns");
            }

            if (parse_identifier(
                    parser,
                    select->columns[select->column_count],
                    SQL_MAX_NAME_LENGTH
                ) != 0) {
                return -1;
            }

            select->column_count++;

            if (check(parser, TOKEN_COMMA)) {

                advance(parser);

                continue;
            }

            break;
        }
    }

    if (expect(
            parser,
            TOKEN_FROM,
            "Expected FROM after SELECT columns"
        ) != 0) {
        return -1;
    }

    if (parse_identifier(
            parser,
            select->table_name,
            sizeof(select->table_name)
        ) != 0) {
        return -1;
    }

    return parse_where(parser, &select->where);
}


/*
 * Parse UPDATE.
 *
 * Example:
 *
 * UPDATE users SET age = 25, name = 'Amit' WHERE id = 1;
 */
static int parse_update(
    Parser *parser,
    SQLStatement *statement
) {

    statement->type = STATEMENT_UPDATE;

    UpdateStatement *update =
        &statement->data.update;

    advance(parser); /* UPDATE */

    if (parse_identifier(
            parser,
            update->table_name,
            sizeof(update->table_name)
        ) != 0) {
        return -1;
    }

    if (expect(
            parser,
            TOKEN_SET,
            "Expected SET after table name"
        ) != 0) {
        return -1;
    }

    while (1) {

        if (update->assignment_count >= SQL_MAX_COLUMNS) {
            return parser_error(parser, "Too many assignments");
        }

        Assignment *assignment =
            &update->assignments[update->assignment_count];

        if (parse_identifier(
                parser,
                assignment->column,
                sizeof(assignment->column)
            ) != 0) {
            return -1;
        }

        if (expect(
                parser,
                TOKEN_EQUAL,
                "Expected '=' after column name"
            ) != 0) {
            return -1;
        }

        if (parse_value(parser, &assignment->value) != 0) {
            return -1;
        }

        update->assignment_count++;

        if (!check(parser, TOKEN_COMMA)) {
            break;
        }

        advance(parser);
    }

    return parse_where(parser, &update->where);
}


/*
 * Parse DELETE.
 *
 * Example:
 *
 * DELETE FROM users WHERE id = 1;
 */
static int parse_delete(
    Parser *parser,
    SQLStatement *statement
) {

    statement->type = STATEMENT_DELETE;

    DeleteStatement *delete_from =
        &statement->data.delete_from;

    advance(parser); /* DELETE */

    if (expect(
            parser,
            TOKEN_FROM,
            "Expected FROM after DELETE"
        ) != 0) {
        return -1;
    }

    if (parse_identifier(
            parser,
            delete_from->table_name,
            sizeof(delete_from->table_name)
        ) != 0) {
        return -1;
    }

    return parse_where(parser, &delete_from->where);
}


/*
 * Parse BEGIN, COMMIT and ROLLBACK, optionally followed by TRANSACTION.
 *
 * TRANSACTION is not a reserved word, so it can still be used as the
 * name of a table or column.
 */
static int parse_transaction(
    Parser *parser,
    SQLStatement *statement,
    StatementType type
) {

    statement->type = type;

    advance(parser);

    if (check(parser, TOKEN_IDENTIFIER) &&
        strcasecmp(current_token(parser)->value, "TRANSACTION") == 0) {
        advance(parser);
    }

    return 0;
}


/*
 * Main parser entry point.
 */
int parse_tokens(
    const Token *tokens,
    size_t token_count,
    SQLStatement *statement,
    char *error_message,
    size_t error_capacity
) {

    if (tokens == NULL ||
        token_count == 0 ||
        statement == NULL) {
        return -1;
    }

    if (error_message != NULL && error_capacity > 0) {
        error_message[0] = '\0';
    }

    memset(statement, 0, sizeof(*statement));

    Parser parser = {
        .tokens = tokens,
        .token_count = token_count,
        .position = 0,
        .error_message = error_message,
        .error_capacity = error_capacity
    };

    int result;

    if (check(&parser, TOKEN_CREATE)) {

        result = parse_create_table(&parser, statement);

    } else if (check(&parser, TOKEN_INSERT)) {

        result = parse_insert(&parser, statement);

    } else if (check(&parser, TOKEN_SELECT)) {

        result = parse_select(&parser, statement);

    } else if (check(&parser, TOKEN_UPDATE)) {

        result = parse_update(&parser, statement);

    } else if (check(&parser, TOKEN_DELETE)) {

        result = parse_delete(&parser, statement);

    } else if (check(&parser, TOKEN_BEGIN)) {

        result = parse_transaction(&parser, statement, STATEMENT_BEGIN);

    } else if (check(&parser, TOKEN_COMMIT)) {

        result = parse_transaction(&parser, statement, STATEMENT_COMMIT);

    } else if (check(&parser, TOKEN_ROLLBACK)) {

        result = parse_transaction(&parser, statement, STATEMENT_ROLLBACK);

    } else {

        return parser_error(
            &parser,
            "Unsupported SQL statement"
        );
    }

    if (result != 0) {
        return -1;
    }

    /* Optional semicolon. */
    if (check(&parser, TOKEN_SEMICOLON)) {
        advance(&parser);
    }

    /* No unexpected tokens should remain. */
    if (!check(&parser, TOKEN_EOF)) {

        return parser_error(
            &parser,
            "Unexpected token after SQL statement"
        );
    }

    return 0;
}
