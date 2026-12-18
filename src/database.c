#include "database.h"
#include "common.h"

#include <string.h>
#include <stdlib.h>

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

    printf("Database created successfully: %s\n", filename);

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
     * Verify that the physical file size matches
     * the page count stored in the header.
     */
    if (fseek(db->pager.file, 0, SEEK_END) != 0) {

        perror("Failed to inspect database file");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    long file_size = ftell(db->pager.file);

    if (file_size < 0 ||
        (uint64_t)file_size !=
        (uint64_t)db->pager.page_count * MINIDB_PAGE_SIZE) {

        fprintf(stderr, "Database file size mismatch\n");

        fclose(db->pager.file);
        db->pager.file = NULL;

        return -1;
    }

    printf("Database opened successfully: %s\n", filename);
    printf("Total pages: %u\n", db->pager.page_count);

    return 0;
}

/*
 * Closes an open database.
 */
int database_close(Database *db) {

    if (db == NULL || db->pager.file == NULL) {
        return -1;
    }

    if (fclose(db->pager.file) != 0) {

        db->pager.file = NULL;

        perror("Failed to close database");

        return -1;
    }

    db->pager.file = NULL;

    printf("Database closed successfully.\n");

    return 0;
}