// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_LAYER_ANIMATION_H_
#define ASH_STYLE_LIQUID_LAYER_ANIMATION_H_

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

// Plays the Liquid Shell spring on `layer` from `start` to `end` as a chain of
// linear keyframes, sampled by SampleSpringCurve(). The layer is put at `start`
// first, so the animation begins in the right place even if the layer was mid
// way somewhere else.
//
// Reduced motion sets `end` at once. Returns the duration in seconds, or 0 when
// nothing was scheduled.
double ScheduleSpringTransform(ui::Layer* layer,
                               const gfx::Transform& start,
                               const gfx::Transform& end);

// The same curve for opacity.
double ScheduleSpringOpacity(ui::Layer* layer, float start, float end);

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_LAYER_ANIMATION_H_
