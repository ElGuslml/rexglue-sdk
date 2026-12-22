/**
 * @file        apu/audio_health.h
 * @brief       What the sound does, for the log (apu.health_log)
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <chrono>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <rex/apu/audio_driver.h>

namespace rex::apu {

/**
 * Short cuts in a stream of blocks of 256 samples, seen from their loudness alone. A hole is up to
 * 40 blocks of digital silence with 4 loud blocks before and after it; a dip is one block that is
 * not silent but 20 dB under the loud ones on both sides. A pause, a quiet passage and the end of a
 * sound are neither.
 */
class CutDetector {
 public:
  struct Cut {
    enum class Kind { kHole, kDip } kind;
    u32 blocks = 1;        /**< A hole's length. */
    bool for_want = false; /**< Some block of the hole was silent for want of a frame. */
    f32 db = 0.0f;         /**< A dip's level against its neighbours. */
  };

  /**
   * @param peak, rms The block's loudness.
   * @param had_frame False for a block that is silent because no frame was there to play.
   * @return How many cuts this block completes (at most 2), in cuts.
   */
  u32 Add(f32 peak, f32 rms, bool had_frame, std::array<Cut, 2>& cuts);

 private:
  f32 last_rms_ = 0.0f;
  f32 before_last_rms_ = 0.0f;
  bool last_silent_ = true;
  u32 loud_run_ = 0;
  u32 silence_ = 0;
  u32 loud_before_ = 0;
  bool for_want_ = false;
  u32 pending_ = 0;
  u32 loud_after_ = 0;
  bool pending_for_want_ = false;
};

/**
 * Where a cut in the sound a player hears comes from, told apart by where it shows: in the title's
 * own mix with a frame there (the title gave silence, or the same block again), in it for want of a
 * frame (the title came late), only in what the device was given (the output's side), or in neither
 * (after this process: the driver, the cable, the speakers). Fed by the audio threads, which only
 * count; the lines are made and logged on another thread (Take).
 */
class AudioHealth {
 public:
  using Clock = std::chrono::steady_clock;

  /**
   * A period of the title's streams mixed, before the volume.
   *
   * @param planar kAudioFrameSamples samples.
   * @param had_frame False when a stream that is submitting had no frame for it.
   * @param owed The frames of silence keep_time has not made up yet.
   */
  void Mixed(std::span<const f32> planar, bool had_frame, u32 owed = 0);
  /** Samples given to the device, interleaved. */
  void Given(std::span<const f32> samples, u32 channels, Clock::time_point now);
  /** A stream's frame came, with this many of its frames still waiting. */
  void Submitted(u32 queued, Clock::time_point now);

  /** The lines to log now: the cuts since the last call and, every 30 s with sound, a count. */
  std::vector<std::string> Take(Clock::time_point now);

 private:
  enum class What {
    kMixHole,
    kMixWant,
    kMixDip,
    kRepeat,
    kOutHole,
    kOutDip,
    kLateTitle,
    kLateDevice
  };
  struct Event {
    What what;
    f64 value;
  };
  struct Counts {
    std::array<u32, 8> of{};
    u32 loud = 0;
    /** Every period, and those with no frame: a mix slower than its sound leaves no hole apart. */
    u32 periods = 0;
    u32 empty = 0;
    u32 most_owed = 0;
    f64 longest_call_ms = 0.0;
    f64 longest_submit_ms = 0.0;
    u32 least_queued = ~0u;
  };

  void Note(What what, f64 value);
  void NoteCuts(CutDetector& detector, f32 peak, f32 rms, bool had_frame, bool output);

  std::mutex mutex_;
  std::vector<Event> events_;
  Counts counts_;
  std::array<u64, 8> total_{};
  u32 logged_ = 0;
  Clock::time_point window_{};

  CutDetector mix_;
  CutDetector out_;
  std::array<std::array<f32, kAudioFrameSamples>, 2> before_{};
  u32 before_slot_ = 0;
  f32 block_peak_ = 0.0f;
  f64 block_sum_ = 0.0;
  u32 block_samples_ = 0;
  Clock::time_point last_call_{};
  Clock::time_point last_submit_{};
};

}  // namespace rex::apu
