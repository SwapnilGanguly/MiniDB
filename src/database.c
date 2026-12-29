/* For fileno() and flock(). */
#define _DEFAULT_SOURCE

#include "database.h"
#include "common.h"
#include "lock.h"
#include "transaction.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include <sys/file.h>

/*
 * Stores a 32-bit integer in little-endian format.
 */
static void write_uint32(unsigned char *buffer,
                         uint32_t value) {

    buffer[0] = (unsigned char)(value);
    buffer[1] = (unsigned char)(value >> 8);
    buffer[2] = (unsigned char)(value >> 16);
    buffer[3] = (unsigned char)(value >> 24);
}

/*
 * Reads a 32-bit integer from little-endian format.
 */
static uint32_t read_uint32(const unsigned char *buffer) {

    return (uint32_t)buffer[0]
         | ((uint32_t)buffer[1] << 8)
         | ((uint32_t)buffer[2] << 16)
         | ((uint32_t)buffer[3] << 24);
}

/*
 * Locks the database file against being opened twice. Two programs with
 * separate buffer pools would overwrite each other's changes. The
 * operating system removes the lock when the file is closed, even if
 * the program crashes.
 */
static int lock_file(FILE *file) {
    if (flock(fileno(file), LOCK_EX | LOCK_NB) == 0) {
        return 0;
    }

    if (errno == EWOULDBLOCK) {
        fprintf(stderr, "The database is already in use\n");
    } else {
        perror("Could not lock the database file");
    }

    return -1;
}

/*
 * Creates the buffer pool, transaction manager and lock for a database
 * whose file is open.
 */
static int start_services(Database *db) {
    db->pager.pool = NULL;
    db->pager.before_change = NULL;
    db->pager.before_change_context = NULL;
    db->transactions = NULL;
    db->lock = NULL;

    if (pager_set_pool_size(
            &db->pager, BUFFER_POOL_DEFAULT_FRAMES) != 0 ||
        transaction_manager_create(db) != 0 ||
        (db->lock = lock_create()) == NULL) {

        fprintf(stderr, "Not enough memory to open the database\n");

        transaction_manager_destroy(db);
        buffer_pool_destroy(db->pager.pool);
        db->pager.pool = NULL;

        return -1;
    }

    return 0;
}

/*
 * Creates a new database file.
 */
int database_create(Database *db, const char *filename) {

    if (db == NULL || filename == NULL) {
        return -1;
    }

    /*
     * The x flag prevents accidentally overwriting
     * an existing database file.
     */
    db->pager.file = fopen(filename, "w+bx");

    if (db->pager.file == NULL) {
        perror("Database creation failed");
        return -1;
    }

    if (lock_file(db->pager.file) != 0) {
        fclose(db->pager.file);
        db->pager.file = NULL;
        return -1;
    }

    /*
     * Initialize the database header page.
     */
    unsigned char header[MINIDB_PAGE_SIZE] = {0};

    memcpy(header + HEADER_MAGIC_OFFSET,
           MINIDB_MAGIC,
           MINIDB_MAGIC_SIZE);

    write_uint32(header + HEADER_VERSION_OFFSET,
                 MINIDB_VERSION);

    write_uint32(header + HEADER_PAGE_SIZE_OFFSET,
                 MINIDB_PAGE_SIZE);

    write_uint32(header + HEADER_PAGE_COUNT_OFFSET, 1);

    write_uint32(header + HEADER_ROOT_PAGE_ID_OFFSET, 0);

    /* Catalog is initially empty. */
    write_uint32(
        header + HEADER_CATALOG_ROOT_PAGE_ID_OFFSET,
        0
    );

    /*
     * Write the complete header page to disk.
     */
    if (fwrite(header, 1, MINIDB_PAGE_SIZE, db->pager.file)
        != MINIDB_PAGE_SIZE) {

        perror("Failed to write database header");

        fclose(db->pager.file);
        db->pager.file = NULL;

        remove(filename);

        return -1;
    }

    if (fflush(db->pager.file) != 0) {

        perror("Failed to flush database header");

        fclose(db->pager.file);
        db->pager.file = NULL;

        remove(filename);

        return -1;
    }

    db->pager.page_count = 1;
    db->pager.free_list_page_id = 0;
    db->root_page_id = 0;
    db->catalog_root_page_id = 0;

    if (start_services(db) != 0) {

        fclose(db->pager.file);
        db->pager.file = NULL;

        remove(filename);

        return -1;
    }

    return 0;
}

/*
 * Opens an existing database file.
 */
int database_open(Database *db, const char *filename) {

    if (db == NULL || filename == NULL) {
        return -1;
    }

    db->pager.file = fopen(filename, "rb+");

    if (db->pager.file == NULL) {
        perror("Database opening failed");
        return -1;
    }

    if (lock_file(db->pager.file) != 0) {
        fclose(db->pager.file);
        db->pager.file = NULL;
        return -1;
    }

    unsigned char header[MINIDB_PAGE_SIZE];

    /*
     * Read the database header.
     */
    if (fread(header, 1, MINIDB_PAGE_SIZE, db->pager.file)
        != MINIDB_PAGE_SIZE) {

        fprintf(stderr, "Invalid database file: incomplete header\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    /*
     * Validate the magic number.
     */
    if (memcmp(header + HEADER_MAGIC_OFFSET,
               MINIDB_MAGIC,
               MINIDB_MAGIC_SIZE) != 0) {

        fprintf(stderr, "Invalid database: incorrect magic number\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    /*
     * Validate database version.
     */
    uint32_t version =
        read_uint32(header + HEADER_VERSION_OFFSET);

    if (version != MINIDB_VERSION) {

        fprintf(stderr, "Unsupported database version\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    /*
     * Validate page size.
     */
    uint32_t page_size =
        read_uint32(header + HEADER_PAGE_SIZE_OFFSET);

    if (page_size != MINIDB_PAGE_SIZE) {

        fprintf(stderr, "Invalid database page size\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    /*
     * Retrieve page count.
     */
    db->pager.page_count =
        read_uint32(header + HEADER_PAGE_COUNT_OFFSET);

    if (db->pager.page_count == 0) {

        fprintf(stderr, "Invalid database page count\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    /*
     * Retrieve the B+ Tree root page ID.
     *
     * Page ID 0 is reserved for the database header,
     * so 0 represents an empty tree.
     */
    db->root_page_id =
        read_uint32(header + HEADER_ROOT_PAGE_ID_OFFSET);

    /*
     * Validate the B+ Tree root page ID.
     */
    if (db->root_page_id != 0 &&
        db->root_page_id >= db->pager.page_count) {

        fprintf(stderr, "Invalid B+ Tree root page ID\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    /*
     * Retrieve the catalog root page ID.
     */
    db->catalog_root_page_id =
        read_uint32(header + HEADER_CATALOG_ROOT_PAGE_ID_OFFSET);

    /*
     * Validate the catalog root page ID.
     */
    if (db->catalog_root_page_id != 0 &&
        db->catalog_root_page_id >= db->pager.page_count) {

        fprintf(stderr, "Invalid catalog root page ID\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    /*
     * Retrieve the free-page list. Files written before the list
     * existed contain 0 here, which means "empty".
     */
    db->pager.free_list_page_id =
        read_uint32(header + HEADER_FREE_LIST_PAGE_ID_OFFSET);

    if (db->pager.free_list_page_id >= db->pager.page_count) {

        fprintf(stderr, "Invalid free list page ID\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    /*
     * Verify that the file contains every page counted in the header.
     * Extra pages can follow if the program stopped while adding a page.
     */
    if (fseek(db->pager.file, 0, SEEK_END) != 0) {

        perror("Failed to inspect database file");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    long file_size = ftell(db->pager.file);

    if (file_size < 0 ||
        (uint64_t)file_size <
        (uint64_t)db->pager.page_count * MINIDB_PAGE_SIZE) {

        fprintf(stderr, "Database file is truncated\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    if (start_services(db) != 0) {

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    return 0;
}

/*
 * Closes an open database.
 */
int database_close(Database *db) {

    if (db == NULL || db->pager.file == NULL) {
        return -1;
    }

    int result = 0;

    if (transaction_is_active(db) && transaction_rollback(db) != 0) {
        fprintf(stderr, "Failed to roll back the open transaction\n");
        result = -1;
    }

    transaction_manager_destroy(db);

    if (pager_flush(&db->pager) != 0) {
        result = -1;
        fprintf(stderr, "Failed to write all changes to the database\n");
    }

    buffer_pool_destroy(db->pager.pool);
    db->pager.pool = NULL;

    lock_destroy(db->lock);
    db->lock = NULL;

    if (fclose(db->pager.file) != 0) {
        perror("Failed to close database");
        result = -1;
    }

    db->pager.file = NULL;

    return result;
}

/*
 * Updates the B+ Tree root page ID in the database header.
 */
int database_set_root_page_id(Database *db, uint32_t root_page_id) {

    if (db == NULL || db->pager.file == NULL) {
        return -1;
    }

    /*
     * Page 0 is reserved for the database header.
     * A nonzero root must refer to an allocated page.
     */
    if (root_page_id != 0 &&
        root_page_id >= db->pager.page_count) {
        return -1;
    }

    if (pager_write_header_field(
            &db->pager,
            HEADER_ROOT_PAGE_ID_OFFSET,
            root_page_id) != 0) {
        return -1;
    }

    db->root_page_id = root_page_id;

    return 0;
}

/*
 * Updates the catalog root page ID in the database header.
 */
int database_set_catalog_root_page_id(
    Database *db,
    uint32_t catalog_root_page_id
) {
    if (db == NULL || db->pager.file == NULL) {
        return -1;
    }

    /*
     * Page 0 is reserved for the database header.
     * A nonzero catalog root must refer to an allocated page.
     */
    if (catalog_root_page_id != 0 &&
        catalog_root_page_id >= db->pager.page_count) {
        return -1;
    }

    if (pager_write_header_field(
            &db->pager,
            HEADER_CATALOG_ROOT_PAGE_ID_OFFSET,
            catalog_root_page_id) != 0) {
        return -1;
    }

    db->catalog_root_page_id = catalog_root_page_id;

    return 0;
}
