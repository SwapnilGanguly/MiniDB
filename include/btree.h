#ifndef BTREE_H
#define BTREE_H

#include <stdint.h>
#include <stddef.h>

#include "database.h"

/* Page size used by the B+ Tree. */
#ifndef MINIDB_PAGE_SIZE
#define MINIDB_PAGE_SIZE 4096
#endif

/* ============================================================
 * B+ TREE CONSTANTS
 * ============================================================ */

#define BTREE_INTERNAL_NODE 0
#define BTREE_LEAF_NODE 1

#define BTREE_INVALID_PAGE_ID 0

#define BTREE_MAX_INTERNAL_KEYS 510
#define BTREE_MAX_LEAF_KEYS 408

/*
 * Minimum number of keys in a node other than the root. Splitting a full
 * internal node leaves 254 keys on the right, so that is its lower bound.
 */
#define BTREE_MIN_INTERNAL_KEYS 254
#define BTREE_MIN_LEAF_KEYS 204

/* Node header offsets */
#define BTREE_NODE_TYPE_OFFSET 0
#define BTREE_NUM_KEYS_OFFSET 1
#define BTREE_PARENT_PAGE_ID_OFFSET 3

/* Internal node offsets */
#define BTREE_INTERNAL_KEYS_OFFSET 7
#define BTREE_INTERNAL_CHILDREN_OFFSET 2047

/* Leaf node offsets */
#define BTREE_LEAF_NEXT_OFFSET 7
#define BTREE_LEAF_KEYS_OFFSET 11
#define BTREE_LEAF_LOCATIONS_OFFSET 1643

/* Node layout sizes */
#define BTREE_NODE_HEADER_SIZE 7
#define BTREE_RECORD_LOCATION_SIZE 6
#define BTREE_RESERVED_SIZE 5

/* ============================================================
 * RECORD LOCATION
 * ============================================================ */

typedef struct {
    uint32_t page_id;
    uint16_t slot_id;
} RecordLocation;

/* ============================================================
 * B+ TREE CONTEXT
 *
 * Each table will maintain its own B+ Tree root.
 * All trees share the same database file and pager.
 * ============================================================ */

typedef struct {
    Database *db;
    uint32_t root_page_id;
} BTree;

/* ============================================================
 * B+ TREE NODE STRUCTURES
 * ============================================================ */

typedef struct {
    uint8_t node_type;
    uint16_t num_keys;
    uint32_t parent_page_id;
} BTreeNodeHeader;

typedef struct {
    BTreeNodeHeader header;
    uint32_t keys[BTREE_MAX_INTERNAL_KEYS];
    uint32_t children[BTREE_MAX_INTERNAL_KEYS + 1];
} BTreeInternalNode;

typedef struct {
    BTreeNodeHeader header;
    uint32_t next_leaf_page_id;
    uint32_t keys[BTREE_MAX_LEAF_KEYS];
    RecordLocation locations[BTREE_MAX_LEAF_KEYS];
} BTreeLeafNode;

/* ============================================================
 * NODE INITIALIZATION
 * ============================================================ */

void btree_internal_node_init(
    BTreeInternalNode *node,
    uint32_t parent_page_id
);

void btree_leaf_node_init(
    BTreeLeafNode *node,
    uint32_t parent_page_id
);

/* ============================================================
 * NODE VALIDATION
 * ============================================================ */

int btree_internal_node_validate(
    const BTreeInternalNode *node
);

int btree_leaf_node_validate(
    const BTreeLeafNode *node
);

/* ============================================================
 * SERIALIZATION AND DESERIALIZATION
 * ============================================================ */

int btree_internal_node_serialize(
    const BTreeInternalNode *node,
    uint8_t *buffer
);

int btree_internal_node_deserialize(
    const uint8_t *buffer,
    BTreeInternalNode *node
);

int btree_leaf_node_serialize(
    const BTreeLeafNode *node,
    uint8_t *buffer
);

int btree_leaf_node_deserialize(
    const uint8_t *buffer,
    BTreeLeafNode *node
);

/* ============================================================
 * NODE SEARCH
 * ============================================================ */

int btree_internal_node_search(
    const BTreeInternalNode *node,
    uint32_t key,
    uint32_t *child_page_id
);

int btree_leaf_node_search(
    const BTreeLeafNode *node,
    uint32_t key,
    RecordLocation *location
);

/* ============================================================
 * PERSISTENT NODE OPERATIONS
 * ============================================================ */

int btree_write_internal_node(
    Pager *pager,
    uint32_t page_id,
    const BTreeInternalNode *node
);

int btree_read_internal_node(
    Pager *pager,
    uint32_t page_id,
    BTreeInternalNode *node
);

int btree_write_leaf_node(
    Pager *pager,
    uint32_t page_id,
    const BTreeLeafNode *node
);

int btree_read_leaf_node(
    Pager *pager,
    uint32_t page_id,
    BTreeLeafNode *node
);

/* ============================================================
 * LEAF NODE OPERATIONS
 * ============================================================ */

int btree_leaf_node_insert(
    BTreeLeafNode *node,
    uint32_t key,
    RecordLocation location
);

int btree_leaf_node_split(
    BTreeLeafNode *left,
    BTreeLeafNode *right,
    uint32_t new_right_page_id
);

int btree_leaf_node_split_with_entry(
    BTreeLeafNode *left,
    BTreeLeafNode *right,
    uint32_t new_right_page_id,
    uint32_t key,
    RecordLocation location
);

/* ============================================================
 * INTERNAL NODE OPERATIONS
 * ============================================================ */

int btree_internal_node_insert(
    BTreeInternalNode *node,
    uint32_t key,
    uint32_t right_child_page_id
);

int btree_internal_node_split(
    BTreeInternalNode *left,
    BTreeInternalNode *right,
    uint32_t *promoted_key
);

/* ============================================================
 * DATABASE-LEVEL B+ TREE OPERATIONS
 *
 * Original Day 2 implementation.
 * Preserved for backward compatibility.
 * ============================================================ */

int btree_initialize(Database *db);

int btree_search(
    Database *db,
    uint32_t key,
    RecordLocation *location
);

int btree_insert(
    Database *db,
    uint32_t key,
    RecordLocation location
);

int btree_range_search(
    Database *db,
    uint32_t start_key,
    uint32_t end_key,
    uint32_t *keys,
    RecordLocation *locations,
    size_t capacity,
    size_t *result_count
);

/* ============================================================
 * CONTEXT-BASED B+ TREE OPERATIONS
 *
 * Used for multi-table support.
 * Each BTree maintains an independent root page ID.
 * ============================================================ */

int btree_context_initialize(
    BTree *tree,
    Database *db
);

int btree_context_search(
    BTree *tree,
    uint32_t key,
    RecordLocation *location
);

int btree_context_insert(
    BTree *tree,
    uint32_t key,
    RecordLocation location
);

int btree_context_range_search(
    BTree *tree,
    uint32_t start_key,
    uint32_t end_key,
    uint32_t *keys,
    RecordLocation *locations,
    size_t capacity,
    size_t *result_count
);

/*
 * Delete a key, rebalancing the tree so that every node except the root
 * stays at least half full. Emptied pages go to the pager's free list.
 *
 * tree->root_page_id can change; the caller must persist it.
 *
 * Return values:
 *  1  -> Key deleted
 *  0  -> Key not found
 * -1  -> Error
 */
int btree_context_delete(BTree *tree, uint32_t key);

/*
 * Point an existing key at a different record location.
 * Returns 1 on success, 0 if the key does not exist, -1 on error.
 */
int btree_context_update_location(
    BTree *tree,
    uint32_t key,
    RecordLocation location
);

/*
 * Find the largest key in the tree.
 * Returns 0 on success, 1 if the tree is empty, -1 on error.
 */
int btree_context_max_key(BTree *tree, uint32_t *key);

/*
 * Check the structure of the whole tree: key order, separator bounds,
 * minimum occupancy, parent IDs, uniform leaf depth and leaf links.
 * Returns 0 if the tree is valid, -1 otherwise.
 */
int btree_context_validate(BTree *tree);

#endif /* BTREE_H */
