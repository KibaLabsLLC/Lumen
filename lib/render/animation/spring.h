#pragma once

// LumenDE organic motion: spring tokens carried over from the KibaOS shell.
// Motion settles on a critically damped spring by default and only bounces on a
// deliberate flick, where the user's own speed should carry the motion.

namespace lumende::motion {

// The parameters of a mass-1 damped spring: stiffness (how fast it pulls) and
// damping ratio (1.0 is critical: it never overshoots; below 1.0 it bounces
// slightly). Damping coefficient = 2 * ratio * sqrt(stiffness).
struct SpringSpec {
  double stiffness = 700.0;
  double dampingRatio = 1.0;
};

// LumenDE motion presets. Most motion uses a critically damped spring: no
// bounce, settles quickly. The flick presets have a small, short bounce and are
// used after a quick press or flick.
inline constexpr SpringSpec kSettleSpring{700.0, 1.0};
inline constexpr SpringSpec kQuickSpring{1400.0, 1.0};
inline constexpr SpringSpec kGentleSpring{380.0, 1.0};
inline constexpr SpringSpec kFlickSpring{700.0, 0.78};
inline constexpr SpringSpec kFlickQuickSpring{1400.0, 0.8};

// A mass-1 damped spring that integrates with semi-implicit Euler in short
// substeps, so a stalled frame can never make it diverge. It is interruptible:
// changing the target keeps the current position and velocity, so a new motion
// starts where the old one was and keeps its momentum.
class Spring {
public:
  Spring() = default;
  explicit Spring(const SpringSpec& spec);

  Spring(const Spring&) = delete;
  Spring& operator=(const Spring&) = delete;

  void setSpec(const SpringSpec& spec);
  SpringSpec spec() const noexcept { return m_spec; }

  void setTarget(double target) noexcept { m_target = target; }
  double target() const noexcept { return m_target; }

  // Jumps to a position with no velocity. This is the reduced-motion path.
  void snapTo(double position) noexcept;
  // Sets position and velocity at once, for an interruptible start.
  void startAt(double position, double velocity) noexcept;

  // Advances the spring by dt seconds.
  void step(double dtSeconds);

  double position() const noexcept { return m_position; }
  double velocity() const noexcept { return m_velocity; }

  // True when the spring is close enough to its target to stop animating.
  bool isAtRest() const noexcept;

private:
  SpringSpec m_spec{};
  double m_damping = 0.0;
  double m_target = 0.0;
  double m_position = 0.0;
  double m_velocity = 0.0;
};

} // namespace lumende::motion
