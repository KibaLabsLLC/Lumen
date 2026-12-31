// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_WINDOW_MOTION_H_
#define ASH_STYLE_LIQUID_WINDOW_MOTION_H_

#include <vector>

#include "ash/style/liquid_physics.h"

namespace ash::liquid {

// A spring sampled into frames, for a compositor animation.
//
// The compositor has no spring tween of its own, so the Liquid Shell samples a
// spring into one value per display frame and plays the result as a chain of
// linear keyframes.
//
// Samples are shaped by the spring itself. By default the curve is monotonic
// and ends at exactly 1.0 (no bounce). When overshoot is allowed (the flick
// presets after a drag or a flick), values may pass 1.0 by a few percent, so
// the motion reads as fluid and then settles.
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

// Samples the spring |spec| into frames of |step| seconds, starting at value 0
// with zero velocity. Overshoot beyond 1.0 is removed (clamped to [0, 1]) so
// the surface never grows past its end or steps back. A step that is not
// positive gives an empty curve.
SpringCurve SampleSpringCurve(const SpringSpec& spec,
                              double step,
                              double tolerance = 0.002);

// The interruptible form: starts at |initial_value| (the progress the old
// animation had reached) moving at |initial_velocity| (progress per second)
// and ends at 1.0. When |allow_overshoot| is false the curve is clamped to
// [0, 1]; when true it may pass 1.0 and settle back, which is the small bounce
// used after flicks and fast drags.
SpringCurve SampleSpringCurveFrom(const SpringSpec& spec,
                                  double step,
                                  double tolerance,
                                  double initial_value,
                                  double initial_velocity,
                                  bool allow_overshoot);

// The compatibility overload: a critically shaped spring from 0 to 1, no
// overshoot.
SpringCurve SampleSpringCurve(double stiffness,
                              double damping_ratio,
                              double step,
                              double tolerance = 0.002);

// Where the old animation had reached: the progress value and its speed in
// progress per second, read at |elapsed| seconds into |curve| that runs from
// |start_value| to |end_value|. Used to make a new animation continue an old
// one without a jump, keeping its momentum.
void SampleCurveAt(const SpringCurve& curve,
                   double start_value,
                   double end_value,
                   double elapsed,
                   double* value,
                   double* velocity);

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_WINDOW_MOTION_H_
