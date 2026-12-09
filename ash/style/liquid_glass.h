// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_GLASS_H_
#define ASH_STYLE_LIQUID_GLASS_H_

#include <memory>
#include <optional>

#include "ash/style/liquid_prefs.h"
#include "ui/color/color_variant.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/background.h"

namespace gfx {
class Canvas;
}  // namespace gfx

namespace views {
class View;
}  // namespace views

namespace ash::liquid {

// The glass fill of a KibaOS surface: the layer's translucent color, painted
// inside an organic rounded rect (ash/style/liquid_corners.h), with the user's
// tint seed and glass alpha applied on top (ash/style/liquid_prefs.h).
//
// The fill carries no blur of its own. The blur belongs to the window or widget
// that hosts the surface (aura::kibaos::ApplySurfaceStyle), so a glass surface
// stays a views background and costs no offscreen layer.
class LiquidGlassBackground : public views::Background {
 public:
  LiquidGlassBackground(ui::ColorVariant color,
                        const gfx::RoundedCornersF& corners);
  LiquidGlassBackground(const LiquidGlassBackground&) = delete;
  LiquidGlassBackground& operator=(const LiquidGlassBackground&) = delete;
  ~LiquidGlassBackground() override;

  // Replaces the tint and alpha. A background takes its settings once, when it
  // is created; call this when the user pref changes.
  void set_settings(const GlassSettings& settings) { settings_ = settings; }
  const GlassSettings& settings() const { return settings_; }

  const gfx::RoundedCornersF& corners() const { return corners_; }

  // views::Background:
  void Paint(gfx::Canvas* canvas, views::View* view) const override;
  void OnViewThemeChanged(views::View* view) override;
  std::optional<gfx::RoundedCornersF> GetRoundedCornerRadii() const override;

 private:
  gfx::RoundedCornersF corners_;
  GlassSettings settings_;
};

// A glass background that follows the Liquid Shell prefs. It paints the KibaOS
// layer color of `color` unless the user set a tint seed, so a surface that
// uses this helper is under the user's control from the day it lands.
std::unique_ptr<views::Background> CreateLiquidGlassBackground(
    ui::ColorVariant color,
    const gfx::RoundedCornersF& corners);

std::unique_ptr<views::Background> CreateLiquidGlassBackground(
    ui::ColorVariant color,
    float radius);

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_GLASS_H_
