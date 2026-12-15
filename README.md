# squid-1brc

An idiomatic, fast [Squid](https://github.com/mewhhaha/squid-lang) implementation of the [One Billion Row Challenge (1BRC)](https://github.com/gunnarmorling/1brc), benchmarked head-to-head on **1,000,000,000 rows (13.80 GB)** against clean, idiomatic multi-threaded **C11**, **Goose**, **Go**, and **Rust** implementations — plus the published unsafe AVX2/SIMD speed leader ([`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)) as a hardware ceiling.

![One Billion Row Challenge — Runtime & Throughput](benchmarks/results.svg)

## Results (1,000,000,000 rows · 13.80 GB)

Measured on an **AMD Ryzen 7 7800X3D** (8 cores / 16 threads, 96 MiB L3, Linux, warm page cache), median of 5 interleaved rounds after 1 warmup round. Every binary produced **byte-for-byte identical stdout** on the full 1B-row dataset (`sha256: 6f70d238bbc0c663`), as well as on edge cases, 1M standard rows, and 1M rows at the 10,000-station spec limit. Raw samples live in [`benchmarks/results.json`](benchmarks/results.json), [`benchmarks/compile.json`](benchmarks/compile.json), and [`benchmarks/scaling.json`](benchmarks/scaling.json).

| Tier | Implementation | Median (s) | Min – Max (s) | Throughput | vs C11 | Cold Build |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| *Unsafe ceiling* | **[`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)** (unsafe Rust, AVX2/SSE4.1/CRC32, commit `181fef6`) | **0.478 s** | 0.475 – 0.481 s | **28.85 GB/s** | 0.28× | ~3.4 s |
| Idiomatic | **Squid Peak** (`squid` → Wtime C AOT `--guard-pages` → Clang `-O3 -march=native`) | **0.567 s** | 0.559 – 0.589 s | **24.33 GB/s** | **0.33× (3.01× faster)** | 1,347 ms |
| Idiomatic | **Squid Fast** (`squid` → Wtime x64 AOT `--guard-pages`, no C compiler for guest) | **0.806 s** | 0.782 – 0.816 s | **17.11 GB/s** | **0.47× (2.12× faster)** | **165 ms** |
| Idiomatic | **C11** (`clang -O3 -march=native`, `mmap` + `pthread` + open addressing) | 1.708 s | 1.682 – 1.715 s | 8.08 GB/s | 1.00× | 69 ms |
| Idiomatic | **Goose 2026.4** (`goosew --target c -O2` → Clang `-O3 -march=native`, native threads) | 1.955 s | 1.941 – 1.974 s | 7.06 GB/s | 1.14× | 733 ms |
| Idiomatic | **Rust 1.99** (`--release -C target-cpu=native`, `mmap` + `HashMap` + `FxHasher`) | 2.067 s | 2.059 – 2.079 s | 6.67 GB/s | 1.21× | 1,704 ms |
| Idiomatic | **Go 1.27** (`syscall.Mmap` + goroutines + native `map[string]*stat`) | 2.177 s | 2.138 – 2.285 s | 6.34 GB/s | 1.27× | 69 ms |

*Context on the unsafe ceiling and host load:*
- 100% memory-safe, idiomatic **Squid Peak** finishes 1 billion rows in **0.567 s (24.33 GB/s)** — within **1.19× (89 ms)** of the maxed-out unsafe Rust leader (`beowolx/fast_1brc`, **0.478 s / 28.85 GB/s**), while running **3.01× faster than idiomatic C11**, **3.45× faster than Goose**, **3.65× faster than idiomatic Rust**, and **3.84× faster than Go**.
- Even **Squid Fast (`--backend x64`)**, which skips LLVM/Clang for the guest and builds in **165 ms**, runs in **0.806 s (17.11 GB/s)** — **2.12× faster than idiomatic C11**.
- For additional leaderboard context on this same 13.80 GB dataset: [`lehuyduc/1brc-simd`](https://github.com/lehuyduc/1brc-simd) (unsafe C++/SIMD from `gunnarmorling/1brc#138`, commit `995e89b`) ran in **0.664 s** (`sha256: 6f70d238bbc0c663`), and the official Java 1BRC #1 winner (`thomaswue` et al., using `sun.misc.Unsafe` + GraalVM) finished in **1.535 s** on 8 cores of an AMD EPYC 7502P.

## Cold Build Time Breakdown

![Cold Build Time Breakdown](benchmarks/compile.svg)

- **Squid Fast (`--backend x64`)** compiles the entire Squid → Wasm → native x86-64 guest `.so` + C host link in **165 ms** (`squid build` 72 ms + `wtime-aot x64` 8 ms + `clang` host link 85 ms) — **10.3× faster to build than Rust**, while running **2.56× faster than idiomatic Rust** on 1B rows.
- **Goose (`goosew`)** translates [`ref/goose/main.goose`](ref/goose/main.goose) to C in **11 ms**, with Clang `-O3 -march=native` taking 722 ms (**733 ms total**, 2.3× faster to build than Rust).
- **Squid Peak (`--backend c`)** spends **75 ms** in `squid build` and **6 ms** in `wtime-aot C`, with **1,265 ms** in Clang `-O3 -march=native` (**1.35 s total**, faster to build than Rust's 1.70 s).

## Multi-Thread Scaling (1 to 16 Threads)

![Multi-Thread Throughput Scaling on 1,000,000,000 Rows](benchmarks/scaling.svg)

| Implementation | 1 thread | 2 threads | 4 threads | 8 threads (cores) | 16 threads (SMT) | 1t → 16t Speedup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Squid Peak** | **6.51 s** (2.12 GB/s) | **3.22 s** (4.28 GB/s) | **1.65 s** (8.38 GB/s) | **0.93 s** (14.87 GB/s) | **0.64 s** (21.43 GB/s) | **10.11×** |
| **C11** | 17.13 s (0.81 GB/s) | 8.66 s (1.59 GB/s) | 4.50 s (3.07 GB/s) | 2.69 s (5.13 GB/s) | 1.78 s (7.74 GB/s) | 9.61× |
| **Goose 2026.4** | 18.48 s (0.75 GB/s) | 9.18 s (1.50 GB/s) | 4.64 s (2.98 GB/s) | 2.73 s (5.05 GB/s) | 2.06 s (6.70 GB/s) | 8.98× |

Even on **1 single thread**, idiomatic Squid processes 1 billion rows in **6.51 s (2.12 GB/s)** — **2.63× faster than idiomatic C11** and **2.84× faster than idiomatic Goose**. (The 16-thread scaling pass ran under heavier background load than the interleaved main benchmark above, where Squid Peak reached 0.567 s / 24.33 GB/s.)

### Fairness & Scope

- **Idiomatic baselines:** All six idiomatic implementations use clean, readable, memory-safe (or standard C11) code with the exact same algorithm family: newline-aligned parallel chunking, integer tenths arithmetic, exact 1BRC Java `Math.round` half-towards-`+∞` rounding, and lexicographic UTF-8 output.
- **Why Squid leads the idiomatic tier:** Squid's standard library (`std/simd`, `std/bytes`, `std/sort`), type-checked range proofs (`type Slot = 0..32768`), compiler-proved SIMD windows, and Wtime AOT's hardware guard pages + loop-versioned `host_ro` bounds elimination make dual-cursor `;` scanning, paired SIMD temperature parsing, and inline 31-byte key matching concise and 100% memory-safe.
- **Goose ([`ref/goose/main.goose`](ref/goose/main.goose)):** Uses Goose's built-in native threading (`thread_fn`, `thread_spawn`, `thread_wait`, `qput`/`qget`, `hardware_threads()`), flat `Entry[16384]` open-addressed tables, in-place stdlib pdqsort (`sort`), and a 55-line POSIX `pread` shim ([`ref/goose/io_shim.c`](ref/goose/io_shim.c)) streaming into 512 KiB L2-hot buffers (mirroring Rust's `extern "C"` mmap wrapper).
- **Rust ([`ref/rust/src/main.rs`](ref/rust/src/main.rs)):** Uses a zero-dependency `FxHasher` instead of default SipHash and zero-alloc `HashMap<&[u8], Stat>` slice lookups so it is not artificially handicapped.
- **Go ([`ref/go/main.go`](ref/go/main.go)):** Uses `syscall.Mmap`, `bytes.IndexByte`, fixed-point tenths, and `m[string(name)]` (zero-allocation map lookup in Go).
- **Unsafe leader ([`beowolx/fast_1brc`](https://github.com/beowolx/fast_1brc)):** Uses explicit `unsafe` Rust with AVX2 paired 2-stream temperature parsing, SSE4.1 packed statistics, hardware CRC32, software prefetching, and 16 MiB windowed `mmap` — leaving only a ~1.19× (89 ms) gap between 100% memory-safe, idiomatic Squid and extreme hardware-tuned `unsafe` code.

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
   - `squidc` (`45fa9cc0`) proves `pos <= len - K` SIMD/word windows, bounded `bitmask`/`ctz` offsets, `.rodata` constant scalar arrays, and Mode-2 view-specialized workers on `@[noinline]` helpers so `scan_hits_dual` has zero `runtime.check` calls.
   - `wtime-aot` (`448c0e2d`, `6be4a5a6`, `a94a1472`) adds `--guard-pages` on `--backend c` (8 GiB `PROT_NONE` guard reservation with signal-handler trap recovery), variable-step `host_range` loop versioning (hoisting all four `host_ro` bounds checks out of `scan_hits_dual` into a single entry check), and vector-register C SIMD helpers (eliminating XMM↔GP crossings and lowering `i32x4.dot_i16x8_s` to `_mm_madd_epi16`).
2. **Cache-line-aligned AoS structs (`#[32768; Entry]`):** Each `Entry` is an exact 64 bytes (`slot << 6`, naturally 8-byte aligned `U64`/`I64` fields). All 413 active 1BRC stations fit in 26.4 KiB of L1D cache, while 32,768 slots keep load factor at 0.30 even at the 10,000-station spec limit.
3. **Statically proved indexing (`type Slot = 0..32768`):** Indexing `entries[slot]` requires zero bounds checks and mutates `min_t`, `max_t`, `sum`, and `rows` in place with zero struct copies.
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
