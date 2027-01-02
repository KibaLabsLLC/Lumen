#pragma once

#include <string_view>

namespace lumende::pipewire {

  struct PrivacyAudioConsumerProperties {
    std::string_view mediaClass;
    std::string_view linkGroup;
    bool nodePassive = false;
    bool streamCaptureSink = false;
    bool running = false;
  };

  // Privacy indicators represent application capture, not the internal streams used to connect
  // filters, loopbacks, or sink monitors into the PipeWire graph.
  bool isPrivacyAudioCaptureConsumer(const PrivacyAudioConsumerProperties& properties);

} // namespace lumende::pipewire
