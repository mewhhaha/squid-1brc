// Thin POSIX host for squid-1brc.
//
// Responsibilities are strictly limited to OS I/O and thread dispatch:
//   1. mmap the measurements file read-only.
//   2. Split the byte range on '\n' boundaries into chunks (<= 512 MiB each
//      so every chunk fits in 32-bit `squid:host_ro` memory 1).
//   3. Dispatch `process_chunk` across worker threads with zero-copy host views.
//   4. Concatenate the serialized worker tables and call `merge_and_format`.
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
};

struct Chunk {
    size_t start;
    size_t len;
};

struct Shared {
    const uint8_t *map;
    struct Chunk *chunks;
    size_t num_chunks;
    _Atomic size_t next_chunk;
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
    for (;;) {
        size_t idx = atomic_fetch_add_explicit(&sh->next_chunk, 1, memory_order_relaxed);
        if (idx >= sh->num_chunks)
            break;
        struct Chunk c = sh->chunks[idx];
        if (c.len == 0)
            continue;
        if (wtime_aot_bind_ro_memory(g, 1, sh->map + c.start, c.len) != 0) {
            fprintf(stderr, "squid-1brc: bind_ro_memory failed\n");
            w->err = 1;
            break;
        }
        uint64_t out_ptr = 0;
        int rc = call_export(g, "process_chunk", (uint64_t)c.len, &out_ptr);
        if (wtime_aot_unbind_ro_memory(g, 1) != 0 || rc != 0) {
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

static size_t build_chunks(const uint8_t *map, size_t size, size_t target_chunks, struct Chunk **out) {
    if (target_chunks < 1)
        target_chunks = 1;
    size_t min_chunks = (size + MAX_CHUNK_BYTES - 1) / MAX_CHUNK_BYTES;
    if (target_chunks < min_chunks)
        target_chunks = min_chunks;

    struct Chunk *chunks = calloc(target_chunks + 1, sizeof(*chunks));
    if (!chunks)
        return 0;

    size_t count = 0;
    size_t start = 0;
    for (size_t i = 0; i < target_chunks && start < size; ++i) {
        size_t nominal = (size * (i + 1)) / target_chunks;
        if (nominal > start + MAX_CHUNK_BYTES)
            nominal = start + MAX_CHUNK_BYTES;
        if (nominal <= start)
            nominal = start + 1;
        if (nominal >= size) {
            chunks[count++] = (struct Chunk){start, size - start};
            start = size;
            break;
        }
        // Advance to the next newline so every chunk contains complete lines.
        const uint8_t *nl = memchr(map + nominal, '\n', size - nominal);
        size_t end = nl ? (size_t)(nl - map) + 1 : size;
        // If a single line pushes past MAX_CHUNK_BYTES, search backward instead.
        if (end - start > MAX_CHUNK_BYTES) {
            size_t back = start + MAX_CHUNK_BYTES;
            while (back > start && map[back - 1] != '\n')
                --back;
            if (back > start)
                end = back;
        }
        chunks[count++] = (struct Chunk){start, end - start};
        start = end;
    }
    if (start < size)
        chunks[count++] = (struct Chunk){start, size - start};

    *out = chunks;
    return count;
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

    void *mapping = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapping == MAP_FAILED) {
        perror("mmap");
        return 1;
    }
    const uint8_t *map = (const uint8_t *)mapping;

    if (size <= SINGLE_THREAD_THRESHOLD || (nthreads == 1 && size <= MAX_CHUNK_BYTES)) {
        int rc = run_single_solve(map, size);
        munmap(mapping, size);
        return rc;
    }

    size_t target_chunks = nthreads;
    size_t max_sensible = size / (2u * 1024u * 1024u);
    if (max_sensible < 1)
        max_sensible = 1;
    if (target_chunks > max_sensible)
        target_chunks = max_sensible;
    const char *cenv = getenv("BRC_CHUNKS");
    if (cenv && *cenv) {
        long v = strtol(cenv, NULL, 10);
        if (v >= 1 && v <= 4096)
            target_chunks = (size_t)v;
    }

    struct Chunk *chunks = NULL;
    size_t num_chunks = build_chunks(map, size, target_chunks, &chunks);
    if (num_chunks == 0) {
        fprintf(stderr, "squid-1brc: failed to partition file\n");
        munmap(mapping, size);
        return 1;
    }
    if (nthreads > num_chunks)
        nthreads = num_chunks;

    struct Shared shared = {
        .map = map,
        .chunks = chunks,
        .num_chunks = num_chunks,
        .next_chunk = 0,
    };
    struct Worker *workers = calloc(nthreads, sizeof(*workers));
    pthread_t *threads = calloc(nthreads, sizeof(*threads));
    if (!workers || !threads) {
        free(chunks);
        free(workers);
        free(threads);
        munmap(mapping, size);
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
    free(chunks);
    munmap(mapping, size);
    return rc;
}
