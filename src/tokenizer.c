#include "tokenizer.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

/*
 * Add a token to the output array.
 *
 * Returns 0 on success, -1 if capacity is insufficient
 * or the token value is too long.
 */
static int add_token(
    Token *tokens,
    size_t capacity,
    size_t *count,
    TokenType type,
    const char *value,
    size_t length
) {
    if (*count >= capacity || length >= TOKEN_MAX_LENGTH) {
        return -1;
    }

    Token *token = &tokens[*count];

    token->type = type;

    memcpy(token->value, value, length);

    token->value[length] = '\0';

    (*count)++;

    return 0;
}

/*
 * Identify SQL keywords.
 *
 * SQL keywords are case-insensitive.
 */
static TokenType get_keyword_type(const char *word) {

    if (strcasecmp(word, "SELECT") == 0)
        return TOKEN_SELECT;

    if (strcasecmp(word, "INSERT") == 0)
        return TOKEN_INSERT;

    if (strcasecmp(word, "UPDATE") == 0)
        return TOKEN_UPDATE;

    if (strcasecmp(word, "DELETE") == 0)
        return TOKEN_DELETE;

    if (strcasecmp(word, "CREATE") == 0)
        return TOKEN_CREATE;

    if (strcasecmp(word, "BEGIN") == 0)
        return TOKEN_BEGIN;

    if (strcasecmp(word, "COMMIT") == 0)
        return TOKEN_COMMIT;

    if (strcasecmp(word, "ROLLBACK") == 0)
        return TOKEN_ROLLBACK;

    if (strcasecmp(word, "TABLE") == 0)
        return TOKEN_TABLE;

    if (strcasecmp(word, "FROM") == 0)
        return TOKEN_FROM;

    if (strcasecmp(word, "INTO") == 0)
        return TOKEN_INTO;

    if (strcasecmp(word, "VALUES") == 0)
        return TOKEN_VALUES;

    if (strcasecmp(word, "WHERE") == 0)
        return TOKEN_WHERE;

    if (strcasecmp(word, "SET") == 0)
        return TOKEN_SET;

    if (strcasecmp(word, "AND") == 0)
        return TOKEN_AND;

    if (strcasecmp(word, "OR") == 0)
        return TOKEN_OR;

    if (strcasecmp(word, "PRIMARY") == 0)
        return TOKEN_PRIMARY;

    if (strcasecmp(word, "KEY") == 0)
        return TOKEN_KEY;

    if (strcasecmp(word, "INTEGER") == 0 ||
        strcasecmp(word, "INT") == 0)
        return TOKEN_INTEGER_TYPE;

    if (strcasecmp(word, "TEXT") == 0)
        return TOKEN_TEXT_TYPE;

    return TOKEN_IDENTIFIER;
}

/*
 * Convert an SQL query into tokens.
 */
int tokenize(
    const char *query,
    Token *tokens,
    size_t capacity,
    size_t *token_count
) {

    if (query == NULL ||
        tokens == NULL ||
        token_count == NULL ||
        capacity == 0) {
        return -1;
    }

    *token_count = 0;

    size_t i = 0;

    while (query[i] != '\0') {

        unsigned char current = (unsigned char)query[i];

        /* Ignore whitespace. */
        if (isspace(current)) {
            i++;
            continue;
        }

        /* ---------------------------------
         * 1. IDENTIFIERS AND KEYWORDS
         * --------------------------------- */

        if (isalpha(current) || current == '_') {

            size_t start = i;

            while (isalnum((unsigned char)query[i]) ||
                   query[i] == '_') {
                i++;
            }

            size_t length = i - start;

            if (length >= TOKEN_MAX_LENGTH) {
                return -1;
            }

            char word[TOKEN_MAX_LENGTH];

            memcpy(word, query + start, length);
            word[length] = '\0';

            TokenType type = get_keyword_type(word);

            if (add_token(
                    tokens,
                    capacity,
                    token_count,
                    type,
                    word,
                    length
                ) != 0) {
                return -1;
            }

            continue;
        }

        /* ---------------------------------
         * 2. INTEGER NUMBERS
         *
         * MiniDB has no arithmetic, so a '-' directly before
         * a digit always starts a negative number.
         * --------------------------------- */

        if (isdigit(current) ||
            (current == '-' &&
             isdigit((unsigned char)query[i + 1]))) {

            size_t start = i;

            i++;

            while (isdigit((unsigned char)query[i])) {
                i++;
            }

            size_t length = i - start;

            if (add_token(
                    tokens,
                    capacity,
                    token_count,
                    TOKEN_NUMBER,
                    query + start,
                    length
                ) != 0) {
                return -1;
            }

            continue;
        }

        /* ---------------------------------
         * 3. STRING LITERALS
         * --------------------------------- */

        if (query[i] == '\'') {

            i++;

            char value[TOKEN_MAX_LENGTH];

            size_t length = 0;

            int closed = 0;

            while (query[i] != '\0') {

                if (query[i] == '\'') {

                    /*
                     * SQL represents an escaped quote
                     * using two consecutive single quotes.
                     */
                    if (query[i + 1] == '\'') {

                        if (length >= TOKEN_MAX_LENGTH - 1) {
                            return -1;
                        }

                        value[length++] = '\'';

                        i += 2;

                        continue;
                    }

                    closed = 1;

                    i++;

                    break;
                }

                if (length >= TOKEN_MAX_LENGTH - 1) {
                    return -1;
                }

                value[length++] = query[i];

                i++;
            }

            if (!closed) {
                return -1;
            }

            value[length] = '\0';

            if (add_token(
                    tokens,
                    capacity,
                    token_count,
                    TOKEN_STRING,
                    value,
                    length
                ) != 0) {
                return -1;
            }

            continue;
        }

        /* ---------------------------------
         * 4. OPERATORS AND SPECIAL CHARACTERS
         * --------------------------------- */

        TokenType type = TOKEN_INVALID;

        size_t length = 1;

        switch (query[i]) {

            case '=':
                type = TOKEN_EQUAL;
                break;

            case '!':
                if (query[i + 1] == '=') {
                    type = TOKEN_NOT_EQUAL;
                    length = 2;
                }
                break;

            case '<':
                if (query[i + 1] == '=') {
                    type = TOKEN_LESS_EQUAL;
                    length = 2;
                } else if (query[i + 1] == '>') {
                    type = TOKEN_NOT_EQUAL;
                    length = 2;
                } else {
                    type = TOKEN_LESS;
                }
                break;

            case '>':
                if (query[i + 1] == '=') {
                    type = TOKEN_GREATER_EQUAL;
                    length = 2;
                } else {
                    type = TOKEN_GREATER;
                }
                break;

            case '*':
                type = TOKEN_ASTERISK;
                break;

            case ',':
                type = TOKEN_COMMA;
                break;

            case ';':
                type = TOKEN_SEMICOLON;
                break;

            case '(':
                type = TOKEN_LPAREN;
                break;

            case ')':
                type = TOKEN_RPAREN;
                break;

            default:
                return -1;
        }

        if (add_token(
                tokens,
                capacity,
                token_count,
                type,
                query + i,
                length
            ) != 0) {
            return -1;
        }

        i += length;
    }

    /* Append EOF to mark the end of the token stream. */
    if (add_token(
            tokens,
            capacity,
            token_count,
            TOKEN_EOF,
            "",
            0
        ) != 0) {
        return -1;
    }

    return 0;
}

/*
 * Convert token types into readable names.
 */
const char *token_type_to_string(TokenType type) {

    switch (type) {

        case TOKEN_SELECT: return "SELECT";
        case TOKEN_INSERT: return "INSERT";
        case TOKEN_UPDATE: return "UPDATE";
        case TOKEN_DELETE: return "DELETE";
        case TOKEN_CREATE: return "CREATE";
        case TOKEN_BEGIN: return "BEGIN";
        case TOKEN_COMMIT: return "COMMIT";
        case TOKEN_ROLLBACK: return "ROLLBACK";

        case TOKEN_TABLE: return "TABLE";
        case TOKEN_FROM: return "FROM";
        case TOKEN_INTO: return "INTO";
        case TOKEN_VALUES: return "VALUES";
        case TOKEN_WHERE: return "WHERE";
        case TOKEN_SET: return "SET";
        case TOKEN_AND: return "AND";
        case TOKEN_OR: return "OR";
        case TOKEN_PRIMARY: return "PRIMARY";
        case TOKEN_KEY: return "KEY";

        case TOKEN_INTEGER_TYPE: return "INTEGER";
        case TOKEN_TEXT_TYPE: return "TEXT";

        case TOKEN_IDENTIFIER: return "IDENTIFIER";
        case TOKEN_NUMBER: return "NUMBER";
        case TOKEN_STRING: return "STRING";

        case TOKEN_EQUAL: return "EQUAL";
        case TOKEN_NOT_EQUAL: return "NOT_EQUAL";
        case TOKEN_LESS: return "LESS";
        case TOKEN_GREATER: return "GREATER";
        case TOKEN_LESS_EQUAL: return "LESS_EQUAL";
        case TOKEN_GREATER_EQUAL: return "GREATER_EQUAL";

        case TOKEN_ASTERISK: return "ASTERISK";
        case TOKEN_COMMA: return "COMMA";
        case TOKEN_SEMICOLON: return "SEMICOLON";
        case TOKEN_LPAREN: return "LPAREN";
        case TOKEN_RPAREN: return "RPAREN";

        case TOKEN_EOF: return "EOF";
        case TOKEN_INVALID: return "INVALID";

        default: return "UNKNOWN";
    }
}
