// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_FRAME_KIBAOS_FRAME_BORDER_H_
#define ASH_FRAME_KIBAOS_FRAME_BORDER_H_

#include <memory>

#include "ash/ash_export.h"
#include "ash/public/cpp/style/color_mode_observer.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "ui/aura/window_observer.h"
#include "ui/compositor/layer_delegate.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/rounded_corners_f.h"

namespace ui {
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
class ASH_EXPORT KibaosFrameBorder : public ui::LayerDelegate,
                                     public aura::WindowObserver,
                                     public ColorModeObserver {
 public:
  explicit KibaosFrameBorder(views::Widget* widget);
  KibaosFrameBorder(const KibaosFrameBorder&) = delete;
  KibaosFrameBorder& operator=(const KibaosFrameBorder&) = delete;
  ~KibaosFrameBorder() override;

  // Shows or hides the outline without removing the layer. A framed window
  // hides its outline while its standard frame is disabled.
  void SetFrameEnabled(bool enabled);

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

 private:
  // Reads the window's radius and size, then shows, hides or repaints the
  // layer to match.
  void UpdateShape();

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

  base::ScopedObservation<aura::Window, aura::WindowObserver>
      window_observation_{this};

  raw_ptr<DarkLightModeControllerImpl> color_mode_controller_ = nullptr;
  bool observing_color_mode_ = false;
};

}  // namespace ash

#endif  // ASH_FRAME_KIBAOS_FRAME_BORDER_H_
