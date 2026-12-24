#pragma once
/**
 * Where three threads spend each frame of a title (gpu.xenos.trace_frames): the title's main thread, its render
 * thread, and the renderer's own. A thread's frame is its time on the clock from one mark to the next. In it are
 * waits, each with a name, and the processor time outside them ("work"). The rest is "other": time off the processor
 * in a place without a name, or taken by another thread.
 *
 * The render thread's frame ends when the title has seen the vertical blank it presents at, so its own times say
 * why a frame was late. The other two threads' last finished frames stand beside it: they can be one frame off, and
 * how often their count did not go up by one is reported.
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#include <rex/frame_parts.h>

namespace rex::frame_trace {

enum Thread : std::size_t { kMain, kRender, kTranslate, kThreadCount };
inline constexpr std::array<const char*, kThreadCount> kThreadNames = {"main", "render", "translate"};

enum Wait : std::size_t {
  kBlank,     // the render thread, for the vertical blank
  kSwap,      // the render thread, for the title's swap counter
  kGpu,       // the title's D3D library, for the graphics chip
  kFrame,     // the main thread, for the render thread (its two loops)
  kJobs,      // the main thread, for a group of jobs
  kKernel,    // a title thread, for a kernel object
  kLock,      // a title thread, for a critical section
  kSleep,     // a title thread's own delay
  kIdle,      // the renderer, for commands
  kRegister,  // the renderer, for a WAIT_REG_MEM
  kFence,     // the renderer, for the graphics chip
  kAcquire,   // the renderer, for an image to present
  kSubmit,    // the renderer, in a submit
  kPresent,   // the renderer, in the present
  kWaitCount
};
inline constexpr std::array<const char*, kWaitCount> kWaitNames = {
    "blank", "swap",     "gpu",   "render thread", "jobs",   "kernel", "lock",
    "sleep", "commands", "WAIT_REG_MEM", "fence",  "acquire", "submit", "present"};

inline std::atomic<bool> g_enabled{false};
inline bool Enabled() { return g_enabled.load(std::memory_order_relaxed); }

inline std::uint64_t ThreadProcessorTime() {
#ifdef _WIN32
  return 0;
#else
  timespec time{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time);
  return static_cast<std::uint64_t>(time.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(time.tv_nsec);
#endif
}

/** One thread's frame, in nanoseconds. */
struct FrameTimes {
  std::uint64_t count = 0;  // the thread's frames so far. 0: none yet
  std::uint64_t wall = 0;
  std::uint64_t processor = 0;
  std::array<std::uint64_t, kWaitCount> waits{};
  std::uint64_t processor_in_waits = 0;  // spent checking: not work

  std::uint64_t Work() const { return processor > processor_in_waits ? processor - processor_in_waits : 0; }
  std::uint64_t Waited() const {
    std::uint64_t sum = 0;
    for (const std::uint64_t wait : waits) {
      sum += wait;
    }
    return sum;
  }
  std::uint64_t Other() const {
    const std::uint64_t known = Work() + Waited();
    return wall > known ? wall - known : 0;
  }
};

/** Filled by its own thread only. */
class Recorder {
 public:
  // Checks of one wait that follow each other this closely are one wait, with the time between them.
  static constexpr std::uint64_t kMergeGap = 50000;
  // The processor time is a system call: at most once in this time while a wait is checked again and again.
  static constexpr std::uint64_t kProcessorEvery = 50000;

  void Begin(Wait wait, std::uint64_t now, auto&& processor) {
    if (depth_++) {
      return;
    }
    // The jobs' checks have the main thread's own work between them.
    if (last_end_ && last_ == wait && wait != kJobs && now >= last_end_ && now - last_end_ < kMergeGap) {
      frame_.waits[wait] += now - last_end_;
    } else {
      span_processor_ = processor();
      span_read_ = now;
    }
    last_ = wait;
    begin_ = now;
  }
  void End(std::uint64_t now, auto&& processor) {
    if (!depth_ || --depth_) {
      return;
    }
    if (now > begin_) {
      frame_.waits[last_] += now - begin_;
    }
    last_end_ = now;
    if (now - span_read_ >= kProcessorEvery) {
      const std::uint64_t time = processor();
      frame_.processor_in_waits += time > span_processor_ ? time - span_processor_ : 0;
      span_processor_ = time;
      span_read_ = now;
    }
  }
  /** The frame since the last call. Its count is 0 for the first, which has no beginning. */
  FrameTimes EndFrame(std::uint64_t now, std::uint64_t processor) {
    FrameTimes done = frame_;
    done.count = last_frame_ ? ++count_ : 0;
    done.wall = last_frame_ && now > last_frame_ ? now - last_frame_ : 0;
    done.processor = processor > last_processor_ ? processor - last_processor_ : 0;
    last_frame_ = now;
    last_processor_ = processor;
    frame_ = {};
    last_end_ = 0;  // a wait does not go on over a frame's end
    return done;
  }

 private:
  FrameTimes frame_;
  std::uint64_t count_ = 0, last_frame_ = 0, last_processor_ = 0;
  std::uint64_t begin_ = 0, last_end_ = 0, span_processor_ = 0, span_read_ = 0;
  Wait last_ = kBlank;
  std::uint32_t depth_ = 0;
};

/** The calling thread's recorder, or none: then a wait costs one check. */
inline thread_local Recorder* t_recorder = nullptr;

class WaitScope {
 public:
  explicit WaitScope(Wait wait) : recorder_(t_recorder) {
    if (recorder_) {
      recorder_->Begin(wait, rex::frame_parts::Now(), ThreadProcessorTime);
    }
  }
  ~WaitScope() {
    if (recorder_) {
      recorder_->End(rex::frame_parts::Now(), ThreadProcessorTime);
    }
  }
  WaitScope(const WaitScope&) = delete;
  WaitScope& operator=(const WaitScope&) = delete;

 private:
  Recorder* recorder_;
};

inline std::mutex g_last_mutex;
inline std::array<FrameTimes, kThreadCount> g_last;  // under g_last_mutex

/** Ends the calling thread's frame, and names the thread at its first. */
inline FrameTimes EndFrame(Thread thread) {
  if (!Enabled()) {
    return {};
  }
  thread_local Recorder recorder;
  t_recorder = &recorder;
  const FrameTimes frame = recorder.EndFrame(rex::frame_parts::Now(), ThreadProcessorTime());
  std::lock_guard lock(g_last_mutex);
  g_last[thread] = frame;
  return frame;
}
inline std::array<FrameTimes, kThreadCount> Last() {
  std::lock_guard lock(g_last_mutex);
  return g_last;
}

/** A song's frames, by the render thread's. */
class Song {
 public:
  static constexpr std::size_t kStripBefore = 7, kStripAfter = 4;
  static constexpr std::uint64_t kStripFrom = 600;  // not the song's first seconds

  void Add(const std::array<FrameTimes, kThreadCount>& threads, std::uint64_t blanks, std::uint64_t period) {
    const FrameTimes& render = threads[kRender];
    if (!render.count || !render.wall) {
      return;
    }
    const bool late = blanks >= 2;
    Group& group = groups_[late];
    ++group.frames;
    for (std::size_t thread = 0; thread < kThreadCount; ++thread) {
      const FrameTimes& times = threads[thread];
      Sum& sum = group.threads[thread];
      sum.wall += double(times.wall);
      sum.work += double(times.Work());
      sum.other += double(times.Other());
      sum.in_waits += double(times.processor_in_waits);
      sum.longest_work = std::max(sum.longest_work, times.Work());
      for (std::size_t wait = 0; wait < kWaitCount; ++wait) {
        sum.waits[wait] += double(times.waits[wait]);
      }
      if (last_count_[thread] && times.count != last_count_[thread] + 1) {
        ++jumps_[thread];
      }
      last_count_[thread] = times.count;
    }
    // Whether the main thread finished a frame since the render thread's last one: if not, there was nothing new to draw.
    const std::uint64_t main_count = threads[kMain].count;
    const bool update = !have_main_ || main_count != last_main_;
    updates_ += have_main_ && main_count > last_main_ ? main_count - last_main_ : 0;
    have_main_ = true;
    last_main_ = main_count;
    blanks_ += blanks;
    Kind& kind = kinds_[update];
    ++kind.frames;
    kind.late += late;
    kind.work += double(render.Work());
    if (late) {
      // What the render thread did before it began to wait for the blank. Less than a blank's time and late all the
      // same: the frame did not begin at a blank, the one before ended after it.
      const std::uint64_t before = render.wall - std::min(render.wall, render.waits[kBlank]);
      before >= period ? ++late_long_ : ++late_begun_;
      std::size_t longest = kWork;
      std::uint64_t most = render.Work();
      const auto larger = [&](std::size_t cause, std::uint64_t time) {
        if (time > most) {
          most = time;
          longest = cause;
        }
      };
      for (std::size_t wait = 0; wait < kWaitCount; ++wait) {
        if (wait != kBlank) {
          larger(wait, render.waits[wait]);
        }
      }
      larger(kOther, render.Other());
      ++causes_[longest];
    }
    // The first late frame after the song's start, with its neighbours.
    ++frames_;
    if (strip_left_) {
      strip_.push_back({threads, blanks, update});
      --strip_left_;
    } else if (!strip_done_) {
      strip_.push_back({threads, blanks, update});
      if (strip_.size() > kStripBefore + 1) {
        strip_.erase(strip_.begin());
      }
      if (late && frames_ > kStripFrom) {
        strip_done_ = true;
        strip_left_ = kStripAfter;
      }
    }
  }

  std::vector<std::string> Lines(std::uint64_t period) const {
    std::vector<std::string> lines;
    char text[768];
    const auto add = [&](std::string& line, const char* format, auto... values) {
      std::snprintf(text, sizeof text, format, values...);
      line += text;
    };
    for (std::size_t late = 0; late < 2; ++late) {
      const Group& group = groups_[late];
      if (!group.frames) {
        continue;
      }
      const double to_ms = 1e-6 / double(group.frames);
      for (std::size_t thread : {kRender, kMain, kTranslate}) {
        const Sum& sum = group.threads[thread];
        std::string line;
        add(line, "%s, %s: %llu frames, mean %.2f ms: work %.2f (longest %.2f)", late ? "late" : "in time",
            kThreadNames[thread], static_cast<unsigned long long>(group.frames), sum.wall * to_ms, sum.work * to_ms,
            double(sum.longest_work) * 1e-6);
        for (std::size_t wait = 0; wait < kWaitCount; ++wait) {
          if (sum.waits[wait] * to_ms >= 0.005) {
            add(line, ", waits for %s %.2f", kWaitNames[wait], sum.waits[wait] * to_ms);
          }
        }
        add(line, ", other %.2f. Processor time while waiting %.2f", sum.other * to_ms, sum.in_waits * to_ms);
        lines.push_back(line);
      }
    }
    if (lines.empty()) {
      return lines;
    }
    std::string line;
    if (groups_[1].frames) {
      add(line, "late frames: %llu longer than %.2f ms themselves, %llu shorter but begun after a blank. The render thread's longest part:",
          static_cast<unsigned long long>(late_long_), double(period) * 1e-6,
          static_cast<unsigned long long>(late_begun_));
      for (std::size_t cause = 0; cause < causes_.size(); ++cause) {
        if (causes_[cause]) {
          add(line, " %s %llu", cause == kWork ? "work" : cause == kOther ? "other" : kWaitNames[cause],
              static_cast<unsigned long long>(causes_[cause]));
        }
      }
      lines.push_back(line);
      line.clear();
    }
    const double seconds = double(blanks_) * double(period) * 1e-9;
    add(line, "%.1f s: the render thread's frames %.1f a second, the main thread's %.1f.", seconds,
        double(frames_) / seconds, double(updates_) / seconds);
    for (const std::size_t update : {1, 0}) {
      const Kind& kind = kinds_[update];
      if (kind.frames) {
        add(line, " %s: %llu, %llu late, render work %.2f ms.", update ? "With a new one" : "Without",
            static_cast<unsigned long long>(kind.frames), static_cast<unsigned long long>(kind.late),
            kind.work * 1e-6 / double(kind.frames));
      }
    }
    lines.push_back(line);
    line.clear();
    add(line, "frame counts that did not go up by one: main %llu, render %llu, translate %llu",
        static_cast<unsigned long long>(jumps_[kMain]), static_cast<unsigned long long>(jumps_[kRender]),
        static_cast<unsigned long long>(jumps_[kTranslate]));
    lines.push_back(line);
    if (strip_done_) {
      for (const Entry& entry : strip_) {
        const FrameTimes& render = entry.threads[kRender];
        line.clear();
        add(line, "around a late frame: %llu blanks, %s, render %.2f ms = work %.2f swap %.2f gpu %.2f kernel %.2f "
            "lock %.2f blank %.2f other %.2f | main work %.2f | translate work %.2f idle %.2f fence %.2f",
            static_cast<unsigned long long>(entry.blanks), entry.update ? "new" : "nothing new", double(render.wall) * 1e-6,
            double(render.Work()) * 1e-6, double(render.waits[kSwap]) * 1e-6, double(render.waits[kGpu]) * 1e-6,
            double(render.waits[kKernel]) * 1e-6, double(render.waits[kLock]) * 1e-6,
            double(render.waits[kBlank]) * 1e-6, double(render.Other()) * 1e-6,
            double(entry.threads[kMain].Work()) * 1e-6, double(entry.threads[kTranslate].Work()) * 1e-6,
            double(entry.threads[kTranslate].waits[kIdle]) * 1e-6, double(entry.threads[kTranslate].waits[kFence]) * 1e-6);
        lines.push_back(line);
      }
    }
    return lines;
  }

 private:
  static constexpr std::size_t kWork = kWaitCount, kOther = kWaitCount + 1;
  struct Sum {
    double wall = 0.0, work = 0.0, other = 0.0, in_waits = 0.0;
    std::uint64_t longest_work = 0;
    std::array<double, kWaitCount> waits{};
  };
  struct Group {
    std::uint64_t frames = 0;
    std::array<Sum, kThreadCount> threads;
  };
  struct Kind {
    std::uint64_t frames = 0, late = 0;
    double work = 0.0;
  };
  struct Entry {
    std::array<FrameTimes, kThreadCount> threads;
    std::uint64_t blanks;
    bool update;
  };
  std::array<Group, 2> groups_;
  std::array<Kind, 2> kinds_;  // without and with a new frame of the main thread
  std::array<std::uint64_t, kWaitCount + 2> causes_{};
  std::array<std::uint64_t, kThreadCount> last_count_{}, jumps_{};
  std::uint64_t late_long_ = 0, late_begun_ = 0, frames_ = 0, blanks_ = 0, updates_ = 0, last_main_ = 0;
  std::vector<Entry> strip_;
  std::size_t strip_left_ = 0;
  bool strip_done_ = false, have_main_ = false;
};

}  // namespace rex::frame_trace
