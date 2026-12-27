/**
 * @file        rex/ps5_profile.h
 *
 * @brief       Where a frame's time goes on the PS5: waits and work of the renderer, processor time
 *              by thread. The title prints and clears the sums (nothing is printed here).
 */

#pragma once

#include <rex/platform.h>

#if REX_PLATFORM_PS5

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <pthread.h>
#include <pthread_np.h>

#include <rex/ps5_clock.h>

namespace rex::ps5_profile {

enum Section : int {
  kFenceWait,  // the renderer waits for the graphics chip
  kIdle,       // the renderer waits for the game's commands
  kRegWait,    // the renderer waits for a value the game writes
  kSubmit,     // command buffers recorded and submitted
  kSwap,       // a frame handed to the presenter (its submission included)
  kDraw,       // draws translated
  kPipeline,   // pipelines compiled
  kAcquire,    // a swapchain image waited for
  kPresent,    // a present
  kProtect,    // mprotect calls, of every thread
  kUpload,     // changed guest memory copied for the graphics chip
  kSectionCount,
};

inline constexpr std::array<const char*, kSectionCount> kSectionNames = {
    "gpu_wait", "idle", "reg_wait", "submit", "swap", "draw", "pipeline", "acquire", "present", "protect", "upload"};

inline std::uint64_t Now() { return Ps5MonotonicNs(); }

struct Sum {
  std::atomic<std::uint64_t> ns{0};
  std::atomic<std::uint64_t> count{0};
};
inline std::array<Sum, kSectionCount> g_sums;

class Scope {
 public:
  explicit Scope(Section section) : section_(section), start_(Now()) {}
  ~Scope() {
    g_sums[section_].ns.fetch_add(Now() - start_, std::memory_order_relaxed);
    g_sums[section_].count.fetch_add(1, std::memory_order_relaxed);
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  Section section_;
  std::uint64_t start_;
};

// The time between the title's frames, by length: up to 9, 13, 18, 26, 51 ms, and longer.
inline constexpr std::array<std::uint64_t, 5> kFrameLimitsUs = {9000, 13000, 18000, 26000, 51000};
inline std::array<std::atomic<std::uint32_t>, kFrameLimitsUs.size() + 1> g_frames;
inline std::atomic<std::uint64_t> g_longest_frame_ns{0};

// Pipelines compiled after the stored ones, so during play: each is a possible stutter when the renderer waits for it.
inline std::atomic<bool> g_storage_loaded{false};
inline std::atomic<pthread_t> g_renderer_thread{};
inline std::atomic<std::uint32_t> g_new_pipelines{0};
inline std::atomic<std::uint32_t> g_new_pipelines_waited{0};         // on the renderer's thread
inline std::atomic<std::uint64_t> g_longest_new_pipeline_ns{0};
inline std::atomic<std::uint64_t> g_longest_waited_pipeline_ns{0};

inline void KeepLongest(std::atomic<std::uint64_t>& longest, std::uint64_t ns) {
  std::uint64_t old = longest.load(std::memory_order_relaxed);
  while (old < ns && !longest.compare_exchange_weak(old, ns, std::memory_order_relaxed)) {
  }
}

class NewPipelineScope {
 public:
  NewPipelineScope() : start_(Now()) {}
  ~NewPipelineScope() {
    if (!g_storage_loaded.load(std::memory_order_relaxed)) {
      return;
    }
    const std::uint64_t ns = Now() - start_;
    g_new_pipelines.fetch_add(1, std::memory_order_relaxed);
    KeepLongest(g_longest_new_pipeline_ns, ns);
    if (pthread_equal(pthread_self(), g_renderer_thread.load(std::memory_order_relaxed))) {
      g_new_pipelines_waited.fetch_add(1, std::memory_order_relaxed);
      KeepLongest(g_longest_waited_pipeline_ns, ns);
    }
  }
  NewPipelineScope(const NewPipelineScope&) = delete;
  NewPipelineScope& operator=(const NewPipelineScope&) = delete;

 private:
  std::uint64_t start_;
};

// One thread calls it: the renderer's.
inline void MarkFrame() {
  static std::uint64_t last = 0;
  const std::uint64_t now = Now();
  if (last != 0) {
    const std::uint64_t length = now - last;
    std::size_t bucket = 0;
    while (bucket < kFrameLimitsUs.size() && length > kFrameLimitsUs[bucket] * 1000) {
      ++bucket;
    }
    g_frames[bucket].fetch_add(1, std::memory_order_relaxed);
    if (length > g_longest_frame_ns.load(std::memory_order_relaxed)) {
      g_longest_frame_ns.store(length, std::memory_order_relaxed);
    }
  }
  last = now;
}

struct ThreadEntry {
  pthread_t thread;
  std::uint64_t stack_top;  // one past the stack, 0 if unknown
  std::uint64_t last_ns;    // its processor time when last asked
  double percent;           // of a core, since then
  std::string name;  // the console has no pthread_get_name_np
};
inline std::mutex g_threads_mutex;
inline std::vector<ThreadEntry> g_threads;

// Lists the calling thread while it runs: a finished thread's clock must not be read.
class ThreadScope {
 public:
  ThreadScope() {
    std::uint64_t stack_top = 0;
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) == 0) {
      void* base = nullptr;
      std::size_t size = 0;
      if (pthread_attr_get_np(pthread_self(), &attributes) == 0 &&
          pthread_attr_getstack(&attributes, &base, &size) == 0 && base) {
        stack_top = reinterpret_cast<std::uint64_t>(base) + size;
      }
      pthread_attr_destroy(&attributes);
    }
    std::lock_guard lock(g_threads_mutex);
    g_threads.push_back({pthread_self(), stack_top, 0, 0.0, {}});
  }
  ~ThreadScope() {
    std::lock_guard lock(g_threads_mutex);
    std::erase_if(g_threads,
                  [](const ThreadEntry& entry) { return pthread_equal(entry.thread, pthread_self()); });
  }
  ThreadScope(const ThreadScope&) = delete;
  ThreadScope& operator=(const ThreadScope&) = delete;
};

inline void NameThread(pthread_t thread, std::string_view name) {
  std::lock_guard lock(g_threads_mutex);
  for (ThreadEntry& entry : g_threads) {
    if (pthread_equal(entry.thread, thread)) {
      entry.name = name;
    }
  }
}

}  // namespace rex::ps5_profile

#define REX_PS5_PROFILE(section) \
  const rex::ps5_profile::Scope ps5_profile_scope(rex::ps5_profile::section)

#define REX_PS5_PROFILE_NEW_PIPELINE() \
  const rex::ps5_profile::NewPipelineScope ps5_new_pipeline_scope

#else

#define REX_PS5_PROFILE(section) static_cast<void>(0)
#define REX_PS5_PROFILE_NEW_PIPELINE() static_cast<void>(0)

#endif
