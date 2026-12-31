/**
 * @file        hid/sdl3/midi_input.cpp
 * @brief       MIDI inputs and what each note of a drum kit plays
 *
 * Without the SDK's other libraries and without SDL (midi_input.h): a launcher compiles it too.
 */

#include "midi_input.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <initializer_list>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h.
#include <mmsystem.h>
#endif

namespace rex::hid::sdl3::midi {

namespace {

constexpr std::array<std::string_view, kLanes + 1> kLaneNames = {
    "red", "yellow", "blue", "orange", "green", "kick", "none"};

std::string_view Trim(std::string_view text) {
  while (!text.empty() && text.front() == ' ')
    text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ')
    text.remove_suffix(1);
  return text;
}

template <typename Visit>
void ForEachPiece(std::string_view text, char separator, Visit visit) {
  while (!text.empty()) {
    const size_t end = text.find(separator);
    if (const std::string_view piece = Trim(text.substr(0, end)); !piece.empty()) {
      visit(piece);
    }
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
  }
}

bool ParseNumber(std::string_view text, int& value) {
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  return error == std::errc() && end == text.data() + text.size();
}

}  // namespace

NoteLanes DefaultNoteLanes(bool rock_band) {
  if (rock_band) {
    NoteLanes lanes;
    lanes.fill(kNoLane);
    const auto assign = [&](Lane lane, std::initializer_list<int> notes) {
      for (int note : notes)
        lanes[static_cast<size_t>(note)] = lane;
    };
    assign(kRed, {37, 38, 40});
    assign(kYellow, {42, 46, 48, 50});
    assign(kBlue, {45, 47, 51, 53, 59});
    assign(kGreen, {41, 43, 49, 55, 57});
    assign(kKick, {35, 36});
    return lanes;
  }
  NoteLanes lanes;
  lanes.fill(kNoLane);
  const auto put = [&lanes](Lane lane, std::initializer_list<int> notes) {
    for (const int note : notes) {
      lanes[static_cast<size_t>(note)] = lane;
    }
  };
  put(kRed, {37, 38, 40});                     // the snare: its side stick, head and rim
  put(kYellow, {22, 23, 26, 42, 46});          // the hi-hat, closed to open
  put(kBlue, {48, 50});                        // the first tom, its head and rim
  put(kGreen, {39, 41, 43, 45, 47, 58});       // the other toms
  put(kOrange, {49, 51, 52, 53, 55, 57, 59});  // the crashes and the ride
  put(kKick, {33, 35, 36});
  return lanes;
}

std::string_view LaneName(Lane lane) {
  return kLaneNames[std::min<size_t>(lane, kLanes)];
}

std::string SettingName(std::string_view input) {
  std::string name(input);
  for (char& c : name) {
    if (c == ';' || c == ':' || c == '"' || c == '\\' || static_cast<unsigned char>(c) < ' ') {
      c = ' ';
    }
  }
  return std::string(Trim(name));
}

std::vector<Kit> ParseKits(std::string_view text) {
  std::vector<Kit> kits;
  ForEachPiece(text, ';', [&kits](std::string_view section) {
    Kit kit;
    const size_t colon = section.rfind(':');
    kit.input = std::string(Trim(section.substr(0, colon)));
    if (kit.input.empty()) {
      return;
    }
    if (colon != std::string_view::npos) {
      // Read the layout before note overrides, regardless of entry ordering.
      ForEachPiece(section.substr(colon + 1), ',', [&kit](std::string_view entry) {
        if (Trim(entry) == "layout=rock_band")
          kit.rock_band = true;
      });
      kit.lanes = DefaultNoteLanes(kit.rock_band);
      ForEachPiece(section.substr(colon + 1), ',', [&kit](std::string_view entry) {
        const size_t equals = entry.find('=');
        if (equals == std::string_view::npos) {
          kit.on = kit.on && Trim(entry) != "off";
          return;
        }
        const std::string_view key = Trim(entry.substr(0, equals));
        const std::string_view value = Trim(entry.substr(equals + 1));
        int number = 0;
        if (key == "least") {
          if (ParseNumber(value, number)) {
            kit.least = std::clamp(number, 1, 127);
          }
          return;
        }
        const auto lane = std::find(kLaneNames.begin(), kLaneNames.end(), value);
        if (lane != kLaneNames.end() && ParseNumber(key, number) && number >= 0 && number < 128) {
          kit.lanes[static_cast<size_t>(number)] = static_cast<Lane>(lane - kLaneNames.begin());
        }
      });
    }
    kits.push_back(std::move(kit));
  });
  return kits;
}

std::string KitsText(const std::vector<Kit>& kits) {
  std::string text;
  for (const Kit& kit : kits) {
    const NoteLanes defaults = DefaultNoteLanes(kit.rock_band);
    const std::string name = SettingName(kit.input);
    if (name.empty()) {
      continue;
    }
    std::string entries;
    const auto add = [&entries](std::string_view key, std::string_view value) {
      entries += entries.empty() ? "" : ",";
      entries.append(key).append("=").append(value);
    };
    if (!kit.on) {
      entries = "off";
    }
    if (kit.rock_band)
      add("layout", "rock_band");
    for (size_t note = 0; note < kit.lanes.size(); ++note) {
      if (kit.lanes[note] != defaults[note]) {
        add(std::to_string(note), LaneName(kit.lanes[note]));
      }
    }
    if (kit.least != kDefaultLeast) {
      add("least", std::to_string(kit.least));
    }
    text += (text.empty() ? "" : ";") + name + ":" + entries;
  }
  return text;
}

#if defined(_WIN32)

/**
 * The hits between Windows' callback, which writes, and Take, which reads: a ring without a lock,
 * as the callback may make next to no system call. Full (nobody read for 256 hits), a hit is lost.
 */
struct Input::Port {
  static constexpr uint32_t kSize = 256;
  HMIDIIN handle = nullptr;
  std::array<Hit, kSize> hits{};
  std::atomic<uint32_t> written{0};
  std::atomic<uint32_t> read{0};

  static void CALLBACK OnMidi(HMIDIIN, UINT message, DWORD_PTR user, DWORD_PTR data, DWORD_PTR) {
    // Only the short messages: a kit's clock, active sensing, aftertouch and pedal positions
    // (controllers) come here too and are left out.
    if (message != MIM_DATA || (data & 0xF0) != 0x90) {
      return;
    }
    const Hit hit{static_cast<uint8_t>((data >> 8) & 0x7F),
                  static_cast<uint8_t>((data >> 16) & 0x7F)};
    if (hit.velocity == 0) {
      return;  // a note's end, as many modules send it
    }
    auto* port = reinterpret_cast<Port*>(user);
    const uint32_t at = port->written.load(std::memory_order_relaxed);
    if (at - port->read.load(std::memory_order_acquire) < kSize) {
      port->hits[at % kSize] = hit;
      port->written.store(at + 1, std::memory_order_release);
    }
  }
};

namespace {

std::string Utf8(const wchar_t* text) {
  const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  std::string out(size > 1 ? static_cast<size_t>(size) : 0, '\0');
  if (!out.empty()) {
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    out.pop_back();
  }
  return out;
}

}  // namespace

std::vector<std::string> Inputs() {
  std::vector<std::string> names;
  const UINT count = midiInGetNumDevs();
  for (UINT i = 0; i < count; ++i) {
    MIDIINCAPSW caps = {};
    std::string name;
    if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
      name = Utf8(caps.szPname);
    }
    if (name.empty()) {
      name = "MIDI";
    }
    std::string unique = name;
    for (int copy = 2; std::find(names.begin(), names.end(), unique) != names.end(); ++copy) {
      unique = name + " #" + std::to_string(copy);
    }
    names.push_back(std::move(unique));  // one a device, so that a name's place is its number
  }
  return names;
}

bool Input::Open(std::string_view name, std::string* why) {
  Close();
  in_use_ = false;
  const std::vector<std::string> names = Inputs();
  const std::string wanted = SettingName(name);
  const auto found = std::find_if(names.begin(), names.end(),
                                  [&](const std::string& n) { return SettingName(n) == wanted; });
  if (found == names.end()) {
    if (why) {
      *why = "not connected";
    }
    return false;
  }
  auto port = std::make_unique<Port>();
  MMRESULT result = midiInOpen(&port->handle, static_cast<UINT>(found - names.begin()),
                               reinterpret_cast<DWORD_PTR>(&Port::OnMidi),
                               reinterpret_cast<DWORD_PTR>(port.get()), CALLBACK_FUNCTION);
  if (result == MMSYSERR_NOERROR) {
    result = midiInStart(port->handle);
    if (result != MMSYSERR_NOERROR) {
      midiInClose(port->handle);
    }
  }
  if (result != MMSYSERR_NOERROR) {
    // Windows 10 gives an input to one program at a time, and says so with either of these.
    in_use_ = result == MMSYSERR_ALLOCATED || result == MMSYSERR_NOMEM;
    if (why) {
      wchar_t text[MAXERRORLENGTH] = {};
      midiInGetErrorTextW(result, text, MAXERRORLENGTH);
      *why = (in_use_ ? "another program has it open (" : "it did not open (") +
             std::to_string(result) + ": " + Utf8(text) + ")";
    }
    return false;
  }
  port_ = std::move(port);
  return true;
}

void Input::Close() {
  if (port_) {
    midiInStop(port_->handle);
    midiInReset(port_->handle);
    midiInClose(port_->handle);  // no callback comes after it
    port_.reset();
  }
}

bool Input::Take(Hit& hit) {
  if (!port_) {
    return false;
  }
  const uint32_t at = port_->read.load(std::memory_order_relaxed);
  if (at == port_->written.load(std::memory_order_acquire)) {
    return false;
  }
  hit = port_->hits[at % Port::kSize];
  port_->read.store(at + 1, std::memory_order_release);
  return true;
}

#else

struct Input::Port {};

std::vector<std::string> Inputs() {
  return {};
}

bool Input::Open(std::string_view, std::string* why) {
  if (why) {
    *why = "not on this platform";
  }
  return false;
}

void Input::Close() {}

bool Input::Take(Hit&) {
  return false;
}

#endif

Input::Input() = default;

Input::~Input() {
  Close();
}

bool Input::IsOpen() const {
  return port_ != nullptr;
}

}  // namespace rex::hid::sdl3::midi
