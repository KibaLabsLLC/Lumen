// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_LAYER_ANIMATION_H_
#define ASH_STYLE_LIQUID_LAYER_ANIMATION_H_

#include "ash/style/liquid_physics.h"

namespace gfx {
class Transform;
}  // namespace gfx

namespace ui {
class Layer;
}  // namespace ui

namespace ash::liquid {

// The frame step the Liquid Shell samples its springs at: one display frame at
// 60 Hz, which is the rate the compositor blends the keyframes back together.
inline constexpr double kKeyframeStepSeconds = 1.0 / 60.0;

// Options for a compositor spring animation.
struct SpringAnimationOptions {
  // Critical damping by default: no bounce. Use kFlickSpring or
  // kFlickQuickSpring after a flick or a fast drag.
  SpringSpec spec = kSettleSpring;
  // Extra progress speed (progress per second) the interrupted motion already
  // had. The default overloads read this from the running animation instead.
  double initial_velocity = 0.0;
  // Let the curve pass the end by a few percent and settle back (a bounce).
  // Off by default; use it after flicks and fast drags.
  bool allow_overshoot = false;
};

// Plays the Liquid Shell spring on `layer` from `start` to `end` as a chain of
// linear keyframes, sampled by SampleSpringCurveFrom(). The layer is put at
// `start` first, so the animation begins in the right place even if the layer
// was mid way somewhere else.
//
// The animation is interruptible: when the same layer is already running a
// Liquid Shell spring, the new animation preempts it at its live value and
// starts from where that one is now, keeping its speed (rescaled or reversed
// when the new target lies the other way), instead of jumping back to `start`.
//
// Reduced motion sets `end` at once. Returns the duration in seconds, or 0 when
// nothing was scheduled.
double ScheduleSpringTransform(ui::Layer* layer,
                               const gfx::Transform& start,
                               const gfx::Transform& end);
double ScheduleSpringTransform(ui::Layer* layer,
                               const gfx::Transform& start,
                               const gfx::Transform& end,
                               const SpringAnimationOptions& options);

// The same curve for opacity. Overshoot is clamped to [0, 1]: a fade never
// fades past its end.
double ScheduleSpringOpacity(ui::Layer* layer, float start, float end);
double ScheduleSpringOpacity(ui::Layer* layer,
                             float start,
                             float end,
                             const SpringAnimationOptions& options);

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_LAYER_ANIMATION_H_
