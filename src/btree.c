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

int btree_internal_node_search(
    const BTreeInternalNode *node,
    uint32_t key,
    uint32_t *child_page_id
) {
    if (node == NULL || child_page_id == NULL) {
        return 0;
    }

    if (btree_internal_node_validate(node) != 0) {
        return 0;
    }

    uint16_t low = 0;
    uint16_t high = node->header.num_keys;

    // Find the first key greater than the search key.
    while (low < high) {
        uint16_t mid = low + (high - low) / 2;

        if (key < node->keys[mid]) {
            high = mid;
        } else {
            low = mid + 1;
        }
    }

    // The resulting index identifies the child.
    *child_page_id = node->children[low];

    return 1;
}

int btree_leaf_node_search(
    const BTreeLeafNode *node,
    uint32_t key,
    RecordLocation *location
) {
    if (node == NULL || location == NULL) {
        return -1;
    }

    if (btree_leaf_node_validate(node) != 0) {
        return -1;
    }

    uint16_t low = 0;
    uint16_t high = node->header.num_keys;

    // Binary search for the exact key.
    while (low < high) {
        uint16_t mid = low + (high - low) / 2;

        if (node->keys[mid] == key) {
            *location = node->locations[mid];
            return 0;
        }

        if (node->keys[mid] < key) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    // Key was not found.
    return -1;
}

/*
 * Write an internal B+ Tree node to a database page.
 */
int btree_write_internal_node(
    Pager *pager,
    uint32_t page_id,
    const BTreeInternalNode *node
) {
    if (pager == NULL || node == NULL || page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    uint8_t buffer[MINIDB_PAGE_SIZE];

    /* Serialize the node into a page-sized buffer. */
    if (btree_internal_node_serialize(node, buffer) != 0) {
        return -1;
    }

    /* Write the serialized page to disk. */
    if (pager_write_page(pager, page_id, buffer) != 0) {
        return -1;
    }

    return 0;
}

/*
 * Read an internal B+ Tree node from a database page.
 */
int btree_read_internal_node(
    Pager *pager,
    uint32_t page_id,
    BTreeInternalNode *node
) {
    if (pager == NULL || node == NULL || page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    /* The node is decoded directly from the buffer pool. */
    const uint8_t *data = pager_pin_page(pager, page_id);

    if (data == NULL) {
        return -1;
    }

    int result = btree_internal_node_deserialize(data, node);

    if (pager_unpin_page(pager, page_id) != 0) {
        return -1;
    }

    return result;
}

/*
 * Write a leaf B+ Tree node to a database page.
 */
int btree_write_leaf_node(
    Pager *pager,
    uint32_t page_id,
    const BTreeLeafNode *node
) {
    if (pager == NULL || node == NULL || page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    uint8_t buffer[MINIDB_PAGE_SIZE];

    /* Serialize the node into a page-sized buffer. */
    if (btree_leaf_node_serialize(node, buffer) != 0) {
        return -1;
    }

    /* Write the serialized page to disk. */
    if (pager_write_page(pager, page_id, buffer) != 0) {
        return -1;
    }

    return 0;
}

/*
 * Read a leaf B+ Tree node from a database page.
 */
int btree_read_leaf_node(
    Pager *pager,
    uint32_t page_id,
    BTreeLeafNode *node
) {
    if (pager == NULL || node == NULL || page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    /* The node is decoded directly from the buffer pool. */
    const uint8_t *data = pager_pin_page(pager, page_id);

    if (data == NULL) {
        return -1;
    }

    int result = btree_leaf_node_deserialize(data, node);

    if (pager_unpin_page(pager, page_id) != 0) {
        return -1;
    }

    return result;
}

/*
 * Creates the initial root leaf node of an empty B+ Tree.
 */
int btree_initialize(Database *db) {

    if (db == NULL || db->pager.file == NULL) {
        return -1;
    }

    /* Do not overwrite an existing tree. */
    if (db->root_page_id != BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    uint32_t root_page_id;

    /* Allocate a new database page for the root leaf. */
    if (pager_allocate_page(&db->pager, &root_page_id) != 0) {
        return -1;
    }

    BTreeLeafNode root;

    /* Initialize an empty root leaf. */
    btree_leaf_node_init(&root, BTREE_INVALID_PAGE_ID);

    /* Persist the root leaf to its allocated page. */
    if (btree_write_leaf_node(
            &db->pager,
            root_page_id,
            &root) != 0) {
        return -1;
    }

    /* Store its Page ID in the database header. */
    if (database_set_root_page_id(db, root_page_id) != 0) {
        return -1;
    }

    return 0;
}

/*
 * Searches the B+ Tree, starting from the root page.
 */
int btree_search(
    Database *db,
    uint32_t key,
    RecordLocation *location
) {
    if (db == NULL ||
        db->pager.file == NULL ||
        location == NULL) {
        return -1;
    }

    /* An empty tree has no root. */
    if (db->root_page_id == BTREE_INVALID_PAGE_ID) {
        return 1;
    }

    uint32_t current_page_id = db->root_page_id;

    /*
     * Each iteration moves down one level.
     * The page-count limit protects against cycles or corrupt pointers.
     */
    for (uint32_t steps = 0;
         steps < db->pager.page_count;
         steps++) {

        if (current_page_id == BTREE_INVALID_PAGE_ID ||
            current_page_id >= db->pager.page_count) {
            return -1;
        }

        uint8_t buffer[MINIDB_PAGE_SIZE];

        if (pager_read_page(
                &db->pager,
                current_page_id,
                buffer) != 0) {
            return -1;
        }

        uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

        /*
         * Case 1: Internal node.
         * Find the correct child and continue traversal.
         */
        if (node_type == BTREE_INTERNAL_NODE) {

            BTreeInternalNode node;

            if (btree_internal_node_deserialize(
                    buffer,
                    &node) != 0) {
                return -1;
            }

            uint32_t child_page_id;

            if (btree_internal_node_search(
                    &node,
                    key,
                    &child_page_id) != 1) {
                return -1;
            }

            if (child_page_id == BTREE_INVALID_PAGE_ID ||
                child_page_id >= db->pager.page_count) {
                return -1;
            }

            current_page_id = child_page_id;
        }

        /*
         * Case 2: Leaf node.
         * Search for the exact key.
         */
        else if (node_type == BTREE_LEAF_NODE) {

            BTreeLeafNode node;

            if (btree_leaf_node_deserialize(
                    buffer,
                    &node) != 0) {
                return -1;
            }

            if (btree_leaf_node_search(
                    &node,
                    key,
                    location) == 0) {
                return 0;
            }

            return 1;
        }

        /* Unknown node type indicates a corrupt page. */
        else {
            return -1;
        }
    }

    /* Traversal exceeded the maximum possible tree depth. */
    return -1;
}

/*
 * Insert a key and its record location into a leaf node.
 *
 * Keys are maintained in ascending order.
 * Duplicate keys are rejected.
 */
int btree_leaf_node_insert(
    BTreeLeafNode *node,
    uint32_t key,
    RecordLocation location
) {
    if (node == NULL) {
        return -1;
    }

    if (btree_leaf_node_validate(node) != 0) {
        return -1;
    }

    uint16_t count = node->header.num_keys;

    /* Reject insertion when the leaf is full. */
    if (count >= BTREE_MAX_LEAF_KEYS) {
        return -1;
    }

    /* Find the correct insertion position. */
    uint16_t position = 0;

    while (position < count && node->keys[position] < key) {
        position++;
    }

    /* Reject duplicate keys. */
    if (position < count && node->keys[position] == key) {
        return -1;
    }

    /*
     * Shift existing entries one position to the right.
     * Keys and record locations must remain aligned.
     */
    for (uint16_t i = count; i > position; i--) {
        node->keys[i] = node->keys[i - 1];
        node->locations[i] = node->locations[i - 1];
    }

    /* Insert the new entry. */
    node->keys[position] = key;
    node->locations[position] = location;

    node->header.num_keys++;

    return 0;
}

/*
 * Splits a full leaf node into two leaves.
 *
 * The original leaf becomes the left leaf.
 * The right leaf receives the remaining entries.
 *
 * The caller is responsible for allocating the right page
 * and persisting both nodes.
 */
int btree_leaf_node_split(
    BTreeLeafNode *left,
    BTreeLeafNode *right,
    uint32_t new_right_page_id
) {
    if (left == NULL || right == NULL) {
        return -1;
    }

    if (left == right ||
        new_right_page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    if (btree_leaf_node_validate(left) != 0) {
        return -1;
    }

    if (left->header.num_keys != BTREE_MAX_LEAF_KEYS) {
        return -1;
    }

    /*
     * Preserve the original sibling pointer.
     * The new right leaf will point to the old next leaf.
     */
    uint32_t old_next = left->next_leaf_page_id;

    /*
     * Initialize the new right leaf with the same parent.
     */
    btree_leaf_node_init(
        right,
        left->header.parent_page_id
    );

    /*
     * Split 408 entries into two halves:
     * Left: 204 entries
     * Right: 204 entries
     */
    uint16_t split_index = BTREE_MAX_LEAF_KEYS / 2;

    uint16_t right_count =
        BTREE_MAX_LEAF_KEYS - split_index;

    /*
     * Move the upper half into the right leaf.
     */
    for (uint16_t i = 0; i < right_count; i++) {
        right->keys[i] = left->keys[split_index + i];

        right->locations[i] =
            left->locations[split_index + i];
    }

    right->header.num_keys = right_count;

    /*
     * Update the left leaf.
     */
    left->header.num_keys = split_index;

    /*
     * Link the two leaves.
     */
    right->next_leaf_page_id = old_next;
    left->next_leaf_page_id = new_right_page_id;

    return 0;
}

int btree_leaf_node_split_with_entry(
    BTreeLeafNode *left,
    BTreeLeafNode *right,
    uint32_t new_right_page_id,
    uint32_t key,
    RecordLocation location
) {
    if (left == NULL || right == NULL ||
        left == right ||
        new_right_page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    if (btree_leaf_node_validate(left) != 0 ||
        left->header.num_keys != BTREE_MAX_LEAF_KEYS) {
        return -1;
    }

    // Check for duplicate keys before modifying anything.
    for (uint16_t i = 0; i < BTREE_MAX_LEAF_KEYS; i++) {
        if (left->keys[i] == key) {
            return -1;
        }
    }

    // Temporary arrays to hold all 409 entries in sorted order.
    uint32_t keys[BTREE_MAX_LEAF_KEYS + 1];
    RecordLocation locations[BTREE_MAX_LEAF_KEYS + 1];

    uint16_t i = 0;
    uint16_t j = 0;
    uint16_t position = 0;

    // Merge the incoming entry with the existing sorted entries.
    while (i < BTREE_MAX_LEAF_KEYS) {
        if (position == 0 && key < left->keys[i]) {
            keys[j] = key;
            locations[j] = location;
            j++;
            position = 1;
        }

        keys[j] = left->keys[i];
        locations[j] = left->locations[i];

        i++;
        j++;
    }

    // Incoming key is larger than every existing key.
    if (position == 0) {
        keys[j] = key;
        locations[j] = location;
    }

    // Prepare temporary nodes before modifying the originals.
    BTreeLeafNode new_left;
    BTreeLeafNode new_right;

    uint32_t old_next = left->next_leaf_page_id;
    uint32_t parent = left->header.parent_page_id;

    btree_leaf_node_init(&new_left, parent);
    btree_leaf_node_init(&new_right, parent);

    uint16_t split_index = (BTREE_MAX_LEAF_KEYS + 1) / 2;

    // Populate the left node.
    for (uint16_t k = 0; k < split_index; k++) {
        new_left.keys[k] = keys[k];
        new_left.locations[k] = locations[k];
    }

    new_left.header.num_keys = split_index;

    // Populate the right node.
    uint16_t right_count = BTREE_MAX_LEAF_KEYS + 1 - split_index;

    for (uint16_t k = 0; k < right_count; k++) {
        new_right.keys[k] = keys[split_index + k];
        new_right.locations[k] = locations[split_index + k];
    }

    new_right.header.num_keys = right_count;

    // Update sibling pointers.
    new_left.next_leaf_page_id = new_right_page_id;
    new_right.next_leaf_page_id = old_next;

    // Commit the changes.
    *left = new_left;
    *right = new_right;

    return 0;
}

int btree_internal_node_insert(
    BTreeInternalNode *node,
    uint32_t key,
    uint32_t right_child_page_id
) {
    if (node == NULL ||
        right_child_page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    if (btree_internal_node_validate(node) != 0) {
        return -1;
    }

    uint16_t count = node->header.num_keys;

    // Internal node must have space for another key.
    if (count >= BTREE_MAX_INTERNAL_KEYS) {
        return -1;
    }

    // Find the sorted insertion position.
    uint16_t position = 0;

    while (position < count && node->keys[position] < key) {
        position++;
    }

    // Reject duplicate separator keys.
    if (position < count && node->keys[position] == key) {
        return -1;
    }

    /*
     * Shift keys to make room.
     * The new key separates the existing left child
     * from the new right child.
     */
    for (uint16_t i = count; i > position; i--) {
        node->keys[i] = node->keys[i - 1];
    }

    /*
     * Shift child pointers.
     * The right child of the inserted separator
     * must occupy position + 1.
     */
    for (uint16_t i = count + 1; i > position + 1; i--) {
        node->children[i] = node->children[i - 1];
    }

    node->keys[position] = key;
    node->children[position + 1] = right_child_page_id;

    node->header.num_keys++;

    return 0;
}

int btree_internal_node_split(
    BTreeInternalNode *left,
    BTreeInternalNode *right,
    uint32_t *promoted_key
) {
    if (left == NULL || right == NULL ||
        promoted_key == NULL || left == right) {
        return -1;
    }

    if (btree_internal_node_validate(left) != 0 ||
        left->header.num_keys != BTREE_MAX_INTERNAL_KEYS) {
        return -1;
    }

    /*
     * 510 keys:
     * Left:      255 keys
     * Promoted:  1 key
     * Right:     254 keys
     */
    uint16_t middle = BTREE_MAX_INTERNAL_KEYS / 2;

    uint32_t median_key = left->keys[middle];

    BTreeInternalNode new_left;
    BTreeInternalNode new_right;

    uint32_t parent_page_id = left->header.parent_page_id;

    btree_internal_node_init(&new_left, parent_page_id);
    btree_internal_node_init(&new_right, parent_page_id);

    // Copy keys greater than the promoted key.
    uint16_t right_key_count =
        BTREE_MAX_INTERNAL_KEYS - middle - 1;

    for (uint16_t i = 0; i < right_key_count; i++) {
        new_right.keys[i] = left->keys[middle + 1 + i];
    }

    // Copy the corresponding right-side child pointers.
    for (uint16_t i = 0; i <= right_key_count; i++) {
        new_right.children[i] = left->children[middle + 1 + i];
    }

    new_right.header.num_keys = right_key_count;

    // Keep keys and children smaller than the promoted key.
    for (uint16_t i = 0; i < middle; i++) {
        new_left.keys[i] = left->keys[i];
    }

    for (uint16_t i = 0; i <= middle; i++) {
        new_left.children[i] = left->children[i];
    }

    new_left.header.num_keys = middle;

    // Commit the split.
    *left = new_left;
    *right = new_right;
    *promoted_key = median_key;

    return 0;
}

static int btree_update_child_parent(
    Database *db,
    uint32_t child_page_id,
    uint32_t parent_page_id
) {
    if (db == NULL ||
        child_page_id == BTREE_INVALID_PAGE_ID ||
        child_page_id >= db->pager.page_count) {
        return -1;
    }

    uint8_t buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(
            &db->pager,
            child_page_id,
            buffer) != 0) {
        return -1;
    }

    uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

    if (node_type == BTREE_LEAF_NODE) {
        BTreeLeafNode leaf;

        if (btree_leaf_node_deserialize(buffer, &leaf) != 0) {
            return -1;
        }

        leaf.header.parent_page_id = parent_page_id;

        return btree_write_leaf_node(
            &db->pager,
            child_page_id,
            &leaf
        );
    }

    if (node_type == BTREE_INTERNAL_NODE) {
        BTreeInternalNode internal;

        if (btree_internal_node_deserialize(buffer, &internal) != 0) {
            return -1;
        }

        internal.header.parent_page_id = parent_page_id;

        return btree_write_internal_node(
            &db->pager,
            child_page_id,
            &internal
        );
    }

    return -1;
}

static int btree_split_child(
    Database *db,
    uint32_t parent_page_id,
    BTreeInternalNode *parent,
    uint16_t child_index
) {
    if (db == NULL || parent == NULL ||
        child_index > parent->header.num_keys ||
        parent->header.num_keys >= BTREE_MAX_INTERNAL_KEYS) {
        return -1;
    }

    uint32_t child_page_id = parent->children[child_index];
    uint32_t right_page_id;

    if (child_page_id == BTREE_INVALID_PAGE_ID ||
        pager_allocate_page(&db->pager, &right_page_id) != 0) {
        return -1;
    }

    uint8_t buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(&db->pager, child_page_id, buffer) != 0) {
        return -1;
    }

    uint32_t separator;

    if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_LEAF_NODE) {
        BTreeLeafNode left;
        BTreeLeafNode right;

        if (btree_leaf_node_deserialize(buffer, &left) != 0 ||
            left.header.num_keys != BTREE_MAX_LEAF_KEYS ||
            btree_leaf_node_split(
                &left, &right, right_page_id) != 0) {
            return -1;
        }

        separator = right.keys[0];

        if (btree_write_leaf_node(
                &db->pager, child_page_id, &left) != 0 ||
            btree_write_leaf_node(
                &db->pager, right_page_id, &right) != 0) {
            return -1;
        }
    } else if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_INTERNAL_NODE) {
        BTreeInternalNode left;
        BTreeInternalNode right;

        if (btree_internal_node_deserialize(buffer, &left) != 0 ||
            left.header.num_keys != BTREE_MAX_INTERNAL_KEYS ||
            btree_internal_node_split(
                &left, &right, &separator) != 0) {
            return -1;
        }

        left.header.parent_page_id = parent_page_id;
        right.header.parent_page_id = parent_page_id;

        /* The children moved to the right node need new parent IDs. */
        for (uint16_t i = 0; i <= right.header.num_keys; i++) {
            if (btree_update_child_parent(
                    db,
                    right.children[i],
                    right_page_id) != 0) {
                return -1;
            }
        }

        if (btree_write_internal_node(
                &db->pager, child_page_id, &left) != 0 ||
            btree_write_internal_node(
                &db->pager, right_page_id, &right) != 0) {
            return -1;
        }
    } else {
        return -1;
    }

    if (btree_internal_node_insert(
            parent, separator, right_page_id) != 0) {
        return -1;
    }

    return btree_write_internal_node(
        &db->pager, parent_page_id, parent
    );
}

static int btree_split_root(Database *db) {
    if (db == NULL ||
        db->root_page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    uint32_t old_root_id = db->root_page_id;
    uint32_t right_page_id;
    uint32_t new_root_id;

    if (pager_allocate_page(&db->pager, &right_page_id) != 0 ||
        pager_allocate_page(&db->pager, &new_root_id) != 0) {
        return -1;
    }

    uint8_t buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(&db->pager, old_root_id, buffer) != 0) {
        return -1;
    }

    uint32_t separator;
    uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

    if (node_type == BTREE_LEAF_NODE) {
        BTreeLeafNode left;
        BTreeLeafNode right;

        if (btree_leaf_node_deserialize(buffer, &left) != 0 ||
            left.header.num_keys != BTREE_MAX_LEAF_KEYS ||
            btree_leaf_node_split(
                &left, &right, right_page_id) != 0) {
            return -1;
        }

        separator = right.keys[0];

        left.header.parent_page_id = new_root_id;
        right.header.parent_page_id = new_root_id;

        if (btree_write_leaf_node(
                &db->pager, old_root_id, &left) != 0 ||
            btree_write_leaf_node(
                &db->pager, right_page_id, &right) != 0) {
            return -1;
        }
    } else if (node_type == BTREE_INTERNAL_NODE) {
        BTreeInternalNode left;
        BTreeInternalNode right;

        if (btree_internal_node_deserialize(buffer, &left) != 0 ||
            left.header.num_keys != BTREE_MAX_INTERNAL_KEYS ||
            btree_internal_node_split(
                &left, &right, &separator) != 0) {
            return -1;
        }

        left.header.parent_page_id = new_root_id;
        right.header.parent_page_id = new_root_id;

        /* Children moved to the right node now belong to that node. */
        for (uint16_t i = 0; i <= right.header.num_keys; i++) {
            if (btree_update_child_parent(
                    db, right.children[i], right_page_id) != 0) {
                return -1;
            }
        }

        if (btree_write_internal_node(
                &db->pager, old_root_id, &left) != 0 ||
            btree_write_internal_node(
                &db->pager, right_page_id, &right) != 0) {
            return -1;
        }
    } else {
        return -1;
    }

    BTreeInternalNode new_root;
    btree_internal_node_init(&new_root, BTREE_INVALID_PAGE_ID);

    new_root.header.num_keys = 1;
    new_root.keys[0] = separator;
    new_root.children[0] = old_root_id;
    new_root.children[1] = right_page_id;

    if (btree_write_internal_node(
            &db->pager, new_root_id, &new_root) != 0 ||
        database_set_root_page_id(db, new_root_id) != 0) {
        return -1;
    }

    return 0;
}

/*
 * Insert a key into the B+ Tree using top-down splitting.
 *
 * A full child is split before descending into it. This guarantees
 * that the leaf reached at the end of traversal has free space.
 */
int btree_insert(
    Database *db,
    uint32_t key,
    RecordLocation location
) {
    if (db == NULL || db->pager.file == NULL ||
        db->root_page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    /* Reject duplicates before changing any pages. */
    RecordLocation existing_location;

    int search_result = btree_search(
        db, key, &existing_location
    );

    if (search_result == 0) {
        return -1;
    }

    if (search_result != 1) {
        return -1;
    }

    /* A full root must be split before traversal begins. */
    uint8_t root_buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(
            &db->pager, db->root_page_id, root_buffer) != 0) {
        return -1;
    }

    uint8_t root_type = root_buffer[BTREE_NODE_TYPE_OFFSET];
    int root_is_full = 0;

    if (root_type == BTREE_LEAF_NODE) {
        BTreeLeafNode root;

        if (btree_leaf_node_deserialize(root_buffer, &root) != 0) {
            return -1;
        }

        root_is_full =
            root.header.num_keys == BTREE_MAX_LEAF_KEYS;
    } else if (root_type == BTREE_INTERNAL_NODE) {
        BTreeInternalNode root;

        if (btree_internal_node_deserialize(root_buffer, &root) != 0) {
            return -1;
        }

        root_is_full =
            root.header.num_keys == BTREE_MAX_INTERNAL_KEYS;
    } else {
        return -1;
    }

    if (root_is_full && btree_split_root(db) != 0) {
        return -1;
    }

    uint32_t current_page_id = db->root_page_id;

    for (uint32_t steps = 0;
         steps < db->pager.page_count;
         steps++) {
        uint8_t buffer[MINIDB_PAGE_SIZE];

        if (current_page_id == BTREE_INVALID_PAGE_ID ||
            current_page_id >= db->pager.page_count ||
            pager_read_page(
                &db->pager, current_page_id, buffer) != 0) {
            return -1;
        }

        uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

        if (node_type == BTREE_LEAF_NODE) {
            BTreeLeafNode leaf;

            if (btree_leaf_node_deserialize(buffer, &leaf) != 0 ||
                leaf.header.num_keys >= BTREE_MAX_LEAF_KEYS) {
                return -1;
            }

            if (btree_leaf_node_insert(&leaf, key, location) != 0) {
                return -1;
            }

            return btree_write_leaf_node(
                &db->pager, current_page_id, &leaf
            );
        }

        if (node_type != BTREE_INTERNAL_NODE) {
            return -1;
        }

        BTreeInternalNode parent;

        if (btree_internal_node_deserialize(buffer, &parent) != 0) {
            return -1;
        }

        /* Select the child; equality routes to the right child. */
        uint16_t child_index = 0;

        while (child_index < parent.header.num_keys &&
               key >= parent.keys[child_index]) {
            child_index++;
        }

        uint32_t child_page_id = parent.children[child_index];

        if (child_page_id == BTREE_INVALID_PAGE_ID ||
            child_page_id >= db->pager.page_count) {
            return -1;
        }

        uint8_t child_buffer[MINIDB_PAGE_SIZE];

        if (pager_read_page(
                &db->pager, child_page_id, child_buffer) != 0) {
            return -1;
        }

        uint8_t child_type = child_buffer[BTREE_NODE_TYPE_OFFSET];
        int child_is_full = 0;

        if (child_type == BTREE_LEAF_NODE) {
            BTreeLeafNode child;

            if (btree_leaf_node_deserialize(
                    child_buffer, &child) != 0) {
                return -1;
            }

            child_is_full =
                child.header.num_keys == BTREE_MAX_LEAF_KEYS;
        } else if (child_type == BTREE_INTERNAL_NODE) {
            BTreeInternalNode child;

            if (btree_internal_node_deserialize(
                    child_buffer, &child) != 0) {
                return -1;
            }

            child_is_full =
                child.header.num_keys == BTREE_MAX_INTERNAL_KEYS;
        } else {
            return -1;
        }

        if (child_is_full) {
            if (btree_split_child(
                    db, current_page_id, &parent, child_index) != 0) {
                return -1;
            }

            /*
             * The split inserted a separator into parent.
             * Recompute the child index because the target may
             * now belong to the newly created right sibling.
             */
            child_index = 0;

            while (child_index < parent.header.num_keys &&
                   key >= parent.keys[child_index]) {
                child_index++;
            }

            child_page_id = parent.children[child_index];
        }

        current_page_id = child_page_id;
    }

    /* Traversal exceeded the maximum possible tree depth. */
    return -1;
}


/*
 * Find all entries in the inclusive key range [start_key, end_key].
 *
 * First descend to the leaf that could contain start_key. Then scan
 * that leaf and follow the linked-leaf pointers until end_key is passed.
 * The caller supplies bounded output arrays; at most capacity entries
 * are returned.
 */
int btree_range_search(
    Database *db,
    uint32_t start_key,
    uint32_t end_key,
    uint32_t *keys,
    RecordLocation *locations,
    size_t capacity,
    size_t *result_count
) {
    if (result_count == NULL) {
        return -1;
    }

    *result_count = 0;

    if (db == NULL || db->pager.file == NULL ||
        (capacity > 0 && (keys == NULL || locations == NULL))) {
        return -1;
    }

    if (start_key > end_key || capacity == 0) {
        return 0;
    }

    if (db->root_page_id == BTREE_INVALID_PAGE_ID) {
        return 0;
    }

    /* Descend to the leaf that may contain the lower bound. */
    uint32_t current_page_id = db->root_page_id;

    for (uint32_t steps = 0; steps < db->pager.page_count; steps++) {
        if (current_page_id == BTREE_INVALID_PAGE_ID ||
            current_page_id >= db->pager.page_count) {
            return -1;
        }

        uint8_t buffer[MINIDB_PAGE_SIZE];

        if (pager_read_page(
                &db->pager, current_page_id, buffer) != 0) {
            return -1;
        }

        uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

        if (node_type == BTREE_INTERNAL_NODE) {
            BTreeInternalNode internal;

            if (btree_internal_node_deserialize(buffer, &internal) != 0) {
                return -1;
            }

            uint32_t child_page_id;

            if (btree_internal_node_search(
                    &internal, start_key, &child_page_id) != 1) {
                return -1;
            }

            current_page_id = child_page_id;
            continue;
        }

        if (node_type == BTREE_LEAF_NODE) {
            break;
        }

        return -1;
    }

    /* Scan this leaf and its right siblings. */
    for (uint32_t visited = 0;
         visited < db->pager.page_count;
         visited++) {
        if (current_page_id == BTREE_INVALID_PAGE_ID ||
            current_page_id >= db->pager.page_count) {
            return -1;
        }

        BTreeLeafNode leaf;

        if (btree_read_leaf_node(
                &db->pager, current_page_id, &leaf) != 0) {
            return -1;
        }

        /* Find the first key >= start_key in the first leaf. */
        uint16_t index = 0;

        while (index < leaf.header.num_keys &&
               leaf.keys[index] < start_key) {
            index++;
        }

        for (; index < leaf.header.num_keys; index++) {
            uint32_t current_key = leaf.keys[index];

            if (current_key > end_key) {
                return 0;
            }

            if (*result_count == capacity) {
                return 0;
            }

            keys[*result_count] = current_key;
            locations[*result_count] = leaf.locations[index];
            (*result_count)++;
        }

        if (leaf.next_leaf_page_id == BTREE_INVALID_PAGE_ID) {
            return 0;
        }

        current_page_id = leaf.next_leaf_page_id;
    }

    /* Too many leaf hops usually indicates a sibling-pointer cycle. */
    return -1;
}

/*
 * Initialize an independent B+ Tree context.
 *
 * The tree shares the database pager but maintains
 * its own root page ID.
 */
int btree_context_initialize(BTree *tree, Database *db)
{
    if (tree == NULL || db == NULL) {
        return 0;
    }

    tree->db = db;

    uint32_t root_page_id;

    if (pager_allocate_page(&db->pager, &root_page_id) != 0) {
        return 0;
    }

    BTreeLeafNode root;

    btree_leaf_node_init(&root, BTREE_INVALID_PAGE_ID);

    if (btree_write_leaf_node(&db->pager, root_page_id, &root) != 0) {
        return 0;
    }

    tree->root_page_id = root_page_id;

    return 1;
}

/*
 * Search an independent B+ Tree context.
 *
 * Return values:
 *  0  -> Key found
 *  1  -> Key not found
 * -1  -> Error
 */
int btree_context_search(
    BTree *tree,
    uint32_t key,
    RecordLocation *location
) {
    if (tree == NULL ||
        tree->db == NULL ||
        tree->db->pager.file == NULL ||
        location == NULL) {
        return -1;
    }

    Database *db = tree->db;

    if (tree->root_page_id == BTREE_INVALID_PAGE_ID) {
        return 1;
    }

    uint32_t current_page_id = tree->root_page_id;

    for (uint32_t steps = 0;
         steps < db->pager.page_count;
         steps++) {

        if (current_page_id == BTREE_INVALID_PAGE_ID ||
            current_page_id >= db->pager.page_count) {
            return -1;
        }

        uint8_t buffer[MINIDB_PAGE_SIZE];

        if (pager_read_page(
                &db->pager,
                current_page_id,
                buffer) != 0) {
            return -1;
        }

        uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

        if (node_type == BTREE_INTERNAL_NODE) {

            BTreeInternalNode node;

            if (btree_internal_node_deserialize(
                    buffer,
                    &node) != 0) {
                return -1;
            }

            uint32_t child_page_id;

            if (btree_internal_node_search(
                    &node,
                    key,
                    &child_page_id) != 1) {
                return -1;
            }

            current_page_id = child_page_id;
        }
        else if (node_type == BTREE_LEAF_NODE) {

            BTreeLeafNode node;

            if (btree_leaf_node_deserialize(
                    buffer,
                    &node) != 0) {
                return -1;
            }

            if (btree_leaf_node_search(
                    &node,
                    key,
                    location) == 0) {
                return 0;
            }

            return 1;
        }
        else {
            return -1;
        }
    }

    return -1;
}

/*
 * Update the parent Page ID of a child node.
 * Works for both leaf and internal nodes.
 */
static int btree_context_update_child_parent(
    BTree *tree,
    uint32_t child_page_id,
    uint32_t parent_page_id
) {
    if (tree == NULL || tree->db == NULL ||
        child_page_id == BTREE_INVALID_PAGE_ID ||
        child_page_id >= tree->db->pager.page_count) {
        return -1;
    }

    Database *db = tree->db;
    uint8_t buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(&db->pager, child_page_id, buffer) != 0) {
        return -1;
    }

    if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_LEAF_NODE) {
        BTreeLeafNode leaf;

        if (btree_leaf_node_deserialize(buffer, &leaf) != 0) {
            return -1;
        }

        leaf.header.parent_page_id = parent_page_id;

        return btree_write_leaf_node(&db->pager, child_page_id, &leaf);
    }

    if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_INTERNAL_NODE) {
        BTreeInternalNode internal;

        if (btree_internal_node_deserialize(buffer, &internal) != 0) {
            return -1;
        }

        internal.header.parent_page_id = parent_page_id;

        return btree_write_internal_node(
            &db->pager, child_page_id, &internal
        );
    }

    return -1;
}


/*
 * Split a full child of an internal node.
 *
 * The parent belongs to this BTree context. No global
 * database root pointer is modified.
 */
static int btree_context_split_child(
    BTree *tree,
    uint32_t parent_page_id,
    BTreeInternalNode *parent,
    uint16_t child_index
) {
    if (tree == NULL || tree->db == NULL || parent == NULL ||
        child_index > parent->header.num_keys ||
        parent->header.num_keys >= BTREE_MAX_INTERNAL_KEYS) {
        return -1;
    }

    Database *db = tree->db;

    uint32_t child_page_id = parent->children[child_index];
    uint32_t right_page_id;

    if (child_page_id == BTREE_INVALID_PAGE_ID ||
        pager_allocate_page(&db->pager, &right_page_id) != 0) {
        return -1;
    }

    uint8_t buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(&db->pager, child_page_id, buffer) != 0) {
        return -1;
    }

    uint32_t separator;

    if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_LEAF_NODE) {
        BTreeLeafNode left;
        BTreeLeafNode right;

        if (btree_leaf_node_deserialize(buffer, &left) != 0 ||
            left.header.num_keys != BTREE_MAX_LEAF_KEYS ||
            btree_leaf_node_split(&left, &right, right_page_id) != 0) {
            return -1;
        }

        separator = right.keys[0];

        if (btree_write_leaf_node(
                &db->pager, child_page_id, &left) != 0 ||
            btree_write_leaf_node(
                &db->pager, right_page_id, &right) != 0) {
            return -1;
        }
    }
    else if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_INTERNAL_NODE) {
        BTreeInternalNode left;
        BTreeInternalNode right;

        if (btree_internal_node_deserialize(buffer, &left) != 0 ||
            left.header.num_keys != BTREE_MAX_INTERNAL_KEYS ||
            btree_internal_node_split(
                &left, &right, &separator) != 0) {
            return -1;
        }

        left.header.parent_page_id = parent_page_id;
        right.header.parent_page_id = parent_page_id;

        for (uint16_t i = 0; i <= right.header.num_keys; i++) {
            if (btree_context_update_child_parent(
                    tree, right.children[i], right_page_id) != 0) {
                return -1;
            }
        }

        if (btree_write_internal_node(
                &db->pager, child_page_id, &left) != 0 ||
            btree_write_internal_node(
                &db->pager, right_page_id, &right) != 0) {
            return -1;
        }
    }
    else {
        return -1;
    }

    if (btree_internal_node_insert(
            parent, separator, right_page_id) != 0) {
        return -1;
    }

    return btree_write_internal_node(&db->pager, parent_page_id, parent);
}


/*
 * Split this BTree context's root.
 *
 * IMPORTANT: This updates tree->root_page_id only.
 * It does not modify db->root_page_id or the database header.
 */
static int btree_context_split_root(BTree *tree) {
    if (tree == NULL || tree->db == NULL ||
        tree->root_page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    Database *db = tree->db;

    uint32_t old_root_id = tree->root_page_id;
    uint32_t right_page_id;
    uint32_t new_root_id;

    if (pager_allocate_page(&db->pager, &right_page_id) != 0 ||
        pager_allocate_page(&db->pager, &new_root_id) != 0) {
        return -1;
    }

    uint8_t buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(&db->pager, old_root_id, buffer) != 0) {
        return -1;
    }

    uint32_t separator;
    uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

    if (node_type == BTREE_LEAF_NODE) {
        BTreeLeafNode left;
        BTreeLeafNode right;

        if (btree_leaf_node_deserialize(buffer, &left) != 0 ||
            left.header.num_keys != BTREE_MAX_LEAF_KEYS ||
            btree_leaf_node_split(
                &left, &right, right_page_id) != 0) {
            return -1;
        }

        separator = right.keys[0];

        left.header.parent_page_id = new_root_id;
        right.header.parent_page_id = new_root_id;

        if (btree_write_leaf_node(
                &db->pager, old_root_id, &left) != 0 ||
            btree_write_leaf_node(
                &db->pager, right_page_id, &right) != 0) {
            return -1;
        }
    }
    else if (node_type == BTREE_INTERNAL_NODE) {
        BTreeInternalNode left;
        BTreeInternalNode right;

        if (btree_internal_node_deserialize(buffer, &left) != 0 ||
            left.header.num_keys != BTREE_MAX_INTERNAL_KEYS ||
            btree_internal_node_split(
                &left, &right, &separator) != 0) {
            return -1;
        }

        left.header.parent_page_id = new_root_id;
        right.header.parent_page_id = new_root_id;

        for (uint16_t i = 0; i <= right.header.num_keys; i++) {
            if (btree_context_update_child_parent(
                    tree, right.children[i], right_page_id) != 0) {
                return -1;
            }
        }

        if (btree_write_internal_node(
                &db->pager, old_root_id, &left) != 0 ||
            btree_write_internal_node(
                &db->pager, right_page_id, &right) != 0) {
            return -1;
        }
    }
    else {
        return -1;
    }

    BTreeInternalNode new_root;
    btree_internal_node_init(&new_root, BTREE_INVALID_PAGE_ID);

    new_root.header.num_keys = 1;
    new_root.keys[0] = separator;
    new_root.children[0] = old_root_id;
    new_root.children[1] = right_page_id;

    if (btree_write_internal_node(
            &db->pager, new_root_id, &new_root) != 0) {
        return -1;
    }

    /* Update only this tree's root. */
    tree->root_page_id = new_root_id;

    return 0;
}

/*
 * Insert a key into an independent B+ Tree context.
 *
 * Return values:
 *  1  -> Insert successful
 *  0  -> Duplicate key / insertion rejected
 * -1  -> Error
 */
int btree_context_insert(
    BTree *tree,
    uint32_t key,
    RecordLocation location
) {
    if (tree == NULL || tree->db == NULL ||
        tree->db->pager.file == NULL ||
        tree->root_page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    Database *db = tree->db;

    /* Reject duplicate keys before modifying the tree. */
    RecordLocation existing_location;

    int search_result = btree_context_search(
        tree, key, &existing_location
    );

    if (search_result == 0) {
        return 0;
    }

    if (search_result != 1) {
        return -1;
    }

    /* Check whether the root is full. */
    uint8_t root_buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(
            &db->pager, tree->root_page_id, root_buffer) != 0) {
        return -1;
    }

    int root_is_full = 0;
    uint8_t root_type = root_buffer[BTREE_NODE_TYPE_OFFSET];

    if (root_type == BTREE_LEAF_NODE) {
        BTreeLeafNode root;

        if (btree_leaf_node_deserialize(root_buffer, &root) != 0) {
            return -1;
        }

        root_is_full =
            root.header.num_keys == BTREE_MAX_LEAF_KEYS;
    }
    else if (root_type == BTREE_INTERNAL_NODE) {
        BTreeInternalNode root;

        if (btree_internal_node_deserialize(root_buffer, &root) != 0) {
            return -1;
        }

        root_is_full =
            root.header.num_keys == BTREE_MAX_INTERNAL_KEYS;
    }
    else {
        return -1;
    }

    /* Split the root if necessary. */
    if (root_is_full && btree_context_split_root(tree) != 0) {
        return -1;
    }

    uint32_t current_page_id = tree->root_page_id;

    /* Descend using top-down splitting. */
    for (uint32_t steps = 0;
         steps < db->pager.page_count;
         steps++) {

        uint8_t buffer[MINIDB_PAGE_SIZE];

        if (current_page_id == BTREE_INVALID_PAGE_ID ||
            current_page_id >= db->pager.page_count ||
            pager_read_page(
                &db->pager, current_page_id, buffer) != 0) {
            return -1;
        }

        uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

        /* We have reached the destination leaf. */
        if (node_type == BTREE_LEAF_NODE) {
            BTreeLeafNode leaf;

            if (btree_leaf_node_deserialize(buffer, &leaf) != 0 ||
                leaf.header.num_keys >= BTREE_MAX_LEAF_KEYS) {
                return -1;
            }

            if (btree_leaf_node_insert(&leaf, key, location) != 0) {
                return -1;
            }

            if (btree_write_leaf_node(
                    &db->pager, current_page_id, &leaf) != 0) {
                return -1;
            }

            return 1;
        }

        if (node_type != BTREE_INTERNAL_NODE) {
            return -1;
        }

        BTreeInternalNode parent;

        if (btree_internal_node_deserialize(buffer, &parent) != 0) {
            return -1;
        }

        /* Find the child that should contain the key. */
        uint16_t child_index = 0;

        while (child_index < parent.header.num_keys &&
               key >= parent.keys[child_index]) {
            child_index++;
        }

        uint32_t child_page_id = parent.children[child_index];

        if (child_page_id == BTREE_INVALID_PAGE_ID ||
            child_page_id >= db->pager.page_count) {
            return -1;
        }

        uint8_t child_buffer[MINIDB_PAGE_SIZE];

        if (pager_read_page(
                &db->pager, child_page_id, child_buffer) != 0) {
            return -1;
        }

        int child_is_full = 0;
        uint8_t child_type = child_buffer[BTREE_NODE_TYPE_OFFSET];

        if (child_type == BTREE_LEAF_NODE) {
            BTreeLeafNode child;

            if (btree_leaf_node_deserialize(
                    child_buffer, &child) != 0) {
                return -1;
            }

            child_is_full =
                child.header.num_keys == BTREE_MAX_LEAF_KEYS;
        }
        else if (child_type == BTREE_INTERNAL_NODE) {
            BTreeInternalNode child;

            if (btree_internal_node_deserialize(
                    child_buffer, &child) != 0) {
                return -1;
            }

            child_is_full =
                child.header.num_keys == BTREE_MAX_INTERNAL_KEYS;
        }
        else {
            return -1;
        }

        /* Split a full child before descending into it. */
        if (child_is_full) {
            if (btree_context_split_child(
                    tree, current_page_id,
                    &parent, child_index) != 0) {
                return -1;
            }

            /* Recalculate the child after inserting the separator. */
            child_index = 0;

            while (child_index < parent.header.num_keys &&
                   key >= parent.keys[child_index]) {
                child_index++;
            }

            child_page_id = parent.children[child_index];
        }

        current_page_id = child_page_id;
    }

    return -1;
}

/*
 * Find all entries in the inclusive key range [start_key, end_key]
 * in an independent B+ Tree context.
 *
 * The search starts from tree->root_page_id rather than
 * db->root_page_id.
 *
 * Return values:
 *  0  -> Search successful
 * -1  -> Error
 */
int btree_context_range_search(
    BTree *tree,
    uint32_t start_key,
    uint32_t end_key,
    uint32_t *keys,
    RecordLocation *locations,
    size_t capacity,
    size_t *result_count
) {
    if (result_count == NULL) {
        return -1;
    }

    *result_count = 0;

    if (tree == NULL ||
        tree->db == NULL ||
        tree->db->pager.file == NULL ||
        (capacity > 0 && (keys == NULL || locations == NULL))) {
        return -1;
    }

    Database *db = tree->db;

    /* Invalid range or zero output capacity. */
    if (start_key > end_key || capacity == 0) {
        return 0;
    }

    /* Empty tree. */
    if (tree->root_page_id == BTREE_INVALID_PAGE_ID) {
        return 0;
    }

    /*
     * STEP 1: Descend to the leaf that may contain start_key.
     */
    uint32_t current_page_id = tree->root_page_id;
    int leaf_found = 0;

    for (uint32_t steps = 0; steps < db->pager.page_count; steps++) {

        if (current_page_id == BTREE_INVALID_PAGE_ID ||
            current_page_id >= db->pager.page_count) {
            return -1;
        }

        uint8_t buffer[MINIDB_PAGE_SIZE];

        if (pager_read_page(
                &db->pager,
                current_page_id,
                buffer) != 0) {
            return -1;
        }

        uint8_t node_type = buffer[BTREE_NODE_TYPE_OFFSET];

        /* Internal node: continue descending. */
        if (node_type == BTREE_INTERNAL_NODE) {

            BTreeInternalNode internal;

            if (btree_internal_node_deserialize(
                    buffer,
                    &internal) != 0) {
                return -1;
            }

            uint32_t child_page_id;

            if (btree_internal_node_search(
                    &internal,
                    start_key,
                    &child_page_id) != 1) {
                return -1;
            }

            current_page_id = child_page_id;
        }

        /* Leaf node: begin range scanning. */
        else if (node_type == BTREE_LEAF_NODE) {
            leaf_found = 1;
            break;
        }

        else {
            return -1;
        }
    }

    if (!leaf_found) {
        return -1;
    }

    /*
     * STEP 2: Scan the leaf and its right siblings.
     */
    for (uint32_t visited = 0;
         visited < db->pager.page_count;
         visited++) {

        if (current_page_id == BTREE_INVALID_PAGE_ID ||
            current_page_id >= db->pager.page_count) {
            return -1;
        }

        BTreeLeafNode leaf;

        if (btree_read_leaf_node(
                &db->pager,
                current_page_id,
                &leaf) != 0) {
            return -1;
        }

        /*
         * Find the first key >= start_key.
         * This lower-bound check is needed only in the first leaf.
         */
        uint16_t index = 0;

        while (index < leaf.header.num_keys &&
               leaf.keys[index] < start_key) {
            index++;
        }

        /* Copy matching keys and their record locations. */
        for (; index < leaf.header.num_keys; index++) {

            uint32_t current_key = leaf.keys[index];

            /* Range is inclusive, so stop only when key > end_key. */
            if (current_key > end_key) {
                return 0;
            }

            /* Output buffer is full. */
            if (*result_count >= capacity) {
                return 0;
            }

            keys[*result_count] = current_key;
            locations[*result_count] = leaf.locations[index];

            (*result_count)++;
        }

        /* No more leaves. */
        if (leaf.next_leaf_page_id == BTREE_INVALID_PAGE_ID) {
            return 0;
        }

        /* Continue with the next leaf. */
        current_page_id = leaf.next_leaf_page_id;
    }

    /* Too many leaf hops may indicate a sibling-pointer cycle. */
    return -1;
}

/* ============================================================
 * DELETION
 *
 * Deletion descends recursively to the leaf and removes the key there.
 * On the way back up, each internal node repairs the child it descended
 * into if that child has dropped below its minimum size: it first tries
 * to borrow one entry from a sibling and otherwise merges two siblings.
 *
 * Separator keys only guide searches, so a separator may remain in an
 * internal node after the matching leaf entry has been deleted.
 * ============================================================ */

/*
 * Remove separator `key_index` and the child to its right.
 */
static void btree_internal_node_remove(
    BTreeInternalNode *node,
    uint16_t key_index
) {
    uint16_t count = node->header.num_keys;

    for (uint16_t i = key_index; i + 1 < count; i++) {
        node->keys[i] = node->keys[i + 1];
        node->children[i + 1] = node->children[i + 2];
    }

    node->header.num_keys--;
}

/*
 * Repair two neighbouring leaves, one of which is too small.
 * `left_index` is the position of the left leaf in the parent.
 */
static int btree_context_fix_leaves(
    BTree *tree,
    BTreeInternalNode *parent,
    uint16_t left_index
) {
    Pager *pager = &tree->db->pager;
    uint32_t left_id = parent->children[left_index];
    uint32_t right_id = parent->children[left_index + 1];

    BTreeLeafNode left;
    BTreeLeafNode right;

    if (btree_read_leaf_node(pager, left_id, &left) != 0 ||
        btree_read_leaf_node(pager, right_id, &right) != 0) {
        return -1;
    }

    uint16_t left_count = left.header.num_keys;
    uint16_t right_count = right.header.num_keys;

    /* Merge the right leaf into the left one when both fit. */
    if (left_count + right_count <= BTREE_MAX_LEAF_KEYS) {
        for (uint16_t i = 0; i < right_count; i++) {
            left.keys[left_count + i] = right.keys[i];
            left.locations[left_count + i] = right.locations[i];
        }

        left.header.num_keys = (uint16_t)(left_count + right_count);
        left.next_leaf_page_id = right.next_leaf_page_id;

        if (btree_write_leaf_node(pager, left_id, &left) != 0 ||
            pager_free_page(pager, right_id) != 0) {
            return -1;
        }

        btree_internal_node_remove(parent, left_index);

        return 0;
    }

    /* Otherwise the larger leaf can spare one entry. */
    if (left_count < right_count) {
        left.keys[left_count] = right.keys[0];
        left.locations[left_count] = right.locations[0];
        left.header.num_keys++;

        for (uint16_t i = 0; i + 1 < right_count; i++) {
            right.keys[i] = right.keys[i + 1];
            right.locations[i] = right.locations[i + 1];
        }

        right.header.num_keys--;
    } else {
        for (uint16_t i = right_count; i > 0; i--) {
            right.keys[i] = right.keys[i - 1];
            right.locations[i] = right.locations[i - 1];
        }

        right.keys[0] = left.keys[left_count - 1];
        right.locations[0] = left.locations[left_count - 1];
        right.header.num_keys++;
        left.header.num_keys--;
    }

    parent->keys[left_index] = right.keys[0];

    if (btree_write_leaf_node(pager, left_id, &left) != 0 ||
        btree_write_leaf_node(pager, right_id, &right) != 0) {
        return -1;
    }

    return 0;
}

/*
 * Repair two neighbouring internal nodes, one of which is too small.
 * Entries rotate through the separator stored in the parent.
 */
static int btree_context_fix_internals(
    BTree *tree,
    BTreeInternalNode *parent,
    uint16_t left_index
) {
    Pager *pager = &tree->db->pager;
    uint32_t left_id = parent->children[left_index];
    uint32_t right_id = parent->children[left_index + 1];

    BTreeInternalNode left;
    BTreeInternalNode right;

    if (btree_read_internal_node(pager, left_id, &left) != 0 ||
        btree_read_internal_node(pager, right_id, &right) != 0) {
        return -1;
    }

    uint16_t left_count = left.header.num_keys;
    uint16_t right_count = right.header.num_keys;

    /* Merge: the parent's separator moves down between the two halves. */
    if (left_count + right_count + 1 <= BTREE_MAX_INTERNAL_KEYS) {
        left.keys[left_count] = parent->keys[left_index];

        for (uint16_t i = 0; i < right_count; i++) {
            left.keys[left_count + 1 + i] = right.keys[i];
        }

        for (uint16_t i = 0; i <= right_count; i++) {
            left.children[left_count + 1 + i] = right.children[i];

            if (btree_context_update_child_parent(
                    tree, right.children[i], left_id) != 0) {
                return -1;
            }
        }

        left.header.num_keys = (uint16_t)(left_count + right_count + 1);

        if (btree_write_internal_node(pager, left_id, &left) != 0 ||
            pager_free_page(pager, right_id) != 0) {
            return -1;
        }

        btree_internal_node_remove(parent, left_index);

        return 0;
    }

    uint32_t moved_child;
    uint32_t new_parent_id;

    if (left_count < right_count) {
        moved_child = right.children[0];
        new_parent_id = left_id;

        left.keys[left_count] = parent->keys[left_index];
        left.children[left_count + 1] = moved_child;
        left.header.num_keys++;

        parent->keys[left_index] = right.keys[0];

        for (uint16_t i = 0; i + 1 < right_count; i++) {
            right.keys[i] = right.keys[i + 1];
        }

        for (uint16_t i = 0; i < right_count; i++) {
            right.children[i] = right.children[i + 1];
        }

        right.header.num_keys--;
    } else {
        moved_child = left.children[left_count];
        new_parent_id = right_id;

        for (uint16_t i = right_count; i > 0; i--) {
            right.keys[i] = right.keys[i - 1];
        }

        for (uint16_t i = (uint16_t)(right_count + 1); i > 0; i--) {
            right.children[i] = right.children[i - 1];
        }

        right.keys[0] = parent->keys[left_index];
        right.children[0] = moved_child;
        right.header.num_keys++;

        parent->keys[left_index] = left.keys[left_count - 1];
        left.header.num_keys--;
    }

    if (btree_context_update_child_parent(
            tree, moved_child, new_parent_id) != 0 ||
        btree_write_internal_node(pager, left_id, &left) != 0 ||
        btree_write_internal_node(pager, right_id, &right) != 0) {
        return -1;
    }

    return 0;
}

/* Deeper than any tree that 32-bit keys can produce. */
#define BTREE_MAX_DEPTH 16

/*
 * Delete a key from the subtree rooted at `page_id`.
 *
 * `underflow` is set when the node ends up below its minimum size, in
 * which case the caller has to repair it.
 */
static int btree_context_delete_from(
    BTree *tree,
    uint32_t page_id,
    uint32_t key,
    int depth,
    int *underflow
) {
    Pager *pager = &tree->db->pager;
    uint8_t buffer[MINIDB_PAGE_SIZE];

    *underflow = 0;

    if (depth > BTREE_MAX_DEPTH ||
        page_id == BTREE_INVALID_PAGE_ID ||
        pager_read_page(pager, page_id, buffer) != 0) {
        return -1;
    }

    if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_LEAF_NODE) {
        BTreeLeafNode leaf;

        if (btree_leaf_node_deserialize(buffer, &leaf) != 0) {
            return -1;
        }

        uint16_t count = leaf.header.num_keys;
        uint16_t position = 0;

        while (position < count && leaf.keys[position] < key) {
            position++;
        }

        if (position == count || leaf.keys[position] != key) {
            return 0;
        }

        for (uint16_t i = position; i + 1 < count; i++) {
            leaf.keys[i] = leaf.keys[i + 1];
            leaf.locations[i] = leaf.locations[i + 1];
        }

        leaf.header.num_keys--;
        *underflow = leaf.header.num_keys < BTREE_MIN_LEAF_KEYS;

        return btree_write_leaf_node(pager, page_id, &leaf) == 0 ? 1 : -1;
    }

    BTreeInternalNode node;

    if (btree_internal_node_deserialize(buffer, &node) != 0) {
        return -1;
    }

    uint16_t child_index = 0;

    while (child_index < node.header.num_keys &&
           key >= node.keys[child_index]) {
        child_index++;
    }

    int child_underflow;
    int result = btree_context_delete_from(
        tree,
        node.children[child_index],
        key,
        depth + 1,
        &child_underflow
    );

    if (result != 1 || !child_underflow) {
        return result;
    }

    if (node.header.num_keys == 0) {
        return -1;
    }

    /* Pair the child with its left sibling, or with the right one
       when it is the first child. */
    uint16_t left_index =
        child_index > 0 ? (uint16_t)(child_index - 1) : 0;

    uint8_t child_buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(
            pager, node.children[child_index], child_buffer) != 0) {
        return -1;
    }

    int fixed =
        child_buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_LEAF_NODE
            ? btree_context_fix_leaves(tree, &node, left_index)
            : btree_context_fix_internals(tree, &node, left_index);

    if (fixed != 0 ||
        btree_write_internal_node(pager, page_id, &node) != 0) {
        return -1;
    }

    *underflow = node.header.num_keys < BTREE_MIN_INTERNAL_KEYS;

    return 1;
}

int btree_context_delete(BTree *tree, uint32_t key) {
    if (tree == NULL || tree->db == NULL ||
        tree->db->pager.file == NULL ||
        tree->root_page_id == BTREE_INVALID_PAGE_ID) {
        return -1;
    }

    Pager *pager = &tree->db->pager;
    int underflow;

    int result = btree_context_delete_from(
        tree, tree->root_page_id, key, 0, &underflow
    );

    if (result != 1 || !underflow) {
        return result;
    }

    /*
     * The root has no minimum size. However, once a merge has left an
     * internal root with a single child, that child becomes the root.
     */
    uint8_t buffer[MINIDB_PAGE_SIZE];

    if (pager_read_page(pager, tree->root_page_id, buffer) != 0) {
        return -1;
    }

    if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_LEAF_NODE) {
        return 1;
    }

    BTreeInternalNode root;

    if (btree_internal_node_deserialize(buffer, &root) != 0) {
        return -1;
    }

    if (root.header.num_keys > 0) {
        return 1;
    }

    uint32_t old_root_id = tree->root_page_id;

    if (btree_context_update_child_parent(
            tree, root.children[0], BTREE_INVALID_PAGE_ID) != 0) {
        return -1;
    }

    tree->root_page_id = root.children[0];

    return pager_free_page(pager, old_root_id) == 0 ? 1 : -1;
}

/*
 * Descend to the leaf that would contain `key`.
 */
static int btree_context_find_leaf(
    BTree *tree,
    uint32_t key,
    uint32_t *leaf_page_id,
    BTreeLeafNode *leaf
) {
    if (tree == NULL || tree->db == NULL ||
        tree->db->pager.file == NULL) {
        return -1;
    }

    uint32_t page_id = tree->root_page_id;

    for (int depth = 0; depth <= BTREE_MAX_DEPTH; depth++) {
        uint8_t buffer[MINIDB_PAGE_SIZE];

        if (page_id == BTREE_INVALID_PAGE_ID ||
            pager_read_page(&tree->db->pager, page_id, buffer) != 0) {
            return -1;
        }

        if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_LEAF_NODE) {
            *leaf_page_id = page_id;
            return btree_leaf_node_deserialize(buffer, leaf);
        }

        BTreeInternalNode node;

        if (btree_internal_node_deserialize(buffer, &node) != 0 ||
            btree_internal_node_search(&node, key, &page_id) != 1) {
            return -1;
        }
    }

    return -1;
}

int btree_context_update_location(
    BTree *tree,
    uint32_t key,
    RecordLocation location
) {
    uint32_t page_id;
    BTreeLeafNode leaf;

    if (btree_context_find_leaf(tree, key, &page_id, &leaf) != 0) {
        return -1;
    }

    for (uint16_t i = 0; i < leaf.header.num_keys; i++) {
        if (leaf.keys[i] == key) {
            leaf.locations[i] = location;

            return btree_write_leaf_node(
                &tree->db->pager, page_id, &leaf
            ) == 0 ? 1 : -1;
        }
    }

    return 0;
}

int btree_context_max_key(BTree *tree, uint32_t *key) {
    uint32_t page_id;
    BTreeLeafNode leaf;

    if (key == NULL ||
        btree_context_find_leaf(
            tree, UINT32_MAX, &page_id, &leaf) != 0) {
        return -1;
    }

    /* Only the root can be an empty leaf. */
    if (leaf.header.num_keys == 0) {
        return 1;
    }

    *key = leaf.keys[leaf.header.num_keys - 1];

    return 0;
}

/* State shared by the recursive validation. */
typedef struct {
    BTree *tree;
    int leaf_depth;              /* -1 until the first leaf is seen */
    uint32_t expected_next_leaf; /* Next-link of the previous leaf */
} BTreeValidation;

/*
 * Keys in the subtree must lie in [low, high). The bounds are 64-bit so
 * that `high` can be one past the largest 32-bit key.
 */
static int btree_validate_subtree(
    BTreeValidation *state,
    uint32_t page_id,
    uint32_t parent_page_id,
    uint64_t low,
    uint64_t high,
    int depth
) {
    Pager *pager = &state->tree->db->pager;
    uint8_t buffer[MINIDB_PAGE_SIZE];

    if (depth > BTREE_MAX_DEPTH ||
        page_id == BTREE_INVALID_PAGE_ID ||
        pager_read_page(pager, page_id, buffer) != 0) {
        return -1;
    }

    int is_root = page_id == state->tree->root_page_id;

    if (buffer[BTREE_NODE_TYPE_OFFSET] == BTREE_LEAF_NODE) {
        BTreeLeafNode leaf;

        if (btree_leaf_node_deserialize(buffer, &leaf) != 0 ||
            leaf.header.parent_page_id != parent_page_id ||
            (!is_root &&
             leaf.header.num_keys < BTREE_MIN_LEAF_KEYS)) {
            return -1;
        }

        for (uint16_t i = 0; i < leaf.header.num_keys; i++) {
            if (leaf.keys[i] < low || leaf.keys[i] >= high ||
                (i > 0 && leaf.keys[i] <= leaf.keys[i - 1])) {
                return -1;
            }
        }

        if (state->leaf_depth == -1) {
            state->leaf_depth = depth;
        } else if (state->leaf_depth != depth ||
                   state->expected_next_leaf != page_id) {
            return -1;
        }

        state->expected_next_leaf = leaf.next_leaf_page_id;

        return 0;
    }

    BTreeInternalNode node;

    if (btree_internal_node_deserialize(buffer, &node) != 0 ||
        node.header.parent_page_id != parent_page_id ||
        node.header.num_keys <
            (is_root ? 1 : BTREE_MIN_INTERNAL_KEYS)) {
        return -1;
    }

    for (uint16_t i = 0; i <= node.header.num_keys; i++) {
        uint64_t child_low = i == 0 ? low : node.keys[i - 1];
        uint64_t child_high =
            i == node.header.num_keys ? high : node.keys[i];

        if (child_low >= child_high ||
            child_low < low || child_high > high ||
            btree_validate_subtree(
                state, node.children[i], page_id,
                child_low, child_high, depth + 1) != 0) {
            return -1;
        }
    }

    return 0;
}

int btree_context_validate(BTree *tree) {
    if (tree == NULL || tree->db == NULL ||
        tree->db->pager.file == NULL) {
        return -1;
    }

    BTreeValidation state = {
        .tree = tree,
        .leaf_depth = -1,
        .expected_next_leaf = BTREE_INVALID_PAGE_ID
    };

    if (btree_validate_subtree(
            &state,
            tree->root_page_id,
            BTREE_INVALID_PAGE_ID,
            0,
            (uint64_t)UINT32_MAX + 1,
            0) != 0) {
        return -1;
    }

    /* The last leaf must terminate the chain. */
    return state.expected_next_leaf == BTREE_INVALID_PAGE_ID ? 0 : -1;
}
