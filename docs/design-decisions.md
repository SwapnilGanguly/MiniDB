# Design decisions

Each section describes a choice, the reason for it, and its price.

## Serialize explicitly

Pages are encoded byte by byte instead of copying C structures. An early
version of the leaf node took 4908 bytes in memory, which is more than a
page. Separate formats for memory and disk solved this, and files do not
depend on compiler padding or byte order.

*Price:* more code, and some time for decoding.

## Rows in heap pages, keys in the index

The B+ Tree stores record locations, not rows. Nodes have a fixed layout and
hold up to 408 entries, so the tree stays shallow.

*Price:* reading a row takes one more page access than it would if leaves
contained the rows.

## 32-bit keys

Index keys are 32-bit numbers, which keeps the tree simple. That is why a
primary key must be an integer in the 32-bit range, while other integers have
64 bits.

*Price:* no text keys, and at most about 4.3 billion row IDs per table.

## Log whole pages

The log contains complete pages rather than the individual changes. Redo and
undo then just write pages, which works the same for rows, indexes and the
catalog. It also repairs pages that were only partly written during a power
failure.

*Price:* a larger log. Changing one small row logs every page involved.

## Write pages before commit if necessary, and after commit when convenient

Uncommitted pages may be written to the file ("steal"), so a transaction can
change more pages than the buffer pool holds. Committed pages need not be
written at once ("no force"), so a commit only has to write the log.

*Price:* recovery needs both undo and redo.

## Keep undo copies in memory

A rollback restores pages from memory without reading the log.

*Price:* a transaction that changes very many pages needs memory for a copy
of each.

## Force every commit to disk

A commit that was reported as successful survives a power failure.

*Price:* about 4.5 ms per commit on the test machine. Use one transaction for
many changes.

## One lock for the whole database

One writer or many readers is easy to reason about. It gives serializable
transactions without deadlocks, and recovery can rely on transactions never
overlapping.

*Price:* writers wait for each other even if they use different tables, and
readers wait while a transaction is open.

## One small module for all disk writes

Everything that changes a file goes through `disk.c`. A test can therefore
record each write, rebuild what a crash at any moment could have left behind,
and check the recovery. This covers more than killing processes can,
because a killed process does not lose what the operating system has cached.

## Known limitations

- **Undetected damage:** pages in the database file have no checksums. Broken
  links and invalid formats are reported, but a changed value inside a row may
  be returned without an error. Only the log has checksums.
- **The file never shrinks:** space from deleted rows is reused within the
  same table, and released index pages by any table, but no space is returned
  to the operating system.
- **Only the primary key is indexed:** all other conditions read every row in
  the range.
- **Linear search for space:** an insert looks through the heap directory from
  the start, which becomes slower for very large tables.
- **One process at a time:** sessions are threads within one process. There is
  no server.
- **Linux only:** other systems have not been tested.

## Possible next steps

Page checksums, secondary indexes, `ORDER BY` and aggregates, `NULL`,
`DROP TABLE`, joins, and locks per table.
