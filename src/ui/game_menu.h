/**
 * @file        ui/game_menu.h
 * @brief       A title's own menu: a panel at the window's right edge, opened by holding a button
 *              (IUISystem::SetGameMenu)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the feat/sdk-0.13 branch of ElGuslml/rexglue-sdk (RECOMP.md, change 142).
 */

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>

#include <rex/hid/input_system.h>
#include <rex/hid/pad.h>
#include <rex/setting.h>
#include <rex/types.h>
#include <rex/ui/game_menu.h>

namespace rex::ui {

class IUISystem;

/**
 * The title's menu (GameMenuConfig). Its button, held, opens a panel at the window's right edge:
 * the title's rows, a legend at the bottom, the game a little dimmed and still running beside it.
 *
 * The hold, on the title's reads of the pads (Filter, the input system's host filter, with the
 * invite card's and the quit prompt's): a press of the button that begins where the title's
 * condition allows is hidden from the title (HostFilterResult::hide). Let go before the time, the
 * title reads it pressed for a moment then (HostFilterResult::add: kHandBackMs and at least
 * kHandBackReads reads, a new packet number), so each screen keeps its use of the button, on the
 * release. Held for the time, the panel opens and the title never sees it. A card in the window's
 * bottom right corner shows the hold after kHoldCardDelay, its pill filling; it goes if the
 * condition stops allowing during the hold (the button then stays hidden until let go). Where the
 * title's hint allows, the card shows at rest too, its pill empty until the hold.
 *
 * The panel takes exclusive input: the title reads the pads at rest. Its controller input comes
 * through the same filter, from the title's reads (as the quit prompt's: reading the pads on the
 * UI thread could wait for a title thread that holds the input lock and waits for the UI thread):
 * the D-pad or the left stick moves (held, it repeats), A, left and right change, B, Start or the
 * menu's button close. The keyboard's arrows, Enter, Escape and Backspace work too, those that
 * the keyboard's pad does not play (it plays through the filter already), and the mouse.
 */
class GameMenu {
 public:
  /** What a press of the button that is let go before the time gives the title. */
  static constexpr auto kHandBackTime = std::chrono::milliseconds(60);
  static constexpr u32 kHandBackReads = 2;
  /** The hold's card shows after this long. */
  static constexpr auto kHoldCardDelay = std::chrono::milliseconds(300);
  /** How long a withheld press waits for the other buttons (GameMenuConfig::withheld). */
  static constexpr auto kTogetherTime = std::chrono::milliseconds(120);
  /** How long an opening waits for the title (GameMenuConfig::ready). */
  static constexpr auto kReadyTime = std::chrono::seconds(2);

  /**
   * @param enabled The setting that turns the menu off, read at each press; null for none.
   */
  GameMenu(IUISystem& ui, Setting<bool>* enabled);
  ~GameMenu();

  GameMenu(const GameMenu&) = delete;
  GameMenu& operator=(const GameMenu&) = delete;

  /**
   * Starts taking the title's reads (Filter). UI thread, when the window opens.
   *
   * @param input The input system, or null for none (the menu never opens then).
   */
  void Attach(rex::hid::IInputSystem* input);

  /** Forgets the window and its dialogs. UI thread, when it closes, after the filter is removed. */
  void Detach();

  /** Sets the menu; an empty build removes it, and an open panel closes. Any thread. */
  void Set(GameMenuConfig config);

  /** Reports whether the panel is open or opening. Any thread. */
  bool IsOpen() const;

  /** Opens the panel without its button. Any thread. */
  void Open(u32 user);

  /** Closes the panel at its next frame. Any thread. */
  void Close();

  /** Whether the button's press opens the panel, with no hold (GameMenuConfig::hold_seconds). */
  bool OpensAtPress() const;

  /**
   * The menu's buttons that nobody else may read now: withheld while they may still be pressed
   * together, held together, or the panel on its way.
   */
  u16 HeldBack(u32 user) const;

  /**
   * The host input filter's part (IInputSystem::HostInputFilter): the hold, and the panel's input
   * while it shows. On the title's reading thread with the input lock held.
   *
   * @param user_busy This user's input is another panel's: no hold, but the title's hint stays.
   */
  rex::hid::IInputSystem::HostFilterResult Filter(u32 user, const rex::hid::PadState& state,
                                                  bool blocked, bool user_busy = false);

 private:
  class HoldCard;
  class Panel;
  friend class HoldCard;
  friend class Panel;
  using Clock = std::chrono::steady_clock;

  enum class Phase : u8 {
    kIdle,
    kHolding,     /**< The button held since `since`, hidden from the title. */
    kHandingBack, /**< Let go early: the title reads it pressed until the time and reads pass. */
    kWithheld,    /**< One of several buttons, hidden until the others are pressed too or not. */
    kReadying,    /**< Held for the time: the title made ready (GameMenuConfig::ready). */
  };

  struct UserHold {
    Phase phase = Phase::kIdle;
    Clock::time_point since{};
    u32 reads = 0;
    u16 buttons = 0; /**< The press withheld, or handed back. */
  };

  /** The hold with several buttons (GameMenuConfig::button). The lock is held. */
  rex::hid::IInputSystem::HostFilterResult FilterTogether(u32 user, u16 down, u16 pressed,
                                                          bool blocked);

  /** Held for its time: opens the panel, or makes the title ready first. The lock is held. */
  rex::hid::IInputSystem::HostFilterResult HeldForItsTime(u32 user);

  /** The panel's input, from a pad: one bit each (Panel's kNav*). */
  static u32 NavBits(const rex::hid::PadState& state, u16 menu_button);

  /** Asks the UI thread for the hold's card, unless it is asked for or added. */
  void RequestHoldCard();
  /** Adds the hold's card. UI thread. */
  void OpenHoldCard();
  /** Builds the page and adds the panel. UI thread. */
  void OpenPanel();
  /**
   * The longest hold now, in seconds, 0 for none; the hold's length, its button, and whether the
   * card shows at rest (the title's hint).
   */
  f32 HoldProgress(f32& hold_seconds, u16& button, bool& hint) const;
  /** The card's word (GameMenuConfig::card_label), empty for the default. */
  std::string CardLabel() const;
  /** The card's rows (GameMenuConfig::card_rows). */
  std::vector<std::pair<std::string, std::string>> CardRows() const;
  /** Whether it is the small one (GameMenuConfig::card_small). */
  bool CardSmall() const;

  IUISystem& ui_;
  Setting<bool>* enabled_;

  // UI thread.
  rex::hid::IInputSystem* input_ = nullptr;

  mutable std::mutex mutex_;
  std::shared_ptr<GameMenuConfig> config_;
  /** Counts the menus set, so that a panel of a menu replaced or removed closes. */
  u64 generation_ = 0;
  bool open_ = false;
  bool close_wanted_ = false;
  /** The user whose button opened it (GameMenuConfig::opening). */
  u32 opener_ = 0;
  /** The title's hint at its last read, and when that was: a title that reads no pads (loading) has none. */
  bool hint_ = false;
  Clock::time_point hint_at_{};
  /** The hold's card asked for or added (until it is destroyed). */
  std::atomic<bool> card_wanted_{false};
  std::array<UserHold, rex::hid::IInputSystem::kMaxUsers> holds_{};
  /** Each user's buttons at the title's last read. */
  std::array<u16, rex::hid::IInputSystem::kMaxUsers> buttons_{};
  /** Each user's panel input at the last read, held. */
  std::array<u32, rex::hid::IInputSystem::kMaxUsers> nav_held_{};
  /** The panel input pressed since the panel last took it (every user's). */
  u32 nav_pressed_ = 0;
};

}  // namespace rex::ui
