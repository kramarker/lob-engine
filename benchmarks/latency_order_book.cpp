// Per-operation latency harness for the order book.
//
// Google Benchmark (see bench_order_book.cpp) reports throughput and aggregate
// timing across repetitions, which answers "how many orders per second" but not
// "what does the tail look like". Matching engines are judged on tail latency,
// so this harness times individual operations, collects the full distribution,
// and reports p50/p90/p99/p99.9/max.
//
// Methodology notes (the measurement is as much the point as the result):
//   - The operations here take tens of nanoseconds. std::chrono::steady_clock on
//     this platform ticks at ~100 ns, too coarse to resolve them, so timing uses
//     the x86 TSC (rdtsc/rdtscp) with lfence serialization to stop the CPU from
//     reordering the counter reads around the work. The TSC is calibrated to
//     nanoseconds once at startup against steady_clock; modern x86 TSCs run at a
//     constant rate independent of frequency scaling, which is what makes that
//     calibration valid.
//   - The rdtsc pair has its own cost; it is measured as an empty timed region
//     ("timer overhead") and printed, so operation rows can be read net of it.
//     Rows are reported gross (timer cost included) and not auto-corrected.
//   - A warm-up phase runs before recording so caches, allocator free lists, and
//     branch predictors are in steady state.
//   - do_not_optimize keeps the optimizer from eliding work whose result is
//     otherwise unused.
//
// This harness is x86-64 specific (it uses rdtsc) and built only with GCC/Clang.

#include <x86intrin.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#include "lob/order_book.hpp"

namespace {

using lob::Order;
using lob::OrderBook;
using lob::OrderId;
using lob::Price;
using lob::Side;

using Clock = std::chrono::steady_clock;

// Force the compiler to treat `value` as observed, defeating dead-code
// elimination of work whose result we otherwise discard. GCC/Clang idiom.
template <class T>
inline void do_not_optimize(const T& value) {
  __asm__ volatile("" : : "r,m"(value) : "memory");
}

// Serialized TSC reads. lfence keeps the counter read from being hoisted past
// or sunk below the timed region; rdtscp on the closing read waits for prior
// instructions to retire. This is the standard Intel cycle-counting pattern.
inline std::uint64_t tsc_begin() {
  _mm_lfence();
  const std::uint64_t t = __rdtsc();
  _mm_lfence();
  return t;
}

inline std::uint64_t tsc_end() {
  unsigned aux = 0;
  const std::uint64_t t = __rdtscp(&aux);
  _mm_lfence();
  return t;
}

// Nanoseconds per TSC cycle, measured against steady_clock over a fixed wall
// interval. Called once; the result converts cycle deltas to nanoseconds.
double calibrate_ns_per_cycle() {
  using namespace std::chrono_literals;
  const auto wall_start = Clock::now();
  const std::uint64_t tsc_start = tsc_begin();
  while (Clock::now() - wall_start < 100ms) {
    // Busy-wait so the TSC and the wall clock cover the same interval.
  }
  const std::uint64_t tsc_stop = tsc_end();
  const auto wall_stop = Clock::now();

  const double ns = static_cast<double>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(wall_stop - wall_start).count());
