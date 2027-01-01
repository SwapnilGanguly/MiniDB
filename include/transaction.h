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
 * Durability comes from the write-ahead log (see wal.h):
 *
 * - Committing writes the new content of all changed pages to the log
 *   and forces the log to disk. The database file is updated later.
 * - If a changed page must leave the buffer pool before the commit, its
 *   old content is first written to the log and forced to disk.
 * - A checkpoint brings the database file up to date and empties the
 *   log. It happens when the log has grown large, and on closing.
 *
 * Changes made outside a transaction are not logged. They are written
 * to the database file by the next checkpoint.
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
    /*
     * A disk error left the state on disk unknown. The database must be
     * closed; recovery sorts things out when it is opened again.
     */
    TRANSACTION_FAILED
} TransactionState;

typedef struct TransactionManager TransactionManager;

/* Used by database_create(), database_open() and database_close(). */
int transaction_manager_create(Database *db);
void transaction_manager_destroy(Database *db);

int transaction_begin(Database *db);

/*
 * Make all changes durable and end the transaction. If the log cannot
 * be written, the transaction is rolled back and -1 is returned. If it
 * cannot be forced to disk, the state becomes TRANSACTION_FAILED.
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

/* The log size at which a commit triggers a checkpoint. */
#define TRANSACTION_CHECKPOINT_SIZE (4 * 1024 * 1024)

void transaction_set_checkpoint_size(Database *db, uint64_t bytes);

/*
 * Bring the database file up to date and empty the log. Fails if a
 * transaction is active.
 */
int transaction_checkpoint(Database *db);

/* State and ID of the current, or otherwise the latest, transaction. */
TransactionState transaction_state(const Database *db);
uint64_t transaction_id(const Database *db);

int transaction_is_active(const Database *db);

#endif
