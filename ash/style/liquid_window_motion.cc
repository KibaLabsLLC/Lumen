// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_window_motion.h"

#include <algorithm>
#include <cmath>

namespace ash::liquid {

namespace {

// Integration step for sampling a spring. Small enough that semi-implicit Euler
// is exact for the curves used here and cheap enough to run in microseconds.
constexpr double kSampleSubstep = 0.0005;
constexpr double kMaxSeconds = 10.0;

}  // namespace

SpringCurve SampleSpringCurve(const SpringSpec& spec,
                              double step,
                              double tolerance) {
  return SampleSpringCurveFrom(spec, step, tolerance, 0.0, 0.0,
                               /*allow_overshoot=*/false);
}

SpringCurve SampleSpringCurveFrom(const SpringSpec& spec,
                                  double step,
                                  double tolerance,
                                  double initial_value,
                                  double initial_velocity,
                                  bool allow_overshoot) {
  SpringCurve curve;
  if (!(step > 0.0)) {
    return curve;
  }
  const double stiffness = std::max(0.0, spec.stiffness);
  const double damping =
      2.0 * std::max(0.0, spec.damping_ratio) * std::sqrt(stiffness);
  if (!(stiffness > 0.0)) {
    return curve;
  }

  // Start from where the interrupted animation was, aiming at 1.0.
  double value = initial_value;
  double velocity = initial_velocity;
  // Bound the start so a bad velocity cannot kick the curve anywhere wild.
  velocity = std::clamp(velocity,
                        -12.0 * std::sqrt(stiffness),
                        12.0 * std::sqrt(stiffness));

  const double tol = std::max(1e-5, tolerance);
  const int max_frames = static_cast<int>(std::ceil(kMaxSeconds / step));
  curve.values.reserve(static_cast<size_t>(std::min(max_frames, 240)));

  double time = 0.0;
  double next_sample = step;
  int settled_frames = 0;
  for (int frame = 0; frame < max_frames; ++frame) {
    while (time < next_sample) {
      const double h = std::min(kSampleSubstep, next_sample - time);
      const double acceleration =
          stiffness * (1.0 - value) - damping * velocity;
      velocity += acceleration * h;
      value += velocity * h;
      time += h;
    }
    double sample = value;
    if (!allow_overshoot) {
      sample = std::clamp(sample, 0.0, 1.0);
    }
    curve.values.push_back(sample);
    next_sample = (frame + 2) * step;

    // Stop once the curve has been inside the tolerance for a short tail, so
    // the last frames are not wasted and the curve is not cut mid-swing.
    if (std::abs(1.0 - value) < tol &&
        std::abs(velocity) < tol * std::sqrt(stiffness) * 2.0) {
      if (++settled_frames >= 2) {
        break;
      }
    } else {
      settled_frames = 0;
    }
  }
  if (curve.values.empty()) {
    curve.values.push_back(1.0);
  }
  // Rounding can leave the last frame a hair short of the target; the target is
  // what the animation must end on.
  curve.values.back() = 1.0;
  curve.seconds = curve.values.size() * step;
  return curve;
}

SpringCurve SampleSpringCurve(double stiffness,
                              double damping_ratio,
                              double step,
                              double tolerance) {
  return SampleSpringCurveFrom(SpringSpec{stiffness, damping_ratio}, step,
                               tolerance, 0.0, 0.0,
                               /*allow_overshoot=*/false);
}

void SampleCurveAt(const SpringCurve& curve,
                   double start_value,
                   double end_value,
                   double elapsed,
                   double* value,
                   double* velocity) {
  if (value) {
    *value = start_value;
  }
  if (velocity) {
    *velocity = 0.0;
  }
  if (curve.values.empty() || !(curve.seconds > 0.0)) {
    if (value) {
      *value = end_value;
    }
    return;
  }
  if (!(elapsed > 0.0)) {
    return;
  }
  if (elapsed >= curve.seconds) {
    if (value) {
      *value = end_value;
    }
    return;
  }

  const double step = curve.seconds / curve.values.size();
  const double position = elapsed / step;
  const size_t index = static_cast<size_t>(position);
  const size_t next = std::min(index + 1, curve.values.size() - 1);
  const double t = position - static_cast<double>(index);
  const double fraction =
      curve.values[index] + (curve.values[next] - curve.values[index]) * t;
  const double slope = (curve.values[next] - curve.values[index]) / step;
  const double span = end_value - start_value;
  if (value) {
    *value = start_value + span * fraction;
  }
  if (velocity) {
    *velocity = span * slope;
  }
}

}  // namespace ash::liquid
