/*
 * Tests B+ Tree deletion: borrowing, merging, root collapse, page reuse
 * and persistence. The whole tree is validated at regular intervals.
 */
#include <stdio.h>
#include <stdlib.h>

#include "btree.h"
#include "database.h"
#include "disk.h"

#define TEST_DB "data/btree_delete_test.db"

/* Enough keys for three levels when inserted in ascending order. */
#define NUM_KEYS 110000

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            printf("FAIL: line %d: %s\n", __LINE__, #condition);      \
            exit(1);                                                  \
        }                                                             \
    } while (0)

static uint32_t order[NUM_KEYS];
static unsigned char present[NUM_KEYS];

/* Small deterministic generator, so failures can be reproduced. */
static uint32_t next_random(void) {
    static uint32_t state = 2463534242u;

    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;

    return state;
}

static void shuffle(void) {
    for (uint32_t i = NUM_KEYS - 1; i > 0; i--) {
        uint32_t j = next_random() % (i + 1);
        uint32_t swap = order[i];

        order[i] = order[j];
        order[j] = swap;
    }
}

static RecordLocation location_of(uint32_t key) {
    RecordLocation location = {
        .page_id = key + 7,
        .slot_id = (uint16_t)(key % 100)
    };

    return location;
}

static void check_contents(BTree *tree) {
    RecordLocation location;

    for (uint32_t key = 0; key < NUM_KEYS; key++) {
        int result = btree_context_search(tree, key, &location);

        CHECK(result == (present[key] ? 0 : 1));

        if (present[key]) {
            CHECK(location.page_id == location_of(key).page_id);
            CHECK(location.slot_id == location_of(key).slot_id);
        }
    }
}

static void insert_all(BTree *tree) {
    for (uint32_t key = 0; key < NUM_KEYS; key++) {
        CHECK(btree_context_insert(tree, key, location_of(key)) == 1);
        present[key] = 1;
    }

    CHECK(btree_context_validate(tree) == 0);
}

int main(void) {
    /* Many commits; surviving a power failure is not tested here. */
    disk_set_observer(disk_skip_syncs, NULL);

    Database db;
    BTree tree;
    uint32_t max_key;

    remove(TEST_DB);
    CHECK(database_create(&db, TEST_DB) == 0);
    CHECK(btree_context_initialize(&tree, &db) == 1);

    /* Empty tree. */
    CHECK(btree_context_validate(&tree) == 0);
    CHECK(btree_context_delete(&tree, 1) == 0);
    CHECK(btree_context_max_key(&tree, &max_key) == 1);
    printf("PASS: Empty tree\n");

    insert_all(&tree);
    CHECK(btree_context_max_key(&tree, &max_key) == 0);
    CHECK(max_key == NUM_KEYS - 1);

    /* The test is only meaningful if internal nodes have to merge. */
    BTreeInternalNode root;
    BTreeInternalNode child;

    CHECK(btree_read_internal_node(
        &db.pager, tree.root_page_id, &root) == 0);
    CHECK(btree_read_internal_node(
        &db.pager, root.children[0], &child) == 0);
    printf("PASS: Built a three-level tree with %d keys\n", NUM_KEYS);

    CHECK(btree_context_update_location(
        &tree, 500, location_of(501)) == 1);
    RecordLocation location;
    CHECK(btree_context_search(&tree, 500, &location) == 0);
    CHECK(location.page_id == location_of(501).page_id);
    CHECK(btree_context_update_location(
        &tree, 500, location_of(500)) == 1);
    CHECK(btree_context_update_location(
        &tree, NUM_KEYS, location_of(0)) == 0);
    printf("PASS: Record locations can be updated\n");

    /* Delete everything in random order. */
    for (uint32_t i = 0; i < NUM_KEYS; i++) {
        order[i] = i;
    }

    shuffle();

    for (uint32_t i = 0; i < NUM_KEYS; i++) {
        CHECK(btree_context_delete(&tree, order[i]) == 1);
        present[order[i]] = 0;

        if (i % 5000 == 0) {
            CHECK(btree_context_validate(&tree) == 0);
            CHECK(btree_context_delete(&tree, order[i]) == 0);
        }

        if (i == NUM_KEYS / 2) {
            check_contents(&tree);
        }
    }

    CHECK(btree_context_validate(&tree) == 0);
    CHECK(btree_context_max_key(&tree, &max_key) == 1);
    check_contents(&tree);
    printf("PASS: Random deletion keeps the tree valid\n");

    /* Rebuilding the same tree must reuse the released pages. */
    uint32_t pages_before = db.pager.page_count;

    insert_all(&tree);
    CHECK(db.pager.page_count == pages_before);
    printf("PASS: Released pages are reused\n");

    /* Ascending and descending deletion always hit the edge nodes. */
    for (uint32_t key = 0; key < 50000; key++) {
        CHECK(btree_context_delete(&tree, key) == 1);
        present[key] = 0;
    }

    CHECK(btree_context_validate(&tree) == 0);

    for (uint32_t key = NUM_KEYS - 1; key >= 60000; key--) {
        CHECK(btree_context_delete(&tree, key) == 1);
        present[key] = 0;
    }

    CHECK(btree_context_validate(&tree) == 0);
    check_contents(&tree);
    printf("PASS: Ascending and descending deletion\n");

    /* Persistence, including the free list. */
    uint32_t root_page_id = tree.root_page_id;
    uint32_t free_list_page_id = db.pager.free_list_page_id;

    CHECK(database_close(&db) == 0);
    CHECK(database_open(&db, TEST_DB) == 0);
    CHECK(db.pager.free_list_page_id == free_list_page_id);

    tree.db = &db;
    tree.root_page_id = root_page_id;
    CHECK(btree_context_validate(&tree) == 0);
    check_contents(&tree);
    printf("PASS: Tree and free list survive reopening\n");

    CHECK(database_close(&db) == 0);
    remove(TEST_DB);
    printf("\nALL B+ TREE DELETION TESTS PASSED!\n");

    return 0;
}
