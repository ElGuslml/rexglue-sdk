// ReXGlue - host MIDI drum state, independent of WinMM and the ReXGlue SDK.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rex::input::midi {

struct Config {
  int channel = 0;           // 0 accepts all channels; otherwise 1..16.
  int minimum_velocity = 1;  // 1..127.
  uint64_t hold_ms = 24;     // 10..100 ms, as enforced by the CVar bounds.

  Config();
  bool operator==(const Config&) const = default;

 private:
  friend Config DefaultConfig();
  friend bool ParseNotes(std::string_view specification, Config& config, std::string& error);
  friend class State;

  // Only the parser/default map create control indices; consumers cannot make
  // an out-of-range mapping by modifying the configuration directly.
  std::array<int, 128> note_controls_;
};

Config DefaultConfig();

// A complete replacement map, not an overlay. An empty list disables a control.
// Failure leaves config unchanged and describes the invalid entry in error.
bool ParseNotes(std::string_view specification, Config& config, std::string& error);

// Converts Note On messages into bounded Xbox drum-button pulses. Immediate or
// missing Note Off cannot truncate a hit or leave a button held. Callers must
// serialize mutable access; the WinMM driver owns that lock. All timestamps use the
// same monotonic millisecond clock, including messages queued before the next
// poll.
class State {
 public:
  explicit State(Config config);

  void Reset();
  // Clear input on either transition, and discard messages while input is
  // blocked.
  void SetInputActive(bool active);
  void HandleMessage(uint32_t message, uint64_t now_ms);
  uint16_t ReadButtons(uint64_t now_ms);
  // Immutable metadata; safe to read concurrently with message/pulse updates.
  uint16_t SupportedButtons() const;

 private:
  static constexpr size_t kControlCount = 12;
  static constexpr size_t kQueueCapacity = 16;

  struct Pulse {
    std::array<uint64_t, kQueueCapacity> queued_at_ms{};
    size_t head = 0;
    size_t pending_count = 0;
    uint64_t active_until_ms = 0;
    uint64_t next_hit_after_ms = 0;
    bool active = false;

    void DiscardExpiredHits(uint64_t now_ms);
    void Enqueue(uint64_t now_ms);
    bool Read(uint64_t now_ms, uint64_t hold_ms);
  };

  Config config_;
  std::array<Pulse, kControlCount> pulses_{};
  bool input_active_ = true;
};

}  // namespace rex::input::midi
