// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_WAYLAND_SERVER_H_
#define LUMEN_WAYLAND_LDE_WAYLAND_SERVER_H_

#include <stdint.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "base/functional/callback.h"
#include "ui/gfx/geometry/size.h"

namespace kibaos {

// LDE's Wayland server: the compositor half of the desktop.
//
// LDE has always been able to run as a Wayland *client* (the Ozone Wayland
// platform, build/config/ozone.gni: `lde_ozone_platform_wayland`). This class is
// the other direction: it owns a wl_display, publishes a socket in
// XDG_RUNTIME_DIR and speaks xdg-shell to the apps that connect, so an LDE
// session can also *be* the Wayland server for other apps.
//
// The protocol side runs on its own thread, on libwayland's event loop
// (//third_party/wayland:wayland_server). A committed client buffer is copied
// out of the client's shared memory and handed to the UI thread as pixels;
// LdeWaylandWindows shows them in an Aura window. Nothing on the server thread
// touches Aura or Views.
//
// Version 1 publishes wl_compositor (v4), wl_subcompositor, wl_shm, wl_output
// (v2), wl_seat (v5, no input capabilities yet) and xdg_shell (v3), and reads
// wl_shm buffers only. A dmabuf buffer (the kind a GL client sends) is released
// unused, so a GL client gets a window with no content until buffer import
// lands; a software or shared-memory client shows normally.
class LdeWaylandServer {
 public:
  // One committed frame of a client surface.
  struct Frame {
    uint32_t surface_id = 0;
    gfx::Size size;
    // True for XRGB8888: the pixels have no alpha channel. False for
    // ARGB8888, where the pixels are premultiplied, as Wayland defines them.
    bool opaque = false;
    // BGRA32, top-down, tightly packed: |size| * 4 bytes.
    std::vector<uint8_t> pixels;
  };

  using FrameCallback = base::RepeatingCallback<void(const Frame&)>;
  using ClosedCallback = base::RepeatingCallback<void(uint32_t surface_id)>;

  // The protocol side. Public only so the file-local protocol handlers in
  // lde_wayland_server.cc can name it.
  class Server;

  // |on_frame| and |on_closed| run on the thread that calls Start(), so the UI
  // thread owns the windows. They must not outlive that thread's owner either:
  // Stop() joins the server thread, so call it before the target of these
  // callbacks goes away.
  LdeWaylandServer(FrameCallback on_frame, ClosedCallback on_closed);
  ~LdeWaylandServer();

  LdeWaylandServer(const LdeWaylandServer&) = delete;
  LdeWaylandServer& operator=(const LdeWaylandServer&) = delete;

  // Creates the display, the globals and the socket, then starts serving.
  // |socket_name| empty asks libwayland for the first free name (wayland-0,
  // wayland-1, ...). |output_size| is what the wl_output global reports and is
  // also the size a window is capped to. Returns false when the socket cannot
  // be created, which is the usual result of a missing XDG_RUNTIME_DIR.
  bool Start(const std::string& socket_name, const gfx::Size& output_size);

  // Stops the thread and destroys the display. Safe to call more than once.
  void Stop();

  // What a client puts in WAYLAND_DISPLAY to reach this server.
  const std::string& socket_name() const { return socket_name_; }

 private:
  std::unique_ptr<Server> server_;
  std::string socket_name_;
  std::thread thread_;
  std::atomic<bool> running_{false};
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_WAYLAND_SERVER_H_
