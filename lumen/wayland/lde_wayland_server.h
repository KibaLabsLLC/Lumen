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
#include "ui/gfx/geometry/point.h"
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
// It publishes wl_compositor (v4), wl_subcompositor, wl_shm, wl_output (v2,
// one global per output), wl_seat (v3) with pointer, keyboard and touch,
// wl_data_device_manager (v3) for the clipboard and selection, xdg_shell (v3),
// zxdg_decoration_manager_v1 and zwp_linux_dmabuf_v1 (v3). It reads wl_shm
// buffers and single-plane linear ARGB8888/XRGB8888 dmabufs (the kind a GL
// client sends), copying the pixels on the CPU into the surface's frame. A
// dmabuf with another format, a tiled modifier or more than one plane is
// released unused, so that client still gets a window with no content.
//
// Desktop side: every connected output is its own wl_output, outputs are laid
// out left to right on one desktop, and surfaces span the desktop and receive
// wl_surface.enter/leave for the outputs they cover. Toplevels are tracked with
// title, app_id and size limits, and are configured with maximized, fullscreen
// and tiled states. Click focuses and raises, the first full-output toplevel
// of the desktop client is the background (LDE's own UI in DRM mode), and
// xdg_toplevel.move/resize and Alt+drag move or resize by pointer grab. In DRM
// mode a server-side title bar with close and maximize buttons is drawn above
// each decorated toplevel (clients can choose with zxdg_toplevel_decoration_v1);
// keyboard shortcuts (Alt+Tab, Alt+F4, Super+Q, Super+arrows, Super+F) switch,
// close, tile, maximize and fullscreen windows. Subsurfaces compose into their
// parent, xdg_popups place relative to their parent and dismiss on an outside
// click or Esc, buffer scale is applied when drawing, and frame callbacks wait
// for the page flip in DRM mode. Surfaces unmap on a null-buffer commit or when
// their xdg role is destroyed.
//
// Touchscreens and touchpads are read from /dev/input; touch contacts reach
// the focused client through wl_touch, and a single touch on a client that
// does not bind touch is mapped to a left pointer click so existing UI still
// works. Each touchscreen maps to the output whose DRM connector name (or
// server output name) matches the udev WL_OUTPUT property of its input
// device, with the first output as the fallback. A client's
// wl_pointer.set_cursor surface is copied like any other
// wl_shm or linear dmabuf surface, drawn in software at its hot spot, and
// falls back to the server's built-in cursor when no cursor is set, the cursor
// surface has no usable image, or the cursor surface is destroyed; a null
// cursor surface hides the pointer. In DRM mode the clipboard module also
// runs wl_data_device drag-and-drop: start_drag claims a drag-icon surface,
// the surface under the pointer gets data offers, enter/motion/leave/drop and
// data transfer, and the icon is drawn at the pointer plus its content offset.
// A drag is cancelled by Escape, a release outside an accepting target, or the
// loss of the source, origin, icon or target. Limits: drag-and-drop needs the
// server's DRM seat pointer (socket mode cancels start_drag), touch-initiated
// drags are not handled, no tablet/stylus or touchpad gestures, no VT switch.
//
// With OutputOptions::use_drm the server also owns the machine's display and
// input: it sets a DRM/KMS mode on every connected output, composes the client
// surfaces it receives into one dumb buffer per output and scans them out, and
// reads /dev/input for wl_seat pointer, keyboard and touch events. LDE's own UI
// then connects to this server through the Ozone Wayland platform, so no
// Weston or other compositor is needed. Without use_drm the server only
// publishes the socket and hands frames to the UI thread as before.
class LdeWaylandServer {
 public:
  // One committed frame of a client surface (wl_shm or imported dmabuf).
  struct Frame {
    uint32_t surface_id = 0;
    gfx::Size size;
    // True for XRGB8888: the pixels have no alpha channel. False for
    // ARGB8888, where the pixels are premultiplied, as Wayland defines them.
    bool opaque = false;
    // BGRA32, top-down, tightly packed: |size| * 4 bytes.
    std::vector<uint8_t> pixels;
    // Toplevel metadata last set by the client. Empty for surfaces without an
    // xdg_toplevel role. The desktop side uses these to title the Aura window
    // and to match it to its dock app.
    std::string title;
    std::string app_id;
  };

  using FrameCallback = base::RepeatingCallback<void(const Frame&)>;
  using ClosedCallback = base::RepeatingCallback<void(uint32_t surface_id)>;

  // One external application window tracked by the compositor in DRM mode.
  // LDE's own Ash desktop and socket-mode Aura windows are not listed.
  struct WindowInfo {
    uint32_t surface_id = 0;
    std::string app_id;
    std::string title;
    // True when this window holds the keyboard focus.
    bool active = false;
    // Minimized windows stay listed so the dock keeps their running dot and
    // can restore them on a click.
    bool minimized = false;
    // Stacking order; higher values are on top. Lists are sorted topmost
    // first.
    uint64_t stack_order = 0;
  };
  using WindowListCallback =
      base::RepeatingCallback<void(const std::vector<WindowInfo>&)>;

  // One display the server publishes and composes. |origin| and |size| are in
  // desktop pixels; outputs do not overlap in the left-to-right layout.
  struct OutputInfo {
    gfx::Point origin;
    gfx::Size size;
    // Refresh rate in millihertz. 60000 when unknown.
    int32_t refresh_milli_hz = 60000;
    // Name reported in wl_output geometry, e.g. "LDE-1".
    std::string name;
  };

  // How the server starts. The default is the socket-only role: the session is
  // a client of another compositor and hands client frames to the UI thread.
  struct OutputOptions {
    // Own DRM/KMS output and seat input. The server opens |drm_device| (or the
    // first usable /dev/dri/card*), sets its mode and scans out the desktop it
    // composes itself; on_frame/on_closed are then not used.
    bool use_drm = false;
    // DRM device node; empty tries /dev/dri/card0, card1, ... in order.
    std::string drm_device;
    // With use_drm: open /dev/input/event*, grab the devices and forward
    // pointer, keyboard and touchscreen events through wl_seat. Off leaves the
    // seat inert.
    bool forward_input = true;
  };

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
  // wayland-1, ...). |output_size| publishes one output at (0, 0); the
  // multi-output overload publishes one wl_output per entry and composes a
  // desktop that spans them. With options.use_drm the DRM modes replace both.
  // Returns false when the socket cannot be created or, with use_drm, when no
  // DRM/KMS output can be opened and set.
  bool Start(const std::string& socket_name, const gfx::Size& output_size);
  bool Start(const std::string& socket_name,
             const gfx::Size& output_size,
             const OutputOptions& options);
  bool Start(const std::string& socket_name,
             const std::vector<OutputInfo>& outputs,
             const OutputOptions& options);

  // Stops the thread and destroys the display. Safe to call more than once.
  void Stop();

  // What a client puts in WAYLAND_DISPLAY to reach this server.
  const std::string& socket_name() const { return socket_name_; }

  // DRM-mode window tracking for the desktop dock. SetWindowListCallback
  // installs a UI-thread callback that receives the external window list now
  // and after every change. It may be called after Start(); an empty callback
  // stops the updates. FocusWindow and MinimizeWindow act on a window from
  // that list; they are safe to call from the UI thread. All three do nothing
  // in socket-only mode.
  void SetWindowListCallback(WindowListCallback callback);
  void FocusWindow(uint32_t surface_id);
  void MinimizeWindow(uint32_t surface_id);

 private:
  std::unique_ptr<Server> server_;
  std::string socket_name_;
  std::thread thread_;
  std::atomic<bool> running_{false};
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_WAYLAND_SERVER_H_
