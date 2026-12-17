// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_wayland_server.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <wayland-server.h>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "xdg-shell-server-protocol.h"

namespace kibaos {

struct Surface;
struct XdgSurface;
struct XdgToplevel;

namespace {

// The protocol versions the server publishes. They are the versions this size
// of server can meet with a complete request table, and libwayland refuses a
// request that is newer than the object's version, so unused newer entries in
// the tables below can stay empty.
constexpr uint32_t kCompositorVersion = 4;
constexpr uint32_t kSubcompositorVersion = 1;
constexpr uint32_t kOutputVersion = 2;
constexpr uint32_t kSeatVersion = 3;
constexpr uint32_t kXdgShellVersion = 3;

// 60 Hz, in the millihertz wl_output.mode wants.
constexpr int32_t kOutputRefreshMilliHz = 60000;

uint32_t NowInMilliseconds() {
  return static_cast<uint32_t>(
      base::TimeTicks::Now().since_origin().InMilliseconds());
}

void DeliverFrame(
    base::RepeatingCallback<void(const LdeWaylandServer::Frame&)> on_frame,
    LdeWaylandServer::Frame frame) {
  on_frame.Run(frame);
}

void DeliverClose(base::RepeatingCallback<void(uint32_t)> on_closed,
                  uint32_t surface_id) {
  on_closed.Run(surface_id);
}

}  // namespace

// The protocol side of LDE's Wayland server.
//
// Everything here runs on the server thread, except Start(), Stop() and the two
// Post* calls that hand results to the UI thread. The object outlives the
// thread: the display is destroyed only after the thread has been joined.
class LdeWaylandServer::Server {
 public:
  Server(LdeWaylandServer::FrameCallback on_frame,
         LdeWaylandServer::ClosedCallback on_closed);
  ~Server();

  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;

  bool Start(const std::string& socket_name, const gfx::Size& output_size);
  void Run(const std::atomic<bool>* running);
  void Shutdown();

  const std::string& socket_name() const { return socket_name_; }
  wl_display* display() { return display_; }
  const gfx::Size& output_size() const { return output_size_; }

  void CreateSurface(wl_client* client, uint32_t version, uint32_t id);
  void DestroySurface(Surface* surface);
  void CommitSurface(Surface* surface);
  void ForgetCallback(uint32_t surface_id, wl_resource* callback);
  Surface* FindSurface(uint32_t id);
  void ForgetXdgSurface(uint32_t id);
  void ForgetXdgToplevel(uint32_t id);

  void PostFrame(LdeWaylandServer::Frame frame);
  void PostClosed(uint32_t surface_id);

 private:
  wl_display* display_ = nullptr;
  std::string socket_name_;
  gfx::Size output_size_;
  uint32_t next_surface_id_ = 1;

  std::map<uint32_t, std::unique_ptr<Surface>> surfaces_;

  LdeWaylandServer::FrameCallback on_frame_;
  LdeWaylandServer::ClosedCallback on_closed_;
  scoped_refptr<base::SequencedTaskRunner> ui_runner_;
};

using Server = LdeWaylandServer::Server;

// A client surface. Owned by Server::surfaces_ and destroyed when the client
// destroys its wl_surface.
struct Surface {
  Server* server = nullptr;
  uint32_t id = 0;
  wl_resource* resource = nullptr;
  wl_resource* pending_buffer = nullptr;
  XdgSurface* xdg_surface = nullptr;
  XdgToplevel* xdg_toplevel = nullptr;
  std::vector<wl_resource*> callbacks;

  // A committed picture, copied at attach time so no buffer resource is kept
  // alive between requests.
  bool has_frame = false;
  gfx::Size frame_size;
  bool frame_opaque = false;
  std::vector<uint8_t> frame_pixels;
};

// The xdg_surface object. It only remembers the surface id, so it stays valid
// when the client destroys the wl_surface first.
struct XdgSurface {
  Server* server = nullptr;
  uint32_t surface_id = 0;
  wl_resource* resource = nullptr;
};

struct XdgToplevel {
  Server* server = nullptr;
  uint32_t surface_id = 0;
  wl_resource* resource = nullptr;
};

namespace {

Server* ServerOf(wl_resource* resource) {
  return static_cast<Server*>(wl_resource_get_user_data(resource));
}

Surface* SurfaceOf(wl_resource* resource) {
  return static_cast<Surface*>(wl_resource_get_user_data(resource));
}

uint32_t ClampVersion(wl_resource* resource, uint32_t max_version) {
  return std::min(static_cast<uint32_t>(wl_resource_get_version(resource)),
                  max_version);
}

// wl_region. LDE does not clip to regions, so the requests only exist to keep
// the client happy.
const struct wl_region_interface kRegionImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
    .add = [](wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {},
    .subtract =
        [](wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {},
};

// wl_surface.
void SurfaceDestroyRequested(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void SurfaceAttach(wl_client*,
                   wl_resource* resource,
                   wl_resource* buffer,
                   int32_t x,
                   int32_t y) {
  Surface* surface = SurfaceOf(resource);
  surface->has_frame = false;

  if (!buffer) {
    // A null buffer means "no contents"; the surface keeps its last window.
    return;
  }

  wl_shm_buffer* shm_buffer = wl_shm_buffer_get(buffer);
  if (!shm_buffer) {
    // A dmabuf buffer: the pixels are in a GPU buffer this server cannot read
    // yet. The buffer is released at once so the client can send the next one.
    LOG(WARNING) << "Surface " << surface->id
                 << " attached a buffer LDE cannot read (not wl_shm). A GL "
                    "client needs dmabuf import, which this server does not "
                    "have yet.";
    wl_buffer_send_release(buffer);
    return;
  }

  const int32_t width = wl_shm_buffer_get_width(shm_buffer);
  const int32_t height = wl_shm_buffer_get_height(shm_buffer);
  const uint32_t format = wl_shm_buffer_get_format(shm_buffer);
  const bool opaque = format == WL_SHM_FORMAT_XRGB8888;
  if (width <= 0 || height <= 0 ||
      !(opaque || format == WL_SHM_FORMAT_ARGB8888)) {
    LOG(WARNING) << "Ignoring a wl_shm buffer of format " << format << " ("
                 << width << "x" << height << ").";
    wl_buffer_send_release(buffer);
    return;
  }

  // The pixels are copied here, not at commit, so the wl_buffer resource can
  // go back to the client straight away and no pointer to it is kept.
  surface->frame_size = gfx::Size(width, height);
  surface->frame_opaque = opaque;
  surface->frame_pixels.resize(static_cast<size_t>(width) * height * 4);

  const int32_t stride = wl_shm_buffer_get_stride(shm_buffer);
  wl_shm_buffer_begin_access(shm_buffer);
  const auto* source =
      static_cast<const uint8_t*>(wl_shm_buffer_get_data(shm_buffer));
  for (int32_t row = 0; row < height; ++row) {
    memcpy(surface->frame_pixels.data() + static_cast<size_t>(row) * width * 4,
           source + static_cast<size_t>(row) * stride,
           static_cast<size_t>(width) * 4);
  }
  if (opaque) {
    // XRGB8888 has no alpha channel, so the copy is made fully opaque.
    for (size_t pixel = 0; pixel < surface->frame_pixels.size() / 4; ++pixel) {
      surface->frame_pixels[pixel * 4 + 3] = 0xFF;
    }
  }
  wl_shm_buffer_end_access(shm_buffer);
  surface->has_frame = true;

  wl_buffer_send_release(buffer);
}

void SurfaceDamage(wl_client*,
                   wl_resource*,
                   int32_t,
                   int32_t,
                   int32_t,
                   int32_t) {}

void SurfaceFrame(wl_client* client, wl_resource* resource, uint32_t id) {
  Surface* surface = SurfaceOf(resource);
  wl_resource* callback =
      wl_resource_create(client, &wl_callback_interface, 1, id);
  if (!callback) {
    wl_client_post_no_memory(client);
    return;
  }
  // The surface is the callback's user data, so the destructor can take the
  // callback out of the list the surface keeps. Both lists are cleared with a
  // null user data before a resource is destroyed, so a dying surface is never
  // touched from here.
  wl_resource_set_implementation(
      callback, nullptr, surface, [](wl_resource* callback_resource) {
        auto* owner = static_cast<Surface*>(
            wl_resource_get_user_data(callback_resource));
        if (owner) {
          owner->server->ForgetCallback(owner->id, callback_resource);
        }
      });
  surface->callbacks.push_back(callback);
}

void SurfaceSetRegion(wl_client*, wl_resource*, wl_resource*) {}

void SurfaceCommit(wl_client*, wl_resource* resource) {
  Surface* surface = SurfaceOf(resource);
  if (surface) {
    surface->server->CommitSurface(surface);
  }
}

void SurfaceSetInt(wl_client*, wl_resource*, int32_t) {}

void SurfaceDamageBuffer(wl_client*,
                         wl_resource*,
                         int32_t,
                         int32_t,
                         int32_t,
                         int32_t) {}

void SurfaceOffset(wl_client*, wl_resource*, int32_t, int32_t) {}

const struct wl_surface_interface kSurfaceImpl = {
    .destroy = SurfaceDestroyRequested,
    .attach = SurfaceAttach,
    .damage = SurfaceDamage,
    .frame = SurfaceFrame,
    .set_opaque_region = SurfaceSetRegion,
    .set_input_region = SurfaceSetRegion,
    .commit = SurfaceCommit,
    .set_buffer_transform = SurfaceSetInt,
    .set_buffer_scale = SurfaceSetInt,
    .damage_buffer = SurfaceDamageBuffer,
    .offset = SurfaceOffset,
};

// wl_compositor.
void CompositorCreateSurface(wl_client* client,
                             wl_resource* resource,
                             uint32_t id) {
  ServerOf(resource)->CreateSurface(client, wl_resource_get_version(resource),
                                    id);
}

void CompositorCreateRegion(wl_client* client,
                            wl_resource* resource,
                            uint32_t id) {
  wl_resource* region = wl_resource_create(client, &wl_region_interface, 1, id);
  if (!region) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(region, &kRegionImpl, nullptr, nullptr);
}

const struct wl_compositor_interface kCompositorImpl = {
    .create_surface = CompositorCreateSurface,
    .create_region = CompositorCreateRegion,
};

// wl_subcompositor. LDE shows every surface as its own window, so a subsurface
// is only an object the client can destroy.
const struct wl_subsurface_interface kSubsurfaceImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
    .set_position = [](wl_client*, wl_resource*, int32_t, int32_t) {},
    .place_above = [](wl_client*, wl_resource*, wl_resource*) {},
    .place_below = [](wl_client*, wl_resource*, wl_resource*) {},
    .set_sync = [](wl_client*, wl_resource*) {},
    .set_desync = [](wl_client*, wl_resource*) {},
};

void SubcompositorGetSubsurface(wl_client* client,
                                wl_resource* resource,
                                uint32_t id,
                                wl_resource* surface,
                                wl_resource* parent) {
  wl_resource* subsurface =
      wl_resource_create(client, &wl_subsurface_interface, 1, id);
  if (!subsurface) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(subsurface, &kSubsurfaceImpl, nullptr,
                                 nullptr);
}

const struct wl_subcompositor_interface kSubcompositorImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
    .get_subsurface = SubcompositorGetSubsurface,
};

// wl_output. The client waits for a mode and a done, or it never finishes
// connecting, so both are sent as soon as the client binds the global.
void OutputRelease(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

const struct wl_output_interface kOutputImpl = {
    .release = OutputRelease,
};

void BindOutput(wl_client* client, void* data, uint32_t version, uint32_t id) {
  auto* server = static_cast<Server*>(data);
  wl_resource* resource = wl_resource_create(
      client, &wl_output_interface, std::min(version, kOutputVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kOutputImpl, nullptr, nullptr);

  const gfx::Size size = server->output_size();
  wl_output_send_geometry(resource, 0, 0, 0, 0, WL_OUTPUT_SUBPIXEL_UNKNOWN,
                          "LDE", "LDE output", WL_OUTPUT_TRANSFORM_NORMAL);
  wl_output_send_mode(resource,
                      WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
                      size.width(), size.height(), kOutputRefreshMilliHz);
  if (wl_resource_get_version(resource) >= WL_OUTPUT_SCALE_SINCE_VERSION) {
    wl_output_send_scale(resource, 1);
  }
  if (wl_resource_get_version(resource) >= WL_OUTPUT_DONE_SINCE_VERSION) {
    wl_output_send_done(resource);
  }
}

// wl_seat and its devices. LDE has no input forwarding yet, so the seat
// announces no capabilities and the devices stay inert.
void SeatRelease(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void PointerSetCursor(wl_client*,
                      wl_resource*,
                      uint32_t,
                      wl_resource*,
                      int32_t,
                      int32_t) {}

const struct wl_pointer_interface kPointerImpl = {
    .set_cursor = PointerSetCursor,
    .release = SeatRelease,
};

const struct wl_keyboard_interface kKeyboardImpl = {
    .release = SeatRelease,
};

const struct wl_touch_interface kTouchImpl = {
    .release = SeatRelease,
};

void SeatGetPointer(wl_client* client, wl_resource* resource, uint32_t id) {
  wl_resource* pointer =
      wl_resource_create(client, &wl_pointer_interface,
                         ClampVersion(resource, kSeatVersion), id);
  if (!pointer) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(pointer, &kPointerImpl, nullptr, nullptr);
}

void SeatGetKeyboard(wl_client* client, wl_resource* resource, uint32_t id) {
  wl_resource* keyboard =
      wl_resource_create(client, &wl_keyboard_interface,
                         ClampVersion(resource, kSeatVersion), id);
  if (!keyboard) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(keyboard, &kKeyboardImpl, nullptr, nullptr);
}

void SeatGetTouch(wl_client* client, wl_resource* resource, uint32_t id) {
  wl_resource* touch = wl_resource_create(
      client, &wl_touch_interface, ClampVersion(resource, kSeatVersion), id);
  if (!touch) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(touch, &kTouchImpl, nullptr, nullptr);
}

const struct wl_seat_interface kSeatImpl = {
    .get_pointer = SeatGetPointer,
    .get_keyboard = SeatGetKeyboard,
    .get_touch = SeatGetTouch,
    .release = SeatRelease,
};

void BindSeat(wl_client* client, void*, uint32_t version, uint32_t id) {
  wl_resource* resource = wl_resource_create(
      client, &wl_seat_interface, std::min(version, kSeatVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kSeatImpl, nullptr, nullptr);
  wl_seat_send_capabilities(resource, /*capabilities=*/0);
  if (wl_resource_get_version(resource) >= WL_SEAT_NAME_SINCE_VERSION) {
    wl_seat_send_name(resource, "lde-seat");
  }
}

// xdg_wm_base, xdg_positioner and xdg_surface.
void WmBaseDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

const struct xdg_positioner_interface kPositionerImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
    .set_size = [](wl_client*, wl_resource*, int32_t, int32_t) {},
    .set_anchor_rect =
        [](wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {},
    .set_anchor = [](wl_client*, wl_resource*, uint32_t) {},
    .set_gravity = [](wl_client*, wl_resource*, uint32_t) {},
    .set_constraint_adjustment = [](wl_client*, wl_resource*, uint32_t) {},
    .set_offset = [](wl_client*, wl_resource*, int32_t, int32_t) {},
    .set_reactive = [](wl_client*, wl_resource*) {},
    .set_parent_size = [](wl_client*, wl_resource*, int32_t, int32_t) {},
    .set_parent_configure = [](wl_client*, wl_resource*, uint32_t) {},
};

void WmBaseCreatePositioner(wl_client* client,
                            wl_resource* resource,
                            uint32_t id) {
  wl_resource* positioner = wl_resource_create(
      client, &xdg_positioner_interface, ClampVersion(resource, 3), id);
  if (!positioner) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(positioner, &kPositionerImpl, nullptr,
                                 nullptr);
}

void WmBasePong(wl_client*, wl_resource*, uint32_t serial) {}

void XdgSurfaceGetToplevel(wl_client* client,
                           wl_resource* resource,
                           uint32_t id);

void XdgSurfaceGetPopup(wl_client* client,
                        wl_resource* resource,
                        uint32_t id,
                        wl_resource* parent,
                        wl_resource* positioner);

void XdgSurfaceDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void XdgSurfaceSetWindowGeometry(wl_client*,
                                 wl_resource*,
                                 int32_t,
                                 int32_t,
                                 int32_t,
                                 int32_t) {}

void XdgSurfaceAckConfigure(wl_client*, wl_resource*, uint32_t serial) {}

const struct xdg_surface_interface kXdgSurfaceImpl = {
    .destroy = XdgSurfaceDestroy,
    .get_toplevel = XdgSurfaceGetToplevel,
    .get_popup = XdgSurfaceGetPopup,
    .set_window_geometry = XdgSurfaceSetWindowGeometry,
    .ack_configure = XdgSurfaceAckConfigure,
};

void XdgSurfaceResourceDestroyed(wl_resource* resource) {
  auto* object = static_cast<XdgSurface*>(wl_resource_get_user_data(resource));
  if (!object) {
    return;
  }
  object->server->ForgetXdgSurface(object->surface_id);
  delete object;
}

void WmBaseGetXdgSurface(wl_client* client,
                         wl_resource* resource,
                         uint32_t id,
                         wl_resource* surface_resource) {
  Surface* surface = SurfaceOf(surface_resource);
  if (!surface) {
    wl_resource_post_error(resource, WL_DISPLAY_ERROR_INVALID_OBJECT,
                           "xdg_wm_base.get_xdg_surface: unknown wl_surface");
    return;
  }
  wl_resource* xdg_surface =
      wl_resource_create(client, &xdg_surface_interface,
                         ClampVersion(resource, kXdgShellVersion), id);
  if (!xdg_surface) {
    wl_client_post_no_memory(client);
    return;
  }
  auto* object = new XdgSurface{surface->server, surface->id, xdg_surface};
  wl_resource_set_implementation(xdg_surface, &kXdgSurfaceImpl, object,
                                 XdgSurfaceResourceDestroyed);
  surface->xdg_surface = object;
}

void XdgSurfaceGetPopup(wl_client* client,
                        wl_resource* resource,
                        uint32_t id,
                        wl_resource* parent,
                        wl_resource* positioner) {
  // Menus and other popups are not arranged yet. The object is made and given
  // its configure, so the client can destroy it and does not wait for ever.
  wl_resource* popup = wl_resource_create(client, &xdg_popup_interface, 1, id);
  if (!popup) {
    wl_client_post_no_memory(client);
    return;
  }
  static const struct xdg_popup_interface kPopupImpl = {
      .destroy = [](wl_client*, wl_resource* popup_resource) {
        wl_resource_destroy(popup_resource);
      },
      .grab = [](wl_client*, wl_resource*, wl_resource*, uint32_t) {},
  };
  wl_resource_set_implementation(popup, &kPopupImpl, nullptr, nullptr);
  xdg_popup_send_configure(popup, 0, 0, 0, 0);
}

// xdg_toplevel.
void ToplevelDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void ToplevelSetString(wl_client*, wl_resource*, const char*) {}

void ToplevelSetParent(wl_client*, wl_resource*, wl_resource*) {}

void ToplevelShowWindowMenu(wl_client*,
                            wl_resource*,
                            wl_resource*,
                            uint32_t,
                            int32_t,
                            int32_t) {}

void ToplevelMove(wl_client*, wl_resource*, wl_resource*, uint32_t) {}

void ToplevelResize(wl_client*,
                    wl_resource*,
                    wl_resource*,
                    uint32_t,
                    uint32_t) {}

void ToplevelSetSize(wl_client*, wl_resource*, int32_t, int32_t) {}

void ToplevelSetFlag(wl_client*, wl_resource*) {}

void ToplevelUnsetFlag(wl_client*, wl_resource*) {}

void ToplevelSetMinimized(wl_client*, wl_resource*) {}

const struct xdg_toplevel_interface kToplevelImpl = {
    .destroy = ToplevelDestroy,
    .set_parent = ToplevelSetParent,
    .set_title = ToplevelSetString,
    .set_app_id = ToplevelSetString,
    .show_window_menu = ToplevelShowWindowMenu,
    .move = ToplevelMove,
    .resize = ToplevelResize,
    .set_max_size = ToplevelSetSize,
    .set_min_size = ToplevelSetSize,
    .set_maximized = ToplevelSetFlag,
    .unset_maximized = ToplevelUnsetFlag,
    .set_fullscreen = [](wl_client*, wl_resource*, wl_resource*) {},
    .unset_fullscreen = ToplevelUnsetFlag,
    .set_minimized = ToplevelSetMinimized,
};

void XdgToplevelResourceDestroyed(wl_resource* resource) {
  auto* object = static_cast<XdgToplevel*>(wl_resource_get_user_data(resource));
  if (!object) {
    return;
  }
  object->server->ForgetXdgToplevel(object->surface_id);
  delete object;
}

void XdgSurfaceGetToplevel(wl_client* client,
                           wl_resource* resource,
                           uint32_t id) {
  auto* xdg_surface =
      static_cast<XdgSurface*>(wl_resource_get_user_data(resource));
  if (!xdg_surface) {
    return;
  }
  wl_resource* toplevel = wl_resource_create(
      client, &xdg_toplevel_interface, ClampVersion(resource, kXdgShellVersion),
      id);
  if (!toplevel) {
    wl_client_post_no_memory(client);
    return;
  }
  auto* object =
      new XdgToplevel{xdg_surface->server, xdg_surface->surface_id, toplevel};
  wl_resource_set_implementation(toplevel, &kToplevelImpl, object,
                                 XdgToplevelResourceDestroyed);
  if (Surface* surface =
          xdg_surface->server->FindSurface(xdg_surface->surface_id)) {
    surface->xdg_toplevel = object;
  }

  // The client draws nothing until it has a configure. Size 0x0 lets it choose
  // its own size; LDE resizes the window to the buffer the client sends.
  wl_array states;
  wl_array_init(&states);
  xdg_toplevel_send_configure(toplevel, 0, 0, &states);
  wl_array_release(&states);
  xdg_surface_send_configure(
      resource, wl_display_next_serial(xdg_surface->server->display()));
}

const struct xdg_wm_base_interface kWmBaseImpl = {
    .destroy = WmBaseDestroy,
    .create_positioner = WmBaseCreatePositioner,
    .get_xdg_surface = WmBaseGetXdgSurface,
    .pong = WmBasePong,
};

void BindWmBase(wl_client* client, void*, uint32_t version, uint32_t id) {
  wl_resource* resource = wl_resource_create(
      client, &xdg_wm_base_interface, std::min(version, kXdgShellVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kWmBaseImpl, nullptr, nullptr);
}

void BindCompositor(wl_client* client,
                    void* data,
                    uint32_t version,
                    uint32_t id) {
  auto* server = static_cast<Server*>(data);
  wl_resource* resource = wl_resource_create(
      client, &wl_compositor_interface, std::min(version, kCompositorVersion),
      id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kCompositorImpl, server, nullptr);
}

void BindSubcompositor(wl_client* client,
                       void*,
                       uint32_t version,
                       uint32_t id) {
  wl_resource* resource = wl_resource_create(
      client, &wl_subcompositor_interface,
      std::min(version, kSubcompositorVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kSubcompositorImpl, nullptr,
                                 nullptr);
}

}  // namespace

LdeWaylandServer::Server::Server(LdeWaylandServer::FrameCallback on_frame,
                                 LdeWaylandServer::ClosedCallback on_closed)
    : on_frame_(std::move(on_frame)),
      on_closed_(std::move(on_closed)),
      ui_runner_(base::SequencedTaskRunner::GetCurrentDefault()) {}

LdeWaylandServer::Server::~Server() {
  Shutdown();
}

bool LdeWaylandServer::Server::Start(const std::string& socket_name,
                                     const gfx::Size& output_size) {
  output_size_ = output_size;

  const char* runtime_dir = getenv("XDG_RUNTIME_DIR");
  if (!runtime_dir || !runtime_dir[0]) {
    LOG(ERROR) << "XDG_RUNTIME_DIR is not set, so there is no place for a "
                  "Wayland socket.";
    return false;
  }

  display_ = wl_display_create();
  if (!display_) {
    LOG(ERROR) << "wl_display_create() failed.";
    return false;
  }

  // libwayland publishes the socket, so a client reaches the server with
  // WAYLAND_DISPLAY=<name>, which is the same variable Ozone's Wayland platform
  // reads.
  if (socket_name.empty()) {
    const char* name = wl_display_add_socket_auto(display_);
    if (!name) {
      LOG(ERROR) << "Could not add a Wayland socket: no free name.";
      Shutdown();
      return false;
    }
    socket_name_ = name;
  } else if (wl_display_add_socket(display_, socket_name.c_str()) != 0) {
    LOG(ERROR) << "Could not add the Wayland socket \"" << socket_name << "\".";
    Shutdown();
    return false;
  } else {
    socket_name_ = socket_name;
  }

  if (wl_display_init_shm(display_) != 0) {
    LOG(ERROR) << "wl_display_init_shm() failed.";
    Shutdown();
    return false;
  }

  wl_global_create(display_, &wl_compositor_interface, kCompositorVersion, this,
                   BindCompositor);
  wl_global_create(display_, &wl_subcompositor_interface,
                   kSubcompositorVersion, this, BindSubcompositor);
  wl_global_create(display_, &wl_output_interface, kOutputVersion, this,
                   BindOutput);
  wl_global_create(display_, &wl_seat_interface, kSeatVersion, this, BindSeat);
  wl_global_create(display_, &xdg_wm_base_interface, kXdgShellVersion, this,
                   BindWmBase);
  return true;
}

void LdeWaylandServer::Server::Run(const std::atomic<bool>* running) {
  wl_event_loop* event_loop = wl_display_get_event_loop(display_);
  while (running->load()) {
    // A timeout instead of wl_event_loop_dispatch(loop, -1): Stop() then only
    // sets a flag, and libwayland is never used from two threads.
    wl_event_loop_dispatch(event_loop, 50);
    wl_display_flush_clients(display_);
  }
}

void LdeWaylandServer::Server::Shutdown() {
  if (!display_) {
    return;
  }
  // Destroys every client resource, so the surface destructors run here, on the
  // thread that called Stop().
  wl_display_destroy_clients(display_);
  wl_display_destroy(display_);
  display_ = nullptr;
  surfaces_.clear();
}

void LdeWaylandServer::Server::CreateSurface(wl_client* client,
                                             uint32_t version,
                                             uint32_t id) {
  auto surface = std::make_unique<Surface>();
  surface->server = this;
  surface->id = next_surface_id_++;

  wl_resource* resource = wl_resource_create(
      client, &wl_surface_interface, std::min(version, kCompositorVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  surface->resource = resource;
  wl_resource_set_implementation(
      resource, &kSurfaceImpl, surface.get(), [](wl_resource* resource) {
        auto* destroyed = SurfaceOf(resource);
        if (destroyed) {
          destroyed->server->DestroySurface(destroyed);
        }
      });

  surfaces_[surface->id] = std::move(surface);
}

void LdeWaylandServer::Server::DestroySurface(Surface* surface) {
  // Callbacks that were asked for but never answered belong to this surface.
  for (wl_resource* callback : surface->callbacks) {
    wl_resource_set_user_data(callback, nullptr);
    wl_resource_destroy(callback);
  }
  surface->callbacks.clear();

  if (surface->xdg_toplevel) {
    wl_resource_destroy(surface->xdg_toplevel->resource);
  }
  if (surface->xdg_surface) {
    wl_resource_destroy(surface->xdg_surface->resource);
  }

  const uint32_t id = surface->id;
  surfaces_.erase(id);
  PostClosed(id);
}

void LdeWaylandServer::Server::CommitSurface(Surface* surface) {
  if (surface->has_frame) {
    LdeWaylandServer::Frame frame;
    frame.surface_id = surface->id;
    frame.size = surface->frame_size;
    frame.opaque = surface->frame_opaque;
    frame.pixels = std::move(surface->frame_pixels);
    surface->has_frame = false;
    surface->frame_pixels.clear();
    PostFrame(std::move(frame));
  }

  // Frame callbacks run once the picture is on its way to the UI thread, which
  // is the earliest this compositor can answer for the frame.
  while (!surface->callbacks.empty()) {
    wl_resource* callback = surface->callbacks.back();
    surface->callbacks.pop_back();
    wl_callback_send_done(callback, NowInMilliseconds());
    wl_resource_set_user_data(callback, nullptr);
    wl_resource_destroy(callback);
  }
}

void LdeWaylandServer::Server::ForgetCallback(uint32_t surface_id,
                                              wl_resource* callback) {
  Surface* surface = FindSurface(surface_id);
  if (!surface) {
    return;
  }
  auto it = std::find(surface->callbacks.begin(), surface->callbacks.end(),
                      callback);
  if (it != surface->callbacks.end()) {
    surface->callbacks.erase(it);
  }
}

void LdeWaylandServer::Server::ForgetXdgSurface(uint32_t id) {
  Surface* surface = FindSurface(id);
  if (surface) {
    surface->xdg_surface = nullptr;
  }
}

void LdeWaylandServer::Server::ForgetXdgToplevel(uint32_t id) {
  Surface* surface = FindSurface(id);
  if (surface) {
    surface->xdg_toplevel = nullptr;
  }
}

Surface* LdeWaylandServer::Server::FindSurface(uint32_t id) {
  auto it = surfaces_.find(id);
  return it == surfaces_.end() ? nullptr : it->second.get();
}

void LdeWaylandServer::Server::PostFrame(LdeWaylandServer::Frame frame) {
  ui_runner_->PostTask(
      FROM_HERE, base::BindOnce(&DeliverFrame, on_frame_, std::move(frame)));
}

void LdeWaylandServer::Server::PostClosed(uint32_t surface_id) {
  ui_runner_->PostTask(
      FROM_HERE, base::BindOnce(&DeliverClose, on_closed_, surface_id));
}

LdeWaylandServer::LdeWaylandServer(FrameCallback on_frame,
                                   ClosedCallback on_closed)
    : server_(std::make_unique<Server>(std::move(on_frame),
                                       std::move(on_closed))) {}

LdeWaylandServer::~LdeWaylandServer() {
  Stop();
}

bool LdeWaylandServer::Start(const std::string& socket_name,
                             const gfx::Size& output_size) {
  if (thread_.joinable()) {
    return false;
  }
  if (!server_->Start(socket_name, output_size)) {
    return false;
  }
  socket_name_ = server_->socket_name();
  running_.store(true);
  thread_ = std::thread(&Server::Run, server_.get(), &running_);
  return true;
}

void LdeWaylandServer::Stop() {
  if (!server_) {
    return;
  }
  running_.store(false);
  if (thread_.joinable()) {
    thread_.join();
  }
  // Only now is the display quiet: no other thread reads it.
  server_->Shutdown();
  server_.reset();
  socket_name_.clear();
}

}  // namespace kibaos
