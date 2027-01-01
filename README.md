# lob-engine

![ci](https://github.com/kramarker/lob-engine/actions/workflows/ci.yml/badge.svg)

A limit order book matching engine in C++ — ingests buy/sell orders, matches them
against a price-time-priority book, and emits fills. The matching core, not a UI or
a trading strategy. Designed for throughput and latency work; baseline throughput benchmarks
and latency percentiles are in place, with cache-level optimization next.

## Quick start

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DLOB_BUILD_BENCHMARKS=OFF
cmake --build build -j
ctest --test-dir build --output-on-failure      # 40 unit tests + 1 CLI session test

# Order-entry gateway: text commands in, fills/acks/rejects out
build/lob_gateway < examples/session.txt
```

Needs CMake ≥ 3.20 and a C++20 compiler (GCC or Clang). GoogleTest is downloaded automatically. Benchmarks are below.

## Problem

What does it take to *match* orders correctly and fast, the way an exchange or a
market maker's internal book does it? This repo builds that core correctness-first,
then will measure and optimize it.

## What's implemented now

A correctness-first, single-threaded matching core with unit-test coverage
(26 engine tests, all passing):

- **Integer-tick pricing** — prices are `std::int64_t` ticks, never floating point.
- **Limit orders** — `submit` crosses against the opposite side and rests any
  remainder.
- **Buy- and sell-side matching** with price improvement going to the aggressing taker
  (execution happens at the resting maker's price).
- **Partial fills** — both an incoming order partly filling a resting order, and an
  incoming order sweeping multiple resting orders and resting its leftover.
- **Price-time priority** — best price first (across levels) and FIFO within a price
  level, with the within-level invariant checked by assertion on insertion.
- **Cancellation** — `cancel(id)` removes a resting order, backed by an
  `id -> location` index. In this map-of-deques layout the lookup is O(1) but the
  removal within a level is a linear scan; the flat implementation (later) makes it
  O(1).
- **Order types and time-in-force** — market orders (cross at any price, never rest),
  and limit orders with GTC (rest remainder), IOC (discard remainder), or FOK
  (all-or-nothing, rejected atomically if not fully fillable).

### Order-entry gateway (`lob_gateway`)

A command-line front end that puts the core behind a validated interface with
persistence. Details are in [docs/GATEWAY.md](docs/GATEWAY.md).

- **Text protocol** — `NEW <id> <BUY|SELL> <LIMIT|MARKET> <GTC|IOC|FOK> <price> <qty>`,
  `CANCEL <id>`, `BOOK`. Responses: `FILL`, `ACK ... RESTING|FILLED|EXPIRED|KILLED`,
  `CANCELED`, and `REJECT <id> <REASON>` with 11 specific reasons.
- **Validation the core doesn't do** — rejects reused order IDs (which would otherwise
  corrupt the core's cancel index, see Known limitations), zero quantities, non-positive
  limit prices, `MARKET GTC`, and malformed numbers.
- **Write-ahead journal and replay** — each accepted command is appended and flushed
  before its response is produced. On restart, `--journal FILE` replays the file through
  the same code path. Matching is deterministic, so the book comes back identical,
  including time priority. A torn last line from a crash is detected and trimmed.
- **Tests** — 14 gateway tests (parsing, acks per time-in-force, rejects, journal
  contents, replay equivalence, torn-tail recovery, corrupt-journal failure), plus a
  ctest run that compares the CLI's output for `examples/session.txt` with a checked-in
  transcript.

Not yet implemented (deliberately, in later stages): the cache-optimized flat-array
book, an arena/object-pool allocator, concurrency, and stop/iceberg order types.
(Baseline benchmarks exist — see Results below.)

## Architecture

- Core book as two sorted maps (bids descending, asks ascending), each price level a
  FIFO `std::deque` of resting orders. **This baseline `std::map` version is what
  exists today.** A custom flat-array / intrusive-linked-list version comes later,
  once profiling shows why the map version is slow (cache misses from pointer
  chasing — that's the lesson).
- Single-threaded core first (correctness); a lock-free SPSC queue on the ingestion
  path comes later.

## Known hard problems to document

- Fixed-point (integer tick) price representation vs. `double` comparison bugs. *(done)*
- Object pool / arena allocator vs. naive `new Order()` per order. *(later)*
- Correct nanosecond-scale benchmarking (warm-up, avoiding dead-code elision, percentiles). *(throughput and TSC-based latency percentiles done for the baseline)*

## Stack

C++20 · CMake · GoogleTest · Google Benchmark · ASan/UBSan (in CI) · (later: `perf`)

## Build & test

GoogleTest is fetched automatically via CMake `FetchContent`.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Toolchain: CMake ≥ 3.20 · a C++20 compiler · `clang-format` for style. Build with
`-DLOB_ENABLE_SANITIZERS=ON` for ASan/UBSan during development.

## Benchmarks

Microbenchmarks live under `benchmarks/` and use Google Benchmark (fetched via
CMake `FetchContent`). They must be built in **Release** (optimized, `NDEBUG`, so
the price-time-priority assertion is compiled out) to be meaningful:

```bash
cmake -S . -B cmake-build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build cmake-build-release --target lob_benchmarks -j
./cmake-build-release/lob_benchmarks                          # all cases
./cmake-build-release/lob_benchmarks --benchmark_filter=BM_MixedWorkload
```

Each case builds a fresh book per iteration (setup excluded from timing via
`PauseTiming`) and reports throughput in orders processed per second.

A separate harness, `lob_latency`, reports **per-operation latency percentiles**
rather than throughput. It also must be built in Release:

```bash
cmake --build cmake-build-release --target lob_latency -j
./cmake-build-release/lob_latency            # defaults: depth=100000 samples=100000
./cmake-build-release/lob_latency 200000 200000
```

The operations take tens of nanoseconds — finer than `steady_clock` resolves — so
the harness times each one with the x86 TSC (`rdtsc`/`rdtscp`, `lfence`-serialized),
calibrated to nanoseconds against `steady_clock` at startup. It is x86-64 specific
and GCC/Clang only. The rdtsc pair's own cost is measured and printed as a "timer
overhead" row; operation rows are reported gross (timer cost included).

## Results — baseline (`std::map` book)

**Benchmark numbers depend heavily on the OS and toolchain.** The tables below were measured under Linux on my
Dell Inspiron 16 Plus laptop. See [Reproducing the numbers](#reproducing-the-numbers) for a Windows re-run on the
same laptop, and for a CI job anyone can run.

These are **baseline** numbers for the correctness-first `std::map`-of-levels
implementation, recorded to anchor later optimization work — *not* a tuned result.
Single-threaded, g++ 16.1.0, `-O3 -DNDEBUG`, batch sizes of 1,000 and 10,000
orders. Throughput in millions of orders/sec; expect a few % run-to-run variance.

| Benchmark | Path exercised | 1k orders | 10k orders |
|-----------|----------------|-----------|------------|
| `BM_RestingInsert`     | rest a non-crossing order            | 29.8 M/s | 73.1 M/s |
| `BM_CrossingFullMatch` | cross, one fill, pop maker           | 34.3 M/s | 35.4 M/s |
| `BM_PartialFills`      | partial fill, maker decremented in place | 33.9 M/s | 34.3 M/s |
| `BM_MixedWorkload`     | random side/price/size over a multi-level book | 23.8 M/s | 18.3 M/s |

### Latency percentiles (`lob_latency`)

Per-operation latency for the `std::map` book, measured with the TSC harness
described above. Single-threaded, g++ 16.1.0, `-O3 -DNDEBUG`, 100,000 resting
orders and 100,000 timed operations per scenario, under Linux on the Dell Inspiron 16 Plus (TSC at 3.19 GHz).
Figures in nanoseconds per operation.

| Operation | p50 | p90 | p99 | p99.9 | Notes |
|-----------|-----|-----|-----|-------|-------|
| timer overhead | 10 | 10 | 11 | 12 | rdtsc pair cost; subtract to read the rows below |
| resting insert | 36 | 46 | 78 | ~600 | level lookup + FIFO append |
| crossing match | 45 | 53 | 106 | ~240 | cross detect, one fill, pop maker |
| cancel | 159 | 213 | 310 | ~1200 | index lookup + in-level scan; the map layout's weak spot |

p50–p99 are stable to a few ns run-to-run; p99.9 and max swing with OS scheduling
(a single preempted sample shows up as a multi-microsecond max) and should be read
as order-of-magnitude tail indicators, not precise figures. Cancellation is the
slowest path — the linear in-level scan and the map/deque pointer chasing are
exactly what the cache-optimized book (still to come) is meant to remove. A
before/after against that implementation is the next benchmarking milestone.

### Reproducing the numbers

A December 2026 re-run on the **same laptop** (Dell Inspiron 16 Plus 7640, Intel Core Ultra 7 155H), but under
Windows 11 with MinGW-w64 GCC 16.2 (`-O3 -DNDEBUG`), gave much lower absolute figures. The relative costs were the
same, and cancel was still the slowest path:

| | Table above (Linux, glibc) | Same laptop, Windows/MinGW (wall-clock) |
|---|---|---|
| `BM_RestingInsert` 10k | 73.1 M/s | ~5.4 M/s |
| `BM_CrossingFullMatch` 10k | 35.4 M/s | ~6.6 M/s |
| `BM_MixedWorkload` 10k | 18.3 M/s | ~3.2 M/s |
| cancel p50 (gross) | 159 ns | 822 ns |

The hardware is identical, so the gap comes from the software environment:
- This book allocates a node per order and per level (`std::map`, `std::deque`), so allocator speed dominates. The
  MinGW/Windows heap is much slower for this small-allocation pattern than glibc's malloc.
- Laptop power management and background load.
- Google Benchmark's CPU-time counter is coarse on Windows.

This is itself an argument for the planned arena allocator and flat layout. To get comparable numbers on
Linux, run the **bench** workflow (Actions → bench → Run workflow). It builds in Release on a GitHub-hosted
runner and writes the CPU model, compiler, throughput and latency tables to the job summary. Shared runners
are noisy, so treat those results as a reproducibility check, not a headline.

## Known limitations

- **The core does not reject duplicate order IDs.** If an order is submitted with the ID of an order that is still resting, both rest, but the
  index keeps only the first. The second order then can't be cancelled, and `resting_order_count()` under-counts.
  The fix is to validate at `submit` (reject or replace) and report the outcome to the caller. The gateway rejects
  reused IDs before they reach the core, but the core itself is still unprotected.
- The core also accepts zero-quantity orders, which do nothing. Code that calls `OrderBook` directly must validate
  its input, as the gateway does.
- The gateway reads stdin, with no network transport. A TCP front end would reuse `Gateway::handle` unchanged.
- The journal is flushed to the OS (`fflush`) on each write, so it survives a process crash, but there is no `fsync`, so it
  can lose recent writes on power loss. It also grows without bound: there are no snapshots or compaction yet.
- No market-data output. Single-threaded.
- Benchmarks are microbenchmarks of the matching core, not end-to-end latency.

## Development and attribution

I designed and wrote the matching engine, its tests and the benchmark harnesses. The December 2026 order-entry
gateway (`protocol.*`, `gateway.*`, `tools/lob_gateway.cpp`, `tests/test_gateway.cpp`, `docs/GATEWAY.md`) and the
benchmark-reproduction notes were developed with AI assistance (Claude Code). I manually reviewed, tested and
verified them.

*Note: Commit dates reflect an approximate development timeline reconstructed after migrating from a previous account.*

*Note: Commit dates reflect an approximate development timeline reconstructed after migrating from a previous account.*
