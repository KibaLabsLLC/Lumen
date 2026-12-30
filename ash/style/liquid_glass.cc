// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_glass.h"

#include "ash/style/liquid_corners.h"
#include "cc/paint/paint_flags.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/view.h"

namespace ash::liquid {

LiquidGlassBackground::LiquidGlassBackground(
    ui::ColorVariant color,
    const gfx::RoundedCornersF& corners)
    : corners_(corners) {
  set_color(color);
}

LiquidGlassBackground::~LiquidGlassBackground() = default;

void LiquidGlassBackground::Paint(gfx::Canvas* canvas,
                                  views::View* view) const {
  // Flat opaque ChromeOS Material 3 surface: a solid white sheet in the
  // default light theme, with no translucency and no rim. The class name is
  // kept because existing callers use CreateLiquidGlassBackground().
  const SkColor resolved = color().ResolveToSkColor(view->GetColorProvider());
  const gfx::RectF bounds(view->GetLocalBounds());

  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(ApplyGlassSettings(resolved, settings_));
  canvas->DrawPath(OrganicRoundedRectPath(bounds, corners_), flags);
}

std::optional<gfx::RoundedCornersF>
LiquidGlassBackground::GetRoundedCornerRadii() const {
  return corners_;
}

void LiquidGlassBackground::OnViewThemeChanged(views::View* view) {
  // A logical color resolves from the color provider, so a theme change moves
  // the surface; a literal tint does not.
  if (color().IsLogical()) {
    view->SchedulePaint();
  }
}

std::unique_ptr<views::Background> CreateLiquidGlassBackground(
    ui::ColorVariant color,
    const gfx::RoundedCornersF& corners) {
  auto background = std::make_unique<LiquidGlassBackground>(color, corners);
  background->set_settings(GetGlassSettings());
  return background;
}

std::unique_ptr<views::Background> CreateLiquidGlassBackground(
    ui::ColorVariant color,
    float radius) {
  return CreateLiquidGlassBackground(color, gfx::RoundedCornersF(radius));
}

}  // namespace ash::liquid
