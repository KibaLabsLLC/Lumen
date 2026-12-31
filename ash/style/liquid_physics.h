// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_PHYSICS_H_
#define ASH_STYLE_LIQUID_PHYSICS_H_

#include <array>
#include <cstddef>

namespace ash::liquid {

// The parameters of a mass-1 damped spring: stiffness (how fast it pulls) and
// damping ratio (1.0 is critical: it never overshoots; below 1.0 it bounces
// slightly). Damping coefficient = 2 * ratio * sqrt(stiffness).
struct SpringSpec {
  double stiffness = 700.0;
  double damping_ratio = 1.0;
};

// The KibaOS motion presets. Most motion uses a critically damped spring: no
// bounce, settles quickly. The flick presets have a small, short bounce and
// are used after a flick or a fast drag, where the user's own velocity should
// carry the motion.
inline constexpr SpringSpec kSettleSpring{700.0, 1.0};
inline constexpr SpringSpec kQuickSpring{1400.0, 1.0};
inline constexpr SpringSpec kGentleSpring{380.0, 1.0};
inline constexpr SpringSpec kFlickSpring{700.0, 0.78};
inline constexpr SpringSpec kFlickQuickSpring{1400.0, 0.8};

// A mass-1 damped spring in the Material 3 token form: stiffness and damping
// ratio instead of stiffness and mass.
//
// Motion tokens (stiffness, damping ratio), from the Material 3 spec:
//   standard spatial     700, 0.9   1400, 0.9 (fast)   300, 0.9 (slow)
//   expressive spatial   380, 0.8    800, 0.6 (fast)   200, 0.8 (slow)
//   effects             1600, 1.0   3800, 1.0 (fast)   800, 1.0 (slow)
//
// A spring is interruptible: changing the target or the spec keeps the
// current position and velocity, so a new motion starts where the old one was
// and keeps its momentum.
class Spring {
 public:
  // |damping_ratio| 1.0 is critical damping: the spring never overshoots.
  Spring(double stiffness, double damping_ratio);
  explicit Spring(const SpringSpec& spec);

  Spring(const Spring&) = delete;
  Spring& operator=(const Spring&) = delete;

  void set_target(double target) { target_ = target; }
  double target() const { return target_; }

  // Replaces the stiffness and damping ratio without touching the position or
  // velocity. This is how a settling spring turns into a bouncy one after a
  // flick, or back.
  void SetSpec(const SpringSpec& spec);
  SpringSpec spec() const { return spec_; }

  // Jumps to |position| with no velocity. This is the reduced-motion path.
  void SnapTo(double position);
  // Sets the position and the velocity at once, for an interruptible start.
  void StartAt(double position, double velocity);
  // Points at |target| and starts at |position| with |velocity|.
  void Retarget(double target, double position, double velocity);
  // Keeps the position inside [min_value, max_value] and drops the velocity
  // when it hits an end, so the spring cannot overshoot the end stop.
  void ClampPosition(double min_value, double max_value);

  // Advances one semi-implicit Euler step of |dt| seconds. Frame steps longer
  // than ~33 ms are clamped and split into small substeps, so a stalled frame
  // can never make the spring diverge.
  void Step(double dt);

  double position() const { return position_; }
  double velocity() const { return velocity_; }
  // The acceleration the last Step() applied, in units per second squared.
  double last_acceleration() const { return last_acceleration_; }

  // True when the spring is close enough to its target to stop animating.
  bool IsAtRest() const;

 private:
  SpringSpec spec_;
  double damping_ = 0.0;
  double target_ = 0.0;
  double position_ = 0.0;
  double velocity_ = 0.0;
  double last_acceleration_ = 0.0;
};

// The step response of a mass-1 spring at |t| seconds, going from 0 to 1, with
// an optional initial velocity in units per second. Used to sample analytic
// keyframes for compositor animations, which have no spring tween of their own.
double SpringResponse(double t, const SpringSpec& spec, double initial_velocity);
double SpringResponse(double t, double stiffness, double damping_ratio);

// The first time after which the step response stays within |tolerance| of 1.
double SpringSettleDuration(const SpringSpec& spec,
                            double initial_velocity,
                            double tolerance = 0.002);
double SpringSettleDuration(double stiffness,
                            double damping_ratio,
                            double tolerance = 0.002);

// Apple's momentum projection from "Designing Fluid Interfaces": where a
// value moving at |velocity| (units per second) would come to rest if it
// decelerated at |deceleration_rate| per millisecond. Used after a flick to
// pick the endpoint the user meant.
double ProjectFlickPosition(double position,
                            double velocity,
                            double deceleration_rate = 0.998);

// A droplet thrown off the liquid surface, in DIP from the liquid's left wall:
// x runs along the liquid body, y is the height above the resting surface,
// positive up.
struct Droplet {
  double x = 0.0;
  double y = 0.0;
  double vx = 0.0;
  double vy = 0.0;
  bool active = false;
};

// The water in a slider's tube.
//
// The surface is a row of connected spring columns (a 1D wave): each column
// bobs up and down, pulls on its neighbours with surface tension and drags on
// their speed with viscosity. The sum of the column heights is kept at zero
// every step, so waves move liquid around but never change its volume.
//
// The level (the handle, and the end of the liquid body) follows the pointer
// on a stiff spring, so control stays precise. While the pointer is held, its
// speed pushes the surface (a fast drag piles liquid up into a wave, a slow
// drag stays calm). On release, a flick adds one impulse that the columns
// carry away and settle from, damping the short ripples faster than the long
// slosh.
//
// The surface has a curved meniscus at both ends: it rises slightly near the
// left wall and near the handle, the way water climbs a wall.
//
// Pure C++: no Views, Aura or compositor dependency, so it can be stepped with
// a fixed time step in a test with no display, and a calm slider can stop its
// animation observer and cost nothing.
class LiquidPhysics {
 public:
  // Material 3 tokens: standard spatial for the handle, effects for the press
  // that scales the value bubble.
  static constexpr double kHandleStiffness = kSettleSpring.stiffness;
  static constexpr double kHandleDampingRatio = kSettleSpring.damping_ratio;
  static constexpr double kPressStiffness = 1600.0;
  static constexpr double kPressDampingCoefficient = 80.0;

  // The liquid surface is simulated on this many columns across the body.
  static constexpr size_t kColumnCount = 32;

  static constexpr size_t kMaxDroplets = 3;
  static constexpr double kDropletRadius = 4.2;
  static constexpr double kMaxHandleStretch = 6.0;

  // The largest surface height above or below the resting level, in DIP, with
  // the meniscus included. The renderer leaves this much room inside the tube.
  static constexpr double kMaxWave = 4.0;
  // How high the meniscus rises at a wall and how far it reaches, in DIP.
  static constexpr double kMeniscusRise = 1.4;
  static constexpr double kMeniscusWidth = 4.0;

  // Pointer speed (DIP per second) above which a release counts as a flick
  // and is rewarded with a small bounce.
  static constexpr double kFlickSpeed = 350.0;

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
  // the track's usable range. The one-argument version keeps the previous
  // pointer speed; the two-argument version takes the time since the previous
  // pointer update and updates the drag speed from it, so a fast flick is
  // recognized.
  void SetTargetFromPointer(double x);
  void SetTargetFromPointer(double x, double dt_seconds);

  // Current pointer speed along the track in DIP per second, smoothed. Positive
  // is towards the right (higher value).
  double pointer_velocity() const { return pointer_velocity_; }

  // 1 while the handle is held, 0 after the release. Drives the press spring.
  // Releasing after a fast drag adds the flick impulse and enables the bounce.
  void SetPressed(bool pressed);
  bool pressed() const { return pressed_; }

  // Advances the simulation by |dt| seconds. Longer frames are clamped to 33 ms
  // and split into short substeps.
  void Step(double dt);

  // Drops the simulation and jumps to the target.
  void SnapToTarget();

  double handle_position() const { return level_.position(); }
  double handle_velocity() const { return level_.velocity(); }
  // How far the handle stretches along the track, in DIP (0 .. 6).
  double handle_stretch() const;
  // The press spring's output, 0 .. 1: the value bubble scales with it.
  double press_amount() const { return press_; }
  // True while the small bounce from the last flick is still active.
  bool bouncing() const;

  // Length of the liquid body, from the left end of the track to the handle,
  // in DIP. The renderer draws water from s = 0 to s = handle_position().
  double liquid_length() const;
  // Surface height in DIP at |x| DIP from the left wall of the liquid, positive
  // up, including the meniscus. The renderer samples this across the body.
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
  void StepColumns(double h, double length);
  void ApplyFlickImpulse();
  void MaybeSpawnDroplet(double length);
  void StepDroplets(double h);
  double WaveAt(double u) const;

  Spring level_{kSettleSpring};
  double press_ = 0.0;
  double press_target_ = 0.0;
  double press_velocity_ = 0.0;

  bool pressed_ = false;
  // Smoothed pointer speed in DIP per second, and the previous pointer x.
  double pointer_velocity_ = 0.0;
  double last_pointer_x_ = 0.0;
  bool has_pointer_x_ = false;
  // True after a flick until the level settles, so the bounce spec is used.
  bool bouncing_ = false;

  // Surface height and speed of each column, in DIP and DIP per second.
  std::array<double, kColumnCount> height_{};
  std::array<double, kColumnCount> speed_{};
  std::array<double, kColumnCount> accel_{};

  double track_width_ = 300.0;
  double pad_ = 24.0;
  double splash_cooldown_ = 0.0;
  std::array<Droplet, kMaxDroplets> droplets_{};
};

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_PHYSICS_H_
