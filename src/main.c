#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "database.h"
#include "slotted_page.h"
#include "btree.h"

#define DATABASE_FILE "data/slotted_test.db"
#define BUFFER_SIZE 100

/*
 * Retrieves a record and compares it with the expected string.
 *
 * Returns:
 *  0  -> Record matches
 * -1  -> Retrieval failed or record doesn't match
 */
int verify_record(
    SlottedPage *page,
    uint16_t slot_id,
    const char *expected
) {
    unsigned char buffer[BUFFER_SIZE];
    uint16_t record_length;

    if (slotted_page_get_record(
            page,
            slot_id,
            buffer,
            BUFFER_SIZE - 1,
            &record_length
        ) != 0) {

        return -1;
    }

    buffer[record_length] = '\0';

    if (strcmp((char *)buffer, expected) != 0) {
        return -1;
    }

    return 0;
}

int main(void) {

    Database db;
    uint32_t page_id;

    SlottedPage page;
    SlottedPage restored_page;

    unsigned char buffer[BUFFER_SIZE];
    uint16_t record_length;

    const char *expected_records[] = {
        "Alice",
        "David",
        "Charlie"
    };


    // --------------------------------------------------
    // STEP 1: Create database
    // --------------------------------------------------

    printf("Creating database...\n");

    remove(DATABASE_FILE);

    if (database_create(&db, DATABASE_FILE) != 0) {
        printf("Database creation failed!\n");
        return 1;
    }

    printf("Database created successfully.\n");


    // --------------------------------------------------
    // STEP 2: Allocate a new page
    // --------------------------------------------------

    printf("\nAllocating a new page...\n");

    if (pager_allocate_page(&db.pager, &page_id) != 0) {
        printf("Page allocation failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Allocated Page ID: %u\n", page_id);


    // --------------------------------------------------
    // STEP 3: Initialize slotted page
    // --------------------------------------------------

    slotted_page_init(&page);

    printf("\nSlotted page initialized.\n");


    // --------------------------------------------------
    // STEP 4: Insert initial records
    // --------------------------------------------------

    printf("\nInserting records:\n");

    int alice_slot = slotted_page_insert(
        &page,
        (const unsigned char *)"Alice",
        5
    );

    int bob_slot = slotted_page_insert(
        &page,
        (const unsigned char *)"Bob",
        3
    );

    int charlie_slot = slotted_page_insert(
        &page,
        (const unsigned char *)"Charlie",
        7
    );

    if (alice_slot != 0 ||
        bob_slot != 1 ||
        charlie_slot != 2) {

        printf("Initial record insertion failed!\n");
        database_close(&db);
        return 1;
    }


    // --------------------------------------------------
    // STEP 5: Write page to database
    // --------------------------------------------------

    printf("\nWriting page to database...\n");

    if (pager_write_page(
            &db.pager,
            page_id,
            page.data
        ) != 0) {

        printf("Page write failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Page written successfully.\n");


    // --------------------------------------------------
    // STEP 6: Close database
    // --------------------------------------------------

    printf("\nClosing database...\n");

    database_close(&db);

    printf("Database closed successfully.\n");


    // --------------------------------------------------
    // STEP 7: Reopen database
    // --------------------------------------------------

    printf("\nReopening database...\n");

    if (database_open(&db, DATABASE_FILE) != 0) {
        printf("Database reopening failed!\n");
        return 1;
    }

    printf("Database reopened successfully.\n");


    // --------------------------------------------------
    // STEP 8: Read page from database
    // --------------------------------------------------

    printf("\nReading page from database...\n");

    if (pager_read_page(
            &db.pager,
            page_id,
            restored_page.data
        ) != 0) {

        printf("Page read failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Page read successfully.\n");

    page = restored_page;


    // --------------------------------------------------
    // STEP 9: Retrieve records before deletion
    // --------------------------------------------------

    printf("\nRetrieving records before deletion:\n");

    for (uint16_t i = 0; i < 3; i++) {

        if (slotted_page_get_record(
                &page,
                i,
                buffer,
                BUFFER_SIZE - 1,
                &record_length
            ) != 0) {

            printf("Record retrieval failed!\n");
            database_close(&db);
            return 1;
        }

        buffer[record_length] = '\0';

        printf("Slot %u: %s\n", i, buffer);
    }


    // --------------------------------------------------
    // STEP 10: Delete Bob
    // --------------------------------------------------

    printf("\nDeleting Bob (Slot 1)...\n");

    if (slotted_page_delete(&page, 1) != 0) {
        printf("Record deletion failed!\n");
        database_close(&db);
        return 1;
    }


    // --------------------------------------------------
    // STEP 11: Verify deletion
    // --------------------------------------------------

    printf("\nVerifying records after deletion:\n");

    if (verify_record(&page, 0, "Alice") != 0) {
        printf("Alice retrieval failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Alice: Retrieved successfully.\n");


    if (slotted_page_get_record(
            &page,
            1,
            buffer,
            BUFFER_SIZE,
            &record_length
        ) == 0) {

        printf("ERROR: Deleted Bob was retrieved!\n");
        database_close(&db);
        return 1;
    }

    printf("Bob: Retrieval failed as expected (deleted).\n");


    if (verify_record(&page, 2, "Charlie") != 0) {
        printf("Charlie retrieval failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Charlie: Retrieved successfully.\n");


    // --------------------------------------------------
    // STEP 12: Test deleted slot reuse
    // --------------------------------------------------

    printf("\nTesting deleted slot reuse...\n");

    int david_slot = slotted_page_insert(
        &page,
        (const unsigned char *)"David",
        5
    );

    if (david_slot != 1) {
        printf("Deleted slot reuse failed!\n");
        database_close(&db);
        return 1;
    }

    printf("David inserted into slot %d.\n", david_slot);


    if (verify_record(&page, 1, "David") != 0) {
        printf("David retrieval failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Retrieved record: David\n");


    // --------------------------------------------------
    // STEP 13: Verify records after slot reuse
    // --------------------------------------------------

    printf("\nVerifying all records after slot reuse:\n");

    for (uint16_t i = 0; i < 3; i++) {

        if (verify_record(
                &page,
                i,
                expected_records[i]
            ) != 0) {

            printf("Record verification failed at slot %u!\n", i);
            database_close(&db);
            return 1;
        }

        printf("Slot %u: %s\n", i, expected_records[i]);
    }


    // --------------------------------------------------
    // STEP 14: Test page compaction
    // --------------------------------------------------

    printf("\nTesting page compaction...\n");

    uint16_t free_start =
        slotted_page_get_free_space_start(&page);

    uint16_t free_end =
        slotted_page_get_free_space_end(&page);

    uint16_t free_before = free_end - free_start;

    printf(
        "Contiguous free space before compaction: %u bytes\n",
        free_before
    );


    if (slotted_page_compact(&page) != 0) {
        printf("Page compaction failed!\n");
        database_close(&db);
        return 1;
    }


    free_start = slotted_page_get_free_space_start(&page);
    free_end = slotted_page_get_free_space_end(&page);

    uint16_t free_after = free_end - free_start;

    printf(
        "Contiguous free space after compaction: %u bytes\n",
        free_after
    );


    if (free_after <= free_before) {
        printf("Compaction did not reclaim the expected space!\n");
        database_close(&db);
        return 1;
    }


    // --------------------------------------------------
    // STEP 15: Verify records after compaction
    // --------------------------------------------------

    printf("\nVerifying records after compaction:\n");

    for (uint16_t i = 0; i < 3; i++) {

        if (verify_record(
                &page,
                i,
                expected_records[i]
            ) != 0) {

            printf("Record verification failed after compaction!\n");
            database_close(&db);
            return 1;
        }

        printf("Slot %u: %s\n", i, expected_records[i]);
    }

    printf("All records verified after compaction.\n");


    // --------------------------------------------------
    // STEP 16: Test page validation
    // --------------------------------------------------

    printf("\nTesting page validation...\n");


    // Test 1: Valid page should be accepted.

    if (slotted_page_validate(&page) != 0) {
        printf("Valid page was rejected!\n");
        database_close(&db);
        return 1;
    }

    printf("Valid page accepted successfully.\n");


    // Test 2: Corrupted metadata should be rejected.

    SlottedPage corrupted_page = page;

    uint16_t num_slots =
        slotted_page_get_num_slots(&corrupted_page);

    free_start =
        slotted_page_get_free_space_start(&corrupted_page);

    free_end =
        slotted_page_get_free_space_end(&corrupted_page);

    slotted_page_set_header(
        &corrupted_page,
        num_slots,
        free_start + 1,
        free_end
    );

    if (slotted_page_validate(&corrupted_page) == 0) {
        printf("ERROR: Corrupted metadata was accepted!\n");
        database_close(&db);
        return 1;
    }

    printf("Corrupted metadata rejected successfully.\n");


    // Test 3: Overlapping records should be rejected.

    corrupted_page = page;

    Slot slot_zero;
    Slot slot_one;

    if (slotted_page_get_slot(
            &corrupted_page, 0, &slot_zero
        ) != 0 ||
        slotted_page_get_slot(
            &corrupted_page, 1, &slot_one
        ) != 0) {

        printf("Could not retrieve slots for overlap test!\n");
        database_close(&db);
        return 1;
    }

    // Make slot 1 point to slot 0's record.
    slot_one.offset = slot_zero.offset;

    if (slotted_page_set_slot(
            &corrupted_page, 1, &slot_one
        ) != 0) {

        printf("Could not create overlapping record test!\n");
        database_close(&db);
        return 1;
    }

    if (slotted_page_validate(&corrupted_page) == 0) {
        printf("ERROR: Overlapping records were accepted!\n");
        database_close(&db);
        return 1;
    }

    printf("Overlapping records rejected successfully.\n");

    printf("All page validation tests passed.\n");


    // --------------------------------------------------
    // STEP 17: Write compacted page to database
    // --------------------------------------------------

    printf("\nWriting compacted page to database...\n");

    if (pager_write_page(
            &db.pager,
            page_id,
            page.data
        ) != 0) {

        printf("Compacted page write failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Compacted page written successfully.\n");


    // --------------------------------------------------
    // STEP 18: Close database
    // --------------------------------------------------

    printf("\nClosing database...\n");

    database_close(&db);

    printf("Database closed successfully.\n");


    // --------------------------------------------------
    // STEP 19: Reopen database
    // --------------------------------------------------

    printf("\nReopening database to verify persistence...\n");

    if (database_open(&db, DATABASE_FILE) != 0) {
        printf("Database reopening failed!\n");
        return 1;
    }

    printf("Database reopened successfully.\n");


    // --------------------------------------------------
    // STEP 20: Read compacted page from disk
    // --------------------------------------------------

    printf("\nReading compacted page from disk...\n");

    if (pager_read_page(
            &db.pager,
            page_id,
            restored_page.data
        ) != 0) {

        printf("Page read failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Compacted page read successfully.\n");


    // --------------------------------------------------
    // STEP 21: Validate persisted page
    // --------------------------------------------------

    printf("\nValidating persisted page...\n");

    if (slotted_page_validate(&restored_page) != 0) {
        printf("Persisted page validation failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Persisted page validation passed.\n");


    // --------------------------------------------------
    // STEP 22: Verify persistence
    // --------------------------------------------------

    printf("\nVerifying records after reopening:\n");

    for (uint16_t i = 0; i < 3; i++) {

        if (verify_record(
                &restored_page,
                i,
                expected_records[i]
            ) != 0) {

            printf("Persistence verification failed at slot %u!\n", i);
            database_close(&db);
            return 1;
        }

        printf("Slot %u: %s\n", i, expected_records[i]);
    }

    printf("Compacted page persisted successfully.\n");


    // --------------------------------------------------
    // STEP 23: Verify free-space metadata persistence
    // --------------------------------------------------

    uint16_t persisted_free_space =
        slotted_page_get_free_space_end(&restored_page) -
        slotted_page_get_free_space_start(&restored_page);

    if (persisted_free_space != free_after) {
        printf("Free-space persistence verification failed!\n");
        database_close(&db);
        return 1;
    }

    printf("Compacted free-space metadata persisted successfully.\n");


    // --------------------------------------------------
    // STEP 24: Close database
    // --------------------------------------------------

    database_close(&db);


    // ==================================================
    // B+ TREE TESTS
    // ==================================================

    printf("\n====================================\n");
    printf("       B+ TREE NODE TESTS\n");
    printf("====================================\n");


    // --------------------------------------------------
    // STEP 25: Test node initialization
    // --------------------------------------------------

    printf("\nTesting B+ Tree node initialization...\n");

    BTreeInternalNode internal_node;
    BTreeLeafNode leaf_node;

    btree_internal_node_init(&internal_node, 10);

    if (internal_node.header.node_type != BTREE_INTERNAL_NODE ||
        internal_node.header.num_keys != 0 ||
        internal_node.header.parent_page_id != 10) {

        printf("Internal node initialization failed!\n");
        return 1;
    }

    printf("Internal node initialization passed.\n");


    btree_leaf_node_init(&leaf_node, 10);

    if (leaf_node.header.node_type != BTREE_LEAF_NODE ||
        leaf_node.header.num_keys != 0 ||
        leaf_node.header.parent_page_id != 10 ||
        leaf_node.next_leaf_page_id != BTREE_INVALID_PAGE_ID) {

        printf("Leaf node initialization failed!\n");
        return 1;
    }

    printf("Leaf node initialization passed.\n");


    // --------------------------------------------------
    // STEP 26: Test node validation
    // --------------------------------------------------

    printf("\nTesting B+ Tree node validation...\n");

    if (btree_internal_node_validate(&internal_node) != 0) {
        printf("Valid internal node rejected!\n");
        return 1;
    }

    printf("Valid internal node accepted.\n");


    if (btree_leaf_node_validate(&leaf_node) != 0) {
        printf("Valid leaf node rejected!\n");
        return 1;
    }

    printf("Valid leaf node accepted.\n");


    // Test invalid internal node type.

    BTreeInternalNode corrupted_internal = internal_node;

    corrupted_internal.header.node_type = 99;

    if (btree_internal_node_validate(&corrupted_internal) == 0) {
        printf("ERROR: Invalid internal node accepted!\n");
        return 1;
    }

    printf("Invalid internal node rejected.\n");


    // Test invalid leaf node type.

    BTreeLeafNode corrupted_leaf = leaf_node;

    corrupted_leaf.header.node_type = 99;

    if (btree_leaf_node_validate(&corrupted_leaf) == 0) {
        printf("ERROR: Invalid leaf node accepted!\n");
        return 1;
    }

    printf("Invalid leaf node rejected.\n");


    // Test excessive internal node keys.

    corrupted_internal = internal_node;

    corrupted_internal.header.num_keys =
        BTREE_MAX_INTERNAL_KEYS + 1;

    if (btree_internal_node_validate(&corrupted_internal) == 0) {
        printf("ERROR: Oversized internal node accepted!\n");
        return 1;
    }

    printf("Oversized internal node rejected.\n");


    // Test excessive leaf node keys.

    corrupted_leaf = leaf_node;

    corrupted_leaf.header.num_keys =
        BTREE_MAX_LEAF_KEYS + 1;

    if (btree_leaf_node_validate(&corrupted_leaf) == 0) {
        printf("ERROR: Oversized leaf node accepted!\n");
        return 1;
    }

    printf("Oversized leaf node rejected.\n");

    printf("All B+ Tree node validation tests passed.\n");


    // --------------------------------------------------
    // STEP 27: Test internal node serialization
    // --------------------------------------------------

    printf("\nTesting internal node serialization...\n");

    BTreeInternalNode original_internal;
    BTreeInternalNode restored_internal;

    uint8_t internal_buffer[MINIDB_PAGE_SIZE];

    btree_internal_node_init(&original_internal, 7);

    original_internal.header.num_keys = 3;

    original_internal.keys[0] = 10;
    original_internal.keys[1] = 20;
    original_internal.keys[2] = 30;

    original_internal.children[0] = 1;
    original_internal.children[1] = 2;
    original_internal.children[2] = 3;
    original_internal.children[3] = 4;


    if (btree_internal_node_serialize(
            &original_internal,
            internal_buffer
        ) != 0) {

        printf("Internal node serialization failed!\n");
        return 1;
    }

    printf("Internal node serialized successfully.\n");


    if (btree_internal_node_deserialize(
            internal_buffer,
            &restored_internal
        ) != 0) {

        printf("Internal node deserialization failed!\n");
        return 1;
    }

    printf("Internal node deserialized successfully.\n");


    // Verify header.

    if (restored_internal.header.node_type !=
            original_internal.header.node_type ||
        restored_internal.header.num_keys !=
            original_internal.header.num_keys ||
        restored_internal.header.parent_page_id !=
            original_internal.header.parent_page_id) {

        printf("Internal node header verification failed!\n");
        return 1;
    }

    printf("Internal node header verification passed.\n");


    // Verify keys and children.

    for (uint16_t i = 0; i < 3; i++) {

        if (restored_internal.keys[i] !=
            original_internal.keys[i]) {

            printf("Internal node key verification failed!\n");
            return 1;
        }
    }

    for (uint16_t i = 0; i <= 3; i++) {

        if (restored_internal.children[i] !=
            original_internal.children[i]) {

            printf("Internal node child verification failed!\n");
            return 1;
        }
    }

    printf("Internal node keys and children verification passed.\n");

    printf("Internal node round-trip test passed!\n");


    // --------------------------------------------------
    // STEP 28: Test leaf node serialization
    // --------------------------------------------------

    printf("\nTesting leaf node serialization...\n");

    BTreeLeafNode original_leaf;
    BTreeLeafNode restored_leaf;

    uint8_t leaf_buffer[MINIDB_PAGE_SIZE];

    btree_leaf_node_init(&original_leaf, 5);

    original_leaf.header.num_keys = 3;
    original_leaf.next_leaf_page_id = 8;


    // Insert sample keys.

    original_leaf.keys[0] = 10;
    original_leaf.keys[1] = 20;
    original_leaf.keys[2] = 30;


    // Insert corresponding record locations.

    original_leaf.locations[0].page_id = 1;
    original_leaf.locations[0].slot_id = 2;

    original_leaf.locations[1].page_id = 3;
    original_leaf.locations[1].slot_id = 4;

    original_leaf.locations[2].page_id = 5;
    original_leaf.locations[2].slot_id = 6;


    // Serialize leaf node.

    if (btree_leaf_node_serialize(
            &original_leaf,
            leaf_buffer
        ) != 0) {

        printf("Leaf serialization failed!\n");
        return 1;
    }

    printf("Leaf node serialized successfully.\n");


    // Deserialize leaf node.

    if (btree_leaf_node_deserialize(
            leaf_buffer,
            &restored_leaf
        ) != 0) {

        printf("Leaf deserialization failed!\n");
        return 1;
    }

    printf("Leaf node deserialized successfully.\n");


    // Verify header information.

    if (restored_leaf.header.node_type != BTREE_LEAF_NODE ||
        restored_leaf.header.num_keys != 3 ||
        restored_leaf.header.parent_page_id != 5 ||
        restored_leaf.next_leaf_page_id != 8) {

        printf("Leaf header verification failed!\n");
        return 1;
    }

    printf("Leaf header verification passed.\n");


    // Verify keys and record locations.

    for (int i = 0; i < 3; i++) {

        if (original_leaf.keys[i] != restored_leaf.keys[i] ||
            original_leaf.locations[i].page_id !=
                restored_leaf.locations[i].page_id ||
            original_leaf.locations[i].slot_id !=
                restored_leaf.locations[i].slot_id) {

            printf("Leaf data verification failed at index %d!\n", i);
            return 1;
        }
    }

    printf("Keys and record locations verification passed.\n");

    printf("Leaf node round-trip test passed!\n");


    // --------------------------------------------------
    // FINAL RESULT
    // --------------------------------------------------

    printf("\n====================================\n");
    printf("ALL STORAGE AND B+ TREE TESTS PASSED!\n");
    printf("====================================\n");

    return 0;
}