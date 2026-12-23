#include <stdio.h>
#include <stddef.h>

#include "tokenizer.h"

int main(void) {

    const char *query =
        "INSERT INTO users VALUES (1, 'Swapnil', 24);";

    Token tokens[64];

    size_t token_count = 0;

    if (tokenize(
            query,
            tokens,
            64,
            &token_count
        ) != 0) {

        printf("Tokenization failed!\n");

        return 1;
    }

    printf("SQL Query:\n%s\n\n", query);

    printf("Generated Tokens:\n");

    for (size_t i = 0; i < token_count; i++) {

        printf(
            "%-15s | %s\n",
            token_type_to_string(tokens[i].type),
            tokens[i].value
        );
    }

    printf("\nTotal tokens: %zu\n", token_count);

    return 0;
}