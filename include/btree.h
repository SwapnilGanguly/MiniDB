#ifndef BTREE_H
#define BTREE_H

#include <stdint.h>
#include "common.h"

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

#endif
