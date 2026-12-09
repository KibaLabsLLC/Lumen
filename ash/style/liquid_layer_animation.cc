// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_layer_animation.h"

#include <memory>

#include "ash/style/liquid_physics.h"
#include "ash/style/liquid_window_motion.h"
#include "base/time/time.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_animation_element.h"
#include "ui/compositor/layer_animation_sequence.h"
#include "ui/compositor/layer_animator.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/geometry/transform.h"

namespace ash::liquid {

namespace {

SpringCurve LiquidCurve() {
  return SampleSpringCurve(LiquidPhysics::kHandleStiffness,
                           LiquidPhysics::kHandleDampingRatio,
                           kKeyframeStepSeconds);
}

}  // namespace

double ScheduleSpringTransform(ui::Layer* layer,
                               const gfx::Transform& start,
                               const gfx::Transform& end) {
  if (!layer) {
    return 0.0;
  }
  ui::LayerAnimator* animator = layer->GetAnimator();
  if (!animator) {
    return 0.0;
  }

  if (gfx::Animation::PrefersReducedMotion()) {
    layer->SetTransform(end);
    return 0.0;
  }

  const SpringCurve curve = LiquidCurve();
  if (curve.empty()) {
    layer->SetTransform(end);
    return 0.0;
  }

  layer->SetTransform(start);
  auto sequence = std::make_unique<ui::LayerAnimationSequence>();
  const base::TimeDelta step = base::Seconds(kKeyframeStepSeconds);
  for (double value : curve.values) {
    std::unique_ptr<ui::LayerAnimationElement> element =
        ui::LayerAnimationElement::CreateTransformElement(
            gfx::Tween::TransformValueBetween(value, start, end), step);
    // The values are already shaped by the spring; the element only fills in the
    // frames between two samples.
    element->set_tween_type(gfx::Tween::LINEAR);
    sequence->AddElement(std::move(element));
  }
  animator->ScheduleAnimation(sequence.release());
  return curve.seconds;
}

double ScheduleSpringOpacity(ui::Layer* layer, float start, float end) {
  if (!layer) {
    return 0.0;
  }
  ui::LayerAnimator* animator = layer->GetAnimator();
  if (!animator) {
    return 0.0;
  }

  if (gfx::Animation::PrefersReducedMotion()) {
    layer->SetOpacity(end);
    return 0.0;
  }

  const SpringCurve curve = LiquidCurve();
  if (curve.empty()) {
    layer->SetOpacity(end);
    return 0.0;
  }

  layer->SetOpacity(start);
  auto sequence = std::make_unique<ui::LayerAnimationSequence>();
  const base::TimeDelta step = base::Seconds(kKeyframeStepSeconds);
  for (double value : curve.values) {
    const float opacity = static_cast<float>(
        static_cast<double>(start) + (static_cast<double>(end) - start) * value);
    std::unique_ptr<ui::LayerAnimationElement> element =
        ui::LayerAnimationElement::CreateOpacityElement(opacity, step);
    element->set_tween_type(gfx::Tween::LINEAR);
    sequence->AddElement(std::move(element));
  }
  animator->ScheduleAnimation(sequence.release());
  return curve.seconds;
}

}  // namespace ash::liquid
