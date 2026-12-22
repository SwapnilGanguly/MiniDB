#include <string.h>

#include "btree.h"

/*
 * Initialize an empty internal node.
 *
 * All keys and child Page IDs are initially zero.
 */
void btree_internal_node_init(
    BTreeInternalNode *node,
    uint32_t parent_page_id
) {
    if (node == NULL) {
        return;
    }

    memset(node, 0, sizeof(BTreeInternalNode));

    node->header.node_type = BTREE_INTERNAL_NODE;
    node->header.num_keys = 0;
    node->header.parent_page_id = parent_page_id;
}

/*
 * Initialize an empty leaf node.
 *
 * Initially, the leaf has no keys and no next leaf.
 */
void btree_leaf_node_init(
    BTreeLeafNode *node,
    uint32_t parent_page_id
) {
    if (node == NULL) {
        return;
    }

    memset(node, 0, sizeof(BTreeLeafNode));

    node->header.node_type = BTREE_LEAF_NODE;
    node->header.num_keys = 0;
    node->header.parent_page_id = parent_page_id;

    node->next_leaf_page_id = BTREE_INVALID_PAGE_ID;
}

/*
 * Validate an internal node's basic metadata.
 *
 * Returns:
 *  0  -> Valid
 * -1  -> Invalid
 */
int btree_internal_node_validate(
    const BTreeInternalNode *node
) {
    if (node == NULL) {
        return -1;
    }

    if (node->header.node_type != BTREE_INTERNAL_NODE) {
        return -1;
    }

    if (node->header.num_keys > BTREE_MAX_INTERNAL_KEYS) {
        return -1;
    }

    return 0;
}

/*
 * Validate a leaf node's basic metadata.
 *
 * Returns:
 *  0  -> Valid
 * -1  -> Invalid
 */
int btree_leaf_node_validate(
    const BTreeLeafNode *node
) {
    if (node == NULL) {
        return -1;
    }

    if (node->header.node_type != BTREE_LEAF_NODE) {
        return -1;
    }

    if (node->header.num_keys > BTREE_MAX_LEAF_KEYS) {
        return -1;
    }

    return 0;
}

/*
 * Write a 16-bit integer in little-endian format.
 */
static inline void write_u16_le(
    uint8_t *buffer,
    uint16_t value
) {
    buffer[0] = (uint8_t)(value & 0xFF);
    buffer[1] = (uint8_t)((value >> 8) & 0xFF);
}

/*
 * Write a 32-bit integer in little-endian format.
 */
static inline void write_u32_le(
    uint8_t *buffer,
    uint32_t value
) {
    buffer[0] = (uint8_t)(value & 0xFF);
    buffer[1] = (uint8_t)((value >> 8) & 0xFF);
    buffer[2] = (uint8_t)((value >> 16) & 0xFF);
    buffer[3] = (uint8_t)((value >> 24) & 0xFF);
}

/*
 * Read a 16-bit integer in little-endian format.
 */
static inline uint16_t read_u16_le(
    const uint8_t *buffer
) {
    return (uint16_t)(
        buffer[0] |
        ((uint16_t)buffer[1] << 8)
    );
}

/*
 * Read a 32-bit integer in little-endian format.
 */
static inline uint32_t read_u32_le(
    const uint8_t *buffer
) {
    return
        (uint32_t)buffer[0] |
        ((uint32_t)buffer[1] << 8) |
        ((uint32_t)buffer[2] << 16) |
        ((uint32_t)buffer[3] << 24);
}

/*
 * Convert an internal node into a 4096-byte page buffer.
 */
int btree_internal_node_serialize(
    const BTreeInternalNode *node,
    uint8_t *buffer
) {
    if (node == NULL || buffer == NULL) {
        return -1;
    }

    if (btree_internal_node_validate(node) != 0) {
        return -1;
    }

    /* Clear the entire page buffer. */
    memset(buffer, 0, MINIDB_PAGE_SIZE);

    /* Serialize the node header. */
    buffer[BTREE_NODE_TYPE_OFFSET] = node->header.node_type;

    write_u16_le(
        buffer + BTREE_NUM_KEYS_OFFSET,
        node->header.num_keys
    );

    write_u32_le(
        buffer + BTREE_PARENT_PAGE_ID_OFFSET,
        node->header.parent_page_id
    );

    /* Serialize keys. */
    for (uint16_t i = 0; i < node->header.num_keys; i++) {
        write_u32_le(
            buffer + BTREE_INTERNAL_KEYS_OFFSET + i * 4,
            node->keys[i]
        );
    }

    /* Serialize child page IDs.
       An internal node with N keys has N + 1 children. */
    for (uint16_t i = 0; i <= node->header.num_keys; i++) {
        write_u32_le(
            buffer + BTREE_INTERNAL_CHILDREN_OFFSET + i * 4,
            node->children[i]
        );
    }

    return 0;
}

/*
 * Reconstruct an internal node from a 4096-byte page buffer.
 */
int btree_internal_node_deserialize(
    const uint8_t *buffer,
    BTreeInternalNode *node
) {
    if (buffer == NULL || node == NULL) {
        return -1;
    }

    /* Initialize the destination structure. */
    memset(node, 0, sizeof(BTreeInternalNode));

    /* Deserialize the node header. */
    node->header.node_type = buffer[BTREE_NODE_TYPE_OFFSET];

    node->header.num_keys = read_u16_le(
        buffer + BTREE_NUM_KEYS_OFFSET
    );

    node->header.parent_page_id = read_u32_le(
        buffer + BTREE_PARENT_PAGE_ID_OFFSET
    );

    /* Validate the reconstructed header. */
    if (btree_internal_node_validate(node) != 0) {
        return -1;
    }

    /* Deserialize keys. */
    for (uint16_t i = 0; i < node->header.num_keys; i++) {
        node->keys[i] = read_u32_le(
            buffer + BTREE_INTERNAL_KEYS_OFFSET + i * 4
        );
    }

    /* Deserialize child page IDs. */
    for (uint16_t i = 0; i <= node->header.num_keys; i++) {
        node->children[i] = read_u32_le(
            buffer + BTREE_INTERNAL_CHILDREN_OFFSET + i * 4
        );
    }

    return 0;
}

/*
 * Convert a leaf node into a 4096-byte page buffer.
 */
int btree_leaf_node_serialize(
    const BTreeLeafNode *node,
    uint8_t *buffer
) {
    if (node == NULL || buffer == NULL) {
        return -1;
    }

    if (btree_leaf_node_validate(node) != 0) {
        return -1;
    }

    /* Clear the entire page buffer. */
    memset(buffer, 0, MINIDB_PAGE_SIZE);

    /* Serialize the common node header. */
    buffer[BTREE_NODE_TYPE_OFFSET] = node->header.node_type;

    write_u16_le(
        buffer + BTREE_NUM_KEYS_OFFSET,
        node->header.num_keys
    );

    write_u32_le(
        buffer + BTREE_PARENT_PAGE_ID_OFFSET,
        node->header.parent_page_id
    );

    /* Serialize the next leaf page ID. */
    write_u32_le(
        buffer + BTREE_LEAF_NEXT_OFFSET,
        node->next_leaf_page_id
    );

    /* Serialize keys. */
    for (uint16_t i = 0; i < node->header.num_keys; i++) {
        write_u32_le(
            buffer + BTREE_LEAF_KEYS_OFFSET + i * 4,
            node->keys[i]
        );
    }

    /* Serialize record locations (6 bytes each). */
    for (uint16_t i = 0; i < node->header.num_keys; i++) {
        uint32_t offset =
            BTREE_LEAF_LOCATIONS_OFFSET +
            i * BTREE_RECORD_LOCATION_SIZE;

        write_u32_le(
            buffer + offset,
            node->locations[i].page_id
        );

        write_u16_le(
            buffer + offset + 4,
            node->locations[i].slot_id
        );
    }

    return 0;
}


/*
 * Reconstruct a leaf node from a 4096-byte page buffer.
 */
int btree_leaf_node_deserialize(
    const uint8_t *buffer,
    BTreeLeafNode *node
) {
    if (buffer == NULL || node == NULL) {
        return -1;
    }

    /* Initialize the destination structure. */
    memset(node, 0, sizeof(BTreeLeafNode));

    /* Deserialize the common node header. */
    node->header.node_type = buffer[BTREE_NODE_TYPE_OFFSET];

    node->header.num_keys = read_u16_le(
        buffer + BTREE_NUM_KEYS_OFFSET
    );

    node->header.parent_page_id = read_u32_le(
        buffer + BTREE_PARENT_PAGE_ID_OFFSET
    );

    /* Validate the reconstructed header. */
    if (btree_leaf_node_validate(node) != 0) {
        return -1;
    }

    /* Deserialize the next leaf page ID. */
    node->next_leaf_page_id = read_u32_le(
        buffer + BTREE_LEAF_NEXT_OFFSET
    );

    /* Deserialize keys. */
    for (uint16_t i = 0; i < node->header.num_keys; i++) {
        node->keys[i] = read_u32_le(
            buffer + BTREE_LEAF_KEYS_OFFSET + i * 4
        );
    }

    /* Deserialize record locations (6 bytes each). */
    for (uint16_t i = 0; i < node->header.num_keys; i++) {
        uint32_t offset =
            BTREE_LEAF_LOCATIONS_OFFSET +
            i * BTREE_RECORD_LOCATION_SIZE;

        node->locations[i].page_id = read_u32_le(
            buffer + offset
        );

        node->locations[i].slot_id = read_u16_le(
            buffer + offset + 4
        );
    }

    return 0;
}