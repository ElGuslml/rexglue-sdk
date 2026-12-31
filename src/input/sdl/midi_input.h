/**
 * @file        hid/sdl3/midi_input.h
 * @brief       MIDI inputs and what each note of a drum kit plays
 *
 * An electronic drum kit's module is a MIDI input: each hit is a note, its number the piece and its
 * velocity (1 to 127) the strength. Without the SDK's other libraries and without SDL: a launcher
 * compiles this file too, for its page of a kit's pieces. Windows (WinMM) only; elsewhere there are
 * no inputs.
 */

#pragma once

#define REX_MIDI_ROCK_BAND_KIT 1

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rex::hid::sdl3::midi {

/** What a note plays: a Guitar Hero kit's five pads and its pedal. */
enum Lane : uint8_t { kRed, kYellow, kBlue, kOrange, kGreen, kKick, kLanes, kNoLane = kLanes };

/** The lane of each note, 0 to 127. */
using NoteLanes = std::array<Lane, 128>;

/**
 * General MIDI's numbers as the usual modules send them (Alesis' Nitro, Surge, Command and Crimson
 * among them): snare red, hi-hat yellow, the first tom blue, the others green, crashes and ride
 * orange. The hi-hat's pedal and its splash play nothing.
 */
NoteLanes DefaultNoteLanes(bool rock_band = false);

/** The settings' name of a lane ("red", "kick"), "none" for kNoLane. */
std::string_view LaneName(Lane lane);

inline constexpr int kDefaultLeast = 10;

/** A kit as the setting has it: the input's name, its notes and the least velocity that counts. */
struct Kit {
  std::string input;
  bool rock_band = false; /**< Four-lane Rock Band layout; the default remains Guitar Hero. */
  bool on = true;         /**< Off, it keeps its notes and nothing plays it. */
  NoteLanes lanes = DefaultNoteLanes();
  int least = kDefaultLeast;
};

/**
 * Reads the setting's text: kits separated by ';', each an input's name and, after its last ':',
 * the notes that are not on their default lane, separated by commas ("Alesis
 * Nitro:45=blue,44=yellow, least=15"); "off" among them is a kit that is not played. A piece it
 * does not understand is left out.
 */
std::vector<Kit> ParseKits(std::string_view text);

/** The setting's text of the kits (ParseKits). */
std::string KitsText(const std::vector<Kit>& kits);

/** An input's name as the setting has it: without the characters that separate its parts. */
std::string SettingName(std::string_view input);

/**
 * The names of the inputs connected now, as Windows gives them (UTF-8, cut at 31 characters); a
 * second one of the same name has " #2" after it.
 */
std::vector<std::string> Inputs();

struct Hit {
  uint8_t note = 0;
  uint8_t velocity = 0;
};

/** An open input: its notes as they come. Not a copyable thing: Windows holds its address. */
class Input {
 public:
  Input();
  ~Input();
  Input(const Input&) = delete;
  Input& operator=(const Input&) = delete;

  /**
   * Opens the input of that name (Inputs, or SettingName of it).
   *
   * @param why Receives why not, in English, for a log.
   */
  bool Open(std::string_view name, std::string* why);
  void Close();
  bool IsOpen() const;
  /** The last Open failed because another program has the input. */
  bool InUse() const { return in_use_; }

  /** Takes the next hit (a note with a velocity), from one thread. False when there is none. */
  bool Take(Hit& hit);

  struct Port;

 private:
  std::unique_ptr<Port> port_;
  bool in_use_ = false;
};

}  // namespace rex::hid::sdl3::midi
