// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/shelf/kiba_dock_widget.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ash/app_list/app_list_controller_impl.h"
#include "ash/public/cpp/app_list/app_list_metrics.h"
#include "ash/public/cpp/shelf_types.h"
#include "ash/public/cpp/shell_window_ids.h"
#include "ash/public/cpp/window_properties.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/style/kibaos_theme.h"
#include "ash/system/kibaos/kiba_app_launcher.h"
#include "ash/wm/desks/desks_util.h"
#include "ash/wm/mru_window_tracker.h"
#include "ash/wm/window_state.h"
#include "ash/wm/window_util.h"
#include "base/check.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/task_runner.h"
#include "ui/aura/client/aura_constants.h"
#include "ui/aura/window.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/view.h"
#include "ui/wm/core/window_util.h"
#include "ui/wm/public/activation_client.h"
#include "cc/paint/paint_flags.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRect.h"

namespace ash {

namespace {

constexpr int kDockWidth = 714;
constexpr int kDockHeight = 87;
constexpr int kDockBottomMargin = 6;
constexpr float kDockCornerRadius = 28.0f;

constexpr int kTileSize = 64;
constexpr float kTileRadius = 16.0f;
constexpr int kFirstSlotCenterX = 50;
constexpr int kSlotSpacing = 84;
constexpr int kSlotCount = 7;
constexpr int kSeparatorX = 600;
constexpr int kTrashCenterX = 640;

bool MatchesAlias(std::string_view id,
                  std::initializer_list<std::string_view> aliases) {
  return std::ranges::any_of(aliases, [id](std::string_view alias) {
    return id == alias;
  });
}

// Maps a Wayland app_id, a shelf app id, or a desktop-file id to a dock app.
std::optional<ash::kibaos::KibaApp> AppFromId(std::string_view raw_id) {
  std::string id = base::ToLowerASCII(
      base::TrimWhitespaceASCII(raw_id, base::TRIM_ALL));
  if (id.empty()) {
    return std::nullopt;
  }
  // Some clients report the desktop file name instead of the app id.
  constexpr std::string_view kDesktopSuffix = ".desktop";
  if (id.size() > kDesktopSuffix.size() &&
      id.compare(id.size() - kDesktopSuffix.size(), kDesktopSuffix.size(),
                 kDesktopSuffix) == 0) {
    id.resize(id.size() - kDesktopSuffix.size());
  }

  if (MatchesAlias(id, {"kibaos-files", "kibaos-files-app",
                       "kibaos-open-folder", "org.gnome.nautilus", "nautilus",
                       "nemo", "dolphin",
                       "org.kde.dolphin", "thunar", "caja", "pcmanfm",
                       "pcmanfm-qt", "io.elementary.files", "files"})) {
    return ash::kibaos::KibaApp::kFiles;
  }
  if (MatchesAlias(id, {"kibaos-firefox", "firefox", "firefox-esr",
                       "org.mozilla.firefox", "firefoxdeveloperedition",
                       "firefox-developer-edition", "helium",
                       "helium-browser", "chromium", "chromium-browser",
                       "org.chromium.chromium", "google-chrome",
                       "google-chrome-stable", "brave-browser", "brave"})) {
    return ash::kibaos::KibaApp::kFirefox;
  }
  if (MatchesAlias(id, {"discord", "kibaos-discord", "discord-canary",
                       "com.discordapp.discord"})) {
    return ash::kibaos::KibaApp::kDiscord;
  }
  if (MatchesAlias(id, {"kibaos-terminal", "org.gnome.console",
                       "org.gnome.terminal", "gnome-terminal",
                       "gnome-terminal-server", "kgx", "konsole",
                       "org.kde.konsole", "alacritty", "kitty", "foot",
                       "org.codeberg.dnkl.foot", "wezterm",
                       "org.wezfurlong.wezterm", "xfce4-terminal",
                       "lxterminal", "qterminal", "mate-terminal", "tilix",
                       "terminator", "xterm"})) {
    return ash::kibaos::KibaApp::kTerminal;
  }
  if (MatchesAlias(id, {"kibaos-spotify", "spotify", "spotify-client",
                       "spotify-launcher", "com.spotify.client"})) {
    return ash::kibaos::KibaApp::kSpotify;
  }
  if (MatchesAlias(id, {"kibaos-steam", "steam", "steam-runtime",
                       "com.valve.steam"})) {
    return ash::kibaos::KibaApp::kSteam;
  }
  return std::nullopt;
}

bool TitleContains(std::string_view title,
                   std::initializer_list<std::string_view> needles) {
  return std::ranges::any_of(needles, [title](std::string_view needle) {
    return title.find(needle) != std::string_view::npos;
  });
}

// Fallback for windows that do not expose an app id: match the visible title.
// Browser markers come first, so a web page title that names another dock app
// still belongs to the browser window.
std::optional<ash::kibaos::KibaApp> AppFromTitle(std::string_view raw_title) {
  const std::string title =
      base::ToLowerASCII(base::TrimWhitespaceASCII(raw_title, base::TRIM_ALL));
  if (title.empty()) {
    return std::nullopt;
  }
  if (TitleContains(title, {"firefox", "mozilla", "helium", "chromium",
                           "google chrome", "brave"})) {
    return ash::kibaos::KibaApp::kFirefox;
  }
  if (TitleContains(title, {"terminal", "konsole", "alacritty", "kitty",
                           "wezterm", "xterm", "tilix", "terminator",
                           "gnome console"})) {
    return ash::kibaos::KibaApp::kTerminal;
  }
  if (TitleContains(title, {"discord"})) {
    return ash::kibaos::KibaApp::kDiscord;
  }
  if (TitleContains(title, {"spotify"})) {
    return ash::kibaos::KibaApp::kSpotify;
  }
  if (TitleContains(title, {"steam"})) {
    return ash::kibaos::KibaApp::kSteam;
  }
  if (TitleContains(title, {"files", "nautilus", "nemo", "dolphin",
                           "thunar", "caja", "pcmanfm", "trash"})) {
    return ash::kibaos::KibaApp::kFiles;
  }
  return std::nullopt;
}

std::optional<ash::kibaos::KibaApp> AppForRemoteWindow(
    const ash::kibaos::KibaRemoteWindow& window) {
  if (std::optional<ash::kibaos::KibaApp> app = AppFromId(window.app_id)) {
    return app;
  }
  return AppFromTitle(window.title);
}

std::optional<ash::kibaos::KibaApp> AppForWindow(aura::Window* window) {
  if (!window) {
    return std::nullopt;
  }
  if (const std::string* app_id = window->GetProperty(kAppIDKey)) {
    if (std::optional<ash::kibaos::KibaApp> app = AppFromId(*app_id)) {
      return app;
    }
  }
  if (const std::string* shelf_id = window->GetProperty(kShelfIDKey)) {
    if (std::optional<ash::kibaos::KibaApp> app =
            AppFromId(ShelfID::Deserialize(shelf_id).app_id)) {
      return app;
    }
  }
  if (!window->GetTitle().empty()) {
    if (std::optional<ash::kibaos::KibaApp> app =
            AppFromTitle(base::UTF16ToUTF8(window->GetTitle()))) {
      return app;
    }
  }
  // Widgets that set their internal name to an app id or app name.
  const std::string_view name = window->GetName();
  if (!name.empty()) {
    if (std::optional<ash::kibaos::KibaApp> app = AppFromId(name)) {
      return app;
    }
    if (std::optional<ash::kibaos::KibaApp> app = AppFromTitle(name)) {
      return app;
    }
  }
  return std::nullopt;
}

std::optional<int> SlotForApp(ash::kibaos::KibaApp app) {
  switch (app) {
    case ash::kibaos::KibaApp::kFiles:
      return 1;
    case ash::kibaos::KibaApp::kFirefox:
      return 2;
    case ash::kibaos::KibaApp::kDiscord:
      return 3;
    case ash::kibaos::KibaApp::kTerminal:
      return 4;
    case ash::kibaos::KibaApp::kSpotify:
      return 5;
    case ash::kibaos::KibaApp::kSteam:
      return 6;
    case ash::kibaos::KibaApp::kSettings:
    case ash::kibaos::KibaApp::kTrash:
      return std::nullopt;
  }
  return std::nullopt;
}

void PaintRoundedRect(gfx::Canvas* canvas,
                      const gfx::RectF& rect,
                      float radius,
                      SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawRoundRect(rect, radius, flags);
}

void PaintStrokeRect(gfx::Canvas* canvas,
                     const gfx::RectF& rect,
                     float radius,
                     SkColor color,
                     float width) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(width);
  flags.setColor(color);
  canvas->DrawRoundRect(rect, radius, flags);
}

void PaintCircle(gfx::Canvas* canvas,
                 const gfx::PointF& center,
                 float radius,
                 SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawCircle(center, radius, flags);
}

void PaintLine(gfx::Canvas* canvas,
               const gfx::PointF& a,
               const gfx::PointF& b,
               SkColor color,
               float width) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(width);
  flags.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
  flags.setColor(color);
  canvas->DrawLine(a, b, flags);
}

// The slot tile: a rounded square centred at |center|. The launcher has no
// solid tile in the mockup, so its highlight is painted separately.
gfx::RectF TileAt(const gfx::Point& center, int size) {
  const float half = size / 2.0f;
  return gfx::RectF(center.x() - half, center.y() - half, size, size);
}

void PaintLauncher(gfx::Canvas* canvas, const gfx::Point& center) {
  PaintRoundedRect(canvas, TileAt(center, kTileSize), kTileRadius,
                   SkColorSetARGB(0x4D, 0xFF, 0xFF, 0xFF));
  PaintStrokeRect(canvas, TileAt(center, kTileSize), kTileRadius,
                  SkColorSetARGB(0x4D, 0xFF, 0xFF, 0xFF), 1.0f);
  constexpr int kDotRadius = 3;
  constexpr int kDotGrid = 12;
  for (int row = -1; row <= 1; ++row) {
    for (int col = -1; col <= 1; ++col) {
      PaintCircle(canvas,
                  gfx::PointF(center.x() + col * kDotGrid,
                              center.y() + row * kDotGrid),
                  kDotRadius, ash::kibaos::kMockupText);
    }
  }
}

void PaintFiles(gfx::Canvas* canvas, const gfx::Point& center) {
  PaintRoundedRect(canvas, TileAt(center, kTileSize), kTileRadius,
                   SkColorSetRGB(0x3C, 0x8C, 0xF4));
  // Folder tab and body.
  PaintRoundedRect(canvas,
                   gfx::RectF(center.x() - 19, center.y() - 14, 20, 10), 3.0f,
                   SkColorSetRGB(0xFF, 0xFF, 0xFF));
  PaintRoundedRect(canvas,
                   gfx::RectF(center.x() - 21, center.y() - 9, 42, 27), 5.0f,
                   ash::kibaos::kMockupText);
  // Subtle folder crease.
  PaintLine(canvas, gfx::PointF(center.x() - 15, center.y() - 3),
            gfx::PointF(center.x() + 15, center.y() - 3),
            SkColorSetARGB(0x33, 0x3C, 0x8C, 0xF4), 1.5f);
}

void PaintFirefox(gfx::Canvas* canvas, const gfx::Point& center) {
  PaintRoundedRect(canvas, TileAt(center, kTileSize), kTileRadius,
                   SkColorSetRGB(0x2D, 0x3F, 0x9A));
  const gfx::PointF c(center.x(), center.y());
  // Orange fox body and flame tail.
  PaintCircle(canvas, gfx::PointF(c.x() - 2, c.y() + 1), 20.0f,
              SkColorSetRGB(0xFF, 0x8A, 0x1E));
  PaintCircle(canvas, gfx::PointF(c.x() + 8, c.y() - 8), 14.0f,
              SkColorSetRGB(0xFF, 0xB3, 0x2E));
  PaintCircle(canvas, gfx::PointF(c.x() - 6, c.y() + 4), 13.0f,
              SkColorSetRGB(0x6A, 0x2D, 0xB8));
  PaintCircle(canvas, gfx::PointF(c.x() + 2, c.y() + 6), 9.0f,
              SkColorSetRGB(0x3A, 0x1E, 0x8A));
  // The bright flame crest.
  SkPathBuilder flame;
  flame.moveTo(c.x() - 22, c.y() - 6);
  flame.quadTo(c.x() - 10, c.y() - 27, c.x() + 8, c.y() - 18);
  flame.quadTo(c.x() - 3, c.y() - 13, c.x() + 1, c.y() - 2);
  flame.close();
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(SkColorSetRGB(0xFF, 0xD1, 0x3D));
  canvas->DrawPath(flame.detach(), flags);
}

void PaintDiscord(gfx::Canvas* canvas, const gfx::Point& center) {
  PaintRoundedRect(canvas, TileAt(center, kTileSize), kTileRadius,
                   SkColorSetRGB(0x58, 0x65, 0xF2));
  const gfx::RectF face(center.x() - 20, center.y() - 14, 40, 28);
  PaintRoundedRect(canvas, face, 12.0f, ash::kibaos::kMockupText);
  // Eyes and mouth.
  PaintCircle(canvas, gfx::PointF(center.x() - 8, center.y() - 2), 3.0f,
              SkColorSetRGB(0x58, 0x65, 0xF2));
  PaintCircle(canvas, gfx::PointF(center.x() + 8, center.y() - 2), 3.0f,
              SkColorSetRGB(0x58, 0x65, 0xF2));
  PaintLine(canvas, gfx::PointF(center.x() - 7, center.y() + 7),
            gfx::PointF(center.x() + 7, center.y() + 7),
            SkColorSetRGB(0x58, 0x65, 0xF2), 2.5f);
  // Side tabs.
  PaintCircle(canvas, gfx::PointF(center.x() - 20, center.y() + 5), 4.0f,
              ash::kibaos::kMockupText);
  PaintCircle(canvas, gfx::PointF(center.x() + 20, center.y() + 5), 4.0f,
              ash::kibaos::kMockupText);
}

void PaintTerminal(gfx::Canvas* canvas, const gfx::Point& center) {
  PaintRoundedRect(canvas, TileAt(center, kTileSize), kTileRadius,
                   SkColorSetRGB(0x1D, 0x23, 0x2B));
  // The prompt chevron.
  PaintLine(canvas, gfx::PointF(center.x() - 17, center.y() - 9),
            gfx::PointF(center.x() - 5, center.y()), ash::kibaos::kMockupText,
            3.2f);
  PaintLine(canvas, gfx::PointF(center.x() - 5, center.y()),
            gfx::PointF(center.x() - 17, center.y() + 9),
            ash::kibaos::kMockupText, 3.2f);
  // The cursor underscore.
  PaintLine(canvas, gfx::PointF(center.x() + 1, center.y() + 9),
            gfx::PointF(center.x() + 17, center.y() + 9),
            ash::kibaos::kMockupText, 3.2f);
}

void PaintSpotify(gfx::Canvas* canvas, const gfx::Point& center) {
  PaintCircle(canvas, gfx::PointF(center.x(), center.y()), 29.0f,
              SkColorSetRGB(0x1D, 0xB9, 0x54));
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(3.5f);
  flags.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
  flags.setColor(SkColorSetRGB(0x10, 0x20, 0x18));
  const SkColor wave_color = SkColorSetRGB(0x10, 0x20, 0x18);
  // Three sound waves, drawn as arches.
  constexpr float kOffsets[] = {-12.0f, -2.0f, 8.0f};
  constexpr float kWidths[] = {28.0f, 23.0f, 17.0f};
  constexpr float kHeights[] = {8.0f, 7.0f, 5.0f};
  for (int i = 0; i < 3; ++i) {
    SkPathBuilder wave;
    const float y = center.y() + kOffsets[i];
    wave.moveTo(center.x() - kWidths[i] / 2, y + 4);
    wave.quadTo(center.x(), y - kHeights[i], center.x() + kWidths[i] / 2,
                y + 1);
    cc::PaintFlags wave_flags = flags;
    wave_flags.setColor(wave_color);
    canvas->DrawPath(wave.detach(), wave_flags);
  }
}

void PaintSteam(gfx::Canvas* canvas, const gfx::Point& center) {
  PaintCircle(canvas, gfx::PointF(center.x(), center.y()), 29.0f,
              SkColorSetRGB(0x1B, 0x66, 0xB8));
  const gfx::PointF c(center.x(), center.y());
  // Piston arm and the two wheels.
  PaintLine(canvas, gfx::PointF(c.x() - 5, c.y() + 8),
            gfx::PointF(c.x() + 12, c.y() - 12), ash::kibaos::kMockupText,
            4.0f);
  PaintCircle(canvas, gfx::PointF(c.x() + 14, c.y() - 13), 7.0f,
              ash::kibaos::kMockupText);
  PaintCircle(canvas, gfx::PointF(c.x() + 14, c.y() - 13), 3.0f,
              SkColorSetRGB(0x1B, 0x66, 0xB8));
  PaintCircle(canvas, gfx::PointF(c.x() - 8, c.y() + 11), 10.0f,
              ash::kibaos::kMockupText);
  PaintCircle(canvas, gfx::PointF(c.x() - 8, c.y() + 11), 4.0f,
              SkColorSetRGB(0x1B, 0x66, 0xB8));
  PaintLine(canvas, gfx::PointF(c.x() - 8, c.y() + 11),
            gfx::PointF(c.x() + 2, c.y() + 2), ash::kibaos::kMockupText,
            3.0f);
}

void PaintTrash(gfx::Canvas* canvas, const gfx::Point& center) {
  const SkColor body = SkColorSetARGB(0xE6, 0xC7, 0xE3, 0xFF);
  // Lid and handle.
  PaintRoundedRect(canvas,
                   gfx::RectF(center.x() - 18, center.y() - 18, 36, 5), 2.5f,
                   body);
  PaintRoundedRect(canvas,
                   gfx::RectF(center.x() - 7, center.y() - 23, 14, 6), 3.0f,
                   body);
  // Can body, tapering slightly.
  SkPathBuilder can;
  can.moveTo(center.x() - 14, center.y() - 10);
  can.lineTo(center.x() + 14, center.y() - 10);
  can.lineTo(center.x() + 11, center.y() + 23);
  can.lineTo(center.x() - 11, center.y() + 23);
  can.close();
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(body);
  canvas->DrawPath(can.detach(), flags);
  // Two soft ribs.
  PaintLine(canvas, gfx::PointF(center.x() - 5, center.y() - 4),
            gfx::PointF(center.x() - 4, center.y() + 17),
            SkColorSetARGB(0x99, 0x4A, 0x6F, 0xB5), 2.0f);
  PaintLine(canvas, gfx::PointF(center.x() + 5, center.y() - 4),
            gfx::PointF(center.x() + 4, center.y() + 17),
            SkColorSetARGB(0x99, 0x4A, 0x6F, 0xB5), 2.0f);
}

void PaintSlotIcon(gfx::Canvas* canvas, int slot, const gfx::Point& center) {
  switch (slot) {
    case 0:
      PaintLauncher(canvas, center);
      break;
    case 1:
      PaintFiles(canvas, center);
      break;
    case 2:
      PaintFirefox(canvas, center);
      break;
    case 3:
      PaintDiscord(canvas, center);
      break;
    case 4:
      PaintTerminal(canvas, center);
      break;
    case 5:
      PaintSpotify(canvas, center);
      break;
    case 6:
      PaintSteam(canvas, center);
      break;
    default:
      break;
  }
}

ash::kibaos::KibaApp AppForSlot(int slot) {
  switch (slot) {
    case 1:
      return ash::kibaos::KibaApp::kFiles;
    case 2:
      return ash::kibaos::KibaApp::kFirefox;
    case 3:
      return ash::kibaos::KibaApp::kDiscord;
    case 4:
      return ash::kibaos::KibaApp::kTerminal;
    case 5:
      return ash::kibaos::KibaApp::kSpotify;
    case 6:
      return ash::kibaos::KibaApp::kSteam;
    default:
      return ash::kibaos::KibaApp::kFiles;
  }
}

class KibaDockView : public views::View {
 public:
  using LauncherCallback = base::RepeatingCallback<void(base::TimeTicks)>;
  using AppCallback =
      base::RepeatingCallback<void(ash::kibaos::KibaApp)>;

  KibaDockView(LauncherCallback on_launcher, AppCallback on_app)
      : on_launcher_(std::move(on_launcher)), on_app_(std::move(on_app)) {}

  KibaDockView(const KibaDockView&) = delete;
  KibaDockView& operator=(const KibaDockView&) = delete;
  ~KibaDockView() override = default;

  // Updates the running and active indicators for the app slots. Slots 1..6
  // map to Files, Firefox, Discord, Terminal, Spotify and Steam.
  void SetAppState(const std::array<bool, kSlotCount>& running,
                   const std::array<bool, kSlotCount>& active) {
    if (running_ == running && active_ == active) {
      return;
    }
    running_ = running;
    active_ = active;
    SchedulePaint();
  }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::Rect bounds = GetLocalBounds();
    if (bounds.IsEmpty()) {
      return;
    }

    const gfx::RectF dock(bounds);
    // The glass pill body.
    PaintRoundedRect(canvas, dock, kDockCornerRadius,
                     ash::kibaos::kMockupGlass);
    // A soft highlight along the top half so the pill reads as glass.
    cc::PaintFlags highlight;
    highlight.setAntiAlias(true);
    highlight.setColor(SkColorSetARGB(0x24, 0xFF, 0xFF, 0xFF));
    canvas->DrawRoundRect(gfx::RectF(3, 2, bounds.width() - 6, 30), 26.0f,
                          highlight);
    // Light rim.
    PaintStrokeRect(canvas, gfx::RectF(0.75f, 0.75f, bounds.width() - 1.5f,
                                      bounds.height() - 1.5f),
                    kDockCornerRadius, ash::kibaos::kMockupGlassBorder, 1.5f);

    const int center_y = bounds.height() / 2 - 2;
    for (int slot = 0; slot < kSlotCount; ++slot) {
      const gfx::Point center(kFirstSlotCenterX + slot * kSlotSpacing,
                              center_y);
      PaintSlotIcon(canvas, slot, center);
    }

    // Vertical separator before Trash.
    PaintLine(canvas, gfx::PointF(kSeparatorX, 22),
              gfx::PointF(kSeparatorX, bounds.height() - 22),
              SkColorSetARGB(0x66, 0xC7, 0xE3, 0xFF), 1.2f);

    PaintTrash(canvas, gfx::Point(kTrashCenterX, center_y));

    // A blue dot under each app that has an open window. The active app keeps
    // the original 4 px mockup dot; a running background app has a smaller
    // 3 px dot in the same colour and position.
    for (int slot = 1; slot < kSlotCount; ++slot) {
      if (!running_[slot] && !active_[slot]) {
        continue;
      }
      PaintCircle(canvas,
                  gfx::PointF(kFirstSlotCenterX + slot * kSlotSpacing,
                              bounds.height() - 5),
                  active_[slot] ? 4.0f : 3.0f, ash::kibaos::kMockupActive);
    }
  }

  bool OnMousePressed(const ui::MouseEvent& event) override {
    if (!event.IsOnlyLeftMouseButton()) {
      return false;
    }
    const gfx::Point location = event.location();
    if (!GetLocalBounds().Contains(location)) {
      return false;
    }
    for (int slot = 0; slot < kSlotCount; ++slot) {
      const int center_x = kFirstSlotCenterX + slot * kSlotSpacing;
      if (location.x() >= center_x - kSlotSpacing / 2 &&
          location.x() < center_x + kSlotSpacing / 2) {
        if (slot == 0) {
          if (on_launcher_) {
            on_launcher_.Run(event.time_stamp());
          }
        } else if (on_app_) {
          on_app_.Run(AppForSlot(slot));
        }
        return true;
      }
    }
    if (location.x() >= kSeparatorX && on_app_) {
      on_app_.Run(ash::kibaos::KibaApp::kTrash);
    }
    return true;
  }

 private:
  LauncherCallback on_launcher_;
  AppCallback on_app_;
  std::array<bool, kSlotCount> running_{};
  std::array<bool, kSlotCount> active_{};
};

}  // namespace

KibaDockWidget::KibaDockWidget(aura::Window* container) {
  DCHECK(container);
  container_ = container;
  root_window_ = container->GetRootWindow();
  container_->AddObserver(this);
  if (root_window_ && root_window_ != container_) {
    root_window_->AddObserver(this);
  }

  views::Widget::InitParams params(
      views::Widget::InitParams::WIDGET_OWNS_NATIVE_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.name = "KibaDockWidget";
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.parent = container;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
  params.activatable = views::Widget::InitParams::Activatable::kNo;
  Init(std::move(params));
  set_focus_on_creation(false);

  auto dock_view = std::make_unique<KibaDockView>(
      base::BindRepeating(&KibaDockWidget::OpenAppList,
                          base::Unretained(this)),
      base::BindRepeating(&KibaDockWidget::OnAppClicked,
                          base::Unretained(this)));
  dock_view_ = dock_view.get();
  SetContentsView(std::move(dock_view));

  if (Shell::HasInstance() && Shell::Get()->activation_client()) {
    Shell::Get()->activation_client()->AddObserver(this);
  }
  kibaos::AddKibaRemoteWindowsObserver(this);
  ObserveDesktopWindows();
  RefreshAppStates();

  PlaceDock();
  UpdateForSessionState();
  StackAtTop();
}

KibaDockWidget::~KibaDockWidget() {
  kibaos::RemoveKibaRemoteWindowsObserver(this);
  if (Shell::HasInstance() && Shell::Get()->activation_client()) {
    Shell::Get()->activation_client()->RemoveObserver(this);
  }
  for (const auto& window : observed_windows_) {
    if (window) {
      window->RemoveObserver(this);
    }
  }
  observed_windows_.clear();
  for (const auto& window : observed_containers_) {
    if (window) {
      window->RemoveObserver(this);
    }
  }
  observed_containers_.clear();
  if (container_) {
    container_->RemoveObserver(this);
  }
  if (root_window_ && root_window_ != container_) {
    root_window_->RemoveObserver(this);
  }
}

void KibaDockWidget::OnSessionStateChanged(session_manager::SessionState) {
  UpdateForSessionState();
  RefreshAppStates();
}

void KibaDockWidget::OnWindowAdded(aura::Window* new_window) {
  if (!new_window || !new_window->parent()) {
    return;
  }
  if (!observed_containers_.contains(new_window->parent())) {
    return;
  }
  if (observed_windows_.insert(new_window).second) {
    new_window->AddObserver(this);
    RefreshAppStates();
  }
}

void KibaDockWidget::OnWindowRemoved(aura::Window* removed_window) {
  if (!removed_window || observed_windows_.erase(removed_window) == 0) {
    return;
  }
  removed_window->RemoveObserver(this);
  // A window moved to another desk is still a desktop window.
  if (removed_window->parent() &&
      observed_containers_.contains(removed_window->parent()) &&
      observed_windows_.insert(removed_window).second) {
    removed_window->AddObserver(this);
  }
  RefreshAppStates();
}

void KibaDockWidget::OnWindowPropertyChanged(aura::Window* window,
                                             const void* key,
                                             intptr_t /*old*/) {
  if ((key == kAppIDKey || key == kShelfIDKey) &&
      observed_windows_.contains(window)) {
    RefreshAppStates();
  }
}

void KibaDockWidget::OnWindowVisibilityChanged(aura::Window* window,
                                               bool /*visible*/) {
  if (observed_windows_.contains(window)) {
    RefreshAppStates();
  }
}

void KibaDockWidget::OnWindowBoundsChanged(aura::Window* window,
                                           const gfx::Rect& /*old_bounds*/,
                                           const gfx::Rect& /*new_bounds*/,
                                           ui::PropertyChangeReason) {
  if (window == container_ || window == root_window_) {
    PlaceDock();
  }
}

void KibaDockWidget::OnWindowDestroying(aura::Window* window) {
  if (observed_windows_.erase(window) > 0) {
    // The window is still in the MRU list while it is being destroyed, so
    // recompute the slot state after this destruction finishes.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&KibaDockWidget::RefreshAppStates,
                                  weak_ptr_factory_.GetWeakPtr()));
  }
  observed_containers_.erase(window);
  if (window == container_) {
    container_ = nullptr;
  }
  if (window == root_window_) {
    root_window_ = nullptr;
  }
}

void KibaDockWidget::OnWindowTitleChanged(aura::Window* window) {
  if (observed_windows_.contains(window)) {
    RefreshAppStates();
  }
}

void KibaDockWidget::OnWindowActivated(ActivationReason /*reason*/,
                                       aura::Window* /*gained_active*/,
                                       aura::Window* /*lost_active*/) {
  RefreshAppStates();
}

void KibaDockWidget::OnRemoteWindowsChanged(
    const std::vector<kibaos::KibaRemoteWindow>& windows) {
  remote_windows_ = windows;
  RefreshAppStates();
}

void KibaDockWidget::ObserveDesktopWindows() {
  if (!Shell::HasInstance()) {
    return;
  }
  aura::Window::Windows roots = Shell::GetAllRootWindows();
  if (root_window_ &&
      std::ranges::find(roots, root_window_.get()) == roots.end()) {
    // The first shelf is created while the root window is still being set up,
    // so it may not be in the host manager's list yet.
    roots.push_back(root_window_.get());
  }
  constexpr int kExtraContainerIds[] = {kShellWindowId_FloatContainer,
                                        kShellWindowId_AlwaysOnTopContainer};
  for (aura::Window* root : roots) {
    if (!root) {
      continue;
    }
    std::vector<aura::Window*> containers =
        desks_util::GetDesksContainers(root);
    for (int container_id : kExtraContainerIds) {
      if (aura::Window* container = Shell::GetContainer(root, container_id)) {
        containers.push_back(container);
      }
    }
    for (aura::Window* container : containers) {
      if (!container || !observed_containers_.insert(container).second) {
        continue;
      }
      container->AddObserver(this);
      for (aura::Window* child : container->children()) {
        if (observed_windows_.insert(child).second) {
          child->AddObserver(this);
        }
      }
    }
  }
}

void KibaDockWidget::RefreshAppStates() {
  std::array<bool, kSlotCount> running{};
  std::array<bool, kSlotCount> aura_active{};
  if (Shell::HasInstance() && Shell::Get()->mru_window_tracker()) {
    aura::Window* active_window = window_util::GetActiveWindow();
    const MruWindowTracker::WindowList windows =
        Shell::Get()->mru_window_tracker()->BuildMruWindowList(
            DesksMruType::kActiveDesk);
    for (aura::Window* window : windows) {
      if (!window || window == GetNativeWindow()) {
        continue;
      }
      const std::optional<kibaos::KibaApp> app = AppForWindow(window);
      if (!app) {
        continue;
      }
      const std::optional<int> slot = SlotForApp(*app);
      if (!slot) {
        continue;
      }
      running[*slot] = true;
      if (window == active_window) {
        aura_active[*slot] = true;
      }
    }
  }

  std::array<bool, kSlotCount> remote_active{};
  bool any_remote_active = false;
  for (const kibaos::KibaRemoteWindow& window : remote_windows_) {
    any_remote_active |= window.active;
    const std::optional<kibaos::KibaApp> app = AppForRemoteWindow(window);
    if (!app) {
      continue;
    }
    const std::optional<int> slot = SlotForApp(*app);
    if (!slot) {
      continue;
    }
    // A minimized compositor window is still running.
    running[*slot] = true;
    if (window.active) {
      remote_active[*slot] = true;
    }
  }

  // In --lde-drm mode an external window can hold the compositor keyboard
  // focus while Ash still remembers the last Aura window. The external active
  // window is the real focused app then, so it replaces the Aura active dot.
  const std::array<bool, kSlotCount> active =
      any_remote_active ? remote_active : aura_active;
  if (dock_view_) {
    static_cast<KibaDockView*>(dock_view_.get())->SetAppState(running, active);
  }
}

bool KibaDockWidget::ActivateOrMinimizeExistingWindow(kibaos::KibaApp app) {
  if (!Shell::HasInstance() || !Shell::Get()->mru_window_tracker()) {
    return false;
  }
  std::vector<aura::Window*> matching;
  const MruWindowTracker::WindowList windows =
      Shell::Get()->mru_window_tracker()->BuildMruWindowList(
          DesksMruType::kActiveDesk);
  for (aura::Window* window : windows) {
    if (!window || window == GetNativeWindow()) {
      continue;
    }
    const std::optional<kibaos::KibaApp> window_app = AppForWindow(window);
    if (window_app && *window_app == app) {
      matching.push_back(window);
    }
  }
  if (matching.empty()) {
    return false;
  }

  aura::Window* const active_window = window_util::GetActiveWindow();
  const auto active_it = std::ranges::find(matching, active_window);
  aura::Window* target = nullptr;
  if (active_it != matching.end()) {
    if (matching.size() == 1) {
      WindowState* const state = WindowState::Get(active_window);
      if (state && state->CanMinimize()) {
        state->Minimize();
      }
      // The app is already active and has one window: a second click must not
      // start another copy, even when the window cannot be minimized.
      return true;
    }
    // Several windows of the active app: cycle to the next most recent one.
    const size_t index = static_cast<size_t>(active_it - matching.begin());
    target = matching[(index + 1) % matching.size()];
  } else {
    target = matching.front();
  }

  WindowState* const state = WindowState::Get(target);
  if (state && state->IsMinimized()) {
    state->Unminimize();
  }
  ::wm::ActivateWindow(target);
  return true;
}

bool KibaDockWidget::ActivateOrMinimizeExternalWindow(kibaos::KibaApp app) {
  std::vector<const kibaos::KibaRemoteWindow*> matching;
  for (const kibaos::KibaRemoteWindow& window : remote_windows_) {
    const std::optional<kibaos::KibaApp> window_app =
        AppForRemoteWindow(window);
    if (window_app && *window_app == app) {
      matching.push_back(&window);
    }
  }
  if (matching.empty()) {
    return false;
  }

  const auto active_it = std::ranges::find_if(
      matching, [](const kibaos::KibaRemoteWindow* window) {
        return window->active;
      });
  uint32_t target_id = 0;
  bool minimize = false;
  if (active_it != matching.end()) {
    if (matching.size() == 1) {
      target_id = (*active_it)->id;
      minimize = true;
    } else {
      // Several windows of the active app: cycle to the next one, as the Aura
      // path does.
      const size_t index = static_cast<size_t>(active_it - matching.begin());
      target_id = matching[(index + 1) % matching.size()]->id;
    }
  } else {
    target_id = matching.front()->id;
  }
  // The app is already running, so a failed command must not start a second
  // copy.
  kibaos::RunKibaRemoteWindowCommand(target_id, minimize);
  return true;
}

void KibaDockWidget::OnAppClicked(kibaos::KibaApp app) {
  if (app == kibaos::KibaApp::kTrash || app == kibaos::KibaApp::kSettings) {
    kibaos::OpenKibaApp(app);
    return;
  }
  if (ActivateOrMinimizeExistingWindow(app)) {
    return;
  }
  if (ActivateOrMinimizeExternalWindow(app)) {
    return;
  }
  kibaos::OpenKibaApp(app);
}

void KibaDockWidget::UpdateForSessionState() {
  if (!GetNativeWindow()) {
    return;
  }
  const bool visible = Shell::HasInstance() &&
                       !Shell::Get()
                            ->session_controller()
                            ->IsUserSessionBlocked();
  if (visible) {
    PlaceDock();
    ShowInactive();
  } else {
    Hide();
  }
}

void KibaDockWidget::PlaceDock() {
  if (!root_window_ || !GetNativeWindow()) {
    return;
  }
  const gfx::Size display_size = root_window_->GetBoundsInRootWindow().size();
  if (display_size.IsEmpty()) {
    return;
  }
  const int x = (display_size.width() - kDockWidth) / 2;
  const int y = display_size.height() - kDockHeight - kDockBottomMargin;
  SetBounds(gfx::Rect(x, y, kDockWidth, kDockHeight));
}

void KibaDockWidget::OpenAppList(base::TimeTicks event_time_stamp) {
  if (!Shell::HasInstance() || !GetNativeWindow()) {
    return;
  }
  AppListControllerImpl* controller = Shell::Get()->app_list_controller();
  if (!controller) {
    return;
  }
  const int64_t display_id =
      display::Screen::Get()->GetDisplayNearestWindow(GetNativeWindow()).id();
  controller->ToggleAppList(display_id, AppListShowSource::kShelfButton,
                            event_time_stamp);
}

}  // namespace ash
