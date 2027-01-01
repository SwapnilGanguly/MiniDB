#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "database.h"
#include "disk.h"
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


/*
 * Tests B+ Tree root initialization, persistence, and tree-level search.
 *
 * The leaf entries are populated directly for this test because the
 * B+ Tree insertion algorithm has not been implemented yet.
 */
static int test_btree_initialization_and_search(void) {

    const char *filename = "data/btree_tree_test.db";
    Database db;

    printf("\n====================================\n");
    printf("B+ TREE INITIALIZATION AND SEARCH\n");
    printf("====================================\n");

    /* Start with a fresh test database. */
    remove(filename);

    if (database_create(&db, filename) != 0) {
        printf("Database creation failed.\n");
        return -1;
    }

    /* Create the initial root leaf and persist its Page ID. */
    if (btree_initialize(&db) != 0) {
        printf("B+ Tree initialization failed.\n");
        database_close(&db);
        return -1;
    }

    uint32_t root_page_id = db.root_page_id;

    if (root_page_id == BTREE_INVALID_PAGE_ID) {
        printf("Root Page ID was not initialized.\n");
        database_close(&db);
        return -1;
    }

    printf("Root leaf created at Page ID: %u\n", root_page_id);

    /* Read the root leaf from disk. */
    BTreeLeafNode leaf;

    if (btree_read_leaf_node(&db.pager, root_page_id, &leaf) != 0) {
        printf("Could not read root leaf.\n");
        database_close(&db);
        return -1;
    }

    if (leaf.header.num_keys != 0) {
        printf("New root leaf should be empty.\n");
        database_close(&db);
        return -1;
    }

    printf("Empty root leaf verified.\n");

    /*
     * Add sorted sample entries directly to the leaf.
     * These RecordLocations are illustrative index values; this test
     * checks index lookup, not retrieval of the underlying records.
     */
    leaf.header.num_keys = 2;

    leaf.keys[0] = 100;
    leaf.keys[1] = 200;

    leaf.locations[0].page_id = 2;
    leaf.locations[0].slot_id = 0;

    leaf.locations[1].page_id = 2;
    leaf.locations[1].slot_id = 1;

    if (btree_write_leaf_node(&db.pager, root_page_id, &leaf) != 0) {
        printf("Could not persist sample leaf entries.\n");
        database_close(&db);
        return -1;
    }

    printf("Sample leaf entries written successfully.\n");

    /* Verify that the root Page ID and leaf entries survive reopening. */
    if (database_close(&db) != 0) {
        printf("Database close failed.\n");
        return -1;
    }

    if (database_open(&db, filename) != 0) {
        printf("Database reopening failed.\n");
        return -1;
    }

    if (db.root_page_id != root_page_id) {
        printf("Root Page ID persistence test failed.\n");
        database_close(&db);
        return -1;
    }

    printf("Root Page ID persisted: %u\n", db.root_page_id);

    /* Search for an existing key. */
    RecordLocation location;
    int result = btree_search(&db, 200, &location);

    if (result != 0) {
        printf("Search for key 200 failed (result = %d).\n", result);
        database_close(&db);
        return -1;
    }

    if (location.page_id != 2 || location.slot_id != 1) {
        printf("Incorrect RecordLocation returned for key 200.\n");
        database_close(&db);
        return -1;
    }

    printf("Key 200 found -> Record Page: %u, Slot: %u\n",
           location.page_id, location.slot_id);

    /* Search for a key that does not exist. */
    result = btree_search(&db, 300, &location);

    if (result != 1) {
        printf("Missing-key search returned unexpected result: %d.\n",
               result);
        database_close(&db);
        return -1;
    }

    printf("Key 300 correctly reported as not found.\n");

    if (database_close(&db) != 0) {
        printf("Database close failed.\n");
        return -1;
    }

    printf("B+ Tree initialization and search tests passed.\n");
    return 0;
}


/*
 * Tests B+ Tree insertion, lookup, duplicate rejection, and persistence.
 */
static int test_btree_insert_and_persistence(void) {
    const char *filename = "data/btree_insert_test.db";
    Database db;

    const uint32_t keys[] = {30, 10, 20, 50, 40};
    const RecordLocation locations[] = {
        { .page_id = 7, .slot_id = 0 },
        { .page_id = 7, .slot_id = 1 },
        { .page_id = 8, .slot_id = 2 },
        { .page_id = 8, .slot_id = 3 },
        { .page_id = 9, .slot_id = 4 }
    };

    printf("\n====================================\n");
    printf("B+ TREE INSERTION AND PERSISTENCE\n");
    printf("====================================\n");

    remove(filename);

    if (database_create(&db, filename) != 0) {
        printf("Insertion test database creation failed.\n");
        return -1;
    }

    if (btree_initialize(&db) != 0) {
        printf("B+ Tree initialization failed.\n");
        database_close(&db);
        return -1;
    }

    /* Insert deliberately unsorted keys. */
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (btree_insert(&db, keys[i], locations[i]) != 0) {
            printf("Insertion failed for key %u.\n", keys[i]);
            database_close(&db);
            return -1;
        }

        printf("Inserted key: %u\n", keys[i]);
    }

    /* Verify every inserted key and its RecordLocation. */
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        RecordLocation actual;

        if (btree_search(&db, keys[i], &actual) != 0 ||
            actual.page_id != locations[i].page_id ||
            actual.slot_id != locations[i].slot_id) {
            printf("Search/location verification failed for key %u.\n",
                   keys[i]);
            database_close(&db);
            return -1;
        }
    }

    printf("All inserted keys returned the correct RecordLocations.\n");

    /* A duplicate key must be rejected. */
    if (btree_insert(&db, 20, locations[0]) == 0) {
        printf("Duplicate key was incorrectly accepted.\n");
        database_close(&db);
        return -1;
    }

    printf("Duplicate key correctly rejected.\n");

    if (database_close(&db) != 0) {
        printf("Database close failed.\n");
        return -1;
    }

    /* Reopen and verify that the tree remains searchable. */
    if (database_open(&db, filename) != 0) {
        printf("Database reopen failed.\n");
        return -1;
    }

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        RecordLocation actual;

        if (btree_search(&db, keys[i], &actual) != 0 ||
            actual.page_id != locations[i].page_id ||
            actual.slot_id != locations[i].slot_id) {
            printf("Persistence verification failed for key %u.\n",
                   keys[i]);
            database_close(&db);
            return -1;
        }
    }

    if (database_close(&db) != 0) {
        printf("Database close after persistence test failed.\n");
        return -1;
    }

    printf("All keys survived database close and reopen.\n");
    printf("B+ Tree insertion and persistence tests passed!\n");
    return 0;
}


/*
 * Inserts enough keys to split the root leaf, then verifies the new
 * internal root, leaf links, searches, and persistence after reopening.
 */
static int test_btree_root_split(void) {
    const char *filename = "data/btree_root_split_test.db";
    Database db;

    printf("\n====================================\n");
    printf("       B+ TREE ROOT SPLIT TEST\n");
    printf("====================================\n");

    remove(filename);

    if (database_create(&db, filename) != 0) {
        printf("Database creation failed.\n");
        return -1;
    }

    if (btree_initialize(&db) != 0) {
        printf("B+ Tree initialization failed.\n");
        database_close(&db);
        return -1;
    }

    uint32_t original_root = db.root_page_id;
    printf("Initial root leaf: %u\n", original_root);

    /* A leaf holds 408 keys; insertion 409 must split the root. */
    for (uint32_t key = 1; key <= 409; key++) {
        RecordLocation location = {
            .page_id = 1000,
            .slot_id = (uint16_t)key
        };

        if (btree_insert(&db, key, location) != 0) {
            printf("Insertion failed for key %u.\n", key);
            database_close(&db);
            return -1;
        }
    }

    printf("Successfully inserted 409 keys.\n");

    if (db.root_page_id == original_root) {
        printf("Root page was not updated after splitting.\n");
        database_close(&db);
        return -1;
    }

    BTreeInternalNode root;
    if (btree_read_internal_node(&db.pager, db.root_page_id, &root) != 0) {
        printf("Could not read the new internal root.\n");
        database_close(&db);
        return -1;
    }

    if (root.header.num_keys != 1) {
        printf("Expected one separator key; found %u.\n",
               root.header.num_keys);
        database_close(&db);
        return -1;
    }

    printf("New internal root created: %u\n", db.root_page_id);
    printf("Root separator: %u\n", root.keys[0]);

    BTreeLeafNode left;
    BTreeLeafNode right;
    uint32_t left_id = root.children[0];
    uint32_t right_id = root.children[1];

    if (btree_read_leaf_node(&db.pager, left_id, &left) != 0 ||
        btree_read_leaf_node(&db.pager, right_id, &right) != 0) {
        printf("Could not read split leaf nodes.\n");
        database_close(&db);
        return -1;
    }

    if ((uint32_t)left.header.num_keys + right.header.num_keys != 409) {
        printf("Incorrect key count across split leaves.\n");
        database_close(&db);
        return -1;
    }

    if (left.next_leaf_page_id != right_id) {
        printf("Leaf sibling pointer is incorrect.\n");
        database_close(&db);
        return -1;
    }

    if (left.header.parent_page_id != db.root_page_id ||
        right.header.parent_page_id != db.root_page_id) {
        printf("Leaf parent pointers are incorrect.\n");
        database_close(&db);
        return -1;
    }

    printf("Left leaf keys: %u\n", left.header.num_keys);
    printf("Right leaf keys: %u\n", right.header.num_keys);
    printf("Leaf sibling and parent pointers verified.\n");

    /* Check every key and its associated record location. */
    for (uint32_t key = 1; key <= 409; key++) {
        RecordLocation found;
        if (btree_search(&db, key, &found) != 0 ||
            found.page_id != 1000 || found.slot_id != (uint16_t)key) {
            printf("Search verification failed for key %u.\n", key);
            database_close(&db);
            return -1;
        }
    }

    printf("All 409 keys searchable.\n");

    uint32_t persisted_root = db.root_page_id;
    if (database_close(&db) != 0) {
        printf("Database close failed.\n");
        return -1;
    }

    if (database_open(&db, filename) != 0) {
        printf("Database reopening failed.\n");
        return -1;
    }

    if (db.root_page_id != persisted_root) {
        printf("Root page ID persistence failed.\n");
        database_close(&db);
        return -1;
    }

    for (uint32_t key = 1; key <= 409; key++) {
        RecordLocation found;
        if (btree_search(&db, key, &found) != 0 ||
            found.page_id != 1000 || found.slot_id != (uint16_t)key) {
            printf("Persistence search failed for key %u.\n", key);
            database_close(&db);
            return -1;
        }
    }

    if (database_close(&db) != 0) {
        printf("Database close after persistence test failed.\n");
        return -1;
    }

    printf("All 409 keys survived database reopening.\n");
    printf("B+ Tree root split test passed!\n");
    return 0;
}


/*
 * Verify inclusive B+ Tree range scans, including scans across linked leaves.
 */
static int test_btree_range_search(void) {
    const char *filename = "data/btree_range_test.db";
    Database db;

    printf("\n====================================\n");
    printf("       B+ TREE RANGE QUERY TEST\n");
    printf("====================================\n");

    remove(filename);

    if (database_create(&db, filename) != 0 ||
        btree_initialize(&db) != 0) {
        printf("Database/tree initialization failed.\n");
        return -1;
    }

    /* 409 keys force a leaf split, so some ranges cross leaf boundaries. */
    for (uint32_t key = 1; key <= 409; key++) {
        RecordLocation location = {
            .page_id = 2000,
            .slot_id = (uint16_t)key
        };

        if (btree_insert(&db, key, location) != 0) {
            printf("Insertion failed for key %u.\n", key);
            database_close(&db);
            return -1;
        }
    }
    printf("Inserted 409 keys across multiple leaf pages.\n");

    uint32_t result_keys[64];
    RecordLocation result_locations[64];
    size_t count = 0;

    /* Test 1: Range contained within one leaf. */
    if (btree_range_search(&db, 10, 30, result_keys,
                           result_locations, 64, &count) != 0 ||
        count != 21) {
        printf("Single-leaf range query failed (count=%zu).\n", count);
        database_close(&db);
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        uint32_t expected = (uint32_t)(10 + i);
        if (result_keys[i] != expected ||
            result_locations[i].page_id != 2000 ||
            result_locations[i].slot_id != expected) {
            printf("Incorrect result in single-leaf range query.\n");
            database_close(&db);
            return -1;
        }
    }
    printf("Single-leaf range [10, 30] passed.\n");

    /* Test 2: Range crosses the split between the two leaves. */
    if (btree_range_search(&db, 190, 220, result_keys,
                           result_locations, 64, &count) != 0 ||
        count != 31) {
        printf("Cross-leaf range query failed (count=%zu).\n", count);
        database_close(&db);
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        if (result_keys[i] != (uint32_t)(190 + i)) {
            printf("Cross-leaf results are missing or out of order.\n");
            database_close(&db);
            return -1;
        }
    }
    printf("Cross-leaf range [190, 220] passed.\n");

    /* Test 3: No keys in range. */
    if (btree_range_search(&db, 500, 600, result_keys,
                           result_locations, 64, &count) != 0 ||
        count != 0) {
        printf("Empty range query failed (count=%zu).\n", count);
        database_close(&db);
        return -1;
    }
    printf("Empty-result range passed.\n");

    /* Test 4: Lower bound below the smallest key. */
    if (btree_range_search(&db, 0, 3, result_keys,
                           result_locations, 64, &count) != 0 ||
        count != 3 || result_keys[0] != 1 ||
        result_keys[1] != 2 || result_keys[2] != 3) {
        printf("Lower-bound edge case failed.\n");
        database_close(&db);
        return -1;
    }
    printf("Lower-bound edge case passed.\n");

    /* Test 5: Upper bound above the largest key. */
    if (btree_range_search(&db, 407, 500, result_keys,
                           result_locations, 64, &count) != 0 ||
        count != 3 || result_keys[0] != 407 ||
        result_keys[1] != 408 || result_keys[2] != 409) {
        printf("Upper-bound edge case failed.\n");
        database_close(&db);
        return -1;
    }
    printf("Upper-bound edge case passed.\n");

    /* Test 6: Output capacity limits the number of returned entries. */
    if (btree_range_search(&db, 100, 200, result_keys,
                           result_locations, 5, &count) != 0 ||
        count != 5) {
        printf("Result-capacity test failed (count=%zu).\n", count);
        database_close(&db);
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        if (result_keys[i] != (uint32_t)(100 + i)) {
            printf("Capacity-limited results are incorrect.\n");
            database_close(&db);
            return -1;
        }
    }
    printf("Result-capacity test passed.\n");

    /* Test 7: Verify range scans after reopening the database. */
    if (database_close(&db) != 0 ||
        database_open(&db, filename) != 0) {
        printf("Database close/reopen failed.\n");
        return -1;
    }

    if (btree_range_search(&db, 190, 220, result_keys,
                           result_locations, 64, &count) != 0 ||
        count != 31) {
        printf("Range query persistence test failed.\n");
        database_close(&db);
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        if (result_keys[i] != (uint32_t)(190 + i)) {
            printf("Persisted range results are incorrect.\n");
            database_close(&db);
            return -1;
        }
    }

    if (database_close(&db) != 0) {
        printf("Database close after range tests failed.\n");
        return -1;
    }

    printf("Range query persistence test passed.\n");
    printf("All B+ Tree range query tests passed!\n");
    return 0;
}


/*
 * Force an already-full internal root to split.
 *
 * A synthetic but structurally valid root is assembled with 510 separator
 * keys and 511 leaf children. One further insertion must create a new root.
 */
static int test_btree_internal_root_split(void) {
    const char *filename = "data/btree_internal_root_split_test.db";
    Database db;

    printf("\n====================================\n");
    printf("     B+ TREE INTERNAL ROOT SPLIT\n");
    printf("====================================\n");

    remove(filename);

    if (database_create(&db, filename) != 0 ||
        btree_initialize(&db) != 0) {
        printf("Database/tree initialization failed.\n");
        return -1;
    }

    uint32_t old_root_id = db.root_page_id;
    BTreeInternalNode root;
    btree_internal_node_init(&root, BTREE_INVALID_PAGE_ID);
    root.header.num_keys = BTREE_MAX_INTERNAL_KEYS;

    /*
     * Separators: 2, 4, 6, ..., 1020.
     * Child leaves: 1, 3, 5, ..., 1021.
     */
    for (uint16_t i = 0; i < BTREE_MAX_INTERNAL_KEYS; i++) {
        root.keys[i] = (uint32_t)(2 * (i + 1));
    }

    for (uint16_t i = 0; i <= BTREE_MAX_INTERNAL_KEYS; i++) {
        uint32_t child_page_id;

        if (pager_allocate_page(&db.pager, &child_page_id) != 0) {
            printf("Could not allocate child page %u.\n", i);
            database_close(&db);
            return -1;
        }

        root.children[i] = child_page_id;

        BTreeLeafNode leaf;
        btree_leaf_node_init(&leaf, old_root_id);
        leaf.header.num_keys = 1;
        leaf.keys[0] = (uint32_t)(2 * i + 1);
        leaf.locations[0].page_id = 1000 + i;
        leaf.locations[0].slot_id = i;

        if (btree_write_leaf_node(&db.pager, child_page_id, &leaf) != 0) {
            printf("Could not write child leaf %u.\n", i);
            database_close(&db);
            return -1;
        }
    }

    if (btree_write_internal_node(&db.pager, old_root_id, &root) != 0) {
        printf("Could not write full internal root.\n");
        database_close(&db);
        return -1;
    }

    printf("Constructed full internal root with 510 keys and 511 children.\n");

    /* This insertion must split the full internal root before descending. */
    RecordLocation new_location = {
        .page_id = 2000,
        .slot_id = 1
    };

    if (btree_insert(&db, 1023, new_location) != 0) {
        printf("Insertion triggering internal root split failed.\n");
        database_close(&db);
        return -1;
    }

    if (db.root_page_id == old_root_id) {
        printf("Root page ID did not change after internal root split.\n");
        database_close(&db);
        return -1;
    }

    BTreeInternalNode new_root;
    BTreeInternalNode left;
    BTreeInternalNode right;

    if (btree_read_internal_node(
            &db.pager, db.root_page_id, &new_root) != 0 ||
        new_root.header.num_keys != 1 ||
        new_root.children[0] != old_root_id ||
        new_root.children[1] == BTREE_INVALID_PAGE_ID ||
        btree_read_internal_node(
            &db.pager, new_root.children[0], &left) != 0 ||
        btree_read_internal_node(
            &db.pager, new_root.children[1], &right) != 0) {
        printf("New three-level tree structure is invalid.\n");
        database_close(&db);
        return -1;
    }

    if (left.header.num_keys != 255 ||
        right.header.num_keys != 254 ||
        left.header.parent_page_id != db.root_page_id ||
        right.header.parent_page_id != db.root_page_id) {
        printf("Internal root split distribution/parent links are invalid.\n");
        database_close(&db);
        return -1;
    }

    /* Verify that every leaf points to the correct split internal parent. */
    for (uint16_t i = 0; i <= BTREE_MAX_INTERNAL_KEYS; i++) {
        uint32_t expected_parent =
            (i <= 255) ? new_root.children[0] : new_root.children[1];
        BTreeLeafNode leaf;

        if (btree_read_leaf_node(
                &db.pager, root.children[i], &leaf) != 0 ||
            leaf.header.parent_page_id != expected_parent) {
            printf("Incorrect parent pointer for leaf child %u.\n", i);
            database_close(&db);
            return -1;
        }
    }

    printf("Internal root split into two internal nodes.\n");
    printf("New root page: %u; separator: %u\n",
           db.root_page_id, new_root.keys[0]);
    printf("Left internal keys: %u; right internal keys: %u\n",
           left.header.num_keys, right.header.num_keys);
    printf("All 511 leaf-parent pointers verified.\n");

    /* Verify every original key and the newly inserted key. */
    for (uint32_t i = 0; i <= BTREE_MAX_INTERNAL_KEYS; i++) {
        uint32_t key = 2 * i + 1;
        RecordLocation found;

        if (btree_search(&db, key, &found) != 0 ||
            found.page_id != 1000 + i ||
            found.slot_id != i) {
            printf("Search failed for original key %u.\n", key);
            database_close(&db);
            return -1;
        }
    }

    RecordLocation found_new;
    if (btree_search(&db, 1023, &found_new) != 0 ||
        found_new.page_id != new_location.page_id ||
        found_new.slot_id != new_location.slot_id) {
        printf("Newly inserted key was not found.\n");
        database_close(&db);
        return -1;
    }

    printf("All 511 original keys and the new key are searchable.\n");

    if (database_close(&db) != 0 ||
        database_open(&db, filename) != 0) {
        printf("Database close/reopen failed.\n");
        return -1;
    }

    if (db.root_page_id == old_root_id ||
        btree_search(&db, 1023, &found_new) != 0) {
        printf("Root split did not persist after reopening.\n");
        database_close(&db);
        return -1;
    }

    for (uint32_t i = 0; i <= BTREE_MAX_INTERNAL_KEYS; i++) {
        RecordLocation found;
        uint32_t key = 2 * i + 1;

        if (btree_search(&db, key, &found) != 0 ||
            found.page_id != 1000 + i ||
            found.slot_id != i) {
            printf("Key %u failed after reopening.\n", key);
            database_close(&db);
            return -1;
        }
    }

    if (database_close(&db) != 0) {
        printf("Database close failed.\n");
        return -1;
    }

    printf("Three-level tree and root ID persisted after reopening.\n");
    printf("Internal root split test passed!\n");
    return 0;
}

int main(void) {
    /* Many commits; surviving a power failure is not tested here. */
    disk_set_observer(disk_skip_syncs, NULL);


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

    printf("\nTesting internal node search...\n");

    BTreeInternalNode search_node;
    btree_internal_node_init(&search_node, BTREE_INVALID_PAGE_ID);

    search_node.header.num_keys = 3;

    search_node.keys[0] = 20;
    search_node.keys[1] = 40;
    search_node.keys[2] = 60;

    search_node.children[0] = 100;
    search_node.children[1] = 101;
    search_node.children[2] = 102;
    search_node.children[3] = 103;

    uint32_t child_page_id;

    /* Test 1: Key smaller than all separators */
    btree_internal_node_search(&search_node, 10, &child_page_id);
    printf("Search 10 -> Expected: 100, Actual: %u\n", child_page_id);

    /* Test 2: Key between separators */
    btree_internal_node_search(&search_node, 50, &child_page_id);
    printf("Search 50 -> Expected: 102, Actual: %u\n", child_page_id);

    /* Test 3: Key equal to a separator */
    btree_internal_node_search(&search_node, 40, &child_page_id);
    printf("Search 40 -> Expected: 102, Actual: %u\n", child_page_id);

    /* Test 4: Key greater than all separators */
    btree_internal_node_search(&search_node, 70, &child_page_id);
    printf("Search 70 -> Expected: 103, Actual: %u\n", child_page_id);

    printf("\nTesting leaf node search...\n");

    BTreeLeafNode leaf_search_node;
    btree_leaf_node_init(&leaf_search_node, BTREE_INVALID_PAGE_ID);

    leaf_search_node.header.num_keys = 5;

    uint32_t test_keys[] = {10, 20, 30, 40, 50};

    for (int i = 0; i < 5; i++) {
        leaf_search_node.keys[i] = test_keys[i];
        leaf_search_node.locations[i].page_id = (uint32_t)(i + 1);
        leaf_search_node.locations[i].slot_id = (uint16_t)i;
    }

    RecordLocation result_location;

    /* Test 1: Search for an existing middle key */
    if (btree_leaf_node_search(&leaf_search_node, 30, &result_location) == 0) {
        printf("Search 30 -> Page ID: %u, Slot ID: %u\n",
            result_location.page_id,
            result_location.slot_id);
    } else {
        printf("Search 30 failed!\n");
    }

    /* Test 2: Search for the smallest key */
    if (btree_leaf_node_search(&leaf_search_node, 10, &result_location) == 0) {
        printf("Search 10 -> Page ID: %u, Slot ID: %u\n",
            result_location.page_id,
            result_location.slot_id);
    } else {
        printf("Search 10 failed!\n");
    }

    /* Test 3: Search for the largest key */
    if (btree_leaf_node_search(&leaf_search_node, 50, &result_location) == 0) {
        printf("Search 50 -> Page ID: %u, Slot ID: %u\n",
            result_location.page_id,
            result_location.slot_id);
    } else {
        printf("Search 50 failed!\n");
    }

    /* Test 4: Search for a missing key */
    if (btree_leaf_node_search(&leaf_search_node, 35, &result_location) != 0) {
        printf("Search 35 -> Key not found (expected).\n");
    } else {
        printf("Search 35 unexpectedly succeeded!\n");
    }
    // --------------------------------------------------
    // TREE-LEVEL B+ TREE INITIALIZATION AND SEARCH
    // --------------------------------------------------

    if (test_btree_initialization_and_search() != 0) {
        printf("\nB+ Tree tree-level tests failed.\n");
        return 1;
    }

    if (test_btree_insert_and_persistence() != 0) {
        printf("\nB+ Tree insertion tests failed.\n");
        return 1;
    }

    if (test_btree_root_split() != 0) {
        printf("\nB+ Tree root split tests failed.\n");
        return 1;
    }

    if (test_btree_range_search() != 0) {
        printf("\nB+ Tree range query tests failed.\n");
        return 1;
    }

    if (test_btree_internal_root_split() != 0) {
        printf("\nB+ Tree internal root split tests failed.\n");
        return 1;
    }


        // --------------------------------------------------
    // STEP 29: Test B+ Tree leaf node splitting
    // --------------------------------------------------

    printf("\n====================================\n");
    printf("       B+ TREE LEAF SPLIT TEST\n");
    printf("====================================\n");

    BTreeLeafNode left_leaf;
    BTreeLeafNode right_leaf;

    const uint32_t parent_page_id = 10;
    const uint32_t old_next_page_id = 77;
    const uint32_t new_right_page_id = 88;

    btree_leaf_node_init(&left_leaf, parent_page_id);

    // Simulate a completely full leaf node.
    left_leaf.header.num_keys = BTREE_MAX_LEAF_KEYS;
    left_leaf.next_leaf_page_id = old_next_page_id;

    // Populate the leaf with sorted keys and matching locations.
    for (uint16_t i = 0; i < BTREE_MAX_LEAF_KEYS; i++) {

        left_leaf.keys[i] = (uint32_t)(i * 10);

        left_leaf.locations[i].page_id = (uint32_t)(i + 1);
        left_leaf.locations[i].slot_id = i;
    }

    printf("\nFull leaf initialized with %u entries.\n",
           left_leaf.header.num_keys);

    // Perform the split.
    if (btree_leaf_node_split(
            &left_leaf,
            &right_leaf,
            new_right_page_id
        ) != 0) {

        printf("Leaf node splitting failed!\n");
        return 1;
    }

    printf("Leaf node split successfully.\n");

    // Verify the number of entries.
    if (left_leaf.header.num_keys != BTREE_MAX_LEAF_KEYS / 2 ||
        right_leaf.header.num_keys != BTREE_MAX_LEAF_KEYS / 2) {

        printf("Incorrect number of entries after splitting!\n");
        return 1;
    }

    printf("Left leaf entries: %u\n", left_leaf.header.num_keys);
    printf("Right leaf entries: %u\n", right_leaf.header.num_keys);

    // Verify that both nodes preserve their parent.
    if (left_leaf.header.parent_page_id != parent_page_id ||
        right_leaf.header.parent_page_id != parent_page_id) {

        printf("Parent Page ID preservation failed!\n");
        return 1;
    }

    // Verify sibling pointers.
    if (left_leaf.next_leaf_page_id != new_right_page_id ||
        right_leaf.next_leaf_page_id != old_next_page_id) {

        printf("Sibling pointer update failed!\n");
        return 1;
    }

    printf("Parent Page IDs preserved.\n");
    printf("Sibling pointers updated correctly.\n");

    // Verify every key and its corresponding record location.
    for (uint16_t i = 0; i < BTREE_MAX_LEAF_KEYS; i++) {

        BTreeLeafNode *current_leaf;
        uint16_t index;

        if (i < BTREE_MAX_LEAF_KEYS / 2) {
            current_leaf = &left_leaf;
            index = i;
        } else {
            current_leaf = &right_leaf;
            index = i - BTREE_MAX_LEAF_KEYS / 2;
        }

        if (current_leaf->keys[index] != (uint32_t)(i * 10) ||
            current_leaf->locations[index].page_id != (uint32_t)(i + 1) ||
            current_leaf->locations[index].slot_id != i) {

            printf("Data verification failed at original index %u!\n", i);
            return 1;
        }
    }

    // Validate both resulting nodes.
    if (btree_leaf_node_validate(&left_leaf) != 0 ||
        btree_leaf_node_validate(&right_leaf) != 0) {

        printf("Split nodes failed validation!\n");
        return 1;
    }

    printf("All 408 keys and record locations preserved.\n");
    printf("Both resulting leaf nodes passed validation.\n");

    printf("\nB+ Tree leaf split test passed!\n");

    printf("\n====================================\n");
    printf("   B+ TREE SPLIT WITH ENTRY TEST\n");
    printf("====================================\n");

    BTreeLeafNode split_left;
    BTreeLeafNode split_right;

    btree_leaf_node_init(&split_left, 1);

    // Fill the leaf with 408 sorted entries.
    for (uint32_t i = 0; i < BTREE_MAX_LEAF_KEYS; i++) {
        RecordLocation loc = {
            .page_id = 2,
            .slot_id = (uint16_t)i
        };

        if (btree_leaf_node_insert(&split_left, i * 10, loc) != 0) {
            printf("Failed to populate leaf.\n");
            return 1;
        }
    }

    printf("Full leaf populated: %u entries.\n",
        split_left.header.num_keys);

    // Insert a key in the middle during splitting.
    RecordLocation new_location = {
        .page_id = 3,
        .slot_id = 10
    };

    if (btree_leaf_node_split_with_entry(
            &split_left,
            &split_right,
            100,
            2055,
            new_location) != 0) {
        printf("Split with entry failed.\n");
        return 1;
    }

    printf("Left entries: %u\n", split_left.header.num_keys);
    printf("Right entries: %u\n", split_right.header.num_keys);

    // Verify counts.
    if (split_left.header.num_keys != 204 ||
        split_right.header.num_keys != 205) {
        printf("Incorrect split distribution.\n");
        return 1;
    }

    // Verify both nodes.
    if (btree_leaf_node_validate(&split_left) != 0 ||
        btree_leaf_node_validate(&split_right) != 0) {
        printf("Node validation failed.\n");
        return 1;
    }

    // Verify sorted order across both nodes.
    if (split_left.keys[203] >= split_right.keys[0]) {
        printf("Key ordering incorrect.\n");
        return 1;
    }

    // Verify sibling pointers.
    if (split_left.next_leaf_page_id != 100) {
        printf("Left sibling pointer incorrect.\n");
        return 1;
    }

    printf("Split distribution verified.\n");
    printf("Key ordering verified.\n");
    printf("Sibling pointers verified.\n");
    printf("Both nodes passed validation.\n");

    printf("\nSplit with incoming entry test passed!\n");

    printf("\n====================================\n");
    printf("   B+ TREE SPLIT EDGE CASE TESTS\n");
    printf("====================================\n");

    /* TEST 1: Incoming key smaller than all existing keys */

    BTreeLeafNode edge_left;
    BTreeLeafNode edge_right;

    btree_leaf_node_init(&edge_left, 1);

    for (uint32_t i = 0; i < BTREE_MAX_LEAF_KEYS; i++) {
        RecordLocation loc = {
            .page_id = 2,
            .slot_id = (uint16_t)i
        };

        if (btree_leaf_node_insert(&edge_left, (i + 1) * 10, loc) != 0) {
            printf("Failed to populate leaf.\n");
            return 1;
        }
    }

    RecordLocation smallest_location = {
        .page_id = 3,
        .slot_id = 1
    };

    if (btree_leaf_node_split_with_entry(
            &edge_left, &edge_right, 100, 5, smallest_location) != 0) {
        printf("Smallest-key split failed.\n");
        return 1;
    }

    if (edge_left.keys[0] != 5 ||
        edge_left.header.num_keys != 204 ||
        edge_right.header.num_keys != 205) {
        printf("Smallest-key test failed.\n");
        return 1;
    }

    printf("Smallest incoming key test passed.\n");


    /* TEST 2: Incoming key larger than all existing keys */

    btree_leaf_node_init(&edge_left, 1);

    for (uint32_t i = 0; i < BTREE_MAX_LEAF_KEYS; i++) {
        RecordLocation loc = {
            .page_id = 2,
            .slot_id = (uint16_t)i
        };

        if (btree_leaf_node_insert(&edge_left, i * 10, loc) != 0) {
            printf("Failed to populate leaf.\n");
            return 1;
        }
    }

    RecordLocation largest_location = {
        .page_id = 3,
        .slot_id = 2
    };

    if (btree_leaf_node_split_with_entry(
            &edge_left, &edge_right, 100, 5000, largest_location) != 0) {
        printf("Largest-key split failed.\n");
        return 1;
    }

    if (edge_right.keys[204] != 5000 ||
        edge_left.header.num_keys != 204 ||
        edge_right.header.num_keys != 205) {
        printf("Largest-key test failed.\n");
        return 1;
    }

    printf("Largest incoming key test passed.\n");


    /* TEST 3: Duplicate key rejection */

    btree_leaf_node_init(&edge_left, 1);

    for (uint32_t i = 0; i < BTREE_MAX_LEAF_KEYS; i++) {
        RecordLocation loc = {
            .page_id = 2,
            .slot_id = (uint16_t)i
        };

        if (btree_leaf_node_insert(&edge_left, i * 10, loc) != 0) {
            printf("Failed to populate leaf.\n");
            return 1;
        }
    }

    // Preserve original node for comparison.
    BTreeLeafNode original = edge_left;

    RecordLocation duplicate_location = {
        .page_id = 3,
        .slot_id = 3
    };

    if (btree_leaf_node_split_with_entry(
            &edge_left, &edge_right, 100, 100, duplicate_location) == 0) {
        printf("Duplicate key was incorrectly accepted.\n");
        return 1;
    }

    // Verify original node remains unchanged.
    if (memcmp(&edge_left, &original, sizeof(BTreeLeafNode)) != 0) {
        printf("Original leaf was modified after duplicate rejection.\n");
        return 1;
    }

    printf("Duplicate rejection test passed.\n");
    printf("Original leaf remained unchanged.\n");

    printf("\nAll B+ Tree split edge-case tests passed!\n");

    printf("\n====================================\n");
    printf("   B+ TREE INTERNAL INSERT TEST\n");
    printf("====================================\n");

    BTreeInternalNode internal;

    btree_internal_node_init(&internal, BTREE_INVALID_PAGE_ID);

    // Initial valid internal node.
    internal.header.num_keys = 2;

    internal.keys[0] = 20;
    internal.keys[1] = 40;

    internal.children[0] = 10;
    internal.children[1] = 30;
    internal.children[2] = 50;

    // Insert at the end.
    if (btree_internal_node_insert(&internal, 60, 70) != 0) {
        printf("End insertion failed.\n");
        return 1;
    }

    if (internal.keys[2] != 60 ||
        internal.children[3] != 70) {
        printf("End insertion verification failed.\n");
        return 1;
    }

    printf("End insertion passed.\n");

    // Insert in the middle.
    if (btree_internal_node_insert(&internal, 30, 35) != 0) {
        printf("Middle insertion failed.\n");
        return 1;
    }

    printf("Middle insertion passed.\n");

    // Insert at the beginning.
    if (btree_internal_node_insert(&internal, 5, 7) != 0) {
        printf("Beginning insertion failed.\n");
        return 1;
    }

    printf("Beginning insertion passed.\n");

    // Verify sorted keys.
    for (uint16_t i = 1; i < internal.header.num_keys; i++) {
        if (internal.keys[i - 1] >= internal.keys[i]) {
            printf("Key ordering incorrect.\n");
            return 1;
        }
    }

    // Duplicate rejection.
    if (btree_internal_node_insert(&internal, 30, 99) == 0) {
        printf("Duplicate key incorrectly accepted.\n");
        return 1;
    }

    printf("Duplicate rejection passed.\n");
    printf("\nInternal node insertion tests passed!\n");

    printf("\n====================================\n");
    printf("   B+ TREE INTERNAL SPLIT TEST\n");
    printf("====================================\n");

    BTreeInternalNode internal_left;
    BTreeInternalNode internal_right;

    btree_internal_node_init(&internal_left, 1);

    // Populate a full internal node with sorted keys.
    internal_left.header.num_keys = BTREE_MAX_INTERNAL_KEYS;

    for (uint16_t i = 0; i < BTREE_MAX_INTERNAL_KEYS; i++) {
        internal_left.keys[i] = (uint32_t)(i + 1);
    }

    // Populate all 511 child pointers.
    for (uint16_t i = 0; i <= BTREE_MAX_INTERNAL_KEYS; i++) {
        internal_left.children[i] = (uint32_t)(i + 1);
    }

    uint32_t promoted_key = 0;

    if (btree_internal_node_split(
            &internal_left,
            &internal_right,
            &promoted_key) != 0) {
        printf("Internal node split failed.\n");
        return 1;
    }

    printf("Promoted key: %u\n", promoted_key);
    printf("Left keys: %u\n", internal_left.header.num_keys);
    printf("Right keys: %u\n", internal_right.header.num_keys);

    if (promoted_key != 256 ||
        internal_left.header.num_keys != 255 ||
        internal_right.header.num_keys != 254) {
        printf("Incorrect split distribution.\n");
        return 1;
    }

    if (btree_internal_node_validate(&internal_left) != 0 ||
        btree_internal_node_validate(&internal_right) != 0) {
        printf("Internal node validation failed.\n");
        return 1;
    }

    printf("Both resulting nodes passed validation.\n");
    printf("\nInternal node split test passed!\n");

    // --------------------------------------------------
    // FINAL RESULT
    // --------------------------------------------------

    printf("\n====================================\n");
    printf("ALL STORAGE AND B+ TREE TESTS PASSED!\n");
    printf("====================================\n");

    return 0;
}