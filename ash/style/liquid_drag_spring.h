// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_DRAG_SPRING_H_
#define ASH_STYLE_LIQUID_DRAG_SPRING_H_

#include "ash/style/liquid_physics.h"

namespace ash::liquid {

// The lag between the pointer and the window it drags.
//
// A window under the Liquid Shell does not snap to the pointer: it trails a
// little and catches up on the spring in liquid::Spring. The lag grows with the
// pointer speed, so a slow drag trails almost nothing and a flick leaves a soft
// wake, and it is clamped to kMaxTrail DIP so the frame always stays near the
// pointer and the drag still feels attached.
//
// The offset is in DIP with x to the right and y down, ready for a layer
// translation. This class has no Views, Aura or compositor dependency, so it can
// be stepped with a fixed time step in a test with no display.
class DragSpring {
 public:
  // The time constant of the lag, in seconds: a steady drag of |v| DIP per
  // second trails about |v| * kTimeConstant DIP. Short enough that the frame
  // stays close to the pointer, long enough to read as liquid.
  static constexpr double kTimeConstant = 0.05;

  // The farthest the window may trail behind the pointer, in DIP.
  static constexpr double kMaxTrail = 18.0;

  DragSpring();
  DragSpring(const DragSpring&) = delete;
  DragSpring& operator=(const DragSpring&) = delete;

  // Feeds the pointer movement since the last call, in DIP, and the time it
  // took, in seconds. |dt| must be positive; a non-positive |dt| is ignored.
  void SetPointerDelta(double dx, double dy, double dt);

  // The pointer stopped: the lag returns to zero on the spring.
  void Release();

  // Jumps to the rest state with no motion. This is the reduced-motion path.
  void SnapToRest();

  // Advances the spring by |dt| seconds.
  void Step(double dt);

  double x() const { return x_.position(); }
  double y() const { return y_.position(); }

  // True when the window sits under the pointer, within the rest threshold.
  bool IsAtRest() const;

 private:
  Spring x_;
  Spring y_;
};

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_DRAG_SPRING_H_
