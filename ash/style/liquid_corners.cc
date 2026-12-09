// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_corners.h"

#include <algorithm>

#include "ui/gfx/geometry/point_f.h"

namespace ash::liquid {

namespace {

SkPoint ToSkPoint(const gfx::PointF& point) {
  return SkPoint::Make(point.x(), point.y());
}

// Shrinks every radius so that two corners can never overlap.
gfx::RoundedCornersF FitToBounds(const gfx::RectF& bounds,
                                 gfx::RoundedCornersF corners) {
  const float max_radius =
      std::max(0.0f, std::min(bounds.width(), bounds.height()) / 2.0f);
  corners.Set(std::min(corners.upper_left(), max_radius),
              std::min(corners.upper_right(), max_radius),
              std::min(corners.lower_right(), max_radius),
              std::min(corners.lower_left(), max_radius));
  return corners;
}

}  // namespace

SkPath OrganicRoundedRectPath(const gfx::RectF& bounds,
                              const gfx::RoundedCornersF& corners) {
  SkPath path;
  if (bounds.IsEmpty()) {
    return path;
  }

  const gfx::RoundedCornersF radii = FitToBounds(bounds, corners);
  const float left = bounds.x();
  const float top = bounds.y();
  const float right = bounds.right();
  const float bottom = bounds.bottom();

  // Draws one corner: the line into `start`, the arc to `end`, and then the
  // line out of it on the next call.
  auto corner_to = [&path](const gfx::PointF& corner, const gfx::PointF& start,
                           const gfx::PointF& end) {
    path.lineTo(ToSkPoint(start));
    // The controls sit near the corner point, so the arc bulges outwards
    // instead of meeting the edges at a tangent like a circle does.
    const gfx::PointF control1(
        corner.x() + (start.x() - corner.x()) * kCornerControlFromCorner,
        corner.y() + (start.y() - corner.y()) * kCornerControlFromCorner);
    const gfx::PointF control2(
        corner.x() + (end.x() - corner.x()) * kCornerControlFromCorner,
        corner.y() + (end.y() - corner.y()) * kCornerControlFromCorner);
    path.cubicTo(ToSkPoint(control1), ToSkPoint(control2), ToSkPoint(end));
  };

  path.moveTo(ToSkPoint(
      gfx::PointF(left + radii.upper_left(), top)));
  corner_to(gfx::PointF(right, top),
            gfx::PointF(right - radii.upper_right(), top),
            gfx::PointF(right, top + radii.upper_right()));
  corner_to(gfx::PointF(right, bottom),
            gfx::PointF(right, bottom - radii.lower_right()),
            gfx::PointF(right - radii.lower_right(), bottom));
  corner_to(gfx::PointF(left, bottom),
            gfx::PointF(left + radii.lower_left(), bottom),
            gfx::PointF(left, bottom - radii.lower_left()));
  corner_to(gfx::PointF(left, top),
            gfx::PointF(left, top + radii.upper_left()),
            gfx::PointF(left + radii.upper_left(), top));
  path.close();
  return path;
}

SkPath OrganicRoundedRectPath(const gfx::RectF& bounds, float radius) {
  return OrganicRoundedRectPath(bounds, gfx::RoundedCornersF(radius));
}

gfx::RoundedCornersF ConcentricCorners(float outer_radius, float inset) {
  return gfx::RoundedCornersF(
      std::max(0.0f, outer_radius - std::max(0.0f, inset)));
}

}  // namespace ash::liquid
