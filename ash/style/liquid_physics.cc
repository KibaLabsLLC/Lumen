// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_physics.h"

#include <algorithm>
#include <cmath>

namespace ash::liquid {

namespace {

// Scene constants. G is chosen so the first mode is about 6.6 rad/s at a
// 300 DIP track, which is the slosh rate the design was tuned against. The
// depth is the inner half height of the tube.
constexpr double kGravity = 14000.0;
constexpr double kLiquidDepth = 25.0;

// A frame is split into substeps this long: semi-implicit Euler stays stable
// while omega * h < 0.3 at the frequencies the higher modes reach.
constexpr double kMaxSubstepSeconds = 0.004;
constexpr double kMaxFrameSeconds = 0.033;

// How fast the handle's acceleration follows the real one. Keeps input jitter
// out of the water.
constexpr double kAccelLowPassRate = 40.0;

// The surface is soft-clamped with tanh so a violent drag cannot throw the
// water out of the tube.
constexpr double kSurfaceSoftClamp = 8.5;

// A liquid shorter than this has no room to slosh; without the floor the mode
// wavelength collapses at the left end and the simulation goes stiff.
constexpr double kMinLiquidLength = 36.0;

// Mode damping. A slightly lower ratio than before lets the surface keep a
// visible wobble for about a second before it settles; higher modes damp
// faster, as a real liquid does, so the high-frequency ripples fade first.
constexpr double kModeDamping = 0.22;

// The largest tilt a constant acceleration may hold the water at, in DIP. A
// spring that is 250 DIP from its target accelerates at 12.5 g, which would put
// the static tilt at over a thousand DIP; clamping the forcing, not only the
// drawn surface, keeps the simulation bounded and the slosh short. A click
// across the track still slams the water to the cap.
constexpr double kMaxStaticTilt = 16.0;
// The surface can never hold more than this, so a resonance cannot grow it
// without bound.
constexpr double kMaxModeDisplacement = 16.0;

constexpr double kSplashCooldownSeconds = 0.35;
constexpr double kDropletGravity = 2200.0;
// Ceiling of the tube, measured from the centre line. Droplets bounce off it
// instead of leaving the widget.
constexpr double kDropletCeiling = 18.0;
constexpr double kDropletRestitution = 0.25;

// Below this, a spring is at rest: a hundredth of a DIP, or a hundredth of a
// DIP per second.
constexpr double kRestEpsilon = 1e-2;

// Below this, a sloshing mode is not visible: half a DIP of surface height, or
// one DIP per second of surface speed. The first mode is very lightly damped
// (0.04), so its visible tail is short but its mathematical tail is long; the
// observer must stop at the point where nothing can be seen, not at 1e-9.
constexpr double kModeRestPosition = 0.5;
constexpr double kModeRestVelocity = 1.0;

constexpr double kPi = 3.14159265358979323846;

// The mode number of mode |index|: modes 1, 2, 3 and 4.
double ModeNumber(size_t index) {
  return static_cast<double>(index) + 1.0;
}

}  // namespace

Spring::Spring(double stiffness, double damping_ratio)
    : stiffness_(stiffness),
      damping_(2.0 * damping_ratio * std::sqrt(stiffness)) {}

void Spring::SnapTo(double position) {
  position_ = position;
  velocity_ = 0.0;
  last_acceleration_ = 0.0;
}

void Spring::ClampPosition(double min_value, double max_value) {
  if (position_ < min_value) {
    position_ = min_value;
    velocity_ = 0.0;
  } else if (position_ > max_value) {
    position_ = max_value;
    velocity_ = 0.0;
  }
}

void Spring::Step(double dt) {
  const double acceleration =
      stiffness_ * (target_ - position_) - damping_ * velocity_;
  velocity_ += acceleration * dt;
  position_ += velocity_ * dt;
  last_acceleration_ = acceleration;
}

bool Spring::IsAtRest() const {
  return std::abs(target_ - position_) < kRestEpsilon &&
         std::abs(velocity_) < kRestEpsilon;
}

double SpringResponse(double t, double stiffness, double damping_ratio) {
  if (t <= 0.0) {
    return 0.0;
  }
  const double w0 = std::sqrt(stiffness);
  // At critical damping the two roots coincide; the over-damped case uses the
  // same limit because the tokens never go above 1.0.
  if (damping_ratio >= 1.0) {
    return 1.0 - (1.0 + w0 * t) * std::exp(-w0 * t);
  }
  const double wd = w0 * std::sqrt(1.0 - damping_ratio * damping_ratio);
  return 1.0 - std::exp(-damping_ratio * w0 * t) *
                   (std::cos(wd * t) +
                    (damping_ratio * w0 / wd) * std::sin(wd * t));
}

double SpringSettleDuration(double stiffness,
                            double damping_ratio,
                            double tolerance) {
  constexpr double kStep = 0.001;
  constexpr double kMaxSeconds = 10.0;

  // The response crosses 1 and may ring: the settle time is the start of the
  // last run of samples that stay inside the tolerance band.
  double settle_time = 0.0;
  for (double t = kStep; t <= kMaxSeconds; t += kStep) {
    if (std::abs(1.0 - SpringResponse(t, stiffness, damping_ratio)) < tolerance) {
      if (settle_time == 0.0) {
        settle_time = t;
      }
    } else {
      settle_time = 0.0;
    }
  }
  return settle_time;
}

LiquidPhysics::LiquidPhysics() = default;

LiquidPhysics::~LiquidPhysics() = default;

void LiquidPhysics::SetTrack(double track_width, double pad) {
  track_width_ = std::max(0.0, track_width);
  pad_ = std::max(0.0, pad);
  handle_.set_target(std::clamp(handle_.target(), TargetMin(), TargetMax()));
  handle_.ClampPosition(TargetMin(), TargetMax());
  body_.set_target(handle_.target());
  body_.ClampPosition(TargetMin(), TargetMax());
}

void LiquidPhysics::SetTargetFromPointer(double x) {
  handle_.set_target(std::clamp(x, TargetMin(), TargetMax()));
}

void LiquidPhysics::SetPressed(bool pressed) {
  press_target_ = pressed ? 1.0 : 0.0;
}

void LiquidPhysics::Step(double dt) {
  if (dt <= 0.0) {
    return;
  }
  double remaining = std::min(dt, kMaxFrameSeconds);
  while (remaining > 0.0) {
    const double h = std::min(remaining, kMaxSubstepSeconds);
    StepSubstep(h);
    remaining -= h;
  }
}

void LiquidPhysics::SnapToTarget() {
  handle_.SnapTo(handle_.target());
  body_.set_target(handle_.target());
  body_.SnapTo(handle_.target());
  press_ = press_target_;
  press_velocity_ = 0.0;
  accel_low_pass_ = 0.0;
  q_.fill(0.0);
  qd_.fill(0.0);
  splash_cooldown_ = 0.0;
  for (Droplet& droplet : droplets_) {
    droplet = Droplet();
  }
}

double LiquidPhysics::handle_stretch() const {
  return std::min(kMaxHandleStretch, std::abs(handle_.velocity()) * 0.01);
}

double LiquidPhysics::liquid_length() const {
  return std::max(kMinLiquidLength, body_.position() - pad_);
}

double LiquidPhysics::surface_at(double x) const {
  return SurfaceAt(x, liquid_length());
}

double LiquidPhysics::raw_surface_at_left_wall() const {
  return RawSurfaceAt(0.0, liquid_length());
}

bool LiquidPhysics::IsCalm() const {
  if (!handle_.IsAtRest() || !body_.IsAtRest()) {
    return false;
  }
  if (std::abs(press_target_ - press_) > kRestEpsilon ||
      std::abs(press_velocity_) > kRestEpsilon) {
    return false;
  }
  for (size_t i = 0; i < kModeCount; ++i) {
    if (std::abs(q_[i]) > kModeRestPosition ||
        std::abs(qd_[i]) > kModeRestVelocity) {
      return false;
    }
  }
  for (const Droplet& droplet : droplets_) {
    if (droplet.active) {
      return false;
    }
  }
  return true;
}

double LiquidPhysics::TargetMin() const {
  return pad_;
}

double LiquidPhysics::TargetMax() const {
  return std::max(pad_, track_width_ - pad_);
}

void LiquidPhysics::StepSubstep(double h) {
  handle_.Step(h);
  handle_.ClampPosition(TargetMin(), TargetMax());

  // The liquid body trails the handle on a softer spring: on a fast drag the
  // water end lags behind and stretches into a bridge, then catches up.
  body_.set_target(handle_.position());
  body_.Step(h);
  body_.ClampPosition(TargetMin(), TargetMax());

  const double length = liquid_length();

  // The handle acceleration tilts the water; the body's own acceleration adds
  // the volume surge when the liquid length changes. A low pass keeps pointer
  // jitter out of the surface.
  const double source_accel =
      handle_.last_acceleration() + 0.6 * body_.last_acceleration();
  accel_low_pass_ += (source_accel - accel_low_pass_) *
                     std::min(1.0, h * kAccelLowPassRate);

  for (size_t i = 0; i < kModeCount; ++i) {
    const double n = ModeNumber(i);
    const double k = n * kPi / length;
    const double omega_squared = kGravity * k * std::tanh(k * kLiquidDepth);
    const double zeta = kModeDamping * std::sqrt(n);
    // Odd modes respond to the horizontal push of the handle. Even modes
    // respond mainly to the liquid body surging as its length changes.
    const double coupling =
        (static_cast<int>(n) % 2 == 1) ? 1.0 : 0.75;
    // The static tilt a constant acceleration would hold this mode at.
    const double static_tilt = std::clamp(
        (coupling * accel_low_pass_ / kGravity) * 4.0 * length /
            (n * n * kPi * kPi),
        -kMaxStaticTilt, kMaxStaticTilt);

    qd_[i] += (-2.0 * zeta * std::sqrt(omega_squared) * qd_[i] -
               omega_squared * (q_[i] - static_tilt)) *
              h;
    q_[i] = std::clamp(q_[i] + qd_[i] * h, -kMaxModeDisplacement,
                       kMaxModeDisplacement);
  }

  press_velocity_ += (kPressStiffness * (press_target_ - press_) -
                      kPressDampingCoefficient * press_velocity_) *
                     h;
  press_ += press_velocity_ * h;

  splash_cooldown_ = std::max(0.0, splash_cooldown_ - h);

  StepDroplets(h);
  MaybeSpawnDroplet(length);
}

void LiquidPhysics::MaybeSpawnDroplet(double liquid_length) {
  if (splash_cooldown_ > 0.0) {
    return;
  }
  const double raw =
      RawSurfaceAt(0.0, liquid_length);
  if (std::abs(raw) <= kSplashThreshold) {
    return;
  }

  for (Droplet& droplet : droplets_) {
    if (droplet.active) {
      continue;
    }
    // The crest is the high end: the water leaves from there.
    const bool from_left = raw > 0.0;
    droplet.active = true;
    droplet.x = from_left ? 0.0 : liquid_length;
    droplet.y = SurfaceAt(droplet.x, liquid_length);
    // The drop leaves the crest moving up and slightly outward, and carries a
    // little of the handle's sideways speed.
    droplet.vx = 0.3 * handle_.velocity() +
                 (from_left ? 1.0 : -1.0) *
                     (35.0 + std::min(45.0, (std::abs(raw) - kSplashThreshold) * 2.0));
    droplet.vy =
        190.0 + std::min(220.0, (std::abs(raw) - kSplashThreshold) * 11.0);
    splash_cooldown_ = kSplashCooldownSeconds;
    return;
  }
}

void LiquidPhysics::StepDroplets(double h) {
  const double liquid_length = this->liquid_length();
  for (Droplet& droplet : droplets_) {
    if (!droplet.active) {
      continue;
    }

    // y is positive up, so gravity pulls the drop down. The drop arcs up to a
    // small ceiling, bounces slightly and falls back into the water.
    droplet.vy -= kDropletGravity * h;
    droplet.x += droplet.vx * h;
    droplet.y += droplet.vy * h;

    // Bounce off the tube's ceiling: the drops stay in the widget.
    if (droplet.y > kDropletCeiling) {
      droplet.y = kDropletCeiling;
      droplet.vy = -droplet.vy * kDropletRestitution;
    }

    if (droplet.x < 0.0 || droplet.x > liquid_length) {
      droplet = Droplet();
      continue;
    }

    // The drop is gone once it falls back into the liquid.
    if (droplet.vy < 0.0 &&
        droplet.y <= SurfaceAt(droplet.x, liquid_length)) {
      droplet = Droplet();
    }
  }
}

double LiquidPhysics::RawSurfaceAt(double x, double liquid_length) const {
  double sum = 0.0;
  for (size_t i = 0; i < kModeCount; ++i) {
    const double n = ModeNumber(i);
    sum += q_[i] * std::cos(n * kPi * x / liquid_length);
  }
  return sum;
}

double LiquidPhysics::SurfaceAt(double x, double liquid_length) const {
  return kSurfaceSoftClamp *
         std::tanh(RawSurfaceAt(x, liquid_length) / kSurfaceSoftClamp);
}

}  // namespace ash::liquid
