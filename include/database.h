#ifndef DATABASE_H
#define DATABASE_H

#include "pager.h"

struct DatabaseLock;
struct TransactionManager;

/*
 * Represents an open MiniDB database.
 */
typedef struct {
    Pager pager;
    uint32_t root_page_id;
    uint32_t catalog_root_page_id;
    struct TransactionManager *transactions;

    /* Coordinates sessions (see session.h). */
    struct DatabaseLock *lock;
} Database;

/*
 * An open database file is locked, so that it cannot be opened a second
 * time by this or any other process.
 */
int database_create(Database *db, const char *filename);

int database_open(Database *db, const char *filename);

/*
 * Closes the database. A transaction that is still active is rolled
 * back.
 */
int database_close(Database *db);

/*
 * Updates the B+ Tree root page ID in the database header.
 * Returns 0 on success, -1 on failure.
 */
int database_set_root_page_id(
    Database *db,
    uint32_t root_page_id
);

int database_set_catalog_root_page_id(
    Database *db,
    uint32_t catalog_root_page_id
);

#endif
