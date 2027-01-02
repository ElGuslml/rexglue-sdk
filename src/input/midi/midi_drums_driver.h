#pragma once
namespace rex::input {
class InputSystem;
// Called by the SDK factory before window/callback attachment; tool modes skip it.
void AddMidiDrumsDrivers(InputSystem* input);
}  // namespace rex::input
