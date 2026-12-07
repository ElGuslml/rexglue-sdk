/**
 * @file        ui/quit_prompt.h
 * @brief       A confirmation before quitting, offered by the title from the screens it can be quit
 *              from (IUISystem::OfferQuitPrompt)
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <array>
#include <atomic>
#include <mutex>

#include <rex/hid/input_system.h>
#include <rex/hid/pad.h>
#include <rex/settings_registry.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::ui {

class IUISystem;
class UISettings;

/**
 * Console games have no way to quit themselves: on PC, B on the title screen is the natural one.
 * The title says when it shows a screen the player can quit from: Offer on every frame of that
 * screen, or SetCondition once with a test of its state, run when a press of B begins. A press of
 * B that begins while it is offered opens a dialog over the dimmed game, "Are you sure you want to
 * quit the game?" in the title's language, which A or Enter accepts (the window closes, as with its
 * close button) and B or Escape cancels; the mouse works too.
 *
 * The title never sees those presses: the press of B that opens the dialog is taken from its read
 * (the input system's host filter), and the dialog takes exclusive input while it shows, so the
 * title reads the pads at rest. The dialog's own presses come through the same filter, from the
 * title's reads: reading the pads on the UI thread could wait for a title thread that holds the
 * input lock and waits for the UI thread (the SDL driver pumps its events there). The buttons held
 * when it closes stay hidden from the title until released.
 */
class QuitPrompt {
 public:
  QuitPrompt(IUISystem& ui, UISettings& settings);
  ~QuitPrompt();

  QuitPrompt(const QuitPrompt&) = delete;
  QuitPrompt& operator=(const QuitPrompt&) = delete;

  /**
   * Starts watching the title's reads of the pads. UI thread, when the window opens.
   *
   * @param input The input system, or null for none (the prompt never opens then).
   * @param registry The settings, for kernel.user_language.
   * @param close Closes the window as its close button does. UI thread.
   */
  void Attach(rex::hid::IInputSystem* input, ISettingsRegistry* registry,
              MoveOnlyFunction<void()> close);

  /** Stops watching and forgets the window. UI thread, when the window closes. */
  void Detach();

  /** The title shows a screen the player can quit from in this frame. Any thread. */
  void Offer();

  /**
   * The title shows a screen the player can quit from whenever the condition returns true. It
   * runs on the title's thread that reads the pads, when a press of B begins, with the input lock
   * held: it must not call back into the input system or the prompt. Empty removes it. Any thread.
   */
  void SetCondition(MoveOnlyFunction<bool()> condition);

  /** The dialog's XLanguage, 0 for kernel.user_language. Any thread. */
  void SetLanguage(u32 xlanguage);

  /** Reports whether the dialog is open or opening. Any thread. */
  bool IsOpen() const;

 private:
  class Dialog;
  friend class Dialog;

  bool Filter(u32 user, const rex::hid::PadState& state, bool blocked);
  void OpenDialog();
  u32 ResolveLanguage() const;

  IUISystem& ui_;
  UISettings& settings_;

  // UI thread.
  rex::hid::IInputSystem* input_ = nullptr;
  ISettingsRegistry* registry_ = nullptr;
  MoveOnlyFunction<void()> close_;
  ScopeGuard filter_guard_;

  std::atomic<i64> offered_at_{0}; /**< Steady clock ticks of the last Offer, 0 for never. */
  std::atomic<u32> language_{0};
  std::atomic<bool> accept_{false}; /**< A new press of A while the dialog shows. */
  std::atomic<bool> cancel_{false}; /**< A new press of B while the dialog shows. */

  mutable std::mutex mutex_;
  MoveOnlyFunction<bool()> condition_;
  bool open_ = false;
  std::array<u16, rex::hid::IInputSystem::kMaxUsers> buttons_{}; /**< At the title's last read. */
};

}  // namespace rex::ui
