#ifndef BTREE_H
#define BTREE_H

#include <stdint.h>
#include <stddef.h>
#include "common.h"
#include "pager.h"
#include "database.h"

/*
 * B+ Tree node types.
 */
#define BTREE_INTERNAL_NODE 0
#define BTREE_LEAF_NODE     1

/*
 * Page ID 0 is reserved to represent an invalid or absent page.
 */
#define BTREE_INVALID_PAGE_ID 0

/*
 * Maximum number of keys per node.
 *
 * Internal node:
 * Header       = 7 bytes
 * Keys         = 4 bytes each
 * Child IDs    = 4 bytes each
 *
 * 7 + 4K + 4(K + 1) <= 4096
 * Maximum K = 510
 *
 * Leaf node:
 * Header       = 11 bytes
 * Each entry   = 10 bytes
 *
 * 11 + 10K <= 4096
 * Maximum K = 408
 */
#define BTREE_MAX_INTERNAL_KEYS 510
#define BTREE_MAX_LEAF_KEYS     408

/* B+ Tree disk layout */

#define BTREE_NODE_TYPE_OFFSET          0
#define BTREE_NUM_KEYS_OFFSET           1
#define BTREE_PARENT_PAGE_ID_OFFSET     3

/* Internal node layout */
#define BTREE_INTERNAL_KEYS_OFFSET      7
#define BTREE_INTERNAL_CHILDREN_OFFSET   2047

/* Leaf node layout */
#define BTREE_LEAF_NEXT_OFFSET           7
#define BTREE_LEAF_KEYS_OFFSET           11
#define BTREE_LEAF_LOCATIONS_OFFSET      1643

/* Serialized field sizes */
#define BTREE_NODE_HEADER_SIZE           7
#define BTREE_RECORD_LOCATION_SIZE       6
#define BTREE_RESERVED_SIZE              5

_Static_assert(
    BTREE_INTERNAL_CHILDREN_OFFSET +
    (BTREE_MAX_INTERNAL_KEYS + 1) * sizeof(uint32_t) +
    BTREE_RESERVED_SIZE == MINIDB_PAGE_SIZE,
    "Internal node disk layout is incorrect"
);

_Static_assert(
    BTREE_LEAF_LOCATIONS_OFFSET +
    BTREE_MAX_LEAF_KEYS * BTREE_RECORD_LOCATION_SIZE +
    BTREE_RESERVED_SIZE == MINIDB_PAGE_SIZE,
    "Leaf node disk layout is incorrect"
);

/*
 * Location of a record inside a slotted page.
 */
typedef struct {
    uint32_t page_id;
    uint16_t slot_id;
} RecordLocation;

/*
 * Common header shared by both node types.
 */
typedef struct {
    uint8_t node_type;
    uint16_t num_keys;
    uint32_t parent_page_id;
} BTreeNodeHeader;

/*
 * Internal node.
 *
 * Contains:
 * - Search keys
 * - Child page IDs
 *
 * Number of children = Number of keys + 1.
 */
typedef struct {
    BTreeNodeHeader header;

    uint32_t keys[BTREE_MAX_INTERNAL_KEYS];

    uint32_t children[BTREE_MAX_INTERNAL_KEYS + 1];
} BTreeInternalNode;

/*
 * Leaf node.
 *
 * Contains:
 * - Search keys
 * - Corresponding record locations
 * - Page ID of the next leaf node
 */
typedef struct {
    BTreeNodeHeader header;

    uint32_t next_leaf_page_id;

    uint32_t keys[BTREE_MAX_LEAF_KEYS];

    RecordLocation locations[BTREE_MAX_LEAF_KEYS];
} BTreeLeafNode;

/*
 * Initialize B+ Tree nodes.
 */
void btree_internal_node_init(
    BTreeInternalNode *node,
    uint32_t parent_page_id
);

void btree_leaf_node_init(
    BTreeLeafNode *node,
    uint32_t parent_page_id
);

/*
 * Validate B+ Tree nodes.
 * Returns 0 if valid, -1 otherwise.
 */
int btree_internal_node_validate(
    const BTreeInternalNode *node
);

int btree_leaf_node_validate(
    const BTreeLeafNode *node
);

/*
 * Serialize and deserialize internal nodes.
 * Returns 0 on success, -1 on failure.
 */
int btree_internal_node_serialize(
    const BTreeInternalNode *node,
    uint8_t *buffer
);

int btree_internal_node_deserialize(
    const uint8_t *buffer,
    BTreeInternalNode *node
);

/*
 * Serialize and deserialize leaf nodes.
 * Returns 0 on success, -1 on failure.
 */
int btree_leaf_node_serialize(
    const BTreeLeafNode *node,
    uint8_t *buffer
);

int btree_leaf_node_deserialize(
    const uint8_t *buffer,
    BTreeLeafNode *node
);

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

/*
 * Persistent B+ Tree node operations.
 *
 * Returns 0 on success, -1 on failure.
 */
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


/*
 * Initialize an empty B+ Tree by creating its root leaf.
 * Returns 0 on success, -1 on failure.
 */
int btree_initialize(Database *db);

/*
 * Search for a key in the B+ Tree.
 *
 * Returns:
 *  0 -> Key found
 *  1 -> Key not found
 * -1 -> Error
 */
int btree_search(
    Database *db,
    uint32_t key,
    RecordLocation *location
);

/*
 * Insert a key and its record location into the B+ Tree.
 *
 * Returns:
 *  0 -> Success
 * -1 -> Error or duplicate key
 */
int btree_insert(
    Database *db,
    uint32_t key,
    RecordLocation location
);

/*
 * Insert a key and its record location into a leaf node.
 *
 * Returns:
 *  0 -> Success
 * -1 -> Invalid input, duplicate key, or full leaf
 */
int btree_leaf_node_insert(
    BTreeLeafNode *node,
    uint32_t key,
    RecordLocation location
);

/*
 * Splits a full leaf node into two leaves.
 *
 * The original node becomes the left leaf.
 * The new node receives the right half.
 *
 * Returns 0 on success, -1 on failure.
 */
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


/*
 * Retrieve keys in the inclusive range [start_key, end_key].
 *
 * Results are written in ascending order, up to capacity entries.
 * keys and locations must each point to arrays of at least capacity
 * elements. result_count receives the number of entries written.
 *
 * Returns 0 on success, -1 on invalid input or I/O/corruption error.
 */
int btree_range_search(
    Database *db,
    uint32_t start_key,
    uint32_t end_key,
    uint32_t *keys,
    RecordLocation *locations,
    size_t capacity,
    size_t *result_count
);

#endif