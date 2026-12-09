// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_window_motion.h"

#include <algorithm>
#include <cmath>

#include "ash/style/liquid_physics.h"

namespace ash::liquid {

SpringCurve SampleSpringCurve(double stiffness,
                              double damping_ratio,
                              double step,
                              double tolerance) {
  SpringCurve curve;
  if (!(step > 0.0)) {
    return curve;
  }

  const double settle = SpringSettleDuration(stiffness, damping_ratio, tolerance);
  if (!(settle > 0.0)) {
    return curve;
  }

  const int frames = std::max(1, static_cast<int>(std::ceil(settle / step)));
  curve.values.reserve(frames);
  for (int frame = 1; frame <= frames; ++frame) {
    const double t = std::min(settle, frame * step);
    // The spring overshoots by under 0.2% at a 0.9 damping ratio, so clamping to
    // the target removes nothing that can be seen and keeps the curve
    // monotonic: the surface never grows past its end and never steps back.
    curve.values.push_back(
        std::clamp(SpringResponse(t, stiffness, damping_ratio), 0.0, 1.0));
  }
  // Rounding can leave the last frame a hair short of the target; the target is
  // what the animation must end on.
  curve.values.back() = 1.0;
  curve.seconds = frames * step;
  return curve;
}

}  // namespace ash::liquid
