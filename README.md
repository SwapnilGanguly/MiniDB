# MiniDB

A lightweight relational database engine built from scratch in C, with
page-based storage, B+ Tree indexes, an SQL engine, a buffer pool,
transactions, a write-ahead log and crash recovery. It uses nothing but the
C standard library and POSIX.

MiniDB is an educational project. It shows how the parts of a database work
together, and is not meant for production data.

## Features

- **SQL:** `CREATE TABLE`, `INSERT`, `SELECT`, `UPDATE`, `DELETE`, `WHERE`
  with `AND` and `OR`, and `BEGIN`, `COMMIT`, `ROLLBACK`
- **Storage:** one file of 4 KB pages, with variable-length rows in slotted
  pages
- **Indexes:** a persistent B+ Tree for every table, used for conditions on
  the primary key
- **Buffer pool:** 256 pages with LRU replacement
- **Transactions:** rollback, and statements that take effect completely or
  not at all
- **Concurrency:** several sessions in one process, many readers or one
  writer at a time
- **Durability:** committed changes survive a crash or a power failure

## Getting started

You need Linux, GCC and Make.

```bash
git clone https://github.com/SwapnilGanguly/MiniDB.git
cd MiniDB
make
./build/minidb              # uses data/minidb.db
./build/minidb school.db    # uses, or creates, another file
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

A script can be run with `./build/minidb school.db < script.sql`. The exit
code is 1 if any statement failed.

| Command | Purpose |
|---|---|
| `.tables` | List all tables |
| `.schema [table]` | Show table definitions |
| `.stats` | Show buffer pool and log statistics |
| `.help` | Show a summary of the syntax |
| `.exit` | Leave MiniDB (also `EXIT` or `QUIT`) |

> **Keep the `-wal` file.** While a database is open, and after a crash,
> recent changes are in `<database>-wal`. Don't delete it or separate it from
> the database. MiniDB removes it when it closes normally.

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

### Not supported

- `NULL`, and types other than `INT` and `TEXT`
- `JOIN`, `ORDER BY`, `GROUP BY`, aggregates such as `COUNT`, and expressions
  such as `age + 1`
- Parentheses in conditions, and comparing two columns
- `DROP TABLE`, `ALTER TABLE`, and indexes on other columns
- Column lists or several rows in one `INSERT`
- SQL comments

## Development

```bash
make -j4 test           # Run all 14 test programs
make -j4 sanitize       # The same with AddressSanitizer and UBSan
make sanitize-threads   # The concurrency test with ThreadSanitizer
make bench              # Measure performance
make clean
```

The tests include simulated power failures at every disk write of a
workload, processes that are killed at random moments, damaged database
files, and random operations that are compared with a simple model.

With 10,000 rows on a 2014 laptop processor, finding a row by primary key
takes about 3 microseconds, compared with about 1.2 milliseconds without an
index. A commit takes about 4.5 milliseconds, because it waits for the disk,
so put many inserts into one transaction. See
[docs/benchmarks.md](docs/benchmarks.md) for all results.

## Documentation

- [Architecture](docs/architecture.md): the components, the file formats, and
  what happens during a statement, a commit and a recovery
- [Design decisions](docs/design-decisions.md): why it was built this way,
  and the known limitations
- [Benchmarks](docs/benchmarks.md): method and results
- [Project notes](docs/Notes.txt): the original plan and development log

## License

[MIT](LICENSE)
