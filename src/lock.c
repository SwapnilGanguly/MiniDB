/* For clock_gettime() and pthread_condattr_setclock(). */
#define _POSIX_C_SOURCE 200809L

#include "lock.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <time.h>

struct DatabaseLock {
    pthread_mutex_t mutex; /* Protects the fields below */
    pthread_cond_t changed;

    int readers;
    int writer;
    int waiting_writers;
};

DatabaseLock *lock_create(void) {
    DatabaseLock *lock = calloc(1, sizeof(*lock));
    pthread_condattr_t attributes;

    if (lock == NULL) {
        return NULL;
    }

    if (pthread_condattr_init(&attributes) != 0) {
        free(lock);
        return NULL;
    }

    /* A monotonic clock keeps timeouts correct if the time is changed. */
    int failed =
        pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC) != 0 ||
        pthread_cond_init(&lock->changed, &attributes) != 0;

    pthread_condattr_destroy(&attributes);

    if (!failed && pthread_mutex_init(&lock->mutex, NULL) != 0) {
        pthread_cond_destroy(&lock->changed);
        failed = 1;
    }

    if (failed) {
        free(lock);
        return NULL;
    }

    return lock;
}

void lock_destroy(DatabaseLock *lock) {
    if (lock == NULL) {
        return;
    }

    pthread_cond_destroy(&lock->changed);
    pthread_mutex_destroy(&lock->mutex);
    free(lock);
}

static struct timespec deadline_after(int timeout_ms) {
    struct timespec deadline;

    if (timeout_ms < 0) {
        timeout_ms = 0;
    }

    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;

    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    return deadline;
}

int lock_acquire_shared(DatabaseLock *lock, int timeout_ms) {
    struct timespec deadline = deadline_after(timeout_ms);
    int error = 0;

    pthread_mutex_lock(&lock->mutex);

    while ((lock->writer || lock->waiting_writers > 0) && error == 0) {
        error = pthread_cond_timedwait(
            &lock->changed, &lock->mutex, &deadline
        );
    }

    /* The lock may have become free at the moment of the timeout. */
    int available = !lock->writer && lock->waiting_writers == 0;

    if (available) {
        lock->readers++;
    }

    pthread_mutex_unlock(&lock->mutex);

    return available ? 0 : error == ETIMEDOUT ? 1 : -1;
}

int lock_acquire_exclusive(DatabaseLock *lock, int timeout_ms) {
    struct timespec deadline = deadline_after(timeout_ms);
    int error = 0;

    pthread_mutex_lock(&lock->mutex);
    lock->waiting_writers++;

    while ((lock->writer || lock->readers > 0) && error == 0) {
        error = pthread_cond_timedwait(
            &lock->changed, &lock->mutex, &deadline
        );
    }

    int available = !lock->writer && lock->readers == 0;

    lock->waiting_writers--;

    if (available) {
        lock->writer = 1;
    } else {
        /* Readers may have been waiting only because of this writer. */
        pthread_cond_broadcast(&lock->changed);
    }

    pthread_mutex_unlock(&lock->mutex);

    return available ? 0 : error == ETIMEDOUT ? 1 : -1;
}

void lock_release_shared(DatabaseLock *lock) {
    pthread_mutex_lock(&lock->mutex);
    lock->readers--;
    pthread_cond_broadcast(&lock->changed);
    pthread_mutex_unlock(&lock->mutex);
}

void lock_release_exclusive(DatabaseLock *lock) {
    pthread_mutex_lock(&lock->mutex);
    lock->writer = 0;
    pthread_cond_broadcast(&lock->changed);
    pthread_mutex_unlock(&lock->mutex);
}
