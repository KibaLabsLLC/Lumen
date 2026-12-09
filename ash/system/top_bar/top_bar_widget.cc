// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/top_bar/top_bar_widget.h"

#include <memory>
#include <utility>

#include "ash/shelf/shelf.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/strings/grit/ash_strings.h"
#include "ash/style/ash_color_id.h"
#include "ash/style/kibaos_theme.h"
#include "ash/style/liquid_glass.h"
#include "ash/system/top_bar/control_center_bubble.h"
#include "ash/wm/work_area_insets.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "ui/aura/window.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/chromeos/styles/cros_tokens_color_mappings.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget_delegate.h"

namespace ash {

namespace {

// The inner spacing of the bar, in DIP. It is the KibaOS card padding, so the
// clock and the button line up with the content of a card.
constexpr int kBarPadding = 16;

// The clock is updated this often. A minute is the smallest change the label
// shows, so the timer can be slow and cheap.
constexpr base::TimeDelta kClockUpdateInterval = base::Seconds(30);

}  // namespace

// The contents of the bar.
class TopBarWidget::TopBarView : public views::WidgetDelegateView {
 public:
  explicit TopBarView(TopBarWidget* owner) : owner_(owner) {
    SetOwnedByWidget(OwnedByWidgetPassKey());

    // The bar meets the top edge of the screen, so only its lower corners
    // round: the card radius, squared off where it touches the edge.
    SetBackground(liquid::CreateLiquidGlassBackground(
        kColorAshKibaosDialogBackgroundColor,
        gfx::RoundedCornersF(0.0f, 0.0f, kibaos::kCardCornerRadius,
                             kibaos::kCardCornerRadius)));

    views::BoxLayout* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal,
        gfx::Insets::VH(0, kBarPadding), 8));

    clock_ = AddChildView(std::make_unique<views::Label>());
    clock_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    clock_->SetEnabledColor(cros_tokens::kCrosSysOnSurface);

    // The free space between the clock and the button.
    views::View* spacer = AddChildView(std::make_unique<views::View>());
    layout->SetFlexForView(spacer, 1);

    control_center_button_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&TopBarWidget::ToggleControlCenter,
                            base::Unretained(owner_)),
        l10n_util::GetStringUTF16(IDS_ASH_LIQUID_CONTROL_CENTER)));
    control_center_button_->SetTooltipText(
        l10n_util::GetStringUTF16(IDS_ASH_LIQUID_CONTROL_CENTER));

    UpdateClock();
    clock_timer_.Start(FROM_HERE, kClockUpdateInterval, this,
                       &TopBarView::UpdateClock);
  }

  TopBarView(const TopBarView&) = delete;
  TopBarView& operator=(const TopBarView&) = delete;
  ~TopBarView() override = default;

  views::View* control_center_button() { return control_center_button_; }

  void UpdateClock() {
    clock_->SetText(base::TimeFormatTimeOfDay(base::Time::Now()));
  }

 private:
  raw_ptr<TopBarWidget> owner_;
  raw_ptr<views::Label> clock_ = nullptr;
  raw_ptr<views::LabelButton> control_center_button_ = nullptr;
  base::RepeatingTimer clock_timer_;
};

TopBarWidget::TopBarWidget(aura::Window* container) {
  DCHECK(container);
  root_window_ = container->GetRootWindow();

  views::Widget::InitParams params(
      views::Widget::InitParams::WIDGET_OWNS_NATIVE_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.name = "TopBarWidget";
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.parent = container;
  view_ = new TopBarView(this);
  params.delegate = view_;
  Init(std::move(params));
  set_focus_on_creation(false);

  // The bar covers the full width of the display at the top edge. The bar is on
  // the primary display only until the multi-display phase, and that display is
  // the one its root window belongs to.
  gfx::Rect bounds(root_window_->GetBoundsInRootWindow().size());
  bounds.set_height(kTopBarHeight);
  SetBounds(bounds);

  // The shelf is created before the first session state arrives, so the bar
  // takes its visibility from the controller now and then follows it.
  UpdateForSessionState();
}

void TopBarWidget::UpdateForSessionState() {
  const bool visible =
      !Shell::Get()->session_controller()->IsUserSessionBlocked();

  if (visible) {
    ShowInactive();
  } else {
    // A hidden bar also drops its work-area inset, so the login and lock
    // screens get the full display back.
    Hide();
    control_center_.reset();
  }

  if (root_window_ && Shell::HasInstance()) {
    if (WorkAreaInsets* insets = WorkAreaInsets::ForWindow(root_window_)) {
      insets->SetTopBarHeight(visible ? kTopBarHeight : 0);
    }
  }
}

void TopBarWidget::OnSessionStateChanged(session_manager::SessionState) {
  UpdateForSessionState();
}

TopBarWidget::~TopBarWidget() {
  control_center_.reset();
  // The bar is gone, so its inset must go with it. The shell check covers the
  // teardown path: RootWindowController::ForWindow() needs a live shell, and the
  // work area object belongs to the root window controller.
  if (root_window_ && Shell::HasInstance()) {
    if (WorkAreaInsets* insets = WorkAreaInsets::ForWindow(root_window_)) {
      insets->SetTopBarHeight(0);
    }
  }
}

void TopBarWidget::ToggleControlCenter() {
  if (control_center_) {
    HideControlCenter();
    return;
  }
  ShowControlCenter(view_->control_center_button());
}

void TopBarWidget::ShowControlCenter(views::View* anchor) {
  Shelf* shelf = Shelf::ForWindow(GetNativeWindow());
  if (!shelf) {
    return;
  }
  control_center_ = std::make_unique<ControlCenterBubble>(
      anchor, shelf,
      base::BindRepeating(&TopBarWidget::HideControlCenter,
                          base::Unretained(this)));
  control_center_->Show();
}

void TopBarWidget::HideControlCenter() {
  control_center_.reset();
}

}  // namespace ash
