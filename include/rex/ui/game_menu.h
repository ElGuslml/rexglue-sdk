/**
 * @file        ui/game_menu.h
 * @brief       A title's own menus over the game: a panel at the window's right edge, or the whole
 *              window in sections, opened by holding a button or two together
 *              (IUISystem::SetGameMenu, SetSettingsMenu)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the feat/sdk-0.13 branch of ElGuslml/rexglue-sdk (RECOMP.md, change 142).
 */

#pragma once

#include <string>
#include <utility>
#include <vector>

#include <rex/hid/pad.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::ui {

/**
 * A row of the game menu. Its callbacks run on the UI thread while the panel shows; they read and
 * change the title's own settings (thread safe), not the guest's memory.
 */
struct GameMenuRow {
  enum class Kind : u8 {
    kChoice, /**< One of values, changed with left and right (A: the next one, around). */
    kSwitch, /**< On or off, changed with A, left or right. */
    kButton, /**< An action, run with A. */
    kNote,   /**< A line of text, skipped by the cursor. */
    kGroup,  /**< A group's title above the rows after it (small capitals), skipped by the cursor. */
  };

  Kind kind = Kind::kNote;
  /** UTF-8, in the language the menu was built for, as every text below. */
  std::string label;
  /** A line under the label in a muted color (when the row applies, its unit), empty for none. */
  std::string hint;
  /** kChoice: the values as shown ("80 %"). */
  std::vector<std::string> values;
  /** kChoice: the index of the value now; kSwitch: 0 off, 1 on. Read every frame. */
  MoveOnlyFunction<i32()> get;
  /** kChoice: the new value's index; kSwitch: 0 or 1. */
  MoveOnlyFunction<void(i32)> set;
  /** kButton: the action. */
  MoveOnlyFunction<void()> press;
  /** Whether the row shows now, read every frame. Empty: always. */
  MoveOnlyFunction<bool()> shown;
  /**
   * kChoice, kSwitch: the default value's index (the console's): a dot beside the value while it
   * differs, and X sets it back. -1: none.
   */
  i32 default_index = -1;
  /** kButton: drawn as the panel's main action (filled with the accent). */
  bool primary = false;
  /** The hint in the accent's color (a change that waits for something). */
  bool hint_accent = false;
  /**
   * kChoice: a picture of the value now, beside it (UTF-8 path of a PNG, JPEG, BMP or TGA file);
   * empty for none. Read every frame; each file is read once while the panel shows.
   */
  MoveOnlyFunction<std::string()> picture;
  /**
   * kChoice in a player's panel (PlayerBarConfig::rows), whose A lists the values: each value's
   * picture, by its index, as picture's.
   */
  MoveOnlyFunction<std::string(i32)> value_picture;
  /** In a page with sections: what the row does, in the column at the right while it is chosen. */
  std::string help;
  /** After help, what the value now does (kChoice: its index; kSwitch: 0 or 1). Read every frame. */
  MoveOnlyFunction<std::string(i32)> value_help;
  /** In a page with sections: when a change applies ("From the next song"), under the help. */
  std::string when;
};

/** A section of a menu that takes the whole window (GameMenuPage::sections). */
struct GameMenuSection {
  std::string title;
  /** A line under the title over the section's rows, empty for none. */
  std::string subtitle;
  std::vector<GameMenuRow> rows;
};

/** What the panel shows: a title, a line under it, the rows. */
struct GameMenuPage {
  /** A short line above the title in small spaced capitals (where the menu is: "PAUSE · LIVE"). */
  std::string eyebrow;
  std::string title;
  std::string subtitle;
  std::vector<GameMenuRow> rows;
  /** The panel at the window's left edge, where what its rows change is at the right. */
  bool left = false;
  /**
   * With sections the menu takes the whole window, and `rows` is not used: the sections at the
   * left, the chosen one's rows in the middle, the chosen row's help at the right. Up and down
   * choose a section, A or right goes into its rows, B goes back to the sections and then closes;
   * LB and RB change the section from anywhere.
   */
  std::vector<GameMenuSection> sections;
};

/**
 * A title's menu (IUISystem::SetGameMenu). Holding `button` on a controller (or its key on the
 * keyboard's pad) for `hold_seconds` where the title allows opens a panel at the window's right
 * edge over the game, a little dimmed and still running; a shorter press reaches the title when it
 * is let go, so the title's own use of the button stays (on the release rather than the press).
 */
struct GameMenuConfig {
  /**
   * Builds the panel's page when it opens, in an XLanguage (IUISystem::GetOverlayLanguage). UI
   * thread. Empty: no menu.
   */
  MoveOnlyFunction<GameMenuPage(u32 language)> build;
  /**
   * Called on the UI thread before build, with the user whose button opened the menu, for a menu
   * that is that player's. Empty: none.
   */
  MoveOnlyFunction<void(u32 user)> opening;
  /**
   * Whether the hold may open the menu now (the title's screen: not while a song plays). Asked
   * when a press of the button begins and at each read while it is held (false: no card, no
   * menu), on the title's thread that reads the pads with the input lock held: it reads the
   * title's state and must not call back into the input system or the UI. Empty: always.
   */
  MoveOnlyFunction<bool()> condition;
  /**
   * Whether the hold's card shows also while the button is not held, as a reminder that the menu
   * is there (a title's pause screen). Asked at each of the title's reads while the panel is not
   * open, on the same thread and with the same limits as condition; it should allow only where
   * condition does. Empty: the card shows only during a hold.
   */
  MoveOnlyFunction<bool()> hint;
  /** Called on the UI thread after the panel closes (to save what changed). */
  MoveOnlyFunction<void()> closed;
  /**
   * The button held, a PadButton, or several held together (kPadStart | kPadBack). Of several, a
   * press of one alone is the title's (withheld).
   */
  u16 button = rex::hid::kPadBack;
  /**
   * With several buttons: those whose press waits for the others for a moment
   * (GameMenu::kTogetherTime) before the title reads it, because the title would act on it. Asked
   * when one of them is pressed, on condition's thread and with its limits. Empty: none waits,
   * each reaches the title at once until all are held.
   */
  MoveOnlyFunction<u16()> withheld;
  /**
   * Whether the title is where the menu can cover it (its song paused), asked once the button was
   * held for its time, on condition's thread and with its limits. While false the title reads
   * `ready_button` pressed for a moment, as if the player had pressed it, and the menu opens once
   * this is true; after two seconds it gives up. Empty: always.
   */
  MoveOnlyFunction<bool()> ready;
  u16 ready_button = rex::hid::kPadStart;
  /**
   * How long it is held. 0: its press opens the menu at once, taken from the title (where the title
   * has no use for the button), and the card shows only as condition's hint.
   */
  f32 hold_seconds = 2.0f;
  /** The hold's card's word beside the button (UTF-8); empty: "Menu" in the overlay's language. */
  std::string card_label;
  /**
   * Where the button has other names: a row each, the device and what is pressed on it (UTF-8). The
   * card is then card_label with these rows under it, larger, instead of the button's own name.
   */
  std::vector<std::pair<std::string, std::string>> card_rows;
  /**
   * The card small in the window's top right corner, the word before the button, for a menu told of
   * on every screen (hint): within the margin a console title leaves empty at the screen's edge.
   * false: the bottom right corner.
   */
  bool card_small = false;
  /** How much the game beside the panel is dimmed (0 none: what the panel changes is seen). */
  f32 dim = 0.45f;
};

}  // namespace rex::ui
