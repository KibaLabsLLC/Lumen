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
  const SkColor resolved = color().ResolveToSkColor(view->GetColorProvider());

  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(ApplyGlassSettings(resolved, settings_));
  canvas->DrawPath(
      OrganicRoundedRectPath(gfx::RectF(view->GetLocalBounds()), corners_),
      flags);
}

std::optional<gfx::RoundedCornersF>
LiquidGlassBackground::GetRoundedCornerRadii() const {
  return corners_;
}

void LiquidGlassBackground::OnViewThemeChanged(views::View* view) {
  // A logical color resolves from the color provider, so a theme change moves
  // the glass; a literal tint does not.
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
