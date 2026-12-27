/**
 * @file        rex/translate_trace.h
 *
 * @brief       What the renderer's thread does in the frames that take it too long, beside the others:
 *              each moment of the thread counts for one step only (a step inside another stops the
 *              outer one's clock), with the frame's draws and data. Off unless
 *              gpu.xenos.trace_translate is on.
 */

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <rex/frame_parts.h>

namespace rex::translate_trace {

enum Step : std::size_t {
  kPackets,     // the title's commands read, registers written: all that no other step has
  kDraw,        // a draw's checks, shaders, barriers and the draw itself
  kPrimitives,  // submission begun, indices read or converted
  kTextures,    // textures looked up and loaded
  kTargets,     // render targets looked up and transferred
  kPipeline,    // the pipeline looked up or compiled
  kState,       // viewport, blending, system constants
  kBindings,    // shader constants and descriptor sets
  kVertices,    // vertex memory checked
  kUpload,      // changed guest memory: barriers, buffers, the copy commands
  kUploadCopy,  // ... its bytes copied to the upload buffer
  kUploadMark,  // ... its pages marked, hot pages' shadows taken
  kUploadWatch,  // ... its pages protected again: a console call for each run of pages
  kResolve,     // render targets copied to textures
  kSwap,        // the frame handed to the presenter
  kRecord,      // command buffers recorded
  kSubmit,      // vkQueueSubmit
  kPresent,     // vkQueuePresentKHR
  kReport,      // these lines written: not work
  kWait,        // waits for the title or the graphics chip: not work
  kStepCount,
};
inline constexpr std::array<const char*, kStepCount> kStepNames = {
    "packets", "draw",    "primitives", "textures", "targets", "pipeline", "state",  "bindings", "vertices",
    "upload",  "upload-copy", "upload-mark", "upload-watch", "resolve", "swap",       "record",   "submit",  "present",  "report", "wait"};

enum Count : std::size_t {
  kDraws,
  kIndices,
  kPipelineChanges,
  kResolves,
  kSubmits,
  kUploadBytes,
  kUploads,        // calls, each with its barrier
  kUploadHot,      // hot pages among them: whole pages, for a change anywhere in them
  kUploadWatches,  // runs of pages protected again
  kVertexRanges,   // vertex ranges asked for
  kCompares,       // lines of hot pages compared with their shadow
  kCountCount
};
inline constexpr std::array<const char*, kCountCount> kCountNames = {"draws",    "indices", "pipeline changes",
                                                                     "resolves", "submits", "uploaded bytes",
                                                                     "uploads", "hot pages uploaded", "watches",
                                                                     "vertex ranges", "lines compared"};

/** Set before the renderer's first frame. */
inline std::atomic<bool> g_enabled{false};
/** Longer than this is too long: one vertical blank. The title sets it. */
inline std::atomic<std::uint64_t> g_budget_ns{16'666'667};

struct Frame {
  std::array<std::uint64_t, kStepCount> ns{};
  std::array<std::uint64_t, kCountCount> counts{};

  std::uint64_t Work() const {
    std::uint64_t work = 0;
    for (std::size_t i = 0; i < kStepCount; ++i) {
      work += i == kWait || i == kReport ? 0 : ns[i];
    }
    return work;
  }
};

/** One thread's steps. Only that thread uses it. */
class Recorder {
 public:
  /** Begins `step` and returns the one it stops. */
  Step Switch(Step step, std::uint64_t now) {
    if (last_ != 0 && now > last_) {
      frame_.ns[step_] += now - last_;
    }
    last_ = std::max(last_, now);
    const Step before = step_;
    step_ = step;
    return before;
  }
  void Add(Count count, std::uint64_t amount) { frame_.counts[count] += amount; }
  /** The frame since the last call. The step goes on. The first call's frame has no beginning: false. */
  bool EndFrame(std::uint64_t now, Frame& frame) {
    Switch(step_, now);
    frame = frame_;
    frame_ = {};
    const bool whole = begun_;
    begun_ = true;
    return whole;
  }

 private:
  Frame frame_;
  Step step_ = kPackets;
  std::uint64_t last_ = 0;
  bool begun_ = false;
};

/** Frames over the budget beside the others. */
class Summary {
 public:
  /** A frame longer than this loads or compiles: only counted. */
  static constexpr std::uint64_t kOutlier = 100'000'000;

  void Add(const Frame& frame, std::uint64_t budget) {
    const std::uint64_t work = frame.Work();
    ++frames_;
    if (work > kOutlier) {
      ++outliers_;
      return;
    }
    Group& group = groups_[work > budget];
    ++group.frames;
    group.work += work;
    for (std::size_t i = 0; i < kStepCount; ++i) {
      group.sum.ns[i] += frame.ns[i];
    }
    for (std::size_t i = 0; i < kCountCount; ++i) {
      group.sum.counts[i] += frame.counts[i];
    }
    if (work > longest_work_) {
      longest_work_ = work;
      longest_ = frame;
    }
  }

  std::uint64_t frames() const { return frames_; }

  std::vector<std::string> Lines(std::uint64_t budget) const {
    std::vector<std::string> lines;
    char text[160];
    std::snprintf(text, sizeof(text), "%llu frames, %llu over %.2f ms, %llu over 100 ms (in no line)",
                  Number(frames_), Number(groups_[1].frames), double(budget) / 1e6, Number(outliers_));
    lines.emplace_back(text);
    for (const bool slow : {false, true}) {
      const Group& group = groups_[slow];
      if (group.frames != 0) {
        lines.push_back(Line(slow ? "too long" : "in time", group.sum, group.work, group.frames));
      }
    }
    if (longest_work_ != 0) {
      lines.push_back(Line("the longest", longest_, longest_work_, 1));
    }
    return lines;
  }

 private:
  struct Group {
    Frame sum;
    std::uint64_t work = 0, frames = 0;
  };

  static unsigned long long Number(std::uint64_t value) { return value; }

  /** Means a frame, the steps from the longest. */
  static std::string Line(const char* name, const Frame& sum, std::uint64_t work, std::uint64_t frames) {
    char text[96];
    std::snprintf(text, sizeof(text), "%s: work %.2f ms:", name, double(work) / double(frames) / 1e6);
    std::string line = text;
    std::array<std::size_t, kStepCount> order;
    for (std::size_t i = 0; i < kStepCount; ++i) {
      order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return sum.ns[a] > sum.ns[b]; });
    for (const std::size_t i : order) {
      const double ms = double(sum.ns[i]) / double(frames) / 1e6;
      if (i != kWait && ms >= 0.005) {
        std::snprintf(text, sizeof(text), " %s %.2f", kStepNames[i], ms);
        line += text;
      }
    }
    std::snprintf(text, sizeof(text), ". Waits %.2f.", double(sum.ns[kWait]) / double(frames) / 1e6);
    line += text;
    for (std::size_t i = 0; i < kCountCount; ++i) {
      std::snprintf(text, sizeof(text), "%s %.0f %s", i ? "," : "", double(sum.counts[i]) / double(frames),
                    kCountNames[i]);
      line += text;
    }
    return line;
  }

  std::array<Group, 2> groups_;
  Frame longest_;
  std::uint64_t longest_work_ = 0, frames_ = 0, outliers_ = 0;
};

/** The calling thread's, null for every thread but the renderer's, and while the trace is off. */
inline thread_local Recorder* t_recorder = nullptr;

/** A step until the end of the block, then the one before again. */
class StepScope {
 public:
  explicit StepScope(Step step) : recorder_(t_recorder) {
    if (recorder_) {
      before_ = recorder_->Switch(step, frame_parts::Now());
    }
  }
  ~StepScope() {
    if (recorder_) {
      recorder_->Switch(before_, frame_parts::Now());
    }
  }
  /** Another step from here, in the same block. */
  void Next(Step step) {
    if (recorder_) {
      recorder_->Switch(step, frame_parts::Now());
    }
  }
  StepScope(const StepScope&) = delete;
  StepScope& operator=(const StepScope&) = delete;

 private:
  Recorder* recorder_;
  Step before_ = kPackets;
};

inline void Add(Count count, std::uint64_t amount) {
  if (t_recorder) {
    t_recorder->Add(count, amount);
  }
}

/** The end of a frame of the renderer's thread. True each `frames` frames, with `lines` to print. */
inline bool EndFrame(std::uint64_t frames, std::vector<std::string>& lines) {
  if (!g_enabled.load(std::memory_order_relaxed)) {
    return false;
  }
  static Recorder recorder;
  static Summary summary;
  t_recorder = &recorder;
  Frame frame;
  const std::uint64_t budget = g_budget_ns.load(std::memory_order_relaxed);
  if (!recorder.EndFrame(frame_parts::Now(), frame)) {
    return false;
  }
  summary.Add(frame, budget);
  if (summary.frames() < frames) {
    return false;
  }
  lines = summary.Lines(budget);
  summary = {};
  return true;
}

}  // namespace rex::translate_trace
