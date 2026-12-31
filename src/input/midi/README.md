# MIDI input on the recomp SDK

This backports native MIDI input to the input API used by the recomp branch. The standalone input/settings reader in `../sdl/midi_input.h/.cpp` comes from the current SDK MIDI implementation (commit c3c72f7e75bd7ef03ceacd20556466ce3b017ac8), with Rock Band layout parsing and corrected UTF-8 buffer sizing. The namespace is retained so the shared launcher can compile the same reader.

The SDK factory adds configured kits before window/input callbacks are attached. Nothing is opened or enumerated for an empty `midi_drums`; tool modes skip MIDI. The SDK owns each port and the bounded percussion state. A kit marked `with_keyboard` shares primary player zero with its menu keyboard; existing guitars keep independent player slots. That kit supplies the controller capabilities even when the keyboard was used last, and merged keyboard input is not transformed as a guitar's whammy bar.

The launcher owns user setup and saves the shared protocol. The game chooses a four-lane layout through its launcher profile, not by replacing the SDK input factory. Protocol example:

```toml
midi_drums_config_version = 1
midi_drums = "Alesis Nitro Max:layout=rock_band,49=blue,51=green,least=10"
```

The layout is read before note overrides, independent of their order. Unmarked kits retain the existing Guitar Hero default map. `off` retains a kit's assignments. Unknown/future schema versions do not open MIDI and leave other controllers available. Windows runtime builds embed `REX_INPUT_CAPABILITIES` so a launcher can check the real backend rather than infer support from a game version string.

Percussion uses positive Note On, a bounded pulse and an observed release between repeated hits; immediate/missing Note Off cannot hold a pad forever. State is cleared when input is blocked or re-enabled. Expired queued hits cannot displace a fresh hit. Velocity is a trigger threshold in this backport; pro/pressure accents and hotplug recovery are not implemented. The integrated RB2/GXNova setup was physically tested with an Alesis Nitro Max: drums solo, drums alongside a wired Xbox guitar, and guitar-only regression coverage. Long-session timing, other modules and multiple MIDI kits still need validation.

Tests live in `tests/unit/input/midi_*`. They use Catch2 like the other SDK tests, and can run without game files via `cmake -S tests/midi -B out/midi-tests`, build, then CTest. The standalone target also uses strict Clang warnings as errors.
