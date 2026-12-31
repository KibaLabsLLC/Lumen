// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_FRAME_KIBAOS_FRAME_BORDER_H_
#define ASH_FRAME_KIBAOS_FRAME_BORDER_H_

#include <memory>
#include <utility>

#include "ash/ash_export.h"
#include "ash/public/cpp/style/color_mode_observer.h"
#include "ash/style/liquid_physics.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "ui/aura/window_observer.h"
#include "ui/compositor/compositor_animation_observer.h"
#include "ui/compositor/layer_delegate.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/rounded_corners_f.h"

namespace ui {
class Compositor;
class Layer;
}

namespace views {
class Widget;
}

namespace ash {

class DarkLightModeControllerImpl;

// Draws the 1 DIP KibaOS hairline around a window.
//
// Nothing clips an app window's layer to a rounded shape in this tree: only the
// frame header paints its own top corners. So the hairline needs its own layer
// above the window content, a child layer of the window's layer stacked on top.
// It paints `liquid::CircleRoundedRectPath()` as a stroke, with the radii the
// frame view also gives the header, so the outline follows the header's circular
// corners and disappears when the window is square (maximized or fullscreen).
//
// The window corner radius is a liquid spring: when a window maximizes, snaps
// or restores, the corners flow between the square and the round shape on a
// critically damped spring (no bounce) and stop as soon as they settle. The
// frame view follows the same animated radius through the change callback.
class ASH_EXPORT KibaosFrameBorder : public ui::LayerDelegate,
                                     public aura::WindowObserver,
                                     public ColorModeObserver,
                                     public ui::CompositorAnimationObserver {
 public:
  explicit KibaosFrameBorder(views::Widget* widget);
  KibaosFrameBorder(const KibaosFrameBorder&) = delete;
  KibaosFrameBorder& operator=(const KibaosFrameBorder&) = delete;
  ~KibaosFrameBorder() override;

  // Shows or hides the outline without removing the layer. A framed window
  // hides its outline while its standard frame is disabled.
  void SetFrameEnabled(bool enabled);

  // The radius the corners are showing now, in DIP (0 when square).
  float corner_radius() const { return corner_radius_; }
  // The radius the corners are flowing to, in DIP.
  float target_corner_radius() const { return target_radius_; }

  // Points the corners at |radius|. The spring keeps its position and velocity,
  // so a change mid-motion flows from where the corners are (interruptible).
  // Reduced motion, a missing compositor, or the first call snaps to |radius|.
  void SetTargetCornerRadius(float radius);

  // Called with every new radius when the corners animate or snap, so the
  // header and the client view can follow the outline.
  void SetCornerRadiusChangedCallback(
      base::RepeatingCallback<void(float)> callback) {
    corner_radius_changed_ = std::move(callback);
  }

  // ui::LayerDelegate:
  void OnPaintLayer(const ui::PaintContext& context) override;
  void OnDeviceScaleFactorChanged(float old_device_scale_factor,
                                  float new_device_scale_factor) override {}

  // aura::WindowObserver:
  void OnWindowBoundsChanged(aura::Window* window,
                             const gfx::Rect& old_bounds,
                             const gfx::Rect& new_bounds,
                             ui::PropertyChangeReason reason) override;
  void OnWindowPropertyChanged(aura::Window* window,
                               const void* key,
                               intptr_t old) override;
  void OnWindowDestroying(aura::Window* window) override;

  // ash::ColorModeObserver:
  // The hairline is dark on light surfaces and light on dark surfaces, so the
  // outline repaints when the color mode changes.
  void OnColorModeChanged(bool dark_mode_enabled) override;

  // ui::CompositorAnimationObserver:
  void OnAnimationStep(base::TimeTicks timestamp) override;
  void OnCompositingShuttingDown(ui::Compositor* compositor) override;

 private:
  // Reads the window's radius and size, then shows, hides or repaints the
  // layer to match.
  void UpdateShape();
  // Applies `corner_radius_` to the outline geometry, shows, hides or repaints
  // the layer.
  void ApplyRadius();
  // Registers the compositor animation observer. Returns false when no
  // compositor is available, so the caller snaps instead.
  bool StartObservingCompositor();
  void StopObservingCompositor();
  void NotifyRadiusChanged();

  // The layer this paints into. A child of the window's layer, owned here.
  std::unique_ptr<ui::Layer> layer_;

  raw_ptr<views::Widget> widget_ = nullptr;
  raw_ptr<aura::Window> window_ = nullptr;

  // The outline in the layer's coordinates, half the stroke inset from the
  // window edge so the whole 1 DIP line is inside the window.
  gfx::RectF stroke_bounds_;

  // The radii of the outline. Only the top two corners are round, because the
  // frame header paints those; the client view below them is square.
  gfx::RoundedCornersF corners_;

  // False when the frame view disabled its standard frame. The layer stays in
  // the window's layer tree but paints nothing while disabled.
  bool frame_enabled_ = true;

  // The corner radius spring, its current and target radius, and the
  // compositor animation observer that runs only while the corners move.
  liquid::Spring corner_spring_{liquid::kSettleSpring};
  float corner_radius_ = 0.0f;
  float target_radius_ = 0.0f;
  bool corners_initialized_ = false;
  raw_ptr<ui::Compositor> compositor_ = nullptr;
  bool observing_compositor_ = false;
  base::TimeTicks last_frame_;

  base::RepeatingCallback<void(float)> corner_radius_changed_;

  base::ScopedObservation<aura::Window, aura::WindowObserver>
      window_observation_{this};

  raw_ptr<DarkLightModeControllerImpl> color_mode_controller_ = nullptr;
  bool observing_color_mode_ = false;
};

}  // namespace ash

#endif  // ASH_FRAME_KIBAOS_FRAME_BORDER_H_
