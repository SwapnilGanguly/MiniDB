/* For fileno() and flock(). */
#define _DEFAULT_SOURCE

#include "database.h"
#include "common.h"
#include "disk.h"
#include "lock.h"
#include "transaction.h"
#include "wal.h"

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
 * Releases everything that belongs to an open database. The log is
 * deleted only if nothing in it is needed any more.
 */
static int release(Database *db, int delete_wal) {
    int result = 0;

    transaction_manager_destroy(db);
    pager_destroy_pool(&db->pager);
    lock_destroy(db->lock);
    wal_close(db->wal, delete_wal);

    if (fclose(db->pager.file) != 0) {
        perror("Failed to close database");
        result = -1;
    }

    db->lock = NULL;
    db->wal = NULL;
    db->pager.file = NULL;

    return result;
}

/*
 * Reports why a database cannot be used and closes it again.
 * The message may be NULL if the reason has been reported already.
 */
static int open_failed(Database *db, const char *message) {
    if (message != NULL) {
        fprintf(stderr, "%s\n", message);
    }

    release(db, 0);

    return -1;
}

/*
 * Creates the log, buffer pool, transaction manager and lock for a
 * database whose file is open.
 */
static int start_services(
    Database *db,
    const char *filename,
    uint64_t database_id
) {
    db->wal = wal_open(filename, database_id);

    if (db->wal == NULL) {
        return open_failed(db, "Could not create the write-ahead log");
    }

    if (pager_set_pool_size(
            &db->pager, BUFFER_POOL_DEFAULT_FRAMES) != 0 ||
        transaction_manager_create(db) != 0 ||
        (db->lock = lock_create()) == NULL) {
        return open_failed(db, "Not enough memory to open the database");
    }

    return 0;
}

/*
 * A random number that ties a log file to its database.
 */
static int generate_database_id(uint64_t *database_id) {
    FILE *file = fopen("/dev/urandom", "rb");

    if (file == NULL) {
        return -1;
    }

    size_t count = fread(database_id, sizeof(*database_id), 1, file);

    fclose(file);

    return count == 1 ? 0 : -1;
}

/*
 * Creates a new database file.
 */
int database_create(Database *db, const char *filename) {

    if (db == NULL || filename == NULL) {
        return -1;
    }

    memset(db, 0, sizeof(*db));

    /*
     * The x flag prevents accidentally overwriting
     * an existing database file.
     */
    db->pager.file = fopen(filename, "w+bx");

    if (db->pager.file == NULL) {
        perror("Database creation failed");
        return -1;
    }

    uint64_t database_id;

    if (lock_file(db->pager.file) != 0 ||
        generate_database_id(&database_id) != 0) {
        return open_failed(db, "Could not initialize the database");
    }

    db->pager.page_count = 1;

    /*
     * This also erases a log left behind by a deleted database of the
     * same name, which must happen before the header makes the new file
     * a valid database.
     */
    if (start_services(db, filename, database_id) != 0) {
        remove(filename);
        return -1;
    }

    /*
     * Initialize the database header page. All other fields are zero:
     * there is no tree, no catalog and no free page yet.
     */
    unsigned char header[MINIDB_PAGE_SIZE] = {0};

    memcpy(header + HEADER_MAGIC_OFFSET,
           MINIDB_MAGIC,
           MINIDB_MAGIC_SIZE);

    write_uint32(header + HEADER_VERSION_OFFSET, MINIDB_VERSION);
    write_uint32(header + HEADER_PAGE_SIZE_OFFSET, MINIDB_PAGE_SIZE);
    write_uint32(header + HEADER_PAGE_COUNT_OFFSET, 1);
    write_uint32(header + HEADER_DATABASE_ID_OFFSET,
                 (uint32_t)database_id);
    write_uint32(header + HEADER_DATABASE_ID_OFFSET + 4,
                 (uint32_t)(database_id >> 32));

    int fd = fileno(db->pager.file);

    if (disk_write(fd, 0, header, sizeof(header)) != 0 ||
        disk_sync(fd) != 0 ||
        disk_sync_directory_of(filename) != 0) {

        release(db, 1);
        remove(filename);
        fprintf(stderr, "Failed to write database header\n");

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

    memset(db, 0, sizeof(*db));

    db->pager.file = fopen(filename, "rb+");

    if (db->pager.file == NULL) {
        perror("Database opening failed");
        return -1;
    }

    if (lock_file(db->pager.file) != 0) {
        return open_failed(db, NULL);
    }

    int fd = fileno(db->pager.file);
    unsigned char header[MINIDB_PAGE_SIZE];

    if (disk_read(fd, 0, header, sizeof(header)) != 0) {
        return open_failed(
            db, "Invalid database file: incomplete header");
    }

    /*
     * Check the fields that never change. The others cannot be trusted
     * before recovery.
     */
    if (memcmp(header + HEADER_MAGIC_OFFSET,
               MINIDB_MAGIC,
               MINIDB_MAGIC_SIZE) != 0) {
        return open_failed(db, "Invalid database: incorrect magic number");
    }

    if (read_uint32(header + HEADER_VERSION_OFFSET) != MINIDB_VERSION) {
        return open_failed(db, "Unsupported database version");
    }

    if (read_uint32(header + HEADER_PAGE_SIZE_OFFSET)
        != MINIDB_PAGE_SIZE) {
        return open_failed(db, "Invalid database page size");
    }

    uint64_t database_id =
        read_uint32(header + HEADER_DATABASE_ID_OFFSET) |
        ((uint64_t)read_uint32(header + HEADER_DATABASE_ID_OFFSET + 4)
         << 32);

    if (recovery_run(fd, filename, database_id, &db->recovery) != 0) {
        return open_failed(db, NULL);
    }

    /* Recovery may have replaced the header. */
    if (disk_read(fd, 0, header, sizeof(header)) != 0) {
        return open_failed(db, "Failed to read database header");
    }

    db->pager.page_count =
        read_uint32(header + HEADER_PAGE_COUNT_OFFSET);

    if (db->pager.page_count == 0) {
        return open_failed(db, "Invalid database page count");
    }

    /*
     * Page ID 0 is the database header, so 0 means "none" for each of
     * the following references. Files written before the free list
     * existed contain 0 there.
     */
    db->root_page_id =
        read_uint32(header + HEADER_ROOT_PAGE_ID_OFFSET);

    if (db->root_page_id >= db->pager.page_count) {
        return open_failed(db, "Invalid B+ Tree root page ID");
    }

    db->catalog_root_page_id =
        read_uint32(header + HEADER_CATALOG_ROOT_PAGE_ID_OFFSET);

    if (db->catalog_root_page_id >= db->pager.page_count) {
        return open_failed(db, "Invalid catalog root page ID");
    }

    db->pager.free_list_page_id =
        read_uint32(header + HEADER_FREE_LIST_PAGE_ID_OFFSET);

    if (db->pager.free_list_page_id >= db->pager.page_count) {
        return open_failed(db, "Invalid free list page ID");
    }

    /*
     * Verify that the file contains every page counted in the header.
     * Extra pages can follow if the program stopped while adding a page.
     */
    uint64_t file_size;

    if (disk_file_size(fd, &file_size) != 0) {
        return open_failed(db, "Failed to inspect database file");
    }

    if (file_size < (uint64_t)db->pager.page_count * MINIDB_PAGE_SIZE) {
        return open_failed(db, "Database file is truncated");
    }

    return start_services(db, filename, database_id);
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

    /*
     * If the database file cannot be brought up to date, the log stays,
     * and the next database_open() recovers from it.
     */
    int up_to_date = transaction_checkpoint(db) == 0;

    if (!up_to_date) {
        fprintf(stderr, "The database file could not be updated. "
                        "Recovery will run when it is opened again.\n");
        result = -1;
    }

    if (release(db, up_to_date) != 0) {
        result = -1;
    }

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
