/**
 * @file        gpu/xenos/display_refreshes.h
 * @brief       Counting a display's refreshes, and how many of them each frame stayed on it
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root).
 */

#pragma once

#include <array>
#include <cstddef>

#include <rex/types.h>

namespace rex::gpu {

/** Turns the times at which a wait for a vertical blank returned into a count without gaps. */
class RefreshCounter {
 public:
  /** Most refreshes one wait counts: after a longer pause (the console asleep) none are owed. */
  static constexpr u64 kMost = 8;

  /**
   * @param now_ns When the wait returned.
   * @param period_ns The refresh period, above 0.
   * @return The refreshes since the last call: a late thread missed some, and they are counted by
   *         the time, so that a guest's blank stays on the same half of a 120 Hz display. 0 when
   *         the wait returned too soon to be a new one.
   */
  u64 Count(i64 now_ns, i64 period_ns) {
    if (last_ns_ == 0) {
      last_ns_ = now_ns;
      return 1;
    }
    const i64 since = now_ns - last_ns_;
    if (since < period_ns / 2) {
      return 0;
    }
    last_ns_ = now_ns;
    const u64 count = static_cast<u64>((since + period_ns / 2) / period_ns);
    return count > kMost ? 1 : count;
  }

  void Restart() { last_ns_ = 0; }

 private:
  i64 last_ns_ = 0;
};

/** How many refreshes each frame stayed on the display. */
class FramesShown {
 public:
  /** Frames by the refreshes they stayed for: [1] to [3], [4] four or more. [0] is not used. */
  using Counts = std::array<u64, 5>;

  /**
   * @param frame The number of the frame on the display now, counting up by one a frame.
   * @param refreshes The refreshes since the last call.
   */
  void Add(i64 frame, u64 refreshes) {
    if (frame == frame_) {
      held_ += refreshes;
      return;
    }
    if (frame_ != 0 && held_ != 0) {
      ++counts_[held_ < 4 ? static_cast<size_t>(held_) : 4];
      if (frame > frame_ + 1) {
        unseen_ += static_cast<u64>(frame - frame_ - 1);
      }
    }
    frame_ = frame;
    held_ = refreshes;
  }

  const Counts& counts() const { return counts_; }
  /** Frames that no look at the display found on it. */
  u64 unseen() const { return unseen_; }
  u64 total() const { return counts_[1] + counts_[2] + counts_[3] + counts_[4]; }

  void ClearCounts() {
    counts_ = {};
    unseen_ = 0;
  }

 private:
  Counts counts_{};
  u64 unseen_ = 0;
  i64 frame_ = 0;
  u64 held_ = 0;
};

/**
 * Returns how many of the display's refreshes make one of the guest's vertical blanks, 0 when they
 * do not fit within 2 %.
 */
inline u32 RefreshDivisor(i64 period_ns, f64 guest_hz) {
  if (period_ns <= 0 || guest_hz <= 0.0) {
    return 0;
  }
  const f64 ratio = 1e9 / static_cast<f64>(period_ns) / guest_hz;
  const u32 whole = static_cast<u32>(ratio + 0.5);
  if (whole == 0) {
    return 0;
  }
  const f64 off = ratio / whole - 1.0;
  return off < 0.02 && off > -0.02 ? whole : 0;
}

}  // namespace rex::gpu
