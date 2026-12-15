// Idiomatic multi-threaded C11 reference implementation of 1BRC.
// Uses mmap, pthreads, open-addressed hashing, memchr, fixed-point tenths, and qsort.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    TABLE_CAP = 16384,
    TABLE_MASK = TABLE_CAP - 1,
};

struct Entry {
    uint64_t hash;
    const uint8_t *name;
    uint32_t name_len;
    int32_t min_t;
    int32_t max_t;
    int64_t sum;
    uint64_t count;
};

struct Worker {
    const uint8_t *start;
    const uint8_t *end;
    struct Entry *entries;
    uint32_t *used;
    uint32_t used_len;
    uint32_t used_cap;
};

static inline uint64_t hash_bytes(const uint8_t *p, uint32_t len) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (uint32_t i = 0; i < len; ++i)
        h = (h ^ p[i]) * 0x100000001b3ULL;
    return h ^ (h >> 32);
}

static inline int32_t parse_temp(const uint8_t *p, const uint8_t *end, const uint8_t **next) {
    int neg = 0;
    if (p < end && *p == '-') {
        neg = 1;
        ++p;
    }
    int32_t t = 0;
    if (p + 2 < end && p[1] == '.') {
        t = (p[0] - '0') * 10 + (p[2] - '0');
        p += 3;
    } else if (p + 3 < end && p[2] == '.') {
        t = (p[0] - '0') * 100 + (p[1] - '0') * 10 + (p[3] - '0');
        p += 4;
    } else {
        while (p < end && *p != '\n') {
            if (*p >= '0' && *p <= '9')
                t = t * 10 + (*p - '0');
            ++p;
        }
    }
    if (p < end && *p == '\r')
        ++p;
    if (p < end && *p == '\n')
        ++p;
    *next = p;
    return neg ? -t : t;
}

static void record_used(struct Worker *w, uint32_t slot) {
    if (w->used_len == w->used_cap) {
        w->used_cap = w->used_cap ? w->used_cap * 2 : 512;
        w->used = realloc(w->used, (size_t)w->used_cap * sizeof(uint32_t));
    }
    w->used[w->used_len++] = slot;
}

static void *worker_run(void *arg) {
    struct Worker *w = (struct Worker *)arg;
    w->entries = calloc(TABLE_CAP, sizeof(struct Entry));
    const uint8_t *p = w->start;
    const uint8_t *end = w->end;

    while (p < end) {
        const uint8_t *semi = memchr(p, ';', (size_t)(end - p));
        if (!semi)
            break;
        uint32_t len = (uint32_t)(semi - p);
        const uint8_t *next = NULL;
        int32_t temp = parse_temp(semi + 1, end, &next);

        if (len > 0) {
            uint64_t h = hash_bytes(p, len);
            uint32_t slot = (uint32_t)(h & TABLE_MASK);
            for (;;) {
                struct Entry *e = &w->entries[slot];
                if (e->name_len == 0) {
                    e->hash = h;
                    e->name = p;
                    e->name_len = len;
                    e->min_t = temp;
                    e->max_t = temp;
                    e->sum = temp;
                    e->count = 1;
                    record_used(w, slot);
                    break;
                }
                if (e->hash == h && e->name_len == len && memcmp(e->name, p, len) == 0) {
                    if (temp < e->min_t)
                        e->min_t = temp;
                    if (temp > e->max_t)
                        e->max_t = temp;
                    e->sum += temp;
                    e->count += 1;
                    break;
                }
                slot = (slot + 1) & TABLE_MASK;
            }
        }
        p = next;
    }
    return NULL;
}

static int cmp_entry(const void *a, const void *b) {
    const struct Entry *ea = *(const struct Entry *const *)a;
    const struct Entry *eb = *(const struct Entry *const *)b;
    uint32_t m = ea->name_len < eb->name_len ? ea->name_len : eb->name_len;
    int c = memcmp(ea->name, eb->name, m);
    if (c != 0)
        return c;
    return (ea->name_len > eb->name_len) - (ea->name_len < eb->name_len);
}

static int32_t round_mean_tenths(int64_t sum, uint64_t count) {
    int64_t c = (int64_t)count;
    int64_t num = sum * 2 + c;
    int64_t den = c * 2;
    if (num >= 0)
        return (int32_t)(num / den);
    return (int32_t)(-(((-num) + den - 1) / den));
}

static void print_tenths(int32_t v) {
    if (v < 0) {
        putchar('-');
        v = -v;
    }
    printf("%d.%d", v / 10, v % 10);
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
        puts("{}");
        return 0;
    }

    void *mapping = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapping == MAP_FAILED) {
        perror("mmap");
        return 1;
    }
    const uint8_t *map = (const uint8_t *)mapping;

    if (size < 1024 * 1024)
        nthreads = 1;

    struct Worker *workers = calloc(nthreads, sizeof(*workers));
    pthread_t *threads = calloc(nthreads, sizeof(*threads));
    size_t pos = 0;
    size_t actual = 0;
    for (size_t i = 0; i < nthreads && pos < size; ++i) {
        size_t end = (size * (i + 1)) / nthreads;
        if (end < size) {
            const uint8_t *nl = memchr(map + end, '\n', size - end);
            end = nl ? (size_t)(nl - map) + 1 : size;
        }
        workers[actual].start = map + pos;
        workers[actual].end = map + end;
        ++actual;
        pos = end;
    }

    for (size_t i = 1; i < actual; ++i)
        pthread_create(&threads[i], NULL, worker_run, &workers[i]);
    worker_run(&workers[0]);
    for (size_t i = 1; i < actual; ++i)
        pthread_join(threads[i], NULL);

    // Merge into worker 0's table.
    struct Worker *dst = &workers[0];
    for (size_t i = 1; i < actual; ++i) {
        for (uint32_t j = 0; j < workers[i].used_len; ++j) {
            const struct Entry *src = &workers[i].entries[workers[i].used[j]];
            uint32_t slot = (uint32_t)(src->hash & TABLE_MASK);
            for (;;) {
                struct Entry *e = &dst->entries[slot];
                if (e->name_len == 0) {
                    *e = *src;
                    record_used(dst, slot);
                    break;
                }
                if (e->hash == src->hash && e->name_len == src->name_len &&
                    memcmp(e->name, src->name, src->name_len) == 0) {
                    if (src->min_t < e->min_t)
                        e->min_t = src->min_t;
                    if (src->max_t > e->max_t)
                        e->max_t = src->max_t;
                    e->sum += src->sum;
                    e->count += src->count;
                    break;
                }
                slot = (slot + 1) & TABLE_MASK;
            }
        }
    }

    const struct Entry **sorted = malloc((size_t)dst->used_len * sizeof(*sorted));
    for (uint32_t i = 0; i < dst->used_len; ++i)
        sorted[i] = &dst->entries[dst->used[i]];
    qsort(sorted, dst->used_len, sizeof(*sorted), cmp_entry);

    putchar('{');
    for (uint32_t i = 0; i < dst->used_len; ++i) {
        if (i > 0)
            fputs(", ", stdout);
        fwrite(sorted[i]->name, 1, sorted[i]->name_len, stdout);
        putchar('=');
        print_tenths(sorted[i]->min_t);
        putchar('/');
        print_tenths(round_mean_tenths(sorted[i]->sum, sorted[i]->count));
        putchar('/');
        print_tenths(sorted[i]->max_t);
    }
    puts("}");

    free(sorted);
    for (size_t i = 0; i < actual; ++i) {
        free(workers[i].entries);
        free(workers[i].used);
    }
    free(workers);
    free(threads);
    munmap(mapping, size);
    return 0;
}
