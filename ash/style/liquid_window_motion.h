// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_WINDOW_MOTION_H_
#define ASH_STYLE_LIQUID_WINDOW_MOTION_H_

#include <vector>

namespace ash::liquid {

// A spring sampled into frames, for a compositor animation.
//
// The compositor has no spring tween of its own, so the Liquid Shell samples the
// phase 1 step response into one value per display frame and plays the result as
// a chain of linear keyframes.
//
// The values are clamped to (0, 1]. The 0.9 damping ratio of the Liquid Shell
// overshoots its target by under 0.2% (measured: a peak of 1.0015 at 700 / 0.9,
// settling in about 0.23 s), so the clamp removes an amount nobody can see and
// keeps a window from growing or fading past its target. The curve stays
// monotonic, so a surface never steps backwards.
//
// This struct holds numbers only: no Views, Aura or compositor dependency, so it
// can be checked with a plain g++ harness.
struct SpringCurve {
  // One value per frame, starting near 0 and ending at exactly 1.
  std::vector<double> values;
  // The time from start to target, in seconds.
  double seconds = 0.0;

  bool empty() const { return values.empty(); }
};

// Samples the step response of the spring |(stiffness, damping_ratio)| in frames
// of |step| seconds, up to the point where it settles within |tolerance| of the
// target. A step that is not positive gives an empty curve.
SpringCurve SampleSpringCurve(double stiffness,
                              double damping_ratio,
                              double step,
                              double tolerance = 0.002);

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_WINDOW_MOTION_H_
