// Minimal POSIX pread shim for ref/goose (mirrors Rust's extern "C" mmap block).
// All threading, chunk splitting, parsing, hashing, aggregation, merging,
// sorting, rounding, and formatting live in ref/goose/main.goose.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    void *data;
    int64_t len;
} BrcSlice;

int64_t brc_open(BrcSlice path) {
    char buf[4096];
    if (path.len <= 0 || path.len >= (int64_t)sizeof(buf))
        return -1;
    memcpy(buf, path.data, (size_t)path.len);
    buf[path.len] = '\0';
    return (int64_t)open(buf, O_RDONLY);
}

int64_t brc_size(int64_t fd) {
    struct stat st;
    if (fd < 0 || fstat((int)fd, &st) != 0)
        return -1;
    return (int64_t)st.st_size;
}

int64_t brc_pread(int64_t fd, int64_t offset, BrcSlice buf) {
    if (fd < 0 || offset < 0 || buf.len <= 0)
        return 0;
    uint8_t *dst = (uint8_t *)buf.data;
    size_t want = (size_t)buf.len;
    size_t done = 0;
    while (done < want) {
        ssize_t n = pread((int)fd, dst + done, want - done, (off_t)(offset + (int64_t)done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            break;
        done += (size_t)n;
    }
    return (int64_t)done;
}

void brc_close(int64_t fd) {
    if (fd >= 0)
        close((int)fd);
}
