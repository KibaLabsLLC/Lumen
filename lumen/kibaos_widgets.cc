// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_widgets.h"

#include <memory>
#include <utility>

#include "ash/style/kibaos_theme.h"
#include "base/check.h"
#include "base/i18n/time_formatting.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "ui/aura/kibaos_window_effects.h"
#include "ui/aura/window.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/background.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace kibaos {

namespace {

// The clock widget's geometry, in DIP: a card-sized panel in the top-right
// corner of the desktop, clear of the taskbar. The size fits a time (12- or
// 24-hour) and a short date on one line each.
constexpr int kClockWidthDip = 240;
constexpr int kClockHeightDip = 116;
constexpr int kClockMarginDip = 48;
constexpr int kClockPaddingDip = 20;
constexpr int kClockSpacingDip = 2;
constexpr int kTimeFontSizeDelta = 18;

// The clock: the time above the date, on one KibaOS surface.
//
// It formats through base/i18n, so the session's locale decides the clock type
// (12- or 24-hour) and the date order; the widget carries no format strings of
// its own.
class ClockView : public views::View {
 public:
  ClockView() {
    SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(kClockPaddingDip),
        kClockSpacingDip));
    // The base layer is the layer that meets the desktop
    // (ui/aura/kibaos_window_effects.cc), and it takes the window radius of the
    // KibaOS radius scale. The compositor rounds and blurs the window itself;
    // this fill is the sheet that shows over the blurred wallpaper.
    SetBackground(views::CreateRoundedRectBackground(
        ash::kibaos::SurfaceColor(aura::kibaos::SurfaceLayer::kBase,
                                  /*dark=*/false),
        static_cast<float>(ash::kibaos::kWindowCornerRadius)));
    SetPreferredSize(gfx::Size(kClockWidthDip, kClockHeightDip));

    time_ = AddChildView(std::make_unique<views::Label>());
    time_->SetEnabledColor(ash::kibaos::kTextPrimary);
    time_->SetFontList(gfx::FontList().DeriveWithSizeDelta(kTimeFontSizeDelta));
    time_->SetCanProcessEventsWithinSubtree(false);

    date_ = AddChildView(std::make_unique<views::Label>());
    date_->SetEnabledColor(ash::kibaos::kTextSecondary);
    date_->SetCanProcessEventsWithinSubtree(false);

    Update();
  }

  ClockView(const ClockView&) = delete;
  ClockView& operator=(const ClockView&) = delete;

  ~ClockView() override = default;

  // Draws the current time and date, then wakes just after the next minute
  // boundary. A minute is the shortest thing this widget shows, so it does no
  // work in between and the displayed minute is never stale.
  void Update() {
    const base::Time now = base::Time::Now();
    time_->SetText(base::TimeFormatTimeOfDay(now));
    date_->SetText(base::TimeFormatShortDate(now));

    timer_.Start(FROM_HERE, base::Seconds(60 - now.ToTimeT() % 60 + 1), this,
                 &ClockView::Update);
  }

 private:
  raw_ptr<views::Label> time_ = nullptr;
  raw_ptr<views::Label> date_ = nullptr;
  // Cancelled by its destructor, so the widget never ticks after it is gone.
  base::RepeatingTimer timer_;
};

}  // namespace

KibaWidgets::KibaWidgets() = default;

KibaWidgets::~KibaWidgets() {
  if (wallpaper_container_) {
    wallpaper_container_->RemoveObserver(this);
  }
  if (clock_widget_) {
    clock_widget_->CloseNow();
  }
}

void KibaWidgets::Start(aura::Window* wallpaper_container) {
  CHECK(wallpaper_container);
  CHECK(!wallpaper_container_);
  wallpaper_container_ = wallpaper_container;
  wallpaper_container_->AddObserver(this);

  // Furniture, not a window: frameless, no shadow, never activated, and
  // transparent around its rounded fill.
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.parent = wallpaper_container;
  params.name = "KibaClockWidget";
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
  params.activatable = views::Widget::InitParams::Activatable::kNo;

  clock_widget_ = std::make_unique<views::Widget>();
  clock_widget_->Init(std::move(params));
  clock_widget_->SetContentsView(std::make_unique<ClockView>());

  // KibaOS glass, as a window: the compositor rounds the layer and blurs the
  // wallpaper behind it (ui/aura/kibaos_window_effects.h), and ClockView paints
  // the matching surface color (ash/style/kibaos_theme.h).
  aura::kibaos::ApplySurfaceStyle(
      clock_widget_->GetNativeWindow(),
      aura::kibaos::SurfaceStyleForLayer(aura::kibaos::SurfaceLayer::kBase));

  PlaceClock();
  clock_widget_->ShowInactive();
}

void KibaWidgets::OnWindowBoundsChanged(aura::Window* window,
                                        const gfx::Rect&,
                                        const gfx::Rect&,
                                        ui::PropertyChangeReason) {
  if (window == wallpaper_container_) {
    PlaceClock();
  }
}

void KibaWidgets::OnWindowDestroying(aura::Window* window) {
  // The window removes its observers after OnWindowDestroying returns, so the
  // pointer only has to stop being used; removing it again would be too late.
  if (window == wallpaper_container_) {
    wallpaper_container_ = nullptr;
  }
}

void KibaWidgets::PlaceClock() {
  if (!clock_widget_ || !wallpaper_container_) {
    return;
  }
  // The wallpaper container spans the display, so its bounds are the desktop
  // rectangle: place the widget against its top-right corner.
  const gfx::Rect area = wallpaper_container_->GetBoundsInScreen();
  const gfx::Size size(kClockWidthDip, kClockHeightDip);
  clock_widget_->SetBounds(
      gfx::Rect(gfx::Point(area.right() - size.width() - kClockMarginDip,
                           area.y() + kClockMarginDip),
                size));
}

}  // namespace kibaos
