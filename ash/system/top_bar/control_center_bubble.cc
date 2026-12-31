// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/top_bar/control_center_bubble.h"

#include <memory>
#include <utility>

#include "ash/public/cpp/shell_window_ids.h"
#include "ash/shell.h"
#include "ash/style/liquid_layer_animation.h"
#include "ash/system/top_bar/control_center_view.h"
#include "ui/aura/kibaos_window_effects.h"
#include "ui/aura/window.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace ash {

namespace {

// The mockup panel geometry in DIP.
constexpr int kPanelWidth = 444;
constexpr int kPanelHeight = 348;
constexpr int kPanelTop = 46;  // Below the 6 + 32 island, with an 8 DIP gap.
constexpr int kPanelCornerRadius = 28;

// The open motion: the panel grows up from slightly smaller and a few DIP
// higher (toward the pill) while it fades in, like liquid filling the space
// under the island. It is critically damped, so it settles without a bounce.
constexpr double kOpenScale = 0.94;
constexpr double kOpenLift = 6.0;

}  // namespace

ControlCenterBubble::ControlCenterBubble(views::View* anchor_view,
                                         Shelf* /*shelf*/,
                                         base::RepeatingClosure /*on_closed*/)
    : anchor_view_(anchor_view) {}

ControlCenterBubble::~ControlCenterBubble() {
  Close();
}

void ControlCenterBubble::Show() {
  // A closed widget can still sit in bubble_widget_ if something else closed
  // it; drop it so the panel can be shown again.
  if (bubble_widget_ && bubble_widget_->IsClosed()) {
    bubble_widget_.reset();
  }
  views::Widget* anchor_widget =
      anchor_view_ ? anchor_view_->GetWidget() : nullptr;
  aura::Window* anchor_window =
      anchor_widget ? anchor_widget->GetNativeWindow() : nullptr;
  if (bubble_widget_ || !anchor_window) {
    return;
  }

  aura::Window* root_window = anchor_window->GetRootWindow();
  if (!root_window) {
    return;
  }
  aura::Window* container =
      Shell::GetContainer(root_window, kShellWindowId_ShelfBubbleContainer);
  if (!container) {
    return;
  }

  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.name = "KibaControlCenterWidget";
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
  params.activatable = views::Widget::InitParams::Activatable::kNo;
  params.parent = container;

  bubble_widget_ = std::make_unique<views::Widget>();
  bubble_widget_->Init(std::move(params));
  bubble_widget_->SetContentsView(std::make_unique<ControlCenterView>());

  // Opaque white ChromeOS Material 3 panel: the compositor rounds it, and the
  // view paints the solid white fill and hairline outline inside it. No blur
  // and no transparency.
  aura::kibaos::SurfaceStyle style =
      aura::kibaos::SurfaceStyleForLayer(aura::kibaos::SurfaceLayer::kOverlay);
  style.corner_radius = kPanelCornerRadius;
  style.backdrop_blur_sigma = 0.0f;
  style.surface_alpha = 1.0f;
  aura::Window* bubble_window = bubble_widget_->GetNativeWindow();
  if (!bubble_window) {
    bubble_widget_.reset();
    return;
  }
  aura::kibaos::ApplySurfaceStyle(bubble_window, style);

  const gfx::Rect screen = root_window->GetBoundsInRootWindow();
  const int x = screen.x() + (screen.width() - kPanelWidth) / 2;
  const int y = screen.y() + kPanelTop;
  bubble_widget_->SetBounds(gfx::Rect(x, y, kPanelWidth, kPanelHeight));
  bubble_widget_->ShowInactive();

  // Flow the panel in on the shared spring, after it is shown so the
  // compositor plays the frames. Reduced motion is handled inside the helpers:
  // they put the panel at its final place and opacity at once.
  if (ui::Layer* layer = bubble_window->layer()) {
    liquid::SpringAnimationOptions options;
    options.spec = liquid::kQuickSpring;
    gfx::Transform small;
    small.Translate(-kPanelWidth * (kOpenScale - 1.0) / 2.0,
                    -kPanelHeight * (kOpenScale - 1.0) / 2.0 - kOpenLift);
    small.Scale(kOpenScale, kOpenScale);
    liquid::ScheduleSpringOpacity(layer, 0.0f, 1.0f, options);
    liquid::ScheduleSpringTransform(layer, small, gfx::Transform(), options);
  }
}

void ControlCenterBubble::Close() {
  if (!bubble_widget_) {
    return;
  }
  bubble_widget_->CloseNow();
  bubble_widget_.reset();
}

}  // namespace ash
