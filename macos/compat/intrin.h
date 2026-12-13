#pragma once

// Clang provides __cpuidex and _xgetbv in separate headers.
#include <cpuid.h>
#include <immintrin.h>
#define __popcnt __builtin_popcount
