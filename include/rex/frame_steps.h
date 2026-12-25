/**
 * @file        rex/frame_steps.h
 *
 * @brief       Which steps of a frame cost the graphics chip its time: the draws by pixel shader and
 *              target, the copies and the loads between them. One frame in kSampleEvery is timed. The
 *              title starts and ends a song and prints the sums.
 */

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace rex::frame_steps {

/** Odd: the title can draw its scene in two halves, one a frame, and an even step would always meet the same half. */
inline constexpr std::uint64_t kSampleEvery = 61;
/** With gpu.xenos.trace_swap. */
inline constexpr std::uint64_t kTracedSampleEvery = 61;
inline constexpr std::uint64_t SampleEvery(bool traced) { return traced ? kTracedSampleEvery : kSampleEvery; }

enum class Kind : std::uint8_t { kOther, kDraw, kResolve, kTransfer, kTextureLoad, kUpload, kFinish,
  // Only with gpu.xenos.trace_swap.
  kSwapTransition, kGamma, kFxaa, kFallbackDraw, kSwapTail };
/** The swap's own passes, which without the trace fall into the label before them (or into kFinish). */
inline constexpr bool IsSwapKind(Kind kind) { return kind >= Kind::kSwapTransition; }
inline constexpr std::size_t kKindCount = static_cast<std::size_t>(Kind::kSwapTail) + 1;

inline const char* KindName(Kind kind) {
  switch (kind) {
    case Kind::kDraw: return "draw";
    case Kind::kResolve: return "resolve";
    case Kind::kTransfer: return "target transfer";
    case Kind::kTextureLoad: return "texture load";
    case Kind::kUpload: return "upload";
    case Kind::kFinish: return "finish";
    case Kind::kSwapTransition: return "swap transition";
    case Kind::kGamma: return "gamma";
    case Kind::kFxaa: return "fxaa";
    case Kind::kFallbackDraw: return "fallback draw";
    case Kind::kSwapTail: return "swap tail";
    default: return "other";
  }
}

struct Key {
  Kind kind = Kind::kOther;
  std::uint64_t pixel_shader = 0;  // 0: none (depth alone)
  std::uint16_t width = 0, height = 0;
  std::uint8_t samples = 1;
  std::uint8_t textures = 0;
  bool blended = false;
  bool depth_write = false;
  auto operator<=>(const Key&) const = default;
};

/** A texture's load or a resolve, by the memory it reads or writes: in the draws' fields, so that a key stays small.
 *  `copy`: the load's copy into the image, not its conversion. `scaled`: drawn by the host at its own size. */
inline Key MemoryKey(Kind kind, std::uint32_t address, std::uint32_t format, std::uint32_t width, std::uint32_t height,
                     bool copy, bool scaled) {
  return {.kind = kind,
          .pixel_shader = std::uint64_t(address) << 32 | format,
          .width = static_cast<std::uint16_t>(width),
          .height = static_cast<std::uint16_t>(height),
          .blended = copy,
          .depth_write = scaled};
}

/** The loads of the big textures that the game draws itself and that can be loaded in parts, of every frame of a song. */
struct PartLoads {
  std::atomic<std::uint64_t> whole{0}, part{0}, none{0}, tiles{0}, tiles_of_whole{0};
  // Loads of drawn textures that wrote into the image themselves, and those that needed a copy.
  std::atomic<std::uint64_t> direct{0}, copied{0};
  void Count(std::uint32_t loaded, std::uint32_t all) {
    (loaded >= all ? whole : loaded ? part : none).fetch_add(1, std::memory_order_relaxed);
    tiles.fetch_add(loaded, std::memory_order_relaxed);
    tiles_of_whole.fetch_add(all, std::memory_order_relaxed);
  }
  void Clear() { whole = part = none = tiles = tiles_of_whole = direct = copied = 0; }
  std::string Line() const {
    const std::uint64_t all = tiles_of_whole.load();
    if (!all && !direct.load() && !copied.load()) {
      return {};
    }
    char text[280];
    std::snprintf(text, sizeof text, "the big pictures the game draws: %llu loads whole, %llu in part, %llu left out, %.1f %% of their tiles loaded; "
                  "%llu loads of drawn pictures without a copy, %llu with one",
                  static_cast<unsigned long long>(whole.load()), static_cast<unsigned long long>(part.load()),
                  static_cast<unsigned long long>(none.load()), 100.0 * static_cast<double>(tiles.load()) / static_cast<double>(all ? all : 1),
                  static_cast<unsigned long long>(direct.load()), static_cast<unsigned long long>(copied.load()));
    return text;
  }
};
inline PartLoads g_part_loads;

/** The resolves and the big loads of two sampled frames of a song in their order, with the draws between them: which
 *  write makes which load necessary. One frame of each half of the scene. */
class OrderTrace {
 public:
  static constexpr int kFirstFrame = 16, kFrames = 2;
  static constexpr std::size_t kMostEvents = 120;  // a frame

  void Start() {
    std::lock_guard lock(mutex_);
    frame_ = 0, events_ = 0, draws_ = 0;
    lines_.clear();
    on_ = false;
  }
  void BeginSampledFrame() {
    std::lock_guard lock(mutex_);
    ++frame_;
    events_ = 0, draws_ = 0;
    on_ = frame_ >= kFirstFrame && frame_ < kFirstFrame + kFrames;
  }
  bool on() const { return on_.load(std::memory_order_relaxed); }
  void Draw() { ++draws_; }
  void Add(const char* text) {
    std::lock_guard lock(mutex_);
    if (++events_ > kMostEvents) {
      return;
    }
    char line[256];
    std::snprintf(line, sizeof line, "order %d.%zu, after %u draws: %s", frame_ - kFirstFrame + 1, events_, draws_.exchange(0), text);
    lines_.push_back(line);
  }
  std::vector<std::string> Lines() const {
    std::lock_guard lock(mutex_);
    return lines_;
  }

 private:
  mutable std::mutex mutex_;
  std::atomic<bool> on_{false};
  std::atomic<std::uint32_t> draws_{0};
  int frame_ = 0;
  std::size_t events_ = 0;
  std::vector<std::string> lines_;
};
inline OrderTrace g_order;

/** What follows a timestamp, up to the next one. */
struct Mark {
  Key key;
  std::uint32_t draws = 0;
  std::uint64_t vertices = 0;
};

/** One submission of a sampled frame, read back later (gpu.xenos.trace_swap). */
struct TracedSubmission {
  std::uint64_t frame = 0;  // the renderer's own frame number: its parity does not name the title's half of a scene
  bool starts_frame = false;
  bool ends_frame = false;
  bool read_failed = false;
  std::uint32_t dropped = 0;  // marks without a query left for them
  std::uint64_t begin = 0, end = 0;  // the whole submission, less what ran of the one before it. 0: not known
  std::vector<Mark> marks;
  std::vector<std::uint64_t> ticks;  // one more than the marks, or none
};

/** A sampled frame's times in ms. The old grouping is made again from the same intervals. */
struct TracedFrame {
  std::uint64_t frame = 0, first_tick = 0, last_tick = 0;
  std::uint32_t marks = 0;
  double total = 0.0;     // the submissions' whole spans
  double unmarked = 0.0;  // of it, outside all marks
  double old_sum = 0.0, split_sum = 0.0;
  double old_load = 0.0;
  double swap_in_load = 0.0;  // the swap's time that the old grouping gives to the texture loads
  std::array<double, kKindCount> kinds{};
  bool swap_labelled = false;  // a label stood before the swap's passes
  Kind before_swap = Kind::kOther;
};

class Steps {
 public:
  void Start() {
    std::lock_guard lock(mutex_);
    sums_.clear();
    g_part_loads.Clear();
    g_order.Start();
    frames_ = 0;
    traced_ = false;
    pending_.clear();
    frames_traced_.clear();
    counts_ = {};
  }
  /** A frame that was due and not sampled, as the last one was not read yet. */
  void CountSkipped() {
    std::lock_guard lock(mutex_);
    traced_ = true;
    ++counts_.skipped;
  }
  /** The submissions of a sampled frame, in order. The frame counts once, at its last, and only when whole. */
  void AddTraced(TracedSubmission submission, double period_ns) {
    std::lock_guard lock(mutex_);
    traced_ = true;
    if (submission.starts_frame) {
      if (!pending_.empty()) {
        ++counts_.partial;
      }
      pending_.clear();
    } else if (pending_.empty() || pending_.back().frame != submission.frame) {
      // Its first submissions belong to the song before.
      if (submission.ends_frame) {
        ++counts_.partial;
      }
      pending_.clear();
      return;
    }
    const bool ends = submission.ends_frame;
    pending_.push_back(std::move(submission));
    if (ends) {
      FinishTraced(period_ns);
      pending_.clear();
    }
  }
  struct Counts {
    std::uint32_t skipped = 0, partial = 0, read_failed = 0, dropped_marks = 0, dropped = 0, no_span = 0, bad_ticks = 0,
                  no_period = 0;
  };
  Counts counts() const {
    std::lock_guard lock(mutex_);
    return counts_;
  }
  std::vector<TracedFrame> traced_frames() const {
    std::lock_guard lock(mutex_);
    return frames_traced_;
  }
  /** `ticks` has one more entry than `marks`: a mark's time ends at the next timestamp. */
  void Add(const std::vector<Mark>& marks, const std::vector<std::uint64_t>& ticks, double period_ns) {
    std::lock_guard lock(mutex_);
    for (std::size_t i = 0; i < marks.size() && i + 1 < ticks.size(); ++i) {
      Sum& sum = sums_[marks[i].key];
      sum.ns += ticks[i + 1] > ticks[i] ? static_cast<double>(ticks[i + 1] - ticks[i]) * period_ns : 0.0;
      sum.draws += marks[i].draws;
      sum.vertices += marks[i].vertices;
    }
  }
  void EndFrame() {
    std::lock_guard lock(mutex_);
    ++frames_;
  }
  /** One line for the whole, then the `count` longest steps. Empty without a frame. */
  std::vector<std::string> Lines(std::size_t count) const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> lines;
    if (!frames_) {
      AppendTrace(lines);
      return lines;
    }
    std::vector<std::pair<Key, Sum>> order(sums_.begin(), sums_.end());
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.second.ns > b.second.ns; });
    double total = 0.0;
    std::map<Kind, double> kinds;
    for (const auto& [key, sum] : order) {
      total += sum.ns;
      kinds[key.kind] += sum.ns;
    }
    const double frames = static_cast<double>(frames_);
    char text[256];
    std::snprintf(text, sizeof text, "%llu frames timed, %.2f ms a frame in %zu steps:",
                  static_cast<unsigned long long>(frames_), total / frames / 1e6, order.size());
    std::string line = text;
    for (const auto& [kind, ns] : kinds) {
      std::snprintf(text, sizeof text, " %s %.2f", KindName(kind), ns / frames / 1e6);
      line += text;
    }
    lines.push_back(line);
    if (std::string loads = g_part_loads.Line(); !loads.empty()) {
      lines.push_back(std::move(loads));
    }
    for (std::string& event : g_order.Lines()) {
      lines.push_back(std::move(event));
    }
    for (std::size_t i = 0; i < order.size() && i < count; ++i) {
      const auto& [key, sum] = order[i];
      std::snprintf(text, sizeof text, "%zu. %.2f ms (%.0f %%) %s", i + 1, sum.ns / frames / 1e6,
                    total > 0.0 ? sum.ns * 100.0 / total : 0.0, KindName(key.kind));
      line = text;
      if (key.kind == Kind::kDraw) {
        std::snprintf(text, sizeof text, " %016llX, %u textures, %ux%u %ux, %s%s, %.1f draws, %.0f vertices",
                      static_cast<unsigned long long>(key.pixel_shader), key.textures, key.width, key.height,
                      key.samples, key.blended ? "blended" : "solid", key.depth_write ? ", writes depth" : "",
                      static_cast<double>(sum.draws) / frames, static_cast<double>(sum.vertices) / frames);
        line += text;
      } else if (key.pixel_shader && (key.kind == Kind::kTextureLoad || key.kind == Kind::kResolve)) {
        std::snprintf(text, sizeof text, "%s %08X, format %u, %ux%u%s, %.1f a frame", key.blended ? " copy" : "",
                      static_cast<unsigned>(key.pixel_shader >> 32),
                      static_cast<unsigned>(key.pixel_shader & 0xFFFFFFFFu), key.width, key.height,
                      key.depth_write ? ", drawn by the game" : "", static_cast<double>(sum.draws) / frames);
        line += text;
      }
      lines.push_back(line);
    }
    AppendTrace(lines);
    return lines;
  }

 private:
  void FinishTraced(double period_ns) {
    bool good = period_ns > 0.0;
    counts_.no_period += good ? 0 : 1;
    std::uint32_t dropped = 0;
    bool failed = false, no_span = false, bad = false;
    for (const TracedSubmission& submission : pending_) {
      dropped += submission.dropped;
      failed |= submission.read_failed || (!submission.marks.empty() && submission.ticks.size() != submission.marks.size() + 1);
      no_span |= !submission.end;
      bad |= submission.end < submission.begin || !std::is_sorted(submission.ticks.begin(), submission.ticks.end());
    }
    counts_.read_failed += failed ? 1 : 0;
    counts_.dropped_marks += dropped;
    counts_.dropped += dropped ? 1 : 0;
    counts_.no_span += no_span ? 1 : 0;
    counts_.bad_ticks += bad ? 1 : 0;
    if (!good || failed || dropped || no_span || bad) {
      return;
    }
    const double to_ms = period_ns / 1e6;
    TracedFrame frame;
    frame.frame = pending_.front().frame;
    frame.first_tick = pending_.front().begin;
    frame.last_tick = pending_.back().end;
    for (const TracedSubmission& submission : pending_) {
      const double span = static_cast<double>(submission.end - submission.begin) * to_ms;
      frame.total += span;
      frame.unmarked += span;
      frame.marks += static_cast<std::uint32_t>(submission.marks.size());
      // What the old marks give each interval to: the label before the swap, or kFinish from the fallback's draw on.
      const Key* label = nullptr;
      const Key finish{.kind = Kind::kFinish};
      for (std::size_t i = 0; i < submission.marks.size(); ++i) {
        const Mark& mark = submission.marks[i];
        const std::uint64_t ticks = submission.ticks[i + 1] - submission.ticks[i];
        const double ms = static_cast<double>(ticks) * to_ms;
        frame.kinds[static_cast<std::size_t>(mark.key.kind)] += ms;
        frame.split_sum += ms;
        frame.unmarked -= ms;
        if (!IsSwapKind(mark.key.kind)) {
          label = &mark.key;
        } else {
          if (mark.key.kind == Kind::kSwapTransition && !frame.swap_labelled) {
            frame.swap_labelled = label != nullptr;
            frame.before_swap = label ? label->kind : Kind::kOther;
          }
          if (mark.key.kind == Kind::kFallbackDraw) {
            label = &finish;
          }
        }
        frame.old_sum += ms;
        if (!label) {
          continue;  // no timestamp stood here before
        }
        if (label->kind == Kind::kTextureLoad) {
          frame.old_load += ms;
          frame.swap_in_load += IsSwapKind(mark.key.kind) ? ms : 0.0;
        }
        Sum& sum = sums_[*label];
        sum.ns += static_cast<double>(ticks) * period_ns;
        sum.draws += mark.draws;
        sum.vertices += mark.vertices;
      }
    }
    ++frames_;
    frames_traced_.push_back(frame);
  }

  void AppendTrace(std::vector<std::string>& lines) const {
    if (!traced_) {
      return;
    }
    char text[512];
    std::size_t odd = 0;
    double difference = 0.0;
    std::map<std::string, int> before;
    for (const TracedFrame& frame : frames_traced_) {
      odd += frame.frame & 1;
      if (frame.split_sum > 0.0) {
        difference = std::max(difference, std::abs(frame.old_sum - frame.split_sum) / frame.split_sum * 100.0);
      }
      ++before[frame.swap_labelled ? KindName(frame.before_swap) : "none"];
    }
    std::snprintf(text, sizeof text,
                  "swap trace, one frame in %llu: %zu valid (%zu even, %zu odd). Not used: %u read failed, %u with %u "
                  "marks lost, %u no span, %u bad ticks, %u no tick length, %u partial. %u skipped",
                  static_cast<unsigned long long>(kTracedSampleEvery), frames_traced_.size(),
                  frames_traced_.size() - odd, odd, counts_.read_failed, counts_.dropped, counts_.dropped_marks,
                  counts_.no_span, counts_.bad_ticks, counts_.no_period, counts_.partial, counts_.skipped);
    lines.emplace_back(text);
    if (frames_traced_.empty()) {
      return;
    }
    std::string line = "swap trace, the label before the swap:";
    for (const auto& [name, count] : before) {
      std::snprintf(text, sizeof text, " %s %d", name.c_str(), count);
      line += text;
    }
    std::snprintf(text, sizeof text, ". Old and split sums differ by %.3f %% at most", difference);
    lines.push_back(line + text);
    for (std::uint64_t parity = 0; parity < 2; ++parity) {
      TracedFrame sum;
      double count = 0.0;
      for (const TracedFrame& frame : frames_traced_) {
        if ((frame.frame & 1) != parity) {
          continue;
        }
        count += 1.0;
        sum.total += frame.total;
        sum.unmarked += frame.unmarked;
        sum.old_load += frame.old_load;
        sum.swap_in_load += frame.swap_in_load;
        for (std::size_t kind = 0; kind < kKindCount; ++kind) {
          sum.kinds[kind] += frame.kinds[kind];
        }
      }
      if (count == 0.0) {
        continue;
      }
      const auto mean = [&](Kind kind) { return sum.kinds[static_cast<std::size_t>(kind)] / count; };
      std::snprintf(text, sizeof text,
                    "swap trace, %s: %.0f frames, total %.3f ms, texture load old %.3f corrected %.3f (swap in it %.3f), "
                    "gamma %.3f, fxaa %.3f, fallback draw %.3f, transitions %.3f, tail %.3f, unmarked %.3f",
                    parity ? "odd" : "even", count, sum.total / count, sum.old_load / count, mean(Kind::kTextureLoad),
                    sum.swap_in_load / count, mean(Kind::kGamma), mean(Kind::kFxaa), mean(Kind::kFallbackDraw),
                    mean(Kind::kSwapTransition), mean(Kind::kSwapTail), sum.unmarked / count);
      lines.emplace_back(text);
    }
    // The longest frames, each with what is needed to find it again.
    std::vector<TracedFrame> longest = frames_traced_;
    std::stable_sort(longest.begin(), longest.end(),
                     [](const TracedFrame& a, const TracedFrame& b) { return a.total > b.total; });
    for (std::size_t i = 0; i < longest.size() && i < 3; ++i) {
      const TracedFrame& frame = longest[i];
      std::snprintf(text, sizeof text,
                    "swap trace, long frame %llu: ticks %llu to %llu, %u marks, %.3f ms, texture load old %.3f corrected "
                    "%.3f, before the swap: %s",
                    static_cast<unsigned long long>(frame.frame), static_cast<unsigned long long>(frame.first_tick),
                    static_cast<unsigned long long>(frame.last_tick), frame.marks, frame.total, frame.old_load,
                    frame.kinds[static_cast<std::size_t>(Kind::kTextureLoad)],
                    frame.swap_labelled ? KindName(frame.before_swap) : "none");
      lines.emplace_back(text);
    }
  }

  struct Sum {
    double ns = 0.0;
    std::uint64_t draws = 0;
    std::uint64_t vertices = 0;
  };
  mutable std::mutex mutex_;
  std::map<Key, Sum> sums_;
  std::uint64_t frames_ = 0;
  bool traced_ = false;
  std::vector<TracedSubmission> pending_;
  std::vector<TracedFrame> frames_traced_;
  Counts counts_;
};

inline Steps g_steps;
/** The title sets it while a song plays. */
inline std::atomic<bool> g_active{false};
/** No play right now (a pause, or the time after the music): a frame is not sampled then. */
inline std::atomic<bool> g_paused{false};

}  // namespace rex::frame_steps
