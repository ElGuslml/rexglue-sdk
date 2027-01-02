// ReXGlue - mapping MIDI notes and preserving separate percussion hit edges.

#include "midi_drums_state.h"

#include <charconv>
#include <initializer_list>
#include <utility>

namespace rex::input::midi {
namespace {

enum Control {
  kRed,
  kYellow,
  kBlue,
  kGreen,
  kKick,
  kStart,
  kBack,
  kUp,
  kDown,
  kLeft,
  kRight,
  kOrange,
  kCount
};

// Xbox 360 drum layout: B, Y, X, A, and left shoulder for the kick. Kept here
// (rather than including SDK headers) so host-state tests need no game or SDK.
constexpr std::array<uint16_t, kCount> kButtons = {0x2000, 0x8000, 0x4000, 0x1000, 0x0100, 0x0010,
                                                   0x0020, 0x0001, 0x0002, 0x0004, 0x0008, 0x0200};
constexpr std::array<std::string_view, kCount> kControlNames = {
    "red",  "yellow", "blue", "green", "kick",  "start",
    "back", "up",     "down", "left",  "right", "orange"};
constexpr uint64_t kMaximumHitAgeMs = 250;
constexpr uint64_t kMinimumReleaseMs = 1;

std::string_view Trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
    text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
    text.remove_suffix(1);
  return text;
}

}  // namespace

Config::Config() {
  note_controls_.fill(-1);
}

bool ParseNotes(std::string_view specification, Config& config, std::string& error) {
  std::array<int, 128> notes;
  notes.fill(-1);
  std::array<bool, kCount> seen{};
  while (!specification.empty()) {
    const size_t separator = specification.find(';');
    const auto entry = Trim(specification.substr(0, separator));
    specification =
        separator == specification.npos ? std::string_view{} : specification.substr(separator + 1);
    const size_t equal = entry.find('=');
    if (equal == entry.npos) {
      error = "expected control=note,note entries separated by semicolons";
      return false;
    }
    const auto name = Trim(entry.substr(0, equal));
    size_t control = 0;
    while (control < kCount && kControlNames[control] != name)
      ++control;
    if (control == kCount || seen[control]) {
      error = "unknown or repeated MIDI control: " + std::string(name);
      return false;
    }
    seen[control] = true;
    auto list = Trim(entry.substr(equal + 1));
    while (!list.empty()) {
      const size_t comma = list.find(',');
      const auto token = Trim(list.substr(0, comma));
      unsigned note = 0;
      const auto parsed = std::from_chars(token.data(), token.data() + token.size(), note);
      if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size() || note > 127) {
        error =
            "invalid MIDI note for " + std::string(name) + ": expected an integer from 0 to 127";
        return false;
      }
      if (notes[note] != -1) {
        error = "MIDI note " + std::to_string(note) + " is assigned more than once";
        return false;
      }
      notes[note] = static_cast<int>(control);
      if (comma != list.npos && Trim(list.substr(comma + 1)).empty()) {
        error = "empty MIDI note after comma for " + std::string(name);
        return false;
      }
      list = comma == list.npos ? std::string_view{} : Trim(list.substr(comma + 1));
    }
  }
  config.note_controls_ = notes;
  error.clear();
  return true;
}

Config DefaultConfig() {
  Config config;
  const auto assign = [&](Control control, std::initializer_list<size_t> notes) {
    for (size_t note : notes)
      config.note_controls_[note] = control;
  };
  assign(kKick, {35, 36});
  assign(kRed, {38, 40});
  assign(kYellow, {42, 44, 46, 48, 50});
  assign(kBlue, {45, 47, 51, 53, 59});
  assign(kGreen, {41, 43, 49, 55, 57});
  return config;
}

State::State(Config config) : config_(std::move(config)) {
  static_assert(kControlCount == kCount);
}

void State::Reset() {
  pulses_ = {};
}

void State::SetInputActive(bool active) {
  if (active != input_active_)
    Reset();
  input_active_ = active;
}

void State::HandleMessage(uint32_t message, uint64_t now_ms) {
  if (!input_active_)
    return;
  const unsigned status = message & 0xff;
  const unsigned note = (message >> 8) & 0xff;
  const unsigned velocity = (message >> 16) & 0xff;
  if (config_.channel != 0 && (status & 15) + 1 != static_cast<unsigned>(config_.channel))
    return;
  if ((status & 0xf0) == 0xb0 && (note == 120 || note == 123)) {
    Reset();  // All Sound Off / All Notes Off.
    return;
  }
  if ((status & 0xf0) != 0x90 || note > 127 || velocity > 127 || velocity == 0 ||
      velocity < static_cast<unsigned>(config_.minimum_velocity))
    return;
  const int control = config_.note_controls_[note];
  if (control < 0 || control >= kCount)
    return;
  pulses_[static_cast<size_t>(control)].Enqueue(now_ms);
}

uint16_t State::ReadButtons(uint64_t now_ms) {
  uint16_t buttons = 0;
  for (size_t control = 0; control < pulses_.size(); ++control) {
    if (pulses_[control].Read(now_ms, config_.hold_ms))
      buttons |= kButtons[control];
  }
  return buttons;
}

uint16_t State::SupportedButtons() const {
  uint16_t buttons = 0;
  for (int control : config_.note_controls_) {
    if (control >= 0 && control < kCount)
      buttons |= kButtons[static_cast<size_t>(control)];
  }
  return buttons;
}

void State::Pulse::DiscardExpiredHits(uint64_t now_ms) {
  while (pending_count != 0 && now_ms >= queued_at_ms[head] &&
         now_ms - queued_at_ms[head] > kMaximumHitAgeMs) {
    head = (head + 1) % queued_at_ms.size();
    --pending_count;
  }
}

void State::Pulse::Enqueue(uint64_t now_ms) {
  // A stalled poll must not let expired hits fill the queue and discard a fresh
  // one.
  DiscardExpiredHits(now_ms);
  if (pending_count == queued_at_ms.size())
    return;
  queued_at_ms[(head + pending_count) % queued_at_ms.size()] = now_ms;
  ++pending_count;
}

bool State::Pulse::Read(uint64_t now_ms, uint64_t hold_ms) {
  DiscardExpiredHits(now_ms);
  if (active && now_ms >= active_until_ms) {
    active = false;
    // All readers at this timestamp observe a release before the next queued
    // hit.
    next_hit_after_ms = now_ms + kMinimumReleaseMs;
  } else if (!active && pending_count != 0 && now_ms >= next_hit_after_ms) {
    head = (head + 1) % queued_at_ms.size();
    --pending_count;
    active = true;
    active_until_ms = now_ms + hold_ms;
  }
  return active;
}

}  // namespace rex::input::midi
