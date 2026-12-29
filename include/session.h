#ifndef SESSION_H
#define SESSION_H

#include "database.h"
#include "execution.h"
#include "parser.h"

/*
 * A session is one user of an open database. Several sessions, each in
 * its own thread, can use the same Database at the same time.
 *
 * Concurrency control is strict two-phase locking on the whole database:
 *
 * - SELECT takes a shared lock, so any number can run in parallel.
 * - Other statements take an exclusive lock.
 * - BEGIN takes the exclusive lock and keeps it until COMMIT or
 *   ROLLBACK.
 *
 * Transactions are therefore serializable: no session ever sees
 * uncommitted changes of another one. Locks are never upgraded, so
 * sessions cannot deadlock.
 *
 * All access to a Database that is shared between threads must go
 * through sessions. A single session must not be used by two threads at
 * the same time.
 */

#define SESSION_DEFAULT_TIMEOUT_MS 5000

typedef struct {
    Database *db;
    int timeout_ms;     /* How long a statement waits for the lock */
    int in_transaction; /* This session holds the exclusive lock */
} Session;

void session_open(Session *session, Database *db);

/* Rolls back the session's transaction if it is still active. */
int session_close(Session *session);

/*
 * Like execute_statement(). If the lock is not available in time, the
 * statement fails without any effect.
 */
int session_execute(Session *session, const SQLStatement *statement);

/*
 * Like execute_select(). The lock is held while the callback runs, so
 * the callback must not use a session of the same database.
 */
int session_select(
    Session *session,
    const SelectStatement *statement,
    RowCallback callback,
    void *context
);

#endif
