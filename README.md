<div align="center">

# MiniDB

**A relational database engine built from scratch in C**

![Language: C11](https://img.shields.io/badge/language-C11-blue)
![Platform: Linux](https://img.shields.io/badge/platform-Linux-lightgrey)
![Dependencies: none](https://img.shields.io/badge/dependencies-none-brightgreen)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)

[Quick start](#quick-start) ·
[SQL reference](#sql-reference) ·
[How it works](#how-it-works) ·
[Performance](#performance) ·
[Testing](#testing) ·
[Documentation](#documentation)

</div>

MiniDB stores tables in a single file, finds rows through B+ Tree indexes,
understands SQL, and keeps committed data safe when the program crashes or the
power fails. Every layer is written by hand, from the bytes on disk to the SQL
parser, using only the C standard library and POSIX.

It is an educational project that shows how the parts of a real database fit
together. It is not meant for production data.

## Features

| | |
|---|---|
| **SQL engine** | `CREATE TABLE`, `INSERT`, `SELECT`, `UPDATE`, `DELETE`, and `WHERE` with `AND` / `OR` |
| **Page storage** | 4 KB slotted pages with variable-length rows and reuse of free space |
| **B+ Tree indexes** | One persistent tree per table, with splitting, merging and range scans |
| **Buffer pool** | 256 pages in memory, LRU replacement, pinning, dirty-page tracking |
| **Transactions** | `BEGIN`, `COMMIT`, `ROLLBACK`; a failing statement leaves no trace |
| **Concurrency** | Many readers or one writer at a time, serializable, free of deadlocks |
| **Crash recovery** | Write-ahead log with checksums, redo, undo and checkpoints |

## Quick start

You need Linux, GCC and Make.

```bash
git clone https://github.com/SwapnilGanguly/MiniDB.git
cd MiniDB
make
./build/minidb
```

Statements end with a semicolon and can span several lines:

```text
minidb> CREATE TABLE students (id INT PRIMARY KEY, name TEXT, age INT);
Table created successfully.
minidb> INSERT INTO students VALUES (1, 'Swapnil', 24);
1 record inserted.
minidb> INSERT INTO students VALUES (2, 'Rahul', 23);
1 record inserted.
minidb> SELECT * FROM students;
+----+---------+-----+
| id | name    | age |
+----+---------+-----+
| 1  | Swapnil | 24  |
| 2  | Rahul   | 23  |
+----+---------+-----+
2 rows returned.
minidb> UPDATE students SET age = 25 WHERE id = 1;
1 record updated.
minidb> BEGIN;
Transaction started.
minidb> DELETE FROM students;
2 records deleted.
minidb> ROLLBACK;
Transaction rolled back.
minidb> SELECT name, age FROM students WHERE age >= 24 OR name = 'Rahul';
+---------+-----+
| name    | age |
+---------+-----+
| Swapnil | 25  |
| Rahul   | 23  |
+---------+-----+
2 rows returned.
```

### More ways to run it

```bash
./build/minidb school.db                # Use, or create, another database
./build/minidb school.db < script.sql   # Run a script
```

A script's exit code is 1 if any statement failed.

### Shell commands

| Command | Purpose |
|---|---|
| `.tables` | List all tables |
| `.schema [table]` | Show table definitions |
| `.stats` | Show buffer pool and log statistics |
| `.help` | Show a summary of the syntax |
| `.exit` | Leave MiniDB (also `EXIT` or `QUIT`) |

> [!IMPORTANT]
> While a database is open, and after a crash, recent changes are in the file
> `<database>-wal`. Don't delete it or separate it from the database. MiniDB
> removes it when it closes normally.

## SQL reference

```sql
CREATE TABLE name (column INT|TEXT [PRIMARY KEY], ...);
INSERT INTO name VALUES (value, ...);
SELECT *|column, ... FROM name [WHERE condition];
UPDATE name SET column = value, ... [WHERE condition];
DELETE FROM name [WHERE condition];
BEGIN;  COMMIT;  ROLLBACK;
```

- A condition compares a column with a value using `=`, `!=`, `<`, `>`, `<=`
  or `>=`. Conditions are joined with `AND` and `OR`; `AND` binds more
  tightly.
- `INT` (or `INTEGER`) is a 64-bit integer. A primary key must be an `INT` in
  the 32-bit range, -2147483648 to 2147483647.
- `TEXT` holds up to 255 bytes. Write `''` for a quote inside a string.
- Keywords are not case-sensitive. Names of tables and columns are.
- Rows are returned in primary key order, or in insertion order if the table
  has no primary key.

| Limit | Value |
|---|---|
| Columns per table | 16 |
| Length of a name | 63 characters |
| Conditions in a `WHERE` clause | 8 |
| Size of a row | about 4,000 bytes |

## How it works

```mermaid
flowchart TD
    Shell["Shell"] --> Session["Session and locks"]
    Session --> Parser["Tokenizer and parser"]
    Parser --> Execution["Execution engine"]
    Execution --> Catalog["Catalog: tables and schemas"]
    Execution --> BTree["B+ Tree indexes"]
    Execution --> Heap["Heap: rows in slotted pages"]
    Execution --> Transactions["Transactions"]
    Catalog --> Pool["Pager and buffer pool"]
    BTree --> Pool
    Heap --> Pool
    Transactions --> Wal["Write-ahead log"]
    Pool --> Database[("Database file")]
    Wal --> Log[("Log file")]
```

- **Finding a row:** a condition on the primary key becomes a key range. The
  B+ Tree returns where those rows are stored, so only their pages are read.
- **Committing:** the changed pages are written to the log, which is forced to
  disk before success is reported. The database file is updated later.
- **Recovering:** when a database is opened after a crash, committed
  transactions are redone from the log and unfinished ones are undone.

[docs/architecture.md](docs/architecture.md) explains all of this in detail,
including the file formats.

## Performance

Measured through the complete SQL path on a laptop with an Intel Core i5-4210U
and a SATA SSD, with 10,000 rows:

| Operation | Time |
|---|---:|
| Find a row by primary key | 0.003 ms |
| Find a row without an index | 1.24 ms |
| Read the whole table | 1.81 ms |
| Insert all rows in one transaction | 109 ms |
| Open the database after a crash | 26 ms |

A commit takes about 4.5 ms because it waits for the disk, so put many inserts
into one transaction. Run `make bench` to measure your own machine, and see
[docs/benchmarks.md](docs/benchmarks.md) for the method and all results.

## Testing

```bash
make -j4 test           # All 14 test programs
make -j4 sanitize       # The same with AddressSanitizer and UBSan
make sanitize-threads   # The concurrency test with ThreadSanitizer
```

Besides ordinary unit and SQL tests, the suite includes:

- **Simulated power failures** at every disk write of a random workload, more
  than 3,000 in total, including failures during recovery itself
- **Real processes killed** at different moments while they commit
- **Damaged database files**, which must not cause a crash or an endless loop
- **Random operations** whose results are compared with a simple model
- **Concurrent sessions** that transfer money while others check the total

## Project structure

```text
MiniDB/
├── include/    Interfaces; each header describes its module
├── src/        The database engine and the shell
├── tests/      14 test programs
├── bench/      Benchmark program
├── docs/       Architecture, design decisions, benchmarks, notes
├── data/       Default location of databases
└── Makefile
```

## Limitations

MiniDB deliberately stays small. It does not support:

- `NULL`, or types other than `INT` and `TEXT`
- `JOIN`, `ORDER BY`, `GROUP BY`, aggregates such as `COUNT`, and expressions
  such as `age + 1`
- Parentheses in conditions, or comparing two columns
- `DROP TABLE`, `ALTER TABLE`, or indexes on other columns
- Column lists or several rows in one `INSERT`, and SQL comments
- More than one process using a database at the same time

Database pages have no checksums, so a stored value that changes on disk may go
unnoticed. [docs/design-decisions.md](docs/design-decisions.md) lists the other
known limitations and possible next steps.

## Documentation

| Document | Content |
|---|---|
| [Architecture](docs/architecture.md) | Modules, file formats, and the path of a statement, commit and recovery |
| [Design decisions](docs/design-decisions.md) | Why it was built this way, and what each choice costs |
| [Benchmarks](docs/benchmarks.md) | Method and complete results |
| [Project notes](docs/Notes.txt) | The original plan and development log |

## License

MiniDB is available under the [MIT License](LICENSE).

Built by [Swapnil Ganguly](https://github.com/SwapnilGanguly).
