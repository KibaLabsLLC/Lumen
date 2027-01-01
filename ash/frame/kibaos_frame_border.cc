// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/frame/kibaos_frame_border.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/kibaos_theme.h"
#include "ash/style/liquid_corners.h"
#include "ash/wm/window_state.h"
#include "base/functional/callback.h"
#include "chromeos/ui/base/window_properties.h"
#include "chromeos/ui/frame/frame_utils.h"
#include "ui/aura/window.h"
#include "ui/color/color_provider_key.h"
#include "ui/compositor/compositor.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_textured.h"
#include "ui/compositor/paint_recorder.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/size_f.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/widget/widget.h"

namespace ash {

namespace {

// The KibaOS hairline. The stroke is 1 DIP and is drawn inset by half of it, so
// the whole line sits inside the window and no pixel is clipped.
constexpr float kHairlineWidth = 1.0f;

// A soft white hairline for dark windows: the light kHairline (black at 12%)
// would vanish on the dark KibaOS surface 0x1E1F22.
constexpr SkColor kDarkHairline = SkColorSetARGB(0x29, 0xFF, 0xFF, 0xFF);

// Below this radius the outline is too small to see and the layer hides, so a
// square window costs nothing.
constexpr float kMinVisibleRadius = 0.05f;

// Falls back to one animation frame when the compositor gives no previous
// timestamp, and clamps a long frame so the spring stays stable.
constexpr base::TimeDelta kFallbackFrame = base::Milliseconds(16);
constexpr double kMaxFrameSeconds = 0.033;

}  // namespace

KibaosFrameBorder::KibaosFrameBorder(views::Widget* widget)
    : widget_(widget), window_(widget->GetNativeWindow()) {
  // A textured layer painted by this class, the same shape
  // `ash::AccessibilityLayer` uses for its focus ring.
  layer_ = std::make_unique<ui::LayerTextured>();
  layer_->set_delegate(this);
  layer_->SetName("KibaosFrameBorder");
  layer_->SetFillsBoundsOpaquely(false);

  UpdateShape();

  ui::Layer* window_layer = widget_->GetLayer();
  window_layer->Add(layer_.get());
  window_layer->StackAtTop(layer_.get());

  window_observation_.Observe(window_);

  if (DarkLightModeControllerImpl* controller =
          DarkLightModeControllerImpl::Get()) {
    color_mode_controller_ = controller;
    color_mode_controller_->AddObserver(this);
    observing_color_mode_ = true;
  }
}

KibaosFrameBorder::~KibaosFrameBorder() {
  StopObservingCompositor();
  if (observing_color_mode_ && color_mode_controller_ &&
      DarkLightModeControllerImpl::Get() == color_mode_controller_) {
    color_mode_controller_->RemoveObserver(this);
  }
  observing_color_mode_ = false;
}

void KibaosFrameBorder::SetFrameEnabled(bool enabled) {
  if (frame_enabled_ == enabled) {
    return;
  }
  frame_enabled_ = enabled;
  UpdateShape();
}

void KibaosFrameBorder::SetTargetCornerRadius(float radius) {
  radius = std::max(0.0f, radius);
  if (corners_initialized_ && std::abs(radius - target_radius_) < 0.01f) {
    return;
  }
  target_radius_ = radius;
  corner_spring_.set_target(radius);

  // The first reading snaps: a new window opens with its real corners, not a
  // corner bloom. Reduced motion and a missing compositor snap too.
  if (!corners_initialized_ || gfx::Animation::PrefersReducedMotion() ||
      !StartObservingCompositor()) {
    corners_initialized_ = true;
    corner_spring_.StartAt(radius, 0.0);
    StopObservingCompositor();
    corner_radius_ = radius;
    ApplyRadius();
    NotifyRadiusChanged();
    return;
  }
  corners_initialized_ = true;
  // Redraw at the current radius at once; the spring then flows to the new
  // target from where the corners are, keeping its velocity.
  ApplyRadius();
}

bool KibaosFrameBorder::StartObservingCompositor() {
  if (observing_compositor_) {
    return true;
  }
  if (!widget_) {
    return false;
  }
  ui::Compositor* compositor = widget_->GetCompositor();
  if (!compositor) {
    return false;
  }
  compositor_ = compositor;
  compositor_->AddAnimationObserver(this);
  observing_compositor_ = true;
  last_frame_ = base::TimeTicks();
  return true;
}

void KibaosFrameBorder::StopObservingCompositor() {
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

void KibaosFrameBorder::NotifyRadiusChanged() {
  if (corner_radius_changed_) {
    corner_radius_changed_.Run(corner_radius_);
  }
}

void KibaosFrameBorder::OnAnimationStep(base::TimeTicks timestamp) {
  if (!observing_compositor_) {
    return;
  }
  const base::TimeDelta delta =
      last_frame_.is_null() ? kFallbackFrame : timestamp - last_frame_;
  last_frame_ = timestamp;

  corner_spring_.Step(
      std::clamp(delta.InSecondsF(), 0.0, kMaxFrameSeconds));
  // The corners never leave [0, largest radius]: the spring cannot make the
  // window rounder than it was or buckle it past square.
  const float max_radius =
      std::max(target_radius_, static_cast<float>(kibaos::kWindowCornerRadius));
  corner_radius_ =
      std::clamp(static_cast<float>(corner_spring_.position()), 0.0f,
                 max_radius);
  ApplyRadius();
  NotifyRadiusChanged();

  if (corner_spring_.IsAtRest()) {
    corner_radius_ = target_radius_;
    corner_spring_.StartAt(target_radius_, 0.0);
    ApplyRadius();
    NotifyRadiusChanged();
    StopObservingCompositor();
  }
}

void KibaosFrameBorder::OnCompositingShuttingDown(ui::Compositor* compositor) {
  // The compositor removes its observers itself; do not call back into it.
  observing_compositor_ = false;
  compositor_ = nullptr;
  last_frame_ = base::TimeTicks();
}

void KibaosFrameBorder::OnPaintLayer(const ui::PaintContext& context) {
  if (stroke_bounds_.IsEmpty()) {
    return;
  }

  ui::PaintRecorder recorder(context, layer_->size());

  // The recorder canvas is in DIP, the same space as `stroke_bounds_`.
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(kHairlineWidth);
  SkColor hairline = kibaos::kHairline;
  if (widget_) {
    const ui::ColorProviderKey key =
        ui::NativeTheme::GetInstanceForNativeUi()->GetColorProviderKey(
            nullptr);
    if (key.color_mode == ui::ColorProviderKey::ColorMode::kDark) {
      hairline = kDarkHairline;
    }
  }
  flags.setColor(hairline);

  // A circular path, not the organic one: the frame header paints its corners
  // with `gfx::RoundedCornersF`, and the outline has to sit on that edge.
  recorder.canvas()->DrawPath(
      liquid::CircleRoundedRectPath(stroke_bounds_, corners_), flags);
}

void KibaosFrameBorder::OnWindowBoundsChanged(
    aura::Window* window,
    const gfx::Rect& old_bounds,
    const gfx::Rect& new_bounds,
    ui::PropertyChangeReason reason) {
  UpdateShape();
}

void KibaosFrameBorder::OnWindowPropertyChanged(aura::Window* window,
                                                const void* key,
                                                intptr_t old) {
  // The window loses its radius when it is maximized or fullscreen, so the
  // outline has to follow every property that can change the radius.
  if (chromeos::CanPropertyEffectWindowRoundedCorners(key) ||
      key == chromeos::kWindowStateTypeKey) {
    UpdateShape();
  }
}

void KibaosFrameBorder::OnColorModeChanged(bool /*dark_mode_enabled*/) {
  UpdateShape();
}

void KibaosFrameBorder::OnWindowDestroying(aura::Window* window) {
  StopObservingCompositor();
  window_observation_.Reset();
  if (layer_) {
    if (ui::Layer* parent = layer_->parent()) {
      parent->Remove(layer_.get());
    }
  }
  window_ = nullptr;
}

void KibaosFrameBorder::UpdateShape() {
  if (!window_ || !layer_) {
    return;
  }

  if (!frame_enabled_) {
    stroke_bounds_ = gfx::RectF();
    layer_->SetVisible(false);
    return;
  }

  WindowState* window_state = WindowState::Get(window_);
  if (!window_state) {
    layer_->SetVisible(false);
    return;
  }

  // `GetWindowRoundedCorners()` is zero for a maximized or fullscreen window,
  // so a square window gets a spring target of 0 and the outline fades to
  // nothing as the corners round off.
  const gfx::RoundedCornersF window_corners =
      window_state->GetWindowRoundedCorners();
  SetTargetCornerRadius(window_corners.upper_left());
  ApplyRadius();
}

void KibaosFrameBorder::ApplyRadius() {
  if (!window_ || !layer_ || !widget_) {
    return;
  }

  corners_ = gfx::RoundedCornersF(corner_radius_, corner_radius_, 0.0f, 0.0f);

  const gfx::Size size = widget_->GetWindowBoundsInScreen().size();
  if (!frame_enabled_ || size.IsEmpty() ||
      corners_.upper_left() <= kMinVisibleRadius) {
    stroke_bounds_ = gfx::RectF();
    layer_->SetVisible(false);
    return;
  }

  const float half_stroke = kHairlineWidth / 2.0f;
  stroke_bounds_ = gfx::RectF(
      gfx::PointF(half_stroke, half_stroke),
      gfx::SizeF(size.width() - kHairlineWidth,
                 size.height() - kHairlineWidth));

  if (layer_->bounds() != gfx::Rect(size)) {
    layer_->SetBounds(gfx::Rect(size));
  }
  layer_->SetVisible(true);
  layer_->SchedulePaint(gfx::Rect(size));

  // `views` reorders the layers it owns on some layouts, so keep the outline on
  // top of the window content.
  if (ui::Layer* parent = layer_->parent()) {
    parent->StackAtTop(layer_.get());
  }
}

}  // namespace ash
