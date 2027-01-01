/* For pread(), pwrite(), ftruncate() and fsync() with large files. */
#define _DEFAULT_SOURCE
#define _FILE_OFFSET_BITS 64

#include "disk.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static DiskObserver current_observer;
static void *current_context;

void disk_set_observer(DiskObserver observer, void *context) {
    current_observer = observer;
    current_context = context;
}

static int observe(
    DiskOperation operation,
    int fd,
    uint64_t offset,
    const void *data,
    size_t length
) {
    return current_observer == NULL
        ? 0
        : current_observer(
              current_context, operation, fd, offset, data, length);
}

int disk_skip_syncs(
    void *context,
    DiskOperation operation,
    int fd,
    uint64_t offset,
    const void *data,
    size_t length
) {
    (void)context;
    (void)fd;
    (void)offset;
    (void)data;
    (void)length;

    return operation == DISK_SYNC;
}

int disk_write(int fd, uint64_t offset, const void *data, size_t length) {
    int decision = observe(DISK_WRITE, fd, offset, data, length);

    if (decision != 0) {
        return decision < 0 ? -1 : 0;
    }

    const unsigned char *bytes = data;

    while (length > 0) {
        ssize_t written = pwrite(fd, bytes, length, (off_t)offset);

        if (written < 0 && errno == EINTR) {
            continue;
        }

        if (written <= 0) {
            perror("Disk write failed");
            return -1;
        }

        bytes += written;
        offset += (uint64_t)written;
        length -= (size_t)written;
    }

    return 0;
}

int disk_read(int fd, uint64_t offset, void *data, size_t length) {
    unsigned char *bytes = data;

    while (length > 0) {
        ssize_t count = pread(fd, bytes, length, (off_t)offset);

        if (count < 0 && errno == EINTR) {
            continue;
        }

        if (count <= 0) {
            return -1;
        }

        bytes += count;
        offset += (uint64_t)count;
        length -= (size_t)count;
    }

    return 0;
}

int disk_truncate(int fd, uint64_t length) {
    int decision = observe(DISK_TRUNCATE, fd, length, NULL, 0);

    if (decision != 0) {
        return decision < 0 ? -1 : 0;
    }

    if (ftruncate(fd, (off_t)length) != 0) {
        perror("Could not shorten the file");
        return -1;
    }

    return 0;
}

int disk_sync(int fd) {
    int decision = observe(DISK_SYNC, fd, 0, NULL, 0);

    if (decision != 0) {
        return decision < 0 ? -1 : 0;
    }

    if (fsync(fd) != 0) {
        perror("Disk sync failed");
        return -1;
    }

    return 0;
}

int disk_sync_directory_of(const char *filename) {
    const char *slash = strrchr(filename, '/');
    char *directory = strdup(slash == NULL ? "." : filename);

    if (directory == NULL) {
        return -1;
    }

    if (slash == filename) {
        directory[1] = '\0'; /* The root directory */
    } else if (slash != NULL) {
        directory[slash - filename] = '\0';
    }

    int fd = open(directory, O_RDONLY);

    free(directory);

    if (fd < 0) {
        return -1;
    }

    int result = disk_sync(fd);

    close(fd);

    return result;
}

int disk_file_size(int fd, uint64_t *size) {
    struct stat information;

    if (fstat(fd, &information) != 0) {
        return -1;
    }

    *size = (uint64_t)information.st_size;

    return 0;
}
