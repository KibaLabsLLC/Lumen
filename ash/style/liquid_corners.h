// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_CORNERS_H_
#define ASH_STYLE_LIQUID_CORNERS_H_

#include "third_party/skia/include/core/SkPath.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/rounded_corners_f.h"

namespace ash::liquid {

// How far each Bézier control point sits from the corner point, as a fraction
// of that corner's radius. A quarter circle needs 0.4477; pulling the controls
// in to 0.25 makes a corner that is fuller than a circle and has no visible
// corner point. That is the "organic" round of the Liquid Shell design.
//
// The radius of a corner always comes from the KibaOS scale in
// ash/style/kibaos_theme.h, so this constant changes the shape of a corner,
// never its size.
inline constexpr float kCornerControlFromCorner = 0.25f;

// The control distance that makes a cubic match a quarter circle. A surface
// that has to line up with a stock `gfx::RoundedCornersF` clip uses this, not
// the organic round.
inline constexpr float kCornerControlFromCircle = 0.4477152f;

// Returns the path of `bounds` with the four corners of `corners` drawn as
// organic rounds. Each radius shrinks to fit when two corners would overlap, so
// any radius can be passed for any size.
SkPath OrganicRoundedRectPath(const gfx::RectF& bounds,
                              const gfx::RoundedCornersF& corners);

// The same, with one radius for all four corners.
SkPath OrganicRoundedRectPath(const gfx::RectF& bounds, float radius);

// The same rectangle with plain circular corners. Use this for a shape that
// must match a surface rounded by `gfx::RoundedCornersF`, such as a window
// header, so an outline drawn on top of it cannot drift off the edge.
SkPath CircleRoundedRectPath(const gfx::RectF& bounds,
                             const gfx::RoundedCornersF& corners);

// The corner radii of a glass sheet that sits `inset` DIP inside a sheet of
// `outer_radius`: the two corners then curve around the same centre, which is
// what makes nested glass look like one stack. Returns a zero radius when the
// inset is at least the outer radius.
gfx::RoundedCornersF ConcentricCorners(float outer_radius, float inset);

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_CORNERS_H_
