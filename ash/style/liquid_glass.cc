// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_glass.h"

#include "ash/constants/ash_features.h"
#include "ash/style/kibaos_theme.h"
#include "ash/style/liquid_corners.h"
#include "base/feature_list.h"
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
  const bool liquid_shell =
      base::FeatureList::IsEnabled(features::kLiquidShell);
  const SkColor resolved = color().ResolveToSkColor(view->GetColorProvider());
  // Liquid Shell paints every glass sheet with the mockup's royal-blue glass.
  // Non-liquid Ash keeps the resolved logical color unchanged.
  const SkColor base = liquid_shell ? kibaos::kMockupGlass : resolved;
  const gfx::RectF bounds(view->GetLocalBounds());

  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(ApplyGlassSettings(base, settings_));
  canvas->DrawPath(OrganicRoundedRectPath(bounds, corners_), flags);

  if (liquid_shell) {
    // A light inner rim along the outer edge makes the blue sheet read as
    // glass against the landscape, matching the mockup panel and dock.
    gfx::RectF rim = bounds;
    rim.Inset(0.5f);
    cc::PaintFlags rim_flags;
    rim_flags.setAntiAlias(true);
    rim_flags.setStyle(cc::PaintFlags::kStroke_Style);
    rim_flags.setStrokeWidth(1.0f);
    rim_flags.setColor(kibaos::kMockupGlassBorder);
    canvas->DrawPath(OrganicRoundedRectPath(rim, corners_), rim_flags);
  }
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
