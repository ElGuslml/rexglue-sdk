/**
 * @file        ui/player_bar.cpp
 * @brief       The players' places over a title's main menu (see ui/player_bar.h)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the feat/player-slots branch of ElGuslml/rexglue-sdk (RECOMP.md).
 */

#include "ui/player_bar.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>

#include <rex/logging/log_category.h>
#include <rex/ui/style.h>
#include <rex/ui/ui_system.h>

#include "ui/overlay/dialog_draw.h"
#include "ui/overlay/thumbnails.h"

// A PS5's names of the buttons, as in the game menu.
#ifdef __PROSPERO__
#define PAD_START "OPTIONS"
#define PAD_BACK "TOUCH PAD"
#else
#define PAD_START "START"
#define PAD_BACK "BACK"
#endif

namespace rex::ui {
namespace {

using Clock = std::chrono::steady_clock;
using Font = DialogFont;
using dialog::Painter;
using rex::hid::IInputSystem;
using HostFilterResult = IInputSystem::HostFilterResult;

constexpr u32 kPlayers = IInputSystem::kMaxUsers;

/** The bar counts as offered for this long after the title's last Offer (a few frames). */
constexpr auto kOfferWindow = std::chrono::milliseconds(150);
/** What a short BACK of user 0 gives the title, as the game menu's. */
constexpr auto kHandBackTime = std::chrono::milliseconds(60);
constexpr u32 kHandBackReads = 2;
constexpr i32 kStickPushed = 20000;

// A panel's input, one bit each.
enum Nav : u32 {
  kNavUp = 1u << 0,
  kNavDown = 1u << 1,
  kNavLeft = 1u << 2,
  kNavRight = 1u << 3,
  kNavAccept = 1u << 4,
  kNavBack = 1u << 5,  /**< B: out of a list, then out of the panel. */
  kNavReset = 1u << 6, /**< X: the row's default value. */
  kNavClose = 1u << 7, /**< Start or BACK. */
};
constexpr u32 kNavDirections = kNavUp | kNavDown | kNavLeft | kNavRight;
constexpr u32 kDirections = 4;
// A held direction repeats: first after kRepeatDelay, then every kRepeatInterval.
constexpr auto kRepeatDelay = std::chrono::milliseconds(380);
constexpr auto kRepeatInterval = std::chrono::milliseconds(90);

// The layout, in pixels of a 720-line screen; a text's size is Painter's em (its line, 1.2 em).
constexpr f32 kCardWidth = 236.0f, kCardHeight = 34.0f, kCardGap = 10.0f;
constexpr f32 kCardRounding = 8.0f;
constexpr f32 kCardPad = 10.0f;
constexpr f32 kIconSize = 20.0f;
constexpr f32 kNameEm = 10.5f, kDeviceEm = 7.5f, kNumberEm = 8.0f, kPressEm = 12.0f;
constexpr f32 kPillHeight = 15.0f, kPillEm = 7.5f;
constexpr f32 kPanelPad = 14.0f, kPanelGap = 6.0f;
constexpr f32 kButtonHeight = 28.0f, kChoiceHeight = 38.0f;
constexpr f32 kRowEm = 10.5f, kLabelEm = 7.5f, kHeadEm = 13.0f, kHintEm = 8.5f;
constexpr f32 kThumbWidth = 18.0f, kThumbHeight = 28.0f;
constexpr f32 kChevron = 4.5f;
// A choice's values listed: a row's height, without and with pictures, and how many show at once.
constexpr f32 kValueHeight = 25.0f, kPictureValueHeight = 40.0f;
constexpr int kValuesShown = 8, kPictureValuesShown = 7;
constexpr int kListPage = 6;  // Left and right in a list.
constexpr f32 kFadeSeconds = 0.18f;
constexpr f32 kPanelSeconds = 0.14f;
constexpr f32 kFlashSeconds = 0.9f;

struct Texts {
  const char* press_start;
  const char* player; /**< Before the number, where the title gives no name. */
  const char* controller;
  const char* guitar;
  const char* drums;
  const char* keyboard;
  const char* with_this;  /**< The keyboard is user 0's too. */
  const char* own_player; /**< It is a player of its own. */
  const char* keyboard_joins; /**< Which key joins, after it. */
  const char* controller_joins;
  const char* leave;
  const char* close;
};

// XLanguage (IUISystem::GetOverlayLanguage) -> texts; the languages the fonts do not have get
// English.
const Texts& TextsFor(u32 language) {
  static const Texts kEnglish = {"PRESS " PAD_START "", "Player", "Controller", "Guitar", "Drums",
                                 "Keyboard", "With this player", "Another player",
                                 "The keyboard joins with", "The controller joins with", "Leave",
                                 "Close"};
  static const Texts kJapanese = {"" PAD_START "を押す", "プレイヤー", "コントローラー", "ギター",
                                  "ドラム", "キーボード", "このプレイヤー", "別のプレイヤー",
                                  "キーボードの参加キー:", "コントローラーの参加ボタン:", "抜ける",
                                  "閉じる"};
  static const Texts kGerman = {"" PAD_START " DRÜCKEN", "Spieler", "Controller", "Gitarre", "Schlagzeug",
                                "Tastatur", "Bei diesem Spieler", "Eigener Spieler",
                                "Die Tastatur steigt ein mit", "Der Controller steigt ein mit",
                                "Aussteigen", "Schließen"};
  static const Texts kFrench = {"APPUYEZ SUR " PAD_START "", "Joueur", "Manette", "Guitare", "Batterie",
                                "Clavier", "Avec ce joueur", "Un autre joueur",
                                "Le clavier rejoint avec", "La manette rejoint avec", "Quitter",
                                "Fermer"};
  static const Texts kSpanish = {"PULSA " PAD_START "", "Jugador", "Mando", "Guitarra", "Batería",
                                 "Teclado", "Con este jugador", "Otro jugador",
                                 "El teclado se une con", "El mando se une con", "Salir",
                                 "Cerrar"};
  static const Texts kItalian = {"PREMI " PAD_START "", "Giocatore", "Controller", "Chitarra", "Batteria",
                                 "Tastiera", "Con questo giocatore", "Un altro giocatore",
                                 "La tastiera si unisce con", "Il controller si unisce con", "Esci",
                                 "Chiudi"};
  static const Texts kPortuguese = {"APERTE " PAD_START "", "Jogador", "Controle", "Guitarra", "Bateria",
                                    "Teclado", "Com este jogador", "Outro jogador",
                                    "O teclado entra com", "O controle entra com", "Sair",
                                    "Fechar"};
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

f32 Seconds(Clock::duration duration) {
  return std::chrono::duration<f32>(duration).count();
}

f32 EaseOut(f32 t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

// The console's kinds of controller (XINPUT_CAPABILITIES' SubType), as the title is told.
bool IsGuitar(u8 subtype) {
  return subtype == 0x06 || subtype == 0x07 || subtype == 0x0B;
}
bool IsDrums(u8 subtype) {
  return subtype == 0x08;
}

enum class Icon : u8 { kController, kGuitar, kDrums, kKeyboard };

/** An icon in a square of `size` at `min`, drawn with the text's color. */
void DrawIcon(const Painter& p, Icon icon, ImVec2 min, f32 size, Color color) {
  ImDrawList* list = p.list();
  const ImU32 ink = p.Pack(color);
  const ImU32 hole = p.Pack(p.style().raised);
  const f32 u = size / 20.0f;  // drawn on a 20-unit square
  const auto at = [&](f32 x, f32 y) { return ImVec2(min.x + x * u, min.y + y * u); };
  switch (icon) {
    case Icon::kGuitar: {
      // A headstock with its six pegs.
      const ImVec2 body[] = {at(5.5f, 2.0f), at(14.5f, 2.0f), at(12.8f, 18.0f), at(7.2f, 18.0f)};
      list->AddConvexPolyFilled(body, 4, ink);
      for (const f32 y : {4.6f, 8.8f, 13.0f}) {
        list->AddCircleFilled(at(3.2f + (y - 4.6f) * 0.1f, y), 1.7f * u, ink);
        list->AddCircleFilled(at(16.8f - (y - 4.6f) * 0.1f, y), 1.7f * u, ink);
      }
      break;
    }
    case Icon::kDrums: {
      // A drum with its two sticks.
      list->AddLine(at(2.5f, 1.5f), at(10.5f, 8.0f), ink, 1.6f * u);
      list->AddLine(at(17.5f, 1.5f), at(9.5f, 8.0f), ink, 1.6f * u);
      list->AddRectFilled(at(2.5f, 9.5f), at(17.5f, 16.0f), ink);
      list->AddEllipseFilled(at(10.0f, 16.0f), ImVec2(7.5f * u, 2.6f * u), ink);
      list->AddEllipseFilled(at(10.0f, 9.5f), ImVec2(7.5f * u, 2.6f * u), hole);
      list->AddEllipse(at(10.0f, 9.5f), ImVec2(7.5f * u, 2.6f * u), ink, 0.0f, 0,
                       std::max(1.0f, 1.3f * u));
      break;
    }
    case Icon::kKeyboard: {
      list->AddRectFilled(at(1.0f, 4.5f), at(19.0f, 15.5f), ink, 2.2f * u);
      for (int row = 0; row < 2; ++row) {
        for (int key = 0; key < 5; ++key) {
          const f32 x = 3.2f + static_cast<f32>(key) * 2.9f;
          const f32 y = 6.6f + static_cast<f32>(row) * 2.9f;
          list->AddRectFilled(at(x, y), at(x + 1.8f, y + 1.8f), hole);
        }
      }
      list->AddRectFilled(at(6.1f, 12.3f), at(13.9f, 13.9f), hole);
      break;
    }
    case Icon::kController: {
      // The two grips, the body, the D-pad and the buttons.
      list->AddCircleFilled(at(5.2f, 11.2f), 4.6f * u, ink);
      list->AddCircleFilled(at(14.8f, 11.2f), 4.6f * u, ink);
      list->AddRectFilled(at(5.2f, 6.6f), at(14.8f, 13.2f), ink);
      list->AddRectFilled(at(3.0f, 9.7f), at(7.4f, 11.1f), hole);
      list->AddRectFilled(at(4.5f, 8.2f), at(5.9f, 12.6f), hole);
      list->AddCircleFilled(at(13.4f, 11.4f), 1.1f * u, hole);
      list->AddCircleFilled(at(15.8f, 9.4f), 1.1f * u, hole);
      break;
    }
  }
}

/** A button's name in a pill, filled from the left by `fill` (0 to 1). Returns its width. */
f32 DrawPill(const Painter& p, ImVec2 right_middle, std::string_view name, f32 fill) {
  const DialogStyle& s = p.style();
  const f32 text_width = p.Measure(Font::kCondensedBold, kPillEm, name, 0.08f);
  const f32 width = text_width + p.Px(12.0f);
  const f32 height = p.Px(kPillHeight);
  const ImVec2 min(right_middle.x - width, right_middle.y - height * 0.5f);
  const ImVec2 max(right_middle.x, min.y + height);
  p.Rect(min, max, s.raised, kPillHeight * 0.5f);
  if (fill > 0.0f) {
    p.list()->PushClipRect(min, ImVec2(min.x + width * std::min(fill, 1.0f), max.y), true);
    p.Rect(min, max, s.accent, kPillHeight * 0.5f);
    p.list()->PopClipRect();
  }
  p.Border(min, max, s.border, kPillHeight * 0.5f);
  p.Text(Font::kCondensedBold, kPillEm,
         ImVec2(min.x + (width - text_width) * 0.5f,
                min.y + (height - p.LineHeight(kPillEm)) * 0.5f),
         fill >= 0.5f ? s.on_accent : s.muted, name, 0.08f);
  return width;
}

}  // namespace

// --- The bar, with the players' panels.

/** Drawn with the overlays, under the SDK's dialogs. Every hook runs on the UI thread. */
class PlayerBar::Bar final : public DialogBase {
 public:
  Bar(PlayerBar& owner, u32 language)
      : owner_(owner), language_(language), texts_(TextsFor(language)), changed_(Clock::now()) {}

  /** Destroyed as it closes, or with the others (CancelPrompts): a next offer adds a bar again. */
  ~Bar() override {
    for (u32 user = 0; user < kPlayers; ++user) {
      owner_.Close(user);
      if (panels_[user].shown) {
        Closed(user);
      }
    }
    owner_.bar_wanted_ = false;
  }

  /** Drawn with the title's frames. */
  bool NeedsContinuousPaint() const override { return false; }

  bool Draw(ImGuiIO& io) override {
    const Clock::time_point now = Clock::now();
    std::shared_ptr<PlayerBarConfig> config;
    {
      std::lock_guard lock(owner_.mutex_);
      config = owner_.config_;
    }
    IInputSystem* input = owner_.input_.load();
    const bool offered = input && config && owner_.Offered();
    if (offered != offered_) {
      // From where the other fade had got to.
      const f32 passed = std::min(1.0f, Seconds(now - changed_) / kFadeSeconds);
      changed_ = now - std::chrono::duration_cast<Clock::duration>(
                           std::chrono::duration<f32>(kFadeSeconds * (1.0f - passed)));
      offered_ = offered;
    }
    const f32 passed = std::min(1.0f, Seconds(now - changed_) / kFadeSeconds);
    const f32 alpha = offered ? passed : 1.0f - passed;
    if (!config || !input || (!offered && alpha <= 0.0f)) {
      return false;
    }

    const IInputSystem::PlayerPlaces places = input->GetPlayerPlaces();
    u32 joined = 0;
    for (u32 user = 0; user < kPlayers; ++user) {
      if (places.users[user].joined) {
        joined |= 1u << user;
        if (!(joined_before_ & (1u << user))) {
          joined_at_[user] = seen_ ? now : Clock::time_point{};
        }
      }
    }
    joined_before_ = joined;
    seen_ = true;
    owner_.joined_ = joined;

    const Painter p(owner_.ui_, ImGui::GetBackgroundDrawList(), Painter::ScaleFor(io), alpha);
    const f32 room = io.DisplaySize.x - p.Px(24.0f);
    const f32 gap = p.Px(kCardGap);
    const f32 width =
        std::min(p.Px(kCardWidth), (room - gap * static_cast<f32>(kPlayers - 1)) / kPlayers);
    const f32 height = p.Px(kCardHeight);
    const f32 total = width * kPlayers + gap * static_cast<f32>(kPlayers - 1);
    const f32 left = std::floor((io.DisplaySize.x - total) * 0.5f);
    // Rising from the window's bottom as it fades in.
    const f32 top = std::floor(io.DisplaySize.y - p.Px(config->bottom) - height +
                               (1.0f - EaseOut(alpha)) * p.Px(10.0f));
    for (u32 user = 0; user < kPlayers; ++user) {
      const ImVec2 min(left + (width + gap) * static_cast<f32>(user), top);
      const IInputSystem::PlayerPlace& place = places.users[user];
      if (!place.joined) {
        PaintFree(p, min, width, now);
        if (panels_[user].shown) {
          panels_[user] = {};
          Closed(user);
        }
        continue;
      }
      std::string name = config->name ? config->name(user) : std::string();
      if (name.empty()) {
        name = std::string(texts_.player) + " " + std::to_string(user + 1);
      }
      PaintPlayer(p, min, width, user, name, places, now);
      PaintPanel(p, min, width, user, name, places, *input, now);
    }
    return true;
  }

 private:
  using Row = GameMenuRow;
  using Kind = GameMenuRow::Kind;

  struct PanelState {
    bool shown = false;
    Clock::time_point since{};
    /** The title's rows, then the bar's own. */
    std::vector<Row> rows;
    int keyboard = -1; /**< The keyboard's row, for its texts. */
    int cursor = 0;
    int list = -1; /**< The row whose values are listed, -1 for none. */
    int list_cursor = 0;
    int list_top = 0; /**< The first value that shows. */
    u32 held_before = 0;
    u32 armed = 0; /**< The directions pressed while the panel shows. */
    std::array<Clock::time_point, kDirections> repeat_at{};
  };

  void PaintFree(const Painter& p, ImVec2 min, f32 width, Clock::time_point now) const {
    const DialogStyle& s = p.style();
    const ImVec2 max(min.x + width, min.y + p.Px(kCardHeight));
    p.Rect(min, max, s.background.WithAlpha(0.66f), kCardRounding);
    p.Border(min, max, s.border, kCardRounding);
    // Slowly brighter and dimmer: it waits for someone.
    const f32 t = std::chrono::duration<f32>(now.time_since_epoch() % std::chrono::seconds(1000))
                      .count();
    const f32 glow = 0.72f + 0.28f * std::sin(t * 2.4f);
    const f32 text_width = p.Measure(Font::kCondensedBold, kPressEm, texts_.press_start, 0.1f);
    p.Text(Font::kCondensedBold, kPressEm,
           ImVec2(min.x + (width - text_width) * 0.5f,
                  (min.y + max.y - p.LineHeight(kPressEm)) * 0.5f),
           s.text.WithAlpha(glow), texts_.press_start, 0.1f);
  }

  /** What a place plays with: "Guitar", "Controller + Keyboard", or the controller's own name. */
  std::string DeviceText(const IInputSystem::PlayerPlace& place, bool full) const {
    const char* kind = IsGuitar(place.subtype)  ? texts_.guitar
                       : IsDrums(place.subtype) ? texts_.drums
                                                : texts_.controller;
    if (place.controller && place.keyboard) {
      const std::string controller =
          full && !place.device.empty() ? place.device : std::string(texts_.controller);
      return controller + " + " + texts_.keyboard;
    }
    if (place.keyboard) {
      return texts_.keyboard;
    }
    return place.device.empty() ? std::string(kind) : place.device;
  }

  static Icon IconOf(const IInputSystem::PlayerPlace& place) {
    return IsGuitar(place.subtype)  ? Icon::kGuitar
           : IsDrums(place.subtype) ? Icon::kDrums
           : place.controller       ? Icon::kController
                                    : Icon::kKeyboard;
  }

  void PaintPlayer(const Painter& p, ImVec2 min, f32 width, u32 user, const std::string& name,
                   const IInputSystem::PlayerPlaces& places, Clock::time_point now) const {
    const DialogStyle& s = p.style();
    const IInputSystem::PlayerPlace& place = places.users[user];
    const ImVec2 max(min.x + width, min.y + p.Px(kCardHeight));
    const f32 middle = (min.y + max.y) * 0.5f;
    p.Rect(min, max, s.background, kCardRounding);
    // Lit as the player comes in, then plain; lit too while its panel is open.
    const f32 flash = joined_at_[user] == Clock::time_point{}
                          ? 0.0f
                          : 1.0f - std::min(1.0f, Seconds(now - joined_at_[user]) / kFlashSeconds);
    if (flash > 0.0f) {
      p.Rect(min, max, s.accent.WithAlpha(0.35f * flash), kCardRounding);
    }
    p.Border(min, max,
             panels_[user].shown ? s.accent
                                 : Color::Lerp(s.border.WithAlpha(0.16f), s.accent, flash),
             kCardRounding);

    const std::string number = std::to_string(user + 1);
    f32 x = min.x + p.Px(kCardPad);
    p.Text(Font::kMono, kNumberEm, ImVec2(x, middle - p.LineHeight(kNumberEm) * 0.5f), s.dim,
           number);
    x += p.Measure(Font::kMono, kNumberEm, number) + p.Px(7.0f);
    const f32 icon = p.Px(kIconSize);
    DrawIcon(p, IconOf(place), ImVec2(x, middle - icon * 0.5f), icon, s.text);
    x += icon + p.Px(8.0f);

    // The button that opens its panel, filling while it is held.
    const bool keys = place.keyboard && !place.controller && !places.keyboard_back.empty();
    const f32 pill = DrawPill(p, ImVec2(max.x - p.Px(8.0f), middle),
                              keys ? std::string_view(places.keyboard_back) : PAD_BACK,
                              owner_.HoldProgress(user));
    const f32 text_room = max.x - p.Px(8.0f) - pill - p.Px(8.0f) - x;
    const f32 name_height = p.LineHeight(kNameEm);
    const f32 device_height = p.LineHeight(kDeviceEm);
    const f32 y = middle - (name_height + device_height) * 0.5f;
    p.Text(Font::kBold, kNameEm, ImVec2(x, y), s.text,
           p.Ellipsize(Font::kBold, kNameEm, name, text_room));
    p.Text(Font::kSemiBold, kDeviceEm, ImVec2(x, y + name_height), s.muted,
           p.Ellipsize(Font::kSemiBold, kDeviceEm, DeviceText(place, false), text_room));
  }

  // --- A player's panel.

  static bool Shown(Row& row) { return !row.shown || row.shown(); }

  static bool Selectable(Row& row) {
    return row.kind != Kind::kNote && row.kind != Kind::kGroup && Shown(row);
  }

  static int ValueIndex(Row& row) {
    const int count = static_cast<int>(row.values.size());
    return row.get ? std::clamp(static_cast<int>(row.get()), 0, std::max(count - 1, 0)) : 0;
  }

  /** The title's rows and the bar's: the keyboard's for user 0, to leave, to close. */
  void BuildRows(PanelState& panel, u32 user, IInputSystem& input) {
    panel.rows.clear();
    std::shared_ptr<PlayerBarConfig> config;
    {
      std::lock_guard lock(owner_.mutex_);
      config = owner_.config_;
    }
    if (config && config->rows) {
      panel.rows = config->rows(user, language_);
    }
    panel.keyboard = -1;
    if (user == 0) {
      Row keyboard;
      keyboard.kind = Kind::kChoice;
      keyboard.values = {texts_.with_this, texts_.own_player};
      keyboard.get = [&input] { return input.GetPlayerPlaces().keyboard_apart ? 1 : 0; };
      keyboard.set = [&input](i32 apart) { input.SetKeyboardApart(apart != 0); };
      keyboard.shown = [&input] { return input.GetPlayerPlaces().keyboard_on; };
      keyboard.default_index = 0;
      keyboard.hint_accent = true;
      panel.keyboard = static_cast<int>(panel.rows.size());
      panel.rows.push_back(std::move(keyboard));
    }
    Row leave;
    leave.kind = Kind::kButton;
    leave.label = texts_.leave;
    leave.press = [this, user, &input] {
      input.SetPlayerJoined(user, false);
      REXUI_INFO("[player_bar] Player {} leaves", user + 1);
      owner_.Close(user);
    };
    panel.rows.push_back(std::move(leave));
    Row close;
    close.kind = Kind::kButton;
    close.label = texts_.close;
    close.press = [this, user] { owner_.Close(user); };
    panel.rows.push_back(std::move(close));
  }

  /** The keyboard's row, apart: of the two devices, the one that is not this player's. */
  void UpdateKeyboardRow(PanelState& panel, const IInputSystem::PlayerPlace& place,
                         const IInputSystem::PlayerPlaces& places) const {
    if (panel.keyboard < 0) {
      return;
    }
    Row& row = panel.rows[static_cast<size_t>(panel.keyboard)];
    row.label =
        places.keyboard_apart && place.keyboard ? texts_.controller : texts_.keyboard;
    row.hint.clear();
    if (!places.keyboard_apart) {
      return;
    }
    bool keyboard_placed = false;
    for (const IInputSystem::PlayerPlace& other : places.users) {
      keyboard_placed = keyboard_placed || (other.joined && other.keyboard);
    }
    if (!keyboard_placed) {
      row.hint = std::string(texts_.keyboard_joins) + " " +
                 (places.keyboard_start.empty() ? PAD_START : places.keyboard_start);
    } else if (place.keyboard) {
      row.hint = std::string(texts_.controller_joins) + " " PAD_START;
    }
  }

  /** The presses, with those of a direction held on. */
  static u32 Fired(PanelState& panel, u32 pressed, u32 held, Clock::time_point now) {
    panel.armed = (panel.armed | (pressed & kNavDirections)) & held;
    u32 fired = pressed;
    for (u32 i = 0; i < kDirections; ++i) {
      const u32 bit = 1u << i;
      if (!(panel.armed & bit)) {
        continue;
      }
      if ((pressed & bit) || !(panel.held_before & bit)) {
        panel.repeat_at[i] = now + kRepeatDelay;
      } else if (now >= panel.repeat_at[i]) {
        fired |= bit;
        panel.repeat_at[i] = now + kRepeatInterval;
      }
    }
    panel.held_before = held;
    return fired;
  }

  void HandleList(PanelState& panel, u32 user, u32 fired, u32 pressed) {
    Row& row = panel.rows[static_cast<size_t>(panel.list)];
    const int count = static_cast<int>(row.values.size());
    if (fired & kNavUp) {
      // Around the ends with a press, not while held.
      panel.list_cursor = panel.list_cursor > 0     ? panel.list_cursor - 1
                          : (pressed & kNavUp) != 0 ? count - 1
                                                    : 0;
    }
    if (fired & kNavDown) {
      panel.list_cursor = panel.list_cursor < count - 1 ? panel.list_cursor + 1
                          : (pressed & kNavDown) != 0   ? 0
                                                        : count - 1;
    }
    if (fired & kNavLeft) {
      panel.list_cursor = std::max(0, panel.list_cursor - kListPage);
    }
    if (fired & kNavRight) {
      panel.list_cursor = std::min(count - 1, panel.list_cursor + kListPage);
    }
    if (pressed & kNavAccept) {
      if (row.set && panel.list_cursor != ValueIndex(row)) {
        row.set(panel.list_cursor);
      }
      panel.list = -1;
    } else if (pressed & kNavBack) {
      panel.list = -1;
    }
    if (pressed & kNavClose) {
      owner_.Close(user);
    }
  }

  void HandleRows(PanelState& panel, u32 user, u32 fired, u32 pressed) {
    const int count = static_cast<int>(panel.rows.size());
    const auto move = [&](int from, int direction) {
      int i = from;
      for (int step = 0; step < count; ++step) {
        i = (i + direction + count) % count;
        if (Selectable(panel.rows[static_cast<size_t>(i)])) {
          return i;
        }
      }
      return from;
    };
    // On a row that shows and can be chosen (one may go as another changes).
    if (!Selectable(panel.rows[static_cast<size_t>(panel.cursor)])) {
      panel.cursor = move(panel.cursor, 1);
    }
    if (fired & kNavUp) {
      panel.cursor = move(panel.cursor, -1);
    }
    if (fired & kNavDown) {
      panel.cursor = move(panel.cursor, 1);
    }
    Row& row = panel.rows[static_cast<size_t>(panel.cursor)];
    if (row.kind == Kind::kChoice && row.set && !row.values.empty()) {
      const int index = ValueIndex(row);
      const int last = static_cast<int>(row.values.size()) - 1;
      if ((fired & kNavLeft) && index > 0) {
        row.set(index - 1);
      } else if ((fired & kNavRight) && index < last) {
        row.set(index + 1);
      } else if ((pressed & kNavReset) && row.default_index >= 0 && index != row.default_index) {
        row.set(row.default_index);
      } else if (pressed & kNavAccept) {
        panel.list = panel.cursor;
        panel.list_cursor = index;
        panel.list_top = 0;
      }
    } else if (row.kind == Kind::kSwitch && row.get && row.set) {
      if (pressed & (kNavAccept | kNavLeft | kNavRight)) {
        row.set(row.get() != 0 ? 0 : 1);
      }
    } else if (row.kind == Kind::kButton && row.press && (pressed & kNavAccept)) {
      row.press();
    }
    if (pressed & (kNavBack | kNavClose)) {
      owner_.Close(user);
    }
  }

  static f32 RowHeight(const Painter& p, const Row& row, f32 text_width) {
    const f32 hint = row.hint.empty()
                         ? 0.0f
                         : p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(0, 0), text_width,
                                       Color{}, row.hint, 3, false) +
                               p.Px(6.0f);
    switch (row.kind) {
      case Kind::kChoice:
      case Kind::kSwitch:
        return p.Px(kChoiceHeight) + hint;
      case Kind::kNote:
        return p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(0, 0), text_width, Color{}, row.label,
                           4, false) +
               p.Px(8.0f);
      case Kind::kGroup:
        return p.Px(20.0f);
      default:
        return p.Px(kButtonHeight) + hint;
    }
  }

  void PaintPanel(const Painter& bar, ImVec2 card_min, f32 card_width, u32 user,
                  const std::string& name, const IInputSystem::PlayerPlaces& places,
                  IInputSystem& input, Clock::time_point now) {
    PanelState& panel = panels_[user];
    bool open = false;
    u32 pressed = 0;
    u32 held = 0;
    {
      std::lock_guard lock(owner_.mutex_);
      Player& player = owner_.players_[user];
      open = player.open;
      pressed = std::exchange(player.nav_pressed, 0u);
      held = player.nav_held;
    }
    if (open != panel.shown) {
      panel = {};
      panel.shown = open;
      panel.since = now;
      if (open) {
        BuildRows(panel, user, input);
      } else {
        Closed(user);
      }
    }
    if (!open) {
      return;
    }
    const IInputSystem::PlayerPlace& place = places.users[user];
    UpdateKeyboardRow(panel, place, places);
    const u32 fired = Fired(panel, pressed, held, now);
    if (panel.list >= 0) {
      HandleList(panel, user, fired, pressed);
    } else {
      HandleRows(panel, user, fired, pressed);
    }

    const f32 shown = EaseOut(Seconds(now - panel.since) / kPanelSeconds);
    Painter p = bar;
    p.set_alpha(bar.alpha() * shown);
    const DialogStyle& s = p.style();
    const f32 pad = p.Px(kPanelPad);
    const f32 text_width = card_width - pad * 2.0f;
    const std::string device = DeviceText(place, true);
    const f32 head_height = p.LineHeight(kHeadEm);
    const f32 device_height =
        p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(0, 0), text_width, s.muted, device, 2, false);
    f32 body = 0.0f;
    if (panel.list >= 0) {
      body = ListHeight(p, panel);
    } else {
      for (Row& row : panel.rows) {
        body += Shown(row) ? RowHeight(p, row, text_width) : 0.0f;
      }
    }
    const f32 height = pad * 2.0f + head_height + device_height + p.Px(10.0f) + body;
    const f32 bottom = card_min.y - p.Px(kPanelGap) + (1.0f - shown) * p.Px(12.0f);
    const ImVec2 min(card_min.x, std::floor(bottom - height));
    const ImVec2 max(card_min.x + card_width, bottom);
    p.Shadow(min, max, s.rounding);
    p.Rect(min, max, s.background.WithAlpha(0.95f), s.rounding);
    p.Border(min, max, s.border, s.rounding);

    const f32 x = min.x + pad;
    f32 y = min.y + pad;
    p.Text(Font::kBold, kHeadEm, ImVec2(x, y), s.text,
           p.Ellipsize(Font::kBold, kHeadEm, name, text_width));
    y += head_height;
    p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(x, y), text_width, s.muted, device, 2);
    y += device_height + p.Px(10.0f);
    if (panel.list >= 0) {
      PaintList(p, panel, ImVec2(min.x + p.Px(6.0f), y), card_width - p.Px(12.0f));
      return;
    }
    for (int i = 0; i < static_cast<int>(panel.rows.size()); ++i) {
      Row& row = panel.rows[static_cast<size_t>(i)];
      if (!Shown(row)) {
        continue;
      }
      const f32 row_height = RowHeight(p, row, text_width);
      PaintRow(p, row, ImVec2(min.x + p.Px(6.0f), y), card_width - p.Px(12.0f), row_height,
               i == panel.cursor);
      y += row_height;
    }
  }

  /** The picture of a file in a box, a frame alone while it is read. */
  void PaintThumbnail(const Painter& p, const std::string& path, ImVec2 min) {
    const ImVec2 max(min.x + p.Px(kThumbWidth), min.y + p.Px(kThumbHeight));
    if (ImTextureData* texture = thumbnails_.Get(path)) {
      p.list()->AddImageRounded(texture->GetTexRef(), min, max, ImVec2(0, 0), ImVec2(1, 1),
                                p.Pack(colors::kWhite), p.Px(3.0f));
    } else {
      p.Rect(min, max, p.style().raised, 3.0f);
    }
    p.Border(min, max, colors::kWhite.WithAlpha(0.3f), 3.0f);
  }

  static void PaintChevron(const Painter& p, ImVec2 tip, bool right, Color color) {
    const f32 half = p.Px(kChevron);
    const f32 back = right ? -half : half;
    const ImVec2 points[] = {ImVec2(tip.x + back, tip.y - half), tip,
                             ImVec2(tip.x + back, tip.y + half)};
    p.list()->AddPolyline(points, 3, p.Pack(color), ImDrawFlags_None,
                          std::max(1.0f, p.Px(1.6f)));
  }

  void PaintRow(const Painter& p, Row& row, ImVec2 min, f32 width, f32 height, bool selected) {
    const DialogStyle& s = p.style();
    const f32 pad = p.Px(8.0f);
    if (row.kind == Kind::kNote) {
      p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(min.x + pad, min.y + p.Px(4.0f)),
                  width - pad * 2.0f, s.muted, row.label, 4);
      return;
    }
    if (row.kind == Kind::kGroup) {
      p.Text(Font::kMono, kLabelEm,
             ImVec2(min.x + pad, min.y + height - p.LineHeight(kLabelEm) - p.Px(3.0f)), s.dim,
             row.label, 0.18f);
      return;
    }
    const bool choice = row.kind == Kind::kChoice;
    const f32 base = p.Px(choice || row.kind == Kind::kSwitch ? kChoiceHeight : kButtonHeight);
    const ImVec2 max(min.x + width, min.y + base - p.Px(2.0f));
    const f32 middle = (min.y + max.y) * 0.5f;
    if (selected) {
      p.Rect(min, max, Color::Lerp(s.background.WithAlpha(1.0f), s.accent, 0.14f), 8.0f);
      p.Border(min, max, s.accent, 8.0f);
    }
    if (!row.hint.empty()) {
      p.Paragraph(Font::kSemiBold, kHintEm, ImVec2(min.x + pad, max.y + p.Px(3.0f)),
                  width - pad * 2.0f,
                  row.hint_accent ? Color::Lerp(s.accent, colors::kWhite, 0.3f) : s.muted,
                  row.hint, 3);
    }
    if (row.kind == Kind::kButton) {
      p.Text(Font::kSemiBold, kRowEm,
             ImVec2(min.x + pad, middle - p.LineHeight(kRowEm) * 0.5f), s.text, row.label);
      return;
    }

    // The label small over the value; the chevrons at the right, dim at an end.
    f32 right = max.x - pad;
    std::string value;
    if (choice) {
      const int index = ValueIndex(row);
      const int last = static_cast<int>(row.values.size()) - 1;
      value = last < 0 ? std::string() : row.values[static_cast<size_t>(index)];
      const Color ink = selected ? s.accent : s.dim;
      PaintChevron(p, ImVec2(right, middle), true, index < last ? ink : s.dim.WithAlpha(0.35f));
      right -= p.Px(kChevron * 2.0f + 5.0f);
      PaintChevron(p, ImVec2(right - p.Px(kChevron), middle), false,
                   index > 0 ? ink : s.dim.WithAlpha(0.35f));
      right -= p.Px(kChevron * 2.0f + 5.0f);
      const std::string picture = row.value_picture ? row.value_picture(index)
                                  : row.picture     ? row.picture()
                                                    : std::string();
      if (!picture.empty()) {
        PaintThumbnail(p, picture,
                       ImVec2(right - p.Px(kThumbWidth), middle - p.Px(kThumbHeight) * 0.5f));
        right -= p.Px(kThumbWidth + 6.0f);
      }
    } else {
      const bool on = row.get && row.get() != 0;
      const ImVec2 track(right - p.Px(26.0f), middle - p.Px(7.0f));
      p.Rect(track, ImVec2(right, middle + p.Px(7.0f)),
             on ? s.accent : colors::kWhite.WithAlpha(0.12f), 7.0f);
      p.list()->AddCircleFilled(ImVec2(on ? right - p.Px(7.0f) : track.x + p.Px(7.0f), middle),
                                p.Px(5.0f), p.Pack(on ? s.on_accent : s.text));
      right = track.x - p.Px(6.0f);
    }
    const f32 label_height = p.LineHeight(kLabelEm);
    const f32 value_height = choice ? p.LineHeight(kRowEm) : 0.0f;
    const f32 x = min.x + pad;
    const f32 y = middle - (label_height + value_height) * 0.5f;
    if (!choice) {
      p.Text(Font::kSemiBold, kRowEm, ImVec2(x, middle - p.LineHeight(kRowEm) * 0.5f), s.text,
             p.Ellipsize(Font::kSemiBold, kRowEm, row.label, right - x));
      return;
    }
    p.Text(Font::kSemiBold, kLabelEm, ImVec2(x, y), s.muted, row.label);
    p.Text(Font::kBold, kRowEm, ImVec2(x, y + label_height), s.text,
           p.Ellipsize(Font::kBold, kRowEm, value, right - x));
  }

  // --- A choice's values, in place of the rows.

  static int ListShown(const Row& row) {
    return std::min(static_cast<int>(row.values.size()),
                    row.value_picture ? kPictureValuesShown : kValuesShown);
  }

  static f32 ListHeight(const Painter& p, const PanelState& panel) {
    const Row& row = panel.rows[static_cast<size_t>(panel.list)];
    return p.Px(20.0f) + p.Px(row.value_picture ? kPictureValueHeight : kValueHeight) *
                             static_cast<f32>(ListShown(row));
  }

  void PaintList(const Painter& p, PanelState& panel, ImVec2 min, f32 width) {
    const DialogStyle& s = p.style();
    Row& row = panel.rows[static_cast<size_t>(panel.list)];
    const int count = static_cast<int>(row.values.size());
    const int shown = ListShown(row);
    panel.list_top = std::clamp(panel.list_top, panel.list_cursor - shown + 1, panel.list_cursor);
    panel.list_top = std::clamp(panel.list_top, 0, std::max(0, count - shown));
    const f32 pad = p.Px(8.0f);
    p.Text(Font::kSemiBold, kLabelEm, ImVec2(min.x + pad, min.y), s.muted, row.label);
    if (count > shown) {
      const std::string place = std::to_string(panel.list_cursor + 1) + " / " +
                                std::to_string(count);
      p.Text(Font::kMono, kLabelEm,
             ImVec2(min.x + width - pad - p.Measure(Font::kMono, kLabelEm, place), min.y), s.dim,
             place);
    }
    const f32 height = p.Px(row.value_picture ? kPictureValueHeight : kValueHeight);
    const int current = ValueIndex(row);
    f32 y = min.y + p.Px(18.0f);
    for (int i = panel.list_top; i < panel.list_top + shown; ++i) {
      const ImVec2 item_min(min.x, y);
      const ImVec2 item_max(min.x + width, y + height - p.Px(2.0f));
      const f32 middle = (item_min.y + item_max.y) * 0.5f;
      if (i == panel.list_cursor) {
        p.Rect(item_min, item_max, Color::Lerp(s.background.WithAlpha(1.0f), s.accent, 0.14f),
               8.0f);
        p.Border(item_min, item_max, s.accent, 8.0f);
      }
      f32 x = item_min.x + pad;
      f32 right = item_max.x - pad;
      if (row.value_picture) {
        const std::string picture = row.value_picture(i);
        if (!picture.empty()) {
          PaintThumbnail(p, picture, ImVec2(x, middle - p.Px(kThumbHeight) * 0.5f));
        }
        x += p.Px(kThumbWidth + 8.0f);
      }
      if (i == current) {
        // The one chosen now.
        p.list()->AddCircleFilled(ImVec2(right - p.Px(3.0f), middle), p.Px(3.0f),
                                  p.Pack(s.accent));
        right -= p.Px(12.0f);
      }
      p.Text(Font::kSemiBold, kRowEm, ImVec2(x, middle - p.LineHeight(kRowEm) * 0.5f),
             i == panel.list_cursor || i == current ? s.text : s.muted,
             p.Ellipsize(Font::kSemiBold, kRowEm, row.values[static_cast<size_t>(i)], right - x));
      y += height;
    }
  }

  /** A panel closed: the title saves what it changed. */
  void Closed(u32 user) {
    std::shared_ptr<PlayerBarConfig> config;
    {
      std::lock_guard lock(owner_.mutex_);
      config = owner_.config_;
    }
    if (config && config->closed) {
      config->closed(user);
    }
  }

  PlayerBar& owner_;
  u32 language_;
  const Texts& texts_;
  bool offered_ = true;
  Clock::time_point changed_;  // the fade's start
  bool seen_ = false;
  u32 joined_before_ = 0;
  std::array<Clock::time_point, kPlayers> joined_at_{};
  std::array<PanelState, kPlayers> panels_{};
  Thumbnails thumbnails_;
};

// --- PlayerBar.

PlayerBar::PlayerBar(IUISystem& ui) : ui_(ui) {}

PlayerBar::~PlayerBar() = default;

void PlayerBar::Attach(rex::hid::IInputSystem* input) {
  input_ = input;
}

void PlayerBar::Detach() {
  input_ = nullptr;
  bar_wanted_ = false;
  joined_ = 0;
  std::lock_guard lock(mutex_);
  players_ = {};
}

void PlayerBar::Set(PlayerBarConfig config) {
  auto next = std::make_shared<PlayerBarConfig>(std::move(config));
  std::lock_guard lock(mutex_);
  config_.swap(next);
}

void PlayerBar::Offer() {
  rex::hid::IInputSystem* input = input_.load();
  if (!input) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    if (!config_) {
      return;
    }
  }
  offered_at_.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
  input->OfferPlayers(true);
  if (!bar_wanted_.exchange(true)) {
    ui_.PostTask([this] { OpenBar(); });
  }
}

void PlayerBar::OpenBar() {
  if (!input_.load()) {
    bar_wanted_ = false;
    return;
  }
  ui_.AddDialog(std::make_unique<Bar>(*this, ui_.GetOverlayLanguage()));
}

bool PlayerBar::Offered() const {
  const i64 at = offered_at_.load(std::memory_order_relaxed);
  return at != 0 && Clock::now().time_since_epoch() - Clock::duration(at) < kOfferWindow;
}

bool PlayerBar::IsPanelOpen() const {
  std::lock_guard lock(mutex_);
  return Offered() && std::any_of(players_.begin(), players_.end(),
                                  [](const Player& player) { return player.open; });
}

bool PlayerBar::IsPanelOpen(u32 user) const {
  std::lock_guard lock(mutex_);
  return user < players_.size() && Offered() && players_[user].open;
}

f32 PlayerBar::HoldProgress(u32 user) const {
  std::lock_guard lock(mutex_);
  const Player& player = players_[user];
  if (player.phase != Phase::kHolding || !config_ || config_->hold_seconds <= 0.0f) {
    return 0.0f;
  }
  return std::min(1.0f, Seconds(Clock::now() - player.since) / config_->hold_seconds);
}

void PlayerBar::Close(u32 user) {
  std::lock_guard lock(mutex_);
  players_[user].open = false;
  players_[user].nav_pressed = 0;
}

u32 PlayerBar::NavBits(const rex::hid::PadState& state) {
  const u16 buttons = state.buttons;
  const i32 x = state.thumb_lx;
  const i32 y = state.thumb_ly;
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
  if (buttons & rex::hid::kPadB) {
    bits |= kNavBack;
  }
  if (buttons & rex::hid::kPadX) {
    bits |= kNavReset;
  }
  if (buttons & (rex::hid::kPadStart | rex::hid::kPadBack)) {
    bits |= kNavClose;
  }
  return bits;
}

HostFilterResult PlayerBar::Filter(u32 user, const rex::hid::PadState& state, bool blocked) {
  if (user >= players_.size()) {
    return {};
  }
  std::lock_guard lock(mutex_);
  Player& player = players_[user];
  const u16 pressed = static_cast<u16>(state.buttons & ~player.buttons);
  player.buttons = state.buttons;
  const u32 nav = NavBits(state);
  const u32 nav_new = nav & ~player.nav_held;
  player.nav_held = nav;
  const bool placed = (joined_.load(std::memory_order_relaxed) & (1u << user)) != 0;
  if (!config_ || !Offered() || !placed) {
    player.phase = Phase::kIdle;
    player.open = false;
    player.nav_pressed = 0;
    return {};
  }
  if (player.open) {
    if (!blocked) {
      player.nav_pressed |= nav_new;
    }
    return true;
  }

  constexpr u16 kBack = rex::hid::kPadBack;
  const Clock::time_point now = Clock::now();
  HostFilterResult result;
  switch (player.phase) {
    case Phase::kIdle:
      if (blocked || !(pressed & kBack)) {
        return {};
      }
      player.phase = Phase::kHolding;
      player.since = now;
      result.hide = kBack;
      return result;
    case Phase::kHolding:
      if (blocked) {
        player.phase = Phase::kIdle;
        return {};
      }
      if (state.buttons & kBack) {
        result.hide = kBack;
        if (Seconds(now - player.since) >= config_->hold_seconds) {
          player.phase = Phase::kIdle;
          player.open = true;
          player.nav_pressed = 0;
          REXUI_INFO("[player_bar] Player {}'s panel", user + 1);
          return true;
        }
        return result;
      }
      // Let go before the time: the title reads the press now.
      player.phase = Phase::kHandingBack;
      player.since = now;
      player.reads = 0;
      [[fallthrough]];
    case Phase::kHandingBack:
      ++player.reads;
      if (player.reads > kHandBackReads && now - player.since >= kHandBackTime) {
        player.phase = Phase::kIdle;
        return {};
      }
      result.add = kBack;
      return result;
  }
  return {};
}

}  // namespace rex::ui
