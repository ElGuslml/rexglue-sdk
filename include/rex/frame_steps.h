/**
 * @file        rex/frame_steps.h
 *
 * @brief       Which steps of a frame cost the graphics chip its time: the draws by pixel shader and
 *              target, the copies and the loads between them. One frame in kSampleEvery is timed. The
 *              title starts and ends a song and prints the sums.
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace rex::frame_steps {

inline constexpr std::uint64_t kSampleEvery = 60;

enum class Kind : std::uint8_t { kOther, kDraw, kResolve, kTransfer, kTextureLoad, kUpload, kFinish };
inline const char* KindName(Kind kind) {
  switch (kind) {
    case Kind::kDraw: return "draw";
    case Kind::kResolve: return "resolve";
    case Kind::kTransfer: return "target transfer";
    case Kind::kTextureLoad: return "texture load";
    case Kind::kUpload: return "upload";
    case Kind::kFinish: return "finish";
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

/** What follows a timestamp, up to the next one. */
struct Mark {
  Key key;
  std::uint32_t draws = 0;
  std::uint64_t vertices = 0;
};

class Steps {
 public:
  void Start() {
    std::lock_guard lock(mutex_);
    sums_.clear();
    frames_ = 0;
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
      }
      lines.push_back(line);
    }
    return lines;
  }

 private:
  struct Sum {
    double ns = 0.0;
    std::uint64_t draws = 0;
    std::uint64_t vertices = 0;
  };
  mutable std::mutex mutex_;
  std::map<Key, Sum> sums_;
  std::uint64_t frames_ = 0;
};

inline Steps g_steps;
/** The title sets it while a song plays. */
inline std::atomic<bool> g_active{false};

}  // namespace rex::frame_steps
