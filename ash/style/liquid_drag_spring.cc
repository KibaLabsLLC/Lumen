// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_drag_spring.h"

#include <algorithm>
#include <cmath>

namespace ash::liquid {

namespace {

double ClampTrail(double value) {
  return std::clamp(value, -DragSpring::kMaxTrail, DragSpring::kMaxTrail);
}

}  // namespace

DragSpring::DragSpring()
    : x_(LiquidPhysics::kHandleStiffness, LiquidPhysics::kHandleDampingRatio),
      y_(LiquidPhysics::kHandleStiffness, LiquidPhysics::kHandleDampingRatio) {}

void DragSpring::SetPointerDelta(double dx, double dy, double dt) {
  if (!(dt > 0.0)) {
    return;
  }

  // The window trails opposite to the motion, by the distance it would cover in
  // kTimeConstant at the speed the pointer just moved.
  x_.set_target(ClampTrail(-dx / dt * kTimeConstant));
  y_.set_target(ClampTrail(-dy / dt * kTimeConstant));
  pointer_speed_ = std::hypot(dx, dy) / dt;
  // While the pointer moves, the trail stays critical: no bounce during a
  // drag. The flick spec is only chosen on release.
  x_.SetSpec(kSettleSpring);
  y_.SetSpec(kSettleSpring);
}

void DragSpring::Release() {
  x_.set_target(0.0);
  y_.set_target(0.0);
  // A flick keeps its momentum and gets the small bounce; a slow stop settles
  // critically and stays calm. SetSpec keeps the position and velocity, so the
  // motion continues without a jump.
  if (IsFlick()) {
    x_.SetSpec(kFlickSpring);
    y_.SetSpec(kFlickSpring);
  } else {
    x_.SetSpec(kSettleSpring);
    y_.SetSpec(kSettleSpring);
  }
  pointer_speed_ = 0.0;
}

void DragSpring::SnapToRest() {
  // The target goes with the position: a snap that left the old target behind
  // would pull the window off the pointer again on the next step.
  x_.set_target(0.0);
  y_.set_target(0.0);
  x_.SnapTo(0.0);
  y_.SnapTo(0.0);
  x_.SetSpec(kSettleSpring);
  y_.SetSpec(kSettleSpring);
  pointer_speed_ = 0.0;
}

void DragSpring::Step(double dt) {
  if (!(dt > 0.0)) {
    return;
  }

  x_.Step(dt);
  y_.Step(dt);

  // A spring overshoots its target, so the trail is clamped after the step as
  // well as on the target: the window never leaves the kMaxTrail box.
  x_.ClampPosition(-kMaxTrail, kMaxTrail);
  y_.ClampPosition(-kMaxTrail, kMaxTrail);
}

bool DragSpring::IsAtRest() const {
  return x_.IsAtRest() && y_.IsAtRest();
}

}  // namespace ash::liquid
