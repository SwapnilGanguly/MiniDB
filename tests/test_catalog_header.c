#include <stdio.h>
#include <stdlib.h>

#include "database.h"

#define TEST_DB "data/catalog_header_test.db"

int main(void) {
    Database db;
    uint32_t page_id;

    remove(TEST_DB);

    /* Create a new database. */
    if (database_create(&db, TEST_DB) != 0) {
        printf("FAIL: Database creation\n");
        return 1;
    }

    /* Allocate a page for the catalog. */
    if (pager_allocate_page(&db.pager, &page_id) != 0) {
        printf("FAIL: Page allocation\n");
        database_close(&db);
        return 1;
    }

    /* Save the catalog root page ID. */
    if (database_set_catalog_root_page_id(&db, page_id) != 0) {
        printf("FAIL: Setting catalog root\n");
        database_close(&db);
        return 1;
    }

    printf("Catalog root saved: %u\n", page_id);

    database_close(&db);

    /* Reopen the database. */
    if (database_open(&db, TEST_DB) != 0) {
        printf("FAIL: Database reopening\n");
        return 1;
    }

    /* Verify persistence. */
    if (db.catalog_root_page_id != page_id) {
        printf("FAIL: Catalog root was not persisted\n");
        database_close(&db);
        return 1;
    }

    printf("PASS: Catalog root restored correctly: %u\n",
           db.catalog_root_page_id);

    database_close(&db);
    remove(TEST_DB);

    printf("\nALL CATALOG HEADER TESTS PASSED!\n");

    return 0;
}
