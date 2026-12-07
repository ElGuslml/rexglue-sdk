/**
 * @file        tests/unit/hid/sdl3_input_test.cpp
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "rex_test.h"

#include <vector>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_joystick.h>

#include <rex/driver.h>
#include <rex/driver_context.h>
#include <rex/driver_registration.h>
#include <rex/hid/input_driver.h>
#include <rex/logging/logger.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>
#include <rex/utility.h>

#include "base/driver_context.h"
#include "base/module_group.h"
#include "base/module_registration.h"

namespace {

class TrackingContext final : public rex::IDriverContext {
 public:
  rex::ISettingsRegistry& GetSettingsRegistry() override { return REX_SETTINGS(); }
  rex::ILogger& GetLogger() override { return REX_LOGGER(); }
  rex::Result<void> RunOnUIThread(rex::MoveOnlyFunction<void()> fn) override {
    fn();
    return rex::Ok();
  }
  void PostToUIThread(rex::MoveOnlyFunction<void()> fn) override {
    posted.push_back(std::move(fn));
  }

  void RunPosted() {
    std::vector<rex::MoveOnlyFunction<void()>> run;
    run.swap(posted);
    for (auto& fn : run) {
      fn();
    }
  }

  std::vector<rex::MoveOnlyFunction<void()>> posted;
};

struct Fixture {
  Fixture() {
    REQUIRE(group.Load("rexhid-sdl3").has_value());
    REQUIRE(group.Connect().has_value());
  }

  std::unique_ptr<rex::hid::IInputDriver> Create() {
    for (const rex::DriverRegistration* registration :
         rex::test::GetRegistrations(group, rex::DriverType::kInput)) {
      if (registration->name == "sdl3") {
        std::unique_ptr<rex::IDriver> driver = registration->create();
        return std::unique_ptr<rex::hid::IInputDriver>(
            static_cast<rex::hid::IInputDriver*>(driver.release()));
      }
    }
    return nullptr;
  }

  rex::ModuleGroup group;
};

}  // namespace

REX_TEST_CASE_METHOD(Fixture, "sdl3 devices are live after Initialize", "[hid][sdl3]") {
  auto driver = Create();
  REQUIRE(driver);
  TrackingContext context;
  const u64 before = driver->GetDeviceRevision();
  REQUIRE(driver->Initialize(context).has_value());
  CHECK(driver->GetDeviceRevision() > before);

  driver->Shutdown();
  context.RunPosted();
}

REX_TEST_CASE_METHOD(Fixture,
                     "mappings file setting is hid.sdl.mappings_file with alias from "
                     "hid.mappings_file",
                     "[hid][sdl3]") {
  auto driver = Create();
  REQUIRE(driver);
  rex::AppDriverContext context(REX_SETTINGS(), REX_LOGGER());
  REQUIRE(driver->Initialize(context).has_value());

  auto found = REX_SETTINGS().Find("hid.sdl.mappings_file");
  REQUIRE(found.has_value());
  REQUIRE(REX_SETTINGS()
              .SetText(rex::SettingLayer::kTitle, "hid.mappings_file", "pads.txt")
              .has_value());
  CHECK((*found)->GetText() == "pads.txt");

  driver->Shutdown();
}

REX_TEST_CASE_METHOD(Fixture, "sdl3 a pad read returns the state of the poll it makes",
                     "[hid][sdl3]") {
  auto driver = Create();
  REQUIRE(driver);
  TrackingContext context;
  REQUIRE(driver->Initialize(context).has_value());

  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
  desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  desc.button_mask = 0x7FFF;
  desc.axis_mask = 0x3F;
  desc.name = "virtual pad";
  const SDL_JoystickID instance = SDL_AttachVirtualJoystick(&desc);
  REQUIRE(instance != 0);
  SDL_Joystick* joystick = SDL_OpenJoystick(instance);
  REQUIRE(joystick != nullptr);

  std::vector<rex::hid::PadDevice> devices;
  for (int attempt = 0; attempt < 10 && devices.empty(); ++attempt) {
    context.RunPosted();
    driver->EnumerateDevices(devices);
  }
  REQUIRE(devices.size() == 1);
  const rex::hid::PadDeviceID id = devices[0].id;

  auto before = driver->GetDeviceState(id);
  REQUIRE(before.has_value());
  CHECK((before->buttons & rex::hid::kPadA) == 0);

  REQUIRE(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
  auto after = driver->GetDeviceState(id);
  REQUIRE(after.has_value());
  CHECK((after->buttons & rex::hid::kPadA) != 0);

  SDL_CloseJoystick(joystick);
  SDL_DetachVirtualJoystick(instance);
  driver->Shutdown();
  context.RunPosted();
}

REX_TEST_CASE_METHOD(Fixture, "sdl3 a press and release between two reads is a press",
                     "[hid][sdl3]") {
  auto driver = Create();
  REQUIRE(driver);
  TrackingContext context;
  REQUIRE(driver->Initialize(context).has_value());

  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
  desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  desc.button_mask = 0x7FFF;
  desc.axis_mask = 0x3F;
  desc.name = "virtual pad";
  const SDL_JoystickID instance = SDL_AttachVirtualJoystick(&desc);
  REQUIRE(instance != 0);
  SDL_Joystick* joystick = SDL_OpenJoystick(instance);
  REQUIRE(joystick != nullptr);

  std::vector<rex::hid::PadDevice> devices;
  for (int attempt = 0; attempt < 10 && devices.empty(); ++attempt) {
    context.RunPosted();
    driver->EnumerateDevices(devices);
  }
  REQUIRE(devices.size() == 1);
  const rex::hid::PadDeviceID id = devices[0].id;
  REQUIRE(driver->GetDeviceState(id).has_value());
  CHECK(driver->TakeDevicePresses(id) == 0);

  REQUIRE(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
  SDL_UpdateJoysticks();
  REQUIRE(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
  auto after = driver->GetDeviceState(id);
  REQUIRE(after.has_value());
  CHECK((after->buttons & rex::hid::kPadA) == 0);
  CHECK(driver->TakeDevicePresses(id) == rex::hid::kPadA);
  CHECK(driver->TakeDevicePresses(id) == 0);

  SDL_CloseJoystick(joystick);
  SDL_DetachVirtualJoystick(instance);
  driver->Shutdown();
  context.RunPosted();
}

namespace {

/** A virtual SDL gamepad, opened and found by the driver. */
struct VirtualPad {
  VirtualPad(rex::hid::IInputDriver& driver, TrackingContext& context) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.button_mask = 0x7FFF;
    desc.axis_mask = 0x3F;
    desc.name = "virtual pad";
    instance = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(instance != 0);
    joystick = SDL_OpenJoystick(instance);
    REQUIRE(joystick != nullptr);
    std::vector<rex::hid::PadDevice> devices;
    for (int attempt = 0; attempt < 10 && devices.empty(); ++attempt) {
      context.RunPosted();
      driver.EnumerateDevices(devices);
    }
    REQUIRE(devices.size() == 1);
    id = devices[0].id;
  }

  ~VirtualPad() {
    SDL_CloseJoystick(joystick);
    SDL_DetachVirtualJoystick(instance);
  }

  SDL_JoystickID instance = 0;
  SDL_Joystick* joystick = nullptr;
  rex::hid::PadDeviceID id;
};

void SetRemap(const char* text) {
  REQUIRE(REX_SETTINGS().SetText(rex::SettingLayer::kTitle, "hid.sdl.gamepad_remap", text));
}

}  // namespace

REX_TEST_CASE_METHOD(Fixture, "sdl3 hid.sdl.gamepad_remap moves buttons to other controls",
                     "[hid][sdl3]") {
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
  SetRemap("*:a=east,b=south|north,x=,y=;ps5:a=west");
  auto driver = Create();
  REQUIRE(driver);
  TrackingContext context;
  REQUIRE(driver->Initialize(context).has_value());
  {
    VirtualPad pad(*driver, context);
    const auto buttons = [&] {
      auto state = driver->GetDeviceState(pad.id);
      REQUIRE(state.has_value());
      return state->buttons;
    };
    CHECK(buttons() == 0);

    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK(buttons() == rex::hid::kPadB);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_NORTH, true));
    CHECK(buttons() == rex::hid::kPadB);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
    CHECK(buttons() == rex::hid::kPadB);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_NORTH, false));
    CHECK(buttons() == 0);
    CHECK(driver->TakeDevicePresses(pad.id) == rex::hid::kPadB);

    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_EAST, true));
    CHECK(buttons() == rex::hid::kPadA);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_EAST, false));
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_WEST, true));
    CHECK(buttons() == 0);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_WEST, false));
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_DPAD_UP, true));
    CHECK(buttons() == rex::hid::kPadDPadUp);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_DPAD_UP, false));

    // A change applies to the pads already connected.
    SetRemap("");
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK(buttons() == rex::hid::kPadA);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
    CHECK(buttons() == 0);
  }
  SetRemap("");
  driver->Shutdown();
  context.RunPosted();
}

REX_TEST_CASE_METHOD(Fixture, "sdl3 hid.sdl.gamepad_remap puts buttons and triggers on each other",
                     "[hid][sdl3]") {
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
  SetRemap("*:lt=north,y=rt");
  auto driver = Create();
  REQUIRE(driver);
  TrackingContext context;
  REQUIRE(driver->Initialize(context).has_value());
  {
    VirtualPad pad(*driver, context);
    const auto read = [&] {
      auto state = driver->GetDeviceState(pad.id);
      REQUIRE(state.has_value());
      return *state;
    };
    REQUIRE(SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768));
    REQUIRE(SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768));
    rex::hid::PadState state = read();
    CHECK(state.buttons == 0);
    CHECK(state.left_trigger == 0);

    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_NORTH, true));
    state = read();
    CHECK(state.buttons == 0);
    CHECK(state.left_trigger == 0xFF);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_NORTH, false));

    REQUIRE(SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767));
    state = read();
    CHECK(state.buttons == rex::hid::kPadY);
    CHECK(state.right_trigger == 0xFF);
    CHECK(state.left_trigger == 0);
    CHECK(driver->TakeDevicePresses(pad.id) == rex::hid::kPadY);
  }
  SetRemap("");
  driver->Shutdown();
  context.RunPosted();
}
