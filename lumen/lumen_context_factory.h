// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_CONTEXT_FACTORY_H_
#define LUMEN_LUMEN_CONTEXT_FACTORY_H_

#include <memory>

namespace ui {
class ContextFactory;
class InProcessContextFactory;
}  // namespace ui

namespace viz {
class FrameSinkManagerImpl;
class HostFrameSinkManager;
}  // namespace viz

namespace kibaos {

// The compositor LDE renders the desktop with, owned by LDE and running in the
// desktop process.
//
// Chrome put the display compositor in a GPU process and the browser process
// talked to it over Mojo. LDE has no browser process and no GPU process: the
// Ash shell, every Aura window (shelf, wallpaper, app windows) and the display
// compositor are one process, so the frame-sink managers and the
// ContextFactory that Aura asks for are owned here.
//
// The output still goes to the display server through Ozone, so the appearance
// and the start-up order do not change: the shell creates its windows as
// before and each ui::Compositor gets this factory.
class LumenContextFactory {
 public:
  // |output_to_window| false builds a surface that never reaches the display,
  // which is what a headless run wants. True is the normal desktop case.
  explicit LumenContextFactory(bool output_to_window);
  ~LumenContextFactory();

  LumenContextFactory(const LumenContextFactory&) = delete;
  LumenContextFactory& operator=(const LumenContextFactory&) = delete;

  // The factory Ash hands to every ui::Compositor it creates. Never null.
  ui::ContextFactory* context_factory() const;

 private:
  // Declared first, so it outlives the factory that points at it.
  std::unique_ptr<viz::FrameSinkManagerImpl> frame_sink_manager_;
  std::unique_ptr<viz::HostFrameSinkManager> host_frame_sink_manager_;
  std::unique_ptr<ui::InProcessContextFactory> context_factory_;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_CONTEXT_FACTORY_H_
