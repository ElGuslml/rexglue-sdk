#pragma once
/**
 * @file        rex/input/device.h
 * @brief       Input device identity shared by drivers and device assignment.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <cstdint>
#include <string>

namespace rex::input {

constexpr uint32_t kMaxGuestUsers = 4;

/// Driver-scoped device handle. Never reused within a process run, so a handle
/// that outlives its device resolves to nothing rather than aliasing whichever
/// device took the freed slot.
enum class DeviceId : uint64_t { kInvalid = 0 };

/// The kind of gamepad a device is, for a game's button prompts: SDL's gamepad type (SDL_GamepadType, in its order)
/// for SDL's pads, which follows the controller behind Steam Input's virtual pads too; kUnknown for the other
/// drivers' devices (XInput's, the keyboard's pad, the NOP stand-in).
enum class GamepadType : uint8_t {
  kUnknown,
  kStandard,
  kXbox360,
  kXboxOne,
  kPS3,
  kPS4,
  kPS5,
  kSwitchPro,
  kJoyConLeft,
  kJoyConRight,
  kJoyConPair,
  kGameCube,
};

struct DeviceInfo {
  DeviceId id = DeviceId::kInvalid;
  uint32_t ordinal = 0;  // connection order, assigned by InputSystem
  std::string name;
  std::string guid;
  std::string serial;  // the controller's own, when its driver has one (SDL's HIDAPI pads)
  uint8_t subtype = 0x01;  // XINPUT_DEVSUBTYPE_*
  GamepadType gamepad_type = GamepadType::kUnknown;
  bool synthetic = false;  // keyboard/mouse emulation or the NOP stand-in
  bool with_keyboard = false;  // a MIDI kit shares player one with its menu keyboard
  bool keyboard = false;   // the keyboard's pad (the MnK driver's emulated controller), synthetic too
  // Its right stick's X axis is a whammy bar already, -32768 at rest: calibrated (gamepad_whammy_calibration), or a
  // gamepad's found resting there (a guitar that reports itself as a gamepad). Not folded as a stick's
  // (gamepad_whammy_rest).
  bool whammy_bar = false;
};

}  // namespace rex::input
