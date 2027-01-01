# Architecture

## Overview

```text
          main.c (shell)
                |
           session.c ------------ lock.c
                |
   tokenizer.c -> parser.c -> execution.c
                                 |
         +-----------+-----------+-----------+
         |           |           |           |
     catalog.c    btree.c     heap.c   transaction.c
         |           |           |           |
         |           |     slotted_page.c    |
         |           |     record.c          |
         +-----------+-----+-----+           |
                           |                 |
                        pager.c              |
                           |                 |
                     buffer_pool.c         wal.c
                           |                 |
                           +---- disk.c -----+
                                   |
                        database file, log file
```

| Module | Responsibility |
|---|---|
| `main` | The `minidb>` shell: reads statements and commands |
| `session` | One user of the database; takes the locks |
| `lock` | Readers-writer lock with timeouts |
| `tokenizer`, `parser` | Turn SQL text into an `SQLStatement` |
| `execution` | Runs statements, checks types, chooses index ranges |
| `catalog` | Table names, schemas and the location of their data |
| `btree` | B+ Tree index: key to record location |
| `heap` | Finds space for records in the pages of a table |
| `slotted_page` | Layout of records inside one page |
| `record` | Converts rows to bytes and back |
| `transaction` | Commit, rollback and checkpoints |
| `wal` | Reads and writes the write-ahead log |
| `recovery` | Repairs the database after a crash |
| `pager` | Access to pages by number, allocation, free pages |
| `buffer_pool` | Keeps recently used pages in memory |
| `database` | Creates, opens and closes databases |
| `disk` | The only module that changes the two files |

Each header in `include/` describes its interface in detail.

## File formats

All integers are little-endian and are written byte by byte. C structures are
never written directly.

### Database file

The file is a sequence of 4096-byte pages. Page 0 is the header:

| Offset | Size | Content |
|---:|---:|---|
| 0 | 8 | Magic `MINIDB01` |
| 8 | 4 | Format version |
| 12 | 4 | Page size |
| 16 | 4 | Number of pages |
| 20 | 4 | Root of a database-wide B+ Tree; not used by SQL tables |
| 24 | 4 | First catalog page |
| 28 | 4 | First free page |
| 32 | 8 | Random database ID |

Page number 0 stands for "none" in all references, since the header can
never be their target. The other pages are of these kinds:

| Page | Content |
|---|---|
| Catalog | Up to 56 tables: name, index root, schema page. Pages are linked. |
| Schema | Column names and types, and the first heap directory page |
| Heap directory | Up to 680 heap pages of a table with their free space. Pages are linked. |
| Heap | Slotted page with the rows of a table |
| B+ Tree internal node | Up to 510 keys and 511 children |
| B+ Tree leaf | Up to 408 keys with record locations, and the next leaf |
| Free | Link to the next free page |

A **record location** is a page number and a slot number. In a slotted page,
the slot directory grows from the start and the records grow from the end, so
a record can move within its page without changing its location.

A **record** is the number of values, followed by a type byte and the value
for each column: 8 bytes for an integer, or a 2-byte length and the text.

### Log file

The log is named `<database>-wal`. It has a 32-byte header with the page size
and the ID of its database, followed by records:

| Record | Meaning |
|---|---|
| `BEGIN` | A transaction has started |
| `PAGE_BEFORE` | A page as it was before the transaction, for undo |
| `PAGE_AFTER` | A page as it is at commit, for redo |
| `COMMIT` | The transaction is complete |

Each record has a CRC-32 checksum and a sequence number. Reading stops at the
first record that is incomplete or damaged. `include/wal.h` lists all offsets.

## Running a statement

For `SELECT * FROM students WHERE id = 1;`:

1. The shell passes the text to the tokenizer and parser, which report syntax
   errors.
2. The session takes the shared lock. Statements that change data take the
   exclusive lock.
3. The execution engine loads the schema from the catalog and checks the names
   and types in the statement.
4. It derives a key range from the conditions on the primary key. Without such
   conditions, the range covers the whole table.
5. The B+ Tree returns the record locations in that range. Each record is read
   from its heap page, decoded, and checked against the complete `WHERE`
   clause.

Tables without a primary key are indexed by a hidden row ID that rises with
each insert. Signed keys are mapped to unsigned ones by flipping the sign
bit, which keeps their order.

## Buffer pool

Pages are read and changed in memory. Code that uses a page pins it, and a
pinned page cannot be evicted. When a frame is needed, the least recently used
unpinned page is removed, after being written to the file if it was modified.

## Transactions

Every statement outside `BEGIN ... COMMIT` is its own transaction.

Before a page is changed for the first time in a transaction, a copy is kept
in memory. `ROLLBACK` puts these copies back. Each statement inside a
transaction also has its own copies, so a failing statement is undone without
losing the earlier ones.

**Commit:**

1. Append the new content of every changed page to the log.
2. Append a `COMMIT` record.
3. Force the log to disk. Only then is success reported.

**Eviction before commit:** if a page with uncommitted changes must leave the
buffer pool, its old content is first forced to disk in the log.

**Checkpoint:** when the log reaches 4 MB, and when the database is closed,
all modified pages are written to the database file, the file is forced to
disk, and then the log is emptied.

## Recovery

Opening a database that was not closed properly repairs it first:

1. Read the log and note which transactions have a `COMMIT` record.
2. Go through the log in order. Write the `PAGE_AFTER` pages of committed
   transactions and the `PAGE_BEFORE` pages of all others.
3. Force the database file to disk, then empty the log.

Transactions never overlap, so the last suitable image of a page is the right
one. If recovery is interrupted, it simply starts again.

If the disk reports an error while a commit is being forced to disk, nobody
can know whether it was stored. MiniDB then refuses further work until the
database is reopened and recovery has settled the question.

## Concurrency

Threads share an open database through sessions. There is one readers-writer
lock for the whole database. `SELECT` takes it shared, other statements take
it exclusively, and `BEGIN` takes it exclusively until the end of the
transaction. Transactions are therefore serializable, and deadlocks are
impossible. A statement that waits longer than 5 seconds fails without having
any effect.

The database file is locked while it is open, so a second process cannot open
it.

## Tests

| Test | Subject |
|---|---|
| `test_tokenizer`, `test_parser` | SQL text to statements |
| `test_storage` | Pager, slotted pages and B+ Tree basics |
| `test_btree_context`, `test_btree_delete` | Independent trees, deletion |
| `test_catalog`, `test_catalog_header` | Table metadata |
| `test_execution`, `test_sql` | Statements, errors, comparison with a model |
| `test_buffer_pool` | Caching, eviction, I/O errors |
| `test_transaction` | Rollback and failures at every point |
| `test_concurrency` | Locks and parallel sessions |
| `test_recovery` | Simulated power failures, killed processes |
| `test_integration` | The `minidb` program, limits, damaged files |
