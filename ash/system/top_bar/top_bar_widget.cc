// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/top_bar/top_bar_widget.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "ash/constants/notifier_catalogs.h"
#include "ash/focus/focus_cycler.h"
#include "ash/public/cpp/notification_utils.h"
#include "ash/public/cpp/style/color_mode_observer.h"
#include "ash/resources/vector_icons/vector_icons.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/kibaos_theme.h"
#include "ash/style/liquid_physics.h"
#include "ash/system/kibaos/kiba_assistant_bridge.h"
#include "ash/system/kibaos/kiba_icon_theme.h"
#include "ash/system/power/power_status.h"
#include "ash/system/top_bar/control_center_bubble.h"
#include "ash/wm/work_area_insets.h"
#include "base/check.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/time_formatting.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/aura/kibaos_window_effects.h"
#include "ui/aura/window.h"
#include "ui/compositor/compositor.h"
#include "ui/compositor/compositor_animation_observer.h"
#include "ui/events/event.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/vector2d.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/message_center/message_center.h"
#include "ui/message_center/public/cpp/notification.h"
#include "ui/message_center/public/cpp/notification_delegate.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget_delegate.h"

namespace ash {

namespace {

constexpr int kIslandWidth = 212;
constexpr int kIslandHeight = 32;
constexpr int kIslandTopMargin = 6;
constexpr int kIslandCornerRadius = 16;

// Press feedback of the pill: a soft squash while it is held, then a spring
// back to full size. A fast tap gets a small bounce, a slow press stays calm.
constexpr double kPressedScale = 0.955;
constexpr base::TimeDelta kFlickPressDuration = base::Milliseconds(180);
constexpr double kMaxPillFrameSeconds = 0.033;

// One notification shows while the battery charges and goes away when the
// charger is unplugged.
constexpr char kChargingNotificationId[] = "kibaos.charging";
constexpr char kChargingNotifierId[] = "kibaos-charging";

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

// Time left in the current minute, so the clock changes when the minute rolls
// over instead of up to a second late.
base::TimeDelta DelayToNextClockMinute(base::Time now) {
  base::Time::Exploded exploded = {};
  now.LocalExplode(&exploded);
  const base::TimeDelta into_second = base::Milliseconds(
      (now - base::Time::UnixEpoch()).InMilliseconds() % 1000);
  return base::Seconds(60 - exploded.second) - into_second;
}

SkPath PillPath(const gfx::RectF& rect, float radius) {
  return SkPath::RRect(SkRRect::MakeRectXY(
      SkRect::MakeXYWH(rect.x(), rect.y(), rect.width(), rect.height()),
      radius, radius));
}

void DrawCircleIcon(gfx::Canvas* canvas,
                    const gfx::PointF& center,
                    float radius,
                    SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawCircle(center, radius, flags);
}

void DrawArc(gfx::Canvas* canvas,
             const gfx::PointF& center,
             float radius,
             float start_angle,
             float sweep_angle,
             float stroke_width,
             SkColor color) {
  SkPathBuilder path;
  path.addArc(SkRect::MakeLTRB(center.x() - radius, center.y() - radius,
                               center.x() + radius, center.y() + radius),
              start_angle, sweep_angle);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(stroke_width);
  flags.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
  flags.setColor(color);
  canvas->DrawPath(path.detach(), flags);
}

// The Wi-Fi glyph: two open arcs above a dot, all in white.
void DrawWifiIcon(gfx::Canvas* canvas,
                  const gfx::PointF& center,
                  float scale,
                  SkColor color) {
  DrawArc(canvas, gfx::PointF(center.x(), center.y() + 2.0f * scale),
          7.0f * scale, 225.0f, 90.0f, 1.7f * scale, color);
  DrawArc(canvas, gfx::PointF(center.x(), center.y() + 2.0f * scale),
          4.0f * scale, 225.0f, 90.0f, 1.7f * scale, color);
  DrawCircleIcon(canvas, gfx::PointF(center.x(), center.y() + 4.2f * scale),
                 1.25f * scale, color);
}

// The battery glyph: a rounded outline, a partial fill and a small terminal.
void DrawBatteryIcon(gfx::Canvas* canvas,
                     const gfx::PointF& center,
                     float percent,
                     SkColor color) {
  const gfx::RectF body(center.x() - 8.0f, center.y() - 4.0f, 15.0f, 8.0f);
  cc::PaintFlags outline;
  outline.setAntiAlias(true);
  outline.setStyle(cc::PaintFlags::kStroke_Style);
  outline.setStrokeWidth(1.5f);
  outline.setColor(color);
  canvas->DrawRoundRect(body, 2.5f, outline);

  const float inner_width = 11.0f * percent;
  if (inner_width > 0.0f) {
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(color);
    canvas->DrawRoundRect(
        gfx::RectF(body.x() + 2.0f, body.y() + 2.0f, inner_width, 4.0f), 1.2f,
        fill);
  }

  cc::PaintFlags nub;
  nub.setAntiAlias(true);
  nub.setColor(color);
  canvas->DrawRoundRect(
      gfx::RectF(body.right() + 1.0f, center.y() - 2.0f, 2.0f, 4.0f), 1.0f,
      nub);
}

// A four-point sparkle, the Kiba AI mark. It marks the assistant button at the
// left end of the island.
void DrawSparkleIcon(gfx::Canvas* canvas,
                     const gfx::PointF& center,
                     float outer,
                     float inner,
                     SkColor color) {
  constexpr float kPi = 3.14159265358979323846f;
  SkPathBuilder path;
  for (int i = 0; i < 8; ++i) {
    const float angle = -kPi / 2.0f + i * kPi / 4.0f;
    const float radius = (i % 2 == 0) ? outer : inner;
    const float x = center.x() + std::cos(angle) * radius;
    const float y = center.y() + std::sin(angle) * radius;
    if (i == 0) {
      path.moveTo(x, y);
    } else {
      path.lineTo(x, y);
    }
  }
  path.close();
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawPath(path.detach(), flags);
}

// Draws an island icon from the installed icon packs. Returns false when the
// pack has no such icon.
bool DrawIslandIcon(gfx::Canvas* canvas,
                    std::string_view name,
                    const gfx::PointF& center,
                    int size) {
  const gfx::ImageSkia icon = kibaos::GetKibaThemedIcon(name);
  if (icon.isNull()) {
    return false;
  }
  const int x = static_cast<int>(std::lround(center.x() - size / 2.0f));
  const int y = static_cast<int>(std::lround(center.y() - size / 2.0f));
  canvas->DrawImageInt(icon, 0, 0, icon.width(), icon.height(), x, y, size,
                       size, /*filter=*/true);
  return true;
}

}  // namespace

// The island contents. One custom-painted view keeps the pill, the blue dot,
// the clock and the status icons aligned on the pixel grid.
//
// It is a plain views::View, not an AccessiblePaneView: the island has no
// child views to focus, and an AccessiblePaneView crashes in FocusSearch on a
// click when its child list is empty.
class TopBarView : public views::View,
                   public views::WidgetDelegate,
                   public PowerStatus::Observer,
                   public ColorModeObserver,
                   public ui::CompositorAnimationObserver,
                   public ash::kibaos::KibaAssistantObserver {
 public:
  explicit TopBarView(base::RepeatingClosure on_click)
      : on_click_(std::move(on_click)) {
    SetOwnedByWidget(OwnedByWidgetPassKey());
    SetPreferredSize(gfx::Size(kIslandWidth, kIslandHeight));
    SetAccessibleName(u"Kiba AI and quick settings");
    pill_scale_.set_target(1.0);
    pill_scale_.SnapTo(1.0);
    battery_percent_ = GetBatteryPercent();
    if (PowerStatus::IsInitialized()) {
      PowerStatus::Get()->AddObserver(this);
    }
    if (DarkLightModeControllerImpl* controller =
            DarkLightModeControllerImpl::Get()) {
      color_mode_controller_ = controller;
      color_mode_controller_->AddObserver(this);
      observing_color_mode_ = true;
    }
    dark_ = IsSystemDarkMode();
    charging_ = IsCharging();
    ash::kibaos::AddKibaAssistantObserver(this);
    UpdateClock();
    ScheduleClockUpdate();
  }

  TopBarView(const TopBarView&) = delete;
  TopBarView& operator=(const TopBarView&) = delete;
  ~TopBarView() override {
    StopPillAnimation();
    ash::kibaos::RemoveKibaAssistantObserver(this);
    if (observing_color_mode_ && color_mode_controller_ &&
        DarkLightModeControllerImpl::Get() == color_mode_controller_) {
      color_mode_controller_->RemoveObserver(this);
    }
    observing_color_mode_ = false;
    if (PowerStatus::IsInitialized()) {
      PowerStatus::Get()->RemoveObserver(this);
    }
  }

  // ColorModeObserver:
  void OnColorModeChanged(bool dark_mode_enabled) override {
    if (dark_ == dark_mode_enabled) {
      return;
    }
    dark_ = dark_mode_enabled;
    SchedulePaint();
  }

  // ash::kibaos::KibaAssistantObserver:
  void OnKibaAssistantChanged() override { SchedulePaint(); }

  // views::WidgetDelegate. The view is its own contents view.
  views::View* GetContentsView() override { return this; }
  views::Widget* GetWidget() override { return views::View::GetWidget(); }
  const views::Widget* GetWidget() const override {
    return views::View::GetWidget();
  }

  bool OnMousePressed(const ui::MouseEvent& event) override {
    if (event.IsOnlyLeftMouseButton()) {
      if (!pressed_) {
        press_time_ = base::TimeTicks::Now();
        pressed_ = true;
        // The left end of the pill is the Kiba AI button; the rest of the
        // island opens the control center.
        const int x = event.location().x();
        press_on_assistant_ = x >= 18 && x < 54;
        // Press: squash towards the centre on the critical spring (no bounce).
        pill_scale_.SetSpec(liquid::kQuickSpring);
        pill_scale_.set_target(kPressedScale);
        StartPillAnimation();
        SchedulePaint();
      }
      return true;
    }
    return views::View::OnMousePressed(event);
  }

  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (pressed_) {
      pressed_ = false;
      const bool fast_tap = !press_time_.is_null() &&
                            base::TimeTicks::Now() - press_time_ <=
                                kFlickPressDuration;
      press_time_ = base::TimeTicks();
      // Release: spring back. Only a quick tap earns the small flick bounce.
      pill_scale_.SetSpec(fast_tap ? liquid::kFlickQuickSpring
                                   : liquid::kQuickSpring);
      pill_scale_.set_target(1.0);
      StartPillAnimation();
      SchedulePaint();
      const bool on_assistant = press_on_assistant_;
      press_on_assistant_ = false;
      if (on_assistant && ash::kibaos::KibaAssistantHasActions()) {
        ash::kibaos::KibaAssistantToggleTalk();
      } else if (on_click_) {
        on_click_.Run();
      }
      return;
    }
    views::View::OnMouseReleased(event);
  }

  void OnMouseCaptureLost() override {
    if (pressed_ || !pill_scale_.IsAtRest()) {
      pressed_ = false;
      press_on_assistant_ = false;
      press_time_ = base::TimeTicks();
      pill_scale_.SetSpec(liquid::kQuickSpring);
      pill_scale_.set_target(1.0);
      StartPillAnimation();
      SchedulePaint();
    }
    views::View::OnMouseCaptureLost();
  }

  void RemovedFromWidget() override {
    StopPillAnimation();
    views::View::RemovedFromWidget();
  }

  // ui::CompositorAnimationObserver: the pill's press spring.
  void OnAnimationStep(base::TimeTicks timestamp) override {
    const base::TimeDelta delta = last_frame_.is_null()
                                      ? base::Milliseconds(16)
                                      : timestamp - last_frame_;
    last_frame_ = timestamp;
    pill_scale_.Step(
        std::clamp(delta.InSecondsF(), 0.0, kMaxPillFrameSeconds));
    SchedulePaint();
    if (pill_scale_.IsAtRest()) {
      pill_scale_.StartAt(pill_scale_.target(), 0.0);
      if (!pressed_) {
        pill_scale_.SetSpec(liquid::kQuickSpring);
      }
      StopPillAnimation();
      SchedulePaint();
    }
  }

  void OnCompositingShuttingDown(ui::Compositor* compositor) override {
    observing_compositor_ = false;
    compositor_ = nullptr;
    last_frame_ = base::TimeTicks();
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::RectF bounds(GetLocalBounds());
    // The press spring scales the whole pill about its centre, so the fill,
    // rim, text and icons squash and stretch together like a soft drop. The
    // scale is clamped so an overshoot can never leave the view.
    const double zoom = std::clamp(pill_scale_.position(), 0.90, 1.05);
    const bool scaled = std::abs(zoom - 1.0) > 0.001;
    if (scaled) {
      canvas->Save();
      const double cx = width() / 2.0;
      const double cy = height() / 2.0;
      canvas->Translate(gfx::Vector2d(
          static_cast<int>(std::lround(cx * (1.0 - zoom))),
          static_cast<int>(std::lround(cy * (1.0 - zoom)))));
      canvas->Scale(static_cast<float>(zoom), static_cast<float>(zoom));
    }
    // Opaque Material 3 pill. A press dims it to the soft container color;
    // there is no glass, blur or translucent fill. Light and dark use their
    // own surface, border, text and accent colors.
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(pressed_ ? kibaos::MockupTile(dark_)
                           : kibaos::MockupPanel(dark_));
    canvas->DrawRoundRect(bounds, kIslandCornerRadius, fill);

    cc::PaintFlags rim;
    rim.setAntiAlias(true);
    rim.setStyle(cc::PaintFlags::kStroke_Style);
    rim.setStrokeWidth(1.0f);
    rim.setColor(kibaos::MockupGlassBorder(dark_));
    canvas->DrawRoundRect(gfx::RectF(0.5f, 0.5f, bounds.width() - 1.0f,
                                     bounds.height() - 1.0f),
                          kIslandCornerRadius - 0.5f, rim);

    // Kiba AI button at the left end of the island: a sparkle in a round badge
    // that turns blue while the assistant is listening or speaking and grey
    // while it is muted or not available. A ring marks a busy assistant.
    const ash::kibaos::KibaAssistantSnapshot assistant =
        ash::kibaos::GetKibaAssistantSnapshot();
    const bool assistant_available = ash::kibaos::KibaAssistantHasActions();
    const bool assistant_busy =
        ash::kibaos::KibaAssistantIsBusy(assistant.state);
    const gfx::PointF assistant_center(38.0f, height() / 2.0f);
    const SkColor assistant_color =
        assistant_available && !assistant.muted
            ? kibaos::MockupActive(dark_)
            : kibaos::MockupTextMuted(dark_);
    if (assistant_busy) {
      cc::PaintFlags ring;
      ring.setAntiAlias(true);
      ring.setStyle(cc::PaintFlags::kStroke_Style);
      ring.setStrokeWidth(1.6f);
      ring.setColor(kibaos::MockupActive(dark_));
      canvas->DrawCircle(assistant_center, 10.5f, ring);
    }
    DrawCircleIcon(canvas, assistant_center, 7.5f, assistant_color);
    DrawSparkleIcon(canvas, assistant_center, 4.8f, 1.9f, SK_ColorWHITE);

    // Clock.
    const gfx::FontList clock_font =
        gfx::FontList().DeriveWithSizeDelta(1);
    canvas->DrawStringRectWithFlags(
        clock_, clock_font, kibaos::MockupText(dark_),
        gfx::Rect(54, 0, 86, height()),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

    // Wi-Fi and battery: on light surfaces the installed icon pack (Colloid by
    // default) draws, with the painted glyphs as the fallback. The pack glyphs
    // are dark, so a dark pill always uses the painted light glyphs.
    if (!dark_ && DrawIslandIcon(canvas, "network-wireless-symbolic",
                                 gfx::PointF(158.0f, height() / 2.0f - 1.0f),
                                 16)) {
      // The icon pack supplied the glyph.
    } else {
      DrawWifiIcon(canvas, gfx::PointF(158.0f, height() / 2.0f - 1.0f), 1.0f,
                   kibaos::MockupText(dark_));
    }
    if (!dark_ && DrawIslandIcon(canvas,
                                 charging_ ? "battery-good-charging-symbolic"
                                           : "battery-good-symbolic",
                                 gfx::PointF(188.0f, height() / 2.0f), 18)) {
      // The icon pack supplied the glyph.
    } else {
      DrawBatteryIcon(canvas, gfx::PointF(188.0f, height() / 2.0f),
                      battery_percent_, kibaos::MockupText(dark_));
    }

    if (scaled) {
      canvas->Restore();
    }
  }

  static float GetBatteryPercent() {
    if (!PowerStatus::IsInitialized() ||
        !PowerStatus::Get()->IsBatteryPresent()) {
      return 0.0f;
    }
    return std::clamp(
        static_cast<float>(PowerStatus::Get()->GetBatteryPercent() / 100.0),
        0.0f, 1.0f);
  }

  static bool IsCharging() {
    return PowerStatus::IsInitialized() && PowerStatus::Get()->IsBatteryPresent() &&
           PowerStatus::Get()->IsBatteryCharging();
  }

  void OnPowerStatusChanged() override {
    const float next_percent = GetBatteryPercent();
    if (next_percent != battery_percent_) {
      battery_percent_ = next_percent;
    }
    const bool charging = IsCharging();
    if (charging != charging_) {
      charging_ = charging;
      UpdateChargingNotification();
    }
    SchedulePaint();
  }

  void UpdateChargingNotification() {
    message_center::MessageCenter* message_center =
        message_center::MessageCenter::Get();
    if (!message_center) {
      return;
    }
    if (!charging_) {
      message_center->RemoveNotification(kChargingNotificationId,
                                         /*by_user=*/false);
      return;
    }
    const int percent = static_cast<int>(
        std::lround(std::clamp(GetBatteryPercent(), 0.0f, 1.0f) * 100.0f));
    message_center::RichNotificationData rich_notification_data;
    rich_notification_data.fullscreen_visibility =
        message_center::FullscreenVisibility::OVER_USER;
    auto notification = CreateSystemNotificationPtr(
        message_center::NOTIFICATION_TYPE_SIMPLE, kChargingNotificationId,
        u"Charging",
        u"Your battery is at " + base::NumberToString16(percent) +
            u"% and is charging.",
        /*display_source=*/std::u16string(),
        message_center::NotifierId(message_center::NotifierType::SYSTEM_COMPONENT,
                                   kChargingNotifierId,
                                   NotificationCatalogName::kBatteryNotifier),
        rich_notification_data,
        base::MakeRefCounted<message_center::HandleNotificationClickDelegate>(
            base::BindRepeating([](std::optional<int>) {})),
        kNotificationLowPowerChargerIcon,
        message_center::SystemNotificationWarningLevel::NORMAL);
    message_center->AddNotification(std::move(notification));
  }

  void UpdateClock() {
    clock_ = base::TimeFormatTimeOfDay(base::Time::Now());
    SchedulePaint();
  }

  void ScheduleClockUpdate() {
    clock_timer_.Start(FROM_HERE, DelayToNextClockMinute(base::Time::Now()),
                       this, &TopBarView::OnClockTimer);
  }

 private:
  void OnClockTimer() {
    UpdateClock();
    ScheduleClockUpdate();
  }

  // Starts the press spring. Reduced motion jumps to the target; a view with
  // no compositor jumps too. The observer is only registered while the pill
  // moves, so an idle top bar costs nothing.
  void StartPillAnimation() {
    if (gfx::Animation::PrefersReducedMotion()) {
      pill_scale_.StartAt(pill_scale_.target(), 0.0);
      SchedulePaint();
      return;
    }
    if (observing_compositor_) {
      return;
    }
    if (!GetWidget()) {
      pill_scale_.StartAt(pill_scale_.target(), 0.0);
      SchedulePaint();
      return;
    }
    ui::Compositor* compositor = GetWidget()->GetCompositor();
    if (!compositor) {
      pill_scale_.StartAt(pill_scale_.target(), 0.0);
      SchedulePaint();
      return;
    }
    compositor_ = compositor;
    compositor_->AddAnimationObserver(this);
    observing_compositor_ = true;
    last_frame_ = base::TimeTicks();
  }

  void StopPillAnimation() {
    if (!observing_compositor_) {
      return;
    }
    observing_compositor_ = false;
    last_frame_ = base::TimeTicks();
    if (compositor_) {
      compositor_->RemoveAnimationObserver(this);
      compositor_ = nullptr;
    }
  }

  base::RepeatingClosure on_click_;
  std::u16string clock_;
  raw_ptr<DarkLightModeControllerImpl> color_mode_controller_ = nullptr;
  bool observing_color_mode_ = false;
  bool dark_ = false;
  float battery_percent_ = 0.0f;
  bool charging_ = false;
  bool pressed_ = false;
  bool press_on_assistant_ = false;
  base::OneShotTimer clock_timer_;

  // Press spring for the pill (1.0 at rest, kPressedScale while held).
  liquid::Spring pill_scale_{liquid::kQuickSpring};
  raw_ptr<ui::Compositor> compositor_ = nullptr;
  bool observing_compositor_ = false;
  base::TimeTicks last_frame_;
  base::TimeTicks press_time_;
};

TopBarWidget::TopBarWidget(aura::Window* container) {
  DCHECK(container);
  root_window_ = container->GetRootWindow();

  views::Widget::InitParams params(
      views::Widget::InitParams::WIDGET_OWNS_NATIVE_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.name = "TopBarWidget";
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
  params.parent = container;
  view_ = new TopBarView(base::BindRepeating(
      &TopBarWidget::ToggleControlCenter, base::Unretained(this)));
  params.delegate = view_;
  Init(std::move(params));
  set_focus_on_creation(false);
  SetContentsView(view_);

  // The island is a small opaque rounded pill: the compositor rounds just the
  // pill rather than a bar across the screen, with no blur and no transparency.
  aura::kibaos::SurfaceStyle island_style;
  island_style.corner_radius = kIslandCornerRadius;
  island_style.backdrop_blur_sigma = 0.0f;
  island_style.surface_alpha = 1.0f;
  aura::kibaos::ApplySurfaceStyle(GetNativeWindow(), island_style);

  PlaceIsland();
  UpdateForSessionState();
}

TopBarWidget::~TopBarWidget() {
  control_center_.reset();
  SetInFocusCycle(false);
  if (root_window_ && Shell::HasInstance()) {
    if (WorkAreaInsets* insets = WorkAreaInsets::ForWindow(root_window_)) {
      insets->SetTopBarHeight(0);
    }
  }
}

void TopBarWidget::PlaceIsland() {
  if (!root_window_) {
    return;
  }
  const gfx::Rect screen = root_window_->GetBoundsInRootWindow();
  const int x = screen.x() + (screen.width() - kIslandWidth) / 2;
  SetBounds(gfx::Rect(x, screen.y() + kIslandTopMargin, kIslandWidth,
                      kIslandHeight));
}

void TopBarWidget::UpdateForSessionState() {
  const bool visible =
      !Shell::Get()->session_controller()->IsUserSessionBlocked();

  if (visible) {
    PlaceIsland();
    ShowInactive();
  } else {
    Hide();
    HideControlCenter();
  }

  SetInFocusCycle(visible);
  if (root_window_ && Shell::HasInstance()) {
    if (WorkAreaInsets* insets = WorkAreaInsets::ForWindow(root_window_)) {
      // The floating island does not reserve a strip of the desktop.
      insets->SetTopBarHeight(0);
    }
  }
}

void TopBarWidget::OnSessionStateChanged(session_manager::SessionState) {
  UpdateForSessionState();
}

void TopBarWidget::SetInFocusCycle(bool in_focus_cycle) {
  if (in_focus_cycle_ == in_focus_cycle || !Shell::HasInstance()) {
    return;
  }
  FocusCycler* focus_cycler = Shell::Get()->focus_cycler();
  if (!focus_cycler) {
    return;
  }
  if (in_focus_cycle) {
    focus_cycler->AddWidget(this);
  } else {
    focus_cycler->RemoveWidget(this);
  }
  in_focus_cycle_ = in_focus_cycle;
}

void TopBarWidget::ToggleControlCenter() {
  // Defer the panel work out of the mouse release that the island is handling.
  // Creating, showing or closing a widget while the root view dispatches the
  // release can re-enter event handling; one posted task avoids that.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&TopBarWidget::ToggleControlCenterNow,
                                weak_factory_.GetWeakPtr()));
}

void TopBarWidget::ToggleControlCenterNow() {
  // The session may have left the desktop while the task was queued.
  if (!IsVisible()) {
    HideControlCenter();
    return;
  }
  if (control_center_ && control_center_->IsShown()) {
    HideControlCenter();
  } else {
    ShowControlCenter();
  }
}

void TopBarWidget::ShowControlCenter() {
  if (!view_ || (control_center_ && control_center_->IsShown())) {
    return;
  }
  control_center_ = std::make_unique<ControlCenterBubble>(
      view_, nullptr, base::DoNothing());
  control_center_->Show();
  // Show() is a no-op when the anchor has no root window; do not keep a
  // bubble that never showed, so the next click tries again.
  if (!control_center_->IsShown()) {
    control_center_.reset();
  }
}

void TopBarWidget::HideControlCenter() {
  control_center_.reset();
}

}  // namespace ash
