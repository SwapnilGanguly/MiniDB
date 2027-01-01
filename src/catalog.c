#include "catalog.h"
#include "btree.h"
#include "common.h"

#include <stdio.h>
#include <string.h>

/* ============================================================
 * PAGE LAYOUT
 * ============================================================ */

/* Catalog page header offsets */
#define CATALOG_MAGIC_OFFSET 0
#define CATALOG_COUNT_OFFSET 8
#define CATALOG_NEXT_PAGE_OFFSET 12
#define CATALOG_ENTRIES_OFFSET 16

/* Catalog entry offsets */
#define CATALOG_ENTRY_NAME_OFFSET 0
#define CATALOG_ENTRY_ROOT_OFFSET 64
#define CATALOG_ENTRY_SCHEMA_OFFSET 68

/* Schema page offsets */
#define SCHEMA_MAGIC_OFFSET 0
#define SCHEMA_COUNT_OFFSET 8
#define SCHEMA_NAME_OFFSET 12
#define SCHEMA_COLUMNS_OFFSET 76

/* Heap directory page ID, stored after space for SQL_MAX_COLUMNS columns */
#define SCHEMA_HEAP_DIRECTORY_OFFSET \
    (SCHEMA_COLUMNS_OFFSET + SQL_MAX_COLUMNS * SCHEMA_COLUMN_ENTRY_SIZE)

/* Schema column offsets */
#define SCHEMA_COLUMN_NAME_OFFSET 0
#define SCHEMA_COLUMN_TYPE_OFFSET 64
#define SCHEMA_COLUMN_PRIMARY_OFFSET 65

/* ============================================================
 * INTEGER SERIALIZATION HELPERS
 * ============================================================ */

static void write_uint32(unsigned char *buffer, uint32_t value) {
    buffer[0] = (unsigned char)value;
    buffer[1] = (unsigned char)(value >> 8);
    buffer[2] = (unsigned char)(value >> 16);
    buffer[3] = (unsigned char)(value >> 24);
}

static uint32_t read_uint32(const unsigned char *buffer) {
    return (uint32_t)buffer[0]
         | ((uint32_t)buffer[1] << 8)
         | ((uint32_t)buffer[2] << 16)
         | ((uint32_t)buffer[3] << 24);
}

/* ============================================================
 * VALIDATION
 * ============================================================ */

static int valid_table_name(const char *name) {
    return name != NULL &&
           name[0] != '\0' &&
           strlen(name) < CATALOG_TABLE_NAME_SIZE;
}

/* ============================================================
 * CATALOG PAGE INITIALIZATION
 * ============================================================ */

static void initialize_catalog_page(unsigned char *page) {
    memset(page, 0, MINIDB_PAGE_SIZE);

    memcpy(
        page + CATALOG_MAGIC_OFFSET,
        CATALOG_PAGE_MAGIC,
        CATALOG_PAGE_MAGIC_SIZE
    );

    write_uint32(page + CATALOG_COUNT_OFFSET, 0);
    write_uint32(page + CATALOG_NEXT_PAGE_OFFSET, 0);
}

/*
 * Read a catalog page and check its magic number and entry count.
 */
static int read_catalog_page(
    Database *db,
    uint32_t page_id,
    unsigned char *page
) {
    if (pager_read_page(&db->pager, page_id, page) != 0 ||
        memcmp(
            page + CATALOG_MAGIC_OFFSET,
            CATALOG_PAGE_MAGIC,
            CATALOG_PAGE_MAGIC_SIZE
        ) != 0 ||
        read_uint32(page + CATALOG_COUNT_OFFSET) >
            CATALOG_MAX_TABLES_PER_PAGE) {
        return -1;
    }

    return 0;
}

/* ============================================================
 * CATALOG INITIALIZATION
 * ============================================================ */

int catalog_initialize(Database *db) {
    if (db == NULL || db->pager.file == NULL) {
        return -1;
    }

    /* Catalog already exists. */
    if (db->catalog_root_page_id != 0) {
        return 0;
    }

    uint32_t catalog_page_id;

    if (pager_allocate_page(
            &db->pager,
            &catalog_page_id
        ) != 0) {
        return -1;
    }

    unsigned char page[MINIDB_PAGE_SIZE];

    initialize_catalog_page(page);

    if (pager_write_page(
            &db->pager,
            catalog_page_id,
            page
        ) != 0) {
        return -1;
    }

    if (database_set_catalog_root_page_id(
            db,
            catalog_page_id
        ) != 0) {
        return -1;
    }

    return 0;
}

/*
 * Call once per page while following a chain of catalog pages. A chain
 * longer than the file must contain a cycle, so the file is damaged.
 */
static int link_cycle(const Database *db, uint32_t *visited) {
    return (*visited)++ >= db->pager.page_count;
}

/* ============================================================
 * FIND TABLE
 * ============================================================ */

int catalog_find_table(
    Database *db,
    const char *table_name,
    TableMetadata *metadata
) {
    if (db == NULL ||
        db->pager.file == NULL ||
        !valid_table_name(table_name) ||
        metadata == NULL ||
        db->catalog_root_page_id == 0) {
        return -1;
    }

    uint32_t current_page_id = db->catalog_root_page_id;

    uint32_t visited = 0;

    while (current_page_id != 0) {
        if (current_page_id >= db->pager.page_count ||
            link_cycle(db, &visited)) {
            return -1;
        }

        unsigned char page[MINIDB_PAGE_SIZE];

        if (pager_read_page(
                &db->pager,
                current_page_id,
                page
            ) != 0) {
            return -1;
        }

        if (memcmp(
                page + CATALOG_MAGIC_OFFSET,
                CATALOG_PAGE_MAGIC,
                CATALOG_PAGE_MAGIC_SIZE
            ) != 0) {
            return -1;
        }

        uint32_t count =
            read_uint32(page + CATALOG_COUNT_OFFSET);

        if (count > CATALOG_MAX_TABLES_PER_PAGE) {
            return -1;
        }

        for (uint32_t i = 0; i < count; i++) {
            size_t offset =
                CATALOG_ENTRIES_OFFSET +
                (size_t)i * CATALOG_ENTRY_SIZE;

            const unsigned char *entry = page + offset;

            if (strncmp(
                    (const char *)entry,
                    table_name,
                    CATALOG_TABLE_NAME_SIZE
                ) == 0) {

                memset(metadata, 0, sizeof(*metadata));

                memcpy(
                    metadata->table_name,
                    entry + CATALOG_ENTRY_NAME_OFFSET,
                    CATALOG_TABLE_NAME_SIZE
                );

                metadata->btree_root_page_id =
                    read_uint32(
                        entry + CATALOG_ENTRY_ROOT_OFFSET
                    );

                metadata->schema_page_id =
                    read_uint32(
                        entry + CATALOG_ENTRY_SCHEMA_OFFSET
                    );

                if (metadata->btree_root_page_id == 0 ||
                    metadata->btree_root_page_id >=
                        db->pager.page_count ||
                    metadata->schema_page_id == 0 ||
                    metadata->schema_page_id >=
                        db->pager.page_count) {
                    return -1;
                }

                return 0;
            }
        }

        current_page_id =
            read_uint32(page + CATALOG_NEXT_PAGE_OFFSET);
    }

    /* Table not found. */
    return 1;
}

/* ============================================================
 * RETRIEVE TABLE SCHEMA
 * ============================================================ */

int catalog_get_schema(
    Database *db,
    uint32_t schema_page_id,
    TableSchema *schema
) {
    if (db == NULL ||
        db->pager.file == NULL ||
        schema == NULL ||
        schema_page_id == 0 ||
        schema_page_id >= db->pager.page_count) {
        return -1;
    }

    unsigned char page[MINIDB_PAGE_SIZE];

    if (pager_read_page(
            &db->pager,
            schema_page_id,
            page
        ) != 0) {
        return -1;
    }

    if (memcmp(
            page + SCHEMA_MAGIC_OFFSET,
            SCHEMA_PAGE_MAGIC,
            SCHEMA_PAGE_MAGIC_SIZE
        ) != 0) {
        return -1;
    }

    uint32_t column_count =
        read_uint32(page + SCHEMA_COUNT_OFFSET);

    if (column_count == 0 ||
        column_count > SQL_MAX_COLUMNS) {
        return -1;
    }

    memset(schema, 0, sizeof(*schema));

    memcpy(
        schema->table_name,
        page + SCHEMA_NAME_OFFSET,
        SQL_MAX_NAME_LENGTH
    );

    if (schema->table_name[SQL_MAX_NAME_LENGTH - 1] != '\0') {
        return -1;
    }

    schema->column_count = column_count;

    for (uint32_t i = 0; i < column_count; i++) {
        size_t offset =
            SCHEMA_COLUMNS_OFFSET +
            (size_t)i * SCHEMA_COLUMN_ENTRY_SIZE;

        const unsigned char *column = page + offset;

        memcpy(
            schema->columns[i].name,
            column + SCHEMA_COLUMN_NAME_OFFSET,
            SQL_MAX_NAME_LENGTH
        );

        uint8_t type = column[SCHEMA_COLUMN_TYPE_OFFSET];
        uint8_t primary =
            column[SCHEMA_COLUMN_PRIMARY_OFFSET];

        /* A name without a terminator would be read past its end. */
        if (type > COLUMN_TYPE_TEXT || primary > 1 ||
            schema->columns[i].name[SQL_MAX_NAME_LENGTH - 1] != '\0') {
            return -1;
        }

        schema->columns[i].type = (ColumnType)type;
        schema->columns[i].is_primary_key = primary;
    }

    return 0;
}

/* ============================================================
 * CREATE TABLE
 * ============================================================ */

int catalog_create_table(
    Database *db,
    const CreateTableStatement *statement
) {
    if (db == NULL ||
        db->pager.file == NULL ||
        statement == NULL ||
        !valid_table_name(statement->table_name) ||
        statement->column_count == 0 ||
        statement->column_count > SQL_MAX_COLUMNS) {
        return -1;
    }

    /* Initialize catalog if necessary. */
    if (catalog_initialize(db) != 0) {
        return -1;
    }

    /* Check whether the table already exists. */
    TableMetadata existing;

    int search_result = catalog_find_table(
        db,
        statement->table_name,
        &existing
    );

    if (search_result == 0) {
        fprintf(stderr, "Table already exists: %s\n",
                statement->table_name);
        return -1;
    }

    if (search_result != 1) {
        return -1;
    }

    /* Validate column definitions. */
    int primary_key_count = 0;

    for (size_t i = 0; i < statement->column_count; i++) {
        const ColumnDefinition *column =
            &statement->columns[i];

        if (column->name[0] == '\0' ||
            memchr(column->name, '\0',
                   SQL_MAX_NAME_LENGTH) == NULL ||
            (column->type != COLUMN_TYPE_INTEGER &&
             column->type != COLUMN_TYPE_TEXT) ||
            (column->is_primary_key != 0 &&
             column->is_primary_key != 1)) {
            return -1;
        }

        /* Reject duplicate column names. */
        for (size_t j = 0; j < i; j++) {
            if (strcmp(
                    statement->columns[j].name,
                    column->name
                ) == 0) {
                fprintf(stderr, "Duplicate column name: %s\n",
                        column->name);
                return -1;
            }
        }

        /*
         * The primary key is the B+ Tree key, so there can be only one
         * and it must be an integer.
         */
        if (column->is_primary_key) {
            if (column->type != COLUMN_TYPE_INTEGER) {
                fprintf(stderr,
                        "PRIMARY KEY column must be an integer: %s\n",
                        column->name);
                return -1;
            }

            if (++primary_key_count > 1) {
                fprintf(stderr,
                        "A table can have only one PRIMARY KEY\n");
                return -1;
            }
        }
    }

    /* --------------------------------------------------------
     * 1. Allocate and write the schema page.
     * -------------------------------------------------------- */

    uint32_t schema_page_id;

    if (pager_allocate_page(
            &db->pager,
            &schema_page_id
        ) != 0) {
        return -1;
    }

    unsigned char schema_page[MINIDB_PAGE_SIZE] = {0};

    memcpy(
        schema_page + SCHEMA_MAGIC_OFFSET,
        SCHEMA_PAGE_MAGIC,
        SCHEMA_PAGE_MAGIC_SIZE
    );

    write_uint32(
        schema_page + SCHEMA_COUNT_OFFSET,
        (uint32_t)statement->column_count
    );

    memcpy(
        schema_page + SCHEMA_NAME_OFFSET,
        statement->table_name,
        strlen(statement->table_name)
    );

    for (size_t i = 0; i < statement->column_count; i++) {
        size_t offset =
            SCHEMA_COLUMNS_OFFSET +
            i * SCHEMA_COLUMN_ENTRY_SIZE;

        memcpy(
            schema_page + offset + SCHEMA_COLUMN_NAME_OFFSET,
            statement->columns[i].name,
            strlen(statement->columns[i].name)
        );

        schema_page[offset + SCHEMA_COLUMN_TYPE_OFFSET] =
            (unsigned char)statement->columns[i].type;

        schema_page[offset + SCHEMA_COLUMN_PRIMARY_OFFSET] =
            (unsigned char)statement->columns[i].is_primary_key;
    }

    if (pager_write_page(
            &db->pager,
            schema_page_id,
            schema_page
        ) != 0) {
        return -1;
    }

    /* --------------------------------------------------------
     * 2. Create an independent B+ Tree for the table.
     * -------------------------------------------------------- */

    BTree tree;

    if (btree_context_initialize(&tree, db) != 1) {
        return -1;
    }

    /* --------------------------------------------------------
     * 3. Find a catalog page with available space.
     * -------------------------------------------------------- */

    uint32_t current_page_id = db->catalog_root_page_id;
    uint32_t visited = 0;

    while (1) {
        unsigned char page[MINIDB_PAGE_SIZE];

        if (link_cycle(db, &visited) ||
            pager_read_page(
                &db->pager,
                current_page_id,
                page
            ) != 0) {
            return -1;
        }

        if (memcmp(
                page + CATALOG_MAGIC_OFFSET,
                CATALOG_PAGE_MAGIC,
                CATALOG_PAGE_MAGIC_SIZE
            ) != 0) {
            return -1;
        }

        uint32_t count =
            read_uint32(page + CATALOG_COUNT_OFFSET);

        if (count > CATALOG_MAX_TABLES_PER_PAGE) {
            return -1;
        }

        if (count < CATALOG_MAX_TABLES_PER_PAGE) {
            /* ------------------------------------------------
             * 4. Insert the table metadata.
             * ------------------------------------------------ */

            size_t offset =
                CATALOG_ENTRIES_OFFSET +
                (size_t)count * CATALOG_ENTRY_SIZE;

            unsigned char *entry = page + offset;

            memset(entry, 0, CATALOG_ENTRY_SIZE);

            memcpy(
                entry + CATALOG_ENTRY_NAME_OFFSET,
                statement->table_name,
                strlen(statement->table_name)
            );

            write_uint32(
                entry + CATALOG_ENTRY_ROOT_OFFSET,
                tree.root_page_id
            );

            write_uint32(
                entry + CATALOG_ENTRY_SCHEMA_OFFSET,
                schema_page_id
            );

            write_uint32(
                page + CATALOG_COUNT_OFFSET,
                count + 1
            );

            if (pager_write_page(
                    &db->pager,
                    current_page_id,
                    page
                ) != 0) {
                return -1;
            }

            return 0;
        }

        /* ----------------------------------------------------
         * 5. Move to the next catalog page.
         * ---------------------------------------------------- */

        uint32_t next_page_id =
            read_uint32(page + CATALOG_NEXT_PAGE_OFFSET);

        if (next_page_id != 0) {
            if (next_page_id >= db->pager.page_count) {
                return -1;
            }

            current_page_id = next_page_id;
            continue;
        }

        /* ----------------------------------------------------
         * 6. Allocate another catalog page if necessary.
         * ---------------------------------------------------- */

        uint32_t new_page_id;

        if (pager_allocate_page(
                &db->pager,
                &new_page_id
            ) != 0) {
            return -1;
        }

        unsigned char new_page[MINIDB_PAGE_SIZE];

        initialize_catalog_page(new_page);

        if (pager_write_page(
                &db->pager,
                new_page_id,
                new_page
            ) != 0) {
            return -1;
        }

        write_uint32(
            page + CATALOG_NEXT_PAGE_OFFSET,
            new_page_id
        );

        if (pager_write_page(
                &db->pager,
                current_page_id,
                page
            ) != 0) {
            return -1;
        }

        current_page_id = new_page_id;
    }
}

/* ============================================================
 * UPDATE TABLE ROOT
 * ============================================================ */

int catalog_update_table_root(
    Database *db,
    const char *table_name,
    uint32_t btree_root_page_id
) {
    if (db == NULL ||
        db->pager.file == NULL ||
        !valid_table_name(table_name) ||
        btree_root_page_id == 0 ||
        btree_root_page_id >= db->pager.page_count) {
        return -1;
    }

    uint32_t page_id = db->catalog_root_page_id;

    uint32_t visited = 0;

    while (page_id != 0) {
        unsigned char page[MINIDB_PAGE_SIZE];

        if (link_cycle(db, &visited) ||
            read_catalog_page(db, page_id, page) != 0) {
            return -1;
        }

        uint32_t count = read_uint32(page + CATALOG_COUNT_OFFSET);

        for (uint32_t i = 0; i < count; i++) {
            unsigned char *entry =
                page + CATALOG_ENTRIES_OFFSET +
                (size_t)i * CATALOG_ENTRY_SIZE;

            if (strncmp(
                    (const char *)entry,
                    table_name,
                    CATALOG_TABLE_NAME_SIZE
                ) == 0) {
                write_uint32(
                    entry + CATALOG_ENTRY_ROOT_OFFSET,
                    btree_root_page_id
                );

                return pager_write_page(&db->pager, page_id, page);
            }
        }

        page_id = read_uint32(page + CATALOG_NEXT_PAGE_OFFSET);
    }

    return -1;
}

/* ============================================================
 * LIST TABLES
 * ============================================================ */

int catalog_list_tables(
    Database *db,
    CatalogTableCallback callback,
    void *context
) {
    if (db == NULL || db->pager.file == NULL || callback == NULL) {
        return -1;
    }

    uint32_t page_id = db->catalog_root_page_id;

    uint32_t visited = 0;

    while (page_id != 0) {
        unsigned char page[MINIDB_PAGE_SIZE];

        if (link_cycle(db, &visited) ||
            read_catalog_page(db, page_id, page) != 0) {
            return -1;
        }

        uint32_t count = read_uint32(page + CATALOG_COUNT_OFFSET);

        for (uint32_t i = 0; i < count; i++) {
            const unsigned char *entry =
                page + CATALOG_ENTRIES_OFFSET +
                (size_t)i * CATALOG_ENTRY_SIZE;

            TableMetadata metadata = {0};

            memcpy(metadata.table_name, entry,
                   CATALOG_TABLE_NAME_SIZE - 1);
            metadata.btree_root_page_id =
                read_uint32(entry + CATALOG_ENTRY_ROOT_OFFSET);
            metadata.schema_page_id =
                read_uint32(entry + CATALOG_ENTRY_SCHEMA_OFFSET);

            if (callback(&metadata, context) != 0) {
                return -1;
            }
        }

        page_id = read_uint32(page + CATALOG_NEXT_PAGE_OFFSET);
    }

    return 0;
}

/* ============================================================
 * HEAP DIRECTORY REFERENCE
 * ============================================================ */

int catalog_get_heap_directory(
    Database *db,
    uint32_t schema_page_id,
    uint32_t *directory_page_id
) {
    unsigned char page[MINIDB_PAGE_SIZE];

    if (db == NULL || directory_page_id == NULL ||
        schema_page_id == 0 ||
        pager_read_page(&db->pager, schema_page_id, page) != 0 ||
        memcmp(page, SCHEMA_PAGE_MAGIC, SCHEMA_PAGE_MAGIC_SIZE) != 0) {
        return -1;
    }

    *directory_page_id = read_uint32(page + SCHEMA_HEAP_DIRECTORY_OFFSET);

    return *directory_page_id < db->pager.page_count ? 0 : -1;
}

int catalog_set_heap_directory(
    Database *db,
    uint32_t schema_page_id,
    uint32_t directory_page_id
) {
    unsigned char page[MINIDB_PAGE_SIZE];

    if (db == NULL || schema_page_id == 0 ||
        directory_page_id >= db->pager.page_count ||
        pager_read_page(&db->pager, schema_page_id, page) != 0 ||
        memcmp(page, SCHEMA_PAGE_MAGIC, SCHEMA_PAGE_MAGIC_SIZE) != 0) {
        return -1;
    }

    write_uint32(page + SCHEMA_HEAP_DIRECTORY_OFFSET, directory_page_id);

    return pager_write_page(&db->pager, schema_page_id, page);
}
