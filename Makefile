SQUID ?= squid
WTIME_AOT ?= $(SQUID) aot
GOOSE ?= goosew
CC = clang
CFLAGS ?= -O3 -march=native
GUEST_FLAGS = $(CFLAGS) -ffp-contract=off -DWT_LINEAR_MEMORY_NO_THP=1
SQUID_BUILD_FLAGS ?= --stack-mb 4 --heap-mb 16 --transport-mb 32
GO ?= go
CARGO ?= cargo
RUST_TOOLCHAIN ?= 1.99.1

.PHONY: all refs clean test verify

all: build/squid-1brc build/squid-1brc-x64 build/generate

refs: build/ref-c build/ref-goose build/ref-go build/ref-rust

build/brc.wasm: src/main.sq src/brc.sq Makefile
	mkdir -p build
	$(SQUID) build src/main.sq $@ $(SQUID_BUILD_FLAGS)

build/squid-1brc: build/brc.wasm src/host.c Makefile
	rm -rf build/aot-c
	mkdir -p build/aot-c
	$(WTIME_AOT) $< --backend c --cdylib --guard-pages -o build/aot-c
	$(CC) $(GUEST_FLAGS) -Ibuild/aot-c src/host.c build/aot-c/*.c -lm -lpthread -o $@

build/squid-1brc-x64: build/brc.wasm src/host.c Makefile
	rm -rf build/aot-x64
	mkdir -p build/aot-x64
	$(WTIME_AOT) $< --backend x64 --cdylib --guard-pages -o build/aot-x64/libbrc_x64.so
	$(CC) $(CFLAGS) src/host.c -Lbuild/aot-x64 -lbrc_x64 -Wl,-rpath,'$$ORIGIN/aot-x64' -lm -lpthread -o $@

build/generate: scripts/generate.c scripts/stations.txt
	mkdir -p build
	$(CC) $(CFLAGS) scripts/generate.c -lm -o $@

build/ref-c: ref/c/brc.c
	mkdir -p build
	$(CC) $(CFLAGS) $< -lpthread -o $@

build/ref-goose: ref/goose/main.goose ref/goose/io_shim.c
	mkdir -p build/goose
	$(GOOSE) ref/goose/main.goose --target c -O2 -o build/goose/main.c
	$(CC) $(CFLAGS) build/goose/main.c ref/goose/io_shim.c -lm -lpthread -o $@

build/ref-go: ref/go/main.go ref/go/go.mod
	mkdir -p build
	cd ref/go && $(GO) build -o ../../$@ .

build/ref-rust: ref/rust/src/main.rs ref/rust/Cargo.toml
	mkdir -p build
	cd ref/rust && RUSTUP_TOOLCHAIN=$(RUST_TOOLCHAIN) RUSTFLAGS="-C target-cpu=native" $(CARGO) build --release
	cp ref/rust/target/release/ref-rust-1brc $@

test: all refs
	$(SQUID) fmt --check src/ tests/
	$(SQUID) lint --deny-warnings src/ tests/
	$(SQUID) test tests/brc_test.sq
	python3 tests/verify.py

clean:
	rm -rf build ref/rust/target
