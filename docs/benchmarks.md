# Benchmarks

Run them with:

```bash
make bench              # 5 rounds
make bench ROUNDS=9     # as used for the results below
```

The program is `bench/benchmark.c`. Its purpose is to understand how
MiniDB behaves, not to compete with mature databases.

## Method

- Every operation is an SQL statement that goes through the tokenizer,
  parser and execution engine.
- Commits are forced to disk, exactly as in normal use.
- Every workload checks its result.
- Times are the median of 9 rounds, with the fastest and slowest round
  next to it. The processor is kept busy for 50 ms before each
  measurement, because it otherwise runs slowly after waiting for the disk.
- Rows look like `(id INT PRIMARY KEY, n INT, name TEXT)`, with names such
  as `customer number 42`.

Measured on January 1, 2027, on a laptop with an Intel Core i5-4210U,
8 GB of memory and a SATA SSD (Kingston UV500), using Linux 7.0, ext4,
GCC 15.2 and `-O2`.

What the columns mean:

- **Page accesses:** pages requested from the buffer pool.
- **Pages read:** pages the buffer pool had to get from the file. The
  operating system may still have had them in its own cache, so this is not
  the number of physical reads.
- **Disk writes, KB written, Syncs:** for the database file and the
  write-ahead log together.
- **Peak memory:** for the whole process, including the benchmark itself.

## Results

| Rows | Workload | Operations | Time (ms) | Min-max (ms) | Per operation (us) | Page accesses | Pages read | Disk writes | KB written | Syncs | Peak memory (MB) |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1000 | Insert, one commit per row | 1000 | 4493.62 | 4331.58-4706.52 | 4493.6 | 17411 | 17 | 5061 | 12400 | 1004 | 3.8 |
| 1000 | Insert, one transaction | 1000 | 21.00 | 13.51-25.57 | 21.0 | 14409 | 17 | 40 | 152 | 1 | 3.8 |
| 1000 | Close (checkpoint) | 1 | 7.57 | 5.99-10.06 | 7567.7 | - | - | 21 | 84 | 2 | 3.8 |
| 1000 | Open after a clean close | 1 | 7.67 | 5.93-9.60 | 7674.9 | 0 | 0 | 1 | 0 | 3 | 3.8 |
| 1000 | Look up existing keys | 1000 | 2.97 | 2.82-3.48 | 3.0 | 6003 | 19 | 0 | 0 | 0 | 3.8 |
| 1000 | Look up missing keys | 1000 | 2.65 | 2.59-2.82 | 2.7 | 5003 | 0 | 0 | 0 | 0 | 3.8 |
| 1000 | Look up existing keys, 8-page buffer pool | 1000 | 4.36 | 4.32-4.85 | 4.4 | 6003 | 1248 | 0 | 0 | 0 | 3.8 |
| 1000 | Look up by a column without an index | 20 | 2.30 | 2.27-4.92 | 114.8 | 20340 | 19 | 0 | 0 | 0 | 3.8 |
| 1000 | Full table scan | 20 | 3.37 | 3.31-7.17 | 168.3 | 20340 | 0 | 0 | 0 | 0 | 3.8 |
| 1000 | Update by key, one transaction | 1000 | 11.21 | 10.47-20.26 | 11.2 | 12016 | 1 | 15 | 52 | 1 | 3.8 |
| 1000 | Delete by key, one transaction | 1000 | 12.30 | 11.63-22.81 | 12.3 | 14719 | 1 | 22 | 80 | 1 | 3.8 |
| 1000 | Open after a crash (recovery) | 1 | 18.57 | 13.01-21.04 | 18565.4 | 0 | 0 | 26 | 100 | 5 | 3.8 |
| 10000 | Insert, one transaction | 10000 | 108.90 | 105.68-132.65 | 10.9 | 158783 | 166 | 338 | 1349 | 1 | 3.8 |
| 10000 | Close (checkpoint) | 1 | 8.61 | 7.56-12.19 | 8609.9 | - | - | 170 | 680 | 2 | 3.8 |
| 10000 | Open after a clean close | 1 | 6.60 | 5.63-10.70 | 6604.6 | 0 | 0 | 1 | 0 | 3 | 3.8 |
| 10000 | Look up existing keys | 10000 | 30.88 | 28.61-36.14 | 3.1 | 60048 | 168 | 0 | 0 | 0 | 3.8 |
| 10000 | Look up missing keys | 10000 | 26.58 | 26.10-30.65 | 2.7 | 50048 | 0 | 0 | 0 | 0 | 3.8 |
| 10000 | Look up existing keys, 8-page buffer pool | 10000 | 55.11 | 52.25-71.60 | 5.5 | 60048 | 20051 | 0 | 0 | 0 | 3.8 |
| 10000 | Look up by a column without an index | 20 | 24.89 | 22.62-26.23 | 1244.5 | 203400 | 168 | 0 | 0 | 0 | 3.8 |
| 10000 | Full table scan | 20 | 36.26 | 33.48-41.74 | 1812.8 | 203400 | 0 | 0 | 0 | 0 | 3.8 |
| 10000 | Update by key, one transaction | 10000 | 80.22 | 75.23-104.81 | 8.0 | 120165 | 1 | 119 | 471 | 1 | 3.8 |
| 10000 | Delete by key, one transaction | 10000 | 90.96 | 86.33-110.09 | 9.1 | 139968 | 1 | 171 | 681 | 1 | 3.8 |
| 10000 | Open after a crash (recovery) | 1 | 26.20 | 23.34-122.54 | 26197.4 | 0 | 0 | 175 | 696 | 5 | 3.8 |

## What the results show

- **The index works.** With 10,000 rows, finding a row by primary key takes
  3.1 us. Finding it by a column without an index takes 1,245 us, about 400
  times as long, because every row is read.
- **Lookups barely slow down as the table grows.** They take 3.0 us with
  1,000 rows and 3.1 us with 10,000. Without the index, ten times as many
  rows take about eleven times as long.
- **Commits dominate small writes.** A row with its own commit takes 4.5 ms,
  nearly all of it waiting for the disk. In one transaction of 1,000 rows, a
  row takes 21 us, over 200 times less. Many changes belong in one
  transaction.
- **The buffer pool saves file access.** 10,000 lookups read 168 pages from
  the file with the default pool of 256 pages, and 20,051 with a pool of 8.
  The time rises only from 31 to 55 ms, because the operating system's cache
  supplies the pages. With a cold cache, the difference would be larger.
- **Recovery is quick.** Opening after a crash takes 26 ms with 10,000 rows
  in the log, compared with 7 ms after a clean close. A checkpoint at 4 MB
  keeps the log, and so the recovery time, limited.
- **Memory use stays small:** under 4 MB.

## Limits of these measurements

- The 10,000-row table takes up less than 1 MB, so it fits into the default
  buffer pool. Much larger tables were not measured.
- Only one session is active. Waiting for locks is not measured.
- Times that include disk syncs vary. One recovery took 123 ms instead of
  the usual 26 ms.
