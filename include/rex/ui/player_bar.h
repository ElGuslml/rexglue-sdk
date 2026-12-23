/**
 * @file        ui/player_bar.h
 * @brief       The players' places at the bottom of a title's main menu, where each one joins with
 *              Start (IUISystem::SetPlayerBar, IInputSystem::OfferPlayers)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the feat/player-slots branch of ElGuslml/rexglue-sdk (RECOMP.md).
 */

#pragma once

#include <string>
#include <vector>

#include <rex/types.h>
#include <rex/ui/game_menu.h>
#include <rex/utility.h>

namespace rex::ui {

/**
 * The bar of a title's players (IUISystem::SetPlayerBar): four cards, one for each user, at the
 * window's bottom over the title, which goes on under it. A free place asks for Start; a taken one
 * has its player's name and what it plays with. A player who holds BACK opens a panel of its own
 * over its card, with its place's options (to leave it, and the keyboard for user 0), while the
 * others go on. User 0 leaves too: its place asks for Start, and whoever presses it takes it.
 */
struct PlayerBarConfig {
  /** A user's name, UTF-8. UI thread, asked while the bar shows. Empty, or none: "Player 1". */
  MoveOnlyFunction<std::string(u32 user)> name;
  /**
   * The title's own rows of a user's panel, over the bar's, in an XLanguage. UI thread, asked each
   * time a panel opens; the rows' functions run while it shows. Left and right change a choice, A
   * lists its values (with GameMenuRow::value_picture, each with its picture), X sets the default
   * one back.
   */
  MoveOnlyFunction<std::vector<GameMenuRow>(u32 user, u32 language)> rows;
  /** A user's panel closed, to save what it changed. UI thread. */
  MoveOnlyFunction<void(u32 user)> closed;
  /** How long a player holds BACK to open its panel. A shorter press of user 0 is the title's. */
  f32 hold_seconds = 1.0f;
  /** The room under the cards, in pixels of a 720-line screen. */
  f32 bottom = 6.0f;
};

}  // namespace rex::ui
