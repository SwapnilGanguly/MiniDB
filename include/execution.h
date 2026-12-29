#ifndef EXECUTION_H
#define EXECUTION_H

#include <stddef.h>

#include "database.h"
#include "parser.h"

/*
 * Execute a parsed SQL statement and print its result to stdout.
 * Errors are reported on stderr.
 *
 * Returns:
 *  0  -> Success
 * -1  -> Execution error
 */
int execute_statement(
    Database *db,
    const SQLStatement *statement
);

/*
 * Receives one result row. `values` is only valid during the call.
 * A nonzero return value stops the query.
 */
typedef int (*RowCallback)(
    void *context,
    const SQLValue *values,
    size_t value_count
);

/*
 * Run a SELECT and pass each row to `callback` instead of printing it.
 * Rows arrive in primary key order, or in insertion order for tables
 * without a primary key.
 *
 * Returns 0 on success, -1 on error or if the callback stopped the query.
 */
int execute_select(
    Database *db,
    const SelectStatement *statement,
    RowCallback callback,
    void *context
);

#endif
