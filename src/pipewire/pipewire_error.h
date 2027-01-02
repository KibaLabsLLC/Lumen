#pragma once

#include <cstdint>

namespace lumende::pipewire {

  enum class ErrorDisposition : std::uint8_t {
    Reconnect,
    StaleObject,
    Report,
  };

  ErrorDisposition classifyError(std::uint32_t objectId, int result) noexcept;

} // namespace lumende::pipewire
