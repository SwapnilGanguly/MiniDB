#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

#include "database.h"
#include "slotted_page.h"

int main(void) {

    Database db;
    SlottedPage page;
    SlottedPage restored_page;

    uint32_t page_id;

    const char *filename = "data/slotted_test.db";

    /*
     * Remove the previous test database, if it exists.
     * This allows us to run the test repeatedly.
     */
    remove(filename);

    /* --------------------------------
       STEP 1: Create the database
       -------------------------------- */

    printf("Creating database...\n");

    if (database_create(&db, filename) != 0) {
        printf("Database creation failed.\n");
        return 1;
    }

    printf("Database created successfully.\n");


    /* --------------------------------
       STEP 2: Allocate a new page
       -------------------------------- */

    printf("\nAllocating a new page...\n");

    if (pager_allocate_page(&db.pager, &page_id) != 0) {
        printf("Page allocation failed.\n");
        database_close(&db);
        return 1;
    }

    printf("Allocated Page ID: %u\n", page_id);


    /* --------------------------------
       STEP 3: Initialize slotted page
       -------------------------------- */

    slotted_page_init(&page);

    printf("\nSlotted page initialized.\n");


    /* --------------------------------
       STEP 4: Insert records
       -------------------------------- */

    const unsigned char *records[] = {
        (const unsigned char *)"Alice",
        (const unsigned char *)"Bob",
        (const unsigned char *)"Charlie"
    };

    uint16_t lengths[] = {5, 3, 7};

    printf("\nInserting records:\n");

    for (int i = 0; i < 3; i++) {

        int slot_id = slotted_page_insert(
            &page,
            records[i],
            lengths[i]
        );

        if (slot_id < 0) {
            printf("Record insertion failed.\n");
            database_close(&db);
            return 1;
        }
    }


    /* --------------------------------
       STEP 5: Write page to database
       -------------------------------- */

    printf("\nWriting page to database...\n");

    if (pager_write_page(
            &db.pager,
            page_id,
            page.data
        ) != 0) {

        printf("Page write failed.\n");
        database_close(&db);
        return 1;
    }

    printf("Page written successfully.\n");


    /* --------------------------------
       STEP 6: Close database
       -------------------------------- */

    printf("\nClosing database...\n");

    if (database_close(&db) != 0) {
        printf("Database close failed.\n");
        return 1;
    }

    printf("Database closed successfully.\n");


    /* --------------------------------
       STEP 7: Reopen database
       -------------------------------- */

    printf("\nReopening database...\n");

    if (database_open(&db, filename) != 0) {
        printf("Database reopening failed.\n");
        return 1;
    }

    printf("Database reopened successfully.\n");


    /* --------------------------------
       STEP 8: Read page from database
       -------------------------------- */

    printf("\nReading page from database...\n");

    if (pager_read_page(
            &db.pager,
            page_id,
            restored_page.data
        ) != 0) {

        printf("Page read failed.\n");
        database_close(&db);
        return 1;
    }

    printf("Page read successfully.\n");


    /* --------------------------------
       STEP 9: Retrieve stored records
       -------------------------------- */

    printf("\nRetrieving records after reopening:\n");

    unsigned char buffer[100];
    uint16_t record_length;

    for (uint16_t i = 0; i < 3; i++) {

        if (slotted_page_get_record(
                &restored_page,
                i,
                buffer,
                sizeof(buffer),
                &record_length
            ) != 0) {

            printf("Record retrieval failed for slot %u.\n", i);
            database_close(&db);
            return 1;
        }

        printf("Slot %u: ", i);

        fwrite(buffer, 1, record_length, stdout);

        printf("\n");
    }


    /* --------------------------------
       STEP 10: Close database
       -------------------------------- */

    if (database_close(&db) != 0) {
        printf("Final database close failed.\n");
        return 1;
    }

    printf("\nDatabase closed successfully.\n");

    printf("\nPersistence test completed successfully!\n");

    return 0;
}