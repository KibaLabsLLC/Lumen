// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/dynamic_island/dynamic_island_widget.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

#include "ash/constants/ash_features.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/style/ash_color_id.h"
#include "ash/style/liquid_glass.h"
#include "ash/style/liquid_physics.h"
#include "ash/system/dynamic_island/dynamic_island_model.h"
#include "base/check.h"
#include "base/feature_list.h"
#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "ui/aura/window.h"
#include "ui/chromeos/styles/cros_tokens_color_mappings.h"
#include "ui/compositor/compositor.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/background.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget_delegate.h"

namespace ash {

namespace {

// The island floats inside the top bar: `kTopBarHeight` (48) is the strip it
// lives in, so the margin plus the open height stay well inside it and the
// island never covers a window below the bar.
constexpr int kIslandTopMargin = 8;
constexpr int kCompactWidth = 168;
constexpr int kCompactHeight = 24;
constexpr int kExpandedWidth = 360;
constexpr int kExpandedHeight = 32;
constexpr int kIslandPadding = 12;

// Material 3 standard spatial, the token the Liquid Shell uses for surfaces
// that settle rather than bounce.
constexpr double kIslandStiffness = liquid::LiquidPhysics::kHandleStiffness;
constexpr double kIslandDampingRatio =
    liquid::LiquidPhysics::kHandleDampingRatio;

// A whole number of DIP between two sizes, so every frame is on the pixel grid.
int Interpolate(int compact, int expanded, double progress) {
  return static_cast<int>(
      std::lround(compact + (expanded - compact) * progress));
}

}  // namespace

// The contents of the island: a glass pill with one line of text.
//
// The class sits at namespace scope, not inside DynamicIslandWidget, because
// `views::WidgetDelegateView` and its `SetOwnedByWidget()` pass key take only
// the classes named in the friend lists of ui/views/widget/widget_delegate.h,
// and a nested class does not inherit the access of its enclosing class.
class DynamicIslandView : public views::WidgetDelegateView {
 public:
  DynamicIslandView() {
    SetOwnedByWidget(OwnedByWidgetPassKey());

    views::BoxLayout* layout = SetLayoutManager(
        std::make_unique<views::BoxLayout>(
            views::BoxLayout::Orientation::kHorizontal,
            gfx::Insets::VH(0, kIslandPadding), 0));
    // The one line of text sits in the middle of the pill.
    layout->set_main_axis_alignment(
        views::BoxLayout::MainAxisAlignment::kCenter);

    // A short plain name for assistive readers, so the pill is never a
    // mystery box with no label.
    SetAccessibleName(u"Status message");

    label_ = AddChildView(std::make_unique<views::Label>());
    label_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    // kCrosSysOnSurface follows light and dark mode through the color provider,
    // so the text always matches the KibaOS panel behind it.
    label_->SetEnabledColor(cros_tokens::kCrosSysOnSurface);
    label_->SetAutoColorReadabilityEnabled(false);
    // The compact pill carries no text; the label appears as the island opens.
    label_->SetVisible(false);

    UpdateBackground();
  }

  DynamicIslandView(const DynamicIslandView&) = delete;
  DynamicIslandView& operator=(const DynamicIslandView&) = delete;
  ~DynamicIslandView() override = default;

  void SetText(const std::u16string& text) { label_->SetText(text); }

  // |open| shows or hides the text, so the pill is bare while it is compact.
  void SetOpen(bool open) {
    if (label_->GetVisible() == open) {
      return;
    }
    label_->SetVisible(open);
  }

  // views::View:
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    UpdateBackground();
  }

 private:
  void UpdateBackground() {
    // A pill: the radius is always half the height, so the caps stay round at
    // every size between compact and open. The animation resizes the view on
    // every frame, so the background is rebuilt only when the radius changes.
    const float radius = height() / 2.0f;
    if (radius == radius_) {
      return;
    }
    radius_ = radius;
    SetBackground(liquid::CreateLiquidGlassBackground(
        kColorAshKibaosDialogBackgroundColor, radius));
  }

  raw_ptr<views::Label> label_ = nullptr;
  float radius_ = -1.0f;
};

DynamicIslandWidget::DynamicIslandWidget(aura::Window* container,
                                         DynamicIslandModel* model)
    : model_(model) {
  DCHECK(container);
  DCHECK(model);
  root_window_ = container->GetRootWindow();

  views::Widget::InitParams params(
      views::Widget::InitParams::WIDGET_OWNS_NATIVE_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.name = "DynamicIslandWidget";
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.parent = container;
  view_ = new DynamicIslandView();
  params.delegate = view_;
  Init(std::move(params));
  set_focus_on_creation(false);

  model_->AddObserver(this);
  ApplyProgress();
  UpdateForSessionState();
}

DynamicIslandWidget::~DynamicIslandWidget() {
  StopAnimation();
  if (model_) {
    model_->RemoveObserver(this);
  }
}

void DynamicIslandWidget::UpdateForSessionState() {
  // The Liquid Shell already draws the dynamic island in TopBarWidget. Keep
  // this activity pill hidden so the desktop never shows two islands.
  if (base::FeatureList::IsEnabled(features::kLiquidShell)) {
    StopAnimation();
    Hide();
    progress_ = start_progress_ = target_progress_ = 0.0;
    ApplyProgress();
    return;
  }

  // No shell session yet: there is no signed-in user, so hide like the lock
  // screen instead of dereferencing a null controller.
  const bool visible =
      Shell::HasInstance() && Shell::Get()->session_controller() &&
      !Shell::Get()->session_controller()->IsUserSessionBlocked();
  if (visible) {
    ShowInactive();
    ApplyProgress();
    return;
  }

  // The login and lock screens have their own shelf status area, and the bar
  // hides there too. A hidden island keeps no frame observer and no activity.
  StopAnimation();
  Hide();
  progress_ = start_progress_ = target_progress_ = 0.0;
  // Reset() tells this widget the activity ended, which snaps it back because
  // the island is already hidden.
  model_->Reset();
  ApplyProgress();
}

void DynamicIslandWidget::OnSessionStateChanged(session_manager::SessionState) {
  UpdateForSessionState();
}

void DynamicIslandWidget::OnIslandActivityChanged() {
  if (!model_->has_activity()) {
    return;
  }
  // Never open the pill on a blank message: an empty activity just folds the
  // island back to its compact state instead of showing an empty card.
  if (model_->activity().text.empty()) {
    view_->SetText(std::u16string());
    SetExpanded(false);
    return;
  }
  view_->SetText(model_->activity().text);
  SetExpanded(true);
}

void DynamicIslandWidget::OnIslandActivityEnded() {
  SetExpanded(false);
}

void DynamicIslandWidget::SetExpanded(bool expanded) {
  const double target = expanded ? 1.0 : 0.0;
  if (std::abs(progress_ - target) < 0.001) {
    // Already there: a second activity while the island is open must not start
    // an animation that would do nothing.
    StopAnimation();
    progress_ = target;
    ApplyProgress();
    return;
  }
  start_progress_ = progress_;
  target_progress_ = target;

  if (gfx::Animation::PrefersReducedMotion() || !IsVisible()) {
    // Reduced motion, or a hidden island: the pill is where it belongs at once.
    StopAnimation();
    progress_ = target;
    ApplyProgress();
    return;
  }

  StartAnimation();
}

void DynamicIslandWidget::StartAnimation() {
  if (!observing_compositor_) {
    ui::Compositor* compositor = GetCompositor();
    if (!compositor) {
      // No compositor yet: the pill jumps rather than staying mid-way.
      progress_ = target_progress_;
      ApplyProgress();
      return;
    }
    compositor_ = compositor;
    compositor_->AddAnimationObserver(this);
    observing_compositor_ = true;
  }
  // A new activity restarts the clock, so the island always moves from where it
  // is now, with no jump.
  animation_start_ = base::TimeTicks::Now();
  ApplyProgress();
}

void DynamicIslandWidget::StopAnimation() {
  if (!observing_compositor_) {
    return;
  }
  observing_compositor_ = false;
  animation_start_ = base::TimeTicks();
  if (compositor_) {
    compositor_->RemoveAnimationObserver(this);
    compositor_ = nullptr;
  }
}

void DynamicIslandWidget::OnAnimationStep(base::TimeTicks timestamp) {
  if (animation_start_.is_null()) {
    StopAnimation();
    return;
  }

  const double settle = liquid::SpringSettleDuration(kIslandStiffness,
                                                     kIslandDampingRatio);
  const double t = (timestamp - animation_start_).InSecondsF();
  const double response =
      t >= settle
          ? 1.0
          : liquid::SpringResponse(t, kIslandStiffness, kIslandDampingRatio);
  // The response is clamped, so a slight overshoot cannot make the island wider
  // than its open size.
  const double eased = std::clamp(response, 0.0, 1.0);
  progress_ = start_progress_ + (target_progress_ - start_progress_) * eased;
  ApplyProgress();

  if (t >= settle) {
    progress_ = target_progress_;
    ApplyProgress();
    StopAnimation();
  }
}

void DynamicIslandWidget::OnCompositingShuttingDown(
    ui::Compositor* compositor) {
  // The compositor removes its observers itself; do not call back into it.
  observing_compositor_ = false;
  compositor_ = nullptr;
  animation_start_ = base::TimeTicks();
}

gfx::Rect DynamicIslandWidget::BoundsForProgress(double progress) const {
  const double p = std::clamp(progress, 0.0, 1.0);
  const int width = Interpolate(kCompactWidth, kExpandedWidth, p);
  const int height = Interpolate(kCompactHeight, kExpandedHeight, p);

  // The island is centred on the display. Centring needs no mirroring, so the
  // RTL pass has nothing to do here.
  const gfx::Rect screen = root_window_->GetBoundsInRootWindow();
  const int x = screen.x() + (screen.width() - width) / 2;
  return gfx::Rect(x, screen.y() + kIslandTopMargin, width, height);
}

void DynamicIslandWidget::ApplyProgress() {
  if (!root_window_) {
    return;
  }
  if (view_) {
    view_->SetOpen(progress_ >= 0.5);
  }
  SetBounds(BoundsForProgress(progress_));
}

}  // namespace ash
