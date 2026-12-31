// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_layer_animation.h"

#include <algorithm>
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
  bool transform = true;
};

// The registry is tiny (one entry per animating layer and property) and pruned
// on every schedule. Transform and opacity are tracked separately, so
// scheduling both on one layer does not lose either one's live progress. It
// holds numbers only, never a pointer that is dereferenced, so a destroyed
// layer leaves nothing to go stale.
using RunningKey = std::pair<ui::Layer*, bool>;  // layer, is transform

RunningKey KeyFor(ui::Layer* layer, bool transform) {
  return RunningKey(layer, transform);
}

std::map<RunningKey, RunningAnimation>& Running() {
  static base::NoDestructor<std::map<RunningKey, RunningAnimation>> running;
  return *running;
}

void PruneRunning() {
  std::map<RunningKey, RunningAnimation>& running = Running();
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

// Reads the progress (0 .. 1, or beyond when bouncing) and its speed in
// progress per second of the animation registered for `layer`. Returns false
// when no animation is running on it.
bool CurrentProgress(ui::Layer* layer,
                     bool transform,
                     double* progress,
                     double* progress_velocity) {
  std::map<RunningKey, RunningAnimation>& running = Running();
  const auto it = running.find(KeyFor(layer, transform));
  if (it == running.end() || it->second.curve.empty()) {
    return false;
  }
  const RunningAnimation& entry = it->second;
  const double elapsed =
      (base::TimeTicks::Now() - entry.start_time).InSecondsF();
  if (elapsed >= entry.curve.seconds || elapsed < 0.0) {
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

SpringAnimationOptions InterruptibleTransform(
    ui::Layer* layer,
    gfx::Transform* start,
    const SpringAnimationOptions& in) {
  SpringAnimationOptions options = in;
  double progress = 0.0;
  double velocity = 0.0;
  if (!CurrentProgress(layer, /*transform=*/true, &progress, &velocity)) {
    return options;
  }
  const auto it = Running().find(KeyFor(layer, /*transform=*/true));
  if (it == Running().end()) {
    return options;
  }
  // Continue from the transform the layer is showing now, carrying the old
  // animation's speed into the new spring.
  *start = gfx::Tween::TransformValueBetween(
      progress, it->second.from_transform, it->second.to_transform);
  options.initial_velocity = velocity;
  return options;
}

float Lerp(float from, float to, double fraction) {
  return static_cast<float>(static_cast<double>(from) +
                            (static_cast<double>(to) - from) * fraction);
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
    Running().erase(KeyFor(layer, /*transform=*/true));
    layer->SetTransform(end);
    return 0.0;
  }

  PruneRunning();

  gfx::Transform live_start = start;
  const SpringAnimationOptions live =
      InterruptibleTransform(layer, &live_start, options);

  const SpringCurve curve =
      SampleSpringCurveFrom(live.spec, kKeyframeStepSeconds, 0.002, 0.0,
                            live.initial_velocity,
                            /*allow_overshoot=*/live.allow_overshoot);
  if (curve.empty()) {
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
  animator->ScheduleAnimation(sequence.release());

  RunningAnimation& entry = Running()[KeyFor(layer, /*transform=*/true)];
  entry.curve = curve;
  entry.start_time = base::TimeTicks::Now();
  entry.from_transform = live_start;
  entry.to_transform = end;
  entry.transform = true;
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
    Running().erase(KeyFor(layer, /*transform=*/false));
    layer->SetOpacity(end);
    return 0.0;
  }

  PruneRunning();

  SpringAnimationOptions live = options;
  float live_start = start;
  double progress = 0.0;
  double velocity = 0.0;
  if (CurrentProgress(layer, /*transform=*/false, &progress, &velocity)) {
    const auto it = Running().find(KeyFor(layer, /*transform=*/false));
    if (it != Running().end()) {
      live_start = Lerp(it->second.from_opacity, it->second.to_opacity,
                        progress);
      live.initial_velocity = velocity;
    }
  }

  const SpringCurve curve =
      SampleSpringCurveFrom(live.spec, kKeyframeStepSeconds, 0.002, 0.0,
                            live.initial_velocity,
                            /*allow_overshoot=*/live.allow_overshoot);
  if (curve.empty()) {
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
  animator->ScheduleAnimation(sequence.release());

  RunningAnimation& entry = Running()[KeyFor(layer, /*transform=*/false)];
  entry.curve = curve;
  entry.start_time = base::TimeTicks::Now();
  entry.from_opacity = live_start;
  entry.to_opacity = end;
  entry.transform = false;
  return curve.seconds;
}

}  // namespace ash::liquid
