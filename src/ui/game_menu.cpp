/**
 * @file        ui/game_menu.cpp
 * @brief       A title's own menu: a panel at the window's right edge, opened by holding a button
 *              (see ui/game_menu.h)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the feat/sdk-0.13 branch of ElGuslml/rexglue-sdk (RECOMP.md, change 142).
 */

#include "ui/game_menu.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include <rex/input_keys.h>
#include <rex/logging/log_category.h>
#include <rex/platform.h>
#include <rex/ui/style.h>
#include <rex/ui/ui_system.h>

#include "ui/overlay/dialog_draw.h"
#include "ui/overlay/pad_symbol.h"
#include "ui/overlay/image_decode.h"

namespace rex::ui {
namespace {

using Clock = std::chrono::steady_clock;
using Font = DialogFont;
using dialog::Painter;
using HostFilterResult = rex::hid::IInputSystem::HostFilterResult;

// The panel's input, one bit each.
enum Nav : u32 {
  kNavUp = 1u << 0,
  kNavDown = 1u << 1,
  kNavLeft = 1u << 2,
  kNavRight = 1u << 3,
  kNavAccept = 1u << 4,
  kNavClose = 1u << 5,
  kNavReset = 1u << 6,
  kNavBack = 1u << 7,         // B: out of a section's rows, else as kNavClose
  kNavSectionLeft = 1u << 8,  // LB and RB: the section before and after
  kNavSectionRight = 1u << 9,
  kNavBits = 10,
};
constexpr u32 kNavRepeats = kNavUp | kNavDown | kNavLeft | kNavRight;
// A held direction repeats: first after kRepeatDelay, then every kRepeatInterval.
constexpr auto kRepeatDelay = std::chrono::milliseconds(380);
constexpr auto kRepeatInterval = std::chrono::milliseconds(90);
constexpr i32 kStickPushed = 20000;
// The panel slides in from the right.
constexpr f32 kSlideSeconds = 0.18f;
// The hold's card fades in over this long.
constexpr f32 kCardFadeSeconds = 0.15f;

// The layout, in pixels of a 720-line screen (GXNova's look: the launcher's Customize pages). A text's
// size is Painter's em: its line is 1.2 em.
constexpr f32 kPanelWidth = 404.0f;
constexpr f32 kPad = 28.0f;
constexpr f32 kEyebrowEm = 8.0f;   // JetBrains Mono, spaced
constexpr f32 kTitleEm = 22.5f;    // Unbounded ExtraBold
constexpr f32 kSubtitleEm = 10.5f;
constexpr f32 kLabelEm = 11.0f;    // Manrope SemiBold
constexpr f32 kValueEm = 11.0f;    // Manrope Bold
constexpr f32 kGroupEm = 7.5f;     // JetBrains Mono, spaced
constexpr f32 kHintEm = 8.5f;
constexpr f32 kNoteEm = 10.0f;
constexpr f32 kRowInset = 18.0f;  // The rows' sides inside the panel.
constexpr f32 kRowPadX = 10.0f;   // The text inside a row.
constexpr f32 kRowPadY = 6.0f;
constexpr f32 kRowGap = 2.0f;
constexpr f32 kGroupHeight = 22.0f;
constexpr f32 kRowRounding = 8.0f;
constexpr f32 kArrow = 5.5f;  // A choice's chevrons.
constexpr f32 kArrowGap = 9.0f;
constexpr f32 kSwitchWidth = 34.0f, kSwitchHeight = 18.0f;
constexpr f32 kPictureWidth = 18.0f, kPictureHeight = 28.0f;
constexpr f32 kLegendHeight = 20.0f;
constexpr f32 kLegendEm = 9.5f;
constexpr f32 kLegendGap = 14.0f;
constexpr f32 kTracking = 0.18f;  // the small capitals' letter spacing, in em
// The whole window's (GameMenuPage::sections): three columns, centered.
constexpr f32 kFullWidth = 1120.0f;
constexpr f32 kFullMargin = 32.0f;       // at least, at the window's sides
constexpr f32 kFullTop = 44.0f;
constexpr f32 kSectionsWidth = 232.0f;
constexpr f32 kColumnGap = 34.0f;
constexpr f32 kHelpWidth = 262.0f;
constexpr f32 kSectionHeight = 34.0f;
constexpr f32 kSectionEm = 12.0f;
constexpr f32 kSectionTitleEm = 17.0f;
constexpr f32 kHelpPad = 16.0f;
constexpr f32 kHelpEm = 9.5f;
constexpr f32 kHelpPictureWidth = 96.0f, kHelpPictureHeight = 160.0f;
constexpr f32 kFadeSeconds = 0.14f;

// The controller's letters as the launcher draws them (its palette's kGlyphA, B, X).
constexpr Color kGreen = Color::FromRGB8(0x5BC489);
constexpr Color kRed = Color::FromRGB8(0xF07B6B);
constexpr Color kBlue = Color::FromRGB8(0x6AA6F2);

struct Texts {
  const char* move;
  const char* change;
  const char* close;
  const char* menu; /**< The hold's card, beside the button's pill. */
  const char* done; /**< A, while a choice is being changed. */
  const char* reset; /**< X: the row's default value. */
  const char* open;  /**< A on a section. */
  const char* back;  /**< B in a section's rows. */
};

// XLanguage (IUISystem::GetOverlayLanguage) -> texts; the others (Korean, Chinese, Polish, Russian)
// get English.
const Texts& TextsFor(u32 language) {
  static const Texts kEnglish = {"Move", "Change", "Close", "Menu", "Done", "Reset", "Open", "Back"};
  static const Texts kJapanese = {"移動", "変更", "閉じる", "メニュー", "決定", "リセット", "開く", "戻る"};
  static const Texts kGerman = {"Bewegen", "Ändern", "Schließen", "Menü", "Fertig", "Zurücksetzen", "Öffnen", "Zurück"};
  static const Texts kFrench = {"Déplacer", "Modifier", "Fermer", "Menu", "Valider", "Réinitialiser", "Ouvrir", "Retour"};
  static const Texts kSpanish = {"Mover", "Cambiar", "Cerrar", "Menú", "Listo", "Restablecer", "Abrir", "Volver"};
  static const Texts kItalian = {"Sposta", "Cambia", "Chiudi", "Menu", "Fatto", "Ripristina", "Apri", "Indietro"};
  static const Texts kPortuguese = {"Mover", "Alterar", "Fechar", "Menu", "Concluir", "Redefinir", "Abrir", "Voltar"};
  switch (language) {
    case 2:
      return kJapanese;
    case 3:
      return kGerman;
    case 4:
      return kFrench;
    case 5:
      return kSpanish;
    case 6:
      return kItalian;
    case 9:
      return kPortuguese;
    default:
      return kEnglish;
  }
}

#ifdef __PROSPERO__
constexpr const char* kShoulders[] = {"L1", "R1"};
constexpr const char* kSticks[] = {"L3", "R3"};
#else
constexpr const char* kShoulders[] = {"LB", "RB"};
constexpr const char* kSticks[] = {"LS", "RS"};
#endif

// A controller's button as the pills name it; several held together with a + between them.
std::string ButtonName(u16 button) {
  if (std::popcount(button) > 1) {
    std::string names;
    // START before BACK, as it is told.
    for (const u16 one : {u16{rex::hid::kPadStart}, u16{rex::hid::kPadBack}}) {
      if (button & one) {
        names += (names.empty() ? "" : " + ") + ButtonName(one);
        button = static_cast<u16>(button & ~one);
      }
    }
    for (u32 bit = 0; bit < 16; ++bit) {
      if (button & (1u << bit)) {
        names += (names.empty() ? "" : " + ") + ButtonName(static_cast<u16>(1u << bit));
      }
    }
    return names;
  }
  switch (button) {
    case rex::hid::kPadBack:
#ifdef __PROSPERO__
      return "TOUCH PAD";
#else
      return "BACK";
#endif
    case rex::hid::kPadStart:
#ifdef __PROSPERO__
      return "OPTIONS";
#else
      return "START";
#endif
    case rex::hid::kPadA:
      return "A";
    case rex::hid::kPadB:
      return "B";
    case rex::hid::kPadX:
      return "X";
    case rex::hid::kPadY:
      return "Y";
    case rex::hid::kPadLeftShoulder:
      return kShoulders[0];
    case rex::hid::kPadRightShoulder:
      return kShoulders[1];
    case rex::hid::kPadLeftThumb:
      return kSticks[0];
    case rex::hid::kPadRightThumb:
      return kSticks[1];
    default:
      return "?";
  }
}

f32 Seconds(Clock::duration duration) {
  return std::chrono::duration<f32>(duration).count();
}

f32 EaseOut(f32 t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

HostFilterResult Hide(u16 buttons) {
  HostFilterResult result;
  result.hide = buttons;
  return result;
}

HostFilterResult Add(u16 buttons) {
  HostFilterResult result;
  result.add = buttons;
  return result;
}

// A pill with a button's name: filled by `fill` (0 to 1) with the accent.
void DrawKeyPill(const Painter& p, ImVec2 min, f32 width, f32 height, f32 em, const char* name,
                 f32 fill) {
  const DialogStyle& s = p.style();
  const ImVec2 max(min.x + width, min.y + height);
  const f32 rounding = height / p.scale() * 0.5f;
  p.Rect(min, max, s.raised, rounding);
  if (fill > 0.0f) {
    p.Rect(min, ImVec2(min.x + width * std::min(fill, 1.0f), max.y), s.accent, rounding);
  }
  p.Border(min, max, s.border, rounding);
  // The name light on the pill, dark where the accent has filled it.
  const f32 text_width = p.Measure(Font::kCondensedBold, em, name, 0.08f);
  const ImVec2 text_pos(min.x + (width - text_width) * 0.5f,
                        min.y + (height - p.LineHeight(em)) * 0.5f);
  p.Text(Font::kCondensedBold, em, text_pos, s.text, name, 0.08f);
  if (fill > 0.0f) {
    p.list()->PushClipRect(min, ImVec2(min.x + width * std::min(fill, 1.0f), max.y), true);
    p.Text(Font::kCondensedBold, em, text_pos, s.on_accent, name, 0.08f);
    p.list()->PopClipRect();
  }
}

}  // namespace

// --- The hold's card: the button's pill filling, in the window's bottom right corner.

/** Drawn with the overlays while a hold goes on. Every hook runs on the UI thread. */
class GameMenu::HoldCard final : public DialogBase {
 public:
  HoldCard(GameMenu& owner, u32 language) : owner_(owner), texts_(TextsFor(language)) {}

  /** Closed, or destroyed with the others (CancelPrompts): a next hold adds a card again. */
  ~HoldCard() override { owner_.card_wanted_ = false; }

  /** The pill fills also while the title draws nothing; at rest the card costs no frame of its own. */
  bool NeedsContinuousPaint() const override {
    f32 hold_seconds = 0.0f;
    u16 button = 0;
    bool hint = false;
    return owner_.HoldProgress(hold_seconds, button, hint) > 0.0f;
  }

  bool Draw(ImGuiIO& io) override {
    f32 hold_seconds = 0.0f;
    u16 button = 0;
    bool hint = false;
    const f32 held = owner_.HoldProgress(hold_seconds, button, hint);
    if (held <= 0.0f && !hint) {
      return false;
    }
    // A short press shows nothing, where the card does not show at rest.
    if (!hint && held < Seconds(kHoldCardDelay)) {
      return true;
    }
    const Clock::time_point now = Clock::now();
    if (!shown_) {
      shown_ = true;
      shown_since_ = now;
    }
    // Without a hold (the press opens the menu) the card is the hint alone, its pill empty.
    const std::string label = owner_.CardLabel();
    if (const auto rows = owner_.CardRows(); !rows.empty()) {
      PaintRows(io, std::min(1.0f, Seconds(now - shown_since_) / kCardFadeSeconds),
                label.empty() ? std::string_view(texts_.menu) : std::string_view(label), rows);
      return true;
    }
    const f32 alpha = std::min(1.0f, Seconds(now - shown_since_) / kCardFadeSeconds);
    const f32 fill = hold_seconds > 0.0f ? held / hold_seconds : 0.0f;
    const std::string name = ButtonName(button);
    const std::string_view word = label.empty() ? std::string_view(texts_.menu) : std::string_view(label);
    if (owner_.CardSmall()) {
      PaintSmall(io, alpha, fill, name.c_str(), word);
    } else {
      Paint(io, alpha, fill, name.c_str(), word);
    }
    return true;
  }

 private:
  // The word as a title, and under it a row a device: its name, and a pill with what is pressed.
  void PaintRows(ImGuiIO& io, f32 alpha, std::string_view word,
                 const std::vector<std::pair<std::string, std::string>>& rows) const {
    const Painter p(owner_.ui_, ImGui::GetForegroundDrawList(), Painter::ScaleFor(io), alpha);
    const DialogStyle& s = p.style();
    constexpr f32 kCardTitleEm = 22.0f, kCardNameEm = 17.0f, kCardKeyEm = 16.0f;
    const f32 margin = p.Px(28.0f), pad = p.Px(18.0f), gap = p.Px(16.0f), space = p.Px(10.0f);
    const f32 key_height = p.Px(30.0f);
    f32 names = 0.0f, keys = 0.0f;
    for (const auto& [name, key] : rows) {
      names = std::max(names, p.Measure(Font::kSemiBold, kCardNameEm, name));
      keys = std::max(keys, p.Measure(Font::kCondensedBold, kCardKeyEm, key.c_str(), 0.08f));
    }
    keys += p.Px(24.0f);
    const f32 width =
        pad * 2.0f + std::max(p.Measure(Font::kSemiBold, kCardTitleEm, word), names + gap + keys);
    const f32 height =
        pad * 2.0f + p.LineHeight(kCardTitleEm) + f32(rows.size()) * (space + key_height);
    const ImVec2 min(
        std::floor(io.DisplaySize.x - margin - width),
        std::floor(io.DisplaySize.y - margin - height + (1.0f - alpha) * p.Px(12.0f)));
    const ImVec2 max(min.x + width, min.y + height);
    p.Shadow(min, max, s.rounding);
    p.Rect(min, max, s.background, s.rounding);
    p.Border(min, max, s.border, s.rounding);
    p.Text(Font::kSemiBold, kCardTitleEm, ImVec2(min.x + pad, min.y + pad), s.text, word);
    f32 y = min.y + pad + p.LineHeight(kCardTitleEm) + space;
    for (const auto& [name, key] : rows) {
      p.Text(Font::kSemiBold, kCardNameEm,
             ImVec2(min.x + pad, y + (key_height - p.LineHeight(kCardNameEm)) * 0.5f), s.text, name);
      DrawKeyPill(p, ImVec2(max.x - pad - keys, y), keys, key_height, kCardKeyEm, key.c_str(), 0.0f);
      y += key_height + space;
    }
  }

  // The word and the button in one line in the window's top right corner.
  void PaintSmall(ImGuiIO& io, f32 alpha, f32 fill, const char* name, std::string_view word) const {
    const Painter p(owner_.ui_, ImGui::GetForegroundDrawList(), Painter::ScaleFor(io), alpha);
    const DialogStyle& s = p.style();
    constexpr f32 kMargin = 8.0f, kHeight = 26.0f, kSide = 12.0f, kKeyHeight = 18.0f, kKeyEm = 9.5f, kTextEm = 10.5f;
    const f32 key_width = p.Measure(Font::kCondensedBold, kKeyEm, name, 0.08f) + p.Px(16.0f);
    const f32 text_width = p.Measure(Font::kSemiBold, kTextEm, word);
    const f32 width = p.Px(kSide + 8.0f + 5.0f) + text_width + key_width;
    const ImVec2 min(std::floor(io.DisplaySize.x - p.Px(kMargin) - width), std::floor(p.Px(kMargin)));
    const ImVec2 max(min.x + width, min.y + p.Px(kHeight));
    p.Rect(min, max, s.background.WithAlpha(0.8f), kHeight * 0.5f);
    p.Border(min, max, s.border, kHeight * 0.5f);
    p.Text(Font::kSemiBold, kTextEm,
           ImVec2(min.x + p.Px(kSide), (min.y + max.y - p.LineHeight(kTextEm)) * 0.5f), s.text, word);
    DrawKeyPill(p, ImVec2(max.x - p.Px(5.0f) - key_width, (min.y + max.y - p.Px(kKeyHeight)) * 0.5f), key_width,
                p.Px(kKeyHeight), kKeyEm, name, fill);
  }

  void Paint(ImGuiIO& io, f32 alpha, f32 fill, const char* name, std::string_view word) const {
    const Painter p(owner_.ui_, ImGui::GetForegroundDrawList(), Painter::ScaleFor(io), alpha);
    const DialogStyle& s = p.style();
    constexpr f32 kMargin = 20.0f, kCardPad = 12.0f, kKeyEm = 12.0f, kTextEm = 15.0f;
    const f32 key_height = p.Px(22.0f);
    const f32 key_width = p.Measure(Font::kCondensedBold, kKeyEm, name, 0.08f) + p.Px(18.0f);
    const f32 text_width = p.Measure(Font::kSemiBold, kTextEm, word);
    const f32 width = p.Px(kCardPad) * 2.0f + key_width + p.Px(10.0f) + text_width;
    const f32 height = p.Px(kCardPad) * 2.0f + std::max(key_height, p.LineHeight(kTextEm));
    // In the window's bottom right corner, rising as it fades in.
    const f32 x0 = std::floor(io.DisplaySize.x - p.Px(kMargin) - width);
    const f32 y0 =
        std::floor(io.DisplaySize.y - p.Px(kMargin) - height + (1.0f - alpha) * p.Px(12.0f));
    const ImVec2 min(x0, y0);
    const ImVec2 max(x0 + width, y0 + height);
    p.Shadow(min, max, s.rounding);
    p.Rect(min, max, s.background, s.rounding);
    p.Border(min, max, s.border, s.rounding);
    const ImVec2 key_min(x0 + p.Px(kCardPad), y0 + (height - key_height) * 0.5f);
    DrawKeyPill(p, key_min, key_width, key_height, kKeyEm, name, fill);
    p.Text(
        Font::kSemiBold, kTextEm,
        ImVec2(key_min.x + key_width + p.Px(10.0f), y0 + (height - p.LineHeight(kTextEm)) * 0.5f),
        s.text, word);
  }

  GameMenu& owner_;
  const Texts& texts_;
  bool shown_ = false;
  Clock::time_point shown_since_{};
};

// --- The panel.

/** The menu, drawn with the overlays. Every hook runs on the UI thread. */
class GameMenu::Panel final : public DialogBase {
 public:
  Panel(GameMenu& owner, std::shared_ptr<GameMenuConfig> config, u64 generation, GameMenuPage page,
        u32 language)
      : owner_(owner),
        config_(std::move(config)),
        generation_(generation),
        page_(std::move(page)),
        texts_(TextsFor(language)),
        opened_(Clock::now()),
        on_sections_(Full()) {}

  /**
   * Drawn with the title's frames, not at the host's refresh rate: the title keeps running beside
   * the panel.
   */
  bool NeedsContinuousPaint() const override { return false; }

  /** The title reads the pads at rest while the panel shows. */
  bool WantsExclusiveInput() const override { return true; }

  /** Destroyed without closing (CancelPrompts, as the title unloads): the title reads the pads. */
  ~Panel() override {
    if (ImGui::GetCurrentContext()) {
      for (auto& [path, texture] : pictures_) {
        if (texture) {
          ImGui::UnregisterUserTexture(texture.get());
        }
      }
    }
    if (!closed_) {
      std::lock_guard lock(owner_.mutex_);
      owner_.open_ = false;
      owner_.nav_pressed_ = 0;
    }
  }

  void OnClose() override {
    closed_ = true;
    {
      std::lock_guard lock(owner_.mutex_);
      owner_.open_ = false;
      owner_.nav_pressed_ = 0;
    }
    REXUI_INFO("[game_menu] Closed");
    if (config_ && config_->closed) {
      config_->closed();
    }
  }

  bool Draw(ImGuiIO& io) override {
    {
      // A menu set again or removed: this panel is not its own.
      std::lock_guard lock(owner_.mutex_);
      if (owner_.generation_ != generation_ || !owner_.config_ || owner_.close_wanted_) {
        close_ = true;
      }
    }
    if (close_) {
      return false;
    }
    const Clock::time_point now = Clock::now();

    // The controllers (GameMenu::Filter), and the keys the keyboard's pad does not play.
    u32 pressed = 0;
    u32 held = 0;
    {
      std::lock_guard lock(owner_.mutex_);
      pressed = std::exchange(owner_.nav_pressed_, 0u);
      for (const u32 bits : owner_.nav_held_) {
        held |= bits;
      }
    }
    PollKeyboard(pressed, held);
    // A direction repeats only after a press seen while the panel shows (not one held as it
    // opened).
    armed_ = (armed_ | (pressed & kNavRepeats)) & held;
    u32 fired = pressed;
    for (u32 i = 0; i < kNavBits; ++i) {
      const u32 bit = 1u << i;
      if (!(armed_ & bit)) {
        continue;
      }
      if ((pressed & bit) || !(held_before_ & bit)) {
        repeat_at_[i] = now + kRepeatDelay;
      } else if (now >= repeat_at_[i]) {
        fired |= bit;
        repeat_at_[i] = now + kRepeatInterval;
      }
    }
    held_before_ = held;

    if (Full()) {
      if (!HandleSections(fired)) {
        return false;
      }
    } else if (fired & kNavBack) {
      fired |= kNavClose;
    }
    FixCursor();
    if (on_sections_) {
      // The sections' own (HandleSections).
    } else if (editing_) {
      // A choice held by A: up or right the next value, down or left the previous one (a guitar's
      // strum bar is its D-pad's up and down); A, B, Start or the menu's button let it go.
      GameMenuRow& row = Rows()[static_cast<size_t>(cursor_)];
      if (fired & (kNavAccept | kNavClose | kNavBack)) {
        editing_ = false;
      } else {
        if (fired & (kNavUp | kNavRight)) {
          Step(row, 1);
        }
        if (fired & (kNavDown | kNavLeft)) {
          Step(row, -1);
        }
      }
    } else {
      if (fired & kNavClose) {
        return false;
      }
      if (fired & kNavUp) {
        MoveCursor(-1);
      }
      if (fired & kNavDown) {
        MoveCursor(1);
      }
      if (cursor_ >= 0) {
        GameMenuRow& row = Rows()[static_cast<size_t>(cursor_)];
        if (fired & kNavLeft) {
          Step(row, -1);
        }
        if (fired & kNavRight) {
          Step(row, 1);
        }
        if (fired & kNavAccept) {
          Activate(row);
        }
        if (fired & kNavReset) {
          Reset(row);
        }
      }
    }
    Full() ? PaintFull(io, now) : Paint(io, now);
    return !close_;
  }

 private:
  // The whole window's, in sections.
  bool Full() const { return !page_.sections.empty(); }

  std::vector<GameMenuRow>& Rows() {
    return Full() ? page_.sections[static_cast<size_t>(section_)].rows : page_.rows;
  }

  void ChooseSection(int section) {
    const int count = static_cast<int>(page_.sections.size());
    section = std::clamp(section, 0, count - 1);
    if (section == section_) {
      return;
    }
    section_ = section;
    cursor_ = 0;
    scroll_ = 0.0f;
    editing_ = false;
  }

  // The sections' input, what is left of `fired` for the rows. False: the menu closes.
  bool HandleSections(u32& fired) {
    if (editing_) {
      return true;
    }
    if (fired & (kNavSectionLeft | kNavSectionRight)) {
      ChooseSection(section_ + ((fired & kNavSectionRight) ? 1 : -1));
      fired = 0;
      return true;
    }
    if (!on_sections_) {
      if (fired & kNavBack) {
        on_sections_ = true;
        fired = 0;
      }
      return true;
    }
    if (fired & (kNavBack | kNavClose)) {
      return false;
    }
    if (fired & kNavUp) {
      ChooseSection(section_ - 1);
    }
    if (fired & kNavDown) {
      ChooseSection(section_ + 1);
    }
    if (fired & (kNavAccept | kNavRight)) {
      on_sections_ = false;
    }
    fired = 0;
    return true;
  }

  static bool Shown(GameMenuRow& row) { return !row.shown || row.shown(); }

  static bool Selectable(GameMenuRow& row) {
    return row.kind != GameMenuRow::Kind::kNote && row.kind != GameMenuRow::Kind::kGroup && Shown(row);
  }

  void PollKeyboard(u32& pressed, u32& held) const {
    struct Key {
      ImGuiKey key;
      VirtualKey virtual_key;
      u32 bit;
    };
    static constexpr Key kKeys[] = {
        {ImGuiKey_UpArrow, VirtualKey::kUp, kNavUp},
        {ImGuiKey_DownArrow, VirtualKey::kDown, kNavDown},
        {ImGuiKey_LeftArrow, VirtualKey::kLeft, kNavLeft},
        {ImGuiKey_RightArrow, VirtualKey::kRight, kNavRight},
        {ImGuiKey_Enter, VirtualKey::kReturn, kNavAccept},
        {ImGuiKey_KeypadEnter, VirtualKey::kReturn, kNavAccept},
        {ImGuiKey_Escape, VirtualKey::kEscape, kNavBack},
        {ImGuiKey_Backspace, VirtualKey::kBack, kNavBack},
    };
    for (const Key& key : kKeys) {
      // A key the keyboard's pad plays reaches the panel as that pad's button already.
      if (owner_.input_ && owner_.input_->PlaysKey(key.virtual_key)) {
        continue;
      }
      if (ImGui::IsKeyDown(key.key)) {
        held |= key.bit;
      }
      if (ImGui::IsKeyPressed(key.key, false)) {
        pressed |= key.bit;
      }
    }
  }

  // The cursor on a row that shows and can be chosen: the next one, else the first. A choice
  // being changed stays so only while the cursor stays on it.
  void FixCursor() {
    const int count = static_cast<int>(Rows().size());
    if (cursor_ >= 0 && cursor_ < count && Selectable(Rows()[static_cast<size_t>(cursor_)])) {
      editing_ =
          editing_ && Rows()[static_cast<size_t>(cursor_)].kind == GameMenuRow::Kind::kChoice;
      return;
    }
    editing_ = false;
    const int from = std::max(cursor_, 0);
    for (int step = 0; step < count; ++step) {
      const int i = (from + step) % count;
      if (Selectable(Rows()[static_cast<size_t>(i)])) {
        cursor_ = i;
        return;
      }
    }
    cursor_ = -1;
  }

  void MoveCursor(int direction) {
    const int count = static_cast<int>(Rows().size());
    if (count == 0 || cursor_ < 0) {
      return;
    }
    int i = cursor_;
    for (int step = 0; step < count; ++step) {
      i = (i + direction + count) % count;
      if (Selectable(Rows()[static_cast<size_t>(i)])) {
        cursor_ = i;
        return;
      }
    }
  }

  static i32 ChoiceIndex(GameMenuRow& row) {
    const i32 count = static_cast<i32>(row.values.size());
    return row.get ? std::clamp(row.get(), 0, std::max(count - 1, 0)) : 0;
  }

  // Left and right: a choice's previous or next value (not around), a switch off or on.
  static void Step(GameMenuRow& row, int direction) {
    if (!row.get || !row.set) {
      return;
    }
    switch (row.kind) {
      case GameMenuRow::Kind::kChoice: {
        const i32 count = static_cast<i32>(row.values.size());
        if (count == 0) {
          return;
        }
        const i32 index = ChoiceIndex(row);
        const i32 next = std::clamp(index + direction, 0, count - 1);
        if (next != index) {
          row.set(next);
        }
        break;
      }
      case GameMenuRow::Kind::kSwitch: {
        const i32 want = direction > 0 ? 1 : 0;
        if ((row.get() != 0 ? 1 : 0) != want) {
          row.set(want);
        }
        break;
      }
      default:
        break;
    }
  }

  // A: a choice held for changing (up and down change it then), a switch turned over, a button's
  // action.
  void Activate(GameMenuRow& row) {
    switch (row.kind) {
      case GameMenuRow::Kind::kChoice:
        if (!row.values.empty() && row.get && row.set) {
          editing_ = true;
        }
        break;
      case GameMenuRow::Kind::kSwitch:
        if (row.get && row.set) {
          row.set(row.get() != 0 ? 0 : 1);
        }
        break;
      case GameMenuRow::Kind::kButton:
        if (row.press) {
          row.press();
        }
        break;
      case GameMenuRow::Kind::kNote:
      case GameMenuRow::Kind::kGroup:
        break;
    }
  }

  // X: the row's default value.
  static void Reset(GameMenuRow& row) {
    if (row.default_index < 0 || !row.get || !row.set || row.get() == row.default_index) {
      return;
    }
    row.set(row.default_index);
  }

  // A choice's value now, cut where it would leave its label less than a third of the row.
  static std::string ValueText(const Painter& p, GameMenuRow& row, f32 text_width) {
    if (row.values.empty()) {
      return {};
    }
    f32 room = text_width * 0.66f - p.Px(kArrow + kArrowGap) * 2.0f - p.Px(20.0f);
    if (row.picture) {
      room -= p.Px(kPictureWidth + 8.0f);
    }
    return p.Ellipsize(Font::kBold, kValueEm, row.values[static_cast<size_t>(ChoiceIndex(row))], room);
  }

  // The width of what a row shows at its right (a choice's chevrons, picture and value, a switch).
  f32 ValueWidth(const Painter& p, GameMenuRow& row, f32 text_width) {
    switch (row.kind) {
      case GameMenuRow::Kind::kChoice: {
        const std::string value = ValueText(p, row, text_width);
        f32 width = p.Px(kArrow + kArrowGap) * 2.0f + p.Measure(Font::kBold, kValueEm, value) + p.Px(20.0f);
        if (row.picture && Picture(row.picture())) {
          width += p.Px(kPictureWidth + 8.0f);
        }
        return width;
      }
      case GameMenuRow::Kind::kSwitch:
        return p.Px(kSwitchWidth);
      default:
        return 0.0f;
    }
  }

  f32 RowHeight(const Painter& p, GameMenuRow& row, f32 text_width) const {
    switch (row.kind) {
      case GameMenuRow::Kind::kGroup:
        return p.Px(kGroupHeight);
      case GameMenuRow::Kind::kNote:
        return p.Px(kRowPadY * 0.5f) * 2.0f + p.Paragraph(Font::kRegular, kNoteEm, ImVec2(0, 0),
                                                          text_width, p.style().muted, row.label, 0,
                                                          false);
      case GameMenuRow::Kind::kButton:
        return p.Px(32.0f);
      default:
        break;
    }
    f32 height = p.Px(kRowPadY) * 2.0f + p.LineHeight(kLabelEm);
    if (!row.hint.empty()) {
      height += p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(0, 0), text_width, p.style().muted,
                            row.hint, 2, false);
    }
    return std::max(height, p.Px(row.picture ? kPictureHeight + 4.0f : 30.0f));
  }

  // A choice's picture (GameMenuRow::picture): a PNG read once while the panel shows, as an ImGui
  // texture; null when there is none or it cannot be read.
  ImTextureData* Picture(const std::string& path) {
    if (path.empty()) {
      return nullptr;
    }
    auto found = pictures_.find(path);
    if (found == pictures_.end()) {
      std::unique_ptr<ImTextureData> texture;
#if REX_PLATFORM_WIN32
      std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
#else
      std::ifstream file(std::filesystem::path(path), std::ios::binary);
#endif
      const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
      int width = 0, height = 0;
      std::vector<u8> rgba = bytes.empty() ? std::vector<u8>()
                                           : DecodeImageRGBA(bytes.data(), bytes.size(), width, height);
      if (!rgba.empty() && width > 0 && height > 0) {
        texture = std::make_unique<ImTextureData>();
        texture->Create(ImTextureFormat_RGBA32, width, height);
        std::memcpy(texture->GetPixels(), rgba.data(), rgba.size());
        texture->UseColors = true;
        ImGui::RegisterUserTexture(texture.get());
      }
      found = pictures_.emplace(path, std::move(texture)).first;
    }
    return found->second.get();
  }

  void Paint(ImGuiIO& io, Clock::time_point now) {
    // Scaled with the screen's height; in a window too narrow, the panel at most 60 % of it.
    f32 scale = Painter::ScaleFor(io);
    scale = std::min(scale, io.DisplaySize.x * 0.6f / kPanelWidth);
    const f32 slide = EaseOut(Seconds(now - opened_) / kSlideSeconds);
    const Painter back(owner_.ui_, ImGui::GetBackgroundDrawList(), scale);
    const DialogStyle& s = back.style();
    const f32 width = std::floor(back.Px(kPanelWidth));
    const f32 x0 = std::floor(page_.left ? width * (slide - 1.0f) : io.DisplaySize.x - width * slide);
    const f32 inner_edge = page_.left ? x0 + width : x0;
    const f32 height = io.DisplaySize.y;

    // The game a little dimmed (as the title asks: not at all where the panel changes what it shows);
    // the panel the whole height at the right edge.
    const f32 dim = config_ ? config_->dim : 0.45f;
    if (dim > 0.0f) {
      back.list()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, back.Pack(s.dim_background, dim * slide));
    }
    back.Shadow(ImVec2(x0, 0), ImVec2(x0 + width, height), 0.0f);
    back.Rect(ImVec2(x0, 0), ImVec2(x0 + width, height), s.background);
    back.list()->AddLine(ImVec2(inner_edge, 0), ImVec2(inner_edge, height), back.Pack(s.border),
                         std::max(1.0f, back.Px(1.0f)));

    ImGui::SetNextWindowPos(ImVec2(x0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##game_menu", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    const Painter p(owner_.ui_, ImGui::GetWindowDrawList(), scale);
    // A click on the game beside the panel closes it.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.MousePos.x >= 0.0f &&
        (page_.left ? io.MousePos.x >= x0 + width : io.MousePos.x < x0)) {
      close_ = true;
    }

    const f32 pad = p.Px(kPad);
    const f32 inner = width - pad * 2.0f;
    const f32 x = x0 + pad;
    f32 y = pad;

    // GXNova's page head: a line in small spaced capitals, the title, a line under it.
    if (!page_.eyebrow.empty()) {
      p.Text(Font::kMono, kEyebrowEm, ImVec2(x, y), s.muted,
             p.Ellipsize(Font::kMono, kEyebrowEm, page_.eyebrow, inner), kTracking);
      y += p.LineHeight(kEyebrowEm) + p.Px(6.0f);
    }
    p.Text(Font::kTitle, kTitleEm, ImVec2(x, y), s.text,
           p.Ellipsize(Font::kTitle, kTitleEm, page_.title, inner));
    y += p.LineHeight(kTitleEm);
    if (!page_.subtitle.empty()) {
      y += p.Paragraph(Font::kRegular, kSubtitleEm, ImVec2(x, y), inner, s.muted, page_.subtitle, 2);
    }
    y += p.Px(10.0f);
    // The legend's place at the bottom, the rows between.
    std::vector<Hint> hints = Hints();
    std::vector<std::pair<size_t, size_t>> lines;
    std::vector<f32> hint_widths;
    LayLegend(p, hints, inner, hint_widths, lines);
    const f32 legend_height = static_cast<f32>(lines.size()) * p.Px(kLegendHeight) +
                              static_cast<f32>(lines.size() - 1) * p.Px(6.0f);
    const f32 rows_top = y;
    const f32 rows_bottom = height - pad - legend_height - p.Px(18.0f);

    PaintRows(p, x0 + p.Px(kRowInset), width - p.Px(kRowInset) * 2.0f, rows_top, rows_bottom);

    // The legend under a hairline, from the left.
    f32 legend_y = height - pad - legend_height;
    p.list()->AddLine(ImVec2(x0 + p.Px(16.0f), legend_y - p.Px(12.0f)),
                      ImVec2(x0 + width - p.Px(16.0f), legend_y - p.Px(12.0f)), p.Pack(s.border),
                      std::max(1.0f, p.Px(1.0f)));
    for (const auto& [first, last] : lines) {
      f32 hint_x = x;
      for (size_t i = first; i < last; ++i) {
        DrawHint(p, hints[i], ImVec2(hint_x, legend_y));
        hint_x += hint_widths[i] + p.Px(kLegendGap);
      }
      legend_y += p.Px(kLegendHeight + 6.0f);
    }

    ImGui::End();
    ImGui::PopStyleVar();
  }

  // The rows in a column between `top` and `bottom`, scrolled so that the cursor's stays in view.
  void PaintRows(const Painter& p, f32 left, f32 width, f32 top, f32 bottom) {
    const f32 text_width = width - p.Px(kRowPadX) * 2.0f;
    struct Placed {
      size_t index;
      f32 top;
      f32 height;
    };
    std::vector<Placed> placed;
    f32 rows_height = 0.0f;
    for (size_t i = 0; i < Rows().size(); ++i) {
      GameMenuRow& row = Rows()[i];
      if (!Shown(row)) {
        continue;
      }
      const f32 row_height = RowHeight(p, row, text_width);
      placed.push_back({i, rows_height, row_height});
      rows_height += row_height + p.Px(kRowGap);
    }
    const f32 view = std::max(0.0f, bottom - top);
    for (const Placed& row : placed) {
      if (static_cast<int>(row.index) != cursor_) {
        continue;
      }
      scroll_ = std::min(scroll_, row.top);
      scroll_ = std::max(scroll_, row.top + row.height - view);
    }
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, rows_height - p.Px(kRowGap) - view));
    ImGui::PushClipRect(ImVec2(left - p.Px(2.0f), top), ImVec2(left + width + p.Px(2.0f), bottom), true);
    for (const Placed& placement : placed) {
      PaintRow(p, placement.index, ImVec2(left, top + placement.top - scroll_), width, placement.height);
    }
    ImGui::PopClipRect();
  }

  // GXNova's Customize pages over the whole window: the sections, the rows, the chosen row's help.
  void PaintFull(ImGuiIO& io, Clock::time_point now) {
    const f32 scale = std::min(Painter::ScaleFor(io), io.DisplaySize.x / (kFullWidth + kFullMargin * 2.0f));
    const f32 shown = EaseOut(Seconds(now - opened_) / kFadeSeconds);
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##settings_menu", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    const Painter p(owner_.ui_, ImGui::GetWindowDrawList(), scale, shown);
    const DialogStyle& s = p.style();
    // To the window's very edge, which an ImGui window's own clipping leaves out.
    p.list()->PushClipRect(ImVec2(0, 0), io.DisplaySize);
    p.Rect(ImVec2(0, 0), io.DisplaySize, s.background.WithAlpha(0.97f));
    p.list()->PopClipRect();

    const f32 height = io.DisplaySize.y;
    const f32 left = std::floor((io.DisplaySize.x - p.Px(kFullWidth)) * 0.5f);
    const f32 hairline = std::max(1.0f, p.Px(1.0f));
    const f32 legend_y = height - p.Px(kPad) - p.Px(kLegendHeight);
    const f32 bottom = legend_y - p.Px(24.0f);

    // The head over the sections.
    const f32 sections_width = p.Px(kSectionsWidth);
    f32 y = p.Px(kFullTop);
    if (!page_.eyebrow.empty()) {
      p.Text(Font::kMono, kEyebrowEm, ImVec2(left, y), s.muted,
             p.Ellipsize(Font::kMono, kEyebrowEm, page_.eyebrow, sections_width), kTracking);
      y += p.LineHeight(kEyebrowEm) + p.Px(6.0f);
    }
    p.Text(Font::kTitle, kTitleEm, ImVec2(left, y), s.text,
           p.Ellipsize(Font::kTitle, kTitleEm, page_.title, sections_width));
    y += p.LineHeight(kTitleEm) + p.Px(22.0f);
    const f32 columns_top = y;

    for (size_t i = 0; i < page_.sections.size(); ++i) {
      const ImVec2 min(left, y);
      const ImVec2 max(left + sections_width, y + p.Px(kSectionHeight));
      ImGui::SetCursorScreenPos(min);
      ImGui::PushID(static_cast<int>(i) + 1000);
      if (ImGui::InvisibleButton("##section", ImVec2(max.x - min.x, max.y - min.y))) {
        ChooseSection(static_cast<int>(i));
        on_sections_ = true;
      }
      const bool hovered = ImGui::IsItemHovered();
      ImGui::PopID();
      const bool chosen = static_cast<int>(i) == section_;
      if (chosen) {
        p.Rect(min, max, Color::Lerp(s.background.WithAlpha(1.0f), s.accent, 0.14f), kRowRounding);
        if (on_sections_) {
          p.Border(min, max, s.accent, kRowRounding);
        }
        p.Rect(ImVec2(min.x, min.y + p.Px(9.0f)), ImVec2(min.x + p.Px(3.0f), max.y - p.Px(9.0f)),
               s.accent, 1.5f);
      } else if (hovered) {
        p.Rect(min, max, s.raised.WithAlpha(0.6f), kRowRounding);
      }
      p.Text(chosen ? Font::kBold : Font::kSemiBold, kSectionEm,
             ImVec2(min.x + p.Px(16.0f), (min.y + max.y - p.LineHeight(kSectionEm)) * 0.5f),
             chosen ? s.text : s.muted,
             p.Ellipsize(Font::kBold, kSectionEm, page_.sections[i].title, sections_width - p.Px(26.0f)));
      y = max.y + p.Px(4.0f);
    }

    // The chosen section's rows, its title level with the menu's.
    const f32 rows_left = left + sections_width + p.Px(kColumnGap);
    const f32 help_left = left + p.Px(kFullWidth - kHelpWidth);
    const f32 rows_width = help_left - p.Px(kColumnGap) - rows_left;
    const GameMenuSection& section = page_.sections[static_cast<size_t>(section_)];
    f32 rows_top = columns_top - p.Px(22.0f) - p.LineHeight(kSectionTitleEm);
    p.Text(Font::kTitle, kSectionTitleEm, ImVec2(rows_left + p.Px(kRowPadX), rows_top), s.text,
           p.Ellipsize(Font::kTitle, kSectionTitleEm, section.title, rows_width));
    rows_top = columns_top - p.Px(16.0f);
    if (!section.subtitle.empty()) {
      rows_top += p.Paragraph(Font::kRegular, kSubtitleEm, ImVec2(rows_left + p.Px(kRowPadX), rows_top),
                              rows_width - p.Px(kRowPadX) * 2.0f, s.muted, section.subtitle, 3) +
                  p.Px(8.0f);
    }
    PaintRows(p, rows_left, rows_width, rows_top, bottom);

    if (!on_sections_ && cursor_ >= 0) {
      PaintHelp(p, Rows()[static_cast<size_t>(cursor_)], ImVec2(help_left, columns_top), bottom);
    }

    // The legend under a hairline, from the left.
    p.list()->AddLine(ImVec2(left, legend_y - p.Px(12.0f)),
                      ImVec2(left + p.Px(kFullWidth), legend_y - p.Px(12.0f)), p.Pack(s.border), hairline);
    f32 hint_x = left;
    for (const Hint& hint : Hints()) {
      DrawHint(p, hint, ImVec2(hint_x, legend_y));
      hint_x += HintWidth(p, hint) + p.Px(kLegendGap);
    }
    ImGui::End();
    ImGui::PopStyleVar();
  }

  // The chosen row's card at the right: its picture, what it does and when a change applies.
  void PaintHelp(const Painter& p, GameMenuRow& row, ImVec2 min, f32 bottom) {
    const DialogStyle& s = p.style();
    ImTextureData* picture = row.picture ? Picture(row.picture()) : nullptr;
    std::string help = row.help;
    if (row.value_help && row.get) {
      const std::string now = row.value_help(row.get());
      help += (help.empty() || now.empty() ? "" : "\n\n") + now;
    }
    if (help.empty() && row.when.empty() && !picture) {
      return;
    }
    const f32 width = p.Px(kHelpWidth);
    const f32 pad = p.Px(kHelpPad);
    const f32 inner = width - pad * 2.0f;
    const f32 x = min.x + pad;
    // Measured, then drawn over its card.
    f32 height = 0.0f;
    for (const bool draw : {false, true}) {
      if (draw) {
        const ImVec2 max(min.x + width, std::min(bottom, min.y + height));
        p.Rect(min, max, s.raised.WithAlpha(0.55f), s.rounding);
        p.Border(min, max, s.border, s.rounding);
        p.list()->PushClipRect(min, max, true);
      }
      f32 y = min.y + pad;
      y += p.Paragraph(Font::kBold, kLabelEm, ImVec2(x, y), inner, s.text, row.label, 2, draw) + p.Px(8.0f);
      if (picture) {
        const ImVec2 pic_min(min.x + (width - p.Px(kHelpPictureWidth)) * 0.5f, y);
        const ImVec2 pic_max(pic_min.x + p.Px(kHelpPictureWidth), y + p.Px(kHelpPictureHeight));
        if (draw) {
          p.list()->AddImageRounded(picture->GetTexRef(), pic_min, pic_max, ImVec2(0, 0), ImVec2(1, 1),
                                    p.Pack(colors::kWhite), p.Px(6.0f));
          p.Border(pic_min, pic_max, colors::kWhite.WithAlpha(0.35f), 6.0f);
        }
        y = pic_max.y + p.Px(10.0f);
      }
      if (!help.empty()) {
        y += p.Paragraph(Font::kRegular, kHelpEm, ImVec2(x, y), inner, s.muted, help, 0, draw) + p.Px(10.0f);
      }
      if (!row.when.empty()) {
        if (draw) {
          p.list()->AddCircleFilled(ImVec2(x + p.Px(3.0f), y + p.LineHeight(kHelpEm) * 0.5f), p.Px(3.0f),
                                    p.Pack(s.accent));
        }
        y += p.Paragraph(Font::kSemiBold, kHelpEm, ImVec2(x + p.Px(12.0f), y), inner - p.Px(12.0f),
                         Color::Lerp(s.accent, colors::kWhite, 0.3f), row.when, 2, draw) +
             p.Px(10.0f);
      }
      height = y - min.y + pad - p.Px(10.0f);
    }
    p.list()->PopClipRect();
  }

  void PaintRow(const Painter& p, size_t index, ImVec2 min, f32 width, f32 height) {
    const DialogStyle& s = p.style();
    GameMenuRow& row = Rows()[index];
    const ImVec2 max(min.x + width, min.y + height);
    const f32 text_x = min.x + p.Px(kRowPadX);
    const f32 text_width = width - p.Px(kRowPadX) * 2.0f;
    if (row.kind == GameMenuRow::Kind::kNote) {
      p.Paragraph(Font::kRegular, kNoteEm, ImVec2(text_x, min.y + p.Px(kRowPadY * 0.5f)),
                  text_width, s.muted, row.label);
      return;
    }
    if (row.kind == GameMenuRow::Kind::kGroup) {
      // A group's title: small spaced capitals near the bottom of its place.
      p.Text(Font::kMono, kGroupEm, ImVec2(text_x, max.y - p.LineHeight(kGroupEm) - p.Px(3.0f)), s.dim,
             row.label, kTracking);
      return;
    }

    // The mouse: a click chooses the row; on a choice's chevrons it steps, elsewhere it is A.
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(static_cast<int>(index));
    const bool clicked = ImGui::InvisibleButton("##row", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    const bool selected = static_cast<int>(index) == cursor_ && !on_sections_;
    const bool editing = selected && editing_;
    if (clicked) {
      on_sections_ = false;
    }
    const f32 center_y = (min.y + max.y) * 0.5f;
    const f32 right = max.x - p.Px(kRowPadX);

    if (row.kind == GameMenuRow::Kind::kButton) {
      // A pill: the main action filled with the accent, the others outlined.
      const f32 r = height * 0.5f / p.scale();
      if (row.primary) {
        p.Rect(min, max, selected ? s.accent : s.accent.Scaled(0.85f), r);
      } else {
        p.Rect(min, max, selected ? s.hover : Color::FromRGBA(0, 0, 0, 0), r);
        p.Border(min, max, selected ? s.accent : s.border.WithAlpha(0.18f), r);
      }
      const Color ink = row.primary ? s.on_accent : s.text;
      if (row.primary) {
        p.Text(Font::kBold, kLabelEm, ImVec2(min.x + p.Px(16.0f), center_y - p.LineHeight(kLabelEm) * 0.5f), ink,
               row.label);
        if (!row.hint.empty()) {
          const f32 w = p.Measure(Font::kSemiBold, kHintEm, row.hint);
          p.Text(Font::kSemiBold, kHintEm, ImVec2(max.x - p.Px(16.0f) - w, center_y - p.LineHeight(kHintEm) * 0.5f),
                 ink, row.hint);
        }
      } else {
        const f32 w = p.Measure(Font::kSemiBold, kLabelEm, row.label);
        p.Text(Font::kSemiBold, kLabelEm, ImVec2((min.x + max.x - w) * 0.5f, center_y - p.LineHeight(kLabelEm) * 0.5f),
               selected ? s.text : s.muted, row.label);
      }
      if (clicked) {
        cursor_ = static_cast<int>(index);
        Activate(row);
      }
      return;
    }

    // The cursor's row: outlined with the accent over its tint.
    if (selected) {
      p.Rect(min, max, Color::Lerp(s.background.WithAlpha(1.0f), s.accent, 0.14f).WithAlpha(0.92f), kRowRounding);
      p.Border(min, max, s.accent, kRowRounding);
    } else if (hovered) {
      p.Rect(min, max, s.raised.WithAlpha(0.6f), kRowRounding);
    }

    const f32 value_width = ValueWidth(p, row, text_width);
    const f32 label_room = std::max(p.Px(40.0f), text_width - value_width - p.Px(8.0f));
    const f32 line = p.LineHeight(kLabelEm);
    const f32 hint_height =
        row.hint.empty() ? 0.0f : p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(0, 0), label_room, s.muted, row.hint, 2, false);
    const f32 label_y = center_y - (line + hint_height) * 0.5f;
    p.Text(Font::kSemiBold, kLabelEm, ImVec2(text_x, label_y), s.text,
           p.Ellipsize(Font::kSemiBold, kLabelEm, row.label, label_room));
    if (!row.hint.empty()) {
      p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(text_x, label_y + line), label_room,
                  row.hint_accent ? Color::Lerp(s.accent, colors::kWhite, 0.3f) : s.dim, row.hint, 2);
    }

    f32 left_arrow_end = 0.0f;
    f32 right_arrow_start = 0.0f;
    f32 leftmost = right;
    switch (row.kind) {
      case GameMenuRow::Kind::kChoice: {
        const i32 count = static_cast<i32>(row.values.size());
        const i32 current = ChoiceIndex(row);
        const std::string value = ValueText(p, row, text_width);
        const f32 arrow = p.Px(kArrow);
        const f32 gap = p.Px(kArrowGap);
        const f32 value_w = p.Measure(Font::kBold, kValueEm, value);
        const f32 value_right = right - arrow - gap;
        f32 value_left = value_right - value_w;
        const Color chevron = editing || selected ? s.accent : s.dim;
        if (editing) {
          // The value held by A: in an accent pill.
          const ImVec2 pill_min(value_left - p.Px(10.0f), center_y - p.Px(12.0f));
          const ImVec2 pill_max(value_right + p.Px(6.0f), center_y + p.Px(12.0f));
          p.Rect(pill_min, pill_max, s.accent, 12.0f);
          value_left = pill_min.x;
        }
        p.Text(Font::kBold, kValueEm, ImVec2(value_right - value_w, center_y - p.LineHeight(kValueEm) * 0.5f),
               editing ? s.on_accent : s.text, value);
        f32 left_edge = value_left;
        if (row.picture) {
          if (ImTextureData* texture = Picture(row.picture())) {
            const ImVec2 pic_min(value_left - p.Px(8.0f + kPictureWidth), center_y - p.Px(kPictureHeight) * 0.5f);
            const ImVec2 pic_max(pic_min.x + p.Px(kPictureWidth), pic_min.y + p.Px(kPictureHeight));
            p.list()->AddImageRounded(texture->GetTexRef(), pic_min, pic_max, ImVec2(0, 0), ImVec2(1, 1),
                                      p.Pack(colors::kWhite), p.Px(3.0f));
            p.Border(pic_min, pic_max, colors::kWhite.WithAlpha(0.35f), 3.0f);
            left_edge = pic_min.x;
          }
        }
        const f32 left_x = left_edge - gap * 0.6f - arrow;
        Chevron(p, ImVec2(left_x, center_y), arrow, false, current > 0 ? chevron : s.dim.WithAlpha(0.4f));
        Chevron(p, ImVec2(right - arrow, center_y), arrow, true, current < count - 1 ? chevron : s.dim.WithAlpha(0.4f));
        left_arrow_end = left_x + arrow + gap * 0.5f;
        right_arrow_start = right - arrow - gap * 0.5f;
        leftmost = left_x;
        break;
      }
      case GameMenuRow::Kind::kSwitch: {
        const bool on = row.get && row.get() != 0;
        const ImVec2 track_min(right - p.Px(kSwitchWidth), center_y - p.Px(kSwitchHeight) * 0.5f);
        const ImVec2 track_max(right, center_y + p.Px(kSwitchHeight) * 0.5f);
        p.Rect(track_min, track_max, on ? s.accent : colors::kWhite.WithAlpha(0.12f), kSwitchHeight * 0.5f);
        const f32 knob = p.Px(kSwitchHeight - 5.0f);
        const f32 knob_x = on ? track_max.x - p.Px(2.5f) - knob : track_min.x + p.Px(2.5f);
        p.list()->AddCircleFilled(ImVec2(knob_x + knob * 0.5f, center_y), knob * 0.5f,
                                  p.Pack(on ? s.on_accent : s.text));
        leftmost = track_min.x;
        break;
      }
      default:
        break;
    }
    // A value other than the default: the accent's dot before it.
    if (row.default_index >= 0 && row.get && row.get() != row.default_index) {
      p.list()->AddCircleFilled(ImVec2(leftmost - p.Px(10.0f), center_y), p.Px(2.5f), p.Pack(s.accent));
    }

    if (clicked) {
      cursor_ = static_cast<int>(index);
      const f32 mouse_x = ImGui::GetIO().MousePos.x;
      if (row.kind == GameMenuRow::Kind::kChoice && mouse_x < left_arrow_end &&
          mouse_x >= left_arrow_end - p.Px(kArrow + kArrowGap) * 1.5f) {
        Step(row, -1);
      } else if (row.kind == GameMenuRow::Kind::kChoice && mouse_x >= right_arrow_start) {
        Step(row, 1);
      } else if (editing) {
        editing_ = false;
      } else {
        Activate(row);
      }
    }
  }

  // A chevron ‹ or ›, `size` wide, centered on `left_middle.y`.
  static void Chevron(const Painter& p, ImVec2 left_middle, f32 size, bool right, Color color) {
    const f32 half = size;
    const ImU32 packed = p.Pack(color);
    const f32 thick = std::max(1.0f, p.Px(1.8f));
    const ImVec2 a = right ? ImVec2(left_middle.x, left_middle.y - half) : ImVec2(left_middle.x + size, left_middle.y - half);
    const ImVec2 b = right ? ImVec2(left_middle.x + size, left_middle.y) : ImVec2(left_middle.x, left_middle.y);
    const ImVec2 c = right ? ImVec2(left_middle.x, left_middle.y + half) : ImVec2(left_middle.x + size, left_middle.y + half);
    const ImVec2 points[] = {a, b, c};
    p.list()->AddPolyline(points, 3, packed, ImDrawFlags_None, thick);
  }

  // --- The legend: the D-pad moves, A changes, B closes; while a choice is held, the D-pad
  // changes it and A lets it go.

  struct Hint {
    enum class Icon : u8 { kDpad, kUpDown, kLeftRight, kDisc };
    Icon icon;
    const char* letter;
    Color color;
    const char* label;
  };

  std::vector<Hint> Hints() {
    if (editing_) {
      return {{Hint::Icon::kDpad, nullptr, Color{}, texts_.move},
              {Hint::Icon::kUpDown, nullptr, Color{}, texts_.change},
              {Hint::Icon::kDisc, "A", kGreen, texts_.done}};
    }
    if (on_sections_) {
      return {{Hint::Icon::kUpDown, nullptr, Color{}, texts_.move},
              {Hint::Icon::kDisc, "A", kGreen, texts_.open},
              {Hint::Icon::kDisc, "B", kRed, texts_.close}};
    }
    std::vector<Hint> hints = {{Hint::Icon::kDpad, nullptr, Color{}, texts_.move},
                               {Hint::Icon::kLeftRight, nullptr, Color{}, texts_.change}};
    if (cursor_ >= 0 && Rows()[static_cast<size_t>(cursor_)].default_index >= 0) {
      hints.push_back({Hint::Icon::kDisc, "X", kBlue, texts_.reset});
    }
    hints.push_back({Hint::Icon::kDisc, "B", kRed, Full() ? texts_.back : texts_.close});
    return hints;
  }

  static f32 IconWidth(const Painter& p, const Hint&) { return p.Px(kLegendHeight); }

  // The guitar's control of the same use, after the controller's: the fret's color on a disc's hint, else a word.
  static const char* GuitarWord([[maybe_unused]] const Hint& hint) {
#ifdef __PROSPERO__
    switch (hint.icon) {
      case Hint::Icon::kDpad: return "STRUM";
      case Hint::Icon::kUpDown: return "STRUM";
      case Hint::Icon::kLeftRight: return "KNOB";
      default: break;
    }
#endif
    return nullptr;
  }

  static f32 GuitarWidth(const Painter& p, const Hint& hint) {
    if (const char* word = GuitarWord(hint)) {
      return p.Px(5.0f) + p.Measure(Font::kCondensedBold, kLegendEm - 1.0f, word) + p.Px(12.0f);
    }
#ifdef __PROSPERO__
    return p.Px(16.0f);
#else
    return 0.0f;
#endif
  }

  static void DrawGuitar(const Painter& p, const Hint& hint, ImVec2 pos, f32 height) {
    const DialogStyle& s = p.style();
    if (const char* word = GuitarWord(hint)) {
      const f32 em = kLegendEm - 1.0f;
      const ImVec2 min(pos.x + p.Px(5.0f), pos.y), max(pos.x + GuitarWidth(p, hint), pos.y + height);
      p.Rect(min, max, s.raised, 5.0f);
      p.Text(Font::kCondensedBold, em, ImVec2(min.x + p.Px(6.0f), pos.y + (height - p.LineHeight(em)) * 0.5f), s.text, word);
    } else if (GuitarWidth(p, hint) > 0.0f) {
      const ImVec2 min(pos.x + p.Px(5.0f), pos.y + p.Px(1.0f)), max(pos.x + p.Px(15.0f), pos.y + height - p.Px(1.0f));
      p.Rect(min, max, hint.color, 4.0f);
      p.Border(min, max, colors::kWhite.WithAlpha(0.6f), 4.0f);
    }
  }

  static f32 HintWidth(const Painter& p, const Hint& hint) {
    return IconWidth(p, hint) + GuitarWidth(p, hint) + p.Px(6.0f) + p.Measure(Font::kSemiBold, kLegendEm, hint.label);
  }

  static void LayLegend(const Painter& p, const std::vector<Hint>& hints, f32 room,
                        std::vector<f32>& widths, std::vector<std::pair<size_t, size_t>>& lines) {
    size_t first = 0;
    f32 used = 0.0f;
    for (size_t i = 0; i < hints.size(); ++i) {
      widths.push_back(HintWidth(p, hints[i]));
      const f32 needed = (i > first ? p.Px(kLegendGap) : 0.0f) + widths[i];
      if (i > first && used + needed > room) {
        lines.emplace_back(first, i);
        first = i;
        used = widths[i];
      } else {
        used += needed;
      }
    }
    lines.emplace_back(first, hints.size());
  }

  static void DrawHint(const Painter& p, const Hint& hint, ImVec2 pos) {
    const DialogStyle& s = p.style();
    const f32 height = p.Px(kLegendHeight);
    const f32 icon = IconWidth(p, hint);
    const Color outline = colors::kWhite.WithAlpha(0.6f);
    const ImVec2 center(pos.x + icon * 0.5f, pos.y + height * 0.5f);
    const f32 u = p.Px(1.0f);
    const ImU32 ink = p.Pack(s.text);
    const f32 thick = std::max(1.0f, 1.4f * u);
    if (hint.icon == Hint::Icon::kDisc) {
      // An outlined disc with the button's letter in its color.
      p.list()->AddCircle(center, height * 0.5f - u, p.Pack(outline), 0, std::max(1.0f, 1.2f * u));
      const f32 letter_width = p.Measure(Font::kBold, kLegendEm, hint.letter);
      if (!dialog::DrawPadSymbol(p, center, height * 0.24f, hint.color, hint.letter))
        p.Text(Font::kBold, kLegendEm, ImVec2(center.x - letter_width * 0.5f, center.y - p.LineHeight(kLegendEm) * 0.5f),
             hint.color, hint.letter);
    } else {
      // A key: a rounded box with the D-pad's cross, or arrows up and down, or left and right.
      p.Border(ImVec2(pos.x + u, pos.y + u), ImVec2(pos.x + icon - u, pos.y + height - u), outline, 5.0f);
      if (hint.icon == Hint::Icon::kDpad) {
        p.list()->AddLine(ImVec2(center.x - 4.5f * u, center.y), ImVec2(center.x + 4.5f * u, center.y), ink, thick);
        p.list()->AddLine(ImVec2(center.x, center.y - 4.5f * u), ImVec2(center.x, center.y + 4.5f * u), ink, thick);
      } else if (hint.icon == Hint::Icon::kUpDown) {
        p.list()->AddTriangleFilled(ImVec2(center.x - 3.5f * u, center.y - 1.5f * u), ImVec2(center.x, center.y - 6.0f * u),
                                    ImVec2(center.x + 3.5f * u, center.y - 1.5f * u), ink);
        p.list()->AddTriangleFilled(ImVec2(center.x - 3.5f * u, center.y + 1.5f * u),
                                    ImVec2(center.x + 3.5f * u, center.y + 1.5f * u), ImVec2(center.x, center.y + 6.0f * u),
                                    ink);
      } else {
        p.list()->AddLine(ImVec2(center.x - 5.5f * u, center.y), ImVec2(center.x + 5.5f * u, center.y), ink, thick);
        Chevron(p, ImVec2(center.x - 5.5f * u, center.y), 3.0f * u, false, s.text);
        Chevron(p, ImVec2(center.x + 2.5f * u, center.y), 3.0f * u, true, s.text);
      }
    }
    DrawGuitar(p, hint, ImVec2(pos.x + icon, pos.y), height);
    p.Text(Font::kSemiBold, kLegendEm,
           ImVec2(pos.x + icon + GuitarWidth(p, hint) + p.Px(6.0f), pos.y + (height - p.LineHeight(kLegendEm)) * 0.5f), s.text,
           hint.label);
  }

  GameMenu& owner_;
  std::shared_ptr<GameMenuConfig> config_;
  u64 generation_;
  GameMenuPage page_;
  const Texts& texts_;
  Clock::time_point opened_;
  bool close_ = false;
  bool closed_ = false;
  /** The section chosen, and whether the input moves among the sections or in its rows. */
  int section_ = 0;
  bool on_sections_ = false;
  int cursor_ = 0;
  /** The cursor's choice held by A: up and down change it. */
  bool editing_ = false;
  f32 scroll_ = 0.0f;
  u32 held_before_ = 0;
  u32 armed_ = 0;
  std::array<Clock::time_point, kNavBits> repeat_at_{};
  /** The rows' pictures read while the panel shows (Picture), by path. */
  std::map<std::string, std::unique_ptr<ImTextureData>> pictures_;
};

// --- GameMenu.

GameMenu::GameMenu(IUISystem& ui, Setting<bool>* enabled) : ui_(ui), enabled_(enabled) {}

GameMenu::~GameMenu() = default;

void GameMenu::Attach(rex::hid::IInputSystem* input) {
  input_ = input;
}

void GameMenu::Detach() {
  input_ = nullptr;
  // The window's dialogs go with it, without closing: a next window adds its own.
  card_wanted_ = false;
  std::lock_guard lock(mutex_);
  open_ = false;
  hint_ = false;
  holds_ = {};
  nav_pressed_ = 0;
}

void GameMenu::Set(GameMenuConfig config) {
  std::shared_ptr<GameMenuConfig> replaced;
  {
    std::lock_guard lock(mutex_);
    replaced = std::move(config_);
    config_ = config.build ? std::make_shared<GameMenuConfig>(std::move(config)) : nullptr;
    ++generation_;
    // A hold under way ends: its button stays hidden from the title until let go.
    for (UserHold& hold : holds_) {
      if (hold.phase != Phase::kHandingBack) {
        hold = {};
      }
    }
  }
  // The old menu's functions go outside the lock.
  replaced.reset();
}

bool GameMenu::IsOpen() const {
  std::lock_guard lock(mutex_);
  return open_;
}

void GameMenu::Open(u32 user) {
  std::lock_guard lock(mutex_);
  if (open_ || !config_) {
    return;
  }
  open_ = true;
  opener_ = user;
  nav_pressed_ = 0;
  close_wanted_ = false;
  ui_.PostTask([this] { OpenPanel(); });
}

void GameMenu::Close() {
  std::lock_guard lock(mutex_);
  close_wanted_ = open_;
}

bool GameMenu::OpensAtPress() const {
  std::lock_guard lock(mutex_);
  return config_ && config_->hold_seconds <= 0.0f;
}

u16 GameMenu::HeldBack(u32 user) const {
  std::lock_guard lock(mutex_);
  if (!config_ || user >= holds_.size() || std::popcount(config_->button) < 2) {
    return 0;
  }
  switch (holds_[user].phase) {
    case Phase::kWithheld:
      return holds_[user].buttons;
    case Phase::kHolding:
    case Phase::kReadying:
      return config_->button;
    default:
      return 0;
  }
}

u32 GameMenu::NavBits(const rex::hid::PadState& state, u16 menu_button) {
  const u16 buttons = state.buttons;
  const i32 x = state.thumb_lx;
  const i32 y = state.thumb_ly;
  // The stick: its main direction only.
  const bool horizontal = std::abs(x) > std::abs(y);
  u32 bits = 0;
  if ((buttons & rex::hid::kPadDPadUp) || (!horizontal && y > kStickPushed)) {
    bits |= kNavUp;
  }
  if ((buttons & rex::hid::kPadDPadDown) || (!horizontal && y < -kStickPushed)) {
    bits |= kNavDown;
  }
  if ((buttons & rex::hid::kPadDPadLeft) || (horizontal && x < -kStickPushed)) {
    bits |= kNavLeft;
  }
  if ((buttons & rex::hid::kPadDPadRight) || (horizontal && x > kStickPushed)) {
    bits |= kNavRight;
  }
  if (buttons & rex::hid::kPadA) {
    bits |= kNavAccept;
  }
  if (buttons & rex::hid::kPadX) {
    bits |= kNavReset;
  }
  if (buttons & rex::hid::kPadB) {
    bits |= kNavBack;
  }
  if (buttons & (rex::hid::kPadStart | menu_button)) {
    bits |= kNavClose;
  }
  if (buttons & rex::hid::kPadLeftShoulder) {
    bits |= kNavSectionLeft;
  }
  if (buttons & rex::hid::kPadRightShoulder) {
    bits |= kNavSectionRight;
  }
  return bits;
}

HostFilterResult GameMenu::Filter(u32 user, const rex::hid::PadState& state, bool blocked, bool user_busy) {
  if (user >= holds_.size()) {
    return {};
  }
  std::lock_guard lock(mutex_);
  const u16 button = config_ ? config_->button : u16{0};
  const u16 pressed = static_cast<u16>(state.buttons & ~buttons_[user]);
  buttons_[user] = state.buttons;
  const u32 nav = NavBits(state, button);
  const u32 nav_new = nav & ~nav_held_[user];
  nav_held_[user] = nav;
  if (open_) {
    // The panel's input, taken by its next frame. What was held when it opened is not new. Until
    // the panel's block begins, the title must not see the pads either.
    nav_pressed_ |= nav_new;
    holds_[user] = {};
    hint_ = false;
    return true;
  }

  // The card at rest, where the title wants it.
  hint_ = !blocked && config_ && button != 0 && config_->hint && (!enabled_ || enabled_->Get()) &&
          config_->hint();
  hint_at_ = Clock::now();
  if (hint_) {
    RequestHoldCard();
  }
  blocked = blocked || user_busy;

  if (std::popcount(button) > 1) {
    return FilterTogether(user, state.buttons & button, pressed & button, blocked);
  }

  UserHold& hold = holds_[user];
  const Clock::time_point now = Clock::now();
  switch (hold.phase) {
    case Phase::kIdle: {
      // Another dialog has the pads, there is no menu, or the press is not the button's: the
      // title's.
      if (blocked || !config_ || button == 0 || !(pressed & button) || (enabled_ && !enabled_->Get())) {
        return {};
      }
      if (config_->condition && !config_->condition()) {
        return {};
      }
      if (config_->hold_seconds <= 0.0f) {
        // Opened by the press itself (a screen where the title has no use for the button): taken, and what is
        // held then is not new to the panel.
        open_ = true;
        opener_ = user;
        nav_pressed_ = 0;
        close_wanted_ = false;
        ui_.PostTask([this] { OpenPanel(); });
        return true;
      }
      hold.phase = Phase::kHolding;
      hold.since = now;
      hold.reads = 0;
      RequestHoldCard();
      return Hide(button);
    }
    case Phase::kHolding: {
      if (blocked || !config_ || button == 0) {
        hold = {};
        return {};
      }
      if (state.buttons & button) {
        // The screen changed during the hold (a song resumed, a video began): no menu, the card
        // goes, and the button stays hidden until let go.
        if (config_->condition && !config_->condition()) {
          hold = {};
          return Hide(button);
        }
        if (Seconds(now - hold.since) < config_->hold_seconds) {
          return Hide(button);
        }
        return HeldForItsTime(user);
      }
      // Let go before the time: the title reads the press now.
      hold.phase = Phase::kHandingBack;
      hold.since = now;
      hold.reads = 0;
      [[fallthrough]];
    }
    case Phase::kHandingBack: {
      ++hold.reads;
      if (hold.reads > kHandBackReads && now - hold.since >= kHandBackTime) {
        hold = {};
        return {};
      }
      return Add(button);
    }
    case Phase::kReadying:
      return HeldForItsTime(user);
    case Phase::kWithheld:
      break;
  }
  return {};
}

HostFilterResult GameMenu::HeldForItsTime(u32 user) {
  UserHold& hold = holds_[user];
  const u16 button = config_->button;
  const Clock::time_point now = Clock::now();
  if (config_->ready && !config_->ready()) {
    if (hold.phase != Phase::kReadying) {
      hold.phase = Phase::kReadying;
      hold.since = now;
      hold.reads = 0;
    }
    if (now - hold.since >= kReadyTime) {
      hold = {};
      return Hide(button);
    }
    HostFilterResult result = Hide(button);
    // The press the title makes itself ready with, once.
    if (++hold.reads <= kHandBackReads || now - hold.since < kHandBackTime) {
      result.add = config_->ready_button;
    }
    return result;
  }
  hold = {};
  open_ = true;
  opener_ = user;
  nav_pressed_ = 0;
  close_wanted_ = false;
  ui_.PostTask([this] { OpenPanel(); });
  return true;
}

HostFilterResult GameMenu::FilterTogether(u32 user, u16 down, u16 pressed, bool blocked) {
  UserHold& hold = holds_[user];
  const u16 button = config_->button;
  const Clock::time_point now = Clock::now();
  if (blocked || (enabled_ && !enabled_->Get())) {
    hold = {};
    return {};
  }
  if (hold.phase == Phase::kReadying) {
    return HeldForItsTime(user);
  }
  const bool all = down == button;
  if (hold.phase == Phase::kHolding) {
    // Let go early, or the screen changed: nothing for the title, which never saw them pressed
    // together.
    if (!all || (config_->condition && !config_->condition())) {
      hold = {};
      return Hide(button);
    }
    return Seconds(now - hold.since) < config_->hold_seconds ? Hide(button) : HeldForItsTime(user);
  }
  if (all && pressed != 0 && (!config_->condition || config_->condition())) {
    hold = {};
    hold.phase = Phase::kHolding;
    hold.since = now;
    RequestHoldCard();
    return Hide(button);
  }
  switch (hold.phase) {
    case Phase::kIdle: {
      // One of them alone: it waits for the others where the title asks.
      const u16 waits = pressed != 0 && config_->withheld && (!config_->condition || config_->condition())
                            ? static_cast<u16>(pressed & config_->withheld())
                            : u16{0};
      if (waits == 0) {
        return {};
      }
      hold.phase = Phase::kWithheld;
      hold.since = now;
      hold.buttons = waits;
      return Hide(waits);
    }
    case Phase::kWithheld:
      if ((down & hold.buttons) == hold.buttons && now - hold.since < kTogetherTime) {
        return Hide(hold.buttons);
      }
      // Alone after all: the title reads the press now.
      hold.phase = Phase::kHandingBack;
      hold.since = now;
      hold.reads = 0;
      [[fallthrough]];
    case Phase::kHandingBack:
      if (++hold.reads > kHandBackReads && now - hold.since >= kHandBackTime) {
        hold = {};
        return {};
      }
      return Add(hold.buttons);
    default:
      return {};
  }
}

std::string GameMenu::CardLabel() const {
  std::lock_guard lock(mutex_);
  return config_ ? config_->card_label : std::string();
}

std::vector<std::pair<std::string, std::string>> GameMenu::CardRows() const {
  std::lock_guard lock(mutex_);
  return config_ ? config_->card_rows : std::vector<std::pair<std::string, std::string>>();
}

bool GameMenu::CardSmall() const {
  std::lock_guard lock(mutex_);
  return config_ && config_->card_small;
}

f32 GameMenu::HoldProgress(f32& hold_seconds, u16& button, bool& hint) const {
  std::lock_guard lock(mutex_);
  hold_seconds = config_ ? config_->hold_seconds : 0.0f;
  button = config_ ? config_->button : u16{0};
  const Clock::time_point now = Clock::now();
  hint = hint_ && !open_ && now - hint_at_ < std::chrono::milliseconds(500);
  f32 longest = 0.0f;
  for (const UserHold& hold : holds_) {
    if (hold.phase == Phase::kHolding) {
      longest = std::max(longest, Seconds(now - hold.since));
    }
  }
  return longest;
}

void GameMenu::RequestHoldCard() {
  if (!card_wanted_.exchange(true)) {
    ui_.PostTask([this] { OpenHoldCard(); });
  }
}

void GameMenu::OpenHoldCard() {
  if (!input_) {
    card_wanted_ = false;
    return;
  }
  ui_.AddDialog(std::make_unique<HoldCard>(*this, ui_.GetOverlayLanguage()));
}

void GameMenu::OpenPanel() {
  std::shared_ptr<GameMenuConfig> config;
  u64 generation = 0;
  u32 opener = 0;
  {
    std::lock_guard lock(mutex_);
    config = config_;
    generation = generation_;
    opener = opener_;
    if (!input_ || !config || !config->build || !open_) {
      open_ = false;
      return;
    }
  }
  const u32 language = ui_.GetOverlayLanguage();
  if (config->opening) {
    config->opening(opener);
  }
  GameMenuPage page = config->build(language);
  REXUI_INFO("[game_menu] Open: {} ({} rows)", page.title, page.rows.size());
  ui_.AddDialog(
      std::make_unique<Panel>(*this, std::move(config), generation, std::move(page), language));
}

}  // namespace rex::ui
