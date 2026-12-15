// Thin POSIX host for squid-1brc.
//
// Responsibilities are strictly limited to OS I/O and thread dispatch:
//   1. Open the measurements file and split it into newline-aligned mmap windows
//      (<= 1 GiB each so every chunk fits in 32-bit `squid:host_ro` memory 1).
//   2. Dispatch `process_chunk` across worker threads with zero-copy host views,
//      unmapping each window inside its worker so teardown runs concurrently.
//   3. Concatenate the serialized worker tables and call `merge_and_format`.
//
// All parsing, SIMD scanning, hashing, aggregation, merging, sorting, rounding,
// and formatting run inside compiled Squid (`src/brc.sq`).

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct Guest Guest;
typedef int32_t (*HostCallback)(void *, uint32_t, const uint64_t *, uint32_t, uint64_t *, uint32_t);

extern Guest *wtime_aot_new(void *, HostCallback, uint64_t, uint8_t *);
extern void wtime_aot_drop(Guest *);
extern void wtime_aot_mem_data(Guest *, uint8_t **, size_t *);
extern int32_t wtime_aot_call_export(Guest *, const uint8_t *, size_t, uint64_t, uint64_t *, uint8_t *);
extern int32_t wtime_aot_bind_ro_memory(Guest *, uint32_t, const uint8_t *, size_t);
extern int32_t wtime_aot_unbind_ro_memory(Guest *, uint32_t);

enum {
    MAX_CHUNK_BYTES = 1024u * 1024u * 1024u,
    SINGLE_THREAD_THRESHOLD = 1024u * 1024u,
    DEFAULT_WINDOW_BYTES = 32u * 1024u * 1024u,
    MIN_WINDOW_BYTES = 256u * 1024u,
};

struct Shared {
    int fd;
    size_t file_size;
    size_t window_size;
    size_t page_size;
    _Atomic size_t next_offset;
};

struct Worker {
    struct Shared *shared;
    Guest *guest;
    uint8_t *partials;
    size_t partials_len;
    size_t partials_cap;
    int err;
};

static int call_export(Guest *g, const char *name, uint64_t arg, uint64_t *res) {
    uint8_t trap = 0;
    if (wtime_aot_call_export(g, (const uint8_t *)name, strlen(name), arg, res, &trap) != 0) {
        fprintf(stderr, "squid-1brc: %s failed (trap %u)\n", name, trap);
        return -1;
    }
    return 0;
}

static uint8_t *guest_slice(Guest *g, uint64_t offset, size_t len) {
    uint8_t *base = NULL;
    size_t size = 0;
    wtime_aot_mem_data(g, &base, &size);
    if (!base || offset > size || len > size - offset) {
        fprintf(stderr, "squid-1brc: guest memory range out of bounds\n");
        return NULL;
    }
    return base + offset;
}

static int append_bytes(uint8_t **buf, size_t *len, size_t *cap, const uint8_t *src, size_t n) {
    if (*len + n > *cap) {
        size_t next = *cap ? *cap * 2 : 65536;
        while (next < *len + n)
            next *= 2;
        uint8_t *grown = realloc(*buf, next);
        if (!grown)
            return -1;
        *buf = grown;
        *cap = next;
    }
    memcpy(*buf + *len, src, n);
    *len += n;
    return 0;
}

static int write_all(int fd, const uint8_t *data, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, data, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("write");
            return -1;
        }
        data += (size_t)n;
        len -= (size_t)n;
    }
    return 0;
}

static int run_worker_chunks(struct Worker *w, int keep_guest) {
    uint8_t trap = 0;
    Guest *g = wtime_aot_new(NULL, NULL, 0, &trap);
    if (!g) {
        fprintf(stderr, "squid-1brc: wtime_aot_new failed (trap %u)\n", trap);
        w->err = 1;
        return -1;
    }
    struct Shared *sh = w->shared;
    const size_t page = sh->page_size;
    for (;;) {
        size_t offset = atomic_fetch_add_explicit(&sh->next_offset, sh->window_size, memory_order_relaxed);
        if (offset >= sh->file_size)
            break;
        size_t end = offset + sh->window_size;
        if (end > sh->file_size)
            end = sh->file_size;

        size_t map_start = (offset > 0 ? offset - 1 : 0) & ~(page - 1);
        size_t pad = 256;
        void *mapping = MAP_FAILED;
        size_t map_len = 0;
        size_t chunk_start = 0;
        size_t chunk_end = 0;

        for (;;) {
            size_t map_end = end;
            if (end < sh->file_size) {
                size_t avail = sh->file_size - end;
                map_end = end + (pad < avail ? pad : avail);
            }
            map_len = map_end - map_start;
            mapping = mmap(NULL, map_len, PROT_READ, MAP_PRIVATE, sh->fd, (off_t)map_start);
            if (mapping == MAP_FAILED) {
                perror("mmap");
                w->err = 1;
                break;
            }
            const uint8_t *ptr = (const uint8_t *)mapping;

            // Every line belongs to the unique window containing its first byte.
            size_t rel_off = offset - map_start;
            size_t rel_end = end - map_start;
            if (offset == 0 || ptr[rel_off - 1] == '\n') {
                chunk_start = rel_off;
            } else {
                const uint8_t *nl = memchr(ptr + rel_off, '\n', rel_end - rel_off);
                if (!nl) {
                    // This entire window lies inside a line started in an earlier window.
                    chunk_start = rel_end;
                    chunk_end = rel_end;
                    break;
                }
                chunk_start = (size_t)(nl - ptr) + 1;
            }

            if (end == sh->file_size) {
                chunk_end = sh->file_size - map_start;
                break;
            }
            if (ptr[rel_end - 1] == '\n') {
                chunk_end = rel_end;
                break;
            }
            const uint8_t *tail_nl = memchr(ptr + rel_end, '\n', map_end - end);
            if (tail_nl) {
                chunk_end = (size_t)(tail_nl - ptr) + 1;
                break;
            }
            if (map_end == sh->file_size) {
                chunk_end = sh->file_size - map_start;
                break;
            }
            // Rare: line crossing window boundary exceeds current pad; grow pad and remap.
            munmap(mapping, map_len);
            mapping = MAP_FAILED;
            pad *= 2;
        }
        if (w->err)
            break;

        if (chunk_end > chunk_start) {
            size_t chunk_len = chunk_end - chunk_start;
            const uint8_t *chunk_ptr = (const uint8_t *)mapping + chunk_start;
            if (wtime_aot_bind_ro_memory(g, 1, chunk_ptr, chunk_len) != 0) {
                fprintf(stderr, "squid-1brc: bind_ro_memory failed\n");
                munmap(mapping, map_len);
                w->err = 1;
                break;
            }
            uint64_t out_ptr = 0;
            int rc = call_export(g, "process_chunk", (uint64_t)chunk_len, &out_ptr);
            int u_rc = wtime_aot_unbind_ro_memory(g, 1);
            munmap(mapping, map_len);
            if (u_rc != 0 || rc != 0) {
                w->err = 1;
                break;
            }
            uint8_t *hdr = guest_slice(g, out_ptr, 4);
            if (!hdr) {
                w->err = 1;
                break;
            }
            uint32_t out_len = 0;
            memcpy(&out_len, hdr, 4);
            uint8_t *payload = guest_slice(g, out_ptr + 4, out_len);
            if (!payload || append_bytes(&w->partials, &w->partials_len, &w->partials_cap, payload, out_len) != 0) {
                w->err = 1;
                break;
            }
            uint64_t dummy = 0;
            if (call_export(g, "squid:finish_invocation", 0, &dummy) != 0 ||
                call_export(g, "squid:reset", 0, &dummy) != 0) {
                w->err = 1;
                break;
            }
        } else if (mapping != MAP_FAILED) {
            munmap(mapping, map_len);
        }
    }
    if (keep_guest && !w->err) {
        w->guest = g;
    } else {
        wtime_aot_drop(g);
    }
    return w->err ? -1 : 0;
}

static void *worker_entry(void *arg) {
    run_worker_chunks((struct Worker *)arg, 0);
    return NULL;
}

static int run_single_solve(const uint8_t *map, size_t size) {
    uint8_t trap = 0;
    Guest *g = wtime_aot_new(NULL, NULL, 0, &trap);
    if (!g) {
        fprintf(stderr, "squid-1brc: wtime_aot_new failed (trap %u)\n", trap);
        return 1;
    }
    if (wtime_aot_bind_ro_memory(g, 1, map, size) != 0) {
        wtime_aot_drop(g);
        return 1;
    }
    uint64_t out_ptr = 0;
    int rc = call_export(g, "solve", (uint64_t)size, &out_ptr);
    if (wtime_aot_unbind_ro_memory(g, 1) != 0 || rc != 0) {
        wtime_aot_drop(g);
        return 1;
    }
    uint8_t *hdr = guest_slice(g, out_ptr, 4);
    uint32_t out_len = 0;
    if (!hdr) {
        wtime_aot_drop(g);
        return 1;
    }
    memcpy(&out_len, hdr, 4);
    uint8_t *payload = guest_slice(g, out_ptr + 4, out_len);
    int wrc = payload ? write_all(STDOUT_FILENO, payload, out_len) : -1;
    wtime_aot_drop(g);
    return wrc == 0 ? 0 : 1;
}

static size_t default_threads(void) {
    const char *env = getenv("BRC_THREADS");
    if (env && *env) {
        long v = strtol(env, NULL, 10);
        if (v >= 1 && v <= 256)
            return (size_t)v;
    }
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (n >= 1 && n <= 256) ? (size_t)n : 1;
}

int main(int argc, char **argv) {
    const char *path = NULL;
    size_t nthreads = default_threads();

    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "-j") == 0 || strcmp(argv[i], "--threads") == 0) && i + 1 < argc) {
            long v = strtol(argv[++i], NULL, 10);
            if (v >= 1 && v <= 256)
                nthreads = (size_t)v;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            fprintf(stderr, "Usage: %s [-j THREADS] <measurements.txt>\n", argv[0]);
            return 0;
        } else {
            path = argv[i];
        }
    }
    if (!path) {
        fprintf(stderr, "Usage: %s [-j THREADS] <measurements.txt>\n", argv[0]);
        return 2;
    }

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror(path);
        return 1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        perror("fstat");
        close(fd);
        return 1;
    }
    size_t size = (size_t)st.st_size;
    if (size == 0) {
        close(fd);
        return write_all(STDOUT_FILENO, (const uint8_t *)"{}\n", 3) == 0 ? 0 : 1;
    }

    if (size <= SINGLE_THREAD_THRESHOLD || (nthreads == 1 && size <= MAX_CHUNK_BYTES)) {
        void *mapping = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (mapping == MAP_FAILED) {
            perror("mmap");
            return 1;
        }
        int rc = run_single_solve((const uint8_t *)mapping, size);
        munmap(mapping, size);
        return rc;
    }

    long ps = sysconf(_SC_PAGESIZE);
    size_t page_size = (ps > 0) ? (size_t)ps : 4096u;
    size_t window_size = DEFAULT_WINDOW_BYTES;
    const char *wenv = getenv("BRC_WINDOW_MIB");
    if (wenv && *wenv) {
        long v = strtol(wenv, NULL, 10);
        if (v >= 1 && v <= 512)
            window_size = (size_t)v * 1024u * 1024u;
    }
    if (nthreads > 1 && size < nthreads * window_size) {
        size_t per_thread = (size + nthreads - 1) / nthreads;
        if (per_thread < MIN_WINDOW_BYTES)
            per_thread = MIN_WINDOW_BYTES;
        window_size = (per_thread + page_size - 1) & ~(page_size - 1);
    }
    if (window_size > MAX_CHUNK_BYTES - page_size)
        window_size = MAX_CHUNK_BYTES - page_size;
    size_t num_windows = (size + window_size - 1) / window_size;
    if (nthreads > num_windows)
        nthreads = num_windows;

    struct Shared shared = {
        .fd = fd,
        .file_size = size,
        .window_size = window_size,
        .page_size = page_size,
        .next_offset = 0,
    };
    struct Worker *workers = calloc(nthreads, sizeof(*workers));
    pthread_t *threads = calloc(nthreads, sizeof(*threads));
    if (!workers || !threads) {
        free(workers);
        free(threads);
        close(fd);
        return 1;
    }

    for (size_t i = 0; i < nthreads; ++i)
        workers[i].shared = &shared;
    for (size_t i = 1; i < nthreads; ++i) {
        if (pthread_create(&threads[i], NULL, worker_entry, &workers[i]) != 0) {
            perror("pthread_create");
            nthreads = i;
            break;
        }
    }
    // Worker 0 runs on the main thread and keeps its Guest alive for merge_and_format.
    run_worker_chunks(&workers[0], 1);
    for (size_t i = 1; i < nthreads; ++i)
        pthread_join(threads[i], NULL);
    close(fd);

    int err = 0;
    size_t total_partials = 0;
    for (size_t i = 0; i < nthreads; ++i) {
        if (workers[i].err)
            err = 1;
        total_partials += workers[i].partials_len;
    }

    int rc = 1;
    if (!err && workers[0].guest) {
        Guest *g = workers[0].guest;
        uint64_t in_ptr = 0;
        uint32_t plen = (uint32_t)total_partials;
        if (call_export(g, "squid:allocate", ((uint64_t)plen + 7u) & ~3u, &in_ptr) == 0) {
            uint8_t *dst = guest_slice(g, in_ptr, 4 + total_partials);
            if (dst) {
                memcpy(dst, &plen, 4);
                size_t off = 4;
                for (size_t i = 0; i < nthreads; ++i) {
                    if (workers[i].partials_len > 0) {
                        memcpy(dst + off, workers[i].partials, workers[i].partials_len);
                        off += workers[i].partials_len;
                    }
                }
                uint64_t out_ptr = 0;
                if (call_export(g, "merge_and_format", in_ptr, &out_ptr) == 0) {
                    uint8_t *hdr = guest_slice(g, out_ptr, 4);
                    uint32_t out_len = 0;
                    if (hdr) {
                        memcpy(&out_len, hdr, 4);
                        uint8_t *payload = guest_slice(g, out_ptr + 4, out_len);
                        if (payload && write_all(STDOUT_FILENO, payload, out_len) == 0)
                            rc = 0;
                    }
                }
            }
        }
    }

    if (workers[0].guest)
        wtime_aot_drop(workers[0].guest);
    for (size_t i = 0; i < nthreads; ++i)
        free(workers[i].partials);
    free(workers);
    free(threads);
    return rc;
}
