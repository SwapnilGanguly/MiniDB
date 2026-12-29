#ifndef TOKENIZER_H
#define TOKENIZER_H

#include <stddef.h>

/* Maximum length of an individual token. */
#define TOKEN_MAX_LENGTH 256

/*
 * Types of tokens supported by MiniDB.
 */
typedef enum {
    /* SQL commands */
    TOKEN_SELECT,
    TOKEN_INSERT,
    TOKEN_UPDATE,
    TOKEN_DELETE,
    TOKEN_CREATE,
    TOKEN_BEGIN,
    TOKEN_COMMIT,
    TOKEN_ROLLBACK,

    /* SQL clauses */
    TOKEN_TABLE,
    TOKEN_FROM,
    TOKEN_INTO,
    TOKEN_VALUES,
    TOKEN_WHERE,
    TOKEN_SET,
    TOKEN_AND,
    TOKEN_OR,
    TOKEN_PRIMARY,
    TOKEN_KEY,

    /* Data types */
    TOKEN_INTEGER_TYPE,
    TOKEN_TEXT_TYPE,

    /* Identifiers and literals */
    TOKEN_IDENTIFIER,
    TOKEN_NUMBER,
    TOKEN_STRING,

    /* Operators */
    TOKEN_EQUAL,
    TOKEN_NOT_EQUAL,
    TOKEN_LESS,
    TOKEN_GREATER,
    TOKEN_LESS_EQUAL,
    TOKEN_GREATER_EQUAL,

    /* Special characters */
    TOKEN_ASTERISK,
    TOKEN_COMMA,
    TOKEN_SEMICOLON,
    TOKEN_LPAREN,
    TOKEN_RPAREN,

    /* Special tokens */
    TOKEN_EOF,
    TOKEN_INVALID

} TokenType;

/*
 * Represents an individual SQL token.
 */
typedef struct {
    TokenType type;
    char value[TOKEN_MAX_LENGTH];
} Token;

/*
 * Converts an SQL query into an array of tokens.
 *
 * Parameters:
 * query       - Input SQL string.
 * tokens      - Output token array.
 * capacity    - Maximum number of tokens the array can hold.
 * token_count - Number of tokens generated.
 *
 * Returns:
 *  0  -> Success
 * -1  -> Invalid input, invalid character, or insufficient capacity.
 */
int tokenize(
    const char *query,
    Token *tokens,
    size_t capacity,
    size_t *token_count
);

/* Returns a readable name for a token type. */
const char *token_type_to_string(TokenType type);

#endif
