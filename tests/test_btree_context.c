#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

#include "database.h"
#include "disk.h"
#include "btree.h"

#define TEST_DB "data/context_test.db"
#define NUM_KEYS 500

#define CHECK(condition, message)              \
    do {                                       \
        if (!(condition)) {                    \
            fprintf(stderr, "FAIL: %s\n",      \
                    message);                  \
            goto cleanup;                      \
        }                                      \
    } while (0)

int main(void) {
    /* Many commits; surviving a power failure is not tested here. */
    disk_set_observer(disk_skip_syncs, NULL);

    Database db = {0};
    BTree tree_a = {0};
    BTree tree_b = {0};

    int success = 0;

    remove(TEST_DB);

    CHECK(database_create(&db, TEST_DB) == 0,
          "Database creation");

    uint32_t original_db_root = db.root_page_id;

    CHECK(btree_context_initialize(&tree_a, &db) == 1,
          "Initialize Tree A");

    CHECK(btree_context_initialize(&tree_b, &db) == 1,
          "Initialize Tree B");

    CHECK(tree_a.root_page_id != tree_b.root_page_id,
          "Trees must have independent root pages");

    printf("Tree A root: %u\n", tree_a.root_page_id);
    printf("Tree B root: %u\n", tree_b.root_page_id);

    /* Insert different key ranges into both trees. */
    for (uint32_t i = 1; i <= NUM_KEYS; i++) {
        RecordLocation location_a = {
            .page_id = 1000 + i,
            .slot_id = 1
        };

        RecordLocation location_b = {
            .page_id = 2000 + i,
            .slot_id = 2
        };

        CHECK(btree_context_insert(&tree_a, i, location_a) == 1,
              "Insert into Tree A");

        CHECK(btree_context_insert(&tree_b, i + 10000, location_b) == 1,
              "Insert into Tree B");
    }

    printf("\nInserted %d keys into each tree.\n", NUM_KEYS);

    /* Check that both trees have grown independently. */
    CHECK(tree_a.root_page_id != 0,
          "Tree A root must be valid");

    CHECK(tree_b.root_page_id != 0,
          "Tree B root must be valid");

    CHECK(db.root_page_id == original_db_root,
          "Global database root must remain unchanged");

    /* Verify Tree A. */
    for (uint32_t i = 1; i <= NUM_KEYS; i++) {
        RecordLocation result;

        CHECK(btree_context_search(&tree_a, i, &result) == 0,
              "Search key in Tree A");

        CHECK(result.page_id == 1000 + i,
              "Tree A location mismatch");

        CHECK(btree_context_search(&tree_b, i, &result) == 1,
              "Tree B must not contain Tree A keys");
    }

    /* Verify Tree B. */
    for (uint32_t i = 1; i <= NUM_KEYS; i++) {
        RecordLocation result;

        CHECK(btree_context_search(&tree_b, i + 10000, &result) == 0,
              "Search key in Tree B");

        CHECK(result.page_id == 2000 + i,
              "Tree B location mismatch");

        CHECK(btree_context_search(&tree_a, i + 10000, &result) == 1,
              "Tree A must not contain Tree B keys");
    }

    CHECK(db.root_page_id == original_db_root,
          "Global database root changed unexpectedly");

    printf("\nPASS: Multi-tree isolation verified.\n");
    printf("PASS: Both trees support independent insertions and searches.\n");
    printf("PASS: Global database root remains unchanged.\n");

    /*
     * RANGE SEARCH TESTS
     */

    uint32_t keys[NUM_KEYS];
    RecordLocation locations[NUM_KEYS];
    size_t result_count = 0;

    /* Test 1: Tree A, range 10-50. */
    CHECK(btree_context_range_search(
              &tree_a, 10, 50,
              keys, locations, NUM_KEYS, &result_count) == 0,
          "Range search in Tree A (10-50)");

    CHECK(result_count == 41,
          "Tree A range 10-50 should return 41 records");

    for (size_t i = 0; i < result_count; i++) {
        CHECK(keys[i] == 10 + i,
              "Tree A range 10-50 returned incorrect key");

        CHECK(locations[i].page_id == 1000 + keys[i],
              "Tree A range returned incorrect location");
    }

    printf("PASS: Tree A range 10-50 (41 records).\n");

    /* Test 2: Tree B, range 10010-10050. */
    result_count = 0;

    CHECK(btree_context_range_search(
              &tree_b, 10010, 10050,
              keys, locations, NUM_KEYS, &result_count) == 0,
          "Range search in Tree B (10010-10050)");

    CHECK(result_count == 41,
          "Tree B range should return 41 records");

    for (size_t i = 0; i < result_count; i++) {
        CHECK(keys[i] == 10010 + i,
              "Tree B range returned incorrect key");

        CHECK(locations[i].page_id == 2000 + (keys[i] - 10000),
              "Tree B range returned incorrect location");
    }

    printf("PASS: Tree B range 10010-10050 (41 records).\n");

    /* Test 3: Entire Tree A, range 1-500. */
    result_count = 0;

    CHECK(btree_context_range_search(
              &tree_a, 1, 500,
              keys, locations, NUM_KEYS, &result_count) == 0,
          "Full range search in Tree A");

    CHECK(result_count == NUM_KEYS,
          "Tree A full range should return 500 records");

    for (size_t i = 0; i < result_count; i++) {
        CHECK(keys[i] == i + 1,
              "Tree A full range returned incorrect key");
    }

    printf("PASS: Tree A full range (500 records).\n");

    /* Test 4: Tree B should not contain keys 1-500. */
    result_count = 0;

    CHECK(btree_context_range_search(
              &tree_b, 1, 500,
              keys, locations, NUM_KEYS, &result_count) == 0,
          "Empty range search in Tree B");

    CHECK(result_count == 0,
          "Tree B should return zero records for range 1-500");

    printf("PASS: Tree B correctly returns zero results.\n");

    /* Test 5: Tree A, range 490-600. */
    result_count = 0;

    CHECK(btree_context_range_search(
              &tree_a, 490, 600,
              keys, locations, NUM_KEYS, &result_count) == 0,
          "Range search in Tree A (490-600)");

    CHECK(result_count == 11,
          "Tree A range 490-600 should return 11 records");

    for (size_t i = 0; i < result_count; i++) {
        CHECK(keys[i] == 490 + i,
              "Tree A range 490-600 returned incorrect key");
    }

    printf("PASS: Tree A range 490-600 (11 records).\n");

    /* Verify range searches did not modify the global root. */
    CHECK(db.root_page_id == original_db_root,
          "Range searches modified the global database root");

    printf("\n====================================\n");
    printf("ALL B+ TREE CONTEXT TESTS PASSED!\n");
    printf("====================================\n");

    success = 1;

cleanup:
    if (db.pager.file != NULL) {
        if (database_close(&db) != 0) {
            success = 0;
        }
    }

    if (!success) {
        remove(TEST_DB);
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}