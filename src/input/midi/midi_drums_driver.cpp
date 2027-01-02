// MIDI drum input backport for the recomp SDK. The launcher uses sdl/midi_input too.
#include "midi_drums_driver.h"
#include "midi_drums_state.h"
#include "../sdl/midi_input.h"

#include <rex/cvar.h>
#include <rex/input/input_driver.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

REXCVAR_DEFINE_STRING(midi_drums, "", "Input",
                      "MIDI drum kits: input:layout=rock_band,note=lane,...;...");
REXCVAR_DEFINE_INT32(midi_drums_hold_ms, 24, "Input",
                     "MIDI percussion button pulse in milliseconds")
    .range(10, 100);
REXCVAR_DEFINE_INT32(midi_drums_config_version, 1, "Input",
                     "MIDI settings schema; newer schemas are preserved, not interpreted");

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <atomic>

namespace rex::input {

using rex::X_RESULT;
using rex::X_STATUS;

namespace {

// Driver-local opaque ID: ASCII "MIDI" plus kit 1, separate from SDL/XInput IDs.
constexpr auto kMidiDrumDeviceId = static_cast<rex::input::DeviceId>(0x4d49444900000001ULL);

uint64_t MonotonicMilliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string WideToUtf8(const wchar_t* text) {
  int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1)
    return {};
  std::string out(size, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
  out.pop_back();
  return out;
}

std::string MidiErrorText(MMRESULT result) {
  wchar_t text[MAXERRORLENGTH]{};
  if (midiInGetErrorTextW(result, text, MAXERRORLENGTH) != MMSYSERR_NOERROR)
    return "unknown MIDI error";
  return WideToUtf8(text);
}

class MidiDrums final : public rex::input::InputDriver {
 public:
  MidiDrums(midi::Config config, std::string requested, DeviceId id, bool rock_band)
      : InputDriver(nullptr, 0),
        state_(config),
        requested_(std::move(requested)),
        device_id_(id),
        rock_band_(rock_band) {}

  ~MidiDrums() override {
    accepting_.store(false);
    if (handle_) {
      // WinMM calls callbacks during reset/close. Never hold mutex_ across
      // these calls.
      midiInStop(handle_);
      midiInReset(handle_);
      midiInClose(handle_);
    }
  }

  X_STATUS Setup() override {
    std::vector<std::pair<UINT, std::string>> matches;
    const auto names = rex::hid::sdl3::midi::Inputs();
    for (UINT i = 0; i < names.size(); ++i) {
      const auto& name = names[i];
      REXLOG_INFO("[midi] Input {}: {}", i, name);
      if (requested_.empty() || rex::hid::sdl3::midi::SettingName(name) == requested_ ||
          name == requested_)
        matches.emplace_back(i, name);
    }
    if (matches.size() != 1) {
      REXLOG_WARN(
          "[midi] Expected one matching input, found {}. Set the MIDI input name "
          "to an exact input name; connect before launch.",
          matches.size());
      return X_STATUS_UNSUCCESSFUL;
    }
    name_ = matches[0].second;
    auto result = midiInOpen(&handle_, matches[0].first, reinterpret_cast<DWORD_PTR>(&Callback),
                             reinterpret_cast<DWORD_PTR>(this), CALLBACK_FUNCTION);
    if (result != MMSYSERR_NOERROR) {
      handle_ = nullptr;
      REXLOG_WARN(
          "[midi] Cannot open {} ({}): {}. Close other MIDI "
          "apps/testers before Play.",
          name_, result, MidiErrorText(result));
      return X_STATUS_UNSUCCESSFUL;
    }
    accepting_.store(true);
    result = midiInStart(handle_);
    if (result != MMSYSERR_NOERROR) {
      accepting_.store(false);
      REXLOG_WARN("[midi] Cannot start {} ({}): {}", name_, result, MidiErrorText(result));
      return X_STATUS_UNSUCCESSFUL;
    }
    REXLOG_INFO("[midi] {} opened as a MIDI drum kit", name_);
    return X_STATUS_SUCCESS;
  }

  void EnumerateDevices(std::vector<rex::input::DeviceInfo>& out) override {
    if (!accepting_.load())
      return;
    rex::input::DeviceInfo info;
    info.id = device_id_;
    info.name = name_ + " (MIDI drums)";
    info.guid = "midi:" + name_;
    info.subtype = rex::input::XINPUT_DEVSUBTYPE_DRUM_KIT;
    info.with_keyboard = true;
    out.push_back(std::move(info));
  }

  X_RESULT GetDeviceState(rex::input::DeviceId id, rex::input::X_INPUT_STATE* out) override {
    if (!IsConnected(id))
      return X_ERROR_DEVICE_NOT_CONNECTED;
    std::lock_guard lock(mutex_);
    state_.SetInputActive(is_active());
    const uint16_t buttons = state_.ReadButtons(MonotonicMilliseconds());
    if (buttons != last_buttons_) {
      last_buttons_ = buttons;
      ++packet_;
    }
    if (out) {
      std::memset(out, 0, sizeof(*out));
      out->packet_number = packet_;
      out->gamepad.buttons = buttons;
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT GetDeviceCapabilities(rex::input::DeviceId id, uint32_t,
                                 rex::input::X_INPUT_CAPABILITIES* out) override {
    if (!IsConnected(id))
      return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out) {
      std::memset(out, 0, sizeof(*out));
      out->type = rex::input::XINPUT_DEVTYPE_GAMEPAD;
      out->sub_type = rex::input::XINPUT_DEVSUBTYPE_DRUM_KIT;
      out->flags = rock_band_ ? 1 : 0;
      out->gamepad.buttons = state_.SupportedButtons();
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT SetDeviceVibration(rex::input::DeviceId id, rex::input::X_INPUT_VIBRATION*) override {
    return IsConnected(id) ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
  }

  X_RESULT GetDeviceKeystroke(rex::input::DeviceId id, uint32_t,
                              rex::input::X_INPUT_KEYSTROKE*) override {
    return IsConnected(id) ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
  }

 private:
  bool IsConnected(rex::input::DeviceId id) const { return id == device_id_ && accepting_.load(); }

  static void CALLBACK Callback(HMIDIIN, UINT message, DWORD_PTR instance, DWORD_PTR data,
                                DWORD_PTR) {
    auto& self = *reinterpret_cast<MidiDrums*>(instance);
    if (message != MIM_DATA || !self.accepting_.load())
      return;
    std::lock_guard lock(self.mutex_);
    self.state_.HandleMessage(static_cast<uint32_t>(data), MonotonicMilliseconds());
  }

  HMIDIIN handle_ = nullptr;
  std::atomic<bool> accepting_{false};
  // Protects state_ and its packet bookkeeping; the callback does not allocate,
  // log or call WinMM while holding it. Teardown never holds this lock.
  std::mutex mutex_;
  midi::State state_;
  std::string requested_;
  std::string name_;
  const DeviceId device_id_;
  const bool rock_band_;
  uint16_t last_buttons_ = 0;
  uint32_t packet_ = 0;
};
}  // namespace

void AddMidiDrumsDrivers(InputSystem* input) {
  if (REXCVAR_GET(midi_drums_config_version) != 1) {
    REXLOG_WARN(
        "[midi] MIDI settings need a newer input protocol; other controllers remain available");
    return;
  }
  namespace protocol = rex::hid::sdl3::midi;
  uint64_t index = 0;
  for (const auto& kit : protocol::ParseKits(REXCVAR_GET(midi_drums))) {
    if (!kit.on)
      continue;
    auto config = midi::DefaultConfig();
    config.minimum_velocity = kit.least;
    config.hold_ms = REXCVAR_GET(midi_drums_hold_ms);
    const std::array<const char*, 6> roles = {"red", "yellow", "blue", "orange", "green", "kick"};
    std::array<std::string, 6> notes;
    for (size_t note = 0; note < kit.lanes.size(); ++note) {
      const auto lane = static_cast<size_t>(kit.lanes[note]);
      if (lane < notes.size())
        notes[lane] += (notes[lane].empty() ? "" : ",") + std::to_string(note);
    }
    std::string specification;
    for (size_t lane = 0; lane < roles.size(); ++lane) {
      specification +=
          (specification.empty() ? "" : ";") + std::string(roles[lane]) + "=" + notes[lane];
    }
    std::string error;
    if (!midi::ParseNotes(specification, config, error)) {
      REXLOG_WARN("[midi] Invalid kit mapping: {}", error);
      continue;
    }
    auto driver = std::make_unique<MidiDrums>(
        config, kit.input,
        static_cast<DeviceId>(static_cast<uint64_t>(kMidiDrumDeviceId) + index++), kit.rock_band);
    if (driver->Setup() == X_STATUS_SUCCESS)
      input->AddDriver(std::move(driver));
  }
}
}  // namespace rex::input
#else
namespace rex::input {
void AddMidiDrumsDrivers(InputSystem*) {
  if (!REXCVAR_GET(midi_drums).empty())
    REXLOG_WARN("[midi] Native MIDI input currently requires Windows");
}
}  // namespace rex::input
#endif
