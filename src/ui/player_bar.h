/**
 * @file        ui/player_bar.h
 * @brief       The players' places over a title's main menu (internal; see rex/ui/player_bar.h)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the feat/player-slots branch of ElGuslml/rexglue-sdk (RECOMP.md).
 */

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>

#include <rex/hid/input_system.h>
#include <rex/hid/pad.h>
#include <rex/types.h>
#include <rex/ui/player_bar.h>

namespace rex::ui {

class IUISystem;

/**
 * The bar shows while the title offers it (Offer, each frame of its main menu). The places
 * themselves are the input system's (IInputSystem::OfferPlayers); here are the cards and each
 * player's panel, whose input the host input filter takes from that player's reads alone.
 */
class PlayerBar {
 public:
  explicit PlayerBar(IUISystem& ui);
  ~PlayerBar();

  PlayerBar(const PlayerBar&) = delete;
  PlayerBar& operator=(const PlayerBar&) = delete;

  /** UI thread, when the window opens. A null input: the bar never shows. */
  void Attach(rex::hid::IInputSystem* input);

  /** Forgets the window and its dialogs. UI thread, when it closes, after the filter is removed. */
  void Detach();

  /** Any thread. */
  void Set(PlayerBarConfig config);

  /** The title's main menu shows now. Any thread. */
  void Offer();

  /** Whether a player's panel shows. Any thread. */
  bool IsPanelOpen() const;

  /** Whether that user's own panel shows. Any thread. */
  bool IsPanelOpen(u32 user) const;

  /**
   * The host input filter's part (IInputSystem::HostInputFilter): BACK held, and the input of the
   * player's panel. On the title's reading thread with the input lock held.
   */
  rex::hid::IInputSystem::HostFilterResult Filter(u32 user, const rex::hid::PadState& state,
                                                  bool blocked);

 private:
  class Bar;
  friend class Bar;
  using Clock = std::chrono::steady_clock;

  enum class Phase : u8 { kIdle, kHolding, kHandingBack };

  struct Player {
    Phase phase = Phase::kIdle;
    Clock::time_point since{};
    u32 reads = 0;
    u16 buttons = 0;     /**< Those of the last read. */
    u32 nav_held = 0;    /**< The panel's input at the last read. */
    u32 nav_pressed = 0; /**< Pressed since the panel last took it. */
    bool open = false;   /**< The panel. */
  };

  static u32 NavBits(const rex::hid::PadState& state);
  bool Offered() const;
  /** How much of the hold has passed, 0 to 1. */
  f32 HoldProgress(u32 user) const;
  void Close(u32 user);
  void OpenBar();

  IUISystem& ui_;
  std::atomic<rex::hid::IInputSystem*> input_{nullptr};
  std::atomic<i64> offered_at_{0};
  /** The bar asked for or added, until it is destroyed. */
  std::atomic<bool> bar_wanted_{false};
  /** Users with a place, one bit each, as the bar last drew them. */
  std::atomic<u32> joined_{0};

  mutable std::mutex mutex_;
  std::shared_ptr<PlayerBarConfig> config_;
  std::array<Player, rex::hid::IInputSystem::kMaxUsers> players_{};
};

}  // namespace rex::ui
