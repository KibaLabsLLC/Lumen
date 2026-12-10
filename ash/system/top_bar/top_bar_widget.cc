// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/top_bar/top_bar_widget.h"

#include <memory>
#include <utility>

#include "ash/focus/focus_cycler.h"
#include "ash/shelf/shelf.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/strings/grit/ash_strings.h"
#include "ash/style/ash_color_id.h"
#include "ash/style/kibaos_theme.h"
#include "ash/style/liquid_glass.h"
#include "ash/system/status_area_widget.h"
#include "ash/system/top_bar/control_center_bubble.h"
#include "ash/system/unified/unified_system_tray.h"
#include "ash/wm/work_area_insets.h"
#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/i18n/time_formatting.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "ui/aura/window.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/chromeos/styles/cros_tokens_color_mappings.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/accessible_pane_view.h"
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

// The time left in the current minute on the local clock. The label shows
// hours and minutes only, so the timer runs to the next whole minute instead
// of on a fixed interval, which would let the label lag behind the clock.
base::TimeDelta DelayToNextClockMinute(base::Time now) {
  base::Time::Exploded exploded = {};
  now.LocalExplode(&exploded);
  // The part of the current second already spent, so the update lands on the
  // minute and not up to a second after it.
  const base::TimeDelta into_second = base::Milliseconds(
      (now - base::Time::UnixEpoch()).InMilliseconds() % 1000);
  return base::Seconds(60 - exploded.second) - into_second;
}

}  // namespace

// The contents of the bar.
//
// The view is an `AccessiblePaneView` because that is what the shell focus
// cycle expects of a widget it holds: the pane takes focus as one unit, Tab
// stays inside it, and `SetPaneFocusAndFocusDefault()` puts focus on the one
// control when the cycle activates the bar. `StatusAreaWidgetDelegate` is the
// same pair of bases.
//
// The class sits at namespace scope, not inside TopBarWidget, because
// `views::WidgetDelegateView` and its `SetOwnedByWidget()` pass key take only
// the classes named in the friend lists of ui/views/widget/widget_delegate.h,
// and a nested class does not inherit the access of its enclosing class.
class TopBarView : public views::AccessiblePaneView,
                   public views::WidgetDelegate {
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

    auto clock = std::make_unique<views::Label>();
    clock_ = clock.get();
    clock_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    clock_->SetEnabledColor(cros_tokens::kCrosSysOnSurface);

    auto control_center_button = std::make_unique<views::LabelButton>(
        base::BindRepeating(&TopBarWidget::ToggleControlCenter,
                            base::Unretained(owner_)),
        l10n_util::GetStringUTF16(IDS_ASH_LIQUID_CONTROL_CENTER));
    control_center_button_ = control_center_button.get();
    control_center_button_->SetTooltipText(
        l10n_util::GetStringUTF16(IDS_ASH_LIQUID_CONTROL_CENTER));

    // BoxLayout puts its first child at the physical left and does not mirror
    // itself, so the child order is the RTL switch: the clock sits on the start
    // edge and the button on the end edge. The view between them takes the free
    // space.
    if (base::i18n::IsRTL()) {
      AddChildView(std::move(control_center_button));
      layout->SetFlexForView(AddChildView(std::make_unique<views::View>()), 1);
      AddChildView(std::move(clock));
    } else {
      AddChildView(std::move(clock));
      layout->SetFlexForView(AddChildView(std::make_unique<views::View>()), 1);
      AddChildView(std::move(control_center_button));
    }

    UpdateClock();
    ScheduleClockUpdate();
  }

  TopBarView(const TopBarView&) = delete;
  TopBarView& operator=(const TopBarView&) = delete;
  ~TopBarView() override = default;

  // views::WidgetDelegate. The view is its own contents view, and it reports
  // the widget it lives in, because both bases declare `GetWidget()`.
  views::View* GetContentsView() override { return this; }
  views::Widget* GetWidget() override { return View::GetWidget(); }
  const views::Widget* GetWidget() const override { return View::GetWidget(); }

  views::View* control_center_button() { return control_center_button_; }

  void UpdateClock() {
    clock_->SetText(base::TimeFormatTimeOfDay(base::Time::Now()));
  }

  // The label changes once a minute, so one timer per minute is enough. The
  // delay is taken from the clock again on every fire, so a time zone change, a
  // manual clock change or a resume from sleep is followed at the next tick.
  void ScheduleClockUpdate() {
    clock_timer_.Start(FROM_HERE, DelayToNextClockMinute(base::Time::Now()),
                       this, &TopBarView::OnClockTimer);
  }

  void OnClockTimer() {
    UpdateClock();
    ScheduleClockUpdate();
  }

 private:
  raw_ptr<TopBarWidget> owner_;
  raw_ptr<views::Label> clock_ = nullptr;
  raw_ptr<views::LabelButton> control_center_button_ = nullptr;
  base::OneShotTimer clock_timer_;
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
  SetContentsView(view_);

  // The bar covers the full width of the display at the top edge. It belongs to
  // the display of its root window, and every display has its own bar.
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

  // The bar takes the place of the status area in the focus cycle, so it joins
  // while it shows and leaves while it hides. A hidden widget must not be a
  // stop on the Tab route.
  SetInFocusCycle(visible);

  if (root_window_ && Shell::HasInstance()) {
    if (WorkAreaInsets* insets = WorkAreaInsets::ForWindow(root_window_)) {
      insets->SetTopBarHeight(visible ? kTopBarHeight : 0);
    }
  }
}

void TopBarWidget::OnSessionStateChanged(session_manager::SessionState) {
  UpdateForSessionState();
}

bool TopBarWidget::OnNativeWidgetActivationChanged(bool active) {
  if (!Widget::OnNativeWidgetActivationChanged(active)) {
    return false;
  }
  // The focus cycle reaches the bar by activating it, so the pane takes the
  // default focus here. Without this the bar would be active with no focused
  // view, and the user would see no focus until the next Tab.
  if (active) {
    view_->SetPaneFocusAndFocusDefault();
  }
  return true;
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

TopBarWidget::~TopBarWidget() {
  control_center_.reset();
  // The cycler drops a destroyed widget itself, but leaving it here costs one
  // call and keeps the member state honest.
  SetInFocusCycle(false);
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
  // The system tray is the shell's tray, and this button is its one entry
  // point: the status area that used to open it left the shelf in phase 5. The
  // tray still lives in that status area widget, so the bar only asks it to
  // show or close its bubble and never builds a second tray of its own.
  UnifiedSystemTray* tray = SystemTray();
  if (tray && tray->IsBubbleShown()) {
    tray->CloseBubble();
    return;
  }
  if (tray) {
    // Only one surface at a time: the panel below is the fallback, not a second
    // tray to sit next to.
    HideControlCenter();
    tray->ShowBubble();
    if (tray->IsBubbleShown()) {
      return;
    }
  }

  // The tray refuses to open in kiosk app mode, so the panel stands in rather
  // than leaving the button dead.
  if (control_center_) {
    HideControlCenter();
    return;
  }
  ShowControlCenter(view_->control_center_button());
}

UnifiedSystemTray* TopBarWidget::SystemTray() const {
  if (!root_window_ || !Shell::HasInstance()) {
    return nullptr;
  }
  Shelf* shelf = Shelf::ForWindow(root_window_);
  if (!shelf) {
    return nullptr;
  }
  StatusAreaWidget* status_area = shelf->status_area_widget();
  return status_area ? status_area->unified_system_tray() : nullptr;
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
