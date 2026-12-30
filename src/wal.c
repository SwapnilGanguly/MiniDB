/* For strdup(), open() and close(). */
#define _DEFAULT_SOURCE

#include "wal.h"

#include "disk.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HEADER_PAGE_SIZE 8
#define HEADER_DATABASE_ID 16
#define HEADER_CHECKSUM 24

#define RECORD_CHECKSUM 0
#define RECORD_TYPE 4
#define RECORD_LENGTH 8
#define RECORD_PAGE_ID 12
#define RECORD_LSN 16
#define RECORD_TRANSACTION_ID 24

struct Wal {
    int fd;
    char *filename;
    uint64_t end; /* Where the next record goes */
    uint64_t next_lsn;
    int failed;
};

/* ============================================================
 * ENCODING
 * ============================================================ */

static void write_uint32(unsigned char *buffer, uint32_t value) {
    for (int i = 0; i < 4; i++) {
        buffer[i] = (unsigned char)(value >> (8 * i));
    }
}

static uint32_t read_uint32(const unsigned char *buffer) {
    uint32_t value = 0;

    for (int i = 0; i < 4; i++) {
        value |= (uint32_t)buffer[i] << (8 * i);
    }

    return value;
}

static void write_uint64(unsigned char *buffer, uint64_t value) {
    write_uint32(buffer, (uint32_t)value);
    write_uint32(buffer + 4, (uint32_t)(value >> 32));
}

static uint64_t read_uint64(const unsigned char *buffer) {
    return read_uint32(buffer) | ((uint64_t)read_uint32(buffer + 4) << 32);
}

/* Standard CRC-32 (polynomial 0xEDB88320), four bits at a time. */
static uint32_t crc32(const unsigned char *data, size_t length) {
    static const uint32_t table[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC,
        0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
        0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
    };
    uint32_t crc = 0xFFFFFFFF;

    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        crc = (crc >> 4) ^ table[crc & 15];
        crc = (crc >> 4) ^ table[crc & 15];
    }

    return ~crc;
}

static int has_page(WalRecordType type) {
    return type == WAL_PAGE_BEFORE || type == WAL_PAGE_AFTER;
}

/* ============================================================
 * WRITING
 * ============================================================ */

char *wal_filename(const char *database_filename) {
    size_t length = strlen(database_filename);
    char *filename = malloc(length + sizeof("-wal"));

    if (filename != NULL) {
        memcpy(filename, database_filename, length);
        memcpy(filename + length, "-wal", sizeof("-wal"));
    }

    return filename;
}

static int write_header(int fd, uint64_t database_id) {
    unsigned char header[WAL_HEADER_SIZE] = {0};

    memcpy(header, WAL_MAGIC, WAL_MAGIC_SIZE);
    write_uint32(header + HEADER_PAGE_SIZE, MINIDB_PAGE_SIZE);
    write_uint64(header + HEADER_DATABASE_ID, database_id);
    write_uint32(header + HEADER_CHECKSUM, crc32(header, HEADER_CHECKSUM));

    return disk_write(fd, 0, header, sizeof(header));
}

Wal *wal_open(const char *database_filename, uint64_t database_id) {
    Wal *wal = calloc(1, sizeof(*wal));

    if (wal == NULL) {
        return NULL;
    }

    wal->fd = -1;
    wal->filename = wal_filename(database_filename);

    if (wal->filename != NULL) {
        wal->fd = open(wal->filename, O_RDWR | O_CREAT | O_CLOEXEC, 0644);

        if (wal->fd < 0) {
            perror("Could not open the write-ahead log");
        }
    }

    /*
     * The old content must be gone for certain before the new header is
     * written. Otherwise a crash could combine the two.
     */
    if (wal->fd < 0 ||
        disk_truncate(wal->fd, 0) != 0 ||
        disk_sync(wal->fd) != 0 ||
        write_header(wal->fd, database_id) != 0 ||
        disk_sync(wal->fd) != 0 ||
        disk_sync_directory_of(wal->filename) != 0) {
        wal_close(wal, 0);
        return NULL;
    }

    wal->end = WAL_HEADER_SIZE;
    wal->next_lsn = 1;

    return wal;
}

void wal_close(Wal *wal, int delete_file) {
    if (wal == NULL) {
        return;
    }

    if (wal->fd >= 0) {
        close(wal->fd);
    }

    if (delete_file) {
        unlink(wal->filename);
    }

    free(wal->filename);
    free(wal);
}

int wal_append(
    Wal *wal,
    WalRecordType type,
    uint64_t transaction_id,
    uint32_t page_id,
    const unsigned char *page
) {
    unsigned char record[WAL_RECORD_HEADER_SIZE + MINIDB_PAGE_SIZE] = {0};
    size_t length = has_page(type) ? MINIDB_PAGE_SIZE : 0;

    if (wal == NULL || wal->failed || (length > 0) != (page != NULL)) {
        return -1;
    }

    record[RECORD_TYPE] = (unsigned char)type;
    write_uint32(record + RECORD_LENGTH, (uint32_t)length);
    write_uint32(record + RECORD_PAGE_ID, page_id);
    write_uint64(record + RECORD_LSN, wal->next_lsn);
    write_uint64(record + RECORD_TRANSACTION_ID, transaction_id);

    if (page != NULL) {
        memcpy(record + WAL_RECORD_HEADER_SIZE, page, length);
    }

    length += WAL_RECORD_HEADER_SIZE;
    write_uint32(
        record + RECORD_CHECKSUM,
        crc32(record + RECORD_TYPE, length - RECORD_TYPE)
    );

    /* After a failure, the next record overwrites the damaged one. */
    if (disk_write(wal->fd, wal->end, record, length) != 0) {
        return -1;
    }

    wal->end += length;
    wal->next_lsn++;

    return 0;
}

int wal_sync(Wal *wal) {
    if (wal == NULL || wal->failed) {
        return -1;
    }

    /*
     * The operating system may drop unwritten data after a failed sync
     * and then report success for the next one, so do not try again.
     */
    if (disk_sync(wal->fd) != 0) {
        wal->failed = 1;
        return -1;
    }

    return 0;
}

int wal_reset(Wal *wal) {
    if (wal == NULL || wal->failed) {
        return -1;
    }

    if (disk_truncate(wal->fd, WAL_HEADER_SIZE) != 0) {
        return -1;
    }

    wal->end = WAL_HEADER_SIZE;

    return wal_sync(wal);
}

uint64_t wal_size(const Wal *wal) {
    return wal == NULL ? 0 : wal->end;
}

/* ============================================================
 * READING
 * ============================================================ */

int wal_read_header(int fd, uint64_t *database_id) {
    unsigned char header[WAL_HEADER_SIZE];

    if (disk_read(fd, 0, header, sizeof(header)) != 0) {
        return -1;
    }

    if (memcmp(header, WAL_MAGIC, WAL_MAGIC_SIZE) != 0 ||
        read_uint32(header + HEADER_PAGE_SIZE) != MINIDB_PAGE_SIZE ||
        read_uint32(header + HEADER_CHECKSUM) !=
            crc32(header, HEADER_CHECKSUM)) {
        return 1;
    }

    *database_id = read_uint64(header + HEADER_DATABASE_ID);

    return 0;
}

int wal_read_record(
    int fd,
    uint64_t *offset,
    uint64_t previous_lsn,
    WalRecord *record
) {
    unsigned char buffer[WAL_RECORD_HEADER_SIZE + MINIDB_PAGE_SIZE];

    if (disk_read(fd, *offset, buffer, WAL_RECORD_HEADER_SIZE) != 0) {
        return 1;
    }

    unsigned char type = buffer[RECORD_TYPE];
    size_t length = read_uint32(buffer + RECORD_LENGTH);

    if (type < WAL_BEGIN || type > WAL_COMMIT ||
        length != (has_page((WalRecordType)type) ? MINIDB_PAGE_SIZE : 0u)) {
        return 1;
    }

    if (length > 0 &&
        disk_read(fd, *offset + WAL_RECORD_HEADER_SIZE,
                  buffer + WAL_RECORD_HEADER_SIZE, length) != 0) {
        return 1;
    }

    length += WAL_RECORD_HEADER_SIZE;

    if (read_uint32(buffer + RECORD_CHECKSUM) !=
        crc32(buffer + RECORD_TYPE, length - RECORD_TYPE)) {
        return 1;
    }

    record->lsn = read_uint64(buffer + RECORD_LSN);
    record->transaction_id = read_uint64(buffer + RECORD_TRANSACTION_ID);
    record->type = (WalRecordType)type;
    record->page_id = read_uint32(buffer + RECORD_PAGE_ID);

    if (previous_lsn != 0 && record->lsn != previous_lsn + 1) {
        return 1;
    }

    if (has_page(record->type)) {
        memcpy(record->page, buffer + WAL_RECORD_HEADER_SIZE,
               MINIDB_PAGE_SIZE);
    }

    *offset += length;

    return 0;
}
