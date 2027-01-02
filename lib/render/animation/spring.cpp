#include "render/animation/spring.h"

#include <algorithm>
#include <cmath>

namespace lumende::motion {

namespace {
  // Longest single frame the spring integrates in one go. A stalled frame is
  // clamped and split into substeps so the spring stays stable.
  constexpr double kMaxFrame = 0.033;
  constexpr double kMaxSubstep = 0.004;
  // Below this the spring is at rest: a thousandth of a unit, or a thousandth
  // of a unit per second.
  constexpr double kRestEpsilon = 1e-3;

  double dampingCoefficient(const SpringSpec& spec) {
    return 2.0 * spec.dampingRatio * std::sqrt(std::max(0.0, spec.stiffness));
  }
} // namespace

Spring::Spring(const SpringSpec& spec) { setSpec(spec); }

void Spring::setSpec(const SpringSpec& spec) {
  m_spec = spec;
  m_spec.stiffness = std::max(0.0, m_spec.stiffness);
  m_spec.dampingRatio = std::max(0.0, m_spec.dampingRatio);
  m_damping = dampingCoefficient(m_spec);
}

void Spring::snapTo(double position) noexcept {
  m_position = position;
  m_velocity = 0.0;
}

void Spring::startAt(double position, double velocity) noexcept {
  m_position = position;
  m_velocity = velocity;
}

void Spring::step(double dtSeconds) {
  if (!(dtSeconds > 0.0)) {
    return;
  }
  const double total = std::min(dtSeconds, kMaxFrame);
  double remaining = total;
  while (remaining > 0.0) {
    const double h = std::min(remaining, kMaxSubstep);
    const double acceleration = m_spec.stiffness * (m_target - m_position) - m_damping * m_velocity;
    m_velocity += acceleration * h;
    m_position += m_velocity * h;
    remaining -= h;
  }
}

bool Spring::isAtRest() const noexcept {
  return std::abs(m_target - m_position) < kRestEpsilon && std::abs(m_velocity) < kRestEpsilon;
}

} // namespace lumende::motion
