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

struct xkb_state;

namespace kibaos {

struct Surface;
struct XdgSurface;
struct XdgToplevel;
struct Subsurface;
struct XdgPopup;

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

// Largest client image the server will copy, in pixels per side and bytes.
// The same limits as the dmabuf importer, so a bad wl_shm size cannot make
// the server reserve all of memory.
constexpr int32_t kMaxSurfaceDimension = 16384;
constexpr uint64_t kMaxSurfaceBytes = 256ull * 1024 * 1024;

// Minimum window size during a resize, in output pixels.
constexpr int kMinWindowSize = 64;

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
  void ForgetXdgPopup(uint32_t id);

  // wl_subsurface.
  void AttachSubsurface(Subsurface* subsurface,
                        Surface* surface,
                        Surface* parent);
  void DestroySubsurface(Subsurface* subsurface);
  void MoveSubsurface(Subsurface* subsurface, int32_t x, int32_t y);
  void ReorderSubsurface(Subsurface* subsurface,
                         uint32_t sibling_surface_id,
                         bool above);

  // xdg_popup.
  void AttachPopup(XdgPopup* popup,
                   Surface* surface,
                   uint32_t parent_surface_id);
  void DestroyPopup(XdgPopup* popup);
  void SetPopupGrab(XdgPopup* popup);

  // xdg_toplevel requests.
  void SetToplevelTitle(Surface* surface, const char* title);
  void SetToplevelAppId(Surface* surface, const char* app_id);
  void SetToplevelMinSize(Surface* surface, int32_t width, int32_t height);
  void SetToplevelMaxSize(Surface* surface, int32_t width, int32_t height);
  void SetToplevelMaximized(Surface* surface, bool maximized);
  void SetToplevelFullscreen(Surface* surface, bool fullscreen);
  void StartInteractiveMove(Surface* surface,
                            uint32_t serial,
                            bool client_initiated);
  void StartInteractiveResize(Surface* surface,
                              uint32_t edges,
                              uint32_t serial,
                              bool client_initiated);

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
  void SendFrameCallbacks(Surface* surface);
  void CompleteFrameCallbacks();
  void UnmapSurface(Surface* surface);
  void UpdatePointerFocus();
  void SetKeyboardFocus(Surface* surface);
  void RefocusAfterDestroy();
  void UpdateModifiers(uint32_t key, bool pressed);
  gfx::Rect OutputRectOf(const Surface& surface) const;
  Surface* SurfaceAt(double x, double y) const;
  bool HandleCompositorKey(uint32_t key, bool pressed);
  Surface* FocusedWindow() const;
  void CycleFocus(bool reverse);
  void CloseFocusedWindow();
  void ToggleMaximized(Surface* surface);
  void TileSurface(Surface* surface, bool left);
  void ToggleFullscreen(Surface* surface);
  void RestoreSurface(Surface* surface);
  void SendConfigure(Surface* surface);
  void SaveGeometry(Surface* surface);
  void RaiseWindow(Surface* surface);
  void BeginGrab(Surface* surface,
                 bool resize,
                 uint32_t edges,
                 uint32_t button,
                 bool client_initiated);
  void EndGrab(bool send_configure);
  void DismissPopupGrab();
  bool PointerInPopup(const Surface& popup) const;
  void MarkOutputDirty();
  void PresentOutputIfReady();
  void ComposeOutput();
  void DrawSurfaceRecursive(uint8_t* dst,
                            int width,
                            int height,
                            int stride,
                            Surface* surface,
                            int depth);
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

  // The full-output background surface (LDE's own desktop when the session is
  // self-hosted), and the popup that holds the pointer grab.
  Surface* background_surface_ = nullptr;
  uint32_t popup_grab_id_ = 0;

  // Interactive move or resize in progress. The pointer is captured by the
  // server while |grab_surface_id_| is not zero.
  uint32_t grab_surface_id_ = 0;
  bool grab_resize_ = false;
  uint32_t grab_edges_ = 0;
  uint32_t grab_button_ = 0;
  bool grab_client_initiated_ = false;
  double grab_start_x_ = 0;
  double grab_start_y_ = 0;
  gfx::Point grab_start_origin_;
  gfx::Size grab_start_size_;
  uint32_t last_pointer_press_serial_ = 0;

  std::vector<wl_resource*> pointers_;
  std::vector<wl_resource*> keyboards_;
  std::vector<wl_resource*> touches_;

  std::string keymap_text_;
  xkb_state* xkb_state_ = nullptr;
  double pointer_x_ = 0;
  double pointer_y_ = 0;
  Surface* pointer_surface_ = nullptr;
  Surface* keyboard_surface_ = nullptr;
  std::set<uint32_t> pressed_keys_;
  // Keys the compositor took as shortcuts: their release is consumed too, so
  // the client never sees a release without a press.
  std::set<uint32_t> consumed_keys_;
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
  XdgSurface* xdg_surface = nullptr;
  XdgToplevel* xdg_toplevel = nullptr;
  struct XdgPopup* xdg_popup = nullptr;
  struct Subsurface* subsurface = nullptr;
  // Subsurfaces parented to this surface, in stacking order.
  std::vector<uint32_t> child_ids;
  std::vector<wl_resource*> callbacks;

  // A picture attached since the last commit, copied at attach time so no
  // buffer resource is kept alive between requests.
  bool has_frame = false;
  gfx::Size frame_size;
  bool frame_opaque = false;
  std::vector<uint8_t> frame_pixels;
  // A wl_surface.attach(NULL) is pending; the commit unmaps the surface.
  bool pending_null_attach = false;

  // The last committed picture: what a wl_shm client showed last. The server
  // keeps it when it draws the output itself, so it can compose the desktop
  // without waiting for the client to attach the buffer again.
  bool has_committed_frame = false;
  gfx::Size committed_size;
  bool committed_opaque = false;
  std::vector<uint8_t> committed_pixels;
  // Buffer scale the client asked for with wl_surface.set_buffer_scale. The
  // committed picture is |buffer_scale| times larger than its surface size.
  int32_t requested_scale = 1;
  int32_t buffer_scale = 1;
  int32_t requested_transform = 0;

  // xdg_toplevel properties and size hints.
  std::string title;
  std::string app_id;
  gfx::Size min_size;
  gfx::Size max_size;

  // Placement in output coordinates. |origin| and |view_size| are the logical
  // rectangle of a toplevel window on the output. Popups and subsurfaces are
  // placed relative to their parent each time the output is composed.
  bool mapped = false;
  // The first full-output toplevel (LDE's own Ash desktop in the self-hosted
  // session) stays on the background layer and never rises above app windows.
  bool is_background = false;
  gfx::Point origin;
  gfx::Size view_size;
  // True while the server owns the window size (maximized, tiled, fullscreen
  // or an interactive resize). A free toplevel takes the size of its buffer.
  bool view_configured = false;
  gfx::Point restore_origin;
  gfx::Size restore_size;
  bool has_saved_geometry = false;
  bool maximized = false;
  bool fullscreen = false;
  bool tiled_left = false;
  bool tiled_right = false;
  // Frame callbacks wait for the page flip that presents this commit.
  // |frame_callbacks_presented| is set when a flip that contains them is
  // queued, so callbacks from a later commit are not answered early.
  bool frame_callbacks_pending = false;
  bool frame_callbacks_presented = false;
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

// A wl_subsurface. Its surface is composed into its parent's window at |x|,
// |y| after the parent.
struct Subsurface {
  Server* server = nullptr;
  uint32_t surface_id = 0;
  uint32_t parent_id = 0;
  wl_resource* resource = nullptr;
  int32_t x = 0;
  int32_t y = 0;
  bool sync = true;
};

// An xdg_popup: a menu, tooltip or other transient surface placed relative to
// its parent surface's window.
struct XdgPopup {
  Server* server = nullptr;
  uint32_t surface_id = 0;
  uint32_t parent_id = 0;
  wl_resource* resource = nullptr;
  int32_t x = 0;
  int32_t y = 0;
  int32_t width = 0;
  int32_t height = 0;
  bool grabbed = false;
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

// The logical size of a committed picture: buffer pixels divided by the
// surface's buffer scale, rounded up.
gfx::Size LogicalSize(const Surface& surface) {
  const int scale = std::max(1, surface.buffer_scale);
  return gfx::Size(
      std::max(1, (surface.committed_size.width() + scale - 1) / scale),
      std::max(1, (surface.committed_size.height() + scale - 1) / scale));
}

// Blends one BGRA source pixel into one XRGB destination pixel. The source is
// premultiplied, as Wayland defines ARGB8888, and opaque copies just drop the
// source alpha byte.
inline void BlendPixel(uint8_t* d, const uint8_t* s, bool opaque) {
  if (opaque) {
    d[0] = s[0];
    d[1] = s[1];
    d[2] = s[2];
    d[3] = 0xFF;
    return;
  }
  const uint32_t alpha = s[3];
  if (alpha == 0) {
    return;
  }
  if (alpha == 255) {
    d[0] = s[0];
    d[1] = s[1];
    d[2] = s[2];
    d[3] = 0xFF;
    return;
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

// Copies |surface|'s committed picture into |dst| at |rect|, clipped to the
// output. When the rectangle differs from the surface size (maximized, tiled
// or buffer scale), the nearest source pixel is used. Opaque XRGB surfaces are
// copied; ARGB surfaces are blended.
void BlitSurface(uint8_t* dst,
                 int dst_width,
                 int dst_height,
                 int dst_stride,
                 const Surface& surface,
                 const gfx::Rect& rect) {
  const int buf_width = surface.committed_size.width();
  const int buf_height = surface.committed_size.height();
  if (buf_width <= 0 || buf_height <= 0 || rect.IsEmpty() ||
      surface.committed_pixels.size() <
          static_cast<size_t>(buf_width) * buf_height * 4) {
    return;
  }
  const int scale = std::max(1, surface.buffer_scale);
  const int logical_width = std::max(1, buf_width / scale);
  const int logical_height = std::max(1, buf_height / scale);
  // Clipped rectangle in rectangle-local coordinates.
  const int x0 = std::max(0, -rect.x());
  const int x1 = std::min(rect.width(), dst_width - rect.x());
  const int y0 = std::max(0, -rect.y());
  const int y1 = std::min(rect.height(), dst_height - rect.y());
  if (x1 <= x0 || y1 <= y0) {
    return;
  }

  const uint8_t* src = surface.committed_pixels.data();
  const size_t src_stride = static_cast<size_t>(buf_width) * 4;
  const bool direct = scale == 1 && rect.width() == buf_width &&
                      rect.height() == buf_height;
  if (direct && surface.committed_opaque) {
    const size_t row_bytes = static_cast<size_t>(x1 - x0) * 4;
    for (int y = y0; y < y1; ++y) {
      memcpy(dst + static_cast<size_t>(rect.y() + y) * dst_stride +
                 static_cast<size_t>(rect.x() + x0) * 4,
             src + static_cast<size_t>(y) * src_stride +
                 static_cast<size_t>(x0) * 4,
             row_bytes);
    }
    return;
  }
  if (direct) {
    for (int y = y0; y < y1; ++y) {
      const uint8_t* src_row = src + static_cast<size_t>(y) * src_stride;
      uint8_t* dst_row =
          dst + static_cast<size_t>(rect.y() + y) * dst_stride +
          static_cast<size_t>(rect.x() + x0) * 4;
      for (int x = x0; x < x1; ++x) {
        BlendPixel(dst_row + static_cast<size_t>(x - x0) * 4,
                   src_row + static_cast<size_t>(x) * 4,
                   surface.committed_opaque);
      }
    }
    return;
  }

  for (int y = y0; y < y1; ++y) {
    int sy = (y * logical_height) / rect.height();
    sy = std::clamp(sy, 0, logical_height - 1) * scale;
    sy = std::min(sy, buf_height - 1);
    const uint8_t* src_row = src + static_cast<size_t>(sy) * src_stride;
    uint8_t* dst_row =
        dst + static_cast<size_t>(rect.y() + y) * dst_stride +
        static_cast<size_t>(rect.x() + x0) * 4;
    for (int x = x0; x < x1; ++x) {
      int sx = (x * logical_width) / rect.width();
      sx = std::clamp(sx, 0, logical_width - 1) * scale;
      sx = std::min(sx, buf_width - 1);
      BlendPixel(dst_row + static_cast<size_t>(x - x0) * 4,
                 src_row + static_cast<size_t>(sx) * 4,
                 surface.committed_opaque);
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
  surface->pending_null_attach = false;

  if (!buffer) {
    // A null buffer removes the surface contents when the commit applies.
    surface->pending_null_attach = true;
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
  const uint64_t bytes = width > 0 && height > 0
                             ? static_cast<uint64_t>(width) *
                                   static_cast<uint64_t>(height) * 4
                             : 0;
  if (width <= 0 || height <= 0 ||
      !(opaque || format == WL_SHM_FORMAT_ARGB8888)) {
    LOG(WARNING) << "Ignoring a wl_shm buffer of format " << format << " ("
                 << width << "x" << height << ").";
    wl_buffer_send_release(buffer);
    return;
  }
  if (width > kMaxSurfaceDimension || height > kMaxSurfaceDimension ||
      bytes > kMaxSurfaceBytes) {
    LOG(WARNING) << "Ignoring a wl_shm buffer of " << width << "x" << height
                 << " pixels (" << bytes
                 << " bytes); the limit is " << kMaxSurfaceDimension
                 << " per side and " << kMaxSurfaceBytes << " bytes.";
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

void SurfaceSetBufferTransform(wl_client*,
                               wl_resource* resource,
                               int32_t transform) {
  Surface* surface = SurfaceOf(resource);
  if (!surface) {
    return;
  }
  // The composed output is not rotated; keep the request so a later
  // implementation can read it, but draw the picture as committed.
  surface->requested_transform = transform;
  if (transform != WL_OUTPUT_TRANSFORM_NORMAL &&
      transform != WL_OUTPUT_TRANSFORM_FLIPPED) {
    VLOG(1) << "Surface " << surface->id << " requested buffer transform "
            << transform << ", which LDE draws unrotated.";
  }
}

void SurfaceSetBufferScale(wl_client*,
                           wl_resource* resource,
                           int32_t scale) {
  Surface* surface = SurfaceOf(resource);
  if (!surface) {
    return;
  }
  if (scale < 1 || scale > 8) {
    wl_resource_post_error(resource, WL_SURFACE_ERROR_INVALID_SCALE,
                           "buffer scale must be between 1 and 8");
    return;
  }
  surface->requested_scale = scale;
}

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
    .set_buffer_transform = SurfaceSetBufferTransform,
    .set_buffer_scale = SurfaceSetBufferScale,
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

// wl_subcompositor. A subsurface is composed into its parent's window at its
// position, in the order the parent's children are stacked.
void SubsurfaceSetPosition(wl_client*,
                           wl_resource* resource,
                           int32_t x,
                           int32_t y) {
  auto* subsurface = static_cast<Subsurface*>(wl_resource_get_user_data(resource));
  if (subsurface && subsurface->server) {
    subsurface->server->MoveSubsurface(subsurface, x, y);
  }
}

void SubsurfacePlace(wl_client*,
                     wl_resource* resource,
                     wl_resource* sibling_resource,
                     bool above) {
  if (!wl_resource_instance_of(sibling_resource, &wl_surface_interface,
                               &kSurfaceImpl)) {
    wl_resource_post_error(resource, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE,
                           "place_above/below needs a wl_surface sibling");
    return;
  }
  auto* subsurface =
      static_cast<Subsurface*>(wl_resource_get_user_data(resource));
  Surface* sibling = SurfaceOf(sibling_resource);
  if (subsurface && subsurface->server && sibling) {
    subsurface->server->ReorderSubsurface(subsurface, sibling->id, above);
  }
}

void SubsurfacePlaceAbove(wl_client* client,
                          wl_resource* resource,
                          wl_resource* sibling) {
  SubsurfacePlace(client, resource, sibling, /*above=*/true);
}

void SubsurfacePlaceBelow(wl_client* client,
                          wl_resource* resource,
                          wl_resource* sibling) {
  SubsurfacePlace(client, resource, sibling, /*above=*/false);
}

void SubsurfaceSetSync(wl_client*, wl_resource* resource) {
  auto* subsurface = static_cast<Subsurface*>(wl_resource_get_user_data(resource));
  if (subsurface) {
    subsurface->sync = true;
  }
}

void SubsurfaceSetDesync(wl_client*, wl_resource* resource) {
  auto* subsurface = static_cast<Subsurface*>(wl_resource_get_user_data(resource));
  if (subsurface) {
    subsurface->sync = false;
  }
}

void SubsurfaceResourceDestroyed(wl_resource* resource) {
  auto* subsurface = static_cast<Subsurface*>(wl_resource_get_user_data(resource));
  if (!subsurface) {
    return;
  }
  if (subsurface->server) {
    subsurface->server->DestroySubsurface(subsurface);
  } else {
    delete subsurface;
  }
}

const struct wl_subsurface_interface kSubsurfaceImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
    .set_position = SubsurfaceSetPosition,
    .place_above = SubsurfacePlaceAbove,
    .place_below = SubsurfacePlaceBelow,
    .set_sync = SubsurfaceSetSync,
    .set_desync = SubsurfaceSetDesync,
};

void SubcompositorGetSubsurface(wl_client* client,
                                wl_resource* resource,
                                uint32_t id,
                                wl_resource* surface_resource,
                                wl_resource* parent_resource) {
  if (!wl_resource_instance_of(surface_resource, &wl_surface_interface,
                               &kSurfaceImpl) ||
      !wl_resource_instance_of(parent_resource, &wl_surface_interface,
                               &kSurfaceImpl)) {
    wl_resource_post_error(resource, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE,
                           "get_subsurface needs two wl_surfaces");
    return;
  }
  Server* server = ServerOf(resource);
  Surface* surface = SurfaceOf(surface_resource);
  Surface* parent = SurfaceOf(parent_resource);
  if (!server || !surface || !parent || surface == parent ||
      parent->subsurface) {
    wl_resource_post_error(resource, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE,
                           "get_subsurface needs two different wl_surfaces and "
                           "a parent that is not itself a subsurface");
    return;
  }
  if (surface->xdg_surface || surface->xdg_toplevel || surface->xdg_popup ||
      surface->subsurface) {
    wl_resource_post_error(resource, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE,
                           "wl_surface already has a role");
    return;
  }
  wl_resource* subsurface_resource =
      wl_resource_create(client, &wl_subsurface_interface, 1, id);
  if (!subsurface_resource) {
    wl_client_post_no_memory(client);
    return;
  }
  auto* subsurface = new Subsurface();
  subsurface->server = server;
  subsurface->surface_id = surface->id;
  subsurface->parent_id = parent->id;
  subsurface->resource = subsurface_resource;
  wl_resource_set_implementation(subsurface_resource, &kSubsurfaceImpl,
                                 subsurface, SubsurfaceResourceDestroyed);
  server->AttachSubsurface(subsurface, surface, parent);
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

// The parts of an xdg_positioner that decide where a popup appears: its size
// and its anchor rectangle and offset in the parent surface.
struct Positioner {
  int32_t width = 0;
  int32_t height = 0;
  int32_t anchor_x = 0;
  int32_t anchor_y = 0;
  int32_t anchor_width = 0;
  int32_t anchor_height = 0;
  int32_t offset_x = 0;
  int32_t offset_y = 0;
  bool has_size = false;
};

Positioner* PositionerOf(wl_resource* resource) {
  return static_cast<Positioner*>(wl_resource_get_user_data(resource));
}

void PositionerSetSize(wl_client*,
                       wl_resource* resource,
                       int32_t width,
                       int32_t height) {
  if (Positioner* positioner = PositionerOf(resource)) {
    positioner->width = width;
    positioner->height = height;
    positioner->has_size = true;
  }
}

void PositionerSetAnchorRect(wl_client*,
                             wl_resource* resource,
                             int32_t x,
                             int32_t y,
                             int32_t width,
                             int32_t height) {
  if (Positioner* positioner = PositionerOf(resource)) {
    positioner->anchor_x = x;
    positioner->anchor_y = y;
    positioner->anchor_width = width;
    positioner->anchor_height = height;
  }
}

void PositionerSetOffset(wl_client*,
                         wl_resource* resource,
                         int32_t x,
                         int32_t y) {
  if (Positioner* positioner = PositionerOf(resource)) {
    positioner->offset_x = x;
    positioner->offset_y = y;
  }
}

void PositionerNoop(wl_client*, wl_resource*) {}

void PositionerNoopU32(wl_client*, wl_resource*, uint32_t) {}

void PositionerNoopPair(wl_client*, wl_resource*, int32_t, int32_t) {}

void PositionerResourceDestroyed(wl_resource* resource) {
  delete PositionerOf(resource);
}

const struct xdg_positioner_interface kPositionerImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
    .set_size = PositionerSetSize,
    .set_anchor_rect = PositionerSetAnchorRect,
    .set_anchor = PositionerNoopU32,
    .set_gravity = PositionerNoopU32,
    .set_constraint_adjustment = PositionerNoopU32,
    .set_offset = PositionerSetOffset,
    .set_reactive = PositionerNoop,
    .set_parent_size = PositionerNoopPair,
    .set_parent_configure = PositionerNoopU32,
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
  wl_resource_set_implementation(positioner, &kPositionerImpl,
                                 new Positioner(),
                                 PositionerResourceDestroyed);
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
  if (!wl_resource_instance_of(surface_resource, &wl_surface_interface,
                               &kSurfaceImpl)) {
    wl_resource_post_error(resource, WL_DISPLAY_ERROR_INVALID_OBJECT,
                           "xdg_wm_base.get_xdg_surface: not a wl_surface");
    return;
  }
  Surface* surface = SurfaceOf(surface_resource);
  if (!surface) {
    wl_resource_post_error(resource, WL_DISPLAY_ERROR_INVALID_OBJECT,
                           "xdg_wm_base.get_xdg_surface: unknown wl_surface");
    return;
  }
  if (surface->xdg_surface || surface->xdg_toplevel || surface->xdg_popup ||
      surface->subsurface) {
    wl_resource_post_error(resource, XDG_WM_BASE_ERROR_ROLE,
                           "wl_surface already has a role");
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

// xdg_popup: menus, tooltips and other transient surfaces of a window.
void XdgPopupGrab(wl_client*,
                  wl_resource* resource,
                  wl_resource*,
                  uint32_t) {
  auto* popup = static_cast<XdgPopup*>(wl_resource_get_user_data(resource));
  if (popup && popup->server) {
    popup->server->SetPopupGrab(popup);
  }
}

const struct xdg_popup_interface kPopupImpl = {
    .destroy = [](wl_client*, wl_resource* popup_resource) {
      wl_resource_destroy(popup_resource);
    },
    .grab = XdgPopupGrab,
};

void XdgPopupResourceDestroyed(wl_resource* resource) {
  auto* popup = static_cast<XdgPopup*>(wl_resource_get_user_data(resource));
  if (!popup) {
    return;
  }
  if (popup->server) {
    popup->server->DestroyPopup(popup);
  } else {
    delete popup;
  }
}

void XdgSurfaceGetPopup(wl_client* client,
                        wl_resource* resource,
                        uint32_t id,
                        wl_resource* parent,
                        wl_resource* positioner_resource) {
  auto* xdg_surface =
      static_cast<XdgSurface*>(wl_resource_get_user_data(resource));
  if (!xdg_surface) {
    return;
  }
  if (!wl_resource_instance_of(parent, &xdg_surface_interface,
                               &kXdgSurfaceImpl) ||
      !wl_resource_instance_of(positioner_resource, &xdg_positioner_interface,
                               &kPositionerImpl)) {
    wl_resource_post_error(resource, XDG_WM_BASE_ERROR_INVALID_POPUP_PARENT,
                           "xdg_surface.get_popup needs an xdg_surface parent "
                           "and an xdg_positioner");
    return;
  }
  auto* parent_xdg =
      static_cast<XdgSurface*>(wl_resource_get_user_data(parent));
  Positioner* positioner = PositionerOf(positioner_resource);
  if (!parent_xdg || !positioner || !positioner->has_size ||
      positioner->width <= 0 || positioner->height <= 0 ||
      positioner->width > kMaxSurfaceDimension ||
      positioner->height > kMaxSurfaceDimension) {
    wl_resource_post_error(resource, XDG_WM_BASE_ERROR_INVALID_POSITIONER,
                           "xdg_popup needs a sized positioner and a valid "
                           "parent");
    return;
  }
  if (parent_xdg->surface_id == xdg_surface->surface_id ||
      !xdg_surface->server->FindSurface(parent_xdg->surface_id)) {
    wl_resource_post_error(resource, XDG_WM_BASE_ERROR_INVALID_POPUP_PARENT,
                           "xdg_popup parent must be a different, existing "
                           "xdg_surface");
    return;
  }
  Surface* surface = xdg_surface->server->FindSurface(xdg_surface->surface_id);
  if (!surface || surface->xdg_popup || surface->xdg_toplevel ||
      surface->subsurface) {
    wl_resource_post_error(resource, XDG_WM_BASE_ERROR_ROLE,
                           "xdg_surface already has a role");
    return;
  }
  wl_resource* popup_resource = wl_resource_create(
      client, &xdg_popup_interface, ClampVersion(resource, kXdgShellVersion),
      id);
  if (!popup_resource) {
    wl_client_post_no_memory(client);
    return;
  }
  auto* popup = new XdgPopup();
  popup->server = xdg_surface->server;
  popup->surface_id = xdg_surface->surface_id;
  popup->parent_id = parent_xdg->surface_id;
  popup->resource = popup_resource;
  // Compute in 64 bits and clamp, so a hostile anchor or offset cannot wrap.
  auto clamp_coord = [](int64_t value) {
    return static_cast<int32_t>(std::clamp<int64_t>(value, -32768, 32768));
  };
  popup->x = clamp_coord(static_cast<int64_t>(positioner->anchor_x) +
                         positioner->offset_x);
  popup->y = clamp_coord(static_cast<int64_t>(positioner->anchor_y) +
                         positioner->offset_y);
  popup->width = positioner->width;
  popup->height = positioner->height;
  wl_resource_set_implementation(popup_resource, &kPopupImpl, popup,
                                 XdgPopupResourceDestroyed);
  xdg_surface->server->AttachPopup(popup, surface, popup->parent_id);
  xdg_popup_send_configure(popup_resource, popup->x, popup->y, popup->width,
                           popup->height);
  xdg_surface_send_configure(
      resource, wl_display_next_serial(xdg_surface->server->display()));
}

// xdg_toplevel.
Surface* ToplevelSurface(wl_resource* resource) {
  auto* object = static_cast<XdgToplevel*>(wl_resource_get_user_data(resource));
  if (!object || !object->server) {
    return nullptr;
  }
  return object->server->FindSurface(object->surface_id);
}

void ToplevelDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void ToplevelSetTitle(wl_client*, wl_resource* resource, const char* title) {
  auto* object = static_cast<XdgToplevel*>(wl_resource_get_user_data(resource));
  if (Surface* surface = ToplevelSurface(resource)) {
    object->server->SetToplevelTitle(surface, title);
  }
}

void ToplevelSetAppId(wl_client*, wl_resource* resource, const char* app_id) {
  auto* object = static_cast<XdgToplevel*>(wl_resource_get_user_data(resource));
  if (Surface* surface = ToplevelSurface(resource)) {
    object->server->SetToplevelAppId(surface, app_id);
  }
}

void ToplevelSetParent(wl_client*, wl_resource*, wl_resource*) {}

void ToplevelShowWindowMenu(wl_client*,
                            wl_resource*,
                            wl_resource*,
                            uint32_t,
                            int32_t,
                            int32_t) {}

void ToplevelMove(wl_client*,
                  wl_resource* resource,
                  wl_resource*,
                  uint32_t serial) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->StartInteractiveMove(surface, serial,
                                          /*client_initiated=*/true);
  }
}

void ToplevelResize(wl_client*,
                    wl_resource* resource,
                    wl_resource*,
                    uint32_t serial,
                    uint32_t edges) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->StartInteractiveResize(surface, edges, serial,
                                            /*client_initiated=*/true);
  }
}

void ToplevelSetMaxSize(wl_client*,
                        wl_resource* resource,
                        int32_t width,
                        int32_t height) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->SetToplevelMaxSize(surface, width, height);
  }
}

void ToplevelSetMinSize(wl_client*,
                        wl_resource* resource,
                        int32_t width,
                        int32_t height) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->SetToplevelMinSize(surface, width, height);
  }
}

void ToplevelSetMaximized(wl_client*, wl_resource* resource) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->SetToplevelMaximized(surface, /*maximized=*/true);
  }
}

void ToplevelUnsetMaximized(wl_client*, wl_resource* resource) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->SetToplevelMaximized(surface, /*maximized=*/false);
  }
}

void ToplevelSetFullscreen(wl_client*, wl_resource* resource, wl_resource*) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->SetToplevelFullscreen(surface, /*fullscreen=*/true);
  }
}

void ToplevelUnsetFullscreen(wl_client*, wl_resource* resource) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->SetToplevelFullscreen(surface, /*fullscreen=*/false);
  }
}

void ToplevelSetMinimized(wl_client*, wl_resource*) {}

const struct xdg_toplevel_interface kToplevelImpl = {
    .destroy = ToplevelDestroy,
    .set_parent = ToplevelSetParent,
    .set_title = ToplevelSetTitle,
    .set_app_id = ToplevelSetAppId,
    .show_window_menu = ToplevelShowWindowMenu,
    .move = ToplevelMove,
    .resize = ToplevelResize,
    .set_max_size = ToplevelSetMaxSize,
    .set_min_size = ToplevelSetMinSize,
    .set_maximized = ToplevelSetMaximized,
    .unset_maximized = ToplevelUnsetMaximized,
    .set_fullscreen = ToplevelSetFullscreen,
    .unset_fullscreen = ToplevelUnsetFullscreen,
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
  Surface* surface =
      xdg_surface->server->FindSurface(xdg_surface->surface_id);
  if (!surface) {
    wl_resource_post_error(resource, WL_DISPLAY_ERROR_INVALID_OBJECT,
                           "xdg_surface.get_toplevel: unknown wl_surface");
    return;
  }
  if (surface->xdg_toplevel || surface->xdg_popup || surface->subsurface) {
    wl_resource_post_error(resource, XDG_WM_BASE_ERROR_ROLE,
                           "xdg_surface already has a role");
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
  surface->xdg_toplevel = object;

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
    // Retry a frame that could not be flipped earlier (for example while a
    // page flip was still pending or the kernel refused it once).
    PresentOutputIfReady();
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
    // the thread that called Stop(). PostClosed and UpdatePointerFocus stay
    // quiet while shutting_down_ is set, so no task reaches the UI thread
    // after its windows are gone.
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
  background_surface_ = nullptr;
  popup_grab_id_ = 0;
  grab_surface_id_ = 0;
  grab_resize_ = false;
  grab_edges_ = 0;
  grab_button_ = 0;
  grab_client_initiated_ = false;
  last_pointer_press_serial_ = 0;
  pressed_keys_.clear();
  consumed_keys_.clear();
#if BUILDFLAG(USE_XKBCOMMON)
  if (xkb_state_) {
    xkb_state_unref(xkb_state_);
    xkb_state_ = nullptr;
  }
#endif
  keymap_text_.clear();
  modifiers_depressed_ = 0;
  modifiers_locked_ = 0;
  next_map_order_ = 0;
  next_cascade_step_ = 0;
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
  surface->frame_callbacks_pending = false;

  // Detach the surface from its parent and dismiss popups parented to it, so
  // no surface keeps a pointer to the one that is going away.
  const uint32_t id = surface->id;
  if (surface->subsurface) {
    // Destroy the wl_subsurface resource too: its user_data points at the
    // Subsurface object, which must not be left dangling for later requests.
    if (surface->subsurface->resource) {
      wl_resource_destroy(surface->subsurface->resource);
    } else {
      DestroySubsurface(surface->subsurface);
    }
  }
  for (uint32_t child_id : surface->child_ids) {
    if (Surface* child = FindSurface(child_id)) {
      if (child->subsurface) {
        child->subsurface->parent_id = 0;
      }
      child->mapped = false;
      child->view_size = gfx::Size();
    }
  }
  surface->child_ids.clear();
  for (auto& entry : surfaces_) {
    Surface* other = entry.second.get();
    if (other == surface || !other->xdg_popup ||
        other->xdg_popup->parent_id != id) {
      continue;
    }
    other->xdg_popup->parent_id = 0;
    other->mapped = false;
    other->view_size = gfx::Size();
    if (popup_grab_id_ == other->id) {
      popup_grab_id_ = 0;
    }
    xdg_popup_send_popup_done(other->xdg_popup->resource);
  }

  if (surface->xdg_popup) {
    wl_resource_destroy(surface->xdg_popup->resource);
  }
  if (surface->xdg_toplevel) {
    wl_resource_destroy(surface->xdg_toplevel->resource);
  }
  if (surface->xdg_surface) {
    wl_resource_destroy(surface->xdg_surface->resource);
  }

  const bool was_pointer_focus = pointer_surface_ == surface;
  const bool was_keyboard_focus = keyboard_surface_ == surface;
  const bool was_background = background_surface_ == surface;
  if (grab_surface_id_ == id) {
    EndGrab(/*send_configure=*/false);
  }
  surfaces_.erase(id);
  if (was_background) {
    background_surface_ = nullptr;
  }
  if (was_pointer_focus) {
    pointer_surface_ = nullptr;
  }
  if (was_keyboard_focus) {
    keyboard_surface_ = nullptr;
    RefocusAfterDestroy();
  }
  if (was_pointer_focus) {
    UpdatePointerFocus();
  }
  if (drm_) {
    MarkOutputDirty();
  }
  PostClosed(id);
}

void LdeWaylandServer::Server::CommitSurface(Surface* surface) {
  // wl_surface.set_buffer_scale takes effect on commit.
  surface->buffer_scale = surface->requested_scale;

  if (surface->pending_null_attach) {
    // The client detached its buffer and committed: the surface has no
    // contents and is unmapped until a new buffer is attached.
    surface->pending_null_attach = false;
    surface->has_frame = false;
    surface->frame_pixels.clear();
    surface->has_committed_frame = false;
    surface->committed_pixels.clear();
    UnmapSurface(surface);
  }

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

      const gfx::Size logical = LogicalSize(*surface);
      if (!surface->mapped) {
        if (surface->xdg_toplevel != nullptr) {
          surface->mapped = true;
          if (background_surface_ == nullptr && logical == output_size_) {
            // The first full-output toplevel is LDE's own Ash desktop (the
            // self-hosted session): it stays on the background layer, so a
            // click on the desktop never covers an app window.
            surface->is_background = true;
            background_surface_ = surface;
            surface->map_order = 0;
            surface->origin = gfx::Point(0, 0);
            surface->view_size = output_size_;
          } else {
            surface->map_order = ++next_map_order_;
            if (logical != output_size_) {
              const int step = next_cascade_step_++ % kMaxCascadeSteps;
              surface->origin =
                  gfx::Point(step * kCascadeOffsetPx, step * kCascadeOffsetPx);
            } else {
              surface->origin = gfx::Point(0, 0);
            }
            surface->view_size = logical;
          }
          if (surface->is_background) {
            if (keyboard_surface_ == nullptr) {
              SetKeyboardFocus(surface);
            }
          } else {
            // A new app window takes the keyboard focus, like a desktop that
            // opens windows in front of the session.
            SetKeyboardFocus(surface);
          }
          UpdatePointerFocus();
        } else if (surface->xdg_popup != nullptr) {
          surface->mapped = true;
          surface->map_order = ++next_map_order_;
          surface->view_size =
              surface->xdg_popup->width > 0 && surface->xdg_popup->height > 0
                  ? gfx::Size(surface->xdg_popup->width,
                              surface->xdg_popup->height)
                  : logical;
        } else if (surface->subsurface != nullptr) {
          surface->mapped = true;
          surface->view_size = logical;
        }
      } else {
        // A mapped toplevel takes the size of its buffer unless the server
        // owns its rectangle (maximized, tiled, fullscreen or being resized).
        if (surface->xdg_toplevel != nullptr && !surface->is_background &&
            !surface->view_configured) {
          surface->view_size = logical;
        } else if (surface->xdg_popup != nullptr) {
          if (surface->xdg_popup->width <= 0 ||
              surface->xdg_popup->height <= 0) {
            surface->view_size = logical;
          }
        } else if (surface->subsurface != nullptr) {
          surface->view_size = logical;
        }
      }
      if (!surface->callbacks.empty()) {
        surface->frame_callbacks_pending = true;
        surface->frame_callbacks_presented = false;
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
  } else if (drm_ && !surface->callbacks.empty()) {
    // A commit without a new picture still asks for a frame callback; present
    // once so the callback is answered after that frame.
    surface->frame_callbacks_pending = true;
    surface->frame_callbacks_presented = false;
    MarkOutputDirty();
  }

  // Without an owned output the UI thread is the presentation point, so the
  // frame callbacks run as soon as the picture is on its way there.
  if (!drm_) {
    SendFrameCallbacks(surface);
  }
}

void LdeWaylandServer::Server::SendFrameCallbacks(Surface* surface) {
  surface->frame_callbacks_pending = false;
  surface->frame_callbacks_presented = false;
  while (!surface->callbacks.empty()) {
    wl_resource* callback = surface->callbacks.back();
    surface->callbacks.pop_back();
    wl_callback_send_done(callback, NowInMilliseconds());
    wl_resource_set_user_data(callback, nullptr);
    wl_resource_destroy(callback);
  }
}

void LdeWaylandServer::Server::CompleteFrameCallbacks() {
  if (!display_) {
    return;
  }
  for (auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (surface->frame_callbacks_pending &&
        surface->frame_callbacks_presented) {
      SendFrameCallbacks(surface);
    }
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
  if (!surface) {
    return;
  }
  surface->xdg_surface = nullptr;
  if (!surface->xdg_toplevel && !surface->xdg_popup &&
      !surface->subsurface) {
    UnmapSurface(surface);
  }
}

void LdeWaylandServer::Server::ForgetXdgToplevel(uint32_t id) {
  Surface* surface = FindSurface(id);
  if (!surface) {
    return;
  }
  surface->xdg_toplevel = nullptr;
  surface->title.clear();
  surface->app_id.clear();
  UnmapSurface(surface);
}

void LdeWaylandServer::Server::ForgetXdgPopup(uint32_t id) {
  Surface* surface = FindSurface(id);
  if (surface) {
    surface->xdg_popup = nullptr;
  }
}

// Takes a mapped surface off the output: a null attach, or the client dropping
// its xdg role while keeping the wl_surface. Focus and pointer focus move to
// whatever is left underneath.
void LdeWaylandServer::Server::UnmapSurface(Surface* surface) {
  if (!surface || !surface->mapped) {
    return;
  }
  surface->mapped = false;
  surface->view_configured = false;
  surface->maximized = false;
  surface->fullscreen = false;
  surface->tiled_left = false;
  surface->tiled_right = false;
  surface->has_saved_geometry = false;
  if (surface->is_background) {
    surface->is_background = false;
    if (background_surface_ == surface) {
      background_surface_ = nullptr;
    }
  }
  const uint32_t id = surface->id;
  if (grab_surface_id_ == id) {
    EndGrab(/*send_configure=*/false);
  }
  const bool was_pointer_focus = pointer_surface_ == surface;
  const bool was_keyboard_focus = keyboard_surface_ == surface;
  if (was_pointer_focus) {
    pointer_surface_ = nullptr;
  }
  if (was_keyboard_focus) {
    keyboard_surface_ = nullptr;
    RefocusAfterDestroy();
  }
  if (was_pointer_focus) {
    UpdatePointerFocus();
  }
  if (drm_) {
    MarkOutputDirty();
  }
}

// wl_subsurface.
void LdeWaylandServer::Server::AttachSubsurface(Subsurface* subsurface,
                                                Surface* surface,
                                                Surface* parent) {
  if (!subsurface || !surface || !parent) {
    return;
  }
  subsurface->parent_id = parent->id;
  surface->subsurface = subsurface;
  parent->child_ids.push_back(surface->id);
  if (drm_) {
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::DestroySubsurface(Subsurface* subsurface) {
  if (!subsurface) {
    return;
  }
  if (subsurface->resource) {
    wl_resource_set_user_data(subsurface->resource, nullptr);
    subsurface->resource = nullptr;
  }
  const uint32_t surface_id = subsurface->surface_id;
  if (Surface* surface = FindSurface(surface_id)) {
    if (surface->subsurface == subsurface) {
      surface->subsurface = nullptr;
    }
  }
  if (Surface* parent = FindSurface(subsurface->parent_id)) {
    auto& ids = parent->child_ids;
    ids.erase(std::remove(ids.begin(), ids.end(), surface_id), ids.end());
    if (drm_) {
      MarkOutputDirty();
    }
  }
  subsurface->server = nullptr;
  delete subsurface;
}

void LdeWaylandServer::Server::MoveSubsurface(Subsurface* subsurface,
                                              int32_t x,
                                              int32_t y) {
  if (!subsurface) {
    return;
  }
  subsurface->x = x;
  subsurface->y = y;
  if (drm_) {
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::ReorderSubsurface(Subsurface* subsurface,
                                                 uint32_t sibling_surface_id,
                                                 bool above) {
  if (!subsurface || subsurface->surface_id == sibling_surface_id) {
    return;
  }
  Surface* parent = FindSurface(subsurface->parent_id);
  if (!parent) {
    return;
  }
  auto& ids = parent->child_ids;
  auto it = std::find(ids.begin(), ids.end(), subsurface->surface_id);
  if (it == ids.end()) {
    return;
  }
  const uint32_t moving = *it;
  ids.erase(it);
  auto sibling = std::find(ids.begin(), ids.end(), sibling_surface_id);
  if (sibling == ids.end()) {
    ids.push_back(moving);
  } else if (above) {
    ids.insert(sibling + 1, moving);
  } else {
    ids.insert(sibling, moving);
  }
  if (drm_) {
    MarkOutputDirty();
  }
}

// xdg_popup.
void LdeWaylandServer::Server::AttachPopup(XdgPopup* popup,
                                           Surface* surface,
                                           uint32_t parent_surface_id) {
  if (!popup || !surface) {
    return;
  }
  popup->parent_id = parent_surface_id;
  surface->xdg_popup = popup;
  if (drm_) {
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::DestroyPopup(XdgPopup* popup) {
  if (!popup) {
    return;
  }
  if (Surface* surface = FindSurface(popup->surface_id)) {
    if (surface->xdg_popup == popup) {
      surface->xdg_popup = nullptr;
    }
  }
  if (popup_grab_id_ == popup->surface_id) {
    popup_grab_id_ = 0;
  }
  popup->server = nullptr;
  delete popup;
  if (drm_) {
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::SetPopupGrab(XdgPopup* popup) {
  if (!popup) {
    return;
  }
  popup->grabbed = true;
  popup_grab_id_ = popup->surface_id;
}

void LdeWaylandServer::Server::DismissPopupGrab() {
  const uint32_t id = popup_grab_id_;
  popup_grab_id_ = 0;
  if (!id) {
    return;
  }
  Surface* surface = FindSurface(id);
  if (!surface || !surface->xdg_popup) {
    return;
  }
  surface->xdg_popup->grabbed = false;
  xdg_popup_send_popup_done(surface->xdg_popup->resource);
}

bool LdeWaylandServer::Server::PointerInPopup(const Surface& popup) const {
  const gfx::Rect rect = OutputRectOf(popup);
  return pointer_x_ >= rect.x() && pointer_x_ < rect.right() &&
         pointer_y_ >= rect.y() && pointer_y_ < rect.bottom();
}

// xdg_toplevel requests and the compositor's window management.
void LdeWaylandServer::Server::SetToplevelTitle(Surface* surface,
                                                const char* title) {
  if (surface && title) {
    surface->title = title;
  }
}

void LdeWaylandServer::Server::SetToplevelAppId(Surface* surface,
                                                const char* app_id) {
  if (surface && app_id) {
    surface->app_id = app_id;
  }
}

void LdeWaylandServer::Server::SetToplevelMinSize(Surface* surface,
                                                  int32_t width,
                                                  int32_t height) {
  if (surface) {
    surface->min_size = gfx::Size(std::max(0, width), std::max(0, height));
  }
}

void LdeWaylandServer::Server::SetToplevelMaxSize(Surface* surface,
                                                  int32_t width,
                                                  int32_t height) {
  if (surface) {
    surface->max_size = gfx::Size(std::max(0, width), std::max(0, height));
  }
}

void LdeWaylandServer::Server::SaveGeometry(Surface* surface) {
  if (!surface || surface->is_background || surface->has_saved_geometry) {
    return;
  }
  surface->restore_origin = surface->origin;
  surface->restore_size = surface->view_size;
  surface->has_saved_geometry = true;
}

void LdeWaylandServer::Server::SetToplevelMaximized(Surface* surface,
                                                    bool maximized) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  if (maximized) {
    SaveGeometry(surface);
    surface->maximized = true;
    surface->fullscreen = false;
    surface->tiled_left = false;
    surface->tiled_right = false;
    surface->origin = gfx::Point(0, 0);
    surface->view_size = output_size_;
    surface->view_configured = true;
  } else {
    if (!surface->maximized) {
      return;
    }
    surface->maximized = false;
    if (surface->has_saved_geometry) {
      surface->origin = surface->restore_origin;
      surface->view_size = surface->restore_size;
    }
    surface->view_configured = false;
    surface->has_saved_geometry = false;
  }
  SendConfigure(surface);
  if (drm_) {
    UpdatePointerFocus();
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::SetToplevelFullscreen(Surface* surface,
                                                     bool fullscreen) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  if (fullscreen) {
    if (surface->fullscreen) {
      return;
    }
    SaveGeometry(surface);
    surface->fullscreen = true;
    surface->maximized = false;
    surface->tiled_left = false;
    surface->tiled_right = false;
    surface->origin = gfx::Point(0, 0);
    surface->view_size = output_size_;
    surface->view_configured = true;
  } else {
    if (!surface->fullscreen) {
      return;
    }
    surface->fullscreen = false;
    if (surface->has_saved_geometry) {
      surface->origin = surface->restore_origin;
      surface->view_size = surface->restore_size;
    }
    surface->view_configured = false;
    surface->has_saved_geometry = false;
  }
  SendConfigure(surface);
  if (drm_) {
    UpdatePointerFocus();
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::RestoreSurface(Surface* surface) {
  if (!surface || surface->is_background) {
    return;
  }
  const bool was_managed = surface->maximized || surface->fullscreen ||
                           surface->tiled_left || surface->tiled_right ||
                           surface->view_configured;
  surface->maximized = false;
  surface->fullscreen = false;
  surface->tiled_left = false;
  surface->tiled_right = false;
  if (surface->has_saved_geometry) {
    surface->origin = surface->restore_origin;
    surface->view_size = surface->restore_size;
  }
  surface->view_configured = false;
  surface->has_saved_geometry = false;
  if (was_managed) {
    SendConfigure(surface);
    if (drm_) {
      UpdatePointerFocus();
      MarkOutputDirty();
    }
  }
}

void LdeWaylandServer::Server::ToggleMaximized(Surface* surface) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  SetToplevelMaximized(surface, !surface->maximized);
}

void LdeWaylandServer::Server::ToggleFullscreen(Surface* surface) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  SetToplevelFullscreen(surface, !surface->fullscreen);
}

void LdeWaylandServer::Server::TileSurface(Surface* surface, bool left) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  SaveGeometry(surface);
  surface->maximized = false;
  surface->fullscreen = false;
  surface->tiled_left = left;
  surface->tiled_right = !left;
  const int half = output_size_.width() / 2;
  surface->origin = gfx::Point(left ? 0 : output_size_.width() - half, 0);
  surface->view_size = gfx::Size(half, output_size_.height());
  surface->view_configured = true;
  SendConfigure(surface);
  if (drm_) {
    UpdatePointerFocus();
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::SendConfigure(Surface* surface) {
  if (!surface || !surface->xdg_toplevel || !surface->xdg_toplevel->resource ||
      !surface->xdg_surface || !surface->xdg_surface->resource || !display_) {
    return;
  }
  int32_t width = 0;
  int32_t height = 0;
  wl_array states;
  wl_array_init(&states);
  auto add_state = [&states](uint32_t state) {
    auto* slot = static_cast<uint32_t*>(wl_array_add(&states, sizeof(uint32_t)));
    if (slot) {
      *slot = state;
    }
  };
  const uint32_t version = static_cast<uint32_t>(
      wl_resource_get_version(surface->xdg_toplevel->resource));
  if (surface->fullscreen) {
    add_state(XDG_TOPLEVEL_STATE_FULLSCREEN);
    width = surface->view_size.width();
    height = surface->view_size.height();
  }
  if (surface->maximized) {
    add_state(XDG_TOPLEVEL_STATE_MAXIMIZED);
    width = surface->view_size.width();
    height = surface->view_size.height();
  }
  if (version >= 2) {
    if (keyboard_surface_ == surface) {
      add_state(XDG_TOPLEVEL_STATE_ACTIVATED);
    }
    if (surface->tiled_left) {
      add_state(XDG_TOPLEVEL_STATE_TILED_LEFT);
      width = surface->view_size.width();
      height = surface->view_size.height();
    }
    if (surface->tiled_right) {
      add_state(XDG_TOPLEVEL_STATE_TILED_RIGHT);
      width = surface->view_size.width();
      height = surface->view_size.height();
    }
  } else if (surface->tiled_left || surface->tiled_right) {
    width = surface->view_size.width();
    height = surface->view_size.height();
  }
  xdg_toplevel_send_configure(surface->xdg_toplevel->resource, width, height,
                              &states);
  wl_array_release(&states);
  xdg_surface_send_configure(surface->xdg_surface->resource,
                             wl_display_next_serial(display_));
}

void LdeWaylandServer::Server::RaiseWindow(Surface* surface) {
  if (!surface || surface->is_background) {
    return;
  }
  surface->map_order = ++next_map_order_;
  if (drm_) {
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::BeginGrab(Surface* surface,
                                         bool resize,
                                         uint32_t edges,
                                         uint32_t button,
                                         bool client_initiated) {
  if (!surface || surface->is_background) {
    return;
  }
  grab_surface_id_ = surface->id;
  grab_resize_ = resize;
  grab_edges_ = edges;
  grab_button_ = button;
  grab_client_initiated_ = client_initiated;
  grab_start_x_ = pointer_x_;
  grab_start_y_ = pointer_y_;
  grab_start_origin_ = surface->origin;
  grab_start_size_ = surface->view_size;
  RaiseWindow(surface);
}

void LdeWaylandServer::Server::EndGrab(bool send_configure) {
  const uint32_t id = grab_surface_id_;
  const bool was_resize = grab_resize_;
  grab_surface_id_ = 0;
  grab_resize_ = false;
  grab_edges_ = 0;
  grab_button_ = 0;
  grab_client_initiated_ = false;
  if (!send_configure || !was_resize) {
    return;
  }
  if (Surface* surface = FindSurface(id)) {
    if (surface->xdg_toplevel && !surface->is_background) {
      // The next commit takes the size the client chose for the configure.
      surface->view_configured = false;
      SendConfigure(surface);
      if (drm_) {
        MarkOutputDirty();
      }
    }
  }
}

void LdeWaylandServer::Server::StartInteractiveMove(Surface* surface,
                                                    uint32_t serial,
                                                    bool client_initiated) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  if (client_initiated && serial != 0 && last_pointer_press_serial_ != 0 &&
      serial != last_pointer_press_serial_) {
    return;
  }
  BeginGrab(surface, /*resize=*/false, 0,
            client_initiated ? 0 : BTN_LEFT, client_initiated);
}

void LdeWaylandServer::Server::StartInteractiveResize(Surface* surface,
                                                      uint32_t edges,
                                                      uint32_t serial,
                                                      bool client_initiated) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  if (client_initiated && serial != 0 && last_pointer_press_serial_ != 0 &&
      serial != last_pointer_press_serial_) {
    return;
  }
  if (edges == 0) {
    edges = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT;
  }
  BeginGrab(surface, /*resize=*/true, edges,
            client_initiated ? 0 : BTN_RIGHT, client_initiated);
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
  // No close reaches the UI thread during shutdown: its windows may already
  // be gone by the time the task runs.
  if (shutting_down_ || on_closed_.is_null()) {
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
  const bool was_pending = server->drm_->flip_pending();
  server->drm_->HandleEvents();
  // The flip that was pending is now on screen: answer its frame callbacks
  // before the next frame is composed.
  if (was_pending && !server->drm_->flip_pending()) {
    server->CompleteFrameCallbacks();
  }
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
    // Keep the keymap state so modifier masks come from the same layout the
    // clients decode.
    if (!xkb_state_) {
      xkb_state_ = xkb_state_new(keymap);
    }
    xkb_keymap_unref(keymap);
    if (!xkb_state_) {
      LOG(WARNING) << "Could not create the XKB state; modifier keys use the "
                      "built-in masks.";
    }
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
    // Tell the client there is no keymap instead of leaving it waiting for a
    // keymap event that never comes.
    wl_keyboard_send_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_NO_KEYMAP, -1,
                            0);
    return;
  }
  auto send_no_keymap = [keyboard]() {
    wl_keyboard_send_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_NO_KEYMAP, -1,
                            0);
  };
  const size_t size = keymap_text_.size() + 1;
  int fd = memfd_create("lde-keymap", MFD_CLOEXEC);
  if (fd < 0) {
    PLOG(WARNING) << "Could not create the keymap file.";
    send_no_keymap();
    return;
  }
  if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
    PLOG(WARNING) << "Could not size the keymap file.";
    close(fd);
    send_no_keymap();
    return;
  }
  void* data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    PLOG(WARNING) << "Could not map the keymap file.";
    close(fd);
    send_no_keymap();
    return;
  }
  memcpy(data, keymap_text_.c_str(), size);
  munmap(data, size);
  wl_keyboard_send_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                          static_cast<uint32_t>(size));
  close(fd);
}

// The rectangle a surface covers on the output. Toplevels use their stored
// origin and size; popups and subsurfaces sit relative to their parent, which
// is looked up by id so a destroyed parent never leaves a dangling pointer.
gfx::Rect LdeWaylandServer::Server::OutputRectOf(
    const Surface& surface) const {
  if (surface.xdg_popup != nullptr) {
    gfx::Point origin = surface.origin;
    auto parent = surfaces_.find(surface.xdg_popup->parent_id);
    if (parent != surfaces_.end()) {
      const gfx::Rect parent_rect = OutputRectOf(*parent->second);
      origin = gfx::Point(parent_rect.x() + surface.xdg_popup->x,
                          parent_rect.y() + surface.xdg_popup->y);
    }
    return gfx::Rect(origin, surface.view_size);
  }
  if (surface.subsurface != nullptr) {
    gfx::Point origin = surface.origin;
    auto parent = surfaces_.find(surface.subsurface->parent_id);
    if (parent != surfaces_.end()) {
      const gfx::Rect parent_rect = OutputRectOf(*parent->second);
      origin = gfx::Point(parent_rect.x() + surface.subsurface->x,
                          parent_rect.y() + surface.subsurface->y);
    }
    return gfx::Rect(origin, surface.view_size);
  }
  return gfx::Rect(surface.origin, surface.view_size);
}

Surface* LdeWaylandServer::Server::SurfaceAt(double x, double y) const {
  Surface* topmost = nullptr;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!surface->mapped || surface->subsurface != nullptr) {
      continue;
    }
    if (surface->xdg_toplevel == nullptr && surface->xdg_popup == nullptr) {
      continue;
    }
    const gfx::Rect rect = OutputRectOf(*surface);
    if (x < rect.x() || x >= rect.right() || y < rect.y() ||
        y >= rect.bottom()) {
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
  const gfx::Rect rect = OutputRectOf(*pointer_surface_);
  const wl_fixed_t sx = wl_fixed_from_double(pointer_x_ - rect.x());
  const wl_fixed_t sy = wl_fixed_from_double(pointer_y_ - rect.y());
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
  Surface* old_surface = keyboard_surface_;
  if (old_surface) {
    const uint32_t serial = wl_display_next_serial(display_);
    wl_client* old_client = old_surface->client;
    for (wl_resource* keyboard : keyboards_) {
      if (wl_resource_get_client(keyboard) == old_client) {
        wl_keyboard_send_leave(keyboard, serial, old_surface->resource);
        wl_keyboard_send_modifiers(keyboard, serial, 0, 0, 0, 0);
      }
    }
  }
  keyboard_surface_ = surface;
  if (surface) {
    const uint32_t serial = wl_display_next_serial(display_);
    wl_array keys;
    wl_array_init(&keys);
    for (uint32_t key : pressed_keys_) {
      auto* slot = static_cast<uint32_t*>(wl_array_add(&keys, sizeof(uint32_t)));
      if (slot) {
        *slot = key;
      }
    }
    wl_client* client = surface->client;
    for (wl_resource* keyboard : keyboards_) {
      if (wl_resource_get_client(keyboard) == client) {
        wl_keyboard_send_enter(keyboard, serial, surface->resource, &keys);
        wl_keyboard_send_modifiers(keyboard, serial, modifiers_depressed_, 0,
                                   modifiers_locked_, 0);
      }
    }
    wl_array_release(&keys);
  }
  // The activated state is part of the toplevel configure state.
  if (old_surface && old_surface->xdg_toplevel) {
    SendConfigure(old_surface);
  }
  if (surface && surface->xdg_toplevel) {
    SendConfigure(surface);
  }
}

Surface* LdeWaylandServer::Server::FocusedWindow() const {
  if (keyboard_surface_ && keyboard_surface_->xdg_toplevel &&
      !keyboard_surface_->is_background) {
    return keyboard_surface_;
  }
  Surface* topmost = nullptr;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!surface->mapped || surface->is_background || !surface->xdg_toplevel) {
      continue;
    }
    if (!topmost || surface->map_order > topmost->map_order) {
      topmost = surface;
    }
  }
  return topmost;
}

void LdeWaylandServer::Server::RefocusAfterDestroy() {
  if (shutting_down_ || !display_) {
    return;
  }
  Surface* next = nullptr;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!surface->mapped || surface->is_background ||
        surface->xdg_toplevel == nullptr) {
      continue;
    }
    if (!next || surface->map_order > next->map_order) {
      next = surface;
    }
  }
  if (!next) {
    next = background_surface_;
  }
  if (next) {
    SetKeyboardFocus(next);
  }
}

void LdeWaylandServer::Server::UpdateModifiers(uint32_t key, bool pressed) {
#if BUILDFLAG(USE_XKBCOMMON)
  if (xkb_state_) {
    // The server's own keymap decides which key sets which modifier, so left
    // and right Alt, AltGr and Caps Lock match what clients decode. XKB key
    // codes are evdev codes plus 8.
    xkb_state_update_key(xkb_state_, key + 8,
                         pressed ? XKB_KEY_DOWN : XKB_KEY_UP);
    modifiers_depressed_ = static_cast<uint32_t>(
        xkb_state_serialize_mods(xkb_state_, XKB_STATE_MODS_DEPRESSED));
    modifiers_locked_ = static_cast<uint32_t>(
        xkb_state_serialize_mods(xkb_state_, XKB_STATE_MODS_LOCKED));
    return;
  }
#endif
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
  // Built-in masks for builds without xkbcommon: Shift, Lock, Control,
  // Mod1 (Alt), Mod4 (Super).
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

  if (grab_surface_id_ != 0) {
    Surface* surface = FindSurface(grab_surface_id_);
    if (!surface) {
      EndGrab(/*send_configure=*/false);
    } else {
      const int px_delta = static_cast<int>(pointer_x_ - grab_start_x_);
      const int py_delta = static_cast<int>(pointer_y_ - grab_start_y_);
      if (!grab_resize_) {
        const int keep_x =
            std::min(kMinWindowSize, std::max(1, grab_start_size_.width()));
        const int keep_y =
            std::min(kMinWindowSize, std::max(1, grab_start_size_.height()));
        const int min_x = keep_x - grab_start_size_.width();
        const int max_x = std::max(0, output_size_.width() - keep_x);
        const int min_y = keep_y - grab_start_size_.height();
        const int max_y = std::max(0, output_size_.height() - keep_y);
        surface->origin =
            gfx::Point(std::clamp(grab_start_origin_.x() + px_delta, min_x, max_x),
                       std::clamp(grab_start_origin_.y() + py_delta, min_y, max_y));
      } else {
        int left = grab_start_origin_.x();
        int top = grab_start_origin_.y();
        int right = left + grab_start_size_.width();
        int bottom = top + grab_start_size_.height();
        if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_LEFT) != 0) {
          left += px_delta;
        }
        if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_RIGHT) != 0) {
          right += px_delta;
        }
        if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_TOP) != 0) {
          top += py_delta;
        }
        if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM) != 0) {
          bottom += py_delta;
        }
        const int min_width =
            std::max(kMinWindowSize, surface->min_size.width());
        const int min_height =
            std::max(kMinWindowSize, surface->min_size.height());
        if (right - left < min_width) {
          if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_LEFT) != 0) {
            left = right - min_width;
          } else {
            right = left + min_width;
          }
        }
        if (bottom - top < min_height) {
          if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_TOP) != 0) {
            top = bottom - min_height;
          } else {
            bottom = top + min_height;
          }
        }
        if (surface->max_size.width() > 0 &&
            right - left > surface->max_size.width()) {
          if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_LEFT) != 0) {
            left = right - surface->max_size.width();
          } else {
            right = left + surface->max_size.width();
          }
        }
        if (surface->max_size.height() > 0 &&
            bottom - top > surface->max_size.height()) {
          if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_TOP) != 0) {
            top = bottom - surface->max_size.height();
          } else {
            bottom = top + surface->max_size.height();
          }
        }
        left = std::max(0, left);
        top = std::max(0, top);
        right = std::min(right, output_size_.width());
        bottom = std::min(bottom, output_size_.height());
        surface->origin = gfx::Point(left, top);
        surface->view_size =
            gfx::Size(std::max(1, right - left), std::max(1, bottom - top));
        surface->view_configured = true;
      }
      UpdatePointerFocus();
      MarkOutputDirty();
      return;
    }
  }

  UpdatePointerFocus();
  if (pointer_surface_) {
    const uint32_t time = NowInMilliseconds();
    wl_client* client = pointer_surface_->client;
    const gfx::Rect rect = OutputRectOf(*pointer_surface_);
    const wl_fixed_t sx = wl_fixed_from_double(pointer_x_ - rect.x());
    const wl_fixed_t sy = wl_fixed_from_double(pointer_y_ - rect.y());
    for (wl_resource* pointer : pointers_) {
      if (wl_resource_get_client(pointer) == client) {
        wl_pointer_send_motion(pointer, time, sx, sy);
      }
    }
  }
  MarkOutputDirty();
}

void LdeWaylandServer::Server::OnPointerButton(uint32_t button, bool pressed) {
  if (grab_surface_id_ != 0) {
    if (!pressed) {
      const bool ends_grab = grab_button_ == 0 || grab_button_ == button;
      if (!ends_grab) {
        return;
      }
      const bool was_client_initiated = grab_client_initiated_;
      EndGrab(/*send_configure=*/true);
      UpdatePointerFocus();
      if (was_client_initiated && pointer_surface_) {
        // The client asked for this move or resize while the button was down;
        // let it see the button release so its implicit grab ends.
        const uint32_t serial = wl_display_next_serial(display_);
        const uint32_t time = NowInMilliseconds();
        wl_client* client = pointer_surface_->client;
        for (wl_resource* pointer : pointers_) {
          if (wl_resource_get_client(pointer) == client) {
            wl_pointer_send_button(pointer, serial, time, button,
                                   WL_POINTER_BUTTON_STATE_RELEASED);
          }
        }
      }
    }
    return;
  }

  if (pressed && popup_grab_id_ != 0) {
    Surface* grab_popup = FindSurface(popup_grab_id_);
    if (!grab_popup || !PointerInPopup(*grab_popup)) {
      DismissPopupGrab();
    }
  }
  UpdatePointerFocus();

  if (pressed) {
    // Alt + left drag moves a window, Alt + right drag resizes it from the
    // bottom-right corner. Client title bars use xdg_toplevel.move/resize.
    Surface* under = SurfaceAt(pointer_x_, pointer_y_);
    const bool alt = (modifiers_depressed_ & (1u << 3)) != 0;
    if (alt && under && !under->is_background && under->xdg_toplevel &&
        (button == BTN_LEFT || button == BTN_RIGHT)) {
      SetKeyboardFocus(under);
      if (button == BTN_LEFT) {
        BeginGrab(under, /*resize=*/false, 0, BTN_LEFT,
                  /*client_initiated=*/false);
      } else {
        BeginGrab(under, /*resize=*/true,
                  XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT, BTN_RIGHT,
                  /*client_initiated=*/false);
      }
      return;
    }
  }

  if (pointer_surface_) {
    const uint32_t serial = wl_display_next_serial(display_);
    const uint32_t time = NowInMilliseconds();
    if (pressed) {
      last_pointer_press_serial_ = serial;
    }
    wl_client* client = pointer_surface_->client;
    for (wl_resource* pointer : pointers_) {
      if (wl_resource_get_client(pointer) == client) {
        wl_pointer_send_button(
            pointer, serial, time, button,
            pressed ? WL_POINTER_BUTTON_STATE_PRESSED
                    : WL_POINTER_BUTTON_STATE_RELEASED);
      }
    }
    // Click-to-focus: the clicked window gets the keyboard and rises to the
    // top of the app windows. The desktop background stays underneath.
    if (pressed) {
      SetKeyboardFocus(pointer_surface_);
      RaiseWindow(pointer_surface_);
    }
  }
  MarkOutputDirty();
}

void LdeWaylandServer::Server::OnPointerAxis(uint32_t axis, double value) {
  if (grab_surface_id_ != 0 || !pointer_surface_) {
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

bool LdeWaylandServer::Server::HandleCompositorKey(uint32_t key,
                                                   bool pressed) {
  if (!input_) {
    return false;
  }
  if (popup_grab_id_ != 0 && key == KEY_ESC && pressed) {
    DismissPopupGrab();
    return true;
  }
  if (!pressed) {
    return false;
  }
  const bool shift = (modifiers_depressed_ & (1u << 0)) != 0;
  const bool alt = (modifiers_depressed_ & (1u << 3)) != 0;
  const bool super = (modifiers_depressed_ & (1u << 6)) != 0;
  if (alt && key == KEY_TAB) {
    CycleFocus(/*reverse=*/shift);
    return true;
  }
  if ((alt && key == KEY_F4) || (super && key == KEY_Q)) {
    CloseFocusedWindow();
    return true;
  }
  if (super) {
    switch (key) {
      case KEY_TAB:
        CycleFocus(/*reverse=*/shift);
        return true;
      case KEY_UP:
        ToggleMaximized(FocusedWindow());
        return true;
      case KEY_DOWN:
        RestoreSurface(FocusedWindow());
        return true;
      case KEY_LEFT:
        TileSurface(FocusedWindow(), /*left=*/true);
        return true;
      case KEY_RIGHT:
        TileSurface(FocusedWindow(), /*left=*/false);
        return true;
      case KEY_F:
        ToggleFullscreen(FocusedWindow());
        return true;
      default:
        break;
    }
  }
  return false;
}

void LdeWaylandServer::Server::CycleFocus(bool reverse) {
  std::vector<Surface*> windows;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (surface->mapped && !surface->is_background &&
        surface->xdg_toplevel != nullptr) {
      windows.push_back(surface);
    }
  }
  if (windows.empty()) {
    return;
  }
  std::sort(windows.begin(), windows.end(),
            [](const Surface* a, const Surface* b) {
              return a->map_order < b->map_order;
            });
  int current = -1;
  for (size_t i = 0; i < windows.size(); ++i) {
    if (windows[i] == keyboard_surface_) {
      current = static_cast<int>(i);
    }
  }
  int next = 0;
  if (current < 0) {
    next = reverse ? 0 : static_cast<int>(windows.size()) - 1;
  } else if (reverse) {
    next = current == 0 ? static_cast<int>(windows.size()) - 1 : current - 1;
  } else {
    next = (current + 1) % static_cast<int>(windows.size());
  }
  Surface* target = windows[next];
  RaiseWindow(target);
  SetKeyboardFocus(target);
  if (drm_) {
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::CloseFocusedWindow() {
  Surface* target = FocusedWindow();
  if (!target || !target->xdg_toplevel ||
      !target->xdg_toplevel->resource) {
    return;
  }
  // xdg-shell asks the client to close itself; the surface goes away when the
  // client destroys it, not before.
  xdg_toplevel_send_close(target->xdg_toplevel->resource);
}

void LdeWaylandServer::Server::OnKey(uint32_t key, bool pressed) {
  if (consumed_keys_.count(key) != 0) {
    // The press was taken as a compositor shortcut; consume its release too.
    if (!pressed) {
      consumed_keys_.erase(key);
    }
    return;
  }
  if (HandleCompositorKey(key, pressed)) {
    if (pressed) {
      consumed_keys_.insert(key);
    }
    const uint32_t previous_depressed = modifiers_depressed_;
    const uint32_t previous_locked = modifiers_locked_;
    UpdateModifiers(key, pressed);
    if (display_ && keyboard_surface_ &&
        (modifiers_depressed_ != previous_depressed ||
         modifiers_locked_ != previous_locked)) {
      const uint32_t serial = wl_display_next_serial(display_);
      wl_client* client = keyboard_surface_->client;
      for (wl_resource* keyboard : keyboards_) {
        if (wl_resource_get_client(keyboard) == client) {
          wl_keyboard_send_modifiers(keyboard, serial, modifiers_depressed_,
                                     0, modifiers_locked_, 0);
        }
      }
    }
    return;
  }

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
    return;
  }
  // This flip carries every frame callback that is pending now. A commit that
  // arrives while the flip is pending waits for the next flip.
  for (auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (surface->frame_callbacks_pending) {
      surface->frame_callbacks_presented = true;
    }
  }
}

void LdeWaylandServer::Server::DrawSurfaceRecursive(uint8_t* dst,
                                                    int width,
                                                    int height,
                                                    int stride,
                                                    Surface* surface,
                                                    int depth) {
  if (!surface || depth > 8) {
    return;
  }
  if (surface->has_committed_frame && !surface->committed_size.IsEmpty()) {
    BlitSurface(dst, width, height, stride, *surface,
                OutputRectOf(*surface));
  }
  for (uint32_t child_id : surface->child_ids) {
    DrawSurfaceRecursive(dst, width, height, stride, FindSurface(child_id),
                         depth + 1);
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

  // Toplevels and popups, bottom to top in map order (the background desktop
  // has order 0). Each one is followed by its subsurfaces.
  std::vector<Surface*> ordered;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!surface->mapped || surface->subsurface != nullptr) {
      continue;
    }
    if (surface->xdg_toplevel == nullptr && surface->xdg_popup == nullptr) {
      continue;
    }
    if (!surface->has_committed_frame || surface->committed_size.IsEmpty()) {
      continue;
    }
    ordered.push_back(surface);
  }
  std::sort(ordered.begin(), ordered.end(),
            [](const Surface* a, const Surface* b) {
              return a->map_order < b->map_order;
            });
  for (Surface* surface : ordered) {
    DrawSurfaceRecursive(draw, width, height, stride, surface, 0);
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
  // Stop() destroys the protocol side, so a stopped server is not started
  // again; make a new object instead of dereferencing a null server_.
  if (!server_ || thread_.joinable()) {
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
