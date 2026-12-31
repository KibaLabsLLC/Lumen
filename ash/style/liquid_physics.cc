// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_physics.h"

#include <algorithm>
#include <cmath>

namespace ash::liquid {

namespace {

// A frame is split into substeps this long: semi-implicit Euler stays stable
// while omega * h < 2 at the highest wave frequency the columns can reach.
constexpr double kMaxSubstepSeconds = 0.0025;
constexpr double kMaxFrameSeconds = 0.033;

// The wave runs across the liquid on the columns. kColumnCount columns cover
// the body; shorter bodies keep the same columns, but the coupling uses this
// shortest length so a nearly empty slider cannot become stiff.
constexpr double kWaveLengthFloor = 40.0;
// Wave speed along the liquid, in DIP per second.
constexpr double kWaveSpeed = 260.0;
// Neighbouring columns drag on each other's speed: this is the viscosity that
// smooths out short jagged ripples and leaves long sloshes.
constexpr double kViscosity = 26.0;
// Surface tension pulls each column back towards the resting level.
constexpr double kTension = 30.0;
// Linear damping of every column, in 1/s.
constexpr double kDamping = 5.0;

// While the pointer is held, the columns under the handle are pulled towards
// the resting level (the grab), and the pointer's sideways speed pushes the
// surface (the stir), so the finger piles liquid up ahead of it.
constexpr double kGrab = 900.0;
constexpr double kGrabReachColumns = 2.4;
constexpr double kGrabMax = 14.0;
constexpr double kStir = 0.001;

// On release after a fast drag, one impulse in the shape of the first slosh
// mode carries the flick into the water. The impulse is capped so a huge
// pointer speed cannot throw the surface past its clamp.
constexpr double kFlickImpulse = 0.025;
constexpr double kMaxFlickImpulse = 80.0;
constexpr double kMaxPointerSpeed = 2600.0;
// Pointer speed smoothing: the newest sample weighs this much.
constexpr double kPointerSpeedBlend = 0.45;
// Time for the remembered pointer speed to fade after the pointer stops.
constexpr double kPointerFadeSeconds = 0.14;
// How fast the remembered pointer speed is used to carry the handle on release.
constexpr double kMaxColumnSpeed = 900.0;
constexpr double kMaxColumnAccel = 9000.0;

constexpr double kSplashCooldownSeconds = 0.35;
constexpr double kDropletGravity = 2200.0;
// Ceiling of the tube, measured from the resting surface. Droplets bounce off
// it instead of leaving the track.
constexpr double kDropletCeiling = 9.0;
constexpr double kDropletRestitution = 0.25;

// Below this, a spring is at rest: a thousandth of a DIP, or a thousandth of
// a DIP per second. Small enough that a 0..1 progress spring covering a few
// hundred DIP lands sub-pixel.
constexpr double kRestEpsilon = 1e-3;
// Longest single frame the springs integrate in one go. A stalled frame is
// clamped and split into substeps so a spring can never blow up.
constexpr double kMaxSpringFrame = 0.033;
constexpr double kMaxSpringSubstep = 0.004;
// Below this, a column is not visibly moving.
constexpr double kColumnRestPosition = 0.08;
constexpr double kColumnRestSpeed = 0.8;

constexpr double kPi = 3.14159265358979323846;

// The shape of the first slosh mode across the body: positive on the left,
// negative on the right when the pointer pushes to the right.
double SloshShape(double u) {
  return std::cos(kPi * u);
}

// Replaces the spring spec's damping with the coefficient form for one step.
double DampingCoefficient(const SpringSpec& spec) {
  return 2.0 * spec.damping_ratio * std::sqrt(std::max(0.0, spec.stiffness));
}

}  // namespace

Spring::Spring(double stiffness, double damping_ratio)
    : Spring(SpringSpec{stiffness, damping_ratio}) {}

Spring::Spring(const SpringSpec& spec) : spec_(spec) {
  damping_ = DampingCoefficient(spec_);
}

void Spring::SetSpec(const SpringSpec& spec) {
  spec_ = spec;
  spec_.stiffness = std::max(0.0, spec_.stiffness);
  spec_.damping_ratio = std::max(0.0, spec_.damping_ratio);
  damping_ = DampingCoefficient(spec_);
}

void Spring::SnapTo(double position) {
  position_ = position;
  velocity_ = 0.0;
  last_acceleration_ = 0.0;
}

void Spring::StartAt(double position, double velocity) {
  position_ = position;
  velocity_ = velocity;
  last_acceleration_ = 0.0;
}

void Spring::Retarget(double target, double position, double velocity) {
  target_ = target;
  StartAt(position, velocity);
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
  if (!(dt > 0.0)) {
    return;
  }
  // A long frame (hitch, app launch on weak hardware) is split into small
  // semi-implicit Euler substeps so every spring stays stable.
  const double total = std::min(dt, kMaxSpringFrame);
  double remaining = total;
  while (remaining > 0.0) {
    const double h = std::min(remaining, kMaxSpringSubstep);
    const double acceleration =
        spec_.stiffness * (target_ - position_) - damping_ * velocity_;
    velocity_ += acceleration * h;
    position_ += velocity_ * h;
    last_acceleration_ = acceleration;
    remaining -= h;
  }
}

bool Spring::IsAtRest() const {
  return std::abs(target_ - position_) < kRestEpsilon &&
         std::abs(velocity_) < kRestEpsilon;
}

double SpringResponse(double t, const SpringSpec& spec, double initial_velocity) {
  if (t <= 0.0) {
    return 0.0;
  }
  const double stiffness = std::max(0.0, spec.stiffness);
  const double zeta = std::max(0.0, spec.damping_ratio);
  if (!(stiffness > 0.0)) {
    return 0.0;
  }
  const double w0 = std::sqrt(stiffness);
  if (zeta >= 1.0) {
    // Critically damped, or the limit for the over-damped tokens, which never
    // go above 1.0. With an initial velocity the response can pass 1 only when
    // zeta < 1, which the caller handles below.
    return 1.0 - (1.0 + (w0 - initial_velocity) * t) * std::exp(-w0 * t);
  }
  const double wd = w0 * std::sqrt(1.0 - zeta * zeta);
  const double b = (zeta * w0 - initial_velocity) / wd;
  return 1.0 - std::exp(-zeta * w0 * t) *
                   (std::cos(wd * t) + b * std::sin(wd * t));
}

double SpringResponse(double t, double stiffness, double damping_ratio) {
  return SpringResponse(t, SpringSpec{stiffness, damping_ratio}, 0.0);
}

double SpringSettleDuration(const SpringSpec& spec,
                            double initial_velocity,
                            double tolerance) {
  constexpr double kStep = 0.001;
  constexpr double kMaxSeconds = 10.0;

  // The response crosses 1 and may ring: the settle time is the start of the
  // last run of samples that stay inside the tolerance band.
  double settle_time = 0.0;
  for (double t = kStep; t <= kMaxSeconds; t += kStep) {
    if (std::abs(1.0 - SpringResponse(t, spec, initial_velocity)) < tolerance) {
      if (settle_time == 0.0) {
        settle_time = t;
      }
    } else {
      settle_time = 0.0;
    }
  }
  return settle_time;
}

double SpringSettleDuration(double stiffness,
                            double damping_ratio,
                            double tolerance) {
  return SpringSettleDuration(SpringSpec{stiffness, damping_ratio}, 0.0,
                              tolerance);
}

double ProjectFlickPosition(double position,
                            double velocity,
                            double deceleration_rate) {
  const double rate = std::clamp(deceleration_rate, 0.0, 0.9999);
  return position + (velocity / 1000.0) * rate / (1.0 - rate);
}

LiquidPhysics::LiquidPhysics() = default;

LiquidPhysics::~LiquidPhysics() = default;

void LiquidPhysics::SetTrack(double track_width, double pad) {
  track_width_ = std::max(0.0, track_width);
  pad_ = std::max(0.0, pad);
  level_.set_target(std::clamp(level_.target(), TargetMin(), TargetMax()));
  level_.ClampPosition(TargetMin(), TargetMax());
}

void LiquidPhysics::SetTargetFromPointer(double x) {
  SetTargetFromPointer(x, 0.0);
}

void LiquidPhysics::SetTargetFromPointer(double x, double dt_seconds) {
  const double clamped = std::clamp(x, TargetMin(), TargetMax());
  if (has_pointer_x_ && dt_seconds > 0.0) {
    const double instant = std::clamp(
        (clamped - last_pointer_x_) / dt_seconds, -kMaxPointerSpeed,
        kMaxPointerSpeed);
    pointer_velocity_ = pointer_velocity_ * (1.0 - kPointerSpeedBlend) +
                        instant * kPointerSpeedBlend;
  }
  last_pointer_x_ = clamped;
  has_pointer_x_ = true;

  level_.set_target(clamped);
  if (pressed_) {
    // While the pointer is held the handle stays under it: the level is glued
    // to the pointer and only carries its speed into the release.
    level_.Retarget(clamped, clamped,
                    std::clamp(pointer_velocity_, -kMaxPointerSpeed,
                               kMaxPointerSpeed));
  }
}

void LiquidPhysics::SetPressed(bool pressed) {
  if (pressed == pressed_) {
    return;
  }
  pressed_ = pressed;
  press_target_ = pressed ? 1.0 : 0.0;
  if (pressed) {
    level_.SetSpec(kSettleSpring);
    bouncing_ = false;
    return;
  }

  // Release. A fast drag is a flick: the water takes one impulse and the level
  // settles on the slightly bouncy flick spring. A slow release stays calm and
  // critically damped.
  const bool flick = std::abs(pointer_velocity_) >= kFlickSpeed;
  if (flick) {
    level_.SetSpec(kFlickSpring);
    bouncing_ = true;
    ApplyFlickImpulse();
  } else {
    level_.SetSpec(kSettleSpring);
    bouncing_ = false;
  }
}

void LiquidPhysics::Step(double dt) {
  if (!(dt > 0.0)) {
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
  level_.StartAt(level_.target(), 0.0);
  level_.SetSpec(kSettleSpring);
  bouncing_ = false;
  press_ = press_target_;
  press_velocity_ = 0.0;
  pointer_velocity_ = 0.0;
  has_pointer_x_ = false;
  height_.fill(0.0);
  speed_.fill(0.0);
  accel_.fill(0.0);
  splash_cooldown_ = 0.0;
  for (Droplet& droplet : droplets_) {
    droplet = Droplet();
  }
}

double LiquidPhysics::handle_stretch() const {
  return std::min(kMaxHandleStretch, std::abs(level_.velocity()) * 0.004);
}

bool LiquidPhysics::bouncing() const {
  return bouncing_ && !level_.IsAtRest();
}

double LiquidPhysics::liquid_length() const {
  // The water runs from the left end of the track to the handle, so the length
  // is the handle position itself. It stays inside the track even when the
  // handle spring overshoots.
  return std::clamp(level_.position(), 0.0, track_width_);
}

double LiquidPhysics::surface_at(double x) const {
  const double length = liquid_length();
  if (!(length > 0.0)) {
    return 0.0;
  }
  const double u = std::clamp(x / length, 0.0, 1.0);
  double surface = WaveAt(u);
  // The meniscus: the surface climbs the left wall and the handle.
  if (kMeniscusWidth > 0.0) {
    const double from_left = std::exp(-std::max(0.0, x) / kMeniscusWidth);
    const double from_right =
        std::exp(-std::max(0.0, length - x) / kMeniscusWidth);
    surface += kMeniscusRise * (from_left + from_right);
  }
  return std::clamp(surface, -kMaxWave, kMaxWave);
}

double LiquidPhysics::raw_surface_at_left_wall() const {
  return std::abs(height_.front());
}

bool LiquidPhysics::IsCalm() const {
  if (!level_.IsAtRest()) {
    return false;
  }
  if (std::abs(press_target_ - press_) > kRestEpsilon ||
      std::abs(press_velocity_) > kRestEpsilon) {
    return false;
  }
  if (std::abs(pointer_velocity_) > 1.0 && !pressed_) {
    return false;
  }
  for (size_t i = 0; i < kColumnCount; ++i) {
    if (std::abs(height_[i]) > kColumnRestPosition ||
        std::abs(speed_[i]) > kColumnRestSpeed) {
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
  // The press spring scales the value bubble.
  press_velocity_ += (kPressStiffness * (press_target_ - press_) -
                      kPressDampingCoefficient * press_velocity_) *
                     h;
  press_ += press_velocity_ * h;

  // The level. While held it is glued to the pointer, so this only advances the
  // settle after a release or a value change from the keyboard.
  level_.Step(h);
  level_.ClampPosition(TargetMin(), TargetMax());
  if (bouncing_ && level_.IsAtRest()) {
    bouncing_ = false;
    level_.SetSpec(kSettleSpring);
  }

  // The remembered pointer speed fades when the pointer stops moving.
  if (!pressed_) {
    pointer_velocity_ *= std::exp(-h / kPointerFadeSeconds);
    if (std::abs(pointer_velocity_) < 1.0) {
      pointer_velocity_ = 0.0;
    }
  }

  const double length = liquid_length();
  StepColumns(h, length);

  splash_cooldown_ = std::max(0.0, splash_cooldown_ - h);
  StepDroplets(h);
  MaybeSpawnDroplet(length);
}

void LiquidPhysics::StepColumns(double h, double length) {
  if (!(length > 1.0)) {
    height_.fill(0.0);
    speed_.fill(0.0);
    accel_.fill(0.0);
    return;
  }

  const double dx =
      std::max(length, kWaveLengthFloor) / (kColumnCount - 1.0);
  const double coupling = (kWaveSpeed * kWaveSpeed) / (dx * dx);

  const double stir_velocity =
      pressed_ ? std::clamp(pointer_velocity_, -kMaxPointerSpeed,
                            kMaxPointerSpeed)
               : 0.0;

  for (size_t i = 0; i < kColumnCount; ++i) {
    const size_t left = i == 0 ? 0 : i - 1;
    const size_t right = i + 1 == kColumnCount ? kColumnCount - 1 : i + 1;
    const double u = static_cast<double>(i) / (kColumnCount - 1.0);

    // Surface tension pulls each column towards its neighbours' average, the
    // tension term pulls it back to rest and damping and viscosity take the
    // energy away.
    double a = coupling * (height_[left] + height_[right] - 2.0 * height_[i]) +
               kViscosity * (speed_[left] + speed_[right] - 2.0 * speed_[i]) -
               kTension * height_[i] - kDamping * speed_[i];

    if (pressed_ && stir_velocity != 0.0) {
      // Under the handle (the right end of the liquid) the finger grabs the
      // surface and pulls it towards rest; the sideways speed pushes liquid up
      // on the trailing side and down on the leading side, so a fast drag
      // builds a crest and a slow drag barely moves.
      const double columns_from_end =
          (1.0 - u) * (kColumnCount - 1.0);
      const double weight = std::exp(-(columns_from_end * columns_from_end) /
                                     (kGrabReachColumns * kGrabReachColumns));
      const double pull = std::clamp(-height_[i], -kGrabMax, kGrabMax);
      a += kGrab * pull * weight * 0.05;
      a += -kStir * stir_velocity * SloshShape(u) * 60.0;
    }

    // Cap the forcing so a very short, very stiff liquid stays bounded and a
    // huge acceleration can never throw the surface out of its clamp.
    accel_[i] = std::clamp(a, -kMaxColumnAccel, kMaxColumnAccel);
  }

  double mean = 0.0;
  for (size_t i = 0; i < kColumnCount; ++i) {
    speed_[i] = std::clamp(speed_[i] + accel_[i] * h, -kMaxColumnSpeed,
                           kMaxColumnSpeed);
    height_[i] = std::clamp(height_[i] + speed_[i] * h, -kMaxWave, kMaxWave);
    mean += height_[i];
  }

  // Keep the volume constant: waves only move liquid around, so the mean
  // height is put back to zero every step.
  mean /= static_cast<double>(kColumnCount);
  for (size_t i = 0; i < kColumnCount; ++i) {
    height_[i] -= mean;
  }
}

void LiquidPhysics::ApplyFlickImpulse() {
  const double speed =
      std::clamp(pointer_velocity_, -kMaxPointerSpeed, kMaxPointerSpeed);
  const double impulse =
      std::clamp(speed * kFlickImpulse, -kMaxFlickImpulse, kMaxFlickImpulse);
  if (std::abs(impulse) < 1.0) {
    return;
  }
  for (size_t i = 0; i < kColumnCount; ++i) {
    const double u = static_cast<double>(i) / (kColumnCount - 1.0);
    speed_[i] = std::clamp(speed_[i] + impulse * SloshShape(u),
                           -kMaxColumnSpeed, kMaxColumnSpeed);
  }
  splash_cooldown_ = 0.0;
}

void LiquidPhysics::MaybeSpawnDroplet(double length) {
  if (splash_cooldown_ > 0.0 || length <= kDropletRadius * 2.0) {
    return;
  }
  const double raw = raw_surface_at_left_wall();
  // The crest has to reach most of the way to the wave clamp before a drop
  // leaves the surface. The columns are already clamped to kMaxWave, so the
  // test is relative to that clamp.
  const double splash_level = kMaxWave * 0.85;
  if (raw <= splash_level) {
    return;
  }
  for (Droplet& droplet : droplets_) {
    if (droplet.active) {
      continue;
    }
    // The crest is at the trailing wall: the water leaves from there.
    const bool from_left = speed_.front() >= 0.0;
    droplet.active = true;
    droplet.x = from_left ? kDropletRadius : length - kDropletRadius;
    droplet.y = std::clamp(surface_at(from_left ? 0.0 : length), 0.0,
                           kMaxWave);
    droplet.vx = 0.25 * pointer_velocity_ * -1.0;
    droplet.vy = 160.0 + std::min(180.0, (raw - splash_level) * 40.0);
    splash_cooldown_ = kSplashCooldownSeconds;
    return;
  }
}

void LiquidPhysics::StepDroplets(double h) {
  const double length = liquid_length();
  for (Droplet& droplet : droplets_) {
    if (!droplet.active) {
      continue;
    }
    if (!(length > 0.0)) {
      droplet = Droplet();
      continue;
    }
    // y is positive up, so gravity pulls the drop down. The drop arcs up to a
    // small ceiling, bounces slightly and falls back into the water.
    droplet.vy -= kDropletGravity * h;
    droplet.x += droplet.vx * h;
    droplet.y += droplet.vy * h;

    if (droplet.y > kDropletCeiling) {
      droplet.y = kDropletCeiling;
      droplet.vy = -droplet.vy * kDropletRestitution;
    }

    const double low = kDropletRadius;
    const double high = std::max(low, length - kDropletRadius);
    if (droplet.x < low || droplet.x > high) {
      droplet = Droplet();
      continue;
    }
    droplet.x = std::clamp(droplet.x, low, high);

    // The drop is gone once it falls back into the liquid.
    const double surface = std::max(0.0, surface_at(droplet.x));
    if (droplet.vy < 0.0 && droplet.y <= surface) {
      droplet = Droplet();
    }
  }
}

double LiquidPhysics::WaveAt(double u) const {
  // Interpolate between the columns, so the surface is smooth at any width.
  const double position = std::clamp(u, 0.0, 1.0) * (kColumnCount - 1.0);
  const size_t index = static_cast<size_t>(std::floor(position));
  const size_t next = std::min(index + 1, kColumnCount - 1);
  const double t = position - static_cast<double>(index);
  return height_[index] + (height_[next] - height_[index]) * t;
}

}  // namespace ash::liquid
