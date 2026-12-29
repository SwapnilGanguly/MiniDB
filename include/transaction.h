#ifndef TRANSACTION_H
#define TRANSACTION_H

#include <stdint.h>

#include "database.h"

/*
 * Transactions with rollback, based on page before-images.
 *
 * Before a page is changed for the first time in a transaction, a copy
 * of it is kept in memory. Rolling back restores those copies.
 *
 * A statement inside a transaction has its own set of copies, so that a
 * failing statement is undone without affecting earlier statements.
 *
 * There is a single writer: a database has at most one active
 * transaction at a time.
 *
 * Unless stated otherwise, functions return 0 on success, -1 on error.
 */

typedef enum {
    TRANSACTION_NONE,      /* No transaction has been started yet */
    TRANSACTION_ACTIVE,
    TRANSACTION_COMMITTED,
    TRANSACTION_ABORTED,
    TRANSACTION_FAILED     /* Rollback failed; the database must be closed */
} TransactionState;

typedef struct TransactionManager TransactionManager;

/* Used by database_create(), database_open() and database_close(). */
int transaction_manager_create(Database *db);
void transaction_manager_destroy(Database *db);

int transaction_begin(Database *db);

/*
 * Write all changes to the database file and end the transaction. If
 * writing fails, the transaction is rolled back and -1 is returned.
 */
int transaction_commit(Database *db);

int transaction_rollback(Database *db);

/*
 * Mark the start and end of a statement inside the active transaction.
 * If transaction_end_statement() fails, call
 * transaction_rollback_statement() to undo the statement.
 */
int transaction_begin_statement(Database *db);
int transaction_end_statement(Database *db);
int transaction_rollback_statement(Database *db);

/* State and ID of the current, or otherwise the latest, transaction. */
TransactionState transaction_state(const Database *db);
uint64_t transaction_id(const Database *db);

int transaction_is_active(const Database *db);

#endif
