#ifndef DATABASE_H
#define DATABASE_H

#include "pager.h"

/*
 * Represents an open MiniDB database.
 */
typedef struct {
    Pager pager;
} Database;

int database_create(Database *db, const char *filename);

int database_open(Database *db, const char *filename);

int database_close(Database *db);

#endif