#include "apu/audio_health.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace rex::apu {

namespace {

constexpr f32 kSilentPeak = 1e-5f;
constexpr f32 kLoudRms = 0.0031623f;  // -50 dBFS
constexpr u32 kLoudAround = 4;
constexpr u32 kLongestHole = 40;  // 213 ms
constexpr f32 kDipRatio = 0.1f;   // -20 dB
constexpr f64 kBlockMs = 1000.0 * kAudioChannelSamples / kAudioSampleRate;
constexpr auto kWindow = std::chrono::seconds(30);
/** A window with less sound than this (1 s) says nothing: no line. */
constexpr u32 kLeastLoud = 188;
/** The cuts logged one by one in a session; from there on only counted. */
constexpr u32 kMostLogged = 80;
/** The title or the device this late is an event of its own; longer than kStopped is a pause. */
constexpr f64 kLateMs = 60.0;
constexpr f64 kStoppedMs = 10'000.0;

f64 Ms(std::chrono::steady_clock::duration d) {
  return std::chrono::duration<f64, std::milli>(d).count();
}

}  // namespace

u32 CutDetector::Add(f32 peak, f32 rms, bool had_frame, std::array<Cut, 2>& cuts) {
  u32 found = 0;
  const bool silent = peak < kSilentPeak;
  const bool loud = rms > kLoudRms;
  if (!last_silent_ && loud && before_last_rms_ > kLoudRms &&
      last_rms_ < kDipRatio * std::min(before_last_rms_, rms)) {
    cuts[found++] = {Cut::Kind::kDip, 1, false,
                     20.0f * std::log10(last_rms_ / (0.5f * (before_last_rms_ + rms)))};
  }
  before_last_rms_ = last_rms_;
  last_rms_ = rms;
  last_silent_ = silent;

  if (pending_ != 0) {
    if (!loud) {
      pending_ = 0;
    } else if (++loud_after_ >= kLoudAround) {
      cuts[found++] = {Cut::Kind::kHole, std::exchange(pending_, 0), pending_for_want_, 0.0f};
    }
  }
  if (silent) {
    if (silence_++ == 0) {
      loud_before_ = loud_run_;
      for_want_ = false;
    }
    for_want_ = for_want_ || !had_frame;
    loud_run_ = 0;
    return found;
  }
  if (silence_ != 0) {
    if (loud && loud_before_ >= kLoudAround && silence_ <= kLongestHole) {
      pending_ = silence_;
      pending_for_want_ = for_want_;
      loud_after_ = 1;
    }
    silence_ = 0;
  }
  loud_run_ = loud ? loud_run_ + 1 : 0;
  return found;
}

void AudioHealth::Note(What what, f64 value) {
  ++counts_.of[static_cast<size_t>(what)];
  if (events_.size() < kMostLogged) {
    events_.push_back({what, value});
  }
}

void AudioHealth::NoteCuts(CutDetector& detector, f32 peak, f32 rms, bool had_frame, bool output) {
  std::array<CutDetector::Cut, 2> cuts;
  const u32 found = detector.Add(peak, rms, had_frame, cuts);
  for (u32 i = 0; i < found; ++i) {
    const auto& cut = cuts[i];
    if (cut.kind == CutDetector::Cut::Kind::kDip) {
      Note(output ? What::kOutDip : What::kMixDip, cut.db);
    } else {
      Note(output         ? What::kOutHole
           : cut.for_want ? What::kMixWant
                          : What::kMixHole,
           cut.blocks * kBlockMs);
    }
  }
}

void AudioHealth::Mixed(std::span<const f32> planar, bool had_frame, u32 owed) {
  f32 peak = 0.0f;
  f64 sum = 0.0;
  for (const f32 v : planar) {
    peak = std::max(peak, std::fabs(v));
    sum += static_cast<f64>(v) * v;
  }
  // Against two channels' worth: the sides of a 5.1 frame are often empty.
  const f32 rms = static_cast<f32>(std::sqrt(sum / (2.0 * kAudioChannelSamples)));
  std::lock_guard lock(mutex_);
  counts_.loud += rms > kLoudRms ? 1 : 0;
  ++counts_.periods;
  counts_.empty += had_frame ? 0 : 1;
  counts_.most_owed = std::max(counts_.most_owed, owed);
  NoteCuts(mix_, peak, rms, had_frame, false);
  if (planar.size() == kAudioFrameSamples) {
    if (peak > 0.003f && std::ranges::any_of(before_, [&](const auto& b) {
          return std::equal(b.begin(), b.end(), planar.begin());
        })) {
      Note(What::kRepeat, kBlockMs);
    }
    std::ranges::copy(planar, before_[before_slot_].begin());
    before_slot_ ^= 1;
  }
}

void AudioHealth::Given(std::span<const f32> samples, u32 channels, Clock::time_point now) {
  if (channels == 0) {
    return;
  }
  std::lock_guard lock(mutex_);
  if (last_call_ != Clock::time_point{}) {
    const f64 ms = Ms(now - last_call_);
    if (ms < kStoppedMs) {
      counts_.longest_call_ms = std::max(counts_.longest_call_ms, ms);
      if (ms > kLateMs) {
        Note(What::kLateDevice, ms);
      }
    }
  }
  last_call_ = now;
  const u32 block = channels * kAudioChannelSamples;
  for (const f32 v : samples) {
    block_peak_ = std::max(block_peak_, std::fabs(v));
    block_sum_ += static_cast<f64>(v) * v;
    if (++block_samples_ >= block) {
      NoteCuts(out_, block_peak_, static_cast<f32>(std::sqrt(block_sum_ / block_samples_)), true,
               true);
      block_peak_ = 0.0f;
      block_sum_ = 0.0;
      block_samples_ = 0;
    }
  }
}

void AudioHealth::Submitted(u32 queued, Clock::time_point now) {
  std::lock_guard lock(mutex_);
  if (last_submit_ != Clock::time_point{}) {
    const f64 ms = Ms(now - last_submit_);
    if (ms < kStoppedMs) {
      counts_.longest_submit_ms = std::max(counts_.longest_submit_ms, ms);
      if (ms > kLateMs) {
        Note(What::kLateTitle, ms);
      }
    }
  }
  last_submit_ = now;
  counts_.least_queued = std::min(counts_.least_queued, queued);
}

std::vector<std::string> AudioHealth::Take(Clock::time_point now) {
  std::vector<Event> events;
  Counts counts;
  bool summary = false;
  {
    std::lock_guard lock(mutex_);
    events.swap(events_);
    if (window_ == Clock::time_point{}) {
      window_ = now;
    }
    if (now - window_ >= kWindow) {
      summary = counts_.loud >= kLeastLoud;
      counts = std::exchange(counts_, Counts{});
      window_ = now;
    }
  }
  std::vector<std::string> lines;
  for (const Event& e : events) {
    if (logged_ >= kMostLogged) {
      break;
    }
    ++logged_;
    switch (e.what) {
      case What::kMixHole:
        lines.push_back(
            std::format("a hole of {:.0f} ms in the title's own mix, its frames there", e.value));
        break;
      case What::kMixWant:
        lines.push_back(
            std::format("a hole of {:.0f} ms in the title's mix: no frame came in time", e.value));
        break;
      case What::kMixDip:
        lines.push_back(std::format("a 5 ms dip of {:.0f} dB in the title's own mix", e.value));
        break;
      case What::kRepeat:
        lines.push_back("a 5 ms block of the title's mix the same as one just before it");
        break;
      case What::kOutHole:
        lines.push_back(std::format("a hole of {:.0f} ms in what the device was given", e.value));
        break;
      case What::kOutDip:
        lines.push_back(
            std::format("a 5 ms dip of {:.0f} dB in what the device was given", e.value));
        break;
      case What::kLateTitle:
        lines.push_back(std::format("the title gave no sound for {:.0f} ms", e.value));
        break;
      case What::kLateDevice:
        lines.push_back(std::format("the device asked for no sound for {:.0f} ms", e.value));
        break;
    }
    if (logged_ == kMostLogged) {
      lines.push_back("further ones only counted");
    }
  }
  if (summary) {
    const auto of = [&](What what) { return counts.of[static_cast<size_t>(what)]; };
    for (size_t i = 0; i < counts.of.size(); ++i) {
      total_[i] += counts.of[i];
    }
    u64 total = 0;
    for (const u64 n : total_) {
      total += n;
    }
    lines.push_back(std::format(
        "30 s: the title's mix: {} holes with its frames there, {} for want of a frame, {} dips, "
        "{} repeated blocks; {} of {} periods with no frame ({:.1f} %), at most {:.0f} ms of "
        "silence not made up; given to the device: {} holes, {} dips; at most {:.0f} ms between "
        "the title's frames ({} waiting at least), {:.0f} ms between the device's calls; {} since "
        "the start",
        of(What::kMixHole), of(What::kMixWant), of(What::kMixDip), of(What::kRepeat), counts.empty,
        counts.periods, 100.0 * counts.empty / std::max(counts.periods, 1u),
        counts.most_owed * kBlockMs, of(What::kOutHole), of(What::kOutDip),
        counts.longest_submit_ms, counts.least_queued == ~0u ? 0 : counts.least_queued,
        counts.longest_call_ms, total));
  }
  return lines;
}

}  // namespace rex::apu
