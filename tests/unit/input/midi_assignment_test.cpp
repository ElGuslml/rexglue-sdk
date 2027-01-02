#include <catch2/catch_test_macros.hpp>
#include <rex/input/device_assignment.h>

namespace {
using namespace rex::input;
DeviceInfo Device(uint64_t id, uint32_t ordinal) {
  DeviceInfo device;
  device.id = static_cast<DeviceId>(id);
  device.ordinal = ordinal;
  return device;
}
}  // namespace

TEST_CASE("MIDI kit keeps its keyboard while guitars remain independent", "[input][midi]") {
  auto guitar = Device(1, 0);
  auto drums = Device(2, 1);
  drums.with_keyboard = true;
  auto second_guitar = Device(3, 2);
  auto keyboard = Device(4, UINT32_MAX);
  keyboard.synthetic = true;
  keyboard.keyboard = true;
  SlotAssignment assignment;
  assignment.OnDevicesChanged({guitar, drums, second_guitar, keyboard});
  std::vector<DeviceId> devices;
  assignment.DevicesForUser(0, devices);
  CHECK(devices == std::vector<DeviceId>{drums.id, keyboard.id});
  assignment.DevicesForUser(1, devices);
  CHECK(devices == std::vector<DeviceId>{guitar.id});
  assignment.DevicesForUser(2, devices);
  CHECK(devices == std::vector<DeviceId>{second_guitar.id});
  // No MIDI marker: existing ordinal and keyboard behavior is unchanged.
  drums.with_keyboard = false;
  assignment.OnDevicesChanged({guitar, drums, second_guitar, keyboard});
  assignment.DevicesForUser(0, devices);
  CHECK(devices == std::vector<DeviceId>{guitar.id, keyboard.id});
  assignment.DevicesForUser(1, devices);
  CHECK(devices == std::vector<DeviceId>{drums.id});
}
