#ifndef CATALOG_H
#define CATALOG_H

#include <stdint.h>
#include <stddef.h>

#include "database.h"
#include "parser.h"

/* Catalog page configuration */
#define CATALOG_PAGE_MAGIC "CATALOG1"
#define CATALOG_PAGE_MAGIC_SIZE 8

#define CATALOG_MAX_TABLES_PER_PAGE 56
#define CATALOG_TABLE_NAME_SIZE 64
#define CATALOG_ENTRY_SIZE 72

#define CATALOG_PAGE_HEADER_SIZE 16

/* Schema page configuration */
#define SCHEMA_PAGE_MAGIC "SCHEMA01"
#define SCHEMA_PAGE_MAGIC_SIZE 8

#define SCHEMA_COLUMN_ENTRY_SIZE 66

/* Represents metadata about a table. */
typedef struct {
    char table_name[SQL_MAX_NAME_LENGTH];

    uint32_t btree_root_page_id;
    uint32_t schema_page_id;

} TableMetadata;

/* Represents a catalog directory page. */
typedef struct {
    uint32_t next_page_id;
    uint32_t table_count;

    TableMetadata tables[CATALOG_MAX_TABLES_PER_PAGE];

} CatalogPage;

/* Represents a table schema. */
typedef struct {
    char table_name[SQL_MAX_NAME_LENGTH];

    ColumnDefinition columns[SQL_MAX_COLUMNS];

    size_t column_count;

} TableSchema;

/* Initialize the catalog. */
int catalog_initialize(Database *db);

/* Create a new table entry and persist its schema. */
int catalog_create_table(
    Database *db,
    const CreateTableStatement *statement
);

/* Find table metadata by name. */
int catalog_find_table(
    Database *db,
    const char *table_name,
    TableMetadata *metadata
);

/* Retrieve a table's schema. */
int catalog_get_schema(
    Database *db,
    uint32_t schema_page_id,
    TableSchema *schema
);

/* Persist a new B+ Tree root after the tree's root page has changed. */
int catalog_update_table_root(
    Database *db,
    const char *table_name,
    uint32_t btree_root_page_id
);

/* Called once per table. A nonzero return value stops the listing. */
typedef int (*CatalogTableCallback)(
    const TableMetadata *metadata,
    void *context
);

int catalog_list_tables(
    Database *db,
    CatalogTableCallback callback,
    void *context
);

/*
 * The schema page also stores the first page of the table's heap
 * directory (see heap.h). 0 means the table has no record pages yet.
 */
int catalog_get_heap_directory(
    Database *db,
    uint32_t schema_page_id,
    uint32_t *directory_page_id
);

int catalog_set_heap_directory(
    Database *db,
    uint32_t schema_page_id,
    uint32_t directory_page_id
);

#endif
