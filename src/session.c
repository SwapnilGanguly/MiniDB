#include "session.h"

#include "lock.h"
#include "transaction.h"

#include <stdio.h>

void session_open(Session *session, Database *db) {
    session->db = db;
    session->timeout_ms = SESSION_DEFAULT_TIMEOUT_MS;
    session->in_transaction = 0;
}

int session_close(Session *session) {
    if (session == NULL || session->db == NULL) {
        return -1;
    }

    int result = 0;

    if (session->in_transaction) {
        result = transaction_rollback(session->db);
        session->in_transaction = 0;
        lock_release_exclusive(session->db->lock);
    }

    session->db = NULL;

    return result;
}

static int lock_unavailable(int result) {
    fflush(stdout);
    fprintf(stderr, result == 1
        ? "Error: The database is busy. Try again.\n"
        : "Error: Could not lock the database.\n");

    return -1;
}

int session_execute(Session *session, const SQLStatement *statement) {
    if (session == NULL || session->db == NULL || statement == NULL) {
        return -1;
    }

    Database *db = session->db;

    if (!session->in_transaction) {
        if (statement->type == STATEMENT_SELECT) {
            int locked =
                lock_acquire_shared(db->lock, session->timeout_ms);

            if (locked != 0) {
                return lock_unavailable(locked);
            }

            int result = execute_statement(db, statement);

            lock_release_shared(db->lock);

            return result;
        }

        int locked = lock_acquire_exclusive(db->lock, session->timeout_ms);

        if (locked != 0) {
            return lock_unavailable(locked);
        }
    }

    /* From here on, this session holds the exclusive lock. */
    int result = execute_statement(db, statement);

    session->in_transaction = transaction_is_active(db);

    if (!session->in_transaction) {
        lock_release_exclusive(db->lock);
    }

    return result;
}

int session_select(
    Session *session,
    const SelectStatement *statement,
    RowCallback callback,
    void *context
) {
    if (session == NULL || session->db == NULL) {
        return -1;
    }

    Database *db = session->db;

    if (session->in_transaction) {
        return execute_select(db, statement, callback, context);
    }

    int locked = lock_acquire_shared(db->lock, session->timeout_ms);

    if (locked != 0) {
        return lock_unavailable(locked);
    }

    int result = execute_select(db, statement, callback, context);

    lock_release_shared(db->lock);

    return result;
}
