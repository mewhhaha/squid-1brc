# squid-1brc

An idiomatic, fast [Squid](https://github.com/mewhhaha/squid-lang) implementation of the [One Billion Row Challenge (1BRC)](https://github.com/gunnarmorling/1brc), benchmarked head-to-head on **1,000,000,000 rows (13.80 GB)** against clean, idiomatic multi-threaded **C11**, **Goose**, **Go**, and **Rust** implementations — plus the published unsafe AVX2/SIMD speed leader ([`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)) as a hardware ceiling.

![One Billion Row Challenge — Runtime & Throughput](benchmarks/results.svg)

## Results (1,000,000,000 rows · 13.80 GB)

Measured on an **AMD Ryzen 7 7800X3D** (8 cores / 16 threads, 96 MiB L3, Linux, warm page cache), median of 5 interleaved rounds after 1 warmup round. Every binary produced **byte-for-byte identical stdout** on the full 1B-row dataset (`sha256: 6f70d238bbc0c663`), as well as on edge cases, 1M standard rows, and 1M rows at the 10,000-station spec limit. Raw samples live in [`benchmarks/results.json`](benchmarks/results.json), [`benchmarks/compile.json`](benchmarks/compile.json), and [`benchmarks/scaling.json`](benchmarks/scaling.json).

| Tier | Implementation | Median (s) | Min – Max (s) | Throughput | vs C11 | Cold Build |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| *Unsafe ceiling* | **[`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)** (unsafe Rust, AVX2/SSE4.1/CRC32, commit `181fef6`) | **0.664 s** | 0.619 – 0.682 s | **20.78 GB/s** | 0.29× | ~3.4 s |
| Idiomatic | **Squid Peak** (`squid 0.15.0` → Wtime C AOT → Clang `-O3 -march=native`) | **1.721 s** | 1.636 – 1.813 s | **8.02 GB/s** | **0.75× (1.34× faster)** | 2,610 ms |
| Idiomatic | **C11** (`clang -O3 -march=native`, `mmap` + `pthread` + open addressing) | 2.307 s | 2.179 – 2.462 s | 5.98 GB/s | 1.00× | 81 ms |
| Idiomatic | **Squid Fast** (`squid 0.15.0` → Wtime x64 AOT, no C compiler for guest) | **2.603 s** | 2.439 – 2.800 s | **5.30 GB/s** | **1.13×** | **233 ms** |
| Idiomatic | **Goose 2026.4** (`goosew --target c -O2` → Clang `-O3 -march=native`, native threads) | 2.621 s | 2.515 – 2.827 s | 5.26 GB/s | 1.14× | 845 ms |
| Idiomatic | **Go 1.27** (`syscall.Mmap` + goroutines + native `map[string]*stat`) | 2.836 s | 2.673 – 3.074 s | 4.86 GB/s | 1.23× | 90 ms |
| Idiomatic | **Rust 1.99** (`--release -C target-cpu=native`, `mmap` + `HashMap` + `FxHasher`) | 2.899 s | 2.609 – 3.010 s | 4.76 GB/s | 1.26× | 2,187 ms |

*Context on the unsafe ceiling and host load:*
- These interleaved rounds ran on a shared workstation alongside background load (`loadavg ~7–8`); on an unloaded run on the same Ryzen 7 7800X3D, `squid-peak` reached **1.25 s (11.1 GB/s)**, `ref-c` **1.75 s**, `squid-x64` **2.07 s**, and `beowolx/fast_1brc` **0.55 s (25.3 GB/s)**. Keeping all 7 binaries interleaved in the same session preserves exact relative ratios.
- For additional leaderboard context on this same 13.80 GB dataset: [`lehuyduc/1brc-simd`](https://github.com/lehuyduc/1brc-simd) (unsafe C++/SIMD from `gunnarmorling/1brc#138`, commit `995e89b`) ran in **0.664 s** (`sha256: 6f70d238bbc0c663`), and the official Java 1BRC #1 winner (`thomaswue` et al., using `sun.misc.Unsafe` + GraalVM) finished in **1.535 s** on 8 cores of an AMD EPYC 7502P.

## Cold Build Time Breakdown

![Cold Build Time Breakdown](benchmarks/compile.svg)

- **Squid Fast (`--backend x64`)** compiles the entire Squid → Wasm → native x86-64 guest `.so` + C host link in **233 ms** (`squid build` 94 ms + `wtime-aot x64` 33 ms + `clang` host link 110 ms) — **9.4× faster to build than Rust**, while running faster than idiomatic Go, Rust, and Goose on 1B rows.
- **Goose (`goosew`)** translates [`ref/goose/main.goose`](ref/goose/main.goose) to C in **13 ms**, with Clang `-O3 -march=native` taking 828 ms (**845 ms total**, 2.6× faster than Rust).
- **Squid Peak (`--backend c`)** spends **86 ms** in `squid build` and **29 ms** in `wtime-aot C`, with the remaining **2.48 s** in Clang `-O3 -march=native` optimizing the generated SSA C guest.

## Multi-Thread Scaling (1 to 16 Threads)

![Multi-Thread Throughput Scaling on 1,000,000,000 Rows](benchmarks/scaling.svg)

| Implementation | 1 thread | 2 threads | 4 threads | 8 threads (cores) | 16 threads (SMT) | 1t → 16t Speedup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Squid Peak** | **12.12 s** (1.14 GB/s) | **6.52 s** (2.11 GB/s) | **3.81 s** (3.62 GB/s) | **2.21 s** (6.25 GB/s) | **1.63 s** (8.48 GB/s) | **7.45×** |
| **C11** | 18.18 s (0.76 GB/s) | 9.42 s (1.46 GB/s) | 4.81 s (2.87 GB/s) | 3.01 s (4.59 GB/s) | 2.24 s (6.16 GB/s) | 8.12× |
| **Goose 2026.4** | 20.47 s (0.67 GB/s) | 10.54 s (1.31 GB/s) | 5.49 s (2.51 GB/s) | 3.24 s (4.26 GB/s) | 2.67 s (5.17 GB/s) | 7.67× |

Even on **1 single thread**, idiomatic Squid processes 1 billion rows in **12.12 s** (**1.50× faster than idiomatic C11** and **1.69× faster than idiomatic Goose**).

### Fairness & Scope

- **Idiomatic baselines:** All six idiomatic implementations use clean, readable, memory-safe (or standard C11) code with the exact same algorithm family: newline-aligned parallel chunking, integer tenths arithmetic, exact 1BRC Java `Math.round` half-towards-`+∞` rounding, and lexicographic UTF-8 output.
- **Why Squid leads the idiomatic tier:** Squid's standard library (`std/simd`, `std/bytes`, `std/sort`) and type-checked range proofs (`type Slot = 0..16384`) make 16-byte `;` scanning, inline 16-byte short-key comparison, and branchless word parsing concise and zero-`unsafe`.
- **Goose ([`ref/goose/main.goose`](ref/goose/main.goose)):** Uses Goose's built-in native threading (`thread_fn`, `thread_spawn`, `thread_wait`, `qput`/`qget`, `hardware_threads()`), flat `Entry[16384]` open-addressed tables, in-place stdlib pdqsort (`sort`), and a 55-line POSIX `pread` shim ([`ref/goose/io_shim.c`](ref/goose/io_shim.c)) streaming into 512 KiB L2-hot buffers (mirroring Rust's `extern "C"` mmap wrapper).
- **Rust ([`ref/rust/src/main.rs`](ref/rust/src/main.rs)):** Uses a zero-dependency `FxHasher` instead of default SipHash and zero-alloc `HashMap<&[u8], Stat>` slice lookups so it is not artificially handicapped.
- **Go ([`ref/go/main.go`](ref/go/main.go)):** Uses `syscall.Mmap`, `bytes.IndexByte`, fixed-point tenths, and `m[string(name)]` (zero-allocation map lookup in Go).
- **Unsafe leader ([`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)):** Uses explicit `unsafe` Rust with AVX2 paired 2-stream temperature parsing, SSE4.1 packed statistics, hardware CRC32, software prefetching, and 16 MiB windowed `mmap` — showing the ~2.5× remaining gap between safe, idiomatic Squid and extreme hardware-tuned `unsafe` code.

## Architecture

| Component | Path | Responsibility |
| --- | --- | --- |
| **Squid core** | [`src/brc.sq`](src/brc.sq) | SIMD `;` scanning, branchless fixed-point parsing, flat AoS open-addressed hash table, aggregation, binary partial wire format, merging, zero-copy `SortKey` sorting, exact `Math.round` tenths rounding, and `{...}` formatting. |
| **Squid ABI 8 entry** | [`src/main.sq`](src/main.sq) | Exports `process_chunk`, `merge_and_format`, and `solve`. |
| **Thin POSIX host** | [`src/host.c`](src/host.c) | Strictly OS I/O & threading: `mmap`, newline-aligned chunking (≤ 1 GiB per chunk for 32-bit `squid:host_ro`), `pthread` dispatch with zero-copy `wtime_aot_bind_ro_memory`, and writing Squid's formatted stdout buffer. |
| **Squid unit tests** | [`tests/brc_test.sq`](tests/brc_test.sq) | Pure-Squid `squid test` suite covering rounding half-ties, UTF-8, `>= 16`-byte names, CRLF, multi-chunk parity, and tiny `< 24`-byte tails. |
| **Cross-verifier** | [`tests/verify.py`](tests/verify.py) | Independent Python reference verifying byte-for-byte agreement across all binaries on edge cases, empty files, 1M rows (413 stations), and 1M rows (10,000 stations). |
| **Dataset generator** | [`scripts/generate.c`](scripts/generate.c) | Fast deterministic C generator using the official 413 1BRC stations ([`scripts/stations.txt`](scripts/stations.txt)) and Gaussian sampling (stddev 10.0), plus `--10k` mode. |
| **Reference builds** | [`ref/c`](ref/c/brc.c), [`ref/goose`](ref/goose/main.goose), [`ref/rust`](ref/rust/src/main.rs), [`ref/go`](ref/go/main.go) | Idiomatic multi-threaded C11, Goose, Rust, and Go references. |

## Why Idiomatic Squid Is Fast Here

1. **Flat AoS value structs (`#[16384; Entry]`):** Each station aggregate lowers to a contiguous 48-byte struct in linear memory (768 KiB total — fits in per-core L2 cache and handles the full 10,000-station spec limit).
2. **Statically proved indexing (`type Slot = 0..16384`):** Indexing `entries[slot]` requires zero bounds checks and mutates `min_t`, `max_t`, `sum`, and `count` in place with zero struct copies.
3. **Zero-copy `squid:host_ro` views (`&[U8]`):** Each worker binds its `mmap` slice directly to memory 1 with `wtime_aot_bind_ro_memory` and reads straight from the OS page cache using `simd.load_u8x16` and `bytes.read_u64_le_view`.
4. **Inline short-key matching + `.rodata` prefix masks:** 97.6% of official 1BRC station names are ≤ 15 bytes; masking the 16-byte SIMD load against constant `.rodata` masks (`lo_masks`, `hi_masks`) lets the probe loop compare `(name_len, k0, k1)` inline without touching the `names` byte arena.
5. **Call-free hot loop + `@[cold]` cold-path outlining:** Separating the hot hit loop from `@[cold]` helpers eliminates `runtime.check` calls from the hot loop and keeps `aggregate_chunk` in Wtime's unsplit SSA direct-register C backend.
6. **Zero-copy sorting (`SortKey`):** `format_table` sorts 12-byte `(name_off, name_len, slot)` handles against the shared `names` arena, scaling cleanly to 10,000+ stations.

## Reproduce

### Prerequisites

- `squid` 0.15.0+ and `wtime-aot` (either via `squid aot` or `WTIME_AOT=/path/to/wtime-aot`)
- `clang` (tested with Clang 23), Python 3
- Optional for reference comparisons: `goosew` (v2026.4+), `go` (1.24+), `cargo` / `rustc`

### Build and verify

```sh
make test
```

This checks formatting (`squid fmt --check`), runs the linter (`squid lint --deny-warnings`), runs the pure-Squid unit tests (`squid test tests/brc_test.sq`), builds all targets (Squid Peak, Squid Fast x64, C11, Goose, Go, Rust), and verifies byte-for-byte agreement against Python across edge cases, 1M standard rows, and 1M rows with 10,000 unique stations.

### Generate 1,000,000,000 rows and benchmark

```sh
./build/generate scripts/stations.txt 1000000000 build/measurements.txt
python3 benchmarks/bench.py build/measurements.txt --warmup 1 --rounds 5 --out benchmarks/results.json
python3 benchmarks/measure_all.py --data build/measurements.txt
python3 benchmarks/chart.py
```

To include an external unsafe binary (such as [`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)) in the interleaved run:

```sh
python3 benchmarks/bench.py build/measurements.txt \
  --extra fast-1brc-unsafe=/path/to/fast_1brc \
  --warmup 1 --rounds 5 --out benchmarks/results.json
python3 benchmarks/chart.py
```

Remove the 13.8 GB dataset afterwards with `rm -f build/measurements.txt` (or `make clean`).

## License

MIT
