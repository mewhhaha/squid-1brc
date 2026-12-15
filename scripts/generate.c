#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char name[128];
    size_t len;
    double mean;
} Station;

static uint64_t rng_s[4] = {
    0x9e3779b97f4a7c15ULL,
    0xbf58476d1ce4e5b9ULL,
    0x94d049bb133111ebULL,
    0x2545f4914f6cdd1dULL,
};

static inline uint64_t rotl(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

static inline uint64_t rng_next(void) {
    uint64_t result = rotl(rng_s[1] * 5, 7) * 9;
    uint64_t t = rng_s[1] << 17;
    rng_s[2] ^= rng_s[0];
    rng_s[3] ^= rng_s[1];
    rng_s[1] ^= rng_s[2];
    rng_s[0] ^= rng_s[3];
    rng_s[2] ^= t;
    rng_s[3] = rotl(rng_s[3], 45);
    return result;
}

static inline double rng_uniform(void) {
    return (double)(rng_next() >> 11) * (1.0 / 9007199254740992.0);
}

// Fast approximate Gaussian (sum of 3 uniforms scaled, or precomputed table of 65536 Box-Muller offsets)
static int16_t gauss_tenths[65536];

static void init_gauss(void) {
    const double two_pi = 6.28318530717958647692;
    for (int i = 0; i < 65536; i += 2) {
        double u1 = rng_uniform();
        if (u1 < 1e-12) u1 = 1e-12;
        double u2 = rng_uniform();
        double r = sqrt(-2.0 * log(u1));
        double z0 = r * cos(two_pi * u2) * 100.0; // stddev = 10.0 deg = 100 tenths
        double z1 = r * sin(two_pi * u2) * 100.0;
        if (z0 < -999.0) z0 = -999.0;
        if (z0 > 999.0) z0 = 999.0;
        if (z1 < -999.0) z1 = -999.0;
        if (z1 > 999.0) z1 = 999.0;
        gauss_tenths[i] = (int16_t)llround(z0);
        gauss_tenths[i + 1] = (int16_t)llround(z1);
    }
}

static char temp_str[1999][8];
static uint8_t temp_len[1999];

static void init_temps(void) {
    for (int v = -999; v <= 999; v++) {
        int idx = v + 999;
        int av = v < 0 ? -v : v;
        int n = snprintf(temp_str[idx], sizeof(temp_str[idx]), "%s%d.%d\n",
                         v < 0 ? "-" : "", av / 10, av % 10);
        temp_len[idx] = (uint8_t)n;
    }
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <stations.txt> <rows> <output.txt> [--10k]\n", argv[0]);
        return 2;
    }
    const char *stations_path = argv[1];
    uint64_t rows = strtoull(argv[2], NULL, 10);
    const char *out_path = argv[3];
    int mode_10k = (argc >= 5 && strcmp(argv[4], "--10k") == 0);

    Station *stations = calloc(10000, sizeof(Station));
    size_t nstations = 0;

    if (mode_10k) {
        for (size_t i = 0; i < 10000; i++) {
            int n = snprintf(stations[i].name, sizeof(stations[i].name), "Station_%05zu;", i);
            stations[i].len = (size_t)n;
            stations[i].mean = -20.0 + (double)(i % 600) * 0.1;
        }
        nstations = 10000;
    } else {
        FILE *sf = fopen(stations_path, "r");
        if (!sf) { perror(stations_path); return 1; }
        char line[256];
        while (fgets(line, sizeof(line), sf) && nstations < 10000) {
            char *semi = strchr(line, ';');
            if (!semi) continue;
            size_t nlen = (size_t)(semi - line);
            if (nlen == 0 || nlen >= 120) continue;
            memcpy(stations[nstations].name, line, nlen);
            stations[nstations].name[nlen] = ';';
            stations[nstations].len = nlen + 1;
            stations[nstations].mean = strtod(semi + 1, NULL);
            nstations++;
        }
        fclose(sf);
    }

    init_gauss();
    init_temps();

    FILE *out = fopen(out_path, "wb");
    if (!out) { perror(out_path); return 1; }

    const size_t BUF_CAP = 8 * 1024 * 1024;
    char *buf = malloc(BUF_CAP);
    if (!buf) { fprintf(stderr, "oom\n"); return 1; }
    size_t pos = 0;

    int16_t *mean_t = malloc(nstations * sizeof(int16_t));
    for (size_t i = 0; i < nstations; i++) {
        mean_t[i] = (int16_t)llround(stations[i].mean * 10.0);
    }

    for (uint64_t r = 0; r < rows; r++) {
        uint64_t rnd = rng_next();
        size_t sidx = (size_t)((uint32_t)rnd % (uint32_t)nstations);
        int16_t g = gauss_tenths[(rnd >> 32) & 0xFFFF];
        int v = (int)mean_t[sidx] + (int)g;
        if (v < -999) v = -999;
        if (v > 999) v = 999;
        int tidx = v + 999;

        size_t need = stations[sidx].len + temp_len[tidx];
        if (pos + need > BUF_CAP) {
            if (fwrite(buf, 1, pos, out) != pos) { perror("fwrite"); return 1; }
            pos = 0;
        }
        memcpy(buf + pos, stations[sidx].name, stations[sidx].len);
        pos += stations[sidx].len;
        memcpy(buf + pos, temp_str[tidx], temp_len[tidx]);
        pos += temp_len[tidx];
    }
    if (pos > 0) {
        if (fwrite(buf, 1, pos, out) != pos) { perror("fwrite"); return 1; }
    }
    fclose(out);
    free(buf);
    free(mean_t);
    free(stations);
    fprintf(stderr, "generated %llu rows (%zu stations) -> %s\n",
            (unsigned long long)rows, nstations, out_path);
    return 0;
}
