#ifndef LOCK_H
#define LOCK_H

/*
 * A readers-writer lock with timeouts.
 *
 * Any number of holders can share the lock, or one can hold it
 * exclusively. A waiting writer goes before readers that arrive later,
 * so a steady stream of readers cannot starve writers.
 *
 * The lock belongs to whoever acquired it, not to a particular thread,
 * so a session may move between threads. It is not recursive.
 */

typedef struct DatabaseLock DatabaseLock;

/* Returns NULL if resources run out. */
DatabaseLock *lock_create(void);

/* Nobody may be holding the lock or waiting for it. */
void lock_destroy(DatabaseLock *lock);

/*
 * Wait up to timeout_ms milliseconds for the lock.
 * Return 0 when it has been acquired, 1 on timeout and -1 on error.
 */
int lock_acquire_shared(DatabaseLock *lock, int timeout_ms);
int lock_acquire_exclusive(DatabaseLock *lock, int timeout_ms);

void lock_release_shared(DatabaseLock *lock);
void lock_release_exclusive(DatabaseLock *lock);

#endif
