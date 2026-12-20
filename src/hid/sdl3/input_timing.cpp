/**
 * @file        hid/sdl3/input_timing.cpp
 * @brief       A controller's timing while hid.sdl.poll_rate_hz reads it on a thread of its own: logging only.
 */

#include "hid/sdl3/input_timing.h"

#include <algorithm>
#include <bit>
#include <format>
#include <string>

#include <rex/logging/log_category.h>

namespace rex::hid::sdl3 {

namespace {

double Ms(u64 ns) {
  return double(ns) / 1e6;
}

/** The value under which `share` of a histogram's counts lie, in ns: bin * bin_ns, its upper edge. */
template <size_t N>
u64 Percentile(const std::array<u32, N>& bins, u64 count, double share, u64 bin_ns) {
  if (count == 0) {
    return 0;
  }
  const u64 wanted = std::max<u64>(1, u64(double(count) * share + 0.5));
  u64 seen = 0;
  for (size_t i = 0; i < N; ++i) {
    seen += bins[i];
    if (seen >= wanted) {
      return (i + 1) * bin_ns;
    }
  }
  return N * bin_ns;
}

}  // namespace

void InputTiming::Report(u64 time_ns) {
  if (time_ns == last_report_ns_) {
    return;  // another change of the same report
  }
  if (last_report_ns_ != 0 && time_ns > last_report_ns_) {
    const u64 gap = time_ns - last_report_ns_;
    if (gap < kGapBins * kGapBinNs) {
      ++gaps_[gap / kGapBinNs];
      ++gap_count_;
      gap_min_ns_ = std::min(gap_min_ns_, gap);
    }
  }
  last_report_ns_ = time_ns;
}

void InputTiming::OnButton(u64 time_ns, u32 button, bool down) {
  if (button >= last_edge_ns_.size()) {
    return;
  }
  Report(time_ns);
  const u32 bit = 1u << button;
  const bool was_down = (last_edge_down_ & bit) != 0;
  if (last_edge_ns_[button] != 0 && was_down != down && time_ns >= last_edge_ns_[button] &&
      time_ns - last_edge_ns_[button] < kBounceNs) {
    ++bounces_;
    bounce_min_ns_ = std::min(bounce_min_ns_, time_ns - last_edge_ns_[button]);
  }
  last_edge_ns_[button] = time_ns;
  last_edge_down_ = down ? (last_edge_down_ | bit) : (last_edge_down_ & ~bit);
  if (down) {
    ++presses_;
  }
  if (pending_.size() < 256) {
    pending_.push_back({time_ns, button, down});
  }
}

void InputTiming::OnAxis(u64 time_ns) {
  Report(time_ns);
}

void InputTiming::OnRead(u64 now_ns, u64 held) {
  if (window_start_ns_ == 0) {
    Reset(now_ns);
  }
  ++reads_;
  if (last_read_ns_ != 0 && now_ns > last_read_ns_) {
    read_gap_max_ns_ = std::max(read_gap_max_ns_, now_ns - last_read_ns_);
  }
  if (pending_.size() >= 2) {
    ++busy_reads_;
  }
  u64 pressed = 0, released = 0;
  for (const Edge& edge : pending_) {
    const u64 bit = u64{1} << edge.button;
    if (edge.down) {
      pressed |= bit;
      const u64 wait = now_ns > edge.time_ns ? now_ns - edge.time_ns : 0;
      ++waits_[std::min<u64>(wait / kWaitBinNs, kWaitBins - 1)];
      ++wait_count_;
      wait_sum_ns_ += wait;
      wait_max_ns_ = std::max(wait_max_ns_, wait);
    } else {
      released |= bit;
    }
  }
  // Pressed and let go since the last read: never seen held. Let go and pressed again: the release
  // never seen (for a strum, the second strum lost).
  lost_presses_ += std::popcount(pressed & ~held_at_read_ & ~held);
  lost_releases_ += std::popcount(released & held_at_read_ & held);
  pending_.clear();
  held_at_read_ = held;
  last_read_ns_ = now_ns;
  if (now_ns - window_start_ns_ >= kWindowNs) {
    if (presses_ != 0 || gap_count_ != 0) {
      Log(now_ns);
    }
    Reset(now_ns);
  }
}

void InputTiming::Log(u64 now_ns) {
  const double seconds = double(now_ns - window_start_ns_) / 1e9;
  const std::string reports =
      gap_count_ == 0
          ? std::string("no report gap under 20 ms (move the whammy bar to measure its rate)")
          : std::format("a report every {:.2f} ms at the shortest, median {:.2f} ({} gaps under 20 ms)",
                        Ms(gap_min_ns_), Ms(Percentile(gaps_, gap_count_, 0.5, kGapBinNs)), gap_count_);
  const std::string waits =
      wait_count_ == 0
          ? std::string("no press")
          : std::format("{} presses waited for the title's read {:.1f} ms on average, 99 % within {:.1f}, the "
                        "longest {:.1f}",
                        wait_count_, Ms(wait_sum_ns_) / double(wait_count_),
                        Ms(Percentile(waits_, wait_count_, 0.99, kWaitBinNs)), Ms(wait_max_ns_));
  REXHID_INFO(
      "[input timing] \"{}\" over {:.0f} s: {}; read by the title {} times ({:.0f} a second, the longest gap "
      "{:.1f} ms); {}; {} pressed and let go between two reads (never seen), {} let go and pressed again "
      "between two reads (the release never seen), {} reads with 2 or more changes; {} bounces (a change undone "
      "within 5 ms{})",
      name_, seconds, reports, reads_, double(reads_) / seconds, Ms(read_gap_max_ns_), waits, lost_presses_,
      lost_releases_, busy_reads_, bounces_,
      bounces_ != 0 ? std::format(", the shortest {:.2f} ms", Ms(bounce_min_ns_)) : std::string());
}

void InputTiming::Reset(u64 now_ns) {
  window_start_ns_ = now_ns;
  gaps_ = {};
  gap_count_ = 0;
  gap_min_ns_ = ~0ull;
  waits_ = {};
  wait_count_ = 0;
  wait_sum_ns_ = 0;
  wait_max_ns_ = 0;
  reads_ = 0;
  read_gap_max_ns_ = 0;
  presses_ = 0;
  lost_presses_ = 0;
  lost_releases_ = 0;
  busy_reads_ = 0;
  bounces_ = 0;
  bounce_min_ns_ = ~0ull;
}

}  // namespace rex::hid::sdl3
