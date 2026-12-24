/**
 * @file        rex/frame_parts.h
 *
 * @brief       How long each part of a frame works: the title's main thread, its render thread, the
 *              renderer (which translates the title's commands) and the graphics chip. Tells the
 *              frames that came late from the others. The title prints the sums.
 */

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#include <rex/platform.h>
#if REX_PLATFORM_PS5
#include <rex/ps5_clock.h>
#endif

namespace rex::frame_parts {

enum Part : std::size_t { kMain, kRender, kTranslate, kGraphics, kPartCount };
inline constexpr std::array<const char*, kPartCount> kPartNames = {"main", "render", "translate", "graphics"};

/** Off: nothing is timed. */
inline std::atomic<bool> g_enabled{false};
inline bool Enabled() { return g_enabled.load(std::memory_order_relaxed); }

inline std::uint64_t Now() {
#if REX_PLATFORM_PS5
  return Ps5MonotonicNs();
#else
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
#endif
}

/** The last finished frame of each part, in nanoseconds of work. */
inline std::array<std::atomic<std::uint64_t>, kPartCount> g_last{};
inline void Publish(Part part, std::uint64_t ns) { g_last[part].store(ns, std::memory_order_relaxed); }

/** One thread's time between its frames less its waits. Only that thread uses it. */
class WorkClock {
 public:
  void AddWait(std::uint64_t ns) { waited_ += ns; }
  /** The work since the last call, 0 for the first. */
  std::uint64_t EndFrame(std::uint64_t now) {
    const std::uint64_t length = last_ != 0 && now > last_ ? now - last_ : 0;
    const std::uint64_t work = length > waited_ ? length - waited_ : 0;
    last_ = now;
    waited_ = 0;
    return work;
  }

 private:
  std::uint64_t last_ = 0;
  std::uint64_t waited_ = 0;
};

/** A wait of the thread that owns the clock. Not nested. */
class WaitScope {
 public:
  explicit WaitScope(WorkClock& clock) : clock_(Enabled() ? &clock : nullptr), start_(clock_ ? Now() : 0) {}
  ~WaitScope() {
    if (clock_) {
      clock_->AddWait(Now() - start_);
    }
  }
  WaitScope(const WaitScope&) = delete;
  WaitScope& operator=(const WaitScope&) = delete;

 private:
  WorkClock* clock_;
  std::uint64_t start_;
};

/** The renderer's thread, and whether the calling thread is it (a window's own paints can come from another). */
inline WorkClock g_translate_clock;
inline thread_local bool t_translates = false;

/** A wait that counts only on the renderer's thread. */
class TranslateWaitScope {
 public:
  TranslateWaitScope() : start_(t_translates && Enabled() ? Now() : 0) {}
  ~TranslateWaitScope() {
    if (start_) {
      g_translate_clock.AddWait(Now() - start_);
    }
  }
  TranslateWaitScope(const TranslateWaitScope&) = delete;
  TranslateWaitScope& operator=(const TranslateWaitScope&) = delete;

 private:
  std::uint64_t start_;
};

/**
 * The graphics chip's time by frame, from two timestamps a submission. The submissions run one after
 * another, but the first timestamp can be taken while the one before still draws: that time counts once.
 * The length of a tick is measured against the processor's clock.
 */
class GraphicsClock {
 public:
  /** Submissions in order. Returns true when `frame_ns` holds a finished frame's time. */
  bool Add(std::uint64_t frame, std::uint64_t begin, std::uint64_t end, std::uint64_t now, std::uint64_t& frame_ns) {
    if (end < begin || end < last_end_) {
      // The counter went back: start again.
      *this = GraphicsClock();
      return false;
    }
    if (first_now_ == 0) {
      first_now_ = now;
      first_tick_ = end;
    }
    bool finished = false;
    if (frame != frame_) {
      const double period = Period(now, end);
      finished = frame_ != 0 && period > 0.0;
      if (finished) {
        frame_ns = static_cast<std::uint64_t>(static_cast<double>(ticks_) * period);
      }
      frame_ = frame;
      ticks_ = 0;
    }
    ticks_ += end - std::max(begin, std::min(last_end_, end));
    last_end_ = end;
    return finished;
  }
  /** Nanoseconds a tick, 0 until two seconds have passed. */
  double period() const { return period_; }

 private:
  double Period(std::uint64_t now, std::uint64_t tick) {
    if (now - first_now_ >= 2000000000ull && tick > first_tick_) {
      period_ = static_cast<double>(now - first_now_) / static_cast<double>(tick - first_tick_);
    }
    return period_;
  }

  std::uint64_t first_now_ = 0;
  std::uint64_t first_tick_ = 0;
  std::uint64_t last_end_ = 0;
  std::uint64_t frame_ = 0;
  std::uint64_t ticks_ = 0;
  double period_ = 0.0;
};

/**
 * The sums of a song. The parts work on different frames at the same time, so a part's time for a frame
 * is its longest within a frame before to two after: a late frame's cause is in there, and the frames in
 * time are counted the same way.
 */
class Song {
 public:
  using Times = std::array<std::uint64_t, kPartCount>;

  void Add(const Times& times, bool late, std::uint64_t limit_ns) {
    ring_[count_ % kWindow] = {times, late};
    ++count_;
    if (count_ < kWindow) {
      return;
    }
    // The frame two back.
    Times longest{};
    for (const Frame& frame : ring_) {
      for (std::size_t part = 0; part < kPartCount; ++part) {
        longest[part] = std::max(longest[part], frame.times[part]);
      }
    }
    Group& group = groups_[ring_[(count_ - 3) % kWindow].late ? 1 : 0];
    ++group.frames;
    bool alone = false;
    for (std::size_t part = 0; part < kPartCount; ++part) {
      group.ns[part] += longest[part];
      group.longest[part] = std::max(group.longest[part], longest[part]);
      if (longest[part] > limit_ns) {
        ++group.over[part];
        alone = true;
      }
    }
    if (!alone) {
      ++group.none_over;
    }
  }

  std::string Text(bool late) const {
    const Group& group = groups_[late ? 1 : 0];
    char piece[96];
    std::snprintf(piece, sizeof piece, "%llu frames", static_cast<unsigned long long>(group.frames));
    std::string text = piece;
    for (std::size_t part = 0; group.frames && part < kPartCount; ++part) {
      std::snprintf(piece, sizeof piece, ", %s %.1f ms (longest %.1f, too long in %llu)", kPartNames[part],
                    static_cast<double>(group.ns[part]) / static_cast<double>(group.frames) / 1e6,
                    static_cast<double>(group.longest[part]) / 1e6, static_cast<unsigned long long>(group.over[part]));
      text += piece;
    }
    if (group.frames) {
      std::snprintf(piece, sizeof piece, ", no part alone too long in %llu",
                    static_cast<unsigned long long>(group.none_over));
      text += piece;
    }
    return text;
  }

  std::uint64_t frames(bool late) const { return groups_[late ? 1 : 0].frames; }
  std::uint64_t over(bool late, Part part) const { return groups_[late ? 1 : 0].over[part]; }
  std::uint64_t none_over(bool late) const { return groups_[late ? 1 : 0].none_over; }
  double average_ms(bool late, Part part) const {
    const Group& group = groups_[late ? 1 : 0];
    return group.frames ? static_cast<double>(group.ns[part]) / static_cast<double>(group.frames) / 1e6 : 0.0;
  }

 private:
  static constexpr std::uint64_t kWindow = 4;
  struct Frame {
    Times times{};
    bool late = false;
  };
  struct Group {
    std::uint64_t frames = 0;
    std::uint64_t none_over = 0;
    Times ns{};
    Times longest{};
    Times over{};
  };
  std::array<Frame, kWindow> ring_{};
  std::uint64_t count_ = 0;
  std::array<Group, 2> groups_{};
};

}  // namespace rex::frame_parts
