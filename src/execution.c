#include "execution.h"

#include "btree.h"
#include "catalog.h"
#include "heap.h"
#include "record.h"
#include "transaction.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Number of index entries fetched at a time during a scan. */
#define SCAN_BATCH_SIZE 256

/* An open table: its metadata, its schema and its index. */
typedef struct {
    Database *db;
    TableMetadata metadata;
    TableSchema schema;
    BTree tree;
    int primary_key; /* Column index, or -1 if there is none */
} Table;

/*
 * Report an error. Always returns -1 so that callers can write
 * `return execution_error(...)`.
 */
static int execution_error(const char *format, ...) {
    va_list arguments;

    fflush(stdout);
    fprintf(stderr, "Error: ");

    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);

    fprintf(stderr, "\n");

    return -1;
}

/* ============================================================
 * TABLE ACCESS
 * ============================================================ */

static int open_table(Database *db, const char *name, Table *table) {
    memset(table, 0, sizeof(*table));

    int found = db->catalog_root_page_id == 0
        ? 1
        : catalog_find_table(db, name, &table->metadata);

    if (found == 1) {
        return execution_error("Table '%s' does not exist.", name);
    }

    if (found != 0 ||
        catalog_get_schema(
            db, table->metadata.schema_page_id, &table->schema) != 0) {
        return execution_error("Could not read table '%s'.", name);
    }

    table->db = db;
    table->tree.db = db;
    table->tree.root_page_id = table->metadata.btree_root_page_id;
    table->primary_key = -1;

    for (size_t i = 0; i < table->schema.column_count; i++) {
        if (table->schema.columns[i].is_primary_key) {
            table->primary_key = (int)i;
        }
    }

    return 0;
}

/*
 * Splits and merges can replace the tree's root page. Store the new
 * root in the catalog when that has happened.
 */
static int save_table_root(Table *table) {
    if (table->tree.root_page_id == table->metadata.btree_root_page_id) {
        return 0;
    }

    if (catalog_update_table_root(
            table->db,
            table->metadata.table_name,
            table->tree.root_page_id) != 0) {
        return -1;
    }

    table->metadata.btree_root_page_id = table->tree.root_page_id;

    return 0;
}

static int find_column(const TableSchema *schema, const char *name) {
    for (size_t i = 0; i < schema->column_count; i++) {
        if (strcmp(schema->columns[i].name, name) == 0) {
            return (int)i;
        }
    }

    return -1;
}

static const char *type_name(ColumnType type) {
    return type == COLUMN_TYPE_INTEGER ? "INTEGER" : "TEXT";
}

/*
 * B+ Tree keys are unsigned 32-bit integers. Flipping the sign bit maps
 * signed 32-bit values onto them while preserving their order.
 */
static uint32_t key_from_integer(int32_t value) {
    return (uint32_t)value ^ UINT32_C(0x80000000);
}

static int primary_key_to_index_key(int64_t value, uint32_t *key) {
    if (value < INT32_MIN || value > INT32_MAX) {
        return execution_error(
            "Primary key %" PRId64 " is outside the range %d to %d.",
            value, INT32_MIN, INT32_MAX
        );
    }

    *key = key_from_integer((int32_t)value);

    return 0;
}

static int encode_row(
    const Table *table,
    const SQLValue *values,
    unsigned char *buffer,
    uint16_t *length
) {
    int result = record_serialize(
        &table->schema, values, buffer, RECORD_MAX_SIZE, length
    );

    if (result == 1) {
        return execution_error(
            "Row is too large (the maximum is %d bytes).",
            RECORD_MAX_SIZE
        );
    }

    return result == 0 ? 0 : execution_error("Could not encode row.");
}

/* ============================================================
 * WHERE EVALUATION
 * ============================================================ */

/*
 * Check a WHERE clause against the schema and look up the index of
 * every column it uses.
 */
static int resolve_where(
    const Table *table,
    const WhereClause *where,
    int *columns
) {
    for (size_t i = 0; i < where->condition_count; i++) {
        const WhereCondition *condition = &where->conditions[i];

        columns[i] = find_column(&table->schema, condition->column);

        if (columns[i] < 0) {
            return execution_error(
                "Column '%s' does not exist in table '%s'.",
                condition->column, table->schema.table_name
            );
        }

        ColumnType type = table->schema.columns[columns[i]].type;

        if (condition->value.type != type) {
            return execution_error(
                "Column '%s' is %s and cannot be compared with %s.",
                condition->column, type_name(type),
                type_name(condition->value.type)
            );
        }
    }

    return 0;
}

static int condition_matches(
    const WhereCondition *condition,
    const SQLValue *value
) {
    int order;

    if (value->type == COLUMN_TYPE_INTEGER) {
        int64_t left = value->data.integer_value;
        int64_t right = condition->value.data.integer_value;

        order = (left > right) - (left < right);
    } else {
        order = strcmp(
            value->data.text_value,
            condition->value.data.text_value
        );
    }

    switch (condition->operator) {
        case TOKEN_EQUAL:         return order == 0;
        case TOKEN_NOT_EQUAL:     return order != 0;
        case TOKEN_LESS:          return order < 0;
        case TOKEN_GREATER:       return order > 0;
        case TOKEN_LESS_EQUAL:    return order <= 0;
        case TOKEN_GREATER_EQUAL: return order >= 0;
        default:                  return 0;
    }
}

/*
 * The clause is a list of AND groups separated by OR. It matches if
 * every condition of at least one group matches.
 */
static int where_matches(
    const WhereClause *where,
    const int *columns,
    const SQLValue *values
) {
    if (where->condition_count == 0) {
        return 1;
    }

    int group_matches = 1;

    for (size_t i = 0; i < where->condition_count; i++) {
        group_matches = group_matches && condition_matches(
            &where->conditions[i], &values[columns[i]]
        );

        int group_ends =
            i + 1 == where->condition_count ||
            where->connectors[i] == TOKEN_OR;

        if (group_ends) {
            if (group_matches) {
                return 1;
            }

            group_matches = 1;
        }
    }

    return 0;
}

/*
 * Work out which index keys can satisfy the WHERE clause.
 *
 * Conditions on the primary key narrow the range, provided that all
 * conditions are joined by AND. Everything else needs a full scan.
 *
 * Returns 1 if the range is non-empty and 0 if no row can match.
 */
static int plan_index_range(
    const Table *table,
    const WhereClause *where,
    const int *columns,
    uint32_t *first_key,
    uint32_t *last_key
) {
    *first_key = 0;
    *last_key = UINT32_MAX;

    if (table->primary_key < 0) {
        return 1;
    }

    for (size_t i = 0; i + 1 < where->condition_count; i++) {
        if (where->connectors[i] == TOKEN_OR) {
            return 1;
        }
    }

    int64_t low = INT32_MIN;
    int64_t high = INT32_MAX;

    for (size_t i = 0; i < where->condition_count; i++) {
        if (columns[i] != table->primary_key) {
            continue;
        }

        int64_t value = where->conditions[i].value.data.integer_value;
        TokenType operator = where->conditions[i].operator;

        /* Comparing first keeps `value + 1` and `value - 1` in range. */
        if (operator == TOKEN_EQUAL || operator == TOKEN_GREATER_EQUAL) {
            low = value > low ? value : low;
        } else if (operator == TOKEN_GREATER && value >= low) {
            if (value >= high) {
                return 0;
            }
            low = value + 1;
        }

        if (operator == TOKEN_EQUAL || operator == TOKEN_LESS_EQUAL) {
            high = value < high ? value : high;
        } else if (operator == TOKEN_LESS && value <= high) {
            if (value <= low) {
                return 0;
            }
            high = value - 1;
        }

        if (low > high) {
            return 0;
        }
    }

    *first_key = key_from_integer((int32_t)low);
    *last_key = key_from_integer((int32_t)high);

    return 1;
}

/* ============================================================
 * TABLE SCAN
 * ============================================================ */

/*
 * Receives each matching row. Must not modify the table.
 * A nonzero return value stops the scan.
 */
typedef int (*ScanCallback)(
    void *context,
    uint32_t key,
    RecordLocation location,
    const SQLValue *values
);

static int scan_table(
    Table *table,
    const WhereClause *where,
    ScanCallback callback,
    void *context
) {
    int columns[SQL_MAX_CONDITIONS];
    uint32_t next_key;
    uint32_t last_key;

    if (resolve_where(table, where, columns) != 0) {
        return -1;
    }

    if (!plan_index_range(table, where, columns, &next_key, &last_key)) {
        return 0;
    }

    while (1) {
        uint32_t keys[SCAN_BATCH_SIZE];
        RecordLocation locations[SCAN_BATCH_SIZE];
        size_t count;

        if (btree_context_range_search(
                &table->tree, next_key, last_key,
                keys, locations, SCAN_BATCH_SIZE, &count) != 0) {
            return execution_error(
                "Could not read the index of table '%s'.",
                table->schema.table_name
            );
        }

        for (size_t i = 0; i < count; i++) {
            unsigned char record[RECORD_MAX_SIZE];
            uint16_t length;
            SQLValue values[SQL_MAX_COLUMNS];

            /* Keys out of order would make the scan go in circles. */
            if (keys[i] < next_key || (i > 0 && keys[i] <= keys[i - 1])) {
                return execution_error(
                    "The index of table '%s' is damaged.",
                    table->schema.table_name
                );
            }

            if (heap_read(
                    table->db, locations[i], record,
                    sizeof(record), &length) != 0 ||
                record_deserialize(
                    &table->schema, record, length, values) != 0) {
                return execution_error(
                    "Could not read a row of table '%s'.",
                    table->schema.table_name
                );
            }

            if (where_matches(where, columns, values) &&
                callback(context, keys[i], locations[i], values) != 0) {
                return -1;
            }
        }

        if (count < SCAN_BATCH_SIZE || keys[count - 1] == last_key) {
            return 0;
        }

        next_key = keys[count - 1] + 1;
    }
}

/* ============================================================
 * CREATE TABLE
 * ============================================================ */

static int execute_create_table(
    Database *db,
    const CreateTableStatement *statement
) {
    /* The catalog reports the specific reason for a rejection. */
    if (catalog_create_table(db, statement) != 0) {
        return execution_error(
            "Could not create table '%s'.", statement->table_name
        );
    }

    printf("Table created successfully.\n");

    return 0;
}

/* ============================================================
 * INSERT
 * ============================================================ */

static int execute_insert(
    Database *db,
    const InsertStatement *statement
) {
    Table table;

    if (open_table(db, statement->table_name, &table) != 0) {
        return -1;
    }

    const TableSchema *schema = &table.schema;

    if (statement->value_count != schema->column_count) {
        return execution_error(
            "Table '%s' has %zu columns but %zu values were given.",
            schema->table_name, schema->column_count,
            statement->value_count
        );
    }

    for (size_t i = 0; i < schema->column_count; i++) {
        if (statement->values[i].type != schema->columns[i].type) {
            return execution_error(
                "Column '%s' expects %s but got %s.",
                schema->columns[i].name,
                type_name(schema->columns[i].type),
                type_name(statement->values[i].type)
            );
        }
    }

    unsigned char record[RECORD_MAX_SIZE];
    uint16_t length;

    if (encode_row(&table, statement->values, record, &length) != 0) {
        return -1;
    }

    uint32_t key;

    if (table.primary_key >= 0) {
        int64_t value =
            statement->values[table.primary_key].data.integer_value;
        RecordLocation existing;

        if (primary_key_to_index_key(value, &key) != 0) {
            return -1;
        }

        int found = btree_context_search(&table.tree, key, &existing);

        if (found == 0) {
            return execution_error(
                "Duplicate primary key %" PRId64 ".", value
            );
        }

        if (found != 1) {
            return execution_error("Could not search the index.");
        }
    } else {
        /* Tables without a primary key are indexed by a hidden row ID. */
        int result = btree_context_max_key(&table.tree, &key);

        if (result < 0) {
            return execution_error("Could not search the index.");
        }

        if (result == 0 && key == UINT32_MAX) {
            return execution_error(
                "Table '%s' has no row IDs left.", schema->table_name
            );
        }

        key = result == 1 ? 1 : key + 1;
    }

    RecordLocation location;

    if (heap_insert(
            db, table.metadata.schema_page_id,
            record, length, &location) != 0) {
        return execution_error("Could not store the row.");
    }

    if (btree_context_insert(&table.tree, key, location) != 1) {
        return execution_error("Could not update the index.");
    }

    if (save_table_root(&table) != 0) {
        return execution_error("Could not update the catalog.");
    }

    printf("1 record inserted.\n");

    return 0;
}

/* ============================================================
 * SELECT
 * ============================================================ */

typedef struct {
    int columns[SQL_MAX_COLUMNS]; /* Schema index of each output column */
    size_t column_count;
    RowCallback callback;
    void *context;
} Projection;

static int resolve_projection(
    const Table *table,
    const SelectStatement *statement,
    Projection *projection
) {
    if (statement->select_all) {
        projection->column_count = table->schema.column_count;

        for (size_t i = 0; i < projection->column_count; i++) {
            projection->columns[i] = (int)i;
        }

        return 0;
    }

    projection->column_count = statement->column_count;

    for (size_t i = 0; i < statement->column_count; i++) {
        projection->columns[i] =
            find_column(&table->schema, statement->columns[i]);

        if (projection->columns[i] < 0) {
            return execution_error(
                "Column '%s' does not exist in table '%s'.",
                statement->columns[i], table->schema.table_name
            );
        }
    }

    return 0;
}

static int project_row(
    void *context,
    uint32_t key,
    RecordLocation location,
    const SQLValue *values
) {
    (void)key;
    (void)location;

    const Projection *projection = context;
    SQLValue output[SQL_MAX_COLUMNS];

    for (size_t i = 0; i < projection->column_count; i++) {
        output[i] = values[projection->columns[i]];
    }

    return projection->callback(
        projection->context, output, projection->column_count
    );
}

int execute_select(
    Database *db,
    const SelectStatement *statement,
    RowCallback callback,
    void *context
) {
    if (db == NULL || statement == NULL || callback == NULL) {
        return -1;
    }

    Table table;
    Projection projection = { .callback = callback, .context = context };

    if (open_table(db, statement->table_name, &table) != 0 ||
        resolve_projection(&table, statement, &projection) != 0) {
        return -1;
    }

    return scan_table(&table, &statement->where, project_row, &projection);
}

/* State for printing a result as an aligned table. */
typedef struct {
    int widths[SQL_MAX_COLUMNS];
    size_t row_count;
} ResultPrinter;

/* Number of characters in a UTF-8 string. */
static int display_width(const char *text) {
    int width = 0;

    for (; *text != '\0'; text++) {
        if (((unsigned char)*text & 0xC0) != 0x80) {
            width++;
        }
    }

    return width;
}

/* Text form of a value. `buffer` is used only for integers. */
static const char *value_text(
    const SQLValue *value,
    char *buffer,
    size_t capacity
) {
    if (value->type == COLUMN_TYPE_TEXT) {
        return value->data.text_value;
    }

    snprintf(buffer, capacity, "%" PRId64, value->data.integer_value);

    return buffer;
}

static void widen_column(ResultPrinter *printer, size_t i, const char *text) {
    int width = display_width(text);

    if (width > printer->widths[i]) {
        printer->widths[i] = width;
    }
}

static int measure_row(
    void *context,
    const SQLValue *values,
    size_t value_count
) {
    ResultPrinter *printer = context;

    for (size_t i = 0; i < value_count; i++) {
        char number[32];

        widen_column(
            printer, i, value_text(&values[i], number, sizeof(number))
        );
    }

    printer->row_count++;

    return 0;
}

static void print_cell(const char *text, int width) {
    printf("| %s%*s ", text, width - display_width(text), "");
}

static int print_row(
    void *context,
    const SQLValue *values,
    size_t value_count
) {
    const ResultPrinter *printer = context;

    for (size_t i = 0; i < value_count; i++) {
        char number[32];

        print_cell(
            value_text(&values[i], number, sizeof(number)),
            printer->widths[i]
        );
    }

    printf("|\n");

    return 0;
}

static void print_separator(const ResultPrinter *printer, size_t count) {
    for (size_t i = 0; i < count; i++) {
        printf("+");

        for (int j = 0; j < printer->widths[i] + 2; j++) {
            printf("-");
        }
    }

    printf("+\n");
}

/*
 * Runs the query twice: once to find the column widths and once to
 * print. This keeps memory use constant for any number of rows.
 */
static int execute_select_and_print(
    Database *db,
    const SelectStatement *statement
) {
    Table table;
    Projection projection = {0};
    ResultPrinter printer = {0};

    if (open_table(db, statement->table_name, &table) != 0 ||
        resolve_projection(&table, statement, &projection) != 0) {
        return -1;
    }

    size_t count = projection.column_count;

    for (size_t i = 0; i < count; i++) {
        widen_column(
            &printer, i,
            table.schema.columns[projection.columns[i]].name
        );
    }

    projection.context = &printer;
    projection.callback = measure_row;

    if (scan_table(
            &table, &statement->where, project_row, &projection) != 0) {
        return -1;
    }

    if (printer.row_count > 0) {
        print_separator(&printer, count);

        for (size_t i = 0; i < count; i++) {
            print_cell(
                table.schema.columns[projection.columns[i]].name,
                printer.widths[i]
            );
        }

        printf("|\n");
        print_separator(&printer, count);

        projection.callback = print_row;

        if (scan_table(
                &table, &statement->where,
                project_row, &projection) != 0) {
            return -1;
        }

        print_separator(&printer, count);
    }

    printf("%zu row%s returned.\n",
           printer.row_count, printer.row_count == 1 ? "" : "s");

    return 0;
}

/* ============================================================
 * COLLECTING ROWS TO MODIFY
 *
 * UPDATE and DELETE first collect all matching rows and then change
 * them, so a scan never runs over a tree that is being modified.
 * ============================================================ */

typedef struct {
    uint32_t key;
    RecordLocation location;
} RowReference;

typedef struct {
    RowReference *rows;
    size_t count;
    size_t capacity;
} RowList;

static int row_list_add(
    RowList *list,
    uint32_t key,
    RecordLocation location
) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 64 : list->capacity * 2;
        RowReference *rows =
            realloc(list->rows, capacity * sizeof(*rows));

        if (rows == NULL) {
            return execution_error("Out of memory.");
        }

        list->rows = rows;
        list->capacity = capacity;
    }

    list->rows[list->count].key = key;
    list->rows[list->count].location = location;
    list->count++;

    return 0;
}

static int collect_row(
    void *context,
    uint32_t key,
    RecordLocation location,
    const SQLValue *values
) {
    (void)values;

    return row_list_add(context, key, location);
}

/* ============================================================
 * UPDATE
 * ============================================================ */

typedef struct {
    const Table *table;
    const UpdateStatement *statement;
    int columns[SQL_MAX_COLUMNS]; /* Schema index of each assignment */
    RowList rows;
} UpdateContext;

static void apply_assignments(
    const UpdateContext *update,
    SQLValue *values
) {
    for (size_t i = 0; i < update->statement->assignment_count; i++) {
        values[update->columns[i]] =
            update->statement->assignments[i].value;
    }
}

/*
 * Collect a matching row after checking that its new version fits, so
 * that an oversized row is rejected before anything is modified.
 */
static int collect_update_row(
    void *context,
    uint32_t key,
    RecordLocation location,
    const SQLValue *values
) {
    UpdateContext *update = context;
    SQLValue updated[SQL_MAX_COLUMNS];
    unsigned char record[RECORD_MAX_SIZE];
    uint16_t length;

    memcpy(updated, values,
           update->table->schema.column_count * sizeof(*updated));
    apply_assignments(update, updated);

    if (encode_row(update->table, updated, record, &length) != 0) {
        return -1;
    }

    return row_list_add(&update->rows, key, location);
}

static int update_row(
    Table *table,
    const UpdateContext *update,
    const RowReference *row,
    uint32_t new_key
) {
    unsigned char record[RECORD_MAX_SIZE];
    uint16_t length;
    SQLValue values[SQL_MAX_COLUMNS];

    if (heap_read(
            table->db, row->location, record,
            sizeof(record), &length) != 0 ||
        record_deserialize(
            &table->schema, record, length, values) != 0) {
        return -1;
    }

    apply_assignments(update, values);

    RecordLocation location = row->location;

    if (record_serialize(
            &table->schema, values, record,
            sizeof(record), &length) != 0 ||
        heap_update(
            table->db, table->metadata.schema_page_id,
            &location, record, length) != 0) {
        return -1;
    }

    if (new_key != row->key) {
        if (btree_context_insert(&table->tree, new_key, location) != 1 ||
            btree_context_delete(&table->tree, row->key) != 1) {
            return -1;
        }

        return 0;
    }

    if (location.page_id != row->location.page_id ||
        location.slot_id != row->location.slot_id) {
        return btree_context_update_location(
            &table->tree, row->key, location
        ) == 1 ? 0 : -1;
    }

    return 0;
}

static int run_update(Table *table, UpdateContext *update) {
    const UpdateStatement *statement = update->statement;
    const SQLValue *new_primary_key = NULL;

    for (size_t i = 0; i < statement->assignment_count; i++) {
        const Assignment *assignment = &statement->assignments[i];
        int column = find_column(&table->schema, assignment->column);

        if (column < 0) {
            return execution_error(
                "Column '%s' does not exist in table '%s'.",
                assignment->column, table->schema.table_name
            );
        }

        for (size_t j = 0; j < i; j++) {
            if (update->columns[j] == column) {
                return execution_error(
                    "Column '%s' is assigned more than once.",
                    assignment->column
                );
            }
        }

        ColumnType type = table->schema.columns[column].type;

        if (assignment->value.type != type) {
            return execution_error(
                "Column '%s' expects %s but got %s.",
                assignment->column, type_name(type),
                type_name(assignment->value.type)
            );
        }

        update->columns[i] = column;

        if (column == table->primary_key) {
            new_primary_key = &assignment->value;
        }
    }

    uint32_t new_key = 0;

    if (new_primary_key != NULL &&
        primary_key_to_index_key(
            new_primary_key->data.integer_value, &new_key) != 0) {
        return -1;
    }

    if (scan_table(
            table, &statement->where,
            collect_update_row, update) != 0) {
        return -1;
    }

    /* Check the uniqueness of a new primary key before any change. */
    if (new_primary_key != NULL && update->rows.count > 0) {
        RecordLocation existing;
        int found = 1;

        if (update->rows.count == 1 && update->rows.rows[0].key != new_key) {
            found = btree_context_search(&table->tree, new_key, &existing);
        }

        if (found < 0) {
            return execution_error("Could not search the index.");
        }

        if (update->rows.count > 1 || found == 0) {
            return execution_error(
                "Duplicate primary key %" PRId64 ".",
                new_primary_key->data.integer_value
            );
        }
    }

    for (size_t i = 0; i < update->rows.count; i++) {
        const RowReference *row = &update->rows.rows[i];

        int result = update_row(
            table, update, row,
            new_primary_key != NULL ? new_key : row->key
        );

        if (save_table_root(table) != 0 || result != 0) {
            return execution_error(
                "Could not update row %zu of %zu.",
                i + 1, update->rows.count
            );
        }
    }

    printf("%zu record%s updated.\n",
           update->rows.count, update->rows.count == 1 ? "" : "s");

    return 0;
}

static int execute_update(
    Database *db,
    const UpdateStatement *statement
) {
    Table table;

    if (open_table(db, statement->table_name, &table) != 0) {
        return -1;
    }

    UpdateContext update = { .table = &table, .statement = statement };
    int result = run_update(&table, &update);

    free(update.rows.rows);

    return result;
}

/* ============================================================
 * DELETE
 * ============================================================ */

static int run_delete(
    Table *table,
    const DeleteStatement *statement,
    RowList *list
) {
    if (scan_table(table, &statement->where, collect_row, list) != 0) {
        return -1;
    }

    for (size_t i = 0; i < list->count; i++) {
        /* Remove the index entry first so that it never dangles. */
        int result = btree_context_delete(&table->tree, list->rows[i].key);

        if (save_table_root(table) != 0 || result != 1 ||
            heap_delete(
                table->db, table->metadata.schema_page_id,
                list->rows[i].location) != 0) {
            return execution_error(
                "Could not delete row %zu of %zu.",
                i + 1, list->count
            );
        }
    }

    printf("%zu record%s deleted.\n",
           list->count, list->count == 1 ? "" : "s");

    return 0;
}

static int execute_delete(
    Database *db,
    const DeleteStatement *statement
) {
    Table table;
    RowList list = {0};

    if (open_table(db, statement->table_name, &table) != 0) {
        return -1;
    }

    int result = run_delete(&table, statement, &list);

    free(list.rows);

    return result;
}

/* ============================================================
 * ENTRY POINT
 * ============================================================ */

/* ============================================================
 * TRANSACTIONS
 * ============================================================ */

static int disk_error(void) {
    return execution_error(
        "A disk error occurred. Close and reopen the database."
    );
}

static int execute_transaction_control(Database *db, StatementType type) {
    if (type == STATEMENT_BEGIN) {
        if (transaction_is_active(db)) {
            return execution_error("A transaction is already active.");
        }

        if (transaction_begin(db) != 0) {
            return execution_error("Could not start a transaction.");
        }

        printf("Transaction started.\n");

        return 0;
    }

    if (!transaction_is_active(db)) {
        return execution_error("No transaction is active.");
    }

    int commit = type == STATEMENT_COMMIT;
    int result = commit
        ? transaction_commit(db)
        : transaction_rollback(db);

    if (transaction_state(db) == TRANSACTION_FAILED) {
        return disk_error();
    }

    if (result != 0) {
        return execution_error(
            "Could not write to disk; the transaction was rolled back."
        );
    }

    printf(commit ? "Transaction committed.\n"
                  : "Transaction rolled back.\n");

    return 0;
}

static int run_statement(
    Database *db,
    const SQLStatement *statement
) {
    switch (statement->type) {
        case STATEMENT_CREATE_TABLE:
            return execute_create_table(db, &statement->data.create_table);

        case STATEMENT_INSERT:
            return execute_insert(db, &statement->data.insert);

        case STATEMENT_SELECT:
            return execute_select_and_print(db, &statement->data.select);

        case STATEMENT_UPDATE:
            return execute_update(db, &statement->data.update);

        case STATEMENT_DELETE:
            return execute_delete(db, &statement->data.delete_from);

        case STATEMENT_BEGIN:
        case STATEMENT_COMMIT:
        case STATEMENT_ROLLBACK:
            return execute_transaction_control(db, statement->type);
    }

    return execution_error("Unknown SQL statement.");
}

/*
 * Run a statement that changes data. It takes effect completely or not
 * at all, whether or not it is part of a larger transaction.
 */
static int run_modifying_statement(
    Database *db,
    const SQLStatement *statement
) {
    /* Outside BEGIN ... COMMIT, each statement is its own transaction. */
    if (!transaction_is_active(db)) {
        if (transaction_begin(db) != 0) {
            return execution_error("Could not start a transaction.");
        }

        if (run_statement(db, statement) != 0) {
            return transaction_rollback(db) == 0
                ? -1
                : disk_error();
        }

        if (transaction_commit(db) != 0) {
            return transaction_state(db) == TRANSACTION_FAILED
                ? disk_error()
                : execution_error(
                      "Could not write to disk; "
                      "the statement was rolled back.");
        }

        return 0;
    }

    if (transaction_begin_statement(db) != 0) {
        return execution_error("Could not start the statement.");
    }

    int result = run_statement(db, statement);

    if (result == 0 && transaction_end_statement(db) != 0) {
        result = execution_error(
            "Out of memory; the statement was rolled back."
        );
    }

    if (result != 0 && transaction_is_active(db) &&
        transaction_rollback_statement(db) != 0) {
        return disk_error();
    }

    return result;
}

int execute_statement(
    Database *db,
    const SQLStatement *statement
) {
    if (db == NULL || statement == NULL) {
        return execution_error("Invalid execution arguments.");
    }

    if (transaction_state(db) == TRANSACTION_FAILED) {
        return disk_error();
    }

    switch (statement->type) {
        case STATEMENT_CREATE_TABLE:
        case STATEMENT_INSERT:
        case STATEMENT_UPDATE:
        case STATEMENT_DELETE:
            return run_modifying_statement(db, statement);

        default:
            return run_statement(db, statement);
    }
}
