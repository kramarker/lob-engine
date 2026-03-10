#pragma once

#include <cstdint>

namespace lob {

// Core trading value types.
//
// Price is an integer number of ticks, never a floating-point value: matching
// requires exact equality and ordering comparisons, and `double` prices produce
// subtle comparison/rounding bugs. Callers convert real prices to ticks at the
// boundary (e.g. $100.25 with a $0.01 tick -> 10025).
