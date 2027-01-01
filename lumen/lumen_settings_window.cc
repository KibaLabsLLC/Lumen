// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_settings_window.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ash/public/cpp/shell_window_ids.h"
#include "ash/public/cpp/style/color_mode_observer.h"
#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/liquid_layer_animation.h"
#include "ash/style/liquid_physics.h"
#include "ash/system/night_light/night_light_controller_impl.h"
#include "ash/wm/desks/desks_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "cc/paint/paint_flags.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "chromeos/ash/components/network/network_handler.h"
#include "chromeos/ash/components/network/network_state.h"
#include "chromeos/ash/components/network/network_state_handler.h"
#include "chromeos/ash/components/network/network_state_handler_observer.h"
#include "lumen/settings/about_page.h"
#include "lumen/settings/appearance_page.h"
#include "lumen/settings/display_page.h"
#include "lumen/settings/kiba_ai_page.h"
#include "lumen/settings/network_page.h"
#include "lumen/settings/notifications_page.h"
#include "lumen/settings/settings_common.h"
#include "lumen/settings/settings_page.h"
#include "lumen/settings/sound_page.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/aura/kibaos_window_effects.h"
#include "ui/aura/window.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/color/color_variant.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/display/manager/display_manager.h"
#include "ui/display/manager/display_manager_observer.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/vector2d.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/text_constants.h"
#include "ui/message_center/message_center.h"
#include "ui/message_center/message_center_observer.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"

namespace kibaos {

namespace liquid = ash::liquid;

namespace {

class LumenSettingsWindow;
LumenSettingsWindow* g_settings_window = nullptr;

// The fallback glyph of a sidebar item, painted when the icon pack has no icon.
enum class NavGlyph { kMoon, kBell, kWifi, kSpeaker, kMonitor, kSparkle, kInfo };

// A small sidebar icon. The pack icon is loaded once at build time; otherwise
// a simple glyph is painted in the row's text color.
class NavIconView : public views::View {
  METADATA_HEADER(NavIconView, views::View)

 public:
  NavIconView(NavGlyph glyph, const gfx::ImageSkia& icon, SkColor color)
      : glyph_(glyph), icon_(icon), color_(color) {
    SetPreferredSize(gfx::Size(settings::kNavIconSize, settings::kNavIconSize));
    SetCanProcessEventsWithinSubtree(false);
  }

  void SetColor(SkColor color) {
    if (color_ == color) {
      return;
    }
    color_ = color;
    SchedulePaint();
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const int size = settings::kNavIconSize;
    const int x = (width() - size) / 2;
    const int y = (height() - size) / 2;
    if (!settings::IsDarkMode() && !icon_.isNull() && icon_.width() > 0 &&
        icon_.height() > 0 && icon_.width() <= 512 && icon_.height() <= 512) {
      canvas->DrawImageInt(icon_, 0, 0, icon_.width(), icon_.height(), x, y,
                           size, size, /*filter=*/true);
      return;
    }
    DrawGlyph(canvas, gfx::PointF(width() / 2.0f, height() / 2.0f));
  }

 private:
  void DrawGlyph(gfx::Canvas* canvas, const gfx::PointF& c) {
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(color_);
    cc::PaintFlags stroke = fill;
    stroke.setStyle(cc::PaintFlags::kStroke_Style);
    stroke.setStrokeWidth(1.7f);
    stroke.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
    switch (glyph_) {
      case NavGlyph::kMoon: {
        SkPathBuilder crescent(SkPathFillType::kEvenOdd);
        crescent.addCircle(c.x(), c.y(), 6.0f);
        crescent.addCircle(c.x() + 3.0f, c.y() - 2.4f, 5.2f);
        canvas->DrawPath(crescent.detach(), fill);
        break;
      }
      case NavGlyph::kBell: {
        canvas->DrawRoundRect(
            gfx::RectF(c.x() - 4.6f, c.y() - 6.0f, 9.2f, 10.0f), 4.4f, fill);
        canvas->DrawCircle(gfx::PointF(c.x(), c.y() + 5.6f), 1.5f, fill);
        break;
      }
      case NavGlyph::kWifi: {
        SkPathBuilder outer;
        outer.addArc(SkRect::MakeLTRB(c.x() - 6.0f, c.y() - 4.0f,
                                      c.x() + 6.0f, c.y() + 8.0f),
                     225.0f, 90.0f);
        canvas->DrawPath(outer.detach(), stroke);
        SkPathBuilder inner;
        inner.addArc(SkRect::MakeLTRB(c.x() - 3.2f, c.y() - 1.2f,
                                      c.x() + 3.2f, c.y() + 5.2f),
                     225.0f, 90.0f);
        canvas->DrawPath(inner.detach(), stroke);
        canvas->DrawCircle(gfx::PointF(c.x(), c.y() + 5.2f), 1.4f, fill);
        break;
      }
      case NavGlyph::kSpeaker: {
        SkPathBuilder body;
        body.moveTo(c.x() - 6.5f, c.y() - 2.2f);
        body.lineTo(c.x() - 3.5f, c.y() - 2.2f);
        body.lineTo(c.x(), c.y() - 5.5f);
        body.lineTo(c.x(), c.y() + 5.5f);
        body.lineTo(c.x() - 3.5f, c.y() + 2.2f);
        body.lineTo(c.x() - 6.5f, c.y() + 2.2f);
        body.close();
        canvas->DrawPath(body.detach(), fill);
        SkPathBuilder wave;
        wave.addArc(SkRect::MakeLTRB(c.x() - 2.0f, c.y() - 4.4f,
                                     c.x() + 5.6f, c.y() + 4.4f),
                    -45.0f, 90.0f);
        canvas->DrawPath(wave.detach(), stroke);
        break;
      }
      case NavGlyph::kMonitor: {
        canvas->DrawRoundRect(gfx::RectF(c.x() - 7.0f, c.y() - 5.5f, 14.0f, 9.5f),
                              2.2f, stroke);
        canvas->DrawLine(gfx::PointF(c.x(), c.y() + 4.0f),
                         gfx::PointF(c.x(), c.y() + 6.8f), stroke);
        canvas->DrawLine(gfx::PointF(c.x() - 3.4f, c.y() + 6.8f),
                         gfx::PointF(c.x() + 3.4f, c.y() + 6.8f), stroke);
        break;
      }
      case NavGlyph::kSparkle: {
        // A four-point sparkle for Kiba AI.
        SkPathBuilder star;
        for (int i = 0; i < 8; ++i) {
          const float angle = -1.5707963f + i * 0.7853982f;
          const float radius = (i % 2 == 0) ? 7.0f : 2.7f;
          const float px = c.x() + std::cos(angle) * radius;
          const float py = c.y() + std::sin(angle) * radius;
          if (i == 0) {
            star.moveTo(px, py);
          } else {
            star.lineTo(px, py);
          }
        }
        star.close();
        canvas->DrawPath(star.detach(), fill);
        break;
      }
      case NavGlyph::kInfo: {
        canvas->DrawCircle(c, 6.6f, stroke);
        canvas->DrawCircle(gfx::PointF(c.x(), c.y() - 2.8f), 1.1f, fill);
        canvas->DrawLine(gfx::PointF(c.x(), c.y() - 0.4f),
                         gfx::PointF(c.x(), c.y() + 3.6f), stroke);
        break;
      }
    }
  }

  NavGlyph glyph_;
  gfx::ImageSkia icon_;
  SkColor color_;
};

BEGIN_METADATA(NavIconView)
END_METADATA

// Scales a layer about its own centre. A small scale reads as a soft press.
gfx::Transform ScaleAboutCenter(float width, float height, float scale) {
  gfx::Transform transform;
  transform.Translate(width * (1.0f - scale) / 2.0f,
                      height * (1.0f - scale) / 2.0f);
  transform.Scale(scale, scale);
  return transform;
}

// One sidebar row: icon plus a focusable button. A click on the icon also
// selects the page. Pressing the row gives a short spring squash and release,
// and the row settles from a small scale when it becomes the selected page.
class NavRow : public views::BoxLayoutView {
  METADATA_HEADER(NavRow, views::BoxLayoutView)

 public:
  explicit NavRow(base::RepeatingClosure on_click)
      : on_click_(std::move(on_click)) {
    SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
    SetInsideBorderInsets(gfx::Insets::VH(0, 10));
    SetBetweenChildSpacing(8);
    // A layer makes the row transformable. It is not opaque, so the rounded
    // selected background still blends with the sidebar behind it.
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
  }

  // The row was picked: settle it from a slightly smaller scale. No bounce:
  // this is not a flick.
  void AnimateSelected() {
    ui::Layer* row_layer = layer();
    if (!row_layer || gfx::Animation::PrefersReducedMotion()) {
      return;
    }
    liquid::SpringAnimationOptions options;
    options.spec = liquid::kQuickSpring;
    liquid::ScheduleSpringTransform(
        row_layer, ScaleAboutCenter(width(), height(), 0.96f),
        gfx::Transform(), options);
  }

  bool OnMousePressed(const ui::MouseEvent& event) override {
    // Select on release, not on press, so a press-and-drag off the row does
    // not change the page.
    if (event.IsOnlyLeftMouseButton()) {
      SetPressedVisual(true);
      return true;
    }
    return views::BoxLayoutView::OnMousePressed(event);
  }

  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (event.IsOnlyLeftMouseButton()) {
      SetPressedVisual(false);
      if (on_click_ && HitTestPoint(event.location())) {
        on_click_.Run();
      }
      return;
    }
    views::BoxLayoutView::OnMouseReleased(event);
  }

  void OnMouseCaptureLost() override {
    SetPressedVisual(false);
    views::BoxLayoutView::OnMouseCaptureLost();
  }

 private:
  void SetPressedVisual(bool pressed) {
    ui::Layer* row_layer = layer();
    if (!row_layer) {
      return;
    }
    if (gfx::Animation::PrefersReducedMotion()) {
      row_layer->SetTransform(gfx::Transform());
      return;
    }
    // Critical damping: the press releases to rest with no wobble.
    liquid::SpringAnimationOptions options;
    options.spec = liquid::kQuickSpring;
    gfx::Transform target;
    if (pressed) {
      target = ScaleAboutCenter(width(), height(), 0.96f);
    }
    liquid::ScheduleSpringTransform(
        row_layer, pressed ? gfx::Transform() : ScaleAboutCenter(width(), height(), 0.96f),
        target, options);
  }

  base::RepeatingClosure on_click_;
};

BEGIN_METADATA(NavRow)
END_METADATA

// The title row of the frameless Settings window. Dragging it moves the
// window; the Close button is a child and handles its own clicks.
class SettingsTitleBar : public views::BoxLayoutView {
  METADATA_HEADER(SettingsTitleBar, views::BoxLayoutView)

 public:
  SettingsTitleBar() {
    SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
    SetBetweenChildSpacing(settings::kRowSpacing);
  }

  bool OnMousePressed(const ui::MouseEvent& event) override {
    if (event.IsOnlyLeftMouseButton() && GetWidget()) {
      // Both values are in screen coordinates.
      drag_offset_ = GetWidget()->GetWindowBoundsInScreen().origin() -
                     event.root_location();
      dragging_ = true;
      return true;
    }
    return views::BoxLayoutView::OnMousePressed(event);
  }

  bool OnMouseDragged(const ui::MouseEvent& event) override {
    if (dragging_ && event.IsLeftMouseButton() && GetWidget()) {
      views::Widget* widget = GetWidget();
      aura::Window* window = widget->GetNativeWindow();
      aura::Window* parent = window ? window->parent() : nullptr;
      if (window && parent) {
        const gfx::Rect bounds = widget->GetWindowBoundsInScreen();
        gfx::Point origin = event.root_location() + drag_offset_;

        // Keep the whole window on its display, so the title row can never be
        // dragged off screen.
        const gfx::Rect display = window->GetRootWindow()->GetBoundsInScreen();
        const int max_x =
            std::max(display.x(), display.right() - bounds.width());
        const int max_y =
            std::max(display.y(), display.bottom() - bounds.height());
        origin.set_x(std::clamp(origin.x(), display.x(), max_x));
        origin.set_y(std::clamp(origin.y(), display.y(), max_y));

        // Widget::SetBounds takes parent coordinates, while the pointer and
        // the window bounds above are in screen coordinates.
        const gfx::Rect parent_screen = parent->GetBoundsInScreen();
        widget->SetBounds(gfx::Rect(origin.x() - parent_screen.x(),
                                    origin.y() - parent_screen.y(),
                                    bounds.width(), bounds.height()));
        return true;
      }
    }
    return views::BoxLayoutView::OnMouseDragged(event);
  }

  void OnMouseCaptureLost() override {
    dragging_ = false;
    views::BoxLayoutView::OnMouseCaptureLost();
  }

 private:
  gfx::Vector2d drag_offset_;
  bool dragging_ = false;
};

BEGIN_METADATA(SettingsTitleBar)
END_METADATA

// Returns true when |query| matches the page title, subtitle or keywords.
bool PageMatches(const settings::SettingsPage& page,
                 const std::u16string& query) {
  if (query.empty()) {
    return true;
  }
  const std::u16string title = base::ToLowerASCII(page.Title());
  if (title.find(query) != std::u16string::npos) {
    return true;
  }
  const std::u16string subtitle = base::ToLowerASCII(page.Subtitle());
  if (!subtitle.empty() && subtitle.find(query) != std::u16string::npos) {
    return true;
  }
  for (const std::u16string& word : page.Keywords()) {
    if (base::ToLowerASCII(word).find(query) != std::u16string::npos) {
      return true;
    }
  }
  return false;
}

// The single Settings window. It is created on demand and deleted when the
// user closes the window or when CloseLumenSettingsWindow() is called.
class LumenSettingsWindow : public views::WidgetDelegate,
                            public views::TextfieldController,
                            public ash::ColorModeObserver,
                            public message_center::MessageCenterObserver,
                            public ash::NetworkStateHandlerObserver,
                            public ash::CrasAudioHandler::AudioObserver,
                            public ash::NightLightController::Observer,
                            public display::DisplayManagerObserver {
 public:
  LumenSettingsWindow() {
    set_internal_name("KibaoSettings");
    SetTitle(u"Settings");
    SetAccessibleTitle(u"Settings");
    // The window is a KibaOS frameless panel with its own Close button, so
    // Ash does not add system window controls or a Views frame.
    SetCanMinimize(false);
    SetCanMaximize(false);
    SetCanResize(false);

    BuildUi();
    InitWidget();
    RegisterObservers();
    RefreshAll();
    ShowPage(0);
    ApplyColors();
  }

  LumenSettingsWindow(const LumenSettingsWindow&) = delete;
  LumenSettingsWindow& operator=(const LumenSettingsWindow&) = delete;

  ~LumenSettingsWindow() override {
    weak_factory_.InvalidateWeakPtrs();
    RemoveObservers();
    CloseWidget();
    widget_.reset();
    contents_ = nullptr;
  }

  views::Widget* widget() const { return widget_.get(); }
  bool IsOpen() const { return widget_ && !widget_->IsClosed(); }

  // views::WidgetDelegate:
  std::u16string GetWindowTitle() const override { return u"Settings"; }
  std::string GetWindowName() const override { return "KibaoSettings"; }
  views::View* GetContentsView() override { return contents_; }

  void Show() {
    if (!IsOpen()) {
      return;
    }
    if (!widget_->IsVisible()) {
      // Centre the window on the primary display in root coordinates.
      gfx::Rect screen;
      if (ash::Shell::HasInstance()) {
        if (aura::Window* root = ash::Shell::GetPrimaryRootWindow()) {
          screen = root->GetBoundsInRootWindow();
        }
      }
      if (screen.IsEmpty()) {
        screen = gfx::Rect(settings::kWindowWidth, settings::kWindowHeight);
      }
      const int width = std::min(settings::kWindowWidth,
                                 std::max(360, screen.width() - 48));
      const int height = std::min(settings::kWindowHeight,
                                  std::max(300, screen.height() - 96));
      gfx::Rect bounds(
          screen.x() + (screen.width() - width) / 2,
          screen.y() + std::max(48, (screen.height() - height) / 2), width,
          height);
      // Widget::SetBounds takes the parent container's coordinates, not the
      // root window's.
      aura::Window* window = widget_->GetNativeWindow();
      aura::Window* parent = window ? window->parent() : nullptr;
      if (parent) {
        const gfx::Rect parent_in_root = parent->GetBoundsInRootWindow();
        bounds.Offset(-parent_in_root.x(), -parent_in_root.y());
      }
      widget_->SetBounds(bounds);
    }
    const bool was_visible = widget_->IsVisible();
    widget_->Show();
    if (!was_visible) {
      AnimateWindowOpen();
    }
    if (IsOpen()) {
      widget_->Activate();
      if (search_field_) {
        search_field_->RequestFocus();
      }
    }
  }

  // A short, calm entrance: the panel fades in and grows from 96% to its full
  // size on a critically damped spring (no bounce). Reduced motion snaps.
  void AnimateWindowOpen() {
    if (!widget_) {
      return;
    }
    ui::Layer* window_layer =
        widget_->GetNativeWindow() ? widget_->GetNativeWindow()->layer()
                                   : nullptr;
    if (!window_layer) {
      return;
    }
    if (gfx::Animation::PrefersReducedMotion()) {
      window_layer->SetOpacity(1.0f);
      window_layer->SetTransform(gfx::Transform());
      return;
    }
    const gfx::Rect bounds = window_layer->bounds();
    constexpr float kOpenScale = 0.96f;
    liquid::SpringAnimationOptions options;
    options.spec = liquid::kSettleSpring;
    liquid::ScheduleSpringOpacity(window_layer, 0.0f, 1.0f, options);
    liquid::ScheduleSpringTransform(window_layer,
                                   ScaleAboutCenter(bounds.width(),
                                                    bounds.height(),
                                                    kOpenScale),
                                   gfx::Transform(), options);
  }

  void WidgetIsZombie(views::Widget* widget) override {
    if (widget != widget_.get()) {
      return;
    }
    // The native window went away while the client still owns the Widget. Let
    // the event loop finish the close before the singleton is deleted.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&LumenSettingsWindow::DeleteIfClosed,
                                  weak_factory_.GetWeakPtr()));
  }

  // views::TextfieldController:
  void ContentsChanged(views::Textfield* sender,
                       const std::u16string& new_contents) override {
    UpdateSearch(new_contents);
  }

  bool HandleKeyEvent(views::Textfield* sender,
                      const ui::KeyEvent& key_event) override {
    if (key_event.type() == ui::EventType::kKeyPressed &&
        key_event.key_code() == ui::VKEY_ESCAPE && sender) {
      if (!sender->GetText().empty()) {
        sender->SetText(std::u16string());
        UpdateSearch(std::u16string());
      } else {
        OnClosePressed();
      }
      return true;
    }
    return false;
  }

  // ash::ColorModeObserver:
  void OnColorModeChanged(bool dark_mode_enabled) override {
    appearance_page_->Refresh();
    kiba_ai_page_->Refresh();
    ApplyColors();
  }

  // message_center::MessageCenterObserver:
  void OnQuietModeChanged(bool in_quiet_mode) override {
    notifications_page_->Refresh();
  }

  // ash::NetworkStateHandlerObserver:
  void NetworkListChanged() override { network_page_->Refresh(); }
  void DeviceListChanged() override { network_page_->Refresh(); }
  void DefaultNetworkChanged(const ash::NetworkState* /*network*/) override {
    network_page_->Refresh();
  }
  void NetworkConnectionStateChanged(
      const ash::NetworkState* /*network*/) override {
    network_page_->Refresh();
  }
  void OnShuttingDown() override {
    observing_network_ = false;
    network_state_handler_ = nullptr;
  }

  // ash::CrasAudioHandler::AudioObserver:
  void OnOutputNodeVolumeChanged(uint64_t /*node_id*/,
                                 int /*volume*/) override {
    sound_page_->Refresh();
  }
  void OnOutputMuteChanged(bool /*mute_on*/) override {
    sound_page_->Refresh();
  }
  void OnAudioNodesChanged() override { sound_page_->Refresh(); }
  void OnActiveOutputNodeChanged() override { sound_page_->Refresh(); }

  // ash::NightLightController::Observer:
  void OnNightLightEnabledChanged(bool enabled) override {
    display_page_->Refresh();
  }

  // display::DisplayManagerObserver:
  void OnDisplaysInitialized() override { display_page_->Refresh(); }
  void OnDidProcessDisplayChanges(
      const display::DisplayManagerObserver::DisplayConfigurationChange&
          /*configuration_change*/) override {
    display_page_->Refresh();
  }
  void OnDidApplyDisplayChanges() override { display_page_->Refresh(); }

 private:
  // Closes the native window now, if it is still open. The Widget itself is
  // destroyed by the owner right after this call.
  void CloseWidget() {
    if (widget_ && !widget_->IsClosed()) {
      widget_->CloseNow();
    }
  }

  void InitWidget() {
    // Use the same frameless panel recipe as the other KibaOS surfaces: the
    // window is a child of the shell desktop container, has no Views frame,
    // and paints its own frosted glass rounded panel.
    views::Widget::InitParams params(
        views::Widget::InitParams::CLIENT_OWNS_WIDGET,
        views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
    params.delegate = this;
    params.name = "KibaoSettings";
    params.bounds =
        gfx::Rect(0, 0, settings::kWindowWidth, settings::kWindowHeight);
    params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
    params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
    if (ash::Shell::HasInstance()) {
      aura::Window* root = ash::Shell::GetPrimaryRootWindow();
      params.context = root;
      if (root) {
        if (aura::Window* parent = ash::Shell::GetContainer(
                root, ash::desks_util::GetActiveDeskContainerId())) {
          params.parent = parent;
        }
      }
    }
    widget_ = std::make_unique<views::Widget>();
    widget_->Init(std::move(params));
    if (widget_->GetNativeWindow()) {
      aura::kibaos::SurfaceStyle style =
          aura::kibaos::SurfaceStyleForLayer(
              aura::kibaos::SurfaceLayer::kOverlay);
      style.corner_radius = settings::kWindowRadius;
      aura::kibaos::ApplySurfaceStyle(widget_->GetNativeWindow(), style);
    }
  }

  void AddPage(std::unique_ptr<settings::SettingsPage> page) {
    auto* page_view =
        page_container_->AddChildView(std::make_unique<views::BoxLayoutView>());
    page_view->SetOrientation(views::BoxLayout::Orientation::kVertical);
    page_view->SetBetweenChildSpacing(settings::kCardSpacing);
    page_view->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
    page_view->SetVisible(false);
    page->Build(page_view);
    pages_.push_back(std::move(page));
    page_views_.push_back(page_view);
  }

  NavRow* AddNavRow(views::BoxLayoutView* parent, size_t page_index) {
    auto* row = parent->AddChildView(std::make_unique<NavRow>(
        base::BindRepeating(&LumenSettingsWindow::ShowPage,
                            weak_factory_.GetWeakPtr(), page_index)));
    row->SetPreferredSize(gfx::Size(settings::kSidebarWidth,
                                    settings::kNavRowHeight));

    static constexpr NavGlyph kGlyphs[] = {
        NavGlyph::kMoon, NavGlyph::kBell, NavGlyph::kWifi,
        NavGlyph::kSpeaker, NavGlyph::kMonitor, NavGlyph::kSparkle,
        NavGlyph::kInfo};
    const size_t glyph_index = page_index % std::size(kGlyphs);
    const gfx::ImageSkia icon =
        page_index < nav_icons_.size() ? nav_icons_[page_index]
                                       : gfx::ImageSkia();
    auto* icon_view = row->AddChildView(std::make_unique<NavIconView>(
        kGlyphs[glyph_index], icon, settings::TextColor(settings::IsDarkMode())));
    if (page_index < icon_views_.size()) {
      icon_views_[page_index] = icon_view;
    }

    auto* button = row->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&LumenSettingsWindow::ShowPage,
                            weak_factory_.GetWeakPtr(), page_index),
        pages_[page_index]->Title()));
    button->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    button->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
    button->SetAccessibleName(pages_[page_index]->Title());
    button->SetMinSize(gfx::Size(0, settings::kNavRowHeight - 8));
    row->SetFlexForView(button, 1);
    if (page_index < button_views_.size()) {
      button_views_[page_index] = button;
    }
    return row;
  }

  void BuildUi() {
    const bool dark = settings::IsDarkMode();
    auto* root = new views::BoxLayoutView();
    contents_ = root;
    root->SetOrientation(views::BoxLayout::Orientation::kVertical);
    root->SetInsideBorderInsets(gfx::Insets(settings::kOuterPadding));
    root->SetBetweenChildSpacing(settings::kColumnSpacing);
    root->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
    root->SetBackground(views::CreateRoundedRectBackground(
        settings::SurfaceColor(dark), settings::kWindowRadius));

    auto* header_row = root->AddChildView(std::make_unique<SettingsTitleBar>());

    heading_ =
        header_row->AddChildView(std::make_unique<views::Label>(u"Settings"));
    heading_->SetFontList(gfx::FontList().DeriveWithSizeDelta(10));
    heading_->SetEnabledColor(settings::TextColor(dark));
    heading_->SetAutoColorReadabilityEnabled(false);
    header_row->SetFlexForView(heading_, 1);

    close_button_ =
        header_row->AddChildView(std::make_unique<views::LabelButton>(
            base::BindRepeating(&LumenSettingsWindow::OnClosePressed,
                                weak_factory_.GetWeakPtr()),
            u"Close"));
    close_button_->SetEnabledTextColors(settings::TextColor(dark));
    close_button_->SetBackground(views::CreateRoundedRectBackground(
        settings::ControlOffColor(dark), 12));
    close_button_->SetMinSize(gfx::Size(72, 32));
    close_button_->SetAccessibleName(u"Close Settings");

    auto* body = root->AddChildView(std::make_unique<views::BoxLayoutView>());
    root->SetFlexForView(body, 1);
    body->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    body->SetBetweenChildSpacing(settings::kColumnSpacing);
    body->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    // Sidebar: search box, page list, then the Advanced group.
    sidebar_ = body->AddChildView(std::make_unique<views::BoxLayoutView>());
    sidebar_->SetPreferredSize(gfx::Size(settings::kSidebarWidth, 0));
    sidebar_->SetOrientation(views::BoxLayout::Orientation::kVertical);
    sidebar_->SetInsideBorderInsets(gfx::Insets(10));
    sidebar_->SetBetweenChildSpacing(settings::kCardSpacing);
    sidebar_->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
    sidebar_->SetBackground(views::CreateRoundedRectBackground(
        settings::SidebarColor(dark), settings::kCardRadius));

    search_field_ =
        sidebar_->AddChildView(std::make_unique<views::Textfield>());
    search_field_->SetPlaceholderText(u"Search settings");
    search_field_->SetAccessibleName(u"Search settings");
    search_field_->SetController(this);
    search_field_->SetBackgroundColor(
        ui::ColorVariant(settings::CardColor(dark)));
    search_field_->SetCornerRadius(settings::kRowRadius);
    search_field_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(8, 8)));
    search_field_->SetPreferredSize(gfx::Size(settings::kSidebarWidth - 20, 36));

    nav_ = sidebar_->AddChildView(std::make_unique<views::BoxLayoutView>());
    nav_->SetOrientation(views::BoxLayout::Orientation::kVertical);
    nav_->SetBetweenChildSpacing(2);
    nav_->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    page_container_ = body->AddChildView(std::make_unique<views::BoxLayoutView>());
    body->SetFlexForView(page_container_, 1);
    page_container_->SetOrientation(views::BoxLayout::Orientation::kVertical);
    page_container_->SetBetweenChildSpacing(settings::kCardSpacing);
    page_container_->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
    // The page contents get their own non-opaque layer so a page switch can
    // fade and slide the whole page as one sheet.
    page_container_->SetPaintToLayer();
    page_container_->layer()->SetFillsBoundsOpaquely(false);

    // Load the sidebar icons once, then create the pages in a fixed order.
    // The About page has no pack icon and always paints its info glyph.
    static constexpr const char* kNavIconNames[] = {
        "dark-mode-symbolic", "notifications-disabled-symbolic",
        "network-wireless-symbolic", "audio-volume-high-symbolic",
        "display-brightness-symbolic", "", ""};
    for (const char* name : kNavIconNames) {
      nav_icons_.push_back(settings::LoadSidebarIcon(name));
    }

    AddPage(std::make_unique<settings::AppearancePage>());
    appearance_page_ =
        static_cast<settings::AppearancePage*>(pages_.back().get());
    AddPage(std::make_unique<settings::NotificationsPage>());
    notifications_page_ =
        static_cast<settings::NotificationsPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::NetworkPage>());
    network_page_ = static_cast<settings::NetworkPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::SoundPage>());
    sound_page_ = static_cast<settings::SoundPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::DisplayPage>());
    display_page_ = static_cast<settings::DisplayPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::KibaAiPage>());
    kiba_ai_page_ = static_cast<settings::KibaAiPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::AboutPage>());
    about_page_ = static_cast<settings::AboutPage*>(pages_.back().get());

    nav_rows_.assign(pages_.size(), nullptr);
    button_views_.assign(pages_.size(), nullptr);
    icon_views_.assign(pages_.size(), nullptr);
    for (size_t i = 0; i < pages_.size(); ++i) {
      if (!pages_[i]->IsAdvanced()) {
        nav_rows_[i] = AddNavRow(nav_, i);
      }
    }
    bool any_advanced = false;
    for (const auto& page : pages_) {
      any_advanced = any_advanced || page->IsAdvanced();
    }
    if (any_advanced) {
      advanced_heading_ =
          nav_->AddChildView(std::make_unique<views::Label>(u"Advanced"));
      advanced_heading_->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
      advanced_heading_->SetEnabledColor(settings::MutedTextColor(dark));
      advanced_heading_->SetAutoColorReadabilityEnabled(false);
      advanced_heading_->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(8, 4, 0, 0)));
      for (size_t i = 0; i < pages_.size(); ++i) {
        if (pages_[i]->IsAdvanced()) {
          nav_rows_[i] = AddNavRow(nav_, i);
        }
      }
    }

    empty_label_ = sidebar_->AddChildView(
        std::make_unique<views::Label>(u"No settings match your search"));
    empty_label_->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
    empty_label_->SetEnabledColor(settings::MutedTextColor(dark));
    empty_label_->SetAutoColorReadabilityEnabled(false);
    empty_label_->SetMultiLine(true);
    empty_label_->SetMaximumWidth(settings::kSidebarWidth - 20);
    empty_label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    empty_label_->SetVisible(false);

    empty_hint_ = sidebar_->AddChildView(std::make_unique<views::Label>(
        u"Try another word, or clear the search to see every page."));
    empty_hint_->SetFontList(gfx::FontList().DeriveWithSizeDelta(-2));
    empty_hint_->SetEnabledColor(settings::MutedTextColor(dark));
    empty_hint_->SetAutoColorReadabilityEnabled(false);
    empty_hint_->SetMultiLine(true);
    empty_hint_->SetMaximumWidth(settings::kSidebarWidth - 20);
    empty_hint_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    empty_hint_->SetVisible(false);
  }

  // Restyles the shell widgets to the active light or dark color mode and
  // asks each page to do the same.
  void ApplyColors() {
    const bool dark = settings::IsDarkMode();
    if (contents_) {
      static_cast<views::View*>(contents_)->SetBackground(
          views::CreateRoundedRectBackground(settings::SurfaceColor(dark),
                                             settings::kWindowRadius));
    }
    if (heading_) {
      heading_->SetEnabledColor(settings::TextColor(dark));
    }
    if (close_button_) {
      close_button_->SetEnabledTextColors(settings::TextColor(dark));
      close_button_->SetBackground(views::CreateRoundedRectBackground(
          settings::ControlOffColor(dark), 12));
    }
    if (sidebar_) {
      sidebar_->SetBackground(views::CreateRoundedRectBackground(
          settings::SidebarColor(dark), settings::kCardRadius));
    }
    if (search_field_) {
      search_field_->SetBackgroundColor(
          ui::ColorVariant(settings::CardColor(dark)));
    }
    if (advanced_heading_) {
      advanced_heading_->SetEnabledColor(settings::MutedTextColor(dark));
    }
    if (empty_label_) {
      empty_label_->SetEnabledColor(settings::MutedTextColor(dark));
    }
    if (empty_hint_) {
      empty_hint_->SetEnabledColor(settings::MutedTextColor(dark));
    }
    RestyleNav();
    for (auto& page : pages_) {
      page->ApplyColors();
    }
  }

  // Applies the selected or normal colors to every sidebar row.
  void RestyleNav() {
    const bool dark = settings::IsDarkMode();
    for (size_t i = 0; i < nav_rows_.size(); ++i) {
      if (!nav_rows_[i]) {
        continue;
      }
      const bool selected = i == current_page_;
      const bool selected_row = selected && page_views_[i]->GetVisible();
      if (selected_row) {
        nav_rows_[i]->SetBackground(views::CreateRoundedRectBackground(
            settings::SelectedRowColor(dark), settings::kRowRadius));
      } else {
        nav_rows_[i]->SetBackground(nullptr);
      }
      if (i < button_views_.size() && button_views_[i]) {
        button_views_[i]->SetEnabledTextColors(
            selected_row ? settings::AccentTextColor(dark)
                         : settings::TextColor(dark));
      }
      if (i < icon_views_.size() && icon_views_[i]) {
        icon_views_[i]->SetColor(
            selected_row ? settings::AccentTextColor(dark)
                         : settings::TextColor(dark));
      }
    }
  }

  void UpdateSearch(const std::u16string& query) {
    const std::u16string lowered = base::ToLowerASCII(query);
    bool any_match = false;
    size_t first_match = pages_.size();
    for (size_t i = 0; i < pages_.size(); ++i) {
      const bool match = PageMatches(*pages_[i], lowered);
      if (nav_rows_[i]) {
        nav_rows_[i]->SetVisible(match);
      }
      if (match) {
        any_match = true;
        if (first_match == pages_.size()) {
          first_match = i;
        }
      }
    }
    if (empty_label_) {
      empty_label_->SetVisible(!any_match);
    }
    if (empty_hint_) {
      empty_hint_->SetVisible(!any_match);
    }
    if (advanced_heading_) {
      bool any_advanced_visible = false;
      for (size_t i = 0; i < pages_.size(); ++i) {
        if (nav_rows_[i] && pages_[i]->IsAdvanced() && nav_rows_[i]->GetVisible()) {
          any_advanced_visible = true;
          break;
        }
      }
      advanced_heading_->SetVisible(any_advanced_visible);
    }

    if (!any_match) {
      for (auto& page_view : page_views_) {
        if (page_view) {
          page_view->SetVisible(false);
        }
      }
      RestyleNav();
      return;
    }
    if (lowered.empty()) {
      ShowPage(current_page_);
      return;
    }
    if (current_page_ >= pages_.size() ||
        !PageMatches(*pages_[current_page_], lowered)) {
      ShowPage(first_match);
    } else {
      ShowPage(current_page_);
    }
  }

  void ShowPage(size_t index) {
    if (index >= pages_.size()) {
      return;
    }
    const size_t previous_page = current_page_;
    const bool changed = index != previous_page;
    current_page_ = index;
    for (size_t i = 0; i < page_views_.size(); ++i) {
      if (page_views_[i]) {
        page_views_[i]->SetVisible(i == index);
      }
    }
    pages_[index]->Refresh();
    RestyleNav();
    if (changed) {
      AnimatePageSwitch(index > previous_page);
      if (index < nav_rows_.size() && nav_rows_[index]) {
        nav_rows_[index]->AnimateSelected();
      }
    }
  }

  // A quick, calm page change: the new page fades in while sliding a few DIP
  // from the side the user moved towards, on the quick critically damped spring
  // (no bounce). The layer animation continues from wherever the previous one
  // was, so fast page clicks never jump.
  void AnimatePageSwitch(bool forward) {
    if (!page_container_ || !widget_ || !widget_->IsVisible()) {
      return;
    }
    ui::Layer* page_layer = page_container_->layer();
    if (!page_layer) {
      return;
    }
    if (gfx::Animation::PrefersReducedMotion()) {
      page_layer->SetOpacity(1.0f);
      page_layer->SetTransform(gfx::Transform());
      return;
    }
    liquid::SpringAnimationOptions options;
    options.spec = liquid::kQuickSpring;
    constexpr float kSlide = 8.0f;
    gfx::Transform slide;
    slide.Translate(forward ? kSlide : -kSlide, 0.0f);
    // Start part-way up so the new page never flashes blank before the
    // fade takes hold; the spring still continues from the live opacity.
    liquid::ScheduleSpringOpacity(page_layer, 0.5f, 1.0f, options);
    liquid::ScheduleSpringTransform(page_layer, slide, gfx::Transform(),
                                    options);
  }

  void RegisterObservers() {
    if (ash::DarkLightModeControllerImpl* dark =
            ash::DarkLightModeControllerImpl::Get()) {
      dark_light_controller_ = dark;
      dark_light_controller_->AddObserver(this);
      observing_dark_mode_ = true;
    }

    if (message_center::MessageCenter* message_center =
            message_center::MessageCenter::Get()) {
      message_center_ = message_center;
      message_center_->AddObserver(this);
      observing_message_center_ = true;
    }

    if (ash::NetworkHandler::IsInitialized()) {
      if (ash::NetworkHandler* network_handler = ash::NetworkHandler::Get()) {
        network_handler_ = network_handler;
        if (ash::NetworkStateHandler* state_handler =
                network_handler->network_state_handler()) {
          network_state_handler_ = state_handler;
          network_state_handler_->AddObserver(this);
          observing_network_ = true;
        }
      }
    }

    if (ash::CrasAudioHandler* audio_handler = ash::CrasAudioHandler::Get()) {
      audio_handler_ = audio_handler;
      audio_handler_->AddAudioObserver(this);
      observing_audio_ = true;
    }

    if (ash::Shell::HasInstance()) {
      if (ash::NightLightControllerImpl* night_light =
              ash::Shell::Get()->night_light_controller()) {
        night_light_ = night_light;
        night_light_->AddObserver(this);
        observing_night_light_ = true;
      }
      if (display::DisplayManager* display_manager =
              ash::Shell::Get()->display_manager()) {
        display_manager_ = display_manager;
        display_manager_->AddDisplayManagerObserver(this);
        observing_displays_ = true;
      }
    }
  }

  void RemoveObservers() {
    if (observing_displays_ && display_manager_ &&
        ash::Shell::HasInstance() &&
        ash::Shell::Get()->display_manager() == display_manager_) {
      display_manager_->RemoveDisplayManagerObserver(this);
    }
    observing_displays_ = false;

    if (observing_night_light_ && night_light_ &&
        ash::Shell::HasInstance() &&
        ash::Shell::Get()->night_light_controller() == night_light_) {
      night_light_->RemoveObserver(this);
    }
    observing_night_light_ = false;

    if (observing_audio_ && audio_handler_ &&
        ash::CrasAudioHandler::Get() == audio_handler_) {
      audio_handler_->RemoveAudioObserver(this);
    }
    observing_audio_ = false;

    if (observing_network_ && network_state_handler_ &&
        ash::NetworkHandler::IsInitialized() &&
        ash::NetworkHandler::Get() == network_handler_) {
      network_state_handler_->RemoveObserver(this);
    }
    observing_network_ = false;

    if (observing_message_center_ && message_center_ &&
        message_center::MessageCenter::Get() == message_center_) {
      message_center_->RemoveObserver(this);
    }
    observing_message_center_ = false;

    if (observing_dark_mode_ && dark_light_controller_ &&
        ash::DarkLightModeControllerImpl::Get() == dark_light_controller_) {
      dark_light_controller_->RemoveObserver(this);
    }
    observing_dark_mode_ = false;
  }

  void RefreshAll() {
    appearance_page_->Refresh();
    notifications_page_->Refresh();
    network_page_->Refresh();
    sound_page_->Refresh();
    display_page_->Refresh();
    kiba_ai_page_->Refresh();
  }

  void OnClosePressed() {
    if (widget_) {
      widget_->Close();
    }
  }

  void DeleteIfClosed() {
    if (!widget_ || widget_->IsClosed()) {
      if (g_settings_window == this) {
        g_settings_window = nullptr;
        delete this;
      }
    }
  }

  raw_ptr<views::BoxLayoutView> contents_ = nullptr;
  raw_ptr<views::Label> heading_ = nullptr;
  raw_ptr<views::LabelButton> close_button_ = nullptr;
  raw_ptr<views::BoxLayoutView> sidebar_ = nullptr;
  raw_ptr<views::BoxLayoutView> nav_ = nullptr;
  raw_ptr<views::Textfield> search_field_ = nullptr;
  raw_ptr<views::BoxLayoutView> page_container_ = nullptr;
  raw_ptr<views::Label> advanced_heading_ = nullptr;
  raw_ptr<views::Label> empty_label_ = nullptr;
  raw_ptr<views::Label> empty_hint_ = nullptr;
  std::unique_ptr<views::Widget> widget_;
  std::vector<std::unique_ptr<settings::SettingsPage>> pages_;
  std::vector<raw_ptr<views::BoxLayoutView>> page_views_;
  std::vector<gfx::ImageSkia> nav_icons_;
  std::vector<raw_ptr<NavRow>> nav_rows_;
  std::vector<raw_ptr<views::LabelButton>> button_views_;
  std::vector<raw_ptr<NavIconView>> icon_views_;
  size_t current_page_ = 0;

  raw_ptr<settings::AppearancePage> appearance_page_ = nullptr;
  raw_ptr<settings::NotificationsPage> notifications_page_ = nullptr;
  raw_ptr<settings::NetworkPage> network_page_ = nullptr;
  raw_ptr<settings::SoundPage> sound_page_ = nullptr;
  raw_ptr<settings::DisplayPage> display_page_ = nullptr;
  raw_ptr<settings::KibaAiPage> kiba_ai_page_ = nullptr;
  raw_ptr<settings::AboutPage> about_page_ = nullptr;

  raw_ptr<ash::DarkLightModeControllerImpl> dark_light_controller_ = nullptr;
  raw_ptr<message_center::MessageCenter> message_center_ = nullptr;
  raw_ptr<ash::NetworkHandler> network_handler_ = nullptr;
  raw_ptr<ash::NetworkStateHandler> network_state_handler_ = nullptr;
  raw_ptr<ash::CrasAudioHandler> audio_handler_ = nullptr;
  raw_ptr<ash::NightLightControllerImpl> night_light_ = nullptr;
  raw_ptr<display::DisplayManager> display_manager_ = nullptr;

  bool observing_dark_mode_ = false;
  bool observing_message_center_ = false;
  bool observing_network_ = false;
  bool observing_audio_ = false;
  bool observing_night_light_ = false;
  bool observing_displays_ = false;

  base::WeakPtrFactory<LumenSettingsWindow> weak_factory_{this};
};

}  // namespace

void ShowLumenSettingsWindow() {
  if (!ash::Shell::HasInstance()) {
    return;
  }
  if (g_settings_window) {
    if (g_settings_window->IsOpen()) {
      g_settings_window->Show();
      return;
    }
    // The window was closed; drop the stale instance before making a new one.
    LumenSettingsWindow* stale = g_settings_window;
    g_settings_window = nullptr;
    delete stale;
  }
  g_settings_window = new LumenSettingsWindow();
  g_settings_window->Show();
}

void CloseLumenSettingsWindow() {
  LumenSettingsWindow* window = g_settings_window;
  g_settings_window = nullptr;
  delete window;
}

}  // namespace kibaos
