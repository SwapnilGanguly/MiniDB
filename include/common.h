#ifndef COMMON_H
#define COMMON_H

#include <stdint.h>

/* Database configuration */
#define MINIDB_PAGE_SIZE 4096
#define MINIDB_VERSION 1

/* Database identification */
#define MINIDB_MAGIC "MINIDB01"
#define MINIDB_MAGIC_SIZE 8

/* Database header offsets */
#define HEADER_MAGIC_OFFSET 0
#define HEADER_VERSION_OFFSET 8
#define HEADER_PAGE_SIZE_OFFSET 12
#define HEADER_PAGE_COUNT_OFFSET 16
#define HEADER_ROOT_PAGE_ID_OFFSET 20
#define HEADER_CATALOG_ROOT_PAGE_ID_OFFSET 24
#define HEADER_FREE_LIST_PAGE_ID_OFFSET 28
#define HEADER_DATABASE_ID_OFFSET 32 /* 8 bytes */

#endif
