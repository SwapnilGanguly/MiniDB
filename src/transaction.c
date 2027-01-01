/* For fileno(). */
#define _DEFAULT_SOURCE

#include "transaction.h"

#include "disk.h"
#include "wal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NO_IMAGE SIZE_MAX

/* A page as it was before it was first changed. */
typedef struct {
    uint32_t page_id;
    size_t next_in_bucket;
    unsigned char *data;
    int logged; /* The image is durable in the write-ahead log */
} PageImage;

/*
 * Everything needed to return the database to an earlier point: the
 * in-memory header fields and the before-images of changed pages.
 */
typedef struct {
    int active;

    uint32_t page_count;
    uint32_t free_list_page_id;
    uint32_t root_page_id;
    uint32_t catalog_root_page_id;

    PageImage *images;
    size_t count;
    size_t capacity;

    /* Hash table with `capacity` buckets, from page ID to image. */
    size_t *buckets;
} UndoLog;

struct TransactionManager {
    uint64_t id;
    TransactionState state;

    Wal *wal;
    int begin_logged; /* The log has a BEGIN record for this transaction */
    uint64_t checkpoint_size;
    int checkpoint_failed;

    UndoLog transaction;
    UndoLog statement;
};

/* ============================================================
 * UNDO LOG
 * ============================================================ */

static void undo_log_start(UndoLog *log, const Database *db) {
    memset(log, 0, sizeof(*log));

    log->active = 1;
    log->page_count = db->pager.page_count;
    log->free_list_page_id = db->pager.free_list_page_id;
    log->root_page_id = db->root_page_id;
    log->catalog_root_page_id = db->catalog_root_page_id;
}

static void undo_log_clear(UndoLog *log) {
    for (size_t i = 0; i < log->count; i++) {
        free(log->images[i].data);
    }

    free(log->images);
    free(log->buckets);
    memset(log, 0, sizeof(*log));
}

static int undo_log_contains(const UndoLog *log, uint32_t page_id) {
    if (log->capacity == 0) {
        return 0;
    }

    size_t index = log->buckets[page_id % log->capacity];

    while (index != NO_IMAGE) {
        if (log->images[index].page_id == page_id) {
            return 1;
        }

        index = log->images[index].next_in_bucket;
    }

    return 0;
}

static void link_image(UndoLog *log, size_t index) {
    size_t *bucket =
        &log->buckets[log->images[index].page_id % log->capacity];

    log->images[index].next_in_bucket = *bucket;
    *bucket = index;
}

/* Make room for at least `count` images in total. */
static int undo_log_reserve(UndoLog *log, size_t count) {
    if (count <= log->capacity) {
        return 0;
    }

    size_t capacity = log->capacity == 0 ? 16 : log->capacity;

    while (capacity < count) {
        capacity *= 2;
    }

    size_t *buckets = malloc(capacity * sizeof(*buckets));

    if (buckets == NULL) {
        return -1;
    }

    PageImage *images = realloc(log->images, capacity * sizeof(*images));

    if (images == NULL) {
        free(buckets);
        return -1;
    }

    free(log->buckets);
    log->images = images;
    log->buckets = buckets;
    log->capacity = capacity;

    for (size_t i = 0; i < capacity; i++) {
        buckets[i] = NO_IMAGE;
    }

    for (size_t i = 0; i < log->count; i++) {
        link_image(log, i);
    }

    return 0;
}

/* Takes ownership of `data`. The capacity must have been reserved. */
static void undo_log_add(
    UndoLog *log,
    uint32_t page_id,
    unsigned char *data,
    int logged
) {
    log->images[log->count].page_id = page_id;
    log->images[log->count].data = data;
    log->images[log->count].logged = logged;
    link_image(log, log->count);
    log->count++;
}

/*
 * Called by the pager just before a page changes.
 */
static int save_before_image(
    void *context,
    uint32_t page_id,
    const unsigned char *data
) {
    TransactionManager *manager = context;
    UndoLog *log = manager->statement.active
        ? &manager->statement
        : &manager->transaction;

    /*
     * Pages added after the log was started need no image: undoing
     * simply removes them again.
     */
    if (!log->active || page_id >= log->page_count ||
        undo_log_contains(log, page_id)) {
        return 0;
    }

    unsigned char *copy = malloc(MINIDB_PAGE_SIZE);

    if (copy == NULL || undo_log_reserve(log, log->count + 1) != 0) {
        free(copy);
        return -1;
    }

    memcpy(copy, data, MINIDB_PAGE_SIZE);
    undo_log_add(log, page_id, copy, 0);

    return 0;
}

/* ============================================================
 * WRITE-AHEAD LOGGING
 * ============================================================ */

static int log_begin(TransactionManager *manager) {
    if (!manager->begin_logged) {
        if (wal_append(
                manager->wal, WAL_BEGIN, manager->id, 0, NULL) != 0) {
            return -1;
        }

        manager->begin_logged = 1;
    }

    return 0;
}

static PageImage *undo_log_find(UndoLog *log, uint32_t page_id) {
    for (size_t i = log->capacity == 0
             ? NO_IMAGE
             : log->buckets[page_id % log->capacity];
         i != NO_IMAGE;
         i = log->images[i].next_in_bucket) {
        if (log->images[i].page_id == page_id) {
            return &log->images[i];
        }
    }

    return NULL;
}

/*
 * Log every before-image of the transaction that is not in the log yet.
 *
 * A statement's image is the page before the *transaction* only if the
 * transaction has no older image of that page.
 */
static int log_before_images(TransactionManager *manager) {
    UndoLog *logs[] = { &manager->transaction, &manager->statement };

    if (log_begin(manager) != 0) {
        return -1;
    }

    for (int pass = 0; pass < 2; pass++) {
        /* First write the images; mark them once they are durable. */
        for (int which = 0; which < 2; which++) {
            UndoLog *log = logs[which];

            for (size_t i = 0; i < log->count; i++) {
                PageImage *image = &log->images[i];

                if (image->logged ||
                    (which == 1 &&
                     undo_log_contains(logs[0], image->page_id))) {
                    continue;
                }

                if (pass == 1) {
                    image->logged = 1;
                } else if (wal_append(
                               manager->wal, WAL_PAGE_BEFORE, manager->id,
                               image->page_id, image->data) != 0) {
                    return -1;
                }
            }
        }

        if (pass == 0 && wal_sync(manager->wal) != 0) {
            return -1;
        }
    }

    return 0;
}

/*
 * Called just before the buffer pool writes a modified page to the
 * database file. If the page contains uncommitted changes, its old
 * content must be durable in the log first.
 *
 * Logging all images at once means that a large transaction does not
 * have to sync the log for every single page.
 */
static int log_before_write_back(void *context, uint32_t page_id) {
    TransactionManager *manager = context;

    if (manager->state == TRANSACTION_FAILED) {
        return -1;
    }

    if (manager->state != TRANSACTION_ACTIVE) {
        return 0;
    }

    PageImage *image = undo_log_find(&manager->transaction, page_id);

    if (image == NULL) {
        image = undo_log_find(&manager->statement, page_id);
    }

    /* Without an image, the page is unchanged or new. */
    return image == NULL || image->logged
        ? 0
        : log_before_images(manager);
}

static int log_after_image(Database *db, uint32_t page_id) {
    unsigned char page[MINIDB_PAGE_SIZE];

    if (pager_read_page(&db->pager, page_id, page) != 0) {
        return -1;
    }

    return wal_append(
        db->transactions->wal, WAL_PAGE_AFTER,
        db->transactions->id, page_id, page
    );
}

/*
 * Write all changes of the transaction and its COMMIT record.
 */
static int log_commit(Database *db) {
    TransactionManager *manager = db->transactions;
    UndoLog *log = &manager->transaction;

    if (log_begin(manager) != 0) {
        return -1;
    }

    for (size_t i = 0; i < log->count; i++) {
        if (log_after_image(db, log->images[i].page_id) != 0) {
            return -1;
        }
    }

    for (uint32_t id = log->page_count; id < db->pager.page_count; id++) {
        if (log_after_image(db, id) != 0) {
            return -1;
        }
    }

    return wal_append(manager->wal, WAL_COMMIT, manager->id, 0, NULL);
}

/*
 * A failed checkpoint is not an error for the transaction: the log
 * still has everything, and the next checkpoint tries again.
 */
static void checkpoint_if_due(Database *db) {
    if (wal_size(db->transactions->wal) >=
        db->transactions->checkpoint_size) {
        transaction_checkpoint(db);
    }
}

/*
 * Return the database to the point at which the log was started.
 */
static int undo_log_apply(const UndoLog *log, Database *db) {
    Pager *pager = &db->pager;
    PageChangeCallback before_change = pager->before_change;
    int result = 0;

    /* Restoring pages must not record new images. */
    pager->before_change = NULL;

    for (size_t i = 0; i < log->count; i++) {
        if (pager_write_page(
                pager, log->images[i].page_id, log->images[i].data) != 0) {
            result = -1;
        }
    }

    pager->before_change = before_change;

    /* Cached copies of removed pages must not reappear later. */
    if (buffer_pool_discard_from(pager->pool, log->page_count) != 0) {
        result = -1;
    }

    pager->page_count = log->page_count;
    pager->free_list_page_id = log->free_list_page_id;
    db->root_page_id = log->root_page_id;
    db->catalog_root_page_id = log->catalog_root_page_id;

    return result;
}

/* ============================================================
 * LIFECYCLE
 * ============================================================ */

int transaction_manager_create(Database *db) {
    TransactionManager *manager = calloc(1, sizeof(*manager));

    if (manager == NULL) {
        return -1;
    }

    manager->state = TRANSACTION_NONE;
    manager->wal = db->wal;
    manager->checkpoint_size = TRANSACTION_CHECKPOINT_SIZE;
    db->transactions = manager;
    db->pager.before_change = save_before_image;
    db->pager.before_change_context = manager;
    db->pager.store->before_write_back = log_before_write_back;
    db->pager.store->context = manager;

    return 0;
}

void transaction_manager_destroy(Database *db) {
    if (db->transactions == NULL) {
        return;
    }

    undo_log_clear(&db->transactions->statement);
    undo_log_clear(&db->transactions->transaction);
    free(db->transactions);

    db->transactions = NULL;
    db->pager.before_change = NULL;
    db->pager.before_change_context = NULL;
    db->pager.store->before_write_back = NULL;
    db->pager.store->context = NULL;
}

/* ============================================================
 * TRANSACTIONS
 * ============================================================ */

TransactionState transaction_state(const Database *db) {
    return db == NULL || db->transactions == NULL
        ? TRANSACTION_NONE
        : db->transactions->state;
}

uint64_t transaction_id(const Database *db) {
    return db == NULL || db->transactions == NULL
        ? 0
        : db->transactions->id;
}

int transaction_is_active(const Database *db) {
    return transaction_state(db) == TRANSACTION_ACTIVE;
}

int transaction_begin(Database *db) {
    if (db == NULL || db->transactions == NULL ||
        transaction_is_active(db) ||
        transaction_state(db) == TRANSACTION_FAILED) {
        return -1;
    }

    TransactionManager *manager = db->transactions;

    manager->id++;
    manager->state = TRANSACTION_ACTIVE;
    manager->begin_logged = 0;
    undo_log_start(&manager->transaction, db);

    return 0;
}

int transaction_commit(Database *db) {
    if (!transaction_is_active(db) || db->transactions->statement.active) {
        return -1;
    }

    TransactionManager *manager = db->transactions;

    /* A transaction without changes needs no log records. */
    if (manager->transaction.count > 0 ||
        manager->transaction.page_count != db->pager.page_count) {

        if (log_commit(db) != 0) {
            transaction_rollback(db);
            return -1;
        }

        /*
         * If this fails, the COMMIT record may or may not have reached
         * the disk. Only recovery can tell.
         */
        if (wal_sync(manager->wal) != 0) {
            manager->state = TRANSACTION_FAILED;
            return -1;
        }
    }

    undo_log_clear(&manager->transaction);
    manager->state = TRANSACTION_COMMITTED;
    checkpoint_if_due(db);

    return 0;
}

int transaction_checkpoint(Database *db) {
    if (db == NULL || db->transactions == NULL ||
        transaction_is_active(db) ||
        transaction_state(db) == TRANSACTION_FAILED) {
        return -1;
    }

    TransactionManager *manager = db->transactions;

    /*
     * After a failed sync, the operating system may report success for
     * the next one although data is missing. The log then remains the
     * only reliable copy and must not be erased.
     */
    if (manager->checkpoint_failed || pager_flush(&db->pager) != 0) {
        return -1;
    }

    if (disk_sync(fileno(db->pager.file)) != 0) {
        manager->checkpoint_failed = 1;
        return -1;
    }

    return wal_reset(manager->wal);
}

void transaction_set_checkpoint_size(Database *db, uint64_t bytes) {
    db->transactions->checkpoint_size = bytes;
}

int transaction_rollback(Database *db) {
    if (!transaction_is_active(db)) {
        return -1;
    }

    TransactionManager *manager = db->transactions;

    /* The statement's images are newer, so they are restored first. */
    if (manager->statement.active &&
        transaction_rollback_statement(db) != 0) {
        return -1;
    }

    if (undo_log_apply(&manager->transaction, db) != 0) {
        manager->state = TRANSACTION_FAILED;
        return -1;
    }

    undo_log_clear(&manager->transaction);
    manager->state = TRANSACTION_ABORTED;
    checkpoint_if_due(db);

    return 0;
}

/* ============================================================
 * STATEMENTS
 * ============================================================ */

int transaction_begin_statement(Database *db) {
    if (!transaction_is_active(db) || db->transactions->statement.active) {
        return -1;
    }

    undo_log_start(&db->transactions->statement, db);

    return 0;
}

int transaction_end_statement(Database *db) {
    if (!transaction_is_active(db) || !db->transactions->statement.active) {
        return -1;
    }

    UndoLog *transaction = &db->transactions->transaction;
    UndoLog *statement = &db->transactions->statement;

    /* Reserving first means that nothing below can fail halfway. */
    if (undo_log_reserve(
            transaction, transaction->count + statement->count) != 0) {
        return -1;
    }

    /*
     * Hand over the images of pages that the transaction had not changed
     * before. For all other pages it already has an older image.
     */
    for (size_t i = 0; i < statement->count; i++) {
        PageImage *image = &statement->images[i];

        if (image->page_id < transaction->page_count &&
            !undo_log_contains(transaction, image->page_id)) {
            undo_log_add(
                transaction, image->page_id, image->data, image->logged
            );
            image->data = NULL;
        }
    }

    undo_log_clear(statement);

    return 0;
}

int transaction_rollback_statement(Database *db) {
    if (!transaction_is_active(db) || !db->transactions->statement.active) {
        return -1;
    }

    if (undo_log_apply(&db->transactions->statement, db) != 0) {
        db->transactions->state = TRANSACTION_FAILED;
        return -1;
    }

    undo_log_clear(&db->transactions->statement);

    return 0;
}
