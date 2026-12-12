// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_context_factory.h"

#include <memory>

#include "components/viz/host/host_frame_sink_manager.h"
#include "components/viz/service/frame_sinks/frame_sink_manager_impl.h"
#include "ui/compositor/test/in_process_context_factory.h"

namespace kibaos {

LumenContextFactory::LumenContextFactory(bool output_to_window) {
  // The service side: it owns the surfaces and submits the frames.
  frame_sink_manager_ = std::make_unique<viz::FrameSinkManagerImpl>(
      viz::FrameSinkManagerImpl::InitParams());

  // The host side: it is what a client (the Ash windows) talks to.
  host_frame_sink_manager_ = std::make_unique<viz::HostFrameSinkManager>();

  // The display compositor. It renders the Aura windows into the surface the
  // Ozone platform gave LDE and swaps it to the display server.
  context_factory_ = std::make_unique<ui::InProcessContextFactory>(
      host_frame_sink_manager_.get(), frame_sink_manager_.get(),
      output_to_window);

  // Both halves live in this process, so they connect directly instead of over
  // Mojo, which is what a one-process desktop wants.
  frame_sink_manager_->SetLocalClient(host_frame_sink_manager_.get());
  host_frame_sink_manager_->SetLocalManager(frame_sink_manager_.get());
}

LumenContextFactory::~LumenContextFactory() = default;

ui::ContextFactory* LumenContextFactory::context_factory() const {
  return context_factory_.get();
}

}  // namespace kibaos
