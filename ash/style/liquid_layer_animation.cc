// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_layer_animation.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <utility>

#include "ash/style/liquid_window_motion.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_animation_element.h"
#include "ui/compositor/layer_animation_sequence.h"
#include "ui/compositor/layer_animator.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/gfx/geometry/vector2d_f.h"

namespace ash::liquid {

namespace {

// What a running Liquid Shell animation on a layer was doing, so a new one can
// continue from it with its speed.
struct RunningAnimation {
  SpringCurve curve;
  base::TimeTicks start_time;
  gfx::Transform from_transform;
  gfx::Transform to_transform;
  float from_opacity = 0.0f;
  float to_opacity = 0.0f;
};

// The runtime registry is tiny (one entry per animating layer and property) and
// pruned on every schedule. Transform and opacity live in separate maps, each
// keyed by the layer pointer with std::less, so scheduling both on one layer
// does not lose either one's live progress and unrelated pointers never get
// compared with <. It holds numbers only, never a pointer that is dereferenced,
// so a destroyed layer leaves nothing to go stale.
using RunningMap = std::map<ui::Layer*, RunningAnimation>;

RunningMap& TransformRunning() {
  static base::NoDestructor<RunningMap> running;
  return *running;
}

RunningMap& OpacityRunning() {
  static base::NoDestructor<RunningMap> running;
  return *running;
}

RunningMap& MapFor(bool transform) {
  return transform ? TransformRunning() : OpacityRunning();
}

void PruneMap(RunningMap& running) {
  const base::TimeTicks now = base::TimeTicks::Now();
  for (auto it = running.begin(); it != running.end();) {
    if (now - it->second.start_time >=
        base::Seconds(it->second.curve.seconds) + base::Seconds(1)) {
      it = running.erase(it);
    } else {
      ++it;
    }
  }
  // Hard cap: never let the map grow without bound if layers are created and
  // destroyed quickly.
  while (running.size() > 64) {
    running.erase(running.begin());
  }
}

void PruneRunning() {
  PruneMap(TransformRunning());
  PruneMap(OpacityRunning());
}

// Reads the progress (0 .. 1, or beyond when bouncing) and its speed in
// progress per second of the animation registered for `layer`. Returns false
// when no Liquid Shell animation is actually running on that property, which
// also covers a registry entry whose layer animation was ended or aborted by
// something else in the meantime.
bool CurrentProgress(ui::Layer* layer,
                     ui::LayerAnimator* animator,
                     bool transform,
                     double* progress,
                     double* progress_velocity) {
  RunningMap& running = MapFor(transform);
  const auto it = running.find(layer);
  if (it == running.end() || it->second.curve.empty()) {
    return false;
  }
  const auto property = transform ? ui::LayerAnimationElement::TRANSFORM
                                  : ui::LayerAnimationElement::OPACITY;
  if (!animator || !animator->IsAnimatingOnePropertyOf(property)) {
    running.erase(it);
    return false;
  }
  const RunningAnimation& entry = it->second;
  const double elapsed =
      (base::TimeTicks::Now() - entry.start_time).InSecondsF();
  if (elapsed >= entry.curve.seconds || elapsed < 0.0) {
    running.erase(it);
    return false;
  }
  const double step = entry.curve.seconds / entry.curve.values.size();
  const double position = elapsed / step;
  const size_t index = std::min(static_cast<size_t>(position),
                                entry.curve.values.size() - 1);
  const size_t next =
      std::min(index + 1, entry.curve.values.size() - 1);
  const double t = position - static_cast<double>(index);
  if (progress) {
    *progress = entry.curve.values[index] +
                (entry.curve.values[next] - entry.curve.values[index]) * t;
  }
  if (progress_velocity) {
    *progress_velocity =
        (entry.curve.values[next] - entry.curve.values[index]) / step;
  }
  return true;
}

// The progress speed (progress per second of the NEW curve) that matches the
// old curve's progress speed when the new target lies on the other side or at
// a different distance. Without this a reversal would push the layer the wrong
// way first.
double ConvertProgressVelocity(double old_velocity,
                               double old_span,
                               double new_span) {
  if (std::abs(new_span) < 1e-6) {
    return 0.0;
  }
  return old_velocity * old_span / new_span;
}

// Same idea for a transform: project the old motion (in DIP per second, taken
// from its translation over the curve) on the new travel. Scale-only moves
// carry no translation and simply start without extra speed.
double ConvertTransformVelocity(double old_velocity,
                                const RunningAnimation& old_entry,
                                const gfx::Transform& new_start,
                                const gfx::Transform& new_end,
                                double progress) {
  const double dx = new_end.To2dTranslation().x() -
                    new_start.To2dTranslation().x();
  const double dy = new_end.To2dTranslation().y() -
                    new_start.To2dTranslation().y();
  const double span_sq = dx * dx + dy * dy;
  if (span_sq < 1e-6) {
    return 0.0;
  }
  constexpr double kProbe = 0.02;
  const gfx::Transform before = gfx::Tween::TransformValueBetween(
      progress - kProbe, old_entry.from_transform, old_entry.to_transform);
  const gfx::Transform after = gfx::Tween::TransformValueBetween(
      progress + kProbe, old_entry.from_transform, old_entry.to_transform);
  const double vx =
      (after.To2dTranslation().x() - before.To2dTranslation().x()) *
      (old_velocity / (2.0 * kProbe));
  const double vy =
      (after.To2dTranslation().y() - before.To2dTranslation().y()) *
      (old_velocity / (2.0 * kProbe));
  return (vx * dx + vy * dy) / span_sq;
}

float Lerp(float from, float to, double fraction) {
  return static_cast<float>(static_cast<double>(from) +
                            (static_cast<double>(to) - from) * fraction);
}

// Starts `sequence` on `animator`, aborting any running animation on the same
// property at its current value instead of queueing behind it
// (ScheduleAnimation) or jumping it to its end (the default preemption
// strategy). The previous preemption strategy is restored afterwards.
void StartInterrupting(ui::LayerAnimator* animator,
                       ui::LayerAnimationSequence* sequence) {
  const ui::LayerAnimator::PreemptionStrategy previous =
      animator->preemption_strategy();
  animator->set_preemption_strategy(
      ui::LayerAnimator::IMMEDIATELY_ANIMATE_TO_NEW_TARGET);
  animator->StartAnimation(sequence);
  animator->set_preemption_strategy(previous);
}

}  // namespace

double ScheduleSpringTransform(ui::Layer* layer,
                               const gfx::Transform& start,
                               const gfx::Transform& end) {
  return ScheduleSpringTransform(layer, start, end, SpringAnimationOptions());
}

double ScheduleSpringTransform(ui::Layer* layer,
                               const gfx::Transform& start,
                               const gfx::Transform& end,
                               const SpringAnimationOptions& options) {
  if (!layer) {
    return 0.0;
  }
  ui::LayerAnimator* animator = layer->GetAnimator();
  if (!animator) {
    return 0.0;
  }

  if (gfx::Animation::PrefersReducedMotion()) {
    TransformRunning().erase(layer);
    layer->SetTransform(end);
    return 0.0;
  }

  PruneRunning();

  gfx::Transform live_start = start;
  SpringAnimationOptions live = options;
  double progress = 0.0;
  double velocity = 0.0;
  if (CurrentProgress(layer, animator, /*transform=*/true, &progress,
                      &velocity)) {
    const auto it = TransformRunning().find(layer);
    if (it != TransformRunning().end()) {
      const RunningAnimation& entry = it->second;
      live_start = gfx::Tween::TransformValueBetween(progress,
                                                     entry.from_transform,
                                                     entry.to_transform);
      live.initial_velocity = ConvertTransformVelocity(
          velocity, entry, live_start, end, progress);
    }
  }

  const SpringCurve curve =
      SampleSpringCurveFrom(live.spec, kKeyframeStepSeconds, 0.002, 0.0,
                            live.initial_velocity,
                            /*allow_overshoot=*/live.allow_overshoot);
  if (curve.empty()) {
    TransformRunning().erase(layer);
    layer->SetTransform(end);
    return 0.0;
  }

  layer->SetTransform(live_start);
  auto sequence = std::make_unique<ui::LayerAnimationSequence>();
  const base::TimeDelta step = base::Seconds(kKeyframeStepSeconds);
  for (double value : curve.values) {
    const double fraction =
        live.allow_overshoot ? value : std::clamp(value, 0.0, 1.0);
    std::unique_ptr<ui::LayerAnimationElement> element =
        ui::LayerAnimationElement::CreateTransformElement(
            gfx::Tween::TransformValueBetween(fraction, live_start, end), step);
    // The values are already shaped by the spring; the element only fills in
    // the frames between two samples.
    element->set_tween_type(gfx::Tween::LINEAR);
    sequence->AddElement(std::move(element));
  }
  StartInterrupting(animator, sequence.release());

  RunningAnimation& entry = TransformRunning()[layer];
  entry.curve = curve;
  entry.start_time = base::TimeTicks::Now();
  entry.from_transform = live_start;
  entry.to_transform = end;
  return curve.seconds;
}

double ScheduleSpringOpacity(ui::Layer* layer, float start, float end) {
  return ScheduleSpringOpacity(layer, start, end, SpringAnimationOptions());
}

double ScheduleSpringOpacity(ui::Layer* layer,
                             float start,
                             float end,
                             const SpringAnimationOptions& options) {
  if (!layer) {
    return 0.0;
  }
  ui::LayerAnimator* animator = layer->GetAnimator();
  if (!animator) {
    return 0.0;
  }

  if (gfx::Animation::PrefersReducedMotion()) {
    OpacityRunning().erase(layer);
    layer->SetOpacity(end);
    return 0.0;
  }

  PruneRunning();

  SpringAnimationOptions live = options;
  float live_start = start;
  double progress = 0.0;
  double velocity = 0.0;
  if (CurrentProgress(layer, animator, /*transform=*/false, &progress,
                      &velocity)) {
    const auto it = OpacityRunning().find(layer);
    if (it != OpacityRunning().end()) {
      const RunningAnimation& entry = it->second;
      live_start = Lerp(entry.from_opacity, entry.to_opacity, progress);
      live.initial_velocity =
          ConvertProgressVelocity(velocity, entry.to_opacity - entry.from_opacity,
                                  static_cast<double>(end) - live_start);
    }
  }

  const SpringCurve curve =
      SampleSpringCurveFrom(live.spec, kKeyframeStepSeconds, 0.002, 0.0,
                            live.initial_velocity,
                            /*allow_overshoot=*/live.allow_overshoot);
  if (curve.empty()) {
    OpacityRunning().erase(layer);
    layer->SetOpacity(end);
    return 0.0;
  }

  layer->SetOpacity(live_start);
  auto sequence = std::make_unique<ui::LayerAnimationSequence>();
  const base::TimeDelta step = base::Seconds(kKeyframeStepSeconds);
  for (double value : curve.values) {
    // A fade never leaves the [0, 1] opacity range.
    const double fraction = std::clamp(value, 0.0, 1.0);
    const float opacity = Lerp(live_start, end, fraction);
    std::unique_ptr<ui::LayerAnimationElement> element =
        ui::LayerAnimationElement::CreateOpacityElement(opacity, step);
    element->set_tween_type(gfx::Tween::LINEAR);
    sequence->AddElement(std::move(element));
  }
  StartInterrupting(animator, sequence.release());

  RunningAnimation& entry = OpacityRunning()[layer];
  entry.curve = curve;
  entry.start_time = base::TimeTicks::Now();
  entry.from_opacity = live_start;
  entry.to_opacity = end;
  return curve.seconds;
}

}  // namespace ash::liquid
