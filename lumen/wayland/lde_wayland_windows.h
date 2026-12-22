// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_WAYLAND_WINDOWS_H_
#define LUMEN_WAYLAND_LDE_WAYLAND_WINDOWS_H_

#include <stdint.h>

#include <map>
#include <memory>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/wayland/lde_wayland_server.h"
#include "ui/aura/window_observer.h"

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
//
// The widgets use CLIENT_OWNS_WIDGET: when the shell closes or destroys the
// window (the user closes it, or its container goes away), the Widget object
// stays alive but its native window is gone. This class notices that and drops
// the Widget instead of painting into it; later frames of that surface are
// ignored until the client destroys its surface.
class LdeWaylandWindows : public aura::WindowObserver {
 public:
  LdeWaylandWindows();
  ~LdeWaylandWindows() override;

  LdeWaylandWindows(const LdeWaylandWindows&) = delete;
  LdeWaylandWindows& operator=(const LdeWaylandWindows&) = delete;

  // |container| is the active desk container window (see
  // ash::desks_util::GetActiveDeskContainerId()), which owns this class's
  // windows. It must outlive this object. A later call replaces the container;
  // when the container is destroyed, this object stops creating windows in it.
  void Start(aura::Window* container);

  // Shows a committed frame in the window of its surface, and makes that window
  // when the surface is new.
  void OnSurfaceFrame(const LdeWaylandServer::Frame& frame);

  // Closes the window of a surface whose client went away.
  void OnSurfaceClosed(uint32_t surface_id);

  // Used by the Wayland server's UI-thread callbacks, so a frame task queued
  // just before shutdown does nothing once this object is gone.
  base::WeakPtr<LdeWaylandWindows> GetWeakPtr() {
    return weak_factory_.GetWeakPtr();
  }

  // aura::WindowObserver:
  void OnWindowDestroying(aura::Window* window) override;

 private:
  struct SurfaceWindow {
    std::unique_ptr<views::Widget> widget;
    raw_ptr<views::ImageView> image = nullptr;
    // True once the desktop closed the widget's window. The entry stays until
    // the client destroys its surface, so frames still on their way are
    // ignored instead of creating a second window or touching a closed one.
    bool closed = false;
  };

  SurfaceWindow* GetOrCreate(uint32_t surface_id, const gfx::Size& size);
  // Copies the toplevel title and app id onto the window when they changed.
  void ApplyMetadata(SurfaceWindow* window, const LdeWaylandServer::Frame& frame);
  // Closes the widget (if it is still open) and frees it. |window| stays in the
  // map as a closed entry; callers erase it when the client is gone.
  void CloseWindow(SurfaceWindow* window);
  void CloseAllWindows();

  std::map<uint32_t, std::unique_ptr<SurfaceWindow>> windows_;
  raw_ptr<aura::Window> container_ = nullptr;
  // The next new window is placed one step further into the desktop, so two
  // windows never land on top of each other exactly.
  int next_cascade_step_ = 0;
  base::WeakPtrFactory<LdeWaylandWindows> weak_factory_{this};
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_WAYLAND_WINDOWS_H_
