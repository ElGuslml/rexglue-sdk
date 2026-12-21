/**
 * @file        hid/sdl3/input_timing.h
 * @brief       A controller's timing while hid.sdl.poll_rate_hz reads it on a thread of its own: logging only.
 */

#pragma once

#include <array>
#include <string>
#include <utility>
#include <vector>

#include <rex/types.h>

namespace rex::hid::sdl3 {

/**
 * What a title loses by reading a controller only when it asks (once a frame), measured while the
 * poll thread reads it a thousand times a second and stamps each change with the time it was read:
 * how often the controller reports (the gaps between the polls that found a new report, under
 * 20 ms: a whammy bar moving shows a report in each), how long a press waited for the title's next
 * read, the presses the title never saw held (pressed and let go between two of its reads) and the
 * releases it never saw (let go and pressed again between two reads: a strum lost), the changes
 * undone within 5, 10 and 20 ms (a switch's bounce lasts one report: 4 ms on a wired Xbox 360
 * guitar, 8 on a wireless one), by button, and what hid.sdl.debounce_ms and min_press_ms held back.
 * A log line every 30 s of use. Called with the driver's lock held.
 */
class InputTiming {
 public:
  /** A button of the controller changed (an SDL_GamepadButton), at the poll's time. */
  void OnButton(u64 time_ns, u32 button, bool down);
  /** An axis of the controller moved, at the poll's time. */
  void OnAxis(u64 time_ns);
  /** The controller's name, for the log. */
  void SetName(std::string name) { name_ = std::move(name); }
  /** The title read the controller: `held` its SDL_GamepadButton bits now. */
  void OnRead(u64 now_ns, u64 held);
  /** A reported change that waits: a bounce (debounce) or a release before the shortest press. */
  void OnHeldBack(u32 button, bool bounce);

 private:
  struct Edge {
    u64 time_ns;
    u32 button;
    bool down;
  };
  static constexpr u64 kWindowNs = 30'000'000'000ull;
  static constexpr u64 kGapBinNs = 250'000;     // report gaps in 0.25 ms steps
  static constexpr size_t kGapBins = 80;        // to 20 ms
  static constexpr u64 kWaitBinNs = 500'000;    // a press's wait for the title's read in 0.5 ms steps
  static constexpr size_t kWaitBins = 100;      // to 50 ms (the last bin: longer)
  static constexpr std::array<u64, 3> kUndoneNs = {5'000'000, 10'000'000, 20'000'000};
  static constexpr size_t kButtons = 32;

  void Report(u64 time_ns);
  void Log(u64 now_ns);
  void Reset(u64 now_ns);

  std::string name_;
  u64 window_start_ns_ = 0;
  u64 last_report_ns_ = 0;
  u64 last_read_ns_ = 0;
  u64 held_at_read_ = 0;
  std::array<u64, kButtons> last_edge_ns_{};
  u32 last_edge_down_ = 0;  // bit per button: its last change was a press
  std::vector<Edge> pending_;

  // This window's counts.
  std::array<u32, kGapBins> gaps_{};
  u64 gap_count_ = 0;
  u64 gap_min_ns_ = ~0ull;
  std::array<u32, kWaitBins> waits_{};
  u64 wait_count_ = 0;
  u64 wait_sum_ns_ = 0;
  u64 wait_max_ns_ = 0;
  u64 reads_ = 0;
  u64 read_gap_max_ns_ = 0;
  u64 presses_ = 0;
  u64 lost_presses_ = 0;
  u64 lost_releases_ = 0;
  u64 busy_reads_ = 0;  // reads that found 2 or more changes since the last one
  std::array<u64, 3> undone_{};             // changes undone within 5, 10, 20 ms
  std::array<u32, kButtons> undone_by_{};   // within 20 ms, by button
  u64 undone_min_ns_ = ~0ull;
  std::array<u32, kButtons> debounced_by_{};  // changes held back as bounces, by button
  u64 debounced_ = 0;
  u64 held_presses_ = 0;  // presses held to hid.sdl.min_press_ms
};

}  // namespace rex::hid::sdl3
