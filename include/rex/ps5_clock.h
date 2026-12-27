/**
 * @file        rex/ps5_clock.h
 *
 * @brief       CLOCK_MONOTONIC from the processor's time stamp counter: clock_gettime is a system
 *              call on the PS5, about a microsecond. The method is the PS5 port of
 *              dragonscales123/rexglue-sdk-PS5's (commit b9a5eb44).
 */

#pragma once

#include <rex/platform.h>

#if REX_PLATFORM_PS5

#include <cstdint>
#include <ctime>

#include <x86intrin.h>

extern "C" std::uint64_t sceKernelGetTscFrequency(void);

namespace rex {

inline std::uint64_t Ps5MonotonicNs() noexcept {
  struct Tsc {
    std::uint64_t base_tsc;
    std::uint64_t base_ns;
    std::uint64_t ns_per_tick_q32;  // 32.32 fixed point, 0 without a frequency
    Tsc() noexcept {
      timespec time{};
      clock_gettime(CLOCK_MONOTONIC, &time);
      base_tsc = __rdtsc();
      base_ns = std::uint64_t(time.tv_sec) * 1000000000ull + std::uint64_t(time.tv_nsec);
      const std::uint64_t frequency = sceKernelGetTscFrequency();
      ns_per_tick_q32 =
          frequency ? std::uint64_t((static_cast<unsigned __int128>(1000000000ull) << 32) / frequency)
                    : 0;
    }
  };
  static const Tsc tsc;
  if (tsc.ns_per_tick_q32 == 0) {
    timespec time{};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return std::uint64_t(time.tv_sec) * 1000000000ull + std::uint64_t(time.tv_nsec);
  }
  // Another core's counter may be a few ticks behind the one the base was read on.
  const std::uint64_t now = __rdtsc();
  const std::uint64_t delta = now > tsc.base_tsc ? now - tsc.base_tsc : 0;
  return tsc.base_ns +
         std::uint64_t((static_cast<unsigned __int128>(delta) * tsc.ns_per_tick_q32) >> 32);
}

}  // namespace rex

#endif
