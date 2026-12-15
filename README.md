# squid-1brc

An idiomatic, fast [Squid](https://github.com/mewhhaha/squid-lang) implementation of the [One Billion Row Challenge (1BRC)](https://github.com/gunnarmorling/1brc), benchmarked head-to-head against clean, idiomatic multi-threaded C11, Rust, and Go implementations on **1,000,000,000 rows (13.80 GB)**.

![One Billion Row Challenge — Idiomatic Squid vs C, Rust, and Go](benchmarks/results.svg)

## Results (1,000,000,000 rows · 13.80 GB)

Measured on an **AMD Ryzen 7 7800X3D** (8 cores / 16 threads, 96 MiB L3, Linux, warm page cache), median of 5 interleaved rounds after 1 warmup round. Every implementation produces **byte-for-byte identical stdout** on the full 1B-row dataset (`sha256: 6f70d238bbc0c663`), as well as on edge cases, 1M standard rows, and 1M rows at the 10,000-station spec limit. Raw samples live in [`benchmarks/results.json`](benchmarks/results.json).

| Implementation | Median (s) | Min – Max (s) | Throughput | vs C | Cold Build |
| --- | ---: | ---: | ---: | ---: | ---: |
| **Squid Peak** (`squid 0.15.0` → Wtime C AOT → Clang `-O3 -march=native`) | **1.248 s** | 1.220 – 1.311 s | **11.05 GB/s** | **0.71× (1.40× faster)** | 2,008 ms |
| **C11** (`clang -O3 -march=native`, `mmap` + `pthread` + open addressing) | 1.749 s | 1.651 – 1.768 s | 7.89 GB/s | 1.00× | 77 ms |
| **Squid Fast** (`squid 0.15.0` → Wtime x64 AOT, no C compiler for guest) | **2.071 s** | 2.031 – 2.172 s | **6.66 GB/s** | 1.18× | **173 ms** |
| **Rust 1.99** (`--release -C target-cpu=native`, `mmap` + `HashMap` + `FxHasher`) | 2.144 s | 2.022 – 2.230 s | 6.43 GB/s | 1.23× | 1,708 ms |
| **Go 1.27** (`syscall.Mmap` + goroutines + native `map[string]*stat`) | 2.245 s | 2.213 – 2.294 s | 6.14 GB/s | 1.28× | 71 ms |

- **Squid compile breakdown:** `squid build` (`src/main.sq` + `src/brc.sq` → 59 KiB `brc.wasm`) takes **73 ms**; `wtime-aot --backend x64` emits the native x86-64 guest `.so` in **23 ms**.
- **Squid Peak thread scaling** (1B rows, warm cache): **11.55 s** (`1` thread) → **1.95 s** (`8` threads) → **1.25 s** (`16` threads, **9.2×** speedup on 8 physical cores).
- **Throughput:** **801 million rows/sec** in Squid Peak; **483 million rows/sec** in Squid Fast (`--backend x64`).

### Fairness & Scope

This repository compares **clean, idiomatic, multi-threaded code** across languages rather than extreme contest-tuned micro-benchmarks:

- All implementations use the exact same OS strategy (`mmap` read-only, newline-aligned per-thread chunks, integer tenths arithmetic, exact 1BRC Java `Math.round` half-towards-`+∞` rounding, and lexicographic UTF-8 output).
- **Squid** (`src/brc.sq` + `src/main.sq`) keeps 100% of 1BRC logic in safe, zero-`unsafe` Squid, using Squid's standard library (`std/simd`, `std/bytes`, `std/sort`) and type-checked range proofs (`type Slot = 0..16384`). Because Squid's standard `std/simd` makes 16-byte `;` scanning, inline 16-byte short-key comparison, and branchless word parsing concise and idiomatic, Squid beats the idiomatic C11 reference (`memchr` + FNV-1a + `memcmp`) by 1.40×. A hand-tuned unsafe C/Rust/Java contest entry using AVX2/SWAR/custom allocators would run faster than all of these idiomatic baselines.
- **Rust** (`ref/rust/src/main.rs`) uses a zero-dependency `FxHasher` instead of default SipHash and zero-alloc `HashMap<&[u8], Stat>` slice lookups so it is not artificially handicapped.
- **Go** (`ref/go/main.go`) uses `bytes.IndexByte`, fixed-point tenths, and `m[string(name)]` (which the Go compiler optimizes to zero-allocation lookups).

## Architecture

| Component | Path | Responsibility |
| --- | --- | --- |
| **Squid core** | [`src/brc.sq`](src/brc.sq) | SIMD `;` scanning, branchless fixed-point parsing, flat AoS open-addressed hash table, aggregation, binary partial wire format, merging, zero-copy `SortKey` sorting, exact `Math.round` tenths rounding, and `{...}` formatting. |
| **Squid ABI 8 entry** | [`src/main.sq`](src/main.sq) | Exports `process_chunk`, `merge_and_format`, and `solve`. |
| **Thin POSIX host** | [`src/host.c`](src/host.c) | Strictly OS I/O & threading: `mmap`, newline-aligned chunking (≤ 1 GiB per chunk to fit 32-bit `squid:host_ro`), `pthread` dispatch with zero-copy `wtime_aot_bind_ro_memory`, and writing Squid's formatted stdout buffer. |
| **Squid unit tests** | [`tests/brc_test.sq`](tests/brc_test.sq) | Pure-Squid `squid test` suite covering rounding half-ties, UTF-8, `>= 16`-byte names, CRLF, multi-chunk parity, and tiny `< 24`-byte tails. |
| **Cross-verifier** | [`tests/verify.py`](tests/verify.py) | Independent Python reference verifying byte-for-byte agreement across all binaries on edge cases, empty files, 1M rows (413 stations), and 1M rows (10,000 stations). |
| **Dataset generator** | [`scripts/generate.c`](scripts/generate.c) | Fast deterministic C generator using the official 413 1BRC stations ([`scripts/stations.txt`](scripts/stations.txt)) and Gaussian sampling (stddev 10.0), plus `--10k` mode. |
| **Reference builds** | [`ref/c`](ref/c/brc.c), [`ref/rust`](ref/rust/src/main.rs), [`ref/go`](ref/go/main.go) | Idiomatic multi-threaded C11, Rust, and Go references. |

## Why Idiomatic Squid Is Fast Here

1. **Flat AoS value structs (`#[16384; Entry]`):** Each station aggregate (`k0`, `k1`, `name_off`, `name_len`, `min_t`, `max_t`, `sum`, `count`) lowers to a contiguous 48-byte struct in linear memory (768 KiB total — fits in per-core L2 cache and handles the full 10,000-station spec limit).
2. **Statically proved indexing (`type Slot = 0..16384`):** Indexing `entries[slot]` requires zero bounds checks and mutates `min_t`, `max_t`, `sum`, and `count` in place with zero struct copies.
3. **Zero-copy `squid:host_ro` views (`&[U8]`):** Each worker binds its `mmap` slice directly to memory 1 with `wtime_aot_bind_ro_memory` and reads straight from the OS page cache using `simd.load_u8x16` and `bytes.read_u64_le_view`.
4. **Inline short-key matching + `.rodata` prefix masks:** 97.6% of official 1BRC station names are ≤ 15 bytes; masking the already-loaded 16-byte SIMD vector against constant `.rodata` masks (`lo_masks`, `hi_masks`) lets the probe loop compare `(name_len, k0, k1)` inline without touching the `names` byte arena.
5. **Call-free hot loop + `@[cold]` cold-path outlining:** Separating the hot hit loop from `@[cold]` helpers (`find_semi`, `parse_temp_safe`, `hash_slice`, `find_slice_slot`, `record_new_station`, `aggregate_tail`) eliminates `runtime.check` calls from the hot loop and keeps `aggregate_chunk` small enough for Wtime's unsplit SSA direct-register C backend.
6. **Zero-copy sorting (`SortKey`):** `format_table` sorts 12-byte `(name_off, name_len, slot)` handles against the single `names` arena instead of allocating per-station string copies, scaling effortlessly to 10,000+ stations.

## Reproduce

### Prerequisites

- `squid` 0.15.0+ and `wtime-aot` (either via `squid aot` or `WTIME_AOT=/path/to/wtime-aot`)
- `clang` (tested with Clang 23), Python 3
- Optional for reference comparisons: `go` (1.24+) and `cargo` / `rustc`

### Build and verify

```sh
make test
```

This checks formatting (`squid fmt --check`), runs the linter (`squid lint --deny-warnings`), runs the pure-Squid unit tests (`squid test tests/brc_test.sq`), builds all targets, and verifies byte-for-byte agreement against Python across edge cases, 1M standard rows, and 1M rows with 10,000 unique stations.

### Generate 1,000,000,000 rows and benchmark

```sh
./build/generate scripts/stations.txt 1000000000 build/measurements.txt
python3 benchmarks/bench.py build/measurements.txt --warmup 1 --rounds 5 --out benchmarks/results.json
python3 benchmarks/chart.py
```

Remove the 13.8 GB dataset afterwards with `rm -f build/measurements.txt` (or `make clean`).

## License

MIT
