// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_wayland_server.h"

#include <fcntl.h>
#include <linux/input.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <wayland-server.h>
#include <linux-dmabuf-unstable-v1-server-protocol.h>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "lumen/wayland/lde_dmabuf.h"
#include "lumen/wayland/lde_drm_output.h"
#include "lumen/wayland/lde_input.h"
#include "ui/base/buildflags.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "xdg-shell-server-protocol.h"

#if BUILDFLAG(USE_XKBCOMMON)
#include <xkbcommon/xkbcommon.h>
#endif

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
// Version 3 ships the format/modifier events and create_immed, and stops
// before the v4 feedback objects this server does not implement.
constexpr uint32_t kLinuxDmabufVersion = 3;

// DRM_FORMAT_ARGB8888 and DRM_FORMAT_XRGB8888 (fourcc 'AR24' and 'XR24').
constexpr uint32_t kDrmFormatArgb8888 = 0x34325241u;
constexpr uint32_t kDrmFormatXrgb8888 = 0x34325258u;

// 60 Hz, in the millihertz wl_output.mode wants.
constexpr int32_t kOutputRefreshMilliHz = 60000;

// Cascade step for toplevels that do not fill the whole output, in pixels.
constexpr int kCascadeOffsetPx = 32;
constexpr int kMaxCascadeSteps = 8;

// XRGB8888 background of the server-composed desktop (B, G, R, X bytes).
constexpr uint32_t kBackgroundPixel = 0xFF202020u;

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

  bool Start(const std::string& socket_name,
             const gfx::Size& output_size,
             const LdeWaylandServer::OutputOptions& options);
  void Run(const std::atomic<bool>* running);
  void Shutdown();

  const std::string& socket_name() const { return socket_name_; }
  wl_display* display() { return display_; }
  const gfx::Size& output_size() const { return output_size_; }
  int32_t refresh_milli_hz() const { return refresh_milli_hz_; }

  void CreateSurface(wl_client* client, uint32_t version, uint32_t id);
  void DestroySurface(Surface* surface);
  void CommitSurface(Surface* surface);
  void ForgetCallback(uint32_t surface_id, wl_resource* callback);
  Surface* FindSurface(uint32_t id);
  void ForgetXdgSurface(uint32_t id);
  void ForgetXdgToplevel(uint32_t id);

  // Seat resources. Pointer and keyboard events go to the resources of the
  // focused surface's client.
  uint32_t seat_capabilities() const;
  void AddPointerResource(wl_resource* resource);
  void AddKeyboardResource(wl_resource* resource);
  void AddTouchResource(wl_resource* resource);
  void RemoveDeviceResource(wl_resource* resource);
  void SendKeymap(wl_resource* keyboard);

  // Input callbacks, run on the server thread when /dev/input has events.
  void OnPointerMotion(double dx, double dy);
  void OnPointerButton(uint32_t button, bool pressed);
  void OnPointerAxis(uint32_t axis, double value);
  void OnKey(uint32_t key, bool pressed);

  void PostFrame(LdeWaylandServer::Frame frame);
  void PostClosed(uint32_t surface_id);

 private:
  static int OnDrmEvent(int fd, uint32_t mask, void* data);
  static int OnInputEvent(int fd, uint32_t mask, void* data);

  void InitKeymap();
  void UpdatePointerFocus();
  void SetKeyboardFocus(Surface* surface);
  void UpdateModifiers(uint32_t key, bool pressed);
  Surface* SurfaceAt(double x, double y) const;
  void MarkOutputDirty();
  void PresentOutputIfReady();
  void ComposeOutput();
  void DrawCursor(uint8_t* dst, int width, int height, int stride);

  wl_display* display_ = nullptr;
  std::string socket_name_;
  gfx::Size output_size_;
  int32_t refresh_milli_hz_ = 60000;
  uint32_t next_surface_id_ = 1;

  std::map<uint32_t, std::unique_ptr<Surface>> surfaces_;

  LdeWaylandServer::FrameCallback on_frame_;
  LdeWaylandServer::ClosedCallback on_closed_;
  scoped_refptr<base::SequencedTaskRunner> ui_runner_;

  // Server-owned output and seat input (OutputOptions::use_drm). Null in the
  // socket-only role, where another compositor owns the display and the seat.
  std::unique_ptr<LdeDrmOutput> drm_;
  std::unique_ptr<LdeInput> input_;
  wl_event_source* drm_event_source_ = nullptr;
  std::vector<wl_event_source*> input_event_sources_;
  bool output_dirty_ = false;
  bool shutting_down_ = false;
  uint64_t next_map_order_ = 0;
  int next_cascade_step_ = 0;

  std::vector<wl_resource*> pointers_;
  std::vector<wl_resource*> keyboards_;
  std::vector<wl_resource*> touches_;

  std::string keymap_text_;
  double pointer_x_ = 0;
  double pointer_y_ = 0;
  Surface* pointer_surface_ = nullptr;
  Surface* keyboard_surface_ = nullptr;
  std::set<uint32_t> pressed_keys_;
  uint32_t modifiers_depressed_ = 0;
  uint32_t modifiers_locked_ = 0;
};

using Server = LdeWaylandServer::Server;

// A client surface. Owned by Server::surfaces_ and destroyed when the client
// destroys its wl_surface.
struct Surface {
  Server* server = nullptr;
  wl_client* client = nullptr;
  uint32_t id = 0;
  wl_resource* resource = nullptr;
  wl_resource* pending_buffer = nullptr;
  XdgSurface* xdg_surface = nullptr;
  XdgToplevel* xdg_toplevel = nullptr;
  std::vector<wl_resource*> callbacks;

  // A picture attached since the last commit, copied at attach time so no
  // buffer resource is kept alive between requests.
  bool has_frame = false;
  gfx::Size frame_size;
  bool frame_opaque = false;
  std::vector<uint8_t> frame_pixels;

  // The last committed picture: what a wl_shm client showed last. The server
  // keeps it when it draws the output itself, so it can compose the desktop
  // without waiting for the client to attach the buffer again.
  bool has_committed_frame = false;
  gfx::Size committed_size;
  bool committed_opaque = false;
  std::vector<uint8_t> committed_pixels;

  // Placement in output coordinates, assigned when the surface's toplevel
  // first commits a buffer.
  bool mapped = false;
  gfx::Point origin;
  uint64_t map_order = 0;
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

bool PointInSurface(const Surface& surface, double x, double y) {
  if (!surface.mapped || surface.xdg_toplevel == nullptr) {
    return false;
  }
  return x >= surface.origin.x() &&
         x < surface.origin.x() + surface.committed_size.width() &&
         y >= surface.origin.y() &&
         y < surface.origin.y() + surface.committed_size.height();
}

// Copies |surface|'s committed picture into |dst| at its origin, clipped to the
// output. Opaque XRGB surfaces are copied row by row; ARGB surfaces are
// premultiplied, as Wayland defines them, and are blended over the destination.
void BlitSurface(uint8_t* dst,
                 int dst_width,
                 int dst_height,
                 int dst_stride,
                 const Surface& surface) {
  const int width = surface.committed_size.width();
  const int height = surface.committed_size.height();
  if (width <= 0 || height <= 0 ||
      surface.committed_pixels.size() <
          static_cast<size_t>(width) * height * 4) {
    return;
  }
  const int x0 = std::max(0, -surface.origin.x());
  const int x1 = std::min(width, dst_width - surface.origin.x());
  const int y0 = std::max(0, -surface.origin.y());
  const int y1 = std::min(height, dst_height - surface.origin.y());
  if (x1 <= x0 || y1 <= y0) {
    return;
  }

  const uint8_t* src = surface.committed_pixels.data();
  const size_t src_stride = static_cast<size_t>(width) * 4;
  if (surface.committed_opaque) {
    const size_t row_bytes = static_cast<size_t>(x1 - x0) * 4;
    for (int y = y0; y < y1; ++y) {
      memcpy(dst +
                 static_cast<size_t>(surface.origin.y() + y) * dst_stride +
                 static_cast<size_t>(surface.origin.x() + x0) * 4,
             src + static_cast<size_t>(y) * src_stride +
                 static_cast<size_t>(x0) * 4,
             row_bytes);
    }
    return;
  }

  for (int y = y0; y < y1; ++y) {
    const uint8_t* src_row = src + static_cast<size_t>(y) * src_stride;
    uint8_t* dst_row = dst +
                       static_cast<size_t>(surface.origin.y() + y) * dst_stride +
                       static_cast<size_t>(surface.origin.x()) * 4;
    for (int x = x0; x < x1; ++x) {
      const uint8_t* s = src_row + static_cast<size_t>(x) * 4;
      const uint32_t alpha = s[3];
      if (alpha == 0) {
        continue;
      }
      uint8_t* d = dst_row + static_cast<size_t>(x) * 4;
      if (alpha == 255) {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = 0xFF;
        continue;
      }
      const uint32_t inverse = 255 - alpha;
      d[0] = static_cast<uint8_t>(
          std::min(255u, static_cast<uint32_t>(s[0]) +
                             (static_cast<uint32_t>(d[0]) * inverse + 127) / 255));
      d[1] = static_cast<uint8_t>(
          std::min(255u, static_cast<uint32_t>(s[1]) +
                             (static_cast<uint32_t>(d[1]) * inverse + 127) / 255));
      d[2] = static_cast<uint8_t>(
          std::min(255u, static_cast<uint32_t>(s[2]) +
                             (static_cast<uint32_t>(d[2]) * inverse + 127) / 255));
      d[3] = 0xFF;
    }
  }
}

// zwp_linux_dmabuf_v1 (v3). LDE composes in software, so it reads single-plane
// linear ARGB8888/XRGB8888 dmabufs on the CPU and copies them into the
// surface's frame exactly as it does for wl_shm. A buffer it cannot read is
// still made as a wl_buffer, so the client gets a release instead of a broken
// connection.
struct DmabufBuffer {
  LdeDmabuf image;
};

void DmabufBufferDestroyed(wl_resource* resource) {
  delete static_cast<DmabufBuffer*>(wl_resource_get_user_data(resource));
}

const struct wl_buffer_interface kDmabufBufferImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
};

struct LinuxPlaneParams {
  int fd = -1;
  uint32_t offset = 0;
  uint32_t stride = 0;
  uint64_t modifier = 0;
  bool present = false;
};

struct LinuxBufferParams {
  LinuxPlaneParams planes[LdeDmabuf::kMaxPlanes];
  bool used = false;
};

void ParamsResourceDestroyed(wl_resource* resource) {
  auto* params =
      static_cast<LinuxBufferParams*>(wl_resource_get_user_data(resource));
  if (!params) {
    return;
  }
  for (LinuxPlaneParams& plane : params->planes) {
    if (plane.fd >= 0) {
      close(plane.fd);
    }
  }
  delete params;
}

bool ImportDmabufParams(const LinuxBufferParams& params,
                        int32_t width,
                        int32_t height,
                        uint32_t format,
                        uint32_t flags,
                        LdeDmabuf* image) {
  int plane_count = 0;
  for (const LinuxPlaneParams& plane : params.planes) {
    if (plane.present) {
      ++plane_count;
    }
  }
  if (!params.planes[0].present || plane_count != 1) {
    LOG(WARNING) << "linux-dmabuf: expected one plane, got " << plane_count
                 << "; LDE reads single-plane buffers only.";
    return false;
  }
  const LinuxPlaneParams& plane = params.planes[0];
  if (!image->AddPlane(plane.fd, 0, plane.offset, plane.stride,
                       plane.modifier)) {
    return false;
  }
  return image->Import(width, height, format, flags);
}

void ParamsDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void ParamsAdd(wl_client* client,
               wl_resource* resource,
               int32_t fd,
               uint32_t plane_idx,
               uint32_t offset,
               uint32_t stride,
               uint32_t modifier_hi,
               uint32_t modifier_lo) {
  auto* params =
      static_cast<LinuxBufferParams*>(wl_resource_get_user_data(resource));
  if (!params) {
    return;
  }
  if (params->used) {
    wl_resource_post_error(
        resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
        "zwp_linux_buffer_params_v1.add after create");
    return;
  }
  if (plane_idx >= LdeDmabuf::kMaxPlanes) {
    wl_resource_post_error(resource,
                           ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX,
                           "plane index out of range");
    return;
  }
  LinuxPlaneParams& plane = params->planes[plane_idx];
  if (plane.present) {
    wl_resource_post_error(resource,
                           ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_SET,
                           "plane index was already set");
    return;
  }
  const int copy = fcntl(fd, F_DUPFD_CLOEXEC, 0);
  if (copy < 0) {
    PLOG(ERROR) << "linux-dmabuf: could not duplicate the plane fd.";
    wl_client_post_no_memory(client);
    return;
  }
  plane.fd = copy;
  plane.offset = offset;
  plane.stride = stride;
  plane.modifier = (static_cast<uint64_t>(modifier_hi) << 32) | modifier_lo;
  plane.present = true;
}

void ParamsCreate(wl_client* client,
                  wl_resource* resource,
                  int32_t width,
                  int32_t height,
                  uint32_t format,
                  uint32_t flags) {
  auto* params =
      static_cast<LinuxBufferParams*>(wl_resource_get_user_data(resource));
  if (!params) {
    return;
  }
  if (params->used) {
    wl_resource_post_error(resource,
                           ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
                           "zwp_linux_buffer_params_v1.create after create");
    return;
  }
  params->used = true;
  auto buffer = std::make_unique<DmabufBuffer>();
  if (!ImportDmabufParams(*params, width, height, format, flags,
                          &buffer->image)) {
    zwp_linux_buffer_params_v1_send_failed(resource);
    return;
  }
  // The created event carries a new object id, which the server allocates.
  wl_resource* buffer_resource =
      wl_resource_create(client, &wl_buffer_interface, 1, 0);
  if (!buffer_resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(buffer_resource, &kDmabufBufferImpl,
                                 buffer.release(), DmabufBufferDestroyed);
  zwp_linux_buffer_params_v1_send_created(resource, buffer_resource);
}

void ParamsCreateImmed(wl_client* client,
                       wl_resource* resource,
                       uint32_t buffer_id,
                       int32_t width,
                       int32_t height,
                       uint32_t format,
                       uint32_t flags) {
  auto* params =
      static_cast<LinuxBufferParams*>(wl_resource_get_user_data(resource));
  if (!params) {
    return;
  }
  if (params->used) {
    wl_resource_post_error(
        resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
        "zwp_linux_buffer_params_v1.create_immed after create");
    return;
  }
  params->used = true;
  wl_resource* buffer_resource =
      wl_resource_create(client, &wl_buffer_interface, 1, buffer_id);
  if (!buffer_resource) {
    wl_client_post_no_memory(client);
    return;
  }
  auto buffer = std::make_unique<DmabufBuffer>();
  const bool ok = ImportDmabufParams(*params, width, height, format, flags,
                                     &buffer->image);
  wl_resource_set_implementation(buffer_resource, &kDmabufBufferImpl,
                                 buffer.release(), DmabufBufferDestroyed);
  if (!ok) {
    // The protocol lets a failed create_immed make an invalid wl_buffer and
    // report the reason with a failed event; the client stays connected.
    zwp_linux_buffer_params_v1_send_failed(resource);
  }
}

const struct zwp_linux_buffer_params_v1_interface kLinuxBufferParamsImpl = {
    .destroy = ParamsDestroy,
    .add = ParamsAdd,
    .create = ParamsCreate,
    .create_immed = ParamsCreateImmed,
};

void LinuxDmabufDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void LinuxDmabufCreateParams(wl_client* client,
                             wl_resource* resource,
                             uint32_t id) {
  wl_resource* params_resource = wl_resource_create(
      client, &zwp_linux_buffer_params_v1_interface,
      ClampVersion(resource, kLinuxDmabufVersion), id);
  if (!params_resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(params_resource, &kLinuxBufferParamsImpl,
                                 new LinuxBufferParams(),
                                 ParamsResourceDestroyed);
}

const struct zwp_linux_dmabuf_v1_interface kLinuxDmabufImpl = {
    .destroy = LinuxDmabufDestroy,
    .create_params = LinuxDmabufCreateParams,
};

void BindLinuxDmabuf(wl_client* client,
                     void*,
                     uint32_t version,
                     uint32_t id) {
  wl_resource* resource = wl_resource_create(
      client, &zwp_linux_dmabuf_v1_interface,
      std::min(version, kLinuxDmabufVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kLinuxDmabufImpl, nullptr,
                                 nullptr);
  const bool send_modifiers = wl_resource_get_version(resource) >=
                              ZWP_LINUX_DMABUF_V1_MODIFIER_SINCE_VERSION;
  const uint32_t formats[] = {kDrmFormatArgb8888, kDrmFormatXrgb8888};
  for (uint32_t format : formats) {
    zwp_linux_dmabuf_v1_send_format(resource, format);
    if (send_modifiers) {
      // Only DRM_FORMAT_MOD_LINEAR can be read by software composition.
      constexpr uint64_t kLinearModifier = 0;
      zwp_linux_dmabuf_v1_send_modifier(
          resource, format, static_cast<uint32_t>(kLinearModifier >> 32),
          static_cast<uint32_t>(kLinearModifier & 0xffffffffu));
    }
  }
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
    if (wl_resource_instance_of(buffer, &wl_buffer_interface,
                               &kDmabufBufferImpl)) {
      auto* dmabuf =
          static_cast<DmabufBuffer*>(wl_resource_get_user_data(buffer));
      if (dmabuf && dmabuf->image.is_imported()) {
        std::vector<uint8_t> pixels;
        if (dmabuf->image.CopyPixels(&pixels)) {
          surface->frame_size = dmabuf->image.size();
          surface->frame_opaque = dmabuf->image.opaque();
          surface->frame_pixels = std::move(pixels);
          surface->has_frame = true;
        } else {
          LOG(WARNING) << "Surface " << surface->id
                       << " attached a dmabuf whose pixels could not be read.";
        }
      }
      // Like wl_shm, the picture was copied into the surface's own frame, so
      // the client gets its buffer back at once.
      wl_buffer_send_release(buffer);
      return;
    }
    // Some other wl_buffer: the server cannot read its pixels. The buffer is
    // released at once so the client can send the next one.
    LOG(WARNING) << "Surface " << surface->id
                 << " attached a buffer LDE cannot read (not wl_shm or "
                    "linear linux-dmabuf).";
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
                      size.width(), size.height(), server->refresh_milli_hz());
  if (wl_resource_get_version(resource) >= WL_OUTPUT_SCALE_SINCE_VERSION) {
    wl_output_send_scale(resource, 1);
  }
  if (wl_resource_get_version(resource) >= WL_OUTPUT_DONE_SINCE_VERSION) {
    wl_output_send_done(resource);
  }
}

// wl_seat and its devices. The seat announces what the server's input has:
// nothing when LDE is only a client of another compositor, or pointer and
// keyboard when the server owns the seat (OutputOptions::use_drm).
void SeatRelease(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void DeviceResourceDestroyed(wl_resource* resource) {
  auto* server = static_cast<Server*>(wl_resource_get_user_data(resource));
  if (server) {
    server->RemoveDeviceResource(resource);
  }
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
  Server* server = ServerOf(resource);
  wl_resource* pointer = wl_resource_create(
      client, &wl_pointer_interface, ClampVersion(resource, kSeatVersion), id);
  if (!pointer) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(pointer, &kPointerImpl, server,
                                 DeviceResourceDestroyed);
  server->AddPointerResource(pointer);
}

void SeatGetKeyboard(wl_client* client, wl_resource* resource, uint32_t id) {
  Server* server = ServerOf(resource);
  wl_resource* keyboard =
      wl_resource_create(client, &wl_keyboard_interface,
                         ClampVersion(resource, kSeatVersion), id);
  if (!keyboard) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(keyboard, &kKeyboardImpl, server,
                                 DeviceResourceDestroyed);
  server->AddKeyboardResource(keyboard);
  // A client waits for the keymap before it turns key events into keys.
  server->SendKeymap(keyboard);
}

void SeatGetTouch(wl_client* client, wl_resource* resource, uint32_t id) {
  Server* server = ServerOf(resource);
  wl_resource* touch = wl_resource_create(
      client, &wl_touch_interface, ClampVersion(resource, kSeatVersion), id);
  if (!touch) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(touch, &kTouchImpl, server,
                                 DeviceResourceDestroyed);
  server->AddTouchResource(touch);
}

const struct wl_seat_interface kSeatImpl = {
    .get_pointer = SeatGetPointer,
    .get_keyboard = SeatGetKeyboard,
    .get_touch = SeatGetTouch,
    .release = SeatRelease,
};

void BindSeat(wl_client* client, void* data, uint32_t version, uint32_t id) {
  auto* server = static_cast<Server*>(data);
  wl_resource* resource = wl_resource_create(
      client, &wl_seat_interface, std::min(version, kSeatVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kSeatImpl, server, nullptr);
  wl_seat_send_capabilities(resource, server->seat_capabilities());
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

bool LdeWaylandServer::Server::Start(
    const std::string& socket_name,
    const gfx::Size& output_size,
    const LdeWaylandServer::OutputOptions& options) {
  shutting_down_ = false;
  // Own the display first: with use_drm the mode of the output decides the size
  // the wl_output global reports.
  if (options.use_drm) {
    drm_ = std::make_unique<LdeDrmOutput>();
    if (!drm_->Start(options.drm_device)) {
      LOG(ERROR) << "LDE could not set up a DRM/KMS output"
                 << (options.drm_device.empty()
                         ? std::string()
                         : " on " + options.drm_device)
                 << "; the session cannot own the display.";
      drm_.reset();
      return false;
    }
    output_size_ = drm_->size();
    refresh_milli_hz_ = drm_->refresh_milli_hz();
  } else {
    output_size_ = output_size;
    refresh_milli_hz_ = kOutputRefreshMilliHz;
  }

  const char* runtime_dir = getenv("XDG_RUNTIME_DIR");
  if (!runtime_dir || !runtime_dir[0]) {
    LOG(ERROR) << "XDG_RUNTIME_DIR is not set, so there is no place for a "
                  "Wayland socket.";
    Shutdown();
    return false;
  }

  display_ = wl_display_create();
  if (!display_) {
    LOG(ERROR) << "wl_display_create() failed.";
    Shutdown();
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
  wl_global_create(display_, &zwp_linux_dmabuf_v1_interface,
                   kLinuxDmabufVersion, this, BindLinuxDmabuf);

  wl_event_loop* event_loop = wl_display_get_event_loop(display_);

  if (drm_) {
    drm_event_source_ = wl_event_loop_add_fd(
        event_loop, drm_->fd(), WL_EVENT_READABLE, &Server::OnDrmEvent, this);
    if (!drm_event_source_) {
      LOG(ERROR) << "Could not watch the DRM device in the Wayland loop.";
      Shutdown();
      return false;
    }
  }

  if (options.use_drm && options.forward_input) {
    input_ = std::make_unique<LdeInput>();
    LdeInput::Callbacks callbacks;
    callbacks.on_pointer_motion =
        base::BindRepeating(&Server::OnPointerMotion, base::Unretained(this));
    callbacks.on_pointer_button =
        base::BindRepeating(&Server::OnPointerButton, base::Unretained(this));
    callbacks.on_pointer_axis =
        base::BindRepeating(&Server::OnPointerAxis, base::Unretained(this));
    callbacks.on_key =
        base::BindRepeating(&Server::OnKey, base::Unretained(this));
    if (input_->Start(std::move(callbacks))) {
      for (int fd : input_->fds()) {
        wl_event_source* source = wl_event_loop_add_fd(
            event_loop, fd, WL_EVENT_READABLE, &Server::OnInputEvent, this);
        if (source) {
          input_event_sources_.push_back(source);
        }
      }
      pointer_x_ = output_size_.width() / 2.0;
      pointer_y_ = output_size_.height() / 2.0;
      InitKeymap();
      LOG(INFO) << "Seat reads " << input_->fds().size()
                << " input device(s): keyboard "
                << (input_->has_keyboard() ? "yes" : "no") << ", pointer "
                << (input_->has_pointer() ? "yes" : "no") << ".";
    } else {
      input_.reset();
    }
  }

  // Paint the background at once, so the screen is not left with the previous
  // mode's pixels until the first client commits.
  if (drm_) {
    MarkOutputDirty();
  }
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
  shutting_down_ = true;
  for (wl_event_source* source : input_event_sources_) {
    wl_event_source_remove(source);
  }
  input_event_sources_.clear();
  if (drm_event_source_) {
    wl_event_source_remove(drm_event_source_);
    drm_event_source_ = nullptr;
  }
  input_.reset();

  if (display_) {
    // Destroys every client resource, so the surface destructors run here, on
    // the thread that called Stop().
    wl_display_destroy_clients(display_);
    wl_display_destroy(display_);
    display_ = nullptr;
  }
  surfaces_.clear();
  pointers_.clear();
  keyboards_.clear();
  touches_.clear();
  pointer_surface_ = nullptr;
  keyboard_surface_ = nullptr;
  pressed_keys_.clear();
  keymap_text_.clear();
  output_dirty_ = false;

  if (drm_) {
    drm_->Stop();
    drm_.reset();
  }
  refresh_milli_hz_ = kOutputRefreshMilliHz;
  shutting_down_ = false;
}

void LdeWaylandServer::Server::CreateSurface(wl_client* client,
                                             uint32_t version,
                                             uint32_t id) {
  auto surface = std::make_unique<Surface>();
  surface->server = this;
  surface->client = client;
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
  const bool was_pointer_focus = pointer_surface_ == surface;
  const bool was_keyboard_focus = keyboard_surface_ == surface;
  surfaces_.erase(id);
  if (was_keyboard_focus) {
    keyboard_surface_ = nullptr;
  }
  if (was_pointer_focus) {
    pointer_surface_ = nullptr;
    UpdatePointerFocus();
  }
  if (drm_) {
    MarkOutputDirty();
  }
  PostClosed(id);
}

void LdeWaylandServer::Server::CommitSurface(Surface* surface) {
  if (surface->has_frame) {
    if (drm_) {
      // The server draws the output itself: keep the committed picture so the
      // desktop can be composed again at any time.
      surface->committed_size = surface->frame_size;
      surface->committed_opaque = surface->frame_opaque;
      surface->committed_pixels = std::move(surface->frame_pixels);
      surface->has_committed_frame = true;
      surface->has_frame = false;
      surface->frame_pixels.clear();

      if (surface->xdg_toplevel != nullptr && !surface->mapped) {
        surface->mapped = true;
        surface->map_order = ++next_map_order_;
        if (surface->committed_size != output_size_) {
          const int step = next_cascade_step_++ % kMaxCascadeSteps;
          surface->origin =
              gfx::Point(step * kCascadeOffsetPx, step * kCascadeOffsetPx);
        } else {
          surface->origin = gfx::Point(0, 0);
        }
        // The first toplevel to map is the desktop itself (LDE's own window
        // when the session is self-hosted), so it gets the keyboard focus.
        if (keyboard_surface_ == nullptr) {
          SetKeyboardFocus(surface);
        }
        UpdatePointerFocus();
      }
      MarkOutputDirty();
    } else {
      LdeWaylandServer::Frame frame;
      frame.surface_id = surface->id;
      frame.size = surface->frame_size;
      frame.opaque = surface->frame_opaque;
      frame.pixels = std::move(surface->frame_pixels);
      surface->has_frame = false;
      surface->frame_pixels.clear();
      PostFrame(std::move(frame));
    }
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
  if (on_frame_.is_null()) {
    return;
  }
  ui_runner_->PostTask(
      FROM_HERE, base::BindOnce(&DeliverFrame, on_frame_, std::move(frame)));
}

void LdeWaylandServer::Server::PostClosed(uint32_t surface_id) {
  if (on_closed_.is_null()) {
    return;
  }
  ui_runner_->PostTask(
      FROM_HERE, base::BindOnce(&DeliverClose, on_closed_, surface_id));
}

// static
int LdeWaylandServer::Server::OnDrmEvent(int fd, uint32_t mask, void* data) {
  auto* server = static_cast<Server*>(data);
  if (!server || !server->drm_) {
    return 0;
  }
  server->drm_->HandleEvents();
  server->PresentOutputIfReady();
  return 0;
}

// static
int LdeWaylandServer::Server::OnInputEvent(int fd, uint32_t mask, void* data) {
  auto* server = static_cast<Server*>(data);
  if (server && server->input_) {
    server->input_->ReadEvents(fd);
  }
  return 0;
}

uint32_t LdeWaylandServer::Server::seat_capabilities() const {
  if (!input_) {
    return 0;
  }
  uint32_t capabilities = 0;
  if (input_->has_pointer()) {
    capabilities |= WL_SEAT_CAPABILITY_POINTER;
  }
  if (input_->has_keyboard()) {
    capabilities |= WL_SEAT_CAPABILITY_KEYBOARD;
  }
  return capabilities;
}

void LdeWaylandServer::Server::AddPointerResource(wl_resource* resource) {
  pointers_.push_back(resource);
}

void LdeWaylandServer::Server::AddKeyboardResource(wl_resource* resource) {
  keyboards_.push_back(resource);
}

void LdeWaylandServer::Server::AddTouchResource(wl_resource* resource) {
  touches_.push_back(resource);
}

void LdeWaylandServer::Server::RemoveDeviceResource(wl_resource* resource) {
  auto remove = [resource](std::vector<wl_resource*>* list) {
    list->erase(std::remove(list->begin(), list->end(), resource), list->end());
  };
  remove(&pointers_);
  remove(&keyboards_);
  remove(&touches_);
}

void LdeWaylandServer::Server::InitKeymap() {
#if BUILDFLAG(USE_XKBCOMMON)
  xkb_context* context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (!context) {
    LOG(WARNING) << "Could not create an XKB context; no keymap is sent.";
    return;
  }
  xkb_keymap* keymap = xkb_keymap_new_from_names(
      context, /*names=*/nullptr, XKB_KEYMAP_COMPILE_NO_FLAGS);
  if (keymap) {
    char* text = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (text) {
      keymap_text_ = text;
      free(text);
    }
    xkb_keymap_unref(keymap);
  }
  xkb_context_unref(context);
  if (keymap_text_.empty()) {
    LOG(WARNING) << "Could not compile the default XKB keymap; Wayland clients "
                    "will not get keyboard input.";
  } else {
    LOG(INFO) << "Seat keymap: default XKB layout, " << keymap_text_.size()
              << " bytes.";
  }
#else
  LOG(WARNING) << "Built without xkbcommon; no keymap is sent to clients.";
#endif
}

void LdeWaylandServer::Server::SendKeymap(wl_resource* keyboard) {
  if (keymap_text_.empty()) {
    return;
  }
  const size_t size = keymap_text_.size() + 1;
  int fd = memfd_create("lde-keymap", MFD_CLOEXEC);
  if (fd < 0) {
    PLOG(WARNING) << "Could not create the keymap file.";
    return;
  }
  if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
    PLOG(WARNING) << "Could not size the keymap file.";
    close(fd);
    return;
  }
  void* data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    PLOG(WARNING) << "Could not map the keymap file.";
    close(fd);
    return;
  }
  memcpy(data, keymap_text_.c_str(), size);
  munmap(data, size);
  wl_keyboard_send_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                          static_cast<uint32_t>(size));
  close(fd);
}

Surface* LdeWaylandServer::Server::SurfaceAt(double x, double y) const {
  Surface* topmost = nullptr;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!PointInSurface(*surface, x, y)) {
      continue;
    }
    if (!topmost || surface->map_order > topmost->map_order) {
      topmost = surface;
    }
  }
  return topmost;
}

void LdeWaylandServer::Server::UpdatePointerFocus() {
  if (shutting_down_ || !display_) {
    return;
  }
  Surface* target = SurfaceAt(pointer_x_, pointer_y_);
  if (target == pointer_surface_) {
    return;
  }
  const uint32_t serial = wl_display_next_serial(display_);
  if (pointer_surface_) {
    wl_client* old_client = pointer_surface_->client;
    for (wl_resource* pointer : pointers_) {
      if (wl_resource_get_client(pointer) == old_client) {
        wl_pointer_send_leave(pointer, serial, pointer_surface_->resource);
      }
    }
  }
  pointer_surface_ = target;
  if (!pointer_surface_) {
    return;
  }
  wl_client* client = pointer_surface_->client;
  const wl_fixed_t sx =
      wl_fixed_from_double(pointer_x_ - pointer_surface_->origin.x());
  const wl_fixed_t sy =
      wl_fixed_from_double(pointer_y_ - pointer_surface_->origin.y());
  for (wl_resource* pointer : pointers_) {
    if (wl_resource_get_client(pointer) == client) {
      wl_pointer_send_enter(pointer, serial, pointer_surface_->resource, sx,
                            sy);
    }
  }
}

void LdeWaylandServer::Server::SetKeyboardFocus(Surface* surface) {
  if (shutting_down_ || !display_ || keyboard_surface_ == surface) {
    return;
  }
  if (keyboard_surface_) {
    const uint32_t serial = wl_display_next_serial(display_);
    wl_client* old_client = keyboard_surface_->client;
    for (wl_resource* keyboard : keyboards_) {
      if (wl_resource_get_client(keyboard) == old_client) {
        wl_keyboard_send_leave(keyboard, serial, keyboard_surface_->resource);
        wl_keyboard_send_modifiers(keyboard, serial, 0, 0, 0, 0);
      }
    }
  }
  keyboard_surface_ = surface;
  if (!keyboard_surface_) {
    return;
  }
  const uint32_t serial = wl_display_next_serial(display_);
  wl_array keys;
  wl_array_init(&keys);
  for (uint32_t key : pressed_keys_) {
    auto* slot = static_cast<uint32_t*>(wl_array_add(&keys, sizeof(uint32_t)));
    if (slot) {
      *slot = key;
    }
  }
  wl_client* client = keyboard_surface_->client;
  for (wl_resource* keyboard : keyboards_) {
    if (wl_resource_get_client(keyboard) == client) {
      wl_keyboard_send_enter(keyboard, serial, keyboard_surface_->resource,
                             &keys);
      wl_keyboard_send_modifiers(keyboard, serial, modifiers_depressed_, 0,
                                 modifiers_locked_, 0);
    }
  }
  wl_array_release(&keys);
}

void LdeWaylandServer::Server::UpdateModifiers(uint32_t key, bool pressed) {
  auto apply = [&](uint32_t key_code, uint32_t mask) {
    if (key != key_code) {
      return;
    }
    if (pressed) {
      modifiers_depressed_ |= mask;
    } else {
      modifiers_depressed_ &= ~mask;
    }
  };
  // XKB modifier masks: Shift, Lock, Control, Mod1 (Alt), Mod4 (Super).
  apply(KEY_LEFTSHIFT, 1u << 0);
  apply(KEY_RIGHTSHIFT, 1u << 0);
  apply(KEY_LEFTCTRL, 1u << 2);
  apply(KEY_RIGHTCTRL, 1u << 2);
  apply(KEY_LEFTALT, 1u << 3);
  apply(KEY_RIGHTALT, 1u << 3);
  apply(KEY_LEFTMETA, 1u << 6);
  apply(KEY_RIGHTMETA, 1u << 6);
  if (key == KEY_CAPSLOCK && pressed) {
    modifiers_locked_ ^= (1u << 1);
  }
}

void LdeWaylandServer::Server::OnPointerMotion(double dx, double dy) {
  pointer_x_ = std::clamp(pointer_x_ + dx, 0.0,
                          std::max(0.0, output_size_.width() - 1.0));
  pointer_y_ = std::clamp(pointer_y_ + dy, 0.0,
                          std::max(0.0, output_size_.height() - 1.0));
  UpdatePointerFocus();
  if (pointer_surface_) {
    const uint32_t time = NowInMilliseconds();
    wl_client* client = pointer_surface_->client;
    const wl_fixed_t sx =
        wl_fixed_from_double(pointer_x_ - pointer_surface_->origin.x());
    const wl_fixed_t sy =
        wl_fixed_from_double(pointer_y_ - pointer_surface_->origin.y());
    for (wl_resource* pointer : pointers_) {
      if (wl_resource_get_client(pointer) == client) {
        wl_pointer_send_motion(pointer, time, sx, sy);
      }
    }
  }
  MarkOutputDirty();
}

void LdeWaylandServer::Server::OnPointerButton(uint32_t button, bool pressed) {
  UpdatePointerFocus();
  if (pointer_surface_) {
    const uint32_t serial = wl_display_next_serial(display_);
    const uint32_t time = NowInMilliseconds();
    wl_client* client = pointer_surface_->client;
    for (wl_resource* pointer : pointers_) {
      if (wl_resource_get_client(pointer) == client) {
        wl_pointer_send_button(
            pointer, serial, time, button,
            pressed ? WL_POINTER_BUTTON_STATE_PRESSED
                    : WL_POINTER_BUTTON_STATE_RELEASED);
      }
    }
    // Click-to-focus: the clicked toplevel gets the keyboard.
    if (pressed) {
      SetKeyboardFocus(pointer_surface_);
    }
  }
  MarkOutputDirty();
}

void LdeWaylandServer::Server::OnPointerAxis(uint32_t axis, double value) {
  if (!pointer_surface_) {
    return;
  }
  const uint32_t time = NowInMilliseconds();
  wl_client* client = pointer_surface_->client;
  for (wl_resource* pointer : pointers_) {
    if (wl_resource_get_client(pointer) == client) {
      wl_pointer_send_axis(pointer, time, axis, wl_fixed_from_double(value));
    }
  }
}

void LdeWaylandServer::Server::OnKey(uint32_t key, bool pressed) {
  if (pressed) {
    pressed_keys_.insert(key);
  } else {
    pressed_keys_.erase(key);
  }
  const uint32_t previous_depressed = modifiers_depressed_;
  const uint32_t previous_locked = modifiers_locked_;
  UpdateModifiers(key, pressed);

  if (!keyboard_surface_) {
    return;
  }
  wl_client* client = keyboard_surface_->client;
  const uint32_t serial = wl_display_next_serial(display_);
  const uint32_t time = NowInMilliseconds();
  for (wl_resource* keyboard : keyboards_) {
    if (wl_resource_get_client(keyboard) == client) {
      wl_keyboard_send_key(keyboard, serial, time, key,
                           pressed ? WL_KEYBOARD_KEY_STATE_PRESSED
                                   : WL_KEYBOARD_KEY_STATE_RELEASED);
    }
  }
  if (modifiers_depressed_ != previous_depressed ||
      modifiers_locked_ != previous_locked) {
    const uint32_t modifiers_serial = wl_display_next_serial(display_);
    for (wl_resource* keyboard : keyboards_) {
      if (wl_resource_get_client(keyboard) == client) {
        wl_keyboard_send_modifiers(keyboard, modifiers_serial,
                                   modifiers_depressed_, 0, modifiers_locked_,
                                   0);
      }
    }
  }
}

void LdeWaylandServer::Server::MarkOutputDirty() {
  output_dirty_ = true;
  PresentOutputIfReady();
}

void LdeWaylandServer::Server::PresentOutputIfReady() {
  if (!drm_ || shutting_down_ || !output_dirty_ || drm_->flip_pending()) {
    return;
  }
  output_dirty_ = false;
  ComposeOutput();
  if (!drm_->Present()) {
    output_dirty_ = true;
  }
}

void LdeWaylandServer::Server::ComposeOutput() {
  const int width = output_size_.width();
  const int height = output_size_.height();
  if (width <= 0 || height <= 0) {
    return;
  }
  const int stride = drm_->stride();
  uint8_t* draw = drm_->draw_buffer();
  for (int y = 0; y < height; ++y) {
    auto* row =
        reinterpret_cast<uint32_t*>(draw + static_cast<size_t>(y) * stride);
    std::fill_n(row, width, kBackgroundPixel);
  }

  // Client toplevels, bottom to top in map order.
  std::vector<Surface*> ordered;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (surface->mapped && surface->has_committed_frame &&
        surface->xdg_toplevel != nullptr &&
        !surface->committed_size.IsEmpty()) {
      ordered.push_back(surface);
    }
  }
  std::sort(ordered.begin(), ordered.end(),
            [](const Surface* a, const Surface* b) {
              return a->map_order < b->map_order;
            });
  for (Surface* surface : ordered) {
    BlitSurface(draw, width, height, stride, *surface);
  }

  if (input_) {
    DrawCursor(draw, width, height, stride);
  }
}

void LdeWaylandServer::Server::DrawCursor(uint8_t* dst,
                                          int width,
                                          int height,
                                          int stride) {
  // A small square pointer: a black border around a white centre. It is drawn
  // in software because the server has no hardware cursor plane yet.
  constexpr uint32_t kWhite = 0xFFFFFFFFu;  // X=FF, R=FF, G=FF, B=FF
  constexpr uint32_t kBlack = 0xFF000000u;
  const int cx = std::clamp(static_cast<int>(pointer_x_), 0, width - 1);
  const int cy = std::clamp(static_cast<int>(pointer_y_), 0, height - 1);
  for (int y = -1; y <= 8; ++y) {
    const int py = cy + y;
    if (py < 0 || py >= height) {
      continue;
    }
    for (int x = -1; x <= 8; ++x) {
      const int px = cx + x;
      if (px < 0 || px >= width) {
        continue;
      }
      const bool border = x == -1 || x == 8 || y == -1 || y == 8;
      auto* pixel = reinterpret_cast<uint32_t*>(
          dst + static_cast<size_t>(py) * stride + static_cast<size_t>(px) * 4);
      *pixel = border ? kBlack : kWhite;
    }
  }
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
  return Start(socket_name, output_size, OutputOptions());
}

bool LdeWaylandServer::Start(const std::string& socket_name,
                             const gfx::Size& output_size,
                             const OutputOptions& options) {
  if (thread_.joinable()) {
    return false;
  }
  if (!server_->Start(socket_name, output_size, options)) {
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
