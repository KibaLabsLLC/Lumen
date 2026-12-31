// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/frame/kibaos_frame_border.h"

#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/kibaos_theme.h"
#include "ash/style/liquid_corners.h"
#include "ash/wm/window_state.h"
#include "chromeos/ui/base/window_properties.h"
#include "chromeos/ui/frame/frame_utils.h"
#include "ui/aura/window.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_textured.h"
#include "ui/color/color_provider_key.h"
#include "ui/compositor/paint_recorder.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/size_f.h"
#include "ui/views/widget/widget.h"

namespace ash {

namespace {

// The KibaOS hairline. The stroke is 1 DIP and is drawn inset by half of it, so
// the whole line sits inside the window and no pixel is clipped.
constexpr float kHairlineWidth = 1.0f;

// A soft white hairline for dark windows: the light kHairline (black at 12%)
// would vanish on the dark KibaOS surface 0x1E1F22.
constexpr SkColor kDarkHairline = SkColorSetARGB(0x29, 0xFF, 0xFF, 0xFF);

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
    const ui::ColorProviderKey key = widget_->GetColorProviderKey();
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
  // so a square window gets no outline at all.
  const gfx::RoundedCornersF window_corners =
      window_state->GetWindowRoundedCorners();
  corners_ = gfx::RoundedCornersF(window_corners.upper_left(),
                                  window_corners.upper_right(), 0.0f, 0.0f);

  const gfx::Size size = widget_->GetWindowBoundsInScreen().size();
  if (size.IsEmpty() || corners_.upper_left() <= 0.0f) {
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
