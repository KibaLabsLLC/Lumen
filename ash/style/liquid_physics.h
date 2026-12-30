// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_PHYSICS_H_
#define ASH_STYLE_LIQUID_PHYSICS_H_

#include <array>
#include <cstddef>

namespace ash::liquid {

// A mass-1 damped spring in the Material 3 token form: stiffness and damping
// ratio instead of stiffness and mass. The damping coefficient is derived as
// 2 * damping_ratio * sqrt(stiffness).
//
// Motion tokens (stiffness, damping ratio), from the Material 3 spec:
//   standard spatial     700, 0.9   1400, 0.9 (fast)   300, 0.9 (slow)
//   expressive spatial   380, 0.8    800, 0.6 (fast)   200, 0.8 (slow)
//   effects             1600, 1.0   3800, 1.0 (fast)   800, 1.0 (slow)
class Spring {
 public:
  // |damping_ratio| 1.0 is critical damping: the spring never overshoots.
  Spring(double stiffness, double damping_ratio);

  Spring(const Spring&) = delete;
  Spring& operator=(const Spring&) = delete;

  void set_target(double target) { target_ = target; }
  double target() const { return target_; }

  // Jumps to |position| with no velocity. This is the reduced-motion path.
  void SnapTo(double position);
  // Keeps the position inside [min_value, max_value] and drops the velocity
  // when it hits an end, so the spring cannot overshoot the end stop.
  void ClampPosition(double min_value, double max_value);

  // Advances one semi-implicit Euler step of |dt| seconds.
  void Step(double dt);

  double position() const { return position_; }
  double velocity() const { return velocity_; }
  // The acceleration the last Step() applied, in units per second squared.
  double last_acceleration() const { return last_acceleration_; }

  // True when the spring is close enough to its target to stop animating.
  bool IsAtRest() const;

 private:
  const double stiffness_;
  const double damping_;
  double target_ = 0.0;
  double position_ = 0.0;
  double velocity_ = 0.0;
  double last_acceleration_ = 0.0;
};

// The step response of a mass-1 spring at |t| seconds, going from 0 to 1. Used
// to sample analytic keyframes for compositor animations, which have no spring
// tween of their own.
double SpringResponse(double t, double stiffness, double damping_ratio);

// The first time after which the step response stays within |tolerance| of 1.
double SpringSettleDuration(double stiffness,
                            double damping_ratio,
                            double tolerance = 0.002);

// A droplet thrown off the liquid surface, in the slider's track coordinates:
// x runs along the track from the left cap of the liquid, y is the height above
// the track's centre line, positive up.
struct Droplet {
  double x = 0.0;
  double y = 0.0;
  double vx = 0.0;
  double vy = 0.0;
  bool active = false;
};

// The water in a slider's tube.
//
// The handle follows the pointer on a Material 3 standard spatial spring. A
// second, softer spring carries the end of the liquid body, so the water trails
// the handle on a fast drag, stretches into a bridge and catches up with a
// small overshoot, as a real liquid surface does.
//
// The handle and body accelerations drive four sloshing modes of the liquid,
// so a fast drag produces one believable slosh and a slow drag almost none.
// Mode n of a rectangular tank of length L and depth H obeys
// omega^2 = g * k * tanh(k * H) with k = n * pi / L, so a longer fill sloshes
// more slowly. Modes 1, 2, 3 and 4 are simulated: odd modes respond to the
// handle acceleration, even modes to the body length changing.
//
// Pure C++: no Views, Aura or compositor dependency, so it can be stepped with
// a fixed time step in a test with no display, and a calm system can stop its
// animation observer and cost nothing.
class LiquidPhysics {
 public:
  // Material 3 tokens: standard spatial for the handle, effects for the press
  // that scales the value bubble.
  static constexpr double kHandleStiffness = 700.0;
  static constexpr double kHandleDampingRatio = 0.9;
  static constexpr double kPressStiffness = 1600.0;
  static constexpr double kPressDampingCoefficient = 80.0;
  // Softer than the handle, so the liquid end trails it during a drag.
  static constexpr double kBodyStiffness = 360.0;
  static constexpr double kBodyDampingRatio = 0.72;

  static constexpr size_t kModeCount = 4;
  static constexpr size_t kMaxDroplets = 3;
  static constexpr double kDropletRadius = 4.2;
  static constexpr double kMaxHandleStretch = 6.0;
  static constexpr double kSplashThreshold = 16.0;

  LiquidPhysics();
  ~LiquidPhysics();

  LiquidPhysics(const LiquidPhysics&) = delete;
  LiquidPhysics& operator=(const LiquidPhysics&) = delete;

  // |track_width| is the full width of the track in DIP; |pad| is the distance
  // from each end of the track to the centre of the handle at rest.
  void SetTrack(double track_width, double pad);
  double track_width() const { return track_width_; }
  double pad() const { return pad_; }

  // Points the handle at |x|, in DIP from the left end of the track, clamped to
  // the track's usable range.
  void SetTargetFromPointer(double x);

  // 1 while the handle is held, 0 after the release. Drives the press spring.
  void SetPressed(bool pressed);

  // Advances the simulation by |dt| seconds. Longer frames are clamped to 33 ms
  // and split into 4 ms substeps.
  void Step(double dt);

  // Drops the simulation and jumps to the target.
  void SnapToTarget();

  double handle_position() const { return handle_.position(); }
  double handle_velocity() const { return handle_.velocity(); }
  // How far the handle stretches along the track, in DIP (0 .. 6).
  double handle_stretch() const;
  // The press spring's output, 0 .. 1: the value bubble scales with it.
  double press_amount() const { return press_; }

  // Length of the liquid body, from the left cap to the handle, in DIP.
  double liquid_length() const;
  // Surface height in DIP at |x| DIP from the left wall of the liquid, positive
  // up. The renderer samples this across the liquid body.
  double surface_at(double x) const;
  // Sum of the modes at the left wall, before the soft clamp: the splash test.
  double raw_surface_at_left_wall() const;

  const std::array<Droplet, kMaxDroplets>& droplets() const {
    return droplets_;
  }

  // True when nothing moves enough to be seen, so the caller can stop its
  // animation observer.
  bool IsCalm() const;

 private:
  double TargetMin() const;
  double TargetMax() const;

  void StepSubstep(double h);
  void MaybeSpawnDroplet(double liquid_length);
  void StepDroplets(double h);
  double RawSurfaceAt(double x, double liquid_length) const;
  double SurfaceAt(double x, double liquid_length) const;

  Spring handle_{kHandleStiffness, kHandleDampingRatio};
  // Follows the handle position to give the liquid body its drag lag.
  Spring body_{kBodyStiffness, kBodyDampingRatio};
  double press_ = 0.0;
  double press_target_ = 0.0;
  double press_velocity_ = 0.0;

  // The handle's acceleration, low-passed, is the forcing term of the liquid.
  double accel_low_pass_ = 0.0;

  // Displacement and velocity of each sloshing mode, in DIP and DIP per second.
  std::array<double, kModeCount> q_{};
  std::array<double, kModeCount> qd_{};

  double track_width_ = 300.0;
  double pad_ = 24.0;
  double splash_cooldown_ = 0.0;
  std::array<Droplet, kMaxDroplets> droplets_{};
};

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_PHYSICS_H_
