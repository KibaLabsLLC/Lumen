// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_WAYLAND_WINDOWS_H_
#define LUMEN_WAYLAND_LDE_WAYLAND_WINDOWS_H_

#include <stdint.h>

#include <map>
#include <memory>

#include "base/memory/raw_ptr.h"
#include "lumen/wayland/lde_wayland_server.h"

namespace aura {
class Window;
}

namespace views {
class ImageView;
class Widget;
}

namespace kibaos {

// The desktop side of LDE's Wayland server: one Aura window per client surface.
//
// The server thread hands pixels to LdeWaylandWindows::OnSurfaceFrame on the UI
// thread, and this class paints them. Windows are parented to the active desk
// container, so the shell's own window management moves, stacks and closes
// them like any other window.
class LdeWaylandWindows {
 public:
  LdeWaylandWindows();
  ~LdeWaylandWindows();

  LdeWaylandWindows(const LdeWaylandWindows&) = delete;
  LdeWaylandWindows& operator=(const LdeWaylandWindows&) = delete;

  // |container| is the active desk container window (see
  // ash::desks_util::GetActiveDeskContainerId()), which owns this class's
  // windows. It must outlive this object.
  void Start(aura::Window* container);

  // Shows a committed frame in the window of its surface, and makes that window
  // when the surface is new.
  void OnSurfaceFrame(const LdeWaylandServer::Frame& frame);

  // Closes the window of a surface whose client went away.
  void OnSurfaceClosed(uint32_t surface_id);

 private:
  struct SurfaceWindow {
    std::unique_ptr<views::Widget> widget;
    raw_ptr<views::ImageView> image = nullptr;
  };

  SurfaceWindow* GetOrCreate(uint32_t surface_id, const gfx::Size& size);

  std::map<uint32_t, std::unique_ptr<SurfaceWindow>> windows_;
  raw_ptr<aura::Window> container_ = nullptr;
  // The next new window is placed one step further into the desktop, so two
  // windows never land on top of each other exactly.
  int next_cascade_step_ = 0;
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_WAYLAND_WINDOWS_H_
