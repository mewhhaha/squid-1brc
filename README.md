# squid-1brc

An idiomatic, fast [Squid](https://github.com/mewhhaha/squid-lang) implementation of the [One Billion Row Challenge (1BRC)](https://github.com/gunnarmorling/1brc), benchmarked head-to-head on **1,000,000,000 rows (13.80 GB)** against clean, idiomatic multi-threaded **C11**, **Goose**, **Go**, and **Rust** implementations — plus the published unsafe AVX2/SIMD speed leader ([`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)) as a hardware ceiling.

![One Billion Row Challenge — Runtime & Throughput](benchmarks/results.svg)

## Results (1,000,000,000 rows · 13.80 GB)

Measured on an **AMD Ryzen 7 7800X3D** (8 cores / 16 threads, 96 MiB L3, Linux, warm page cache), median of 5 interleaved rounds after 1 warmup round. Every binary produced **byte-for-byte identical stdout** on the full 1B-row dataset (`sha256: 6f70d238bbc0c663`), as well as on edge cases, 1M standard rows, and 1M rows at the 10,000-station spec limit. Raw samples live in [`benchmarks/results.json`](benchmarks/results.json), [`benchmarks/compile.json`](benchmarks/compile.json), and [`benchmarks/scaling.json`](benchmarks/scaling.json).

| Tier | Implementation | Median (s) | Min – Max (s) | Throughput | vs C11 | Cold Build |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| *Unsafe ceiling* | **[`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)** (unsafe Rust, AVX2/SSE4.1/CRC32, commit `181fef6`) | **0.497 s** | 0.487 – 0.517 s | **27.77 GB/s** | 0.28× | ~3.2 s |
| Idiomatic | **Squid Peak** (`squid` → Wtime C AOT `--guard-pages` → Clang `-O3 -march=native`) | **0.601 s** | 0.599 – 0.617 s | **22.94 GB/s** | **0.34× (2.93× faster)** | 1,331 ms |
| Idiomatic | **Squid Fast** (`squid` → Wtime x64 AOT `--guard-pages`, no C compiler for guest) | **0.756 s** | 0.736 – 0.770 s | **18.25 GB/s** | **0.43× (2.33× faster)** | **178 ms** |
| Idiomatic | **C11** (`clang -O3 -march=native`, `mmap` + `pthread` + open addressing) | 1.763 s | 1.726 – 1.787 s | 7.82 GB/s | 1.00× | 70 ms |
| Idiomatic | **Goose 2026.4** (`goosew --target c -O2` → Clang `-O3 -march=native`, native threads) | 1.968 s | 1.933 – 2.031 s | 7.01 GB/s | 1.12× | 549 ms |
| Idiomatic | **Rust 1.99** (`--release -C target-cpu=native`, `mmap` + `HashMap` + `FxHasher`) | 2.142 s | 2.115 – 2.146 s | 6.44 GB/s | 1.22× | 1,724 ms |
| Idiomatic | **Go 1.27** (`syscall.Mmap` + goroutines + native `map[string]*stat`) | 2.210 s | 2.208 – 2.284 s | 6.24 GB/s | 1.25× | 70 ms |

*Context on the unsafe ceiling and host load:*
- 100% memory-safe, idiomatic **Squid Peak** finishes 1 billion rows in **0.601 s (22.94 GB/s)** — within **1.21× (105 ms)** of the maxed-out unsafe Rust leader (`beowolx/fast_1brc`, **0.497 s / 27.77 GB/s**), while running **2.93× faster than idiomatic C11**, **3.27× faster than Goose**, **3.56× faster than idiomatic Rust**, and **3.67× faster than Go**.
- **Squid Fast (`--backend x64`)**, which skips LLVM/Clang for the guest and builds in **178 ms**, runs in **0.756 s (18.25 GB/s, min 0.736 s)** — **2.33× faster than idiomatic C11** and **2.83× faster than idiomatic Rust**, boosted by native x64 multi-exit `host_ro` loop versioning and hoisted slice-window checks.
- For additional leaderboard context on this same 13.80 GB dataset: [`lehuyduc/1brc-simd`](https://github.com/lehuyduc/1brc-simd) (unsafe C++/SIMD from `gunnarmorling/1brc#138`, commit `995e89b`) ran in **0.664 s** (`sha256: 6f70d238bbc0c663`), and the official Java 1BRC #1 winner (`thomaswue` et al., using `sun.misc.Unsafe` + GraalVM) finished in **1.535 s** on 8 cores of an AMD EPYC 7502P.

## Cold Build Time Breakdown

![Cold Build Time Breakdown](benchmarks/compile.svg)

- **Squid Fast (`--backend x64`)** compiles the entire Squid → Wasm → native x86-64 guest `.so` + C host link in **178 ms** (`squid build` 81 ms + `wtime-aot x64` 8 ms + `clang` host link 88 ms) — **9.7× faster to build than Rust**, while running **2.83× faster than idiomatic Rust** on 1B rows.
- **Goose (`goosew`)** translates [`ref/goose/main.goose`](ref/goose/main.goose) to C in **12 ms**, with Clang `-O3 -march=native` taking 537 ms (**549 ms total**, 3.1× faster to build than Rust).
- **Squid Peak (`--backend c`)** spends **76 ms** in `squid build` and **6 ms** in `wtime-aot C`, with **1,249 ms** in Clang `-O3 -march=native` (**1.33 s total**, faster to build than Rust's 1.72 s).

## Multi-Thread Scaling (1 to 16 Threads)

![Multi-Thread Throughput Scaling on 1,000,000,000 Rows](benchmarks/scaling.svg)

| Implementation | 1 thread | 2 threads | 4 threads | 8 threads (cores) | 16 threads (SMT) | 1t → 16t Speedup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Squid Peak** | **6.86 s** (2.01 GB/s) | **3.42 s** (4.03 GB/s) | **1.73 s** (7.96 GB/s) | **0.92 s** (15.04 GB/s) | **0.61 s** (22.56 GB/s) | **11.22×** |
| **C11** | 17.23 s (0.80 GB/s) | 8.75 s (1.58 GB/s) | 4.55 s (3.03 GB/s) | 2.43 s (5.67 GB/s) | 1.76 s (7.84 GB/s) | 9.80× |
| **Goose 2026.4** | 19.18 s (0.72 GB/s) | 9.53 s (1.45 GB/s) | 4.72 s (2.92 GB/s) | 2.48 s (5.57 GB/s) | 1.95 s (7.08 GB/s) | 9.85× |

Even on **1 single thread**, idiomatic Squid processes 1 billion rows in **6.86 s (2.01 GB/s)** — **2.51× faster than idiomatic C11** and **2.80× faster than idiomatic Goose**, scaling **11.22×** across 8 physical cores / 16 SMT threads.

### Fairness & Scope

- **Idiomatic baselines:** All six idiomatic implementations use clean, readable, memory-safe (or standard C11) code with the exact same algorithm family: newline-aligned parallel chunking, integer tenths arithmetic, exact 1BRC Java `Math.round` half-towards-`+∞` rounding, and lexicographic UTF-8 output.
- **Why Squid leads the idiomatic tier:** Squid's standard library (`std/simd`, `std/bytes`, `std/sort`), type-checked range proofs (`type Slot = 0..32768`), compiler-proved SIMD windows, and Wtime AOT's hardware guard pages + loop-versioned `host_ro` bounds elimination make dual-cursor `;` scanning, paired SIMD temperature parsing, and inline 31-byte key matching concise and 100% memory-safe.
- **Goose ([`ref/goose/main.goose`](ref/goose/main.goose)):** Uses Goose's built-in native threading (`thread_fn`, `thread_spawn`, `thread_wait`, `qput`/`qget`, `hardware_threads()`), flat `Entry[16384]` open-addressed tables, in-place stdlib pdqsort (`sort`), and a 55-line POSIX `pread` shim ([`ref/goose/io_shim.c`](ref/goose/io_shim.c)) streaming into 512 KiB L2-hot buffers (mirroring Rust's `extern "C"` mmap wrapper).
- **Rust ([`ref/rust/src/main.rs`](ref/rust/src/main.rs)):** Uses a zero-dependency `FxHasher` instead of default SipHash and zero-alloc `HashMap<&[u8], Stat>` slice lookups so it is not artificially handicapped.
- **Go ([`ref/go/main.go`](ref/go/main.go)):** Uses `syscall.Mmap`, `bytes.IndexByte`, fixed-point tenths, and `m[string(name)]` (zero-allocation map lookup in Go).
- **Unsafe leader ([`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)):** Uses explicit `unsafe` Rust with AVX2 paired 2-stream temperature parsing, SSE4.1 packed statistics, hardware CRC32, software prefetching, and 16 MiB windowed `mmap` — leaving only a ~1.21× (105 ms) gap between 100% memory-safe, idiomatic Squid and extreme hardware-tuned `unsafe` code.

## Architecture

| Component | Path | Responsibility |
| --- | --- | --- |
| **Squid core** | [`src/brc.sq`](src/brc.sq) | Dual-cursor SIMD `;` scanning, paired 128-bit SIMD temperature parsing (`parse_two_temps`), 64-byte cache-line-aligned AoS hash table (`#[32768; Entry]`), aggregation, binary partial wire format, merging, zero-copy `SortKey` sorting, exact `Math.round` tenths rounding, and `{...}` formatting. |
| **Squid ABI 8 entry** | [`src/main.sq`](src/main.sq) | Exports `process_chunk`, `merge_and_format`, and `solve`. |
| **Thin POSIX host** | [`src/host.c`](src/host.c) | Strictly OS I/O & threading: per-worker 32 MiB newline-aligned `mmap` windows (unmapped concurrently inside each worker), `pthread` dispatch with zero-copy `wtime_aot_bind_ro_memory`, and writing Squid's formatted stdout buffer. |
| **Squid unit tests** | [`tests/brc_test.sq`](tests/brc_test.sq) | Pure-Squid `squid test` suite covering rounding half-ties, all 1,999 temperatures × LF/CRLF for both `parse_temp_word` and SIMD `parse_two_temps` (15,992 assertions), UTF-8, `>= 16`-byte names, multi-chunk parity, and tiny `< 24`-byte tails. |
| **Cross-verifier** | [`tests/verify.py`](tests/verify.py) | Independent Python reference verifying byte-for-byte agreement across all binaries on edge cases (including 15/16/31/32/100-byte names and CRLF), empty files, 1M rows (413 stations), and 1M rows (10,000 stations). |
| **Dataset generator** | [`scripts/generate.c`](scripts/generate.c) | Fast deterministic C generator using the official 413 1BRC stations ([`scripts/stations.txt`](scripts/stations.txt)) and Gaussian sampling (stddev 10.0), plus `--10k` mode. |
| **Reference builds** | [`ref/c`](ref/c/brc.c), [`ref/goose`](ref/goose/main.goose), [`ref/rust`](ref/rust/src/main.rs), [`ref/go`](ref/go/main.go) | Idiomatic multi-threaded C11, Goose, Rust, and Go references. |

## Why Idiomatic Squid Is Fast Here

1. **Zero-bounds-check hot loop via safe compiler & AOT proofs:**
   - `squidc` (`6548c2e7`, `8cd7f8f9`) proves `pos <= len - K` SIMD/word windows, bounded `bitmask`/`ctz` offsets, `.rodata` constant scalar arrays, natural 8-byte record alignment, comment-independent AST view-specialization budgets, and Mode-1/Mode-2 external worker borrow analysis with `squid:cold` propagation — so `scan_hits_dual` has zero `runtime.check` calls while cleanly factoring its `@[cold] resolve_miss` path out of line.
   - `wtime-aot` (`576ad4fb`, `6946bfe6`) pairs `--guard-pages` with native 16-byte vector `wt_v128` (`vector_size(16)`), static `mem0` `WT_L_INBOUNDS` / `WT_S_INBOUNDS` bounds elimination, and variable-step `host_ro` loop versioning + slice-trap hoisting on **both** the C backend and the x86-64 backend (including multi-exit join loops).
2. **Cache-line-aligned AoS structs (`#[32768; Entry]`):** `squidc` automatically orders fields by descending alignment (`[8, 4, 2, 1]`) and aligns 64-bit records to 8 bytes with zero manual padding (`Entry` is an exact 64 bytes, `slot << 6`). All 413 active 1BRC stations fit in 26.4 KiB of L1D cache, while 32,768 slots keep load factor at 0.30 even at the 10,000-station spec limit.
3. **Statically proved indexing (`type Slot = 0..32768`):** Indexing `entries[slot]` requires zero bounds checks and mutates `min_t`, `max_t`, `sum`, and `count` in place with zero struct copies.
4. **Dual-cursor SIMD scanning + paired 128-bit temperature parsing (`std/simd`):** `scan_hits_dual` advances two independent cursors per iteration to hide L1/L2 latency and parses both temperatures simultaneously in one `U8x16`/`I16x8`/`U32x4` vector (`parse_two_temps`) with zero branches and zero XMM↔GP crossings.
5. **Inline 31-byte key matching + `.rodata` masks:** 100% of official 1BRC station names (and 10k-station names) are ≤ 31 bytes; short (1–15 byte) names mask against constant `.rodata` masks (`lo_masks`, `hi_masks`) and compare inline against `(name_len, k0, k1)` without touching the `names` byte arena, while 16–31 byte names compare `(k0, k1, k2, k3)` via `parse_medium_line`.
6. **Concurrent windowed `mmap` I/O:** [`src/host.c`](src/host.c) dispatches 32 MiB newline-aligned `mmap` windows across worker threads and unmaps each window inside its worker, avoiding single-threaded multi-gigabyte `munmap` teardown at exit while keeping all parsing strictly in Squid.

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
