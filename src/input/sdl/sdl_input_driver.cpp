/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <rex/assert.h>
#include <rex/chrono/clock.h>
#include <rex/cvar.h>
#include <rex/input/flags.h>
#include <rex/input/sdl/sdl_input_driver.h>
#include <rex/logging.h>
#include <rex/ui/virtual_key.h>

#include "gameinput_instruments.h"

REXCVAR_DEFINE_STRING(hid_mappings_file, "gamecontrollerdb.txt", "Input",
                      "Path to SDL gamecontroller mappings file");
REXCVAR_DEFINE_STRING(gamepad_remap, "", "Input",
                      "Controller buttons moved to other Xbox 360 controls: sections 'type:control=input,...' "
                      "joined by ';'. type is SDL's gamepad type (xbox360, xboxone, ps3, ps4, ps5, switchpro, "
                      "joyconpair, standard...) or * for any; control is a b x y lb rb lt rt ls rs start back "
                      "guide; input is the controller's south east west north lb rb lt rt ls rs start back guide "
                      "dpup dpdown dpleft dpright misc1-6 paddle1-4 touchpad, alternatives joined by '|'. Empty: "
                      "the standard layout. Example: 'ps5:a=east,b=south'");
REXCVAR_DEFINE_STRING(gamepad_device_remap, "", "Input",
                      "As gamepad_remap, for particular controllers, applied after it: sections "
                      "'controller:control=input,...' joined by ';', a controller named by its serial number or "
                      "else its SDL GUID (as the log's OnControllerDeviceAdded lines give them). A launcher writes "
                      "it");
REXCVAR_DEFINE_STRING(gamepad_song_binds, "", "Input",
                      "A controller's own buttons in a song on Guitar Hero III's layout (gamepad_guitar_layout = "
                      "\"gh3\"), apart from the menus' (gamepad_remap, gamepad_device_remap): sections "
                      "'controller:action=input|input,...' joined by ';', a controller named as in "
                      "gamepad_device_remap. action is green red yellow blue orange open star whammy; input is one of "
                      "gamepad_remap's, dpad (any of its directions), lstick or rstick (the stick pushed from its "
                      "centre). An action left out keeps Guitar Hero III's: green=lt, red=lb, yellow=rb, blue=rt, "
                      "orange=south, open=east, star=back|dpad, whammy=lstick|rstick; 'action=' puts it on nothing. "
                      "The whammy bar follows a trigger's or a stick's travel, a button's all or nothing. Start is the "
                      "menus' Start. A launcher writes it");
REXCVAR_DEFINE_STRING(gamepad_whammy_calibration, "", "Input",
                      "Whammy bars a launcher calibrated: controller=axis:rest:full entries separated by commas, a "
                      "controller named as in gamepad_device_remap, axis one of lx ly rx ry lt rt, rest and full the "
                      "axis's SDL values with the bar at rest and pressed all the way. The right stick's X is then "
                      "that axis, from -32768 at rest to 32767");
REXCVAR_DEFINE_STRING(gamepad_tilt_calibration, "", "Input",
                      "Tilts a launcher calibrated: controller=source:rest:full entries separated by commas, a "
                      "controller named as in gamepad_device_remap, source one of lx ly rx ry lt rt, ax ay az (the "
                      "controller's accelerometer, in thousandths of m/s2) or gip (an Xbox One guitar's tilt, its "
                      "GameInput report's byte, 0-255), rest and full its values at rest and tilted. The right "
                      "stick's Y, a guitar's tilt, is then that source, from 0 at rest to 32767 a fifth short of full");
REXCVAR_DEFINE_BOOL(
    gamepad_gameinput, true, "Input",
    "Xbox One guitars and drum kits that are neither XInput nor HID devices (GIP instruments such as the PDP "
    "Riffmaster, the PDP Jaguar or the Mad Catz Stratocaster) read through GameInput's raw reports, which needs the "
    "Microsoft GameInput redistributable, version 3 or newer (Windows). A guitar's tilt is then its report's byte "
    "(gip in gamepad_tilt_calibration). Only while one is connected as the controllers start (with GameInput's "
    "raw reports on, SDL also takes Xbox 360 instruments through GameInput, as gamepads). False: they go unread");
REXCVAR_DEFINE_STRING(gamepad_ignore, "", "Input",
                      "Controllers this game leaves alone, for another program or a second instance of a game on "
                      "this PC: entries separated by commas, each a serial number, an SDL GUID (as the log's "
                      "OnControllerDeviceAdded lines give them) or xinputN, the controller in XInput's slot N (0-3: "
                      "an Xbox 360 controller's ring light N + 1), which tells identical XInput controllers apart. "
                      "Empty: every controller");
REXCVAR_DEFINE_BOOL(
    guitar_whammy_rest, false, "Input",
    "A guitar's whammy bar (the right stick's X axis) is at rest, -32768, until the guitar "
    "reports a position: an Xbox 360 guitar reads 0 there, half pressed, until the bar first "
    "moves. For a game that plays guitars; in another the bar at rest is the stick held left");
REXCVAR_DEFINE_BOOL(
    guitar_ps3_protocol, false, "Input",
    "A PS3 Guitar Hero guitar (USB 12BA:0100, as a CRKD guitar on its P3 setting should be) plays as an Xbox 360 "
    "guitar: yellow and blue, swapped on that protocol, put right, and its whammy bar at rest at the middle of its "
    "axis. A launcher's calibration of the bar still wins. For a game that plays guitars");

REXCVAR_DECLARE(bool, input_background);

namespace rex::input::sdl {

namespace {

// --- gamepad_remap ---

// Physical inputs are SDL_GamepadButton bits, and these two for the triggers.
constexpr int kInputLeftTrigger = 32;
constexpr int kInputRightTrigger = 33;

constexpr uint64_t Bit(int input) { return uint64_t(1) << input; }

// The remappable Xbox 360 controls, in SDLInputDriver::ControllerState::sources order.
enum RemapControl : int { kA, kB, kX, kY, kLB, kRB, kLT, kRT, kLS, kRS, kStart, kBack, kGuide };
constexpr const char* kControlNames[] = {"a",  "b",  "x",  "y",     "lb",   "rb",   "lt",
                                         "rt", "ls", "rs", "start", "back", "guide"};
// The guest's button for each control (the triggers are analog).
constexpr uint16_t kControlButtons[] = {
    X_INPUT_GAMEPAD_A,          X_INPUT_GAMEPAD_B,     X_INPUT_GAMEPAD_X,
    X_INPUT_GAMEPAD_Y,          X_INPUT_GAMEPAD_LEFT_SHOULDER,
    X_INPUT_GAMEPAD_RIGHT_SHOULDER,
    0,                          0,                     X_INPUT_GAMEPAD_LEFT_THUMB,
    X_INPUT_GAMEPAD_RIGHT_THUMB, X_INPUT_GAMEPAD_START, X_INPUT_GAMEPAD_BACK,
    X_INPUT_GAMEPAD_GUIDE};
static_assert(std::size(kControlNames) == SDLInputDriver::kRemapControls);
static_assert(std::size(kControlButtons) == SDLInputDriver::kRemapControls);

struct InputName {
  const char* name;
  int input;
};
constexpr InputName kInputNames[] = {
    {"south", SDL_GAMEPAD_BUTTON_SOUTH},
    {"east", SDL_GAMEPAD_BUTTON_EAST},
    {"west", SDL_GAMEPAD_BUTTON_WEST},
    {"north", SDL_GAMEPAD_BUTTON_NORTH},
    {"back", SDL_GAMEPAD_BUTTON_BACK},
    {"guide", SDL_GAMEPAD_BUTTON_GUIDE},
    {"start", SDL_GAMEPAD_BUTTON_START},
    {"ls", SDL_GAMEPAD_BUTTON_LEFT_STICK},
    {"rs", SDL_GAMEPAD_BUTTON_RIGHT_STICK},
    {"lb", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
    {"rb", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    {"dpup", SDL_GAMEPAD_BUTTON_DPAD_UP},
    {"dpdown", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    {"dpleft", SDL_GAMEPAD_BUTTON_DPAD_LEFT},
    {"dpright", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
    {"misc1", SDL_GAMEPAD_BUTTON_MISC1},
    // SDL's mapping strings number the paddles in this order (paddle1 is the Elite's P1).
    {"paddle1", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1},
    {"paddle2", SDL_GAMEPAD_BUTTON_LEFT_PADDLE1},
    {"paddle3", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2},
    {"paddle4", SDL_GAMEPAD_BUTTON_LEFT_PADDLE2},
    {"touchpad", SDL_GAMEPAD_BUTTON_TOUCHPAD},
    {"misc2", SDL_GAMEPAD_BUTTON_MISC2},
    {"misc3", SDL_GAMEPAD_BUTTON_MISC3},
    {"misc4", SDL_GAMEPAD_BUTTON_MISC4},
    {"misc5", SDL_GAMEPAD_BUTTON_MISC5},
    {"misc6", SDL_GAMEPAD_BUTTON_MISC6},
    {"lt", kInputLeftTrigger},
    {"rt", kInputRightTrigger},
};

// The standard layout, as the fixed table before gamepad_remap had it: the Elite's paddles press the face
// buttons, Misc1 and the PlayStation touchpad press Guide.
constexpr std::array<uint64_t, SDLInputDriver::kRemapControls> kDefaultSources = {
    Bit(SDL_GAMEPAD_BUTTON_SOUTH) | Bit(SDL_GAMEPAD_BUTTON_LEFT_PADDLE2),
    Bit(SDL_GAMEPAD_BUTTON_EAST) | Bit(SDL_GAMEPAD_BUTTON_LEFT_PADDLE1),
    Bit(SDL_GAMEPAD_BUTTON_WEST) | Bit(SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2),
    Bit(SDL_GAMEPAD_BUTTON_NORTH) | Bit(SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1),
    Bit(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER),
    Bit(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER),
    Bit(kInputLeftTrigger),
    Bit(kInputRightTrigger),
    Bit(SDL_GAMEPAD_BUTTON_LEFT_STICK),
    Bit(SDL_GAMEPAD_BUTTON_RIGHT_STICK),
    Bit(SDL_GAMEPAD_BUTTON_START),
    Bit(SDL_GAMEPAD_BUTTON_BACK),
    Bit(SDL_GAMEPAD_BUTTON_GUIDE) | Bit(SDL_GAMEPAD_BUTTON_MISC1) | Bit(SDL_GAMEPAD_BUTTON_TOUCHPAD),
};

// gamepad_song_binds: the controls of Guitar Hero III's layout in a song, the sticks pushed as two more inputs, and
// the layout's own inputs for each (what the game's controller code reads: the triggers, the bumpers, A, B, Back, the
// D-pad and either stick).
constexpr int kInputLeftStick = 34;
constexpr int kInputRightStick = 35;
enum SongAction : int { kGreen, kRed, kYellow, kBlue, kOrange, kOpen, kStar, kWhammy };
constexpr const char* kSongActionNames[] = {"green", "red", "yellow", "blue", "orange", "open", "star", "whammy"};
static_assert(std::size(kSongActionNames) == SDLInputDriver::kSongActions);
constexpr uint64_t kDpadInputs = Bit(SDL_GAMEPAD_BUTTON_DPAD_UP) | Bit(SDL_GAMEPAD_BUTTON_DPAD_DOWN) |
                                 Bit(SDL_GAMEPAD_BUTTON_DPAD_LEFT) | Bit(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
constexpr std::array<uint64_t, SDLInputDriver::kSongActions> kDefaultSongSources = {
    Bit(kInputLeftTrigger),
    Bit(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER),
    Bit(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER),
    Bit(kInputRightTrigger),
    Bit(SDL_GAMEPAD_BUTTON_SOUTH),
    Bit(SDL_GAMEPAD_BUTTON_EAST),
    Bit(SDL_GAMEPAD_BUTTON_BACK) | kDpadInputs,
    Bit(kInputLeftStick) | Bit(kInputRightStick),
};

std::string_view Trim(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
    s.remove_prefix(1);
  }
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
    s.remove_suffix(1);
  }
  return s;
}

// Calls `f` with each trimmed piece of `s` between `separator`s.
template <typename F>
void ForEachPiece(std::string_view s, char separator, F f) {
  while (true) {
    size_t end = s.find(separator);
    f(Trim(s.substr(0, end)));
    if (end == std::string_view::npos) {
      return;
    }
    s.remove_prefix(end + 1);
  }
}

bool EqualsCI(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
         });
}

// Moves the controls a section lists ("control=input|input,...") onto their inputs.
void ApplySection(std::string_view entries, std::array<uint64_t, SDLInputDriver::kRemapControls>& sources) {
  ForEachPiece(entries, ',', [&](std::string_view entry) {
    size_t equals = entry.find('=');
    if (entry.empty() || equals == std::string_view::npos) {
      return;
    }
    std::string_view control = Trim(entry.substr(0, equals));
    auto c = std::find_if(std::begin(kControlNames), std::end(kControlNames),
                          [&](const char* name) { return EqualsCI(control, name); });
    if (c == std::end(kControlNames)) {
      REXLOG_WARN("gamepad_remap: unknown control '{}'", control);
      return;
    }
    uint64_t mask = 0;
    ForEachPiece(entry.substr(equals + 1), '|', [&](std::string_view input) {
      if (input.empty()) {
        return;  // "a=": the control is not on the controller at all
      }
      auto i = std::find_if(std::begin(kInputNames), std::end(kInputNames),
                            [&](const InputName& n) { return EqualsCI(input, n.name); });
      if (i == std::end(kInputNames)) {
        REXLOG_WARN("gamepad_remap: unknown input '{}'", input);
        return;
      }
      mask |= Bit(i->input);
    });
    sources[size_t(c - std::begin(kControlNames))] = mask;
  });
}

// The sources of each control for a controller of `type`: the standard layout, then gamepad_remap's '*'
// sections, then the sections for this type, then gamepad_device_remap's section for this controller (its serial
// number's, else its GUID's). `changes` lists what differs from the standard layout.
std::array<uint64_t, SDLInputDriver::kRemapControls> RemapFor(SDL_GamepadType type, std::string_view serial,
                                                               std::string_view guid, std::string& changes) {
  std::array<uint64_t, SDLInputDriver::kRemapControls> sources = kDefaultSources;
  const std::string& text = REXCVAR_GET(gamepad_remap);
  const char* type_name = SDL_GetGamepadStringForType(type);
  for (int pass = 0; pass < 2; ++pass) {
    ForEachPiece(text, ';', [&](std::string_view section) {
      size_t colon = section.find(':');
      if (colon == std::string_view::npos) {
        return;
      }
      std::string_view section_type = Trim(section.substr(0, colon));
      bool match = pass == 0 ? section_type == "*" : (type_name && EqualsCI(section_type, type_name));
      if (!match) {
        return;
      }
      ApplySection(section.substr(colon + 1), sources);
    });
  }
  // A controller's name is cut at its section's last ':' (the entries have none; a serial number may).
  std::optional<std::string_view> by_serial, by_guid;
  ForEachPiece(REXCVAR_GET(gamepad_device_remap), ';', [&](std::string_view section) {
    size_t colon = section.rfind(':');
    if (colon == std::string_view::npos) {
      return;
    }
    std::string_view controller = Trim(section.substr(0, colon));
    if (!serial.empty() && EqualsCI(controller, serial)) {
      by_serial = section.substr(colon + 1);
    } else if (!guid.empty() && EqualsCI(controller, guid)) {
      by_guid = section.substr(colon + 1);
    }
  });
  if (by_serial || by_guid) {
    ApplySection(by_serial ? *by_serial : *by_guid, sources);
  }
  for (int c = 0; c < SDLInputDriver::kRemapControls; ++c) {
    if (sources[c] == kDefaultSources[c]) {
      continue;
    }
    std::string inputs;
    for (const InputName& n : kInputNames) {
      if (sources[c] & Bit(n.input)) {
        inputs += (inputs.empty() ? "" : "|") + std::string(n.name);
      }
    }
    changes += (changes.empty() ? "" : ",") + std::string(kControlNames[c]) + "=" + inputs;
  }
  return sources;
}

// gamepad_song_binds' section for a controller (its serial number's, else its GUID's) over Guitar Hero III's own
// inputs; `changes` gets what it changes, for the log.
std::array<uint64_t, SDLInputDriver::kSongActions> SongSourcesFor(std::string_view serial, std::string_view guid,
                                                                  std::string& changes) {
  std::array<uint64_t, SDLInputDriver::kSongActions> sources = kDefaultSongSources;
  std::optional<std::string_view> by_serial, by_guid;
  ForEachPiece(REXCVAR_GET(gamepad_song_binds), ';', [&](std::string_view section) {
    size_t colon = section.rfind(':');
    if (colon == std::string_view::npos) {
      return;
    }
    std::string_view controller = Trim(section.substr(0, colon));
    if (!serial.empty() && EqualsCI(controller, serial)) {
      by_serial = section.substr(colon + 1);
    } else if (!guid.empty() && EqualsCI(controller, guid)) {
      by_guid = section.substr(colon + 1);
    }
  });
  if (!by_serial && !by_guid) {
    return sources;
  }
  ForEachPiece(by_serial ? *by_serial : *by_guid, ',', [&](std::string_view entry) {
    size_t equals = entry.find('=');
    if (entry.empty() || equals == std::string_view::npos) {
      return;
    }
    std::string_view action = Trim(entry.substr(0, equals));
    auto a = std::find_if(std::begin(kSongActionNames), std::end(kSongActionNames),
                          [&](const char* name) { return EqualsCI(action, name); });
    if (a == std::end(kSongActionNames)) {
      REXLOG_WARN("gamepad_song_binds: unknown action '{}'", action);
      return;
    }
    uint64_t mask = 0;
    ForEachPiece(entry.substr(equals + 1), '|', [&](std::string_view input) {
      if (input.empty()) {
        return;
      }
      if (EqualsCI(input, "dpad")) {
        mask |= kDpadInputs;
        return;
      }
      if (EqualsCI(input, "lstick") || EqualsCI(input, "rstick")) {
        mask |= Bit(EqualsCI(input, "lstick") ? kInputLeftStick : kInputRightStick);
        return;
      }
      auto i = std::find_if(std::begin(kInputNames), std::end(kInputNames),
                            [&](const InputName& n) { return EqualsCI(input, n.name); });
      if (i == std::end(kInputNames)) {
        REXLOG_WARN("gamepad_song_binds: unknown input '{}'", input);
        return;
      }
      mask |= Bit(i->input);
    });
    sources[size_t(a - std::begin(kSongActionNames))] = mask;
  });
  for (int a = 0; a < SDLInputDriver::kSongActions; ++a) {
    if (sources[size_t(a)] == kDefaultSongSources[size_t(a)]) {
      continue;
    }
    const uint64_t mask = sources[size_t(a)];
    const bool dpad = (mask & kDpadInputs) == kDpadInputs;
    std::string inputs = dpad ? "dpad" : "";
    for (const InputName& n : kInputNames) {
      if ((mask & Bit(n.input)) && !(dpad && (Bit(n.input) & kDpadInputs))) {
        inputs += (inputs.empty() ? "" : "|") + std::string(n.name);
      }
    }
    if (mask & Bit(kInputLeftStick)) inputs += (inputs.empty() ? "" : "|") + std::string("lstick");
    if (mask & Bit(kInputRightStick)) inputs += (inputs.empty() ? "" : "|") + std::string("rstick");
    changes += (changes.empty() ? "" : ",") + std::string(kSongActionNames[a]) + "=" + inputs;
  }
  return sources;
}

// gamepad_whammy_calibration's entry for a controller: its serial number's, else its GUID's.
// Past SDL_GamepadAxis, the accelerometer's axes, then an Xbox One guitar's tilt byte (gameinput_instruments.h).
constexpr int kAccelSource = SDL_GAMEPAD_AXIS_COUNT;
constexpr int kGipTiltSource = kAccelSource + 3;

SDLInputDriver::AxisCalibration AxisCalibrationFor(const std::string& text, std::string_view serial,
                                                   std::string_view guid) {
  constexpr const char* kAxes[] = {"lx", "ly", "rx", "ry", "lt", "rt", "ax", "ay", "az", "gip"};
  static_assert(std::size(kAxes) == kGipTiltSource + 1, "gip follows the accelerometer's axes");
  std::optional<SDLInputDriver::AxisCalibration> by_serial, by_guid;
  ForEachPiece(text, ',', [&](std::string_view entry) {
    size_t equals = entry.rfind('=');
    if (equals == std::string_view::npos) {
      return;
    }
    std::string_view controller = Trim(entry.substr(0, equals));
    std::string_view value = Trim(entry.substr(equals + 1));
    size_t first = value.find(':');
    size_t second = first == std::string_view::npos ? first : value.find(':', first + 1);
    if (second == std::string_view::npos) {
      return;
    }
    SDLInputDriver::AxisCalibration calibration;
    std::string_view axis = Trim(value.substr(0, first));
    for (int i = 0; i < int(std::size(kAxes)); ++i) {
      if (EqualsCI(axis, kAxes[i])) {
        calibration.axis = i;
      }
    }
    std::string_view rest = Trim(value.substr(first + 1, second - first - 1));
    std::string_view full = Trim(value.substr(second + 1));
    if (calibration.axis < 0 ||
        std::from_chars(rest.data(), rest.data() + rest.size(), calibration.rest).ec != std::errc() ||
        std::from_chars(full.data(), full.data() + full.size(), calibration.full).ec != std::errc() ||
        calibration.rest == calibration.full) {
      REXLOG_WARN("A controller's calibration: '{}' is not source:rest:full", value);
      return;
    }
    if (!serial.empty() && EqualsCI(controller, serial)) {
      by_serial = calibration;
    } else if (!guid.empty() && EqualsCI(controller, guid)) {
      by_guid = calibration;
    }
  });
  return by_serial ? *by_serial : by_guid ? *by_guid : SDLInputDriver::AxisCalibration{};
}

// A calibrated bar's position as the right stick's X: from -32768 at rest to 32767 all the way.
int16_t CalibratedWhammy(const SDLInputDriver::AxisCalibration& calibration, int32_t value) {
  double t = double(value - calibration.rest) / double(calibration.full - calibration.rest);
  t = std::clamp(t, 0.0, 1.0);
  return static_cast<int16_t>(std::lround(-32768.0 + t * 65535.0));
}

// A calibrated tilt as the right stick's Y: 0 at rest, 32767 from a fifth short of where it was held. Guitar Hero:
// Metallica's star_tilt_threshold is -1.0 of the axis, so it takes the stick at its very end (98 %, 32256): an Xbox 360
// guitar's accelerometer saturates well before that, but a scale that ends at the position held would rarely get there.
int16_t CalibratedTilt(const SDLInputDriver::AxisCalibration& calibration, int32_t value) {
  double t = double(value - calibration.rest) / double(calibration.full - calibration.rest) / 0.8;
  return static_cast<int16_t>(std::lround(std::clamp(t, 0.0, 1.0) * 32767.0));
}

// A PS3 Guitar Hero guitar: USB 12BA:0100, the ID that console's games look for, so a CRKD guitar should report it on
// its P3 setting too. SDL's PS3 driver reads its report as a DualShock 3's, whose Square and Triangle bits are this guitar's
// yellow and blue: as SDL's West and North they reach a game as X and Y, which are blue and yellow on an Xbox 360 guitar.
// Its bar rests at the middle of the axis (0x7F or 0x80, 0xFF all the way) and an axis at 0 is read as half pressed.
// PlasticBand's documentation of the protocol: Docs/Instruments/5-Fret Guitar/Guitar Hero/PS3.md.
constexpr SDLInputDriver::AxisCalibration kPs3GuitarWhammy{SDL_GAMEPAD_AXIS_RIGHTX, 128, 32767};

// The same report through DirectInput, for a guitar SDL's PS3 driver did not take (that driver asks the device for a
// feature report first): without a mapping of its own it is no gamepad at all.
constexpr char kPs3GuitarDirectInput[] =
    "PS3 Guitar Hero guitar,a:b1,b:b2,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b4,"
    "leftstick:b10,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,rightx:a2,righty:a3,start:b9,x:b3,y:b0,";

bool IsPs3Guitar(uint16_t vendor, uint16_t product) {
  return REXCVAR_GET(guitar_ps3_protocol) && vendor == 0x12BA && product == 0x0100;
}

// Its mapping with yellow and blue put right. SDL's own has x:b2 and y:b3; any other (swapped already, when the guitar
// reconnects, or one from hid_mappings_file) stays as it is.
void MapPs3Guitar(SDL_JoystickID id, const char* guid) {
  std::string mapping;
  if (char* current = SDL_GetGamepadMappingForID(id)) {
    mapping = current;
    SDL_free(current);
    const size_t x = mapping.find(",x:b2,");
    const size_t y = mapping.find(",y:b3,");
    if (x == std::string::npos || y == std::string::npos) {
      return;
    }
    mapping[x + 4] = '3';
    mapping[y + 4] = '2';
  } else {
    mapping = std::string(guid) + "," + kPs3GuitarDirectInput;
  }
  if (SDL_SetGamepadMapping(id, mapping.c_str())) {
    REXLOG_INFO("SDL: a PS3 Guitar Hero guitar: yellow and blue put right, its whammy bar at rest at the axis's middle.");
  } else {
    REXLOG_WARN("SDL: a PS3 Guitar Hero guitar's mapping failed: {}", SDL_GetError());
  }
}

// An Xbox One guitar SDL reads through GameInput's raw reports as a Rock Band 4 guitar (SDL_gameinputjoystick.cpp's
// list, GAMEINPUT_GetDeviceRawType): the PDP Riffmaster and Jaguar, the Mad Catz Stratocaster, the CRKD / RedOctane
// Stage Tour guitar. SDL gives it an Xbox 360 guitar's layout (the frets A B X Y LB, the strum on the D-pad, the whammy
// bar on the right stick's X from -32768) but its tilt as the right shoulder, on past its report's byte 0xD0, its pickup
// selector as the right stick's Y (Guitar Hero's tilt axis) and its lower frets as the left trigger too.
bool IsGameInputRockBandGuitar(SDL_Gamepad* gamepad) {
  SDL_Joystick* joystick = SDL_GetGamepadJoystick(gamepad);
  if (SDL_GetJoystickType(joystick) != SDL_JOYSTICK_TYPE_GUITAR || SDL_GetJoystickGUID(joystick).data[14] != 'g') {
    return false;  // 'g': SDL's GameInput driver
  }
  const uint16_t vendor = SDL_GetGamepadVendor(gamepad);
  const uint16_t product = SDL_GetGamepadProduct(gamepad);
  return (vendor == 0x0E6F && (product == 0x0248 || product == 0x0170)) ||  // PDP Riffmaster, Jaguar
         (vendor == 0x0738 && product == 0x4161) ||                         // Mad Catz Stratocaster
         ((vendor == 0x3651 || vendor == 0x3958) && product == 0x4161);     // CRKD / RedOctane Stage Tour
}

// A controller SDL reads through GameInput that is not an instrument. With GameInput's raw reports on (for the Xbox One
// guitars above), SDL's GameInput driver also takes every plain controller GameInput lists (an Xbox controller, an
// XInput guitar such as the X-plorer read as a controller) unless another of SDL's drivers has it already, and which
// comes first varies: the same controller came twice, one in each of two slots, both played by every press, and in
// another run only through GameInput (SDL's XInput driver then leaves it to GameInput). So such a controller is open,
// but left out of the devices (EnumerateDevices) while another driver reads one of the same USB IDs: GameInput is there
// for the instruments only it reads (a guitar or a drum kit by SDL's raw types).
bool IsGameInputGamepad(SDL_Gamepad* gamepad) {
  SDL_Joystick* joystick = SDL_GetGamepadJoystick(gamepad);
  const SDL_JoystickType type = SDL_GetJoystickType(joystick);
  return SDL_GetJoystickGUID(joystick).data[14] == 'g' && type != SDL_JOYSTICK_TYPE_GUITAR &&
         type != SDL_JOYSTICK_TYPE_DRUM_KIT;
}

// Its tilt by default: the report's byte from 0 (the guitar level) to SDL's own tilted point, 0xD0, so that the right
// stick's Y is all the way (32767) from four fifths of that (0xA6) on. A launcher's calibration (gip) still wins.
constexpr SDLInputDriver::AxisCalibration kGipGuitarTilt{kGipTiltSource, 0x00, 0xD0};

// A gamepad's right stick's X has stayed within this of where it was for this long: it rests there, a whammy bar's
// rest when that is within kRestReach of -32768, a stick's when within kRestReach of the middle.
constexpr int32_t kStillReach = 1024;
constexpr auto kStillTime = std::chrono::seconds(1);
constexpr int32_t kRestReach = 3277;

SDLInputDriver::RightXRest JudgeRightXRest(SDLInputDriver::RightXRest rest, int32_t still_value,
                                           std::chrono::steady_clock::time_point still_since, uint64_t device) {
  if (rest != SDLInputDriver::RightXRest::kUnknown || still_since == std::chrono::steady_clock::time_point{} ||
      std::chrono::steady_clock::now() - still_since < kStillTime) {
    return rest;
  }
  if (still_value <= -32768 + kRestReach) {
    rest = SDLInputDriver::RightXRest::kBar;
  } else if (std::abs(still_value) <= kRestReach) {
    rest = SDLInputDriver::RightXRest::kStick;
  } else {
    return rest;
  }
  REXLOG_INFO("SDL: device {}'s right stick's X rests at {}: {}.", device, still_value,
              rest == SDLInputDriver::RightXRest::kBar ? "a whammy bar" : "a stick");
  return rest;
}

// SDL clamps to SDL_MAX_RUMBLE_DURATION_MS, which is not a public constant.
constexpr uint32_t kRumbleDurationMs = 0xFFFF;

const char* JoystickTypeName(SDL_JoystickType t) {
  switch (t) {
    case SDL_JOYSTICK_TYPE_UNKNOWN:
      return "Unknown";
    case SDL_JOYSTICK_TYPE_GAMEPAD:
      return "Gamepad";
    case SDL_JOYSTICK_TYPE_WHEEL:
      return "Wheel";
    case SDL_JOYSTICK_TYPE_ARCADE_STICK:
      return "ArcadeStick";
    case SDL_JOYSTICK_TYPE_FLIGHT_STICK:
      return "FlightStick";
    case SDL_JOYSTICK_TYPE_DANCE_PAD:
      return "DancePad";
    case SDL_JOYSTICK_TYPE_GUITAR:
      return "Guitar";
    case SDL_JOYSTICK_TYPE_DRUM_KIT:
      return "DrumKit";
    case SDL_JOYSTICK_TYPE_ARCADE_PAD:
      return "ArcadePad";
    case SDL_JOYSTICK_TYPE_THROTTLE:
      return "Throttle";
    default:
      return "?";
  }
}

const char* XInputSubTypeName(uint8_t s) {
  switch (s) {
    case XINPUT_DEVSUBTYPE_GAMEPAD:
      return "GAMEPAD";
    case XINPUT_DEVSUBTYPE_WHEEL:
      return "WHEEL";
    case XINPUT_DEVSUBTYPE_ARCADE_STICK:
      return "ARCADE_STICK";
    case XINPUT_DEVSUBTYPE_FLIGHT_STICK:
      return "FLIGHT_STICK";
    case XINPUT_DEVSUBTYPE_DANCE_PAD:
      return "DANCE_PAD";
    case XINPUT_DEVSUBTYPE_GUITAR:
      return "GUITAR";
    case XINPUT_DEVSUBTYPE_GUITAR_ALTERNATE:
      return "GUITAR_ALTERNATE";
    case XINPUT_DEVSUBTYPE_DRUM_KIT:
      return "DRUM_KIT";
    case XINPUT_DEVSUBTYPE_GUITAR_BASS:
      return "GUITAR_BASS";
    case XINPUT_DEVSUBTYPE_ARCADE_PAD:
      return "ARCADE_PAD";
    default:
      return "?";
  }
}

// 'needle' must be lowercase ASCII.
bool NameContainsCI(const char* name, std::string_view needle) {
  if (!name || needle.empty()) {
    return false;
  }
  const std::string_view haystack(name);
  return std::search(
             haystack.begin(), haystack.end(), needle.begin(), needle.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b);
             }) != haystack.end();
}

// SDL_JoystickType numbering diverges from XINPUT_DEVSUBTYPE_* past value 6,
// so it cannot simply be cast.
uint8_t SdlTypeToXInputSubType(SDL_JoystickType t, const char* name) {
  switch (t) {
    case SDL_JOYSTICK_TYPE_GAMEPAD:
      // SDL's XInput backend bakes the SubType into the device name, e.g.
      // "XInput Guitar #1".
      if (NameContainsCI(name, "guitar")) {
        return XINPUT_DEVSUBTYPE_GUITAR;
      }
      if (NameContainsCI(name, "drum")) {
        return XINPUT_DEVSUBTYPE_DRUM_KIT;
      }
      if (NameContainsCI(name, "wheel")) {
        return XINPUT_DEVSUBTYPE_WHEEL;
      }
      if (NameContainsCI(name, "dancepad") || NameContainsCI(name, "dance pad")) {
        return XINPUT_DEVSUBTYPE_DANCE_PAD;
      }
      if (NameContainsCI(name, "flightstick") || NameContainsCI(name, "flight stick") ||
          NameContainsCI(name, "hotas")) {
        return XINPUT_DEVSUBTYPE_FLIGHT_STICK;
      }
      if (NameContainsCI(name, "arcadepad") || NameContainsCI(name, "arcade pad")) {
        return XINPUT_DEVSUBTYPE_ARCADE_PAD;
      }
      if (NameContainsCI(name, "arcade")) {
        return XINPUT_DEVSUBTYPE_ARCADE_STICK;
      }
      return XINPUT_DEVSUBTYPE_GAMEPAD;
    case SDL_JOYSTICK_TYPE_WHEEL:
      return XINPUT_DEVSUBTYPE_WHEEL;
    case SDL_JOYSTICK_TYPE_ARCADE_STICK:
      return XINPUT_DEVSUBTYPE_ARCADE_STICK;
    case SDL_JOYSTICK_TYPE_FLIGHT_STICK:
      return XINPUT_DEVSUBTYPE_FLIGHT_STICK;
    case SDL_JOYSTICK_TYPE_DANCE_PAD:
      return XINPUT_DEVSUBTYPE_DANCE_PAD;
    case SDL_JOYSTICK_TYPE_GUITAR:
      return XINPUT_DEVSUBTYPE_GUITAR;
    case SDL_JOYSTICK_TYPE_DRUM_KIT:
      return XINPUT_DEVSUBTYPE_DRUM_KIT;
    case SDL_JOYSTICK_TYPE_ARCADE_PAD:
      return XINPUT_DEVSUBTYPE_ARCADE_PAD;
    default:
      return XINPUT_DEVSUBTYPE_GAMEPAD;
  }
}

uint8_t GamepadSubType(SDL_Gamepad* gamepad) {
  return SdlTypeToXInputSubType(SDL_GetJoystickType(SDL_GetGamepadJoystick(gamepad)),
                                SDL_GetGamepadName(gamepad));
}

}  // namespace

SDLInputDriver::SDLInputDriver(rex::ui::Window* window, size_t window_z_order)
    : InputDriver(window, window_z_order),
      sdl_events_initialized_(false),
      SDL_Gamepad_initialized_(false),
      sdl_events_unflushed_(0),
      sdl_pumpevents_queued_(false),
      controllers_(),
      controllers_mutex_() {}

SDLInputDriver::~SDLInputDriver() {}

X_STATUS SDLInputDriver::Setup() {
  if (!TestSDLVersion()) {
    return X_STATUS_UNSUCCESSFUL;
  }

  return X_STATUS_SUCCESS;
}

void SDLInputDriver::OnWindowAvailable(rex::ui::Window* window) {
  if (window && !attached_window_) {
    attached_window_ = window;
    window->AddListener(this);
    window->app_context().CallInUIThreadSynchronous([this]() {
      // Initialize SDL events subsystem
      if (!SDL_InitSubSystem(SDL_INIT_EVENTS)) {
        REXLOG_ERROR("SDL: Failed to init events subsystem: {}", SDL_GetError());
        return;
      }
      sdl_events_initialized_ = true;
      pending_events_.reserve(64);

      // With an event watch we will always get notified, even if the event queue
      // is full, which can happen if another subsystem does not clear its events.
      SDL_AddEventWatch(
          [](void* userdata, SDL_Event* event) -> bool {
            if (!userdata || !event) {
              assert_always();
              return false;
            }

            const auto type = event->type;
            if (type < SDL_EVENT_JOYSTICK_AXIS_MOTION || type >= SDL_EVENT_FINGER_DOWN) {
              return false;
            }

            // If another part of rex uses another SDL subsystem that generates
            // events, this may seem like a bad idea. They will however not
            // subscribe to controller events so we get away with that.
            const auto driver = static_cast<SDLInputDriver*>(userdata);
            driver->HandleEvent(*event);

            return false;
          },
          this);

      // Controllers read without the window's focus too (input_background).
      if (REXCVAR_GET(input_background)) {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
      }
#if defined(_WIN32)
      // Xbox One guitars and drum kits: SDL reads them through GameInput's raw reports (on by default with GameInput's
      // API 3, thirdparty/gameinput), a guitar's tilt through this driver's own GameInput. Only while one is connected
      // as the controllers start: with the raw reports on, SDL's GameInput driver, which comes before its XInput one,
      // also takes Xbox 360 instruments and controllers, as gamepads (an X-plorer guitar connected before the start
      // came as a controller, played on Guitar Hero III's layout with two frets held) or as well as XInput (a wireless
      // guitar in two slots, its IDs differing between the two: every strum moved a menu twice).
      std::string status;
      if (!REXCVAR_GET(gamepad_gameinput)) {
        SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT_RAW, "0");
        REXLOG_INFO("GameInput: off (gamepad_gameinput): Xbox One guitars and drum kits go unread.");
      } else if (!gameinput::Start(status)) {
        SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT_RAW, "0");
        REXLOG_INFO("GameInput 3 not available ({}): Xbox One guitars and drum kits (such as the PDP Riffmaster) "
                    "need the Microsoft GameInput redistributable.",
                    status);
      } else {
        std::string names;
        if (const int instruments = gameinput::CountRawInstruments(&names); instruments > 0) {
          REXLOG_INFO("GameInput 3: on: its raw reports for the Xbox One instruments connected ({}: {}).",
                      instruments, names);
        } else {
          SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT_RAW, "0");
          REXLOG_INFO("GameInput 3: on, but no Xbox One guitar or drum kit is connected: its raw reports stay off, so "
                      "that Xbox 360 instruments and controllers are XInput's (an Xbox One guitar connected later is "
                      "read from the next start).");
        }
      }
#endif
      // Initialize game controller subsystem
      if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        REXLOG_ERROR("SDL: Failed to init gamecontroller subsystem: {}", SDL_GetError());
        return;
      }
      SDL_Gamepad_initialized_ = true;

      // Load custom controller mappings if available
      if (!REXCVAR_GET(hid_mappings_file).empty()) {
        std::filesystem::path mappings_path(REXCVAR_GET(hid_mappings_file));
        if (!std::filesystem::exists(mappings_path)) {
          REXLOG_WARN("SDL GameControllerDB: file '{}' does not exist.",
                      REXCVAR_GET(hid_mappings_file));
        } else {
          auto mappings_result =
              SDL_AddGamepadMappingsFromFile(REXCVAR_GET(hid_mappings_file).c_str());
          if (mappings_result < 0) {
            REXLOG_ERROR("SDL GameControllerDB: error loading file '{}': {}.",
                         REXCVAR_GET(hid_mappings_file), SDL_GetError());
          } else {
            REXLOG_INFO("SDL GameControllerDB: loaded {} mappings.", mappings_result);
          }
        }
      }
      REXLOG_INFO("SDL input driver initialized successfully");
    });
  }
}

void SDLInputDriver::OnClosing(rex::ui::UIEvent&) {
  if (attached_window_) {
    attached_window_->RemoveListener(this);
    if (sdl_pumpevents_queued_) {
      attached_window_->app_context().CallInUIThreadSynchronous(
          [this]() { attached_window_->app_context().ExecutePendingFunctionsFromUIThread(); });
    }
    for (auto& controller : controllers_) {
      if (controller.gip_guitar) {
        LogGipTiltRange(controller, "at the end");
      }
      gameinput::CloseDevice(controller.gip_device);
      SDL_CloseGamepad(controller.sdl);
    }
    controllers_.clear();
    gameinput::Stop();
    if (SDL_Gamepad_initialized_) {
      SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
      SDL_Gamepad_initialized_ = false;
    }
    if (sdl_events_initialized_) {
      SDL_QuitSubSystem(SDL_INIT_EVENTS);
      sdl_events_initialized_ = false;
    }
    attached_window_ = nullptr;
  }
}

void SDLInputDriver::OnLostFocus(rex::ui::UISetupEvent&) {}

void SDLInputDriver::OnGotFocus(rex::ui::UISetupEvent&) {}

void SDLInputDriver::EnumerateDevices(std::vector<DeviceInfo>& out) {
  // Polling can start before the window exists and the subsystems are up.
  if (!sdl_events_initialized_ || !SDL_Gamepad_initialized_) {
    return;
  }

  auto guard = DrainAndLock();

  // GameInput's twins (IsGameInputGamepad): as many of them left out, for each pair of USB IDs, as other drivers read.
  std::map<uint32_t, int> others;
  auto usb_ids = [](SDL_Gamepad* gamepad) {
    return (uint32_t(SDL_GetGamepadVendor(gamepad)) << 16) | SDL_GetGamepadProduct(gamepad);
  };
  for (const auto& controller : controllers_) {
    if (!controller.gameinput_gamepad) others[usb_ids(controller.sdl)]++;
  }

  for (auto& controller : controllers_) {
    if (controller.gameinput_gamepad) {
      int& twins = others[usb_ids(controller.sdl)];
      const bool left_out = twins > 0;
      if (left_out) twins--;
      if (left_out != controller.gameinput_left_out) {
        controller.gameinput_left_out = left_out;
        REXLOG_INFO("SDL: \"{}\" through GameInput {}.", SDL_GetGamepadName(controller.sdl),
                    left_out ? "left out: another driver reads it" : "used: no other driver reads it");
      }
      if (left_out) continue;
    }
    controller.right_x_rest = JudgeRightXRest(controller.right_x_rest, controller.right_x_still_value,
                                              controller.right_x_still_since, static_cast<uint64_t>(controller.id));
    DeviceInfo info;
    info.id = controller.id;
    const char* name = SDL_GetGamepadName(controller.sdl);
    info.name = name ? name : "";
    char guid_text[33] = {};
    SDL_GUIDToString(SDL_GetJoystickGUID(SDL_GetGamepadJoystick(controller.sdl)), guid_text,
                     static_cast<int>(sizeof(guid_text)));
    info.guid = guid_text;
    const char* serial = SDL_GetGamepadSerial(controller.sdl);
    info.serial = serial ? serial : "";
    info.subtype = GamepadSubType(controller.sdl);
    static_assert(static_cast<int>(GamepadType::kGameCube) == SDL_GAMEPAD_TYPE_GAMECUBE &&
                      static_cast<int>(GamepadType::kPS5) == SDL_GAMEPAD_TYPE_PS5,
                  "GamepadType follows SDL_GamepadType's order");
    const SDL_GamepadType type = SDL_GetGamepadType(controller.sdl);
    info.gamepad_type = type > SDL_GAMEPAD_TYPE_UNKNOWN && type < SDL_GAMEPAD_TYPE_COUNT
                            ? static_cast<GamepadType>(type)
                            : GamepadType::kUnknown;
    info.synthetic = false;
    info.whammy_bar = controller.whammy.axis >= 0 || controller.right_x_rest == RightXRest::kBar;
    out.push_back(info);
  }
}

X_RESULT SDLInputDriver::GetDeviceCapabilities(DeviceId id, uint32_t flags,
                                               X_INPUT_CAPABILITIES* out_caps) {
  assert(sdl_events_initialized_ && SDL_Gamepad_initialized_);
  if (!out_caps) {
    return X_ERROR_BAD_ARGUMENTS;
  }

  QueueControllerUpdate();

  auto guard = DrainAndLock();

  auto controller = FindController(id);
  if (!controller) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // Unfortunately drivers can't present all information immediately (e.g.
  // battery information) so this needs to be refreshed every time.
  UpdateXCapabilities(*controller);

  std::memcpy(out_caps, &controller->caps, sizeof(*out_caps));

  return X_ERROR_SUCCESS;
}

X_RESULT SDLInputDriver::GetDeviceState(DeviceId id, X_INPUT_STATE* out_state) {
  return ReadDeviceState(id, out_state, false);
}

X_RESULT SDLInputDriver::GetDeviceSongState(DeviceId id, X_INPUT_STATE* out_state) {
  return ReadDeviceState(id, out_state, true);
}

X_RESULT SDLInputDriver::ReadDeviceState(DeviceId id, X_INPUT_STATE* out_state, bool song) {
  assert(sdl_events_initialized_ && SDL_Gamepad_initialized_);

  auto is_active = this->is_active();

  if (is_active) {
    QueueControllerUpdate();
  }

  auto guard = DrainAndLock();

  auto controller = FindController(id);
  if (!controller) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  if (controller->gip_device) {
    PollGipTilt(*controller);
  }

  // Make sure packet_number is only incremented by 1, even if there have been
  // multiple updates between GetState calls. Also track `is_active` to
  // increment the packet number if it changed, and a song's layout coming or going.
  if ((is_active != controller->is_active) || (is_active && controller->state_changed) ||
      song != controller->last_read_song) {
    controller->state.packet_number++;
    controller->is_active = is_active;
    controller->state_changed = false;
    controller->last_read_song = song;
  }
  std::memcpy(out_state, &controller->state, sizeof(*out_state));
  if (song) {
    out_state->gamepad = SongGamepad(*controller);
  }
  if (!is_active) {
    // Simulate an "untouched" controller. When we become active again the
    // pressed buttons aren't lost and will be visible again.
    std::memset(&out_state->gamepad, 0, sizeof(out_state->gamepad));
  }
  return X_ERROR_SUCCESS;
}

X_RESULT SDLInputDriver::SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION* vibration) {
  assert(sdl_events_initialized_ && SDL_Gamepad_initialized_);

  QueueControllerUpdate();

  auto guard = DrainAndLock();

  auto controller = FindController(id);
  if (!controller) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // XInput vibration holds until the guest changes it, but SDL rumble expires,
  // and a zero duration expires on the next SDL_UpdateJoysticks. Arm it for
  // SDL's maximum instead; each call cancels the previous effect anyway.
  return SDL_RumbleGamepad(controller->sdl, vibration->left_motor_speed,
                           vibration->right_motor_speed, kRumbleDurationMs)
             ? X_ERROR_SUCCESS
             : X_ERROR_FUNCTION_FAILED;
}

X_RESULT SDLInputDriver::GetDeviceKeystroke(DeviceId id, uint32_t flags,
                                            X_INPUT_KEYSTROKE* out_keystroke) {
  // TODO(JoelLinn): Figure out the flags
  // https://github.com/evilC/UCR/blob/0489929e2a8e39caa3484c67f3993d3fba39e46f/Libraries/XInput.ahk#L85-L98
  assert(sdl_events_initialized_ && SDL_Gamepad_initialized_);
  if (!out_keystroke) {
    return X_ERROR_BAD_ARGUMENTS;
  }

  // The order of this list is also the order in which events are send if
  // multiple buttons change at once.
  static_assert(sizeof(X_INPUT_GAMEPAD::buttons) == 2);
  static constexpr std::array<rex::ui::VirtualKey, 34> kVkLookup = {
      // 00 - True buttons from xinput button field
      rex::ui::VirtualKey::kXInputPadDpadUp,
      rex::ui::VirtualKey::kXInputPadDpadDown,
      rex::ui::VirtualKey::kXInputPadDpadLeft,
      rex::ui::VirtualKey::kXInputPadDpadRight,
      rex::ui::VirtualKey::kXInputPadStart,
      rex::ui::VirtualKey::kXInputPadBack,
      rex::ui::VirtualKey::kXInputPadLThumbPress,
      rex::ui::VirtualKey::kXInputPadRThumbPress,
      rex::ui::VirtualKey::kXInputPadLShoulder,
      rex::ui::VirtualKey::kXInputPadRShoulder,
      rex::ui::VirtualKey::kNone, /* Guide has no VK */
      rex::ui::VirtualKey::kNone, /* Unknown */
      rex::ui::VirtualKey::kXInputPadA,
      rex::ui::VirtualKey::kXInputPadB,
      rex::ui::VirtualKey::kXInputPadX,
      rex::ui::VirtualKey::kXInputPadY,
      // 16 - Fake buttons generated from analog inputs
      rex::ui::VirtualKey::kXInputPadLTrigger,
      rex::ui::VirtualKey::kXInputPadRTrigger,
      // 18
      rex::ui::VirtualKey::kXInputPadLThumbUp,
      rex::ui::VirtualKey::kXInputPadLThumbDown,
      rex::ui::VirtualKey::kXInputPadLThumbRight,
      rex::ui::VirtualKey::kXInputPadLThumbLeft,
      rex::ui::VirtualKey::kXInputPadLThumbUpLeft,
      rex::ui::VirtualKey::kXInputPadLThumbUpRight,
      rex::ui::VirtualKey::kXInputPadLThumbDownRight,
      rex::ui::VirtualKey::kXInputPadLThumbDownLeft,
      // 26
      rex::ui::VirtualKey::kXInputPadRThumbUp,
      rex::ui::VirtualKey::kXInputPadRThumbDown,
      rex::ui::VirtualKey::kXInputPadRThumbRight,
      rex::ui::VirtualKey::kXInputPadRThumbLeft,
      rex::ui::VirtualKey::kXInputPadRThumbUpLeft,
      rex::ui::VirtualKey::kXInputPadRThumbUpRight,
      rex::ui::VirtualKey::kXInputPadRThumbDownRight,
      rex::ui::VirtualKey::kXInputPadRThumbDownLeft,
  };

  auto is_active = this->is_active();

  if (is_active) {
    QueueControllerUpdate();
  }

  auto guard = DrainAndLock();

  auto controller = FindController(id);
  if (!controller) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // If input is not active (e.g. due to a dialog overlay), force buttons to
  // "unpressed". The algorithm will automatically send UP events when
  // 'is_active()' goes low and DOWN events when it goes high again.
  const uint64_t curr_butts =
      is_active ? (static_cast<uint64_t>(static_cast<uint16_t>(controller->state.gamepad.buttons)) |
                   AnalogToKeyfield(controller->state.gamepad))
                : uint64_t(0);
  KeystrokeState& last = controller->keystroke;

  // Handle repeating
  auto guest_now = rex::chrono::Clock::QueryGuestUptimeMillis();
  static_assert(HID_SDL_REPEAT_DELAY >= HID_SDL_REPEAT_RATE);
  if (last.repeat_state == RepeatState::Waiting &&
      (last.repeat_time + HID_SDL_REPEAT_DELAY < guest_now)) {
    last.repeat_state = RepeatState::Repeating;
  }
  if (last.repeat_state == RepeatState::Repeating &&
      (last.repeat_time + HID_SDL_REPEAT_RATE < guest_now)) {
    last.repeat_time = guest_now;
    rex::ui::VirtualKey vk = kVkLookup.at(last.repeat_butt_idx);
    assert_true(vk != rex::ui::VirtualKey::kNone);
    out_keystroke->virtual_key = uint16_t(vk);
    out_keystroke->unicode = 0;
    // InputSystem stamps the guest user this device is assigned to.
    out_keystroke->user_index = 0;
    out_keystroke->hid_code = 0;
    out_keystroke->flags = X_INPUT_KEYSTROKE_KEYDOWN | X_INPUT_KEYSTROKE_REPEAT;
    return X_ERROR_SUCCESS;
  }

  auto butts_changed = curr_butts ^ last.buttons;
  if (!butts_changed) {
    return X_ERROR_EMPTY;
  }

  // First try to clear buttons with up events. This is to match xinput
  // behavior when transitioning thumb sticks, e.g. so that THUMB_UPLEFT is
  // up before THUMB_LEFT is down.
  for (auto [clear_pass, pass] = std::tuple{true, 0}; pass < 2; clear_pass = false, pass++) {
    for (uint8_t i = 0; i < uint8_t(std::size(kVkLookup)); i++) {
      auto fbutton = uint64_t(1) << i;
      if (!(butts_changed & fbutton)) {
        continue;
      }
      rex::ui::VirtualKey vk = kVkLookup.at(i);
      if (vk == rex::ui::VirtualKey::kNone) {
        continue;
      }

      out_keystroke->virtual_key = uint16_t(vk);
      out_keystroke->unicode = 0;
      out_keystroke->user_index = 0;
      out_keystroke->hid_code = 0;

      bool is_pressed = curr_butts & fbutton;
      if (clear_pass && !is_pressed) {
        // up
        out_keystroke->flags = X_INPUT_KEYSTROKE_KEYUP;
        last.buttons &= ~fbutton;
        last.repeat_state = RepeatState::Idle;
        return X_ERROR_SUCCESS;
      }
      if (!clear_pass && is_pressed) {
        // down
        out_keystroke->flags = X_INPUT_KEYSTROKE_KEYDOWN;
        last.buttons |= fbutton;
        last.repeat_state = RepeatState::Waiting;
        last.repeat_butt_idx = i;
        last.repeat_time = guest_now;
        return X_ERROR_SUCCESS;
      }
    }
  }
  return X_ERROR_EMPTY;
}

void SDLInputDriver::HandleEvent(const SDL_Event& event) {
  // This callback will likely run on the thread that posts the event, which
  // may be a dedicated thread SDL has created for the joystick subsystem.

  // Event queue should never be (this) full
  assert(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) < 0xFFFF);

  // The queue could grow up to 3.5MB since it is never polled.
  if (++sdl_events_unflushed_ > 64) {
    SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_FINGER_DOWN - 1);
    sdl_events_unflushed_ = 0;
  }

  // Buffer only - no controllers_mutex_ acquisition here.
  // This breaks the lock ordering inversion between controllers_mutex_ and
  // SDL's internal joystick lock that caused deadlocks.
  std::lock_guard<std::mutex> guard(event_queue_mutex_);
  pending_events_.push_back(event);
}

std::unique_lock<std::mutex> SDLInputDriver::DrainAndLock() {
  std::vector<SDL_Event> events;
  {
    std::lock_guard<std::mutex> guard(event_queue_mutex_);
    events.swap(pending_events_);
  }
  std::unique_lock<std::mutex> guard(controllers_mutex_);
  for (const auto& event : events) {
    ProcessEventLocked(event);
  }
  return guard;
}

void SDLInputDriver::ProcessEventLocked(const SDL_Event& event) {
  switch (event.type) {
    case SDL_EVENT_JOYSTICK_ADDED:
      OnJoystickDeviceAddedLocked(event);
      break;
    case SDL_EVENT_GAMEPAD_ADDED:
      OnControllerDeviceAddedLocked(event);
      break;
    case SDL_EVENT_GAMEPAD_REMOVED:
      OnControllerDeviceRemovedLocked(event);
      break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
      OnControllerDeviceAxisMotionLocked(event);
      break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
      OnControllerDeviceButtonChangedLocked(event);
      break;
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
      OnControllerDeviceSensorLocked(event);
      break;
    default:
      break;
  }
}

void SDLInputDriver::OnJoystickDeviceAddedLocked(const SDL_Event& event) {
  // Devices SDL cannot promote to a gamepad, such as some guitars and drum
  // kits, never reach the gamepad event and would otherwise vanish silently.
  const SDL_JoystickID id = event.jdevice.which;
  const char* name = SDL_GetJoystickNameForID(id);
  char guid_text[33] = {};
  SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), guid_text, static_cast<int>(sizeof(guid_text)));
  const bool is_gamepad = SDL_IsGamepad(id);
  REXLOG_INFO(
      "SDL JoystickAdded: \"{}\", VendorID(0x{:04X}), ProductID(0x{:04X}), GUID({}), "
      "HasGamepadMapping({})",
      name ? name : "?", SDL_GetJoystickVendorForID(id), SDL_GetJoystickProductForID(id), guid_text,
      is_gamepad);
  // Before the gamepad's event, which comes next: the mapping is read when it is opened (without one, SDL sends the
  // gamepad's event as the mapping is set).
  if (IsPs3Guitar(SDL_GetJoystickVendorForID(id), SDL_GetJoystickProductForID(id))) {
    MapPs3Guitar(id, guid_text);
    return;
  }
  if (!is_gamepad) {
    REXLOG_WARN(
        "SDL JoystickAdded: \"{}\" has no gamepad mapping, so it will not be usable. Add one to "
        "the file named by --hid_mappings_file.",
        name ? name : "?");
  }
}

namespace {

// gamepad_ignore names the controller: its serial, its GUID or its XInput slot (xinputN).
bool IgnoredController(std::string_view serial, std::string_view guid, int xinput_slot) {
  const std::string& list = REXCVAR_GET(gamepad_ignore);
  size_t start = 0;
  while (start <= list.size()) {
    size_t end = list.find(',', start);
    if (end == std::string::npos) {
      end = list.size();
    }
    std::string_view entry(list.data() + start, end - start);
    while (!entry.empty() && entry.front() == ' ') {
      entry.remove_prefix(1);
    }
    while (!entry.empty() && entry.back() == ' ') {
      entry.remove_suffix(1);
    }
    if (!entry.empty()) {
      if ((!serial.empty() && entry == serial) || entry == guid) {
        return true;
      }
      if (xinput_slot >= 0 && entry.size() == 7 && entry.substr(0, 6) == "xinput" &&
          entry[6] == char('0' + xinput_slot)) {
        return true;
      }
    }
    start = end + 1;
  }
  return false;
}

}  // namespace

void SDLInputDriver::OnControllerDeviceAddedLocked(const SDL_Event& event) {
  const auto controller = SDL_OpenGamepad(event.gdevice.which);
  if (!controller) {
    assert_always();
    return;
  }
  char guid_text[33] = {};
  SDL_GUIDToString(SDL_GetJoystickGUID(SDL_GetGamepadJoystick(controller)), guid_text,
                   static_cast<int>(sizeof(guid_text)));
  const SDL_JoystickType joy_type = SDL_GetJoystickType(SDL_GetGamepadJoystick(controller));
  const uint8_t subtype = GamepadSubType(controller);
  REXLOG_INFO(
      "SDL OnControllerDeviceAdded: \"{}\", "
      "JoystickType({}), "
      "GameControllerType({}), "
      "XInputSubType({} = 0x{:02X}), "
      "VendorID(0x{:04X}), "
      "ProductID(0x{:04X}), "
      "GUID({}), "
      "Serial({})",
      SDL_GetGamepadName(controller), JoystickTypeName(joy_type),
      static_cast<int>(SDL_GetGamepadType(controller)), XInputSubTypeName(subtype), subtype,
      SDL_GetGamepadVendor(controller), SDL_GetGamepadProduct(controller), guid_text,
      SDL_GetGamepadSerial(controller) ? SDL_GetGamepadSerial(controller) : "");

  // On Windows an XInput controller's player index is its XInput slot (until it is set below).
  const int xinput_slot = SDL_GetGamepadPlayerIndex(controller);
  {
    const char* id_serial = SDL_GetGamepadSerial(controller);
    if (IgnoredController(id_serial ? id_serial : "", guid_text, xinput_slot)) {
      REXLOG_INFO("SDL OnControllerDeviceAdded: \"{}\" (XInput slot {}) left alone (gamepad_ignore).",
                  SDL_GetGamepadName(controller), xinput_slot);
      SDL_CloseGamepad(controller);
      return;
    }
    if (xinput_slot >= 0) {
      REXLOG_INFO("SDL OnControllerDeviceAdded: XInput slot {} (xinput{} in gamepad_ignore).", xinput_slot,
                  xinput_slot);
    }
  }
  const bool gameinput_gamepad = IsGameInputGamepad(controller);
  if (gameinput_gamepad) {
    REXLOG_INFO("SDL OnControllerDeviceAdded: \"{}\" through GameInput: left out while another driver reads a "
                "controller of the same USB IDs (its twin), used otherwise.",
                SDL_GetGamepadName(controller));
  }

  // SDL_GetGamepadPlayerIndex is deliberately ignored: on Windows it reports
  // the XInput user index the OS assigned, which is unrelated to connection
  // order and leaves non-XInput pads unnumbered.
  ControllerState state = {};
  state.sdl = controller;
  state.id = AllocateDeviceId();
  state.gameinput_gamepad = gameinput_gamepad;
  state.state_changed = true;  // XInput starts with packet_number = 1
  std::string remap_changes;
  const char* serial = SDL_GetGamepadSerial(controller);
  state.sources = RemapFor(SDL_GetGamepadType(controller), serial ? serial : "", guid_text, remap_changes);
  if (!remap_changes.empty()) {
    REXLOG_INFO("SDL OnControllerDeviceAdded: gamepad_remap for {} (gamepad_device_remap for this one included): {}",
                SDL_GetGamepadStringForType(SDL_GetGamepadType(controller)), remap_changes);
  }
  std::string song_changes;
  state.song_sources = SongSourcesFor(serial ? serial : "", guid_text, song_changes);
  if (!song_changes.empty()) {
    REXLOG_INFO("SDL OnControllerDeviceAdded: in a song on Guitar Hero III's layout (gamepad_song_binds): {}",
                song_changes);
  }
  UpdateXCapabilities(state);
  state.whammy = AxisCalibrationFor(REXCVAR_GET(gamepad_whammy_calibration), serial ? serial : "", guid_text);
  state.tilt = AxisCalibrationFor(REXCVAR_GET(gamepad_tilt_calibration), serial ? serial : "", guid_text);
  if (state.tilt.axis >= 0) {
    REXLOG_INFO("SDL OnControllerDeviceAdded: tilt calibrated (gamepad_tilt_calibration): source {}, {} at rest, {} "
                "tilted.",
                state.tilt.axis, state.tilt.rest, state.tilt.full);
    if (state.tilt.axis >= kAccelSource && state.tilt.axis < kGipTiltSource &&
        !SDL_SetGamepadSensorEnabled(controller, SDL_SENSOR_ACCEL, true)) {
      REXLOG_WARN("SDL OnControllerDeviceAdded: the accelerometer did not start: {}", SDL_GetError());
    }
  }
  if (state.whammy.axis >= 0) {
    state.state.gamepad.thumb_rx = INT16_MIN;
    REXLOG_INFO("SDL OnControllerDeviceAdded: whammy bar calibrated (gamepad_whammy_calibration): SDL axis {}, {} at "
                "rest, {} all the way.",
                state.whammy.axis, state.whammy.rest, state.whammy.full);
  } else if (IsPs3Guitar(SDL_GetGamepadVendor(controller), SDL_GetGamepadProduct(controller))) {
    state.whammy = kPs3GuitarWhammy;
    state.state.gamepad.thumb_rx = INT16_MIN;
  } else if (joy_type == SDL_JOYSTICK_TYPE_GUITAR && REXCVAR_GET(guitar_whammy_rest)) {
    state.whammy_unknown = true;
    state.state.gamepad.thumb_rx = INT16_MIN;
  }
  if (IsGameInputRockBandGuitar(controller)) {
    // Played as an Xbox 360 guitar: its tilt as the right stick's Y (the report's byte, or SDL's button without this
    // driver's GameInput), its right shoulder, pickup selector and lower frets' trigger left out.
    state.gip_guitar = true;
    if (state.tilt.axis < 0) {
      state.tilt = kGipGuitarTilt;
    }
    if (state.tilt.axis == kGipTiltSource) {
      state.gip_device = gameinput::OpenDevice(SDL_GetGamepadPath(controller));
    }
    const std::optional<uint8_t> tilt = gameinput::ReadGuitarTilt(state.gip_device);
    REXLOG_INFO("SDL OnControllerDeviceAdded: an Xbox One guitar read through GameInput: its tilt as the right "
                "stick's Y ({}), its right shoulder (SDL's tilt), pickup selector and lower frets' trigger left out.",
                state.gip_device ? fmt::format("its report's byte, 0x{:02X} now, from 0x{:02X} level to 0x{:02X} tilted",
                                               tilt.value_or(0), state.tilt.rest, state.tilt.full)
                : state.tilt.axis == kGipTiltSource ? std::string("SDL's tilt button: the GameInput device was not found")
                                                    : std::string("gamepad_tilt_calibration's source"));
  }
  // A PlayStation 2 guitar through a USB adapter: its D-pad's left already held as it connects (or pressed within
  // kDpadLeftStuckWindow, as the adapter's first reports arrive: OnControllerDeviceButtonChangedLocked).
  state.added_at = std::chrono::steady_clock::now();
  if (SDL_GetGamepadButton(controller, SDL_GAMEPAD_BUTTON_DPAD_LEFT)) {
    state.dpad_left_checked = true;
    state.dpad_left_stuck = true;
    REXLOG_INFO("SDL OnControllerDeviceAdded: its D-pad's left is held as it connects (a PlayStation 2 guitar through "
                "an adapter holds it at all times): left out until it is let go.");
  }
  controllers_.push_back(state);

  const int ordinal = static_cast<int>(controllers_.size()) - 1;
  SDL_SetGamepadPlayerIndex(controller, ordinal);

  REXLOG_INFO("SDL OnControllerDeviceAdded: connection order {}, device {}.", ordinal,
              static_cast<uint64_t>(state.id));
  const char* mapping = SDL_GetGamepadMapping(controller);
  REXLOG_INFO("SDL Controller {}: {}", ordinal, mapping ? mapping : "<none>");
}

void SDLInputDriver::OnControllerDeviceRemovedLocked(const SDL_Event& event) {
  auto idx = GetControllerIndexFromInstanceID(event.gdevice.which);
  if (!idx) {
    // Expected when the pad was never opened, e.g. it had no gamepad mapping.
    REXLOG_WARN("SDL OnControllerDeviceRemoved: Ignored, instance_id({}) not in use.",
                event.gdevice.which);
    return;
  }
  SDL_Gamepad* removed = controllers_.at(*idx).sdl;
  const char* removed_name = SDL_GetGamepadName(removed);
  char removed_guid[33] = {};
  SDL_GUIDToString(SDL_GetJoystickGUID(SDL_GetGamepadJoystick(removed)), removed_guid,
                   static_cast<int>(sizeof(removed_guid)));
  REXLOG_INFO("SDL OnControllerDeviceRemoved: \"{}\", GUID({}).", removed_name ? removed_name : "?",
              removed_guid);
  if (controllers_.at(*idx).gip_guitar) {
    LogGipTiltRange(controllers_.at(*idx), "when it was removed");
  }
  gameinput::CloseDevice(controllers_.at(*idx).gip_device);
  SDL_CloseGamepad(removed);
  controllers_.erase(controllers_.begin() + static_cast<ptrdiff_t>(*idx));

  // LEDs only. Guest user assignment does not shift, because InputSystem holds
  // each device's ordinal.
  for (size_t i = 0; i < controllers_.size(); i++) {
    SDL_SetGamepadPlayerIndex(controllers_[i].sdl, static_cast<int>(i));
  }
  REXLOG_INFO("SDL OnControllerDeviceRemoved: {} device(s) remain.", controllers_.size());
}

void SDLInputDriver::OnControllerDeviceAxisMotionLocked(const SDL_Event& event) {
  auto idx = GetControllerIndexFromInstanceID(event.gaxis.which);
  if (!idx) {
    // The pad can be removed between the event being posted and drained.
    return;
  }
  auto& controller = controllers_.at(*idx);
  auto& pad = controller.state.gamepad;
  if (controller.whammy.axis == event.gaxis.axis) {
    pad.thumb_rx = CalibratedWhammy(controller.whammy, event.gaxis.value);
  }
  if (controller.tilt.axis == event.gaxis.axis) {
    pad.thumb_ry = CalibratedTilt(controller.tilt, event.gaxis.value);
  }
  switch (event.gaxis.axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
      pad.thumb_lx = event.gaxis.value;
      break;
    case SDL_GAMEPAD_AXIS_LEFTY:
      pad.thumb_ly = ~event.gaxis.value;
      break;
    case SDL_GAMEPAD_AXIS_RIGHTX:
      if (controller.whammy.axis >= 0) {
        break;  // the calibrated bar's, above
      }
      if (controller.right_x_rest == RightXRest::kUnknown &&
          (controller.right_x_still_since == std::chrono::steady_clock::time_point{} ||
           std::abs(event.gaxis.value - controller.right_x_still_value) > kStillReach)) {
        controller.right_x_still_value = event.gaxis.value;
        controller.right_x_still_since = std::chrono::steady_clock::now();
      }
      if (controller.whammy_unknown) {
        if (event.gaxis.value == 0) {
          break;
        }
        controller.whammy_unknown = false;
        REXLOG_INFO("SDL: device {}'s whammy bar reported its first position, {}.",
                    static_cast<uint64_t>(controller.id), event.gaxis.value);
      }
      pad.thumb_rx = event.gaxis.value;
      break;
    case SDL_GAMEPAD_AXIS_RIGHTY:
      if (controller.tilt.axis >= 0) {
        break;  // the calibrated tilt's, above
      }
      pad.thumb_ry = ~event.gaxis.value;
      break;
    // The triggers go through gamepad_remap, like the buttons.
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
      if (controller.gip_guitar) {
        break;  // its lower frets held, which also press their frets: an Xbox 360 guitar has no trigger
      }
      controller.physical_triggers[0] = static_cast<uint8_t>(event.gaxis.value >> 7);
      ApplyRemap(controller);
      break;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
      controller.physical_triggers[1] = static_cast<uint8_t>(event.gaxis.value >> 7);
      ApplyRemap(controller);
      break;
    default:
      assert_always();
      break;
  }
  controller.state_changed = true;
}

void SDLInputDriver::OnControllerDeviceSensorLocked(const SDL_Event& event) {
  auto idx = GetControllerIndexFromInstanceID(event.gsensor.which);
  if (!idx) {
    return;
  }
  auto& controller = controllers_.at(*idx);
  const int source = controller.tilt.axis - kAccelSource;
  if (source < 0 || source > 2 || event.gsensor.sensor != SDL_SENSOR_ACCEL) {
    return;
  }
  const int16_t tilt =
      CalibratedTilt(controller.tilt, static_cast<int32_t>(std::lround(event.gsensor.data[source] * 1000.0f)));
  if (static_cast<int16_t>(controller.state.gamepad.thumb_ry) != tilt) {
    controller.state.gamepad.thumb_ry = tilt;
    controller.state_changed = true;
  }
}

// How soon after a controller is added its D-pad's left, pressed, counts as held from its connection: the time a USB
// adapter takes to send its first reports.
constexpr auto kDpadLeftStuckWindow = std::chrono::seconds(2);

void SDLInputDriver::OnControllerDeviceButtonChangedLocked(const SDL_Event& event) {
  auto idx = GetControllerIndexFromInstanceID(event.gbutton.which);
  if (!idx) {
    // The pad can be removed between the event being posted and drained.
    return;
  }
  auto& controller = controllers_.at(*idx);

  if (event.gbutton.button >= SDL_GAMEPAD_BUTTON_COUNT) {
    // A newer SDL Version may have added new buttons.
    REXLOG_INFO("SDL HID: Unknown button was pressed: {}.", event.gbutton.button);
    return;
  }
  // An Xbox One guitar's right shoulder is SDL's tilt, on or off: the tilt's own (the report's byte) when this driver
  // reads it, else the right stick's Y all the way while it is on.
  if (controller.gip_guitar && event.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
    if (!controller.gip_device && controller.tilt.axis == kGipTiltSource) {
      controller.state.gamepad.thumb_ry = event.gbutton.down ? 32767 : 0;
      controller.state_changed = true;
    }
    return;
  }
  // The D-pad's left held since the controller connected (a PlayStation 2 guitar through a USB adapter, which holds it at
  // all times; a controller is not connected with its D-pad held): left out until it is let go.
  if (event.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT) {
    if (event.gbutton.down && !controller.dpad_left_checked &&
        std::chrono::steady_clock::now() - controller.added_at < kDpadLeftStuckWindow) {
      controller.dpad_left_stuck = true;
      REXLOG_INFO("SDL: \"{}\": its D-pad's left is held from its connection (a PlayStation 2 guitar through an "
                  "adapter holds it at all times): left out until it is let go.",
                  SDL_GetGamepadName(controller.sdl));
    }
    controller.dpad_left_checked = true;
    if (controller.dpad_left_stuck) {
      if (event.gbutton.down) {
        return;
      }
      controller.dpad_left_stuck = false;
      REXLOG_INFO("SDL: \"{}\": its D-pad's left let go: read again.", SDL_GetGamepadName(controller.sdl));
    }
  }
  // The controller's own button; the guest's follow from gamepad_remap (the standard layout by default).
  if (event.gbutton.down) {
    controller.physical_buttons |= Bit(event.gbutton.button);
  } else {
    controller.physical_buttons &= ~Bit(event.gbutton.button);
  }
  ApplyRemap(controller);
  controller.state_changed = true;
}

void SDLInputDriver::ApplyRemap(ControllerState& state) {
  static_assert(SDL_GAMEPAD_BUTTON_COUNT <= kInputLeftTrigger);
  auto pressed = [&state](uint64_t sources) {
    return (sources & state.physical_buttons) != 0 ||
           ((sources & Bit(kInputLeftTrigger)) && state.physical_triggers[0] > HID_SDL_TRIGG_THRES) ||
           ((sources & Bit(kInputRightTrigger)) && state.physical_triggers[1] > HID_SDL_TRIGG_THRES);
  };
  // An analog trigger keeps its travel; a button on a trigger pulls it all the way.
  auto trigger = [&state](uint64_t sources) {
    uint8_t value = 0;
    if (sources & Bit(kInputLeftTrigger)) value = std::max(value, state.physical_triggers[0]);
    if (sources & Bit(kInputRightTrigger)) value = std::max(value, state.physical_triggers[1]);
    if (sources & state.physical_buttons) value = 0xFF;
    return value;
  };

  // The D-pad is not remapped.
  uint16_t buttons = 0;
  constexpr std::pair<int, uint16_t> kDpad[] = {{SDL_GAMEPAD_BUTTON_DPAD_UP, X_INPUT_GAMEPAD_DPAD_UP},
                                                {SDL_GAMEPAD_BUTTON_DPAD_DOWN, X_INPUT_GAMEPAD_DPAD_DOWN},
                                                {SDL_GAMEPAD_BUTTON_DPAD_LEFT, X_INPUT_GAMEPAD_DPAD_LEFT},
                                                {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, X_INPUT_GAMEPAD_DPAD_RIGHT}};
  for (auto [input, button] : kDpad) {
    if (state.physical_buttons & Bit(input)) {
      buttons |= button;
    }
  }
  for (int c = 0; c < kRemapControls; ++c) {
    if (kControlButtons[c] && pressed(state.sources[c])) {
      buttons |= kControlButtons[c];
    }
  }
  if (!REXCVAR_GET(guide_button)) {
    buttons &= ~uint16_t(X_INPUT_GAMEPAD_GUIDE);
  }
  state.state.gamepad.buttons = buttons;
  state.state.gamepad.left_trigger = trigger(state.sources[kLT]);
  state.state.gamepad.right_trigger = trigger(state.sources[kRT]);
}

X_INPUT_GAMEPAD SDLInputDriver::SongGamepad(const ControllerState& state) {
  // A stick's push: its distance from the centre past a sixth (a stick's drift), 0 to 1.
  auto stick = [&state](bool right) {
    const double x = right ? state.state.gamepad.thumb_rx : state.state.gamepad.thumb_lx;
    const double y = right ? state.state.gamepad.thumb_ry : state.state.gamepad.thumb_ly;
    constexpr double kDeadZone = 0.16;
    const double push = std::min(1.0, std::sqrt(x * x + y * y) / 32767.0);
    return std::max(0.0, (push - kDeadZone) / (1.0 - kDeadZone));
  };
  // How far the inputs of `sources` are pressed, 0 to 1: a button all or nothing.
  auto travel = [&](uint64_t sources) {
    double t = (sources & state.physical_buttons) != 0 ? 1.0 : 0.0;
    if (sources & Bit(kInputLeftTrigger)) t = std::max(t, state.physical_triggers[0] / 255.0);
    if (sources & Bit(kInputRightTrigger)) t = std::max(t, state.physical_triggers[1] / 255.0);
    if (sources & Bit(kInputLeftStick)) t = std::max(t, stick(false));
    if (sources & Bit(kInputRightStick)) t = std::max(t, stick(true));
    return t;
  };
  // Pressed: a button; a trigger past the threshold the rest of the driver uses; a stick past half way.
  auto pressed = [&](uint64_t sources) {
    return (sources & state.physical_buttons) != 0 ||
           ((sources & Bit(kInputLeftTrigger)) && state.physical_triggers[0] > HID_SDL_TRIGG_THRES) ||
           ((sources & Bit(kInputRightTrigger)) && state.physical_triggers[1] > HID_SDL_TRIGG_THRES) ||
           ((sources & Bit(kInputLeftStick)) && stick(false) > 0.5) ||
           ((sources & Bit(kInputRightStick)) && stick(true) > 0.5);
  };
  const auto& song = state.song_sources;
  X_INPUT_GAMEPAD pad = {};
  uint16_t buttons = 0;
  // Start, for the pause menu, where the menus have it.
  if ((state.sources[kStart] & state.physical_buttons) != 0) buttons |= X_INPUT_GAMEPAD_START;
  if (pressed(song[kRed])) buttons |= X_INPUT_GAMEPAD_LEFT_SHOULDER;
  if (pressed(song[kYellow])) buttons |= X_INPUT_GAMEPAD_RIGHT_SHOULDER;
  if (pressed(song[kOrange])) buttons |= X_INPUT_GAMEPAD_A;
  if (pressed(song[kOpen])) buttons |= X_INPUT_GAMEPAD_B;
  if (pressed(song[kStar])) buttons |= X_INPUT_GAMEPAD_BACK;
  pad.buttons = buttons;
  pad.left_trigger = pressed(song[kGreen]) ? 0xFF : 0;
  pad.right_trigger = pressed(song[kBlue]) ? 0xFF : 0;
  // The whammy bar on the right stick, the left one at rest. Guitar Hero III's code takes the bar from the left stick
  // when its length is above 0, else from the right one, and whammying from either axis of that stick moving: a stick
  // of the bar's goes as it is (X and Y, the one pushed furthest), a button or a trigger as the X's travel. At rest a
  // stick is at the game's own centre: it reads an axis as a byte, (x + 32767) >> 8 and (32767 - y) >> 8, so XInput's
  // 0 is 127, one short of its 128, and a left stick at 0 had a length (about 0.01) that took the bar from it: the
  // whammy bar never moved (Gustavo's test; the game's dead zone for a guitar's sticks is none).
  constexpr int16_t kCentreX = 1;
  constexpr int16_t kCentreY = -1;
  pad.thumb_lx = pad.thumb_rx = kCentreX;
  pad.thumb_ly = pad.thumb_ry = kCentreY;
  double best = travel(song[kWhammy] & ~(Bit(kInputLeftStick) | Bit(kInputRightStick)));
  if (best > 0.0) {
    pad.thumb_rx = static_cast<int16_t>(std::max<long>(kCentreX, std::lround(best * 32767.0)));
  }
  for (bool right : {false, true}) {
    if (!(song[kWhammy] & Bit(right ? kInputRightStick : kInputLeftStick))) {
      continue;
    }
    const double push = stick(right);
    if (push > 0.0 && push >= best) {
      best = push;
      pad.thumb_rx = right ? state.state.gamepad.thumb_rx : state.state.gamepad.thumb_lx;
      pad.thumb_ry = right ? state.state.gamepad.thumb_ry : state.state.gamepad.thumb_ly;
    }
  }
  return pad;
}

void SDLInputDriver::PollGipTilt(ControllerState& state) {
  const std::optional<uint8_t> raw = gameinput::ReadGuitarTilt(state.gip_device);
  if (!raw) {
    return;
  }
  // The range seen, logged as it widens by a sixteenth, so that a player's log tells where this guitar's tilt rests
  // and how far it goes.
  if (!state.gip_tilt_seen) {
    state.gip_tilt_seen = true;
    state.gip_tilt_low = state.gip_tilt_high = *raw;
    state.gip_tilt_logged_low = state.gip_tilt_logged_high = *raw;
    REXLOG_INFO("SDL: device {}'s tilt (its GameInput report's byte) first read 0x{:02X}.",
                static_cast<uint64_t>(state.id), *raw);
  } else {
    state.gip_tilt_low = std::min(state.gip_tilt_low, *raw);
    state.gip_tilt_high = std::max(state.gip_tilt_high, *raw);
    if (state.gip_tilt_logged_low - state.gip_tilt_low >= 0x10 ||
        state.gip_tilt_high - state.gip_tilt_logged_high >= 0x10) {
      LogGipTiltRange(state, "so far");
    }
  }
  const int16_t tilt = CalibratedTilt(state.tilt, *raw);
  if (static_cast<int16_t>(state.state.gamepad.thumb_ry) != tilt) {
    state.state.gamepad.thumb_ry = tilt;
    state.state_changed = true;
  }
}

void SDLInputDriver::LogGipTiltRange(ControllerState& state, const char* when) {
  if (!state.gip_tilt_seen) {
    REXLOG_INFO("SDL: device {}'s tilt: no GameInput reading {}.", static_cast<uint64_t>(state.id), when);
    return;
  }
  REXLOG_INFO("SDL: device {}'s tilt read 0x{:02X} to 0x{:02X} {} (the right stick's Y all the way from 0x{:02X}).",
              static_cast<uint64_t>(state.id), state.gip_tilt_low, state.gip_tilt_high, when,
              state.tilt.rest + (state.tilt.full - state.tilt.rest) * 4 / 5);
  state.gip_tilt_logged_low = state.gip_tilt_low;
  state.gip_tilt_logged_high = state.gip_tilt_high;
}

std::optional<size_t> SDLInputDriver::GetControllerIndexFromInstanceID(SDL_JoystickID instance_id) {
  // Loop through our controllers and try to match the given ID.
  for (size_t i = 0; i < controllers_.size(); i++) {
    auto controller = controllers_.at(i).sdl;
    auto joystick = SDL_GetGamepadJoystick(controller);
    assert(joystick);
    auto joy_instance_id = SDL_GetJoystickID(joystick);
    assert(joy_instance_id >= 0);
    if (joy_instance_id == instance_id) {
      return i;
    }
  }
  return std::nullopt;
}

SDLInputDriver::ControllerState* SDLInputDriver::FindController(DeviceId id) {
  if (id == DeviceId::kInvalid) {
    return nullptr;
  }
  for (auto& controller : controllers_) {
    if (controller.id == id) {
      return &controller;
    }
  }
  return nullptr;
}

DeviceId SDLInputDriver::AllocateDeviceId() {
  return static_cast<DeviceId>(next_device_id_++);
}

bool SDLInputDriver::TestSDLVersion() const {
  REXLOG_DEBUG("SDL: Using version {}.{}.{}", SDL_MAJOR_VERSION, SDL_MINOR_VERSION,
               SDL_MICRO_VERSION);
  return true;
}

void SDLInputDriver::UpdateXCapabilities(ControllerState& state) {
  assert(state.sdl);
  uint16_t cap_flags = 0x0;

  // The RAWINPUT driver combines and enhances input from different APIs. For
  // details, see `SDL_rawinputjoystick.c`. This correlation however has latency
  // which might confuse games calling `GetCapabilities()` (The power level is
  // only available after the controller has been "touched"). Generally that
  // should not be a problem, when in doubt disable the RAWINPUT driver via hint
  // (env var).

  SDL_Joystick* joystick = SDL_GetGamepadJoystick(state.sdl);
  if (SDL_GetJoystickConnectionState(joystick) == SDL_JOYSTICK_CONNECTION_WIRELESS) {
    cap_flags |= X_INPUT_CAPS_WIRELESS;
  } else {
    // Backends leaving the connection state UNKNOWN still report power.
    const SDL_PowerState power_state = SDL_GetJoystickPowerInfo(joystick, nullptr);
    if (power_state == SDL_POWERSTATE_ON_BATTERY || power_state == SDL_POWERSTATE_CHARGING ||
        power_state == SDL_POWERSTATE_CHARGED) {
      cap_flags |= X_INPUT_CAPS_WIRELESS;
    }
  }

  // Check if all navigational buttons are present
  static constexpr std::array<SDL_GamepadButton, 6> nav_buttons = {
      SDL_GAMEPAD_BUTTON_START,     SDL_GAMEPAD_BUTTON_BACK,      SDL_GAMEPAD_BUTTON_DPAD_UP,
      SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
  };
  for (auto it = nav_buttons.begin(); it < nav_buttons.end(); it++) {
    if (!SDL_GamepadHasButton(state.sdl, *it)) {
      cap_flags |= X_INPUT_CAPS_NO_NAVIGATION;
      break;
    }
  }

  auto& c = state.caps;
  c.type = XINPUT_DEVTYPE_GAMEPAD;
  c.sub_type = GamepadSubType(state.sdl);
  c.flags = cap_flags;
  c.gamepad.buttons = 0xF3FF | (REXCVAR_GET(guide_button) ? X_INPUT_GAMEPAD_GUIDE : 0x0);
  c.gamepad.left_trigger = 0xFF;
  c.gamepad.right_trigger = 0xFF;
  c.gamepad.thumb_lx = static_cast<int16_t>(0xFFFFu);
  c.gamepad.thumb_ly = static_cast<int16_t>(0xFFFFu);
  c.gamepad.thumb_rx = static_cast<int16_t>(0xFFFFu);
  c.gamepad.thumb_ry = static_cast<int16_t>(0xFFFFu);
  c.vibration.left_motor_speed = 0xFFFFu;
  c.vibration.right_motor_speed = 0xFFFFu;
}

void SDLInputDriver::QueueControllerUpdate() {
  // Pump SDL events to ensure controller state is up to date.
  bool is_queued = false;
  sdl_pumpevents_queued_.compare_exchange_strong(is_queued, true);
  if (!is_queued) {
    attached_window_->app_context().CallInUIThread([this]() {
      SDL_PumpEvents();
      sdl_pumpevents_queued_ = false;
    });
  }
}

// Check if the analog inputs exceed their thresholds to become a button press
// and build the bitfield.
inline uint64_t SDLInputDriver::AnalogToKeyfield(const X_INPUT_GAMEPAD& gamepad) const {
  uint64_t f = 0;

  f |= static_cast<uint64_t>(gamepad.left_trigger > HID_SDL_TRIGG_THRES) << 16;
  f |= static_cast<uint64_t>(gamepad.right_trigger > HID_SDL_TRIGG_THRES) << 17;

  auto thumb_x = static_cast<int16_t>(gamepad.thumb_lx);
  auto thumb_y = static_cast<int16_t>(gamepad.thumb_ly);
  for (size_t i = 0; i <= 8; i = i + 8) {
    uint64_t u = thumb_y > HID_SDL_THUMB_THRES;
    uint64_t d = thumb_y < ~HID_SDL_THUMB_THRES;
    uint64_t r = thumb_x > HID_SDL_THUMB_THRES;
    uint64_t l = thumb_x < ~HID_SDL_THUMB_THRES;
    if (u && l) {
      u = l = 0;
      f |= uint64_t(1) << (22 + i);
    }
    if (u && r) {
      u = r = 0;
      f |= uint64_t(1) << (23 + i);
    }
    if (d && r) {
      d = r = 0;
      f |= uint64_t(1) << (24 + i);
    }
    if (d && l) {
      d = l = 0;
      f |= uint64_t(1) << (25 + i);
    }
    f |= u << (18 + i);
    f |= d << (19 + i);
    f |= r << (20 + i);
    f |= l << (21 + i);

    thumb_x = static_cast<int16_t>(gamepad.thumb_rx);
    thumb_y = static_cast<int16_t>(gamepad.thumb_ry);
  }
  return f;
}

}  // namespace rex::input::sdl
