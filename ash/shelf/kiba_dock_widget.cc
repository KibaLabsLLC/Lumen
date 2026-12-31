// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/shelf/kiba_dock_widget.h"

#include <algorithm>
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
#include "ash/public/cpp/style/color_mode_observer.h"
#include "ash/public/cpp/shell_window_ids.h"
#include "ash/public/cpp/window_properties.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/kibaos_theme.h"
#include "ash/system/kibaos/kiba_app_launcher.h"
#include "ash/system/kibaos/kiba_icon_theme.h"
#include "ash/wm/desks/desks_util.h"
#include "ash/wm/mru_window_tracker.h"
#include "ash/wm/window_state.h"
#include "ash/wm/window_util.h"
#include "base/memory/raw_ptr.h"
#include "base/check.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/task_runner.h"
#include "ui/aura/client/aura_constants.h"
#include "ui/aura/window.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/event_handler.h"
#include "ui/events/keycodes/keyboard_codes_posix.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/view.h"
#include "ui/wm/core/window_util.h"
#include "ui/wm/public/activation_client.h"
#include "cc/paint/paint_flags.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRect.h"

namespace ash {

namespace {

// Sizes are about 15% smaller than the first dock pass so the dock takes less
// room, while each slot keeps a hit target of at least 44 px in both ways.
constexpr int kDockHeight = 74;
constexpr int kDockBottomMargin = 5;
constexpr float kDockCornerRadius = 24.0f;

constexpr int kTileSize = 54;
constexpr float kTileRadius = 14.0f;
constexpr int kFirstSlotCenterX = 42;
constexpr int kSlotSpacing = 72;
// The dock shows at most this many discovered apps.
constexpr size_t kMaxDockApps = 8;
constexpr int kSeparatorGap = 38;
constexpr int kTrashGap = 34;
constexpr int kRightMargin = 62;
constexpr int kIconDrawSize = 44;

// True when the system is in dark mode. IsDarkModeEnabled() reads the Shell
// session, so it is skipped before the session exists or during shutdown.
bool IsSystemDarkMode() {
  DarkLightModeControllerImpl* controller =
      DarkLightModeControllerImpl::Get();
  if (!controller || !Shell::HasInstance() ||
      !Shell::Get()->session_controller()) {
    return false;
  }
  return controller->IsDarkModeEnabled();
}

int VisibleAppCount(size_t app_count) {
  return static_cast<int>(std::min(app_count, kMaxDockApps));
}

int FirstSlotCenterX(int slot) {
  return kFirstSlotCenterX + slot * kSlotSpacing;
}

int DockWidthForAppCount(size_t app_count) {
  const int last_center =
      kFirstSlotCenterX + VisibleAppCount(app_count) * kSlotSpacing;
  const int separator_x = last_center + kSeparatorGap;
  const int trash_center_x = separator_x + kTrashGap;
  return trash_center_x + kRightMargin;
}

int SeparatorXForAppCount(size_t app_count) {
  return kFirstSlotCenterX + VisibleAppCount(app_count) * kSlotSpacing +
         kSeparatorGap;
}

int TrashCenterXForAppCount(size_t app_count) {
  return SeparatorXForAppCount(app_count) + kTrashGap;
}

// Normalizes an app id: lower case and without the .desktop suffix.
std::string NormalizeAppId(std::string_view raw_id) {
  std::string id = base::ToLowerASCII(
      base::TrimWhitespaceASCII(raw_id, base::TRIM_ALL));
  constexpr std::string_view kDesktopSuffix = ".desktop";
  if (id.size() > kDesktopSuffix.size() &&
      id.compare(id.size() - kDesktopSuffix.size(), kDesktopSuffix.size(),
                 kDesktopSuffix) == 0) {
    id.resize(id.size() - kDesktopSuffix.size());
  }
  return id;
}

// Returns true when |window_id| names |app|'s desktop entry.
bool IdMatchesApp(const kibaos::DesktopApp& app, std::string_view window_id) {
  const std::string win_id = NormalizeAppId(window_id);
  if (win_id.empty()) {
    return false;
  }
  const std::string app_id = NormalizeAppId(app.id);
  if (win_id == app_id) {
    return true;
  }
  // Match a bare name against a reverse-DNS desktop id and the other way
  // around, for example "firefox" against "org.mozilla.firefox".
  const auto matches_suffix = [](const std::string& full,
                                 const std::string& tail) {
    return full.size() > tail.size() + 1 &&
           full.compare(full.size() - tail.size(), tail.size(), tail) == 0 &&
           full[full.size() - tail.size() - 1] == '.';
  };
  return matches_suffix(app_id, win_id) || matches_suffix(win_id, app_id);
}

bool TitleMatchesApp(const kibaos::DesktopApp& app, std::string_view title) {
  const std::string lower_title =
      base::ToLowerASCII(base::TrimWhitespaceASCII(title, base::TRIM_ALL));
  const std::string lower_name =
      base::ToLowerASCII(base::TrimWhitespaceASCII(app.name, base::TRIM_ALL));
  if (lower_title.empty() || lower_name.size() < 3) {
    return false;
  }
  return lower_title.find(lower_name) != std::string::npos;
}

// Returns the index of the discovered app for |window| or nullopt.
std::optional<size_t> AppIndexForWindow(
    const std::vector<kibaos::DesktopApp>& apps,
    aura::Window* window) {
  if (!window || apps.empty()) {
    return std::nullopt;
  }
  if (const std::string* app_id = window->GetProperty(kAppIDKey)) {
    for (size_t i = 0; i < apps.size(); ++i) {
      if (IdMatchesApp(apps[i], *app_id)) {
        return i;
      }
    }
  }
  if (const std::string* shelf_id = window->GetProperty(kShelfIDKey)) {
    const std::string shelf_app_id = ShelfID::Deserialize(shelf_id).app_id;
    for (size_t i = 0; i < apps.size(); ++i) {
      if (IdMatchesApp(apps[i], shelf_app_id)) {
        return i;
      }
    }
  }
  if (!window->GetTitle().empty()) {
    const std::string title = base::UTF16ToUTF8(window->GetTitle());
    for (size_t i = 0; i < apps.size(); ++i) {
      if (TitleMatchesApp(apps[i], title)) {
        return i;
      }
    }
  }
  // Widgets that set their internal name to an app id or app name.
  const std::string_view name = window->GetName();
  if (!name.empty()) {
    for (size_t i = 0; i < apps.size(); ++i) {
      if (IdMatchesApp(apps[i], name) || TitleMatchesApp(apps[i], name)) {
        return i;
      }
    }
  }
  return std::nullopt;
}

std::optional<size_t> AppIndexForRemoteWindow(
    const std::vector<kibaos::DesktopApp>& apps,
    const kibaos::KibaRemoteWindow& window) {
  for (size_t i = 0; i < apps.size(); ++i) {
    if (IdMatchesApp(apps[i], window.app_id)) {
      return i;
    }
  }
  for (size_t i = 0; i < apps.size(); ++i) {
    if (TitleMatchesApp(apps[i], window.title)) {
      return i;
    }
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

// Draws an icon from the installed icon packs (Colloid by default). Returns
// false when the pack has no such icon, so the caller paints its default.
bool PaintThemedIcon(gfx::Canvas* canvas,
                     std::string_view name,
                     const gfx::Point& center,
                     int size) {
  const gfx::ImageSkia icon = ash::kibaos::GetKibaThemedIcon(name);
  if (icon.isNull()) {
    return false;
  }
  canvas->DrawImageInt(icon, 0, 0, icon.width(), icon.height(),
                       center.x() - size / 2, center.y() - size / 2, size,
                       size, /*filter=*/true);
  return true;
}

void PaintLauncher(gfx::Canvas* canvas, const gfx::Point& center, bool dark) {
  PaintRoundedRect(canvas, TileAt(center, kTileSize), kTileRadius,
                   ash::kibaos::MockupTile(dark));
  PaintStrokeRect(canvas, TileAt(center, kTileSize), kTileRadius,
                  ash::kibaos::MockupGlassBorder(dark), 1.0f);
  // The pack glyph is dark, so a dark dock uses the painted light dots.
  if (!dark && PaintThemedIcon(canvas, "start-here-symbolic", center, 29)) {
    return;
  }
  constexpr float kDotRadius = 2.5f;
  constexpr int kDotGrid = 10;
  for (int row = -1; row <= 1; ++row) {
    for (int col = -1; col <= 1; ++col) {
      PaintCircle(canvas,
                  gfx::PointF(center.x() + col * kDotGrid,
                              center.y() + row * kDotGrid),
                  kDotRadius, ash::kibaos::MockupText(dark));
    }
  }
}

void PaintTrash(gfx::Canvas* canvas, const gfx::Point& center, bool dark) {
  // The Colloid trash can on light surfaces; the painted can below is the
  // default fallback and the only glyph in dark mode.
  if (!dark && PaintThemedIcon(canvas, "user-trash", center, 37)) {
    return;
  }
  const SkColor body = ash::kibaos::MockupTextMuted(dark);
  // Lid and handle.
  PaintRoundedRect(canvas,
                   gfx::RectF(center.x() - 15, center.y() - 15, 30, 4), 2.0f,
                   body);
  PaintRoundedRect(canvas,
                   gfx::RectF(center.x() - 6, center.y() - 19, 12, 5), 2.5f,
                   body);
  // Can body, tapering slightly.
  SkPathBuilder can;
  can.moveTo(center.x() - 12, center.y() - 8);
  can.lineTo(center.x() + 12, center.y() - 8);
  can.lineTo(center.x() + 9, center.y() + 19);
  can.lineTo(center.x() - 9, center.y() + 19);
  can.close();
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(body);
  canvas->DrawPath(can.detach(), flags);
  // Two soft ribs in the dock surface color.
  PaintLine(canvas, gfx::PointF(center.x() - 4, center.y() - 3),
            gfx::PointF(center.x() - 3, center.y() + 14),
            ash::kibaos::MockupPanel(dark), 1.7f);
  PaintLine(canvas, gfx::PointF(center.x() + 4, center.y() - 3),
            gfx::PointF(center.x() + 3, center.y() + 14),
            ash::kibaos::MockupPanel(dark), 1.7f);
}

// Paints a discovered app's icon. Apps without a PNG icon get a neutral tile
// with the first letter of their name.
void PaintAppIcon(gfx::Canvas* canvas,
                  const kibaos::DesktopApp& app,
                  const gfx::Point& center,
                  bool dark) {
  if (!app.icon.isNull()) {
    const int draw_size = kIconDrawSize;
    canvas->DrawImageInt(app.icon, 0, 0, app.icon.width(), app.icon.height(),
                         center.x() - draw_size / 2,
                         center.y() - draw_size / 2, draw_size, draw_size,
                         /*filter=*/true);
    return;
  }
  PaintRoundedRect(canvas, TileAt(center, kTileSize), kTileRadius,
                   ash::kibaos::MockupTile(dark));
  PaintStrokeRect(canvas, TileAt(center, kTileSize), kTileRadius,
                  ash::kibaos::MockupGlassBorder(dark), 1.0f);
  if (!app.name.empty()) {
    const std::u16string initial = base::UTF8ToUTF16(
        base::ToUpperASCII(app.name.substr(0, 1)));
    const gfx::FontList font = gfx::FontList().DeriveWithSizeDelta(6);
    const gfx::Rect text_rect = gfx::Rect(center.x() - kTileSize / 2,
                                          center.y() - kTileSize / 2, kTileSize,
                                          kTileSize);
    canvas->DrawStringRectWithFlags(initial, font,
                                    ash::kibaos::MockupText(dark), text_rect,
                                    gfx::Canvas::TEXT_ALIGN_CENTER);
  }
}

class KibaDockView : public views::View, public ColorModeObserver {
 public:
  using LauncherCallback = base::RepeatingCallback<void(base::TimeTicks)>;
  using AppCallback = base::RepeatingCallback<void(size_t)>;
  using TrashCallback = base::RepeatingCallback<void()>;

  KibaDockView(LauncherCallback on_launcher,
               AppCallback on_app,
               TrashCallback on_trash)
      : on_launcher_(std::move(on_launcher)),
        on_app_(std::move(on_app)),
        on_trash_(std::move(on_trash)) {
    SetAccessibleName(u"Dock");
    if (DarkLightModeControllerImpl* controller =
            DarkLightModeControllerImpl::Get()) {
      color_mode_controller_ = controller;
      color_mode_controller_->AddObserver(this);
      observing_color_mode_ = true;
    }
    dark_ = IsSystemDarkMode();
  }

  KibaDockView(const KibaDockView&) = delete;
  KibaDockView& operator=(const KibaDockView&) = delete;
  ~KibaDockView() override {
    if (observing_color_mode_ && color_mode_controller_ &&
        DarkLightModeControllerImpl::Get() == color_mode_controller_) {
      color_mode_controller_->RemoveObserver(this);
    }
    observing_color_mode_ = false;
  }

  // ColorModeObserver:
  void OnColorModeChanged(bool dark_mode_enabled) override {
    if (dark_ == dark_mode_enabled) {
      return;
    }
    dark_ = dark_mode_enabled;
    SchedulePaint();
  }

  void SetApps(std::vector<kibaos::DesktopApp> apps) {
    apps_ = std::move(apps);
    if (apps_.size() > kMaxDockApps) {
      apps_.resize(kMaxDockApps);
    }
    running_.assign(apps_.size(), false);
    active_.assign(apps_.size(), false);
    SchedulePaint();
  }

  // Updates the running and active indicators for the app slots.
  void SetAppState(std::vector<bool> running, std::vector<bool> active) {
    running.resize(apps_.size(), false);
    active.resize(apps_.size(), false);
    if (running_ == running && active_ == active) {
      return;
    }
    running_ = std::move(running);
    active_ = std::move(active);
    SchedulePaint();
  }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::Rect bounds = GetLocalBounds();
    if (bounds.IsEmpty()) {
      return;
    }

    const gfx::RectF dock(bounds);
    // Opaque Material 3 dock pill with a hairline outline, in the light or
    // dark KibaOS surface colors.
    PaintRoundedRect(canvas, dock, kDockCornerRadius,
                     ash::kibaos::MockupPanel(dark_));
    PaintStrokeRect(canvas, gfx::RectF(0.5f, 0.5f, bounds.width() - 1.0f,
                                      bounds.height() - 1.0f),
                    kDockCornerRadius, ash::kibaos::MockupGlassBorder(dark_),
                    1.0f);

    // Each app slot and the launcher keep a hit target of kSlotSpacing by the
    // dock height (72 x 74 px), larger than the 54 px tile that is drawn.
    const int center_y = bounds.height() / 2 - 2;
    PaintLauncher(canvas, gfx::Point(FirstSlotCenterX(0), center_y), dark_);
    for (size_t i = 0; i < apps_.size(); ++i) {
      PaintAppIcon(canvas, apps_[i],
                   gfx::Point(FirstSlotCenterX(static_cast<int>(i) + 1),
                              center_y),
                   dark_);
    }

    // Vertical separator before Trash.
    const int separator_x = SeparatorXForAppCount(apps_.size());
    PaintLine(canvas, gfx::PointF(separator_x, 19),
              gfx::PointF(separator_x, bounds.height() - 19),
              ash::kibaos::MockupGlassBorder(dark_), 1.2f);

    PaintTrash(canvas,
               gfx::Point(TrashCenterXForAppCount(apps_.size()), center_y),
               dark_);

    // A blue dot under each app that has an open window. The active app keeps
    // the original 4 px mockup dot; a running background app has a smaller
    // 3 px dot in the same colour and position.
    for (size_t i = 0; i < apps_.size(); ++i) {
      if (!running_[i] && !active_[i]) {
        continue;
      }
      PaintCircle(canvas,
                  gfx::PointF(FirstSlotCenterX(static_cast<int>(i) + 1),
                              bounds.height() - 5),
                  active_[i] ? 4.0f : 3.0f,
                  ash::kibaos::MockupActive(dark_));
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
    constexpr int kHalfSlot = kSlotSpacing / 2;
    const int launcher_x = FirstSlotCenterX(0);
    if (location.x() >= launcher_x - kHalfSlot &&
        location.x() < launcher_x + kHalfSlot) {
      if (on_launcher_) {
        on_launcher_.Run(event.time_stamp());
      }
      return true;
    }
    for (size_t i = 0; i < apps_.size(); ++i) {
      const int center_x = FirstSlotCenterX(static_cast<int>(i) + 1);
      if (location.x() >= center_x - kHalfSlot &&
          location.x() < center_x + kHalfSlot) {
        if (on_app_) {
          on_app_.Run(i);
        }
        return true;
      }
    }
    if (location.x() >= SeparatorXForAppCount(apps_.size()) && on_trash_) {
      on_trash_.Run();
    }
    return true;
  }

 private:
  LauncherCallback on_launcher_;
  AppCallback on_app_;
  TrashCallback on_trash_;
  raw_ptr<DarkLightModeControllerImpl> color_mode_controller_ = nullptr;
  bool observing_color_mode_ = false;
  bool dark_ = false;
  std::vector<kibaos::DesktopApp> apps_;
  std::vector<bool> running_;
  std::vector<bool> active_;
};

// The app drawer: a dark scrim over the desktop with a rounded panel of app
// tiles. It is a KibaOS surface like the dock and the top bar, so opening it
// does not depend on the browser-process app list views.
constexpr int kDrawerColumns = 5;
constexpr int kDrawerTileWidth = 96;
constexpr int kDrawerTileHeight = 96;
constexpr int kDrawerTileGap = 5;
constexpr int kDrawerPadding = 24;
constexpr int kDrawerHeaderHeight = 38;
constexpr int kDrawerIconSize = 48;
constexpr int kDrawerCornerRadius = 22;

class KibaAppDrawerView : public views::View, public ColorModeObserver {
 public:
  using AppCallback = base::RepeatingCallback<void(size_t)>;
  using CloseCallback = base::RepeatingClosure;

  KibaAppDrawerView(AppCallback on_app, CloseCallback on_close)
      : on_app_(std::move(on_app)), on_close_(std::move(on_close)) {
    SetAccessibleName(u"Apps");
    if (DarkLightModeControllerImpl* controller =
            DarkLightModeControllerImpl::Get()) {
      color_mode_controller_ = controller;
      color_mode_controller_->AddObserver(this);
      observing_color_mode_ = true;
    }
    dark_ = IsSystemDarkMode();
  }

  ~KibaAppDrawerView() override {
    if (observing_color_mode_ && color_mode_controller_ &&
        DarkLightModeControllerImpl::Get() == color_mode_controller_) {
      color_mode_controller_->RemoveObserver(this);
    }
    observing_color_mode_ = false;
  }

  // ColorModeObserver:
  void OnColorModeChanged(bool dark_mode_enabled) override {
    if (dark_ == dark_mode_enabled) {
      return;
    }
    dark_ = dark_mode_enabled;
    SchedulePaint();
  }

  void SetApps(const std::vector<kibaos::DesktopApp>& apps) {
    apps_ = apps;
    SchedulePaint();
  }

  gfx::Rect PanelRect() const {
    const int count = static_cast<int>(apps_.size());
    const int rows =
        std::max(1, (count + kDrawerColumns - 1) / kDrawerColumns);
    const int columns = std::min(kDrawerColumns, std::max(1, count));
    const int panel_width =
        columns * kDrawerTileWidth + (columns - 1) * kDrawerTileGap +
        2 * kDrawerPadding;
    const int panel_height = rows * kDrawerTileHeight +
                             (rows - 1) * kDrawerTileGap +
                             kDrawerHeaderHeight + 2 * kDrawerPadding;
    const gfx::Rect bounds = GetLocalBounds();
    int width = std::min(panel_width, std::max(260, bounds.width() - 48));
    int height = std::min(panel_height, std::max(200, bounds.height() - 96));
    // Keep the panel inside the window even on a display smaller than the
    // normal minimum, so no tile is drawn outside the window or the screen.
    width = std::max(0, std::min(width, bounds.width()));
    height = std::max(0, std::min(height, bounds.height()));
    int y = std::max(48, (bounds.height() - height) / 2 - 12);
    if (y + height > bounds.height()) {
      y = std::max(0, (bounds.height() - height) / 2);
    }
    return gfx::Rect((bounds.width() - width) / 2, y, width, height);
  }

  // views::View:
  void OnBoundsChanged(const gfx::Rect& /*previous_bounds*/) override {
    SchedulePaint();
  }

  gfx::Rect TileRect(size_t index) const {
    const gfx::Rect panel = PanelRect();
    const int col = static_cast<int>(index) % kDrawerColumns;
    const int row = static_cast<int>(index) / kDrawerColumns;
    return gfx::Rect(panel.x() + kDrawerPadding +
                         col * (kDrawerTileWidth + kDrawerTileGap),
                     panel.y() + kDrawerPadding + kDrawerHeaderHeight +
                         row * (kDrawerTileHeight + kDrawerTileGap),
                     kDrawerTileWidth, kDrawerTileHeight);
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::Rect bounds = GetLocalBounds();
    // The scrim is a plain dim overlay, not glass.
    cc::PaintFlags scrim;
    scrim.setAntiAlias(true);
    scrim.setColor(SkColorSetARGB(0x66, 0x00, 0x00, 0x00));
    canvas->DrawRect(gfx::RectF(bounds), scrim);

    // Opaque Material 3 panel with a hairline outline, in the current mode.
    const gfx::Rect panel = PanelRect();
    PaintRoundedRect(canvas, gfx::RectF(panel), kDrawerCornerRadius,
                     kibaos::MockupPanel(dark_));
    PaintStrokeRect(canvas, gfx::RectF(panel.x() + 0.5f, panel.y() + 0.5f,
                                      panel.width() - 1.0f,
                                      panel.height() - 1.0f),
                    kDrawerCornerRadius, kibaos::MockupGlassBorder(dark_),
                    1.0f);

    const gfx::FontList heading_font =
        gfx::FontList().DeriveWithSizeDelta(4);
    canvas->DrawStringRectWithFlags(
        u"Apps", heading_font, kibaos::MockupText(dark_),
        gfx::Rect(panel.x() + kDrawerPadding, panel.y() + kDrawerPadding - 4,
                  panel.width() - 2 * kDrawerPadding, kDrawerHeaderHeight),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

    if (apps_.empty()) {
      // A friendly empty state: say what is missing and what happens next.
      const gfx::Rect empty_rect(
          panel.x() + kDrawerPadding,
          panel.y() + kDrawerPadding + kDrawerHeaderHeight,
          panel.width() - 2 * kDrawerPadding,
          panel.height() - kDrawerPadding - kDrawerHeaderHeight);
      const gfx::FontList empty_font = gfx::FontList().DeriveWithSizeDelta(1);
      const gfx::FontList hint_font = gfx::FontList().DeriveWithSizeDelta(-1);
      const int text_height = empty_font.GetHeight() + hint_font.GetHeight() + 6;
      const gfx::Rect text_rect(
          empty_rect.x(),
          empty_rect.y() + std::max(0, (empty_rect.height() - text_height) / 2),
          empty_rect.width(), text_height);
      const gfx::Rect title_rect(text_rect.x(), text_rect.y(),
                                 text_rect.width(), empty_font.GetHeight());
      const gfx::Rect hint_rect(title_rect.x(),
                                title_rect.bottom() + 6,
                                title_rect.width(), hint_font.GetHeight());
      canvas->DrawStringRectWithFlags(
          u"No apps yet", empty_font, kibaos::MockupText(dark_), title_rect,
          gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
      canvas->DrawStringRectWithFlags(
          u"Apps you add will show up here.", hint_font,
          kibaos::MockupTextMuted(dark_), hint_rect,
          gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
      return;
    }

    const gfx::FontList name_font = gfx::FontList().DeriveWithSizeDelta(-1);
    for (size_t i = 0; i < apps_.size(); ++i) {
      const gfx::Rect tile = TileRect(i);
      if (tile.bottom() > panel.bottom() - kDrawerPadding / 2) {
        break;
      }
      if (tile.right() > panel.right() - kDrawerPadding / 2) {
        continue;
      }
      PaintRoundedRect(canvas, gfx::RectF(tile), 15.0f,
                       kibaos::MockupTile(dark_));
      PaintStrokeRect(canvas, gfx::RectF(tile), 15.0f,
                      kibaos::MockupGlassBorder(dark_), 1.0f);
      const gfx::Point icon_center(
          tile.CenterPoint().x(),
          tile.y() + 10 + kDrawerIconSize / 2);
      const kibaos::DesktopApp& app = apps_[i];
      if (!app.icon.isNull()) {
        canvas->DrawImageInt(app.icon, 0, 0, app.icon.width(),
                             app.icon.height(),
                             icon_center.x() - kDrawerIconSize / 2,
                             icon_center.y() - kDrawerIconSize / 2,
                             kDrawerIconSize, kDrawerIconSize,
                             /*filter=*/true);
      } else {
        PaintRoundedRect(canvas, gfx::RectF(TileAt(icon_center, 44)),
                         12.0f, kibaos::MockupTile(dark_));
        if (!app.name.empty()) {
          canvas->DrawStringRectWithFlags(
              base::UTF8ToUTF16(
                  base::ToUpperASCII(app.name.substr(0, 1))),
              gfx::FontList().DeriveWithSizeDelta(6),
              kibaos::MockupText(dark_),
              gfx::Rect(icon_center.x() - 22, icon_center.y() - 22, 44, 44),
              gfx::Canvas::TEXT_ALIGN_CENTER |
                  gfx::Canvas::NO_SUBPIXEL_RENDERING);
        }
      }
      canvas->DrawStringRectWithFlags(
          base::UTF8ToUTF16(app.name), name_font,
          kibaos::MockupText(dark_),
          gfx::Rect(tile.x() + 4, tile.y() + 64, tile.width() - 8, 24),
          gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    }
  }

  bool OnMousePressed(const ui::MouseEvent& event) override {
    const gfx::Point location = event.location();
    const gfx::Rect panel = PanelRect();
    if (!panel.Contains(location)) {
      if (on_close_) {
        on_close_.Run();
      }
      return true;
    }
    for (size_t i = 0; i < apps_.size(); ++i) {
      const gfx::Rect tile = TileRect(i);
      if (tile.bottom() > panel.bottom() - kDrawerPadding / 2) {
        break;
      }
      if (tile.right() > panel.right() - kDrawerPadding / 2) {
        continue;
      }
      if (tile.Contains(location)) {
        if (on_app_) {
          on_app_.Run(i);
        }
        return true;
      }
    }
    return true;
  }

 private:
  raw_ptr<DarkLightModeControllerImpl> color_mode_controller_ = nullptr;
  bool observing_color_mode_ = false;
  bool dark_ = false;
  AppCallback on_app_;
  CloseCallback on_close_;
  std::vector<kibaos::DesktopApp> apps_;
};

}  // namespace

class KibaAppDrawerWidget : public views::Widget, public ui::EventHandler {
 public:
  KibaAppDrawerWidget(aura::Window* container,
                      KibaAppDrawerView::AppCallback on_app,
                      base::RepeatingClosure on_close)
      : on_close_(std::move(on_close)) {
    views::Widget::InitParams params(
        views::Widget::InitParams::WIDGET_OWNS_NATIVE_WIDGET,
        views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
    params.parent = container;
    params.name = "KibaAppDrawer";
    params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
    params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
    params.activatable = views::Widget::InitParams::Activatable::kNo;
    Init(std::move(params));
    set_focus_on_creation(false);
    auto view =
        std::make_unique<KibaAppDrawerView>(std::move(on_app), on_close_);
    view_ = view.get();
    SetContentsView(std::move(view));
  }

  ~KibaAppDrawerWidget() override { RemoveFromRoot(); }

  void ShowApps(const std::vector<kibaos::DesktopApp>& apps,
                const gfx::Rect& bounds) {
    view_->SetApps(apps);
    SetBounds(bounds);
    ShowInactive();
    StackAtTop();
    AddToRoot();
  }

  void UpdateApps(const std::vector<kibaos::DesktopApp>& apps) {
    view_->SetApps(apps);
  }

  void UpdateBounds(const gfx::Rect& bounds) {
    if (!GetNativeWindow()) {
      return;
    }
    if (GetNativeWindow()->bounds() != bounds) {
      SetBounds(bounds);
    }
  }

  void HideDrawer() {
    RemoveFromRoot();
    if (GetNativeWindow()) {
      Hide();
    }
  }

  bool HasNativeWindow() const { return GetNativeWindow() != nullptr; }
  bool IsOpen() const { return HasNativeWindow() && IsVisible(); }

  // ui::EventHandler:
  void OnKeyEvent(ui::KeyEvent* event) override {
    if (event->type() == ui::EventType::kKeyPressed &&
        event->key_code() == ui::VKEY_ESCAPE && !event->handled()) {
      event->SetHandled();
      // The callback hides the drawer, which also removes this handler.
      if (on_close_) {
        on_close_.Run();
      }
    }
  }

 private:
  // Escape is delivered to the focused window, not to the non-activatable
  // drawer. Watch the root window while the drawer is open so Escape closes
  // it, and never leave the handler behind when the drawer is hidden.
  void AddToRoot() {
    if (handler_root_ || !GetNativeWindow()) {
      return;
    }
    aura::Window* root = GetNativeWindow()->GetRootWindow();
    if (!root) {
      return;
    }
    root->AddPreTargetHandler(this);
    handler_root_ = root;
  }

  void RemoveFromRoot() {
    if (!handler_root_) {
      return;
    }
    handler_root_->RemovePreTargetHandler(this);
    handler_root_ = nullptr;
  }

  raw_ptr<KibaAppDrawerView> view_ = nullptr;
  raw_ptr<aura::Window> handler_root_ = nullptr;
  base::RepeatingClosure on_close_;
};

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
                          base::Unretained(this)),
      base::BindRepeating(&KibaDockWidget::OnTrashClicked,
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

  // Installed apps and their icons are read from disk on a worker thread.
  kibaos::DiscoverDesktopApps(base::BindOnce(
      &KibaDockWidget::OnAppsDiscovered, weak_ptr_factory_.GetWeakPtr()));
}

KibaDockWidget::~KibaDockWidget() {
  app_drawer_.reset();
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

void KibaDockWidget::OnAppsDiscovered(std::vector<kibaos::DesktopApp> apps) {
  apps_ = std::move(apps);
  if (dock_view_) {
    static_cast<KibaDockView*>(dock_view_.get())->SetApps(apps_);
  }
  if (app_drawer_ && app_drawer_->IsOpen()) {
    app_drawer_->UpdateApps(apps_);
  }
  RefreshAppStates();
  PlaceDock();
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
    // A display resize or scale change moves the drawer with its display.
    if (app_drawer_ && app_drawer_->IsOpen() && root_window_) {
      app_drawer_->UpdateBounds(
          gfx::Rect(root_window_->GetBoundsInRootWindow().size()));
    }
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
  if (window == container_ || window == root_window_) {
    // The drawer is parented into the shell window tree; drop it before the
    // tree that owns its native window goes away.
    app_drawer_.reset();
  }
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
  const size_t count = apps_.size();
  std::vector<bool> running(count, false);
  std::vector<bool> aura_active(count, false);
  if (Shell::HasInstance() && Shell::Get()->mru_window_tracker() && count > 0) {
    aura::Window* active_window = window_util::GetActiveWindow();
    const MruWindowTracker::WindowList windows =
        Shell::Get()->mru_window_tracker()->BuildMruWindowList(
            DesksMruType::kActiveDesk);
    for (aura::Window* window : windows) {
      if (!window || window == GetNativeWindow()) {
        continue;
      }
      const std::optional<size_t> index = AppIndexForWindow(apps_, window);
      if (!index) {
        continue;
      }
      running[*index] = true;
      if (window == active_window) {
        aura_active[*index] = true;
      }
    }
  }

  std::vector<bool> remote_active(count, false);
  bool any_remote_active = false;
  if (count > 0) {
    for (const kibaos::KibaRemoteWindow& window : remote_windows_) {
      any_remote_active |= window.active;
      const std::optional<size_t> index =
          AppIndexForRemoteWindow(apps_, window);
      if (!index) {
        continue;
      }
      // A minimized compositor window is still running.
      running[*index] = true;
      if (window.active) {
        remote_active[*index] = true;
      }
    }
  }

  // In --lde-drm mode an external window can hold the compositor keyboard
  // focus while Ash still remembers the last Aura window. The external active
  // window is the real focused app then, so it replaces the Aura active dot.
  const std::vector<bool> active =
      any_remote_active ? remote_active : aura_active;
  if (dock_view_) {
    static_cast<KibaDockView*>(dock_view_.get())
        ->SetAppState(running, active);
  }
}

bool KibaDockWidget::ActivateOrMinimizeExistingWindow(size_t app_index) {
  if (!Shell::HasInstance() || !Shell::Get()->mru_window_tracker() ||
      app_index >= apps_.size()) {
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
    const std::optional<size_t> window_index = AppIndexForWindow(apps_, window);
    if (window_index && *window_index == app_index) {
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

bool KibaDockWidget::ActivateOrMinimizeExternalWindow(size_t app_index) {
  std::vector<const kibaos::KibaRemoteWindow*> matching;
  if (app_index < apps_.size()) {
    for (const kibaos::KibaRemoteWindow& window : remote_windows_) {
      const std::optional<size_t> window_index =
          AppIndexForRemoteWindow(apps_, window);
      if (window_index && *window_index == app_index) {
        matching.push_back(&window);
      }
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

void KibaDockWidget::OnAppClicked(size_t app_index) {
  if (app_index >= apps_.size()) {
    return;
  }
  if (ActivateOrMinimizeExistingWindow(app_index)) {
    return;
  }
  if (ActivateOrMinimizeExternalWindow(app_index)) {
    return;
  }
  if (!kibaos::LaunchDesktopApp(apps_[app_index])) {
    LOG(WARNING) << "KibaOS dock: could not launch " << apps_[app_index].name;
  }
}

void KibaDockWidget::OnTrashClicked() {
  kibaos::OpenKibaApp(kibaos::KibaApp::kTrash);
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
    CloseAppDrawer();
    Hide();
  }
}

void KibaDockWidget::PlaceDock() {
  if (!root_window_ || !GetNativeWindow()) {
    return;
  }
  const gfx::Rect screen = root_window_->GetBoundsInRootWindow();
  if (screen.size().IsEmpty()) {
    return;
  }
  const int width = DockWidth();
  const int x = screen.x() + (screen.width() - width) / 2;
  const int y =
      screen.y() + screen.height() - kDockHeight - kDockBottomMargin;
  SetBounds(gfx::Rect(x, y, width, kDockHeight));
}

int KibaDockWidget::DockWidth() const {
  return DockWidthForAppCount(apps_.size());
}

void KibaDockWidget::OpenAppList(base::TimeTicks /*event_time_stamp*/) {
  if (!Shell::HasInstance() || !GetNativeWindow() || !root_window_) {
    return;
  }
  if (app_drawer_ && app_drawer_->IsOpen()) {
    CloseAppDrawer();
    return;
  }
  if (app_drawer_ && !app_drawer_->HasNativeWindow()) {
    // The app list container that held the drawer went away; build a new one.
    app_drawer_.reset();
  }
  if (!app_drawer_) {
    aura::Window* drawer_container =
        Shell::GetContainer(root_window_, kShellWindowId_AppListContainer);
    if (!drawer_container) {
      drawer_container = container_;
    }
    if (!drawer_container) {
      return;
    }
    app_drawer_ = std::make_unique<KibaAppDrawerWidget>(
        drawer_container,
        base::BindRepeating(&KibaDockWidget::OnDrawerAppClicked,
                            base::Unretained(this)),
        base::BindRepeating(&KibaDockWidget::CloseAppDrawer,
                            base::Unretained(this)));
  }
  app_drawer_->ShowApps(apps_,
                        gfx::Rect(root_window_->GetBoundsInRootWindow().size()));
}

void KibaDockWidget::CloseAppDrawer() {
  if (app_drawer_) {
    app_drawer_->HideDrawer();
  }
}

void KibaDockWidget::OnDrawerAppClicked(size_t app_index) {
  CloseAppDrawer();
  OnAppClicked(app_index);
}

}  // namespace ash
