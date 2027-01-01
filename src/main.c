/* For getline(), isatty() and strcasecmp(). */
#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "catalog.h"
#include "database.h"
#include "parser.h"
#include "session.h"
#include "tokenizer.h"
#include "wal.h"

#define DEFAULT_DATABASE_FILE "data/minidb.db"
#define MAX_TOKENS 256

/* SQL text collected until a complete statement has been entered. */
typedef struct {
    char *text;
    size_t length;
    size_t capacity;
    int in_string;
} StatementBuffer;

static int buffer_append(StatementBuffer *buffer, char character) {
    if (buffer->length + 1 >= buffer->capacity) {
        size_t capacity =
            buffer->capacity == 0 ? 256 : buffer->capacity * 2;
        char *text = realloc(buffer->text, capacity);

        if (text == NULL) {
            return -1;
        }

        buffer->text = text;
        buffer->capacity = capacity;
    }

    buffer->text[buffer->length++] = character;
    buffer->text[buffer->length] = '\0';

    return 0;
}

static void buffer_clear(StatementBuffer *buffer) {
    buffer->length = 0;
    buffer->in_string = 0;
}

static int buffer_is_blank(const StatementBuffer *buffer) {
    for (size_t i = 0; i < buffer->length; i++) {
        if (!isspace((unsigned char)buffer->text[i])) {
            return 0;
        }
    }

    return 1;
}

static int run_sql(Session *session, const char *sql) {
    static Token tokens[MAX_TOKENS];
    static SQLStatement statement;

    size_t token_count;
    char message[256];

    if (tokenize(sql, tokens, MAX_TOKENS, &token_count) != 0) {
        fflush(stdout);
        fprintf(stderr,
                "Error: Unrecognized character, unterminated string, "
                "or a statement or value that is too long.\n");
        return -1;
    }

    /* A lone semicolon is an empty statement. */
    if (tokens[0].type == TOKEN_SEMICOLON && token_count == 2) {
        return 0;
    }

    if (parse_tokens(
            tokens, token_count, &statement,
            message, sizeof(message)) != 0) {
        fflush(stdout);
        fprintf(stderr, "Syntax error: %s.\n", message);
        return -1;
    }

    return session_execute(session, &statement);
}

/* ============================================================
 * SHELL COMMANDS
 * ============================================================ */

static void print_help(void) {
    printf(
        "SQL statements end with a semicolon:\n"
        "  CREATE TABLE name (column INT|TEXT [PRIMARY KEY], ...);\n"
        "  INSERT INTO name VALUES (value, ...);\n"
        "  SELECT *|column, ... FROM name [WHERE ...];\n"
        "  UPDATE name SET column = value, ... [WHERE ...];\n"
        "  DELETE FROM name [WHERE ...];\n"
        "  BEGIN;  COMMIT;  ROLLBACK;\n"
        "\n"
        "Shell commands:\n"
        "  .tables          List all tables\n"
        "  .schema [table]  Show table definitions\n"
        "  .stats           Show buffer pool statistics\n"
        "  .help            Show this help\n"
        "  .exit            Leave MiniDB (also EXIT or QUIT)\n"
    );
}

static int print_table_name(const TableMetadata *metadata, void *context) {
    (void)context;
    printf("%s\n", metadata->table_name);

    return 0;
}

/* Context for .schema. */
typedef struct {
    Database *db;
    const char *table_name; /* NULL shows every table */
    int found;
} SchemaRequest;

static int print_schema(const TableMetadata *metadata, void *context) {
    SchemaRequest *request = context;
    TableSchema schema;

    if (request->table_name != NULL &&
        strcmp(request->table_name, metadata->table_name) != 0) {
        return 0;
    }

    if (catalog_get_schema(
            request->db, metadata->schema_page_id, &schema) != 0) {
        return -1;
    }

    request->found = 1;
    printf("CREATE TABLE %s (\n", schema.table_name);

    for (size_t i = 0; i < schema.column_count; i++) {
        printf("    %s %s%s%s\n",
               schema.columns[i].name,
               schema.columns[i].type == COLUMN_TYPE_INTEGER
                   ? "INTEGER" : "TEXT",
               schema.columns[i].is_primary_key ? " PRIMARY KEY" : "",
               i + 1 < schema.column_count ? "," : "");
    }

    printf(");\n");

    return 0;
}

static void print_stats(const Database *db) {
    BufferPoolStats stats;

    buffer_pool_get_stats(db->pager.pool, &stats);

    uint64_t accesses = stats.hits + stats.misses;

    printf("Database pages:  %" PRIu32 "\n", db->pager.page_count);
    printf("Buffer frames:   %zu\n",
           buffer_pool_frame_count(db->pager.pool));
    printf("Page accesses:   %" PRIu64 " (%.1f%% from memory)\n",
           accesses,
           accesses == 0 ? 0.0 : 100.0 * (double)stats.hits /
                                 (double)accesses);
    printf("Evictions:       %" PRIu64 "\n", stats.evictions);
    printf("Pages read:      %" PRIu64 "\n", stats.disk_reads);
    printf("Pages written:   %" PRIu64 "\n", stats.disk_writes);
    printf("Log size:        %" PRIu64 " bytes\n", wal_size(db->wal));
}

/* Runs a command that starts with a dot. Returns -1 on failure. */
static int run_shell_command(Database *db, char *line) {
    char *command = strtok(line, " \t\r\n");
    char *argument = strtok(NULL, " \t\r\n");

    if (strcmp(command, ".help") == 0) {
        print_help();
        return 0;
    }

    if (strcmp(command, ".stats") == 0) {
        print_stats(db);
        return 0;
    }

    if (strcmp(command, ".tables") == 0) {
        return catalog_list_tables(db, print_table_name, NULL);
    }

    if (strcmp(command, ".schema") == 0) {
        SchemaRequest request = { .db = db, .table_name = argument };

        if (catalog_list_tables(db, print_schema, &request) != 0) {
            fprintf(stderr, "Error: Could not read the catalog.\n");
            return -1;
        }

        if (argument != NULL && !request.found) {
            fprintf(stderr, "Error: Table '%s' does not exist.\n",
                    argument);
            return -1;
        }

        return 0;
    }

    fprintf(stderr, "Unknown command: %s (try .help)\n", command);

    return -1;
}

static int is_exit_command(const char *line) {
    char word[8];
    size_t length = strcspn(line, " \t\r\n;");

    if (length >= sizeof(word) ||
        line[length + strspn(line + length, " \t\r\n;")] != '\0') {
        return 0;
    }

    memcpy(word, line, length);
    word[length] = '\0';

    return strcasecmp(word, "exit") == 0 ||
           strcasecmp(word, "quit") == 0 ||
           strcmp(word, ".exit") == 0 ||
           strcmp(word, ".quit") == 0;
}

/* ============================================================
 * MAIN LOOP
 * ============================================================ */

/* Returns the number of statements and commands that failed. */
static size_t run_shell(Session *session, int interactive) {
    StatementBuffer buffer = {0};
    char *line = NULL;
    size_t line_capacity = 0;
    size_t failures = 0;

    while (1) {
        if (interactive) {
            printf(buffer_is_blank(&buffer) ? "minidb> " : "   ...> ");
            fflush(stdout);
        }

        ssize_t length = getline(&line, &line_capacity, stdin);

        if (length < 0) {
            if (interactive) {
                printf("\n");
            }
            break;
        }

        /* A NUL byte would hide the rest of the line. */
        if (strlen(line) != (size_t)length) {
            fflush(stdout);
            fprintf(stderr, "Error: The input contains a NUL byte; "
                            "the statement was ignored.\n");
            buffer_clear(&buffer);
            failures++;
            continue;
        }

        /* Commands are recognized only between statements. */
        if (buffer_is_blank(&buffer)) {
            char *start = line + strspn(line, " \t\r\n");

            if (*start == '\0') {
                continue;
            }

            if (is_exit_command(start)) {
                break;
            }

            if (*start == '.') {
                if (run_shell_command(session->db, start) != 0) {
                    failures++;
                }
                continue;
            }
        }

        for (const char *c = line; *c != '\0'; c++) {
            if (buffer_append(&buffer, *c) != 0) {
                fprintf(stderr, "Error: Out of memory.\n");
                free(buffer.text);
                free(line);
                return failures + 1;
            }

            if (*c == '\'') {
                buffer.in_string = !buffer.in_string;
            } else if (*c == ';' && !buffer.in_string) {
                if (run_sql(session, buffer.text) != 0) {
                    failures++;
                }
                buffer_clear(&buffer);
            }
        }
    }

    /* Accept a final statement without a semicolon from a script. */
    if (!interactive && !buffer_is_blank(&buffer) &&
        run_sql(session, buffer.text) != 0) {
        failures++;
    }

    free(buffer.text);
    free(line);

    return failures;
}

int main(int argc, char **argv) {
    if (argc > 2) {
        fprintf(stderr, "Usage: %s [database file]\n", argv[0]);
        return 1;
    }

    const char *filename = argc == 2 ? argv[1] : DEFAULT_DATABASE_FILE;
    int interactive = isatty(STDIN_FILENO);
    Database db;

    if (interactive) {
        printf("========================================\n"
               "              MiniDB\n"
               "       A Database Built from C\n"
               "========================================\n\n");
    }

    int exists = access(filename, F_OK) == 0;
    int result = exists
        ? database_open(&db, filename)
        : database_create(&db, filename);

    if (result != 0) {
        fprintf(stderr, "Could not open database: %s\n", filename);
        return 1;
    }

    if (interactive) {
        printf("Database %s: %s\nType .help for help.\n\n",
               exists ? "opened" : "created", filename);
    }

    if (db.recovery.committed + db.recovery.undone > 0) {
        fprintf(stderr, "MiniDB was not closed properly. "
                        "Committed transactions restored: %" PRIu64 "\n",
                db.recovery.committed);
    }

    Session session;

    session_open(&session, &db);

    size_t failures = run_shell(&session, interactive);

    if (session.in_transaction) {
        fflush(stdout);
        fprintf(stderr, "The open transaction was not committed "
                        "and is rolled back.\n");
    }

    int closed = session_close(&session);

    if (database_close(&db) != 0 || closed != 0) {
        return 1;
    }

    if (interactive) {
        printf("Database closed.\n");
        return 0;
    }

    return failures == 0 ? 0 : 1;
}
