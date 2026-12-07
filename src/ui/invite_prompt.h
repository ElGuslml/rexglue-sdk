/**
 * @file        ui/invite_prompt.h
 * @brief       Online play: the prompt for an invite received from a friend's title
 *              (IUISystem::ShowInvitePrompt)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the recomp branch of ElGuslml/rexglue-sdk (RECOMP.md, change 92).
 */

#pragma once

#include <memory>
#include <mutex>
#include <string>

#include <rex/types.h>
#include <rex/utility.h>

namespace rex::hid {
class IInputSystem;
}  // namespace rex::hid

namespace rex::ui {

class IUISystem;

/**
 * A friend's title invites this one to its party (online play): a dialog over the dimmed game
 * says "<name> invites you to play" in the overlays' language (IUISystem::GetOverlayLanguage), on
 * a card in DialogStyle; A or Enter joins, B or Escape ignores, and the mouse works too. While it
 * shows it takes exclusive input, so the title reads the pads at rest; the dialog reads the
 * players' controllers itself (IInputSystem::GetStateForUI). The buttons held when it closes stay
 * hidden from the title until released.
 *
 * It shows when the title allows (SetCondition: Guitar Hero, not while a song is played): until
 * then it waits unseen, and the condition is asked on the UI thread every frame. A newer invite
 * replaces one not answered yet, which is answered as ignored.
 */
class InvitePrompt {
 public:
  explicit InvitePrompt(IUISystem& ui);

  /** Answers an invite still waiting as ignored. */
  ~InvitePrompt();

  InvitePrompt(const InvitePrompt&) = delete;
  InvitePrompt& operator=(const InvitePrompt&) = delete;

  /**
   * Starts showing invites. UI thread, when the window opens.
   *
   * @param input The input system the dialog reads the controllers from, or null for none.
   */
  void Attach(rex::hid::IInputSystem* input);

  /** Stops showing invites: one waiting is answered as ignored. UI thread, when it closes. */
  void Detach();

  /**
   * Asks the player about an invite. Without a window it is ignored at once. Any thread.
   *
   * @param inviter The friend's name.
   * @param answer Called once with the player's choice, true to join; on the UI thread, or on
   *        the calling thread when the invite is ignored at once.
   */
  void Show(std::string inviter, MoveOnlyFunction<void(bool accept)> answer);

  /**
   * Sets when the title may show the dialog. Empty: at once. Any thread.
   *
   * @param condition Asked on the UI thread every frame while an invite waits; it must not call
   *        back into the prompt.
   */
  void SetCondition(MoveOnlyFunction<bool()> condition);

  /** Reports whether the dialog shows. Any thread. */
  bool IsOpen() const;

 private:
  class Dialog;
  friend class Dialog;

  /** Adds the dialog for the invite waiting, unless one is added. UI thread. */
  void OpenDialog();

  /**
   * Takes the waiting invite's answer and calls it.
   *
   * @return False when no invite waits.
   */
  bool Answer(bool accept);

  IUISystem& ui_;

  // UI thread.
  rex::hid::IInputSystem* input_ = nullptr;
  bool attached_ = false;
  bool dialog_added_ = false;

  mutable std::mutex mutex_;
  std::string inviter_;
  MoveOnlyFunction<void(bool)> answer_;
  std::shared_ptr<MoveOnlyFunction<bool()>> condition_;
  bool open_ = false;
};

}  // namespace rex::ui
