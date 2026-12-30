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
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <wayland-server.h>
#include <linux-dmabuf-unstable-v1-server-protocol.h>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "lumen/wayland/lde_clipboard.h"
#include "lumen/wayland/lde_dmabuf.h"
#include "lumen/wayland/lde_drm_output.h"
#include "lumen/wayland/lde_input.h"
#include "lumen/wayland/lde_titlebar.h"
#include "ui/base/buildflags.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "xdg-decoration-unstable-v1-server-protocol.h"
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
struct XdgDecoration;
struct LdeOutput;
struct OutputBinding;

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
// xdg-decoration v1 has one request and one configure event.
constexpr uint32_t kXdgDecorationVersion = 1;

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

void DeliverWindowList(
    LdeWaylandServer::WindowListCallback on_windows,
    std::vector<LdeWaylandServer::WindowInfo> windows) {
  on_windows.Run(windows);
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
             const std::vector<LdeWaylandServer::OutputInfo>& output_list,
             const LdeWaylandServer::OutputOptions& options);
  void Run(const std::atomic<bool>* running);
  void Shutdown();

  const std::string& socket_name() const { return socket_name_; }
  wl_display* display() { return display_; }
  // True when the server owns a DRM/KMS output and draws server-side title
  // bars. Socket-only mode cannot draw decorations, so clients draw their own.
  bool has_owned_output() const { return drm_ != nullptr; }

  void CreateSurface(wl_client* client, uint32_t version, uint32_t id);
  void DestroySurface(Surface* surface);
  void CommitSurface(Surface* surface);
  void ForgetCallback(uint32_t surface_id, wl_resource* callback);
  Surface* FindSurface(uint32_t id) const;
  void ForgetXdgSurface(uint32_t id);
  void ForgetXdgToplevel(uint32_t id);
  void ForgetXdgPopup(uint32_t id);
  void ForgetXdgDecoration(uint32_t surface_id, XdgDecoration* decoration);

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
  void RepositionPopup(XdgPopup* popup,
                       int32_t x,
                       int32_t y,
                       int32_t width,
                       int32_t height,
                       uint32_t token);

  // xdg_toplevel requests.
  void SetToplevelTitle(Surface* surface, const char* title);
  void SetToplevelAppId(Surface* surface, const char* app_id);
  void SetToplevelMinSize(Surface* surface, int32_t width, int32_t height);
  void SetToplevelMaxSize(Surface* surface, int32_t width, int32_t height);
  void SetToplevelMaximized(Surface* surface, bool maximized);
  void SetToplevelFullscreen(Surface* surface,
                             bool fullscreen,
                             int32_t output_index);
  void StartInteractiveMove(Surface* surface,
                            uint32_t serial,
                            bool client_initiated);
  void StartInteractiveResize(Surface* surface,
                              uint32_t edges,
                              uint32_t serial,
                              bool client_initiated);

  // zxdg_toplevel_decoration_v1.
  void CreateToplevelDecoration(wl_client* client,
                                wl_resource* manager_resource,
                                uint32_t id,
                                wl_resource* toplevel_resource);
  void DecorationSetMode(XdgDecoration* decoration,
                         wl_resource* resource,
                         uint32_t mode);
  void DecorationDestroyed(XdgDecoration* decoration);

  // wl_output resources.
  void BindOutputResource(wl_client* client,
                          LdeOutput* output,
                          uint32_t version,
                          uint32_t id);
  void ForgetOutputBinding(OutputBinding* binding);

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
  void OnPointerAbsolute(double x, double y);
  void OnPointerButton(uint32_t button, bool pressed);
  void OnPointerAxis(uint32_t axis, double value);
  void OnKey(uint32_t key, bool pressed);
  void OnTouchDown(int device, int32_t id, double x, double y);
  void OnTouchMotion(int device, int32_t id, double x, double y);
  void OnTouchUp(int device, int32_t id);
  void OnTouchFrame();
  void OnTouchCancel(int device);
  void MapTouchscreensToOutputs();
  int FindOutputForOutputName(const std::string& name) const;
  gfx::Rect TouchAreaForDevice(int device) const;

  // wl_pointer.set_cursor. |hotspot_x| and |hotspot_y| are surface-local
  // coordinates on |surface_resource|; a null surface hides the cursor until
  // the client sets a new one.
  void SetPointerCursor(wl_client* client,
                        wl_resource* surface_resource,
                        int32_t hotspot_x,
                        int32_t hotspot_y);
  void NoteSurfaceTookWindowRole(Surface* surface);

  void PostFrame(LdeWaylandServer::Frame frame);
  void PostClosed(uint32_t surface_id);

  void SetWindowListCallback(LdeWaylandServer::WindowListCallback callback);
  void PostFocusWindow(uint32_t surface_id);
  void PostMinimizeWindow(uint32_t surface_id);

 private:
  static int OnDrmEvent(int fd, uint32_t mask, void* data);
  static int OnInputEvent(int fd, uint32_t mask, void* data);
  static int OnWindowCommandEvent(int fd, uint32_t mask, void* data);

  // A UI-thread request the server loop runs on its own thread.
  struct WindowCommand {
    enum class Type { kFocus, kMinimize, kRefreshWindowList };
    Type type = Type::kRefreshWindowList;
    uint32_t surface_id = 0;
  };
  void PostWindowCommand(WindowCommand command);
  void HandleWindowCommands();
  void FocusWindowSurface(Surface* surface);
  void MinimizeWindowSurface(Surface* surface);
  std::vector<LdeWaylandServer::WindowInfo> BuildWindowList() const;
  void NotifyWindowsChanged();

  void InitKeymap();
  void SendFrameCallbacks(Surface* surface);
  void CompleteFrameCallbacks();
  void UnmapSurface(Surface* surface);
  void UpdatePointerFocus();
  void ApplyPointerPosition();
  void SetKeyboardFocus(Surface* surface);
  void RefocusAfterDestroy();
  void SendPointerEnter(wl_resource* pointer, Surface* surface);
  void SendKeyboardEnter(wl_resource* keyboard, Surface* surface);
  void UpdateModifiers(uint32_t key, bool pressed);
  void UpdateCursorFromSurface(Surface* surface);
  void ClearPointerCursorImage(Surface* surface);
  void ResetPointerCursor();
  void SyncPointerCursorForFocus(wl_client* focus_client);
  bool ClientHasTouchResource(wl_client* client) const;
  void SendTouchDown(Surface* surface,
                     int32_t id,
                     double x,
                     double y);
  void SendTouchMotion(Surface* surface,
                       int32_t id,
                       double x,
                       double y);
  void SendTouchUp(wl_client* client, int32_t id);
  void SendTouchFrameToClient(wl_client* client);
  void SendTouchCancel(wl_client* client,
                       const std::set<int32_t>& active_ids);
  void ClearTouchSequence();
  int DecorHeight(const Surface& surface) const;
  gfx::Rect ContentRectOf(const Surface& surface) const;
  gfx::Rect WindowRectOf(const Surface& surface) const;
  gfx::Rect OutputRectOf(const Surface& surface) const;
  size_t FindOutputAt(double x, double y) const;
  size_t OutputForSurface(const Surface& surface) const;
  bool AssignBackground(Surface* surface, const gfx::Size& logical);
  void ReleaseBackground(Surface* surface);
  Surface* FallbackBackground() const;
  void UpdateSurfaceOutputs(Surface* surface);
  void RefreshSurfaceOutputs();
  void LeaveAllOutputs(Surface* surface, bool send_events);
  uint32_t EffectiveDecorationMode(const Surface& surface) const;
  void ApplyDecorationMode(Surface* surface,
                           bool server_side,
                           bool send_configure);
  void RecomputeManagedGeometry(Surface* surface);
  Surface* WindowAt(double x, double y) const;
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
  // Marks the outputs under the old and the new pointer position for a
  // cursor-only update, so a pointer move does not recompose the scene.
  void MarkCursorMoved(double old_x, double old_y);
  void PresentOutputIfReady();
  bool HandleStartDrag(wl_client* client,
                       wl_resource* origin,
                       wl_resource* icon);
  void HandleEndDrag();
  bool DragPointerPosition(double* x, double* y) const;
  bool DragSurfaceAt(double x,
                     double y,
                     wl_resource** surface,
                     double* local_x,
                     double* local_y) const;
  // Rebuilds the cached scene of an output, copies it to the draw buffer and
  // draws the cursor. Returns false when the buffer is not usable.
  bool ComposeOutput(size_t output_index);
  // Copies an already valid scene cache to the draw buffer and redraws only
  // the cursor. Used when nothing but the pointer moved.
  bool ComposeCursorOnly(size_t output_index);
  // Copies the cached scene of an output into its DRM draw buffer.
  bool BlitSceneToDrawBuffer(size_t output_index);
  void DrawSurfaceRecursive(uint8_t* dst,
                            const LdeOutput& output,
                            int stride,
                            Surface* surface,
                            int depth);
  void DrawDragIcon(uint8_t* dst,
                    int width,
                    int height,
                    int stride,
                    const LdeOutput& output);
  void DrawCursor(uint8_t* dst,
                  int width,
                  int height,
                  int stride,
                  double px,
                  double py);

  wl_display* display_ = nullptr;
  std::string socket_name_;
  // Every output this server publishes and composes. The desktop is the
  // bounding box of their rectangles; outputs never overlap.
  std::vector<std::unique_ptr<LdeOutput>> outputs_;
  gfx::Size desktop_size_;
  uint32_t next_surface_id_ = 1;

  std::map<uint32_t, std::unique_ptr<Surface>> surfaces_;

  LdeWaylandServer::FrameCallback on_frame_;
  LdeWaylandServer::ClosedCallback on_closed_;
  scoped_refptr<base::SequencedTaskRunner> ui_runner_;

  // Dock requests from the UI thread and the window list callback. Guarded by
  // window_mutex_; the eventfd wakes the server loop to run the commands.
  std::mutex window_mutex_;
  int window_command_fd_ = -1;
  wl_event_source* window_command_source_ = nullptr;
  std::vector<WindowCommand> pending_window_commands_;
  LdeWaylandServer::WindowListCallback window_list_callback_;

  // Server-owned outputs, seat input and clipboard (OutputOptions::use_drm or
  // socket mode). drm_ is null in the socket-only role, where another
  // compositor owns the display and the seat.
  std::unique_ptr<LdeDrmOutput> drm_;
  std::unique_ptr<LdeInput> input_;
  std::unique_ptr<LdeClipboard> clipboard_;
  // The wl_surface a client handed to start_drag as its drag icon. It has the
  // drag-icon role and its committed picture is drawn at the pointer; it is
  // never mapped or composed as a window.
  Surface* drag_icon_surface_ = nullptr;
  wl_event_source* drm_event_source_ = nullptr;
  std::vector<wl_event_source*> input_event_sources_;
  bool shutting_down_ = false;
  uint64_t next_map_order_ = 0;
  int next_cascade_step_ = 0;

  // The full-output background surface of each output (LDE's own desktop when
  // the session is self-hosted), the client that owns them, and the popup that
  // holds the pointer grab.
  std::vector<Surface*> background_surfaces_;
  wl_client* desktop_client_ = nullptr;
  uint32_t popup_grab_id_ = 0;

  // The wl_output resources every client bound, so enter/leave events can be
  // sent on the resource of the right client.
  std::vector<std::unique_ptr<OutputBinding>> output_bindings_;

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

  // Client-set pointer cursor. With |cursor_set_| false the server draws its
  // built-in arrow. With true and |cursor_hidden_| true (set_cursor(NULL) or a
  // detached cursor buffer) the pointer is hidden; otherwise the server draws
  // |cursor_pixels_| when |cursor_has_image_| is true, and falls back to the
  // built-in arrow until the cursor surface commits a usable image.
  bool cursor_set_ = false;
  bool cursor_hidden_ = false;
  Surface* cursor_surface_ = nullptr;
  wl_client* cursor_client_ = nullptr;
  int32_t cursor_hotspot_x_ = 0;
  int32_t cursor_hotspot_y_ = 0;
  int32_t cursor_scale_ = 1;
  bool cursor_has_image_ = false;
  bool cursor_opaque_ = false;
  gfx::Size cursor_size_;
  std::vector<uint8_t> cursor_pixels_;

  // Touch contact sequence. All contacts in one sequence go to the client of
  // |touch_surface_|; |touch_frame_clients_| remembers every client that needs
  // the frame event even after the last up cleared the focus (or when a report
  // lifts all contacts on one client and starts on another). A client without
  // a bound wl_touch resource gets a left pointer click instead.
  Surface* touch_surface_ = nullptr;
  std::set<wl_client*> touch_frame_clients_;
  std::set<int32_t> touch_ids_;
  bool touch_pointer_emulation_ = false;
  int32_t touch_pointer_contact_ = -1;
  bool touch_pointer_button_sent_ = false;
  // Output index for each input device index; -1 means the first output.
  std::vector<int> touchscreen_outputs_;
  // Input device index that owns each active contact id.
  std::map<int32_t, int> touch_contact_devices_;

  std::string keymap_text_;
  xkb_state* xkb_state_ = nullptr;
  double pointer_x_ = 0;
  double pointer_y_ = 0;
  // Pointer position of the last presented frame, so a cursor-only update
  // knows which output still shows the old cursor.
  double cursor_presented_x_ = -1.0;
  double cursor_presented_y_ = -1.0;
  // Title bar double-click detection (toggle maximize).
  uint32_t last_titlebar_surface_id_ = 0;
  base::TimeTicks last_titlebar_press_time_;
  double last_titlebar_press_x_ = 0.0;
  double last_titlebar_press_y_ = 0.0;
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

// One output of the server: its desktop rectangle, mode details and the
// wl_output global published for it. Owned by Server::outputs_.
struct LdeOutput {
  Server* server = nullptr;
  size_t index = 0;
  gfx::Rect rect;
  int32_t refresh_milli_hz = 60000;
  std::string name;
  // DRM connector name (e.g. "HDMI-A-1") for matching udev WL_OUTPUT values.
  std::string connector_name;
  wl_global* global = nullptr;
  // True when this output needs a new frame composed and presented.
  bool dirty = true;
  // True when only the software cursor moved since the last presented frame.
  bool cursor_dirty = false;
  // The scene (background, windows, title bars, drag icon) without the cursor,
  // tightly packed XRGB8888 rows. A cursor-only update copies this instead of
  // recomposing every surface.
  std::vector<uint8_t> scene_pixels;
  bool scene_valid = false;
};

// One client's binding of a wl_output global. Owned by
// Server::output_bindings_ until the client destroys the resource.
struct OutputBinding {
  Server* server = nullptr;
  LdeOutput* output = nullptr;
  wl_resource* resource = nullptr;
  wl_client* client = nullptr;
};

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
  // Set when title or app_id changed; a socket-mode commit without a new
  // buffer sends a metadata-only Frame to update the Aura window.
  bool metadata_dirty = false;
  gfx::Size min_size;
  gfx::Size max_size;

  // Placement in output coordinates. |origin| and |view_size| are the logical
  // rectangle of a toplevel window on the output. Popups and subsurfaces are
  // placed relative to their parent each time the output is composed.
  bool mapped = false;
  // The first full-output toplevel (LDE's own Ash desktop in the self-hosted
  // session) stays on the background layer and never rises above app windows.
  bool is_background = false;
  // True once a client named this surface in wl_pointer.set_cursor. A cursor
  // surface is never mapped or composed as a window; its committed picture is
  // copied into the server's cursor state instead.
  bool is_cursor = false;
  // True while the surface is the icon of an active drag-and-drop session.
  // Like a cursor surface it is never mapped or composed as a window; its
  // committed picture is drawn at the pointer plus its content offset.
  bool is_drag_icon = false;
  // Pending wl_surface.attach offsets and wl_surface.offset deltas for the next
  // commit, and the accumulated content offset of the committed content.
  int32_t pending_offset_x = 0;
  int32_t pending_offset_y = 0;
  int32_t offset_x = 0;
  int32_t offset_y = 0;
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
  // Minimized windows stay mapped for their client but are not composed,
  // hit-tested, focused or cycled until they are restored.
  bool minimized = false;
  // Frame callbacks wait for the page flip that presents this commit.
  // |frame_callbacks_presented| is set when a flip that contains them is
  // queued, so callbacks from a later commit are not answered early.
  bool frame_callbacks_pending = false;
  bool frame_callbacks_presented = false;

  // Server-side title bar state. |server_side_decorated| is true when the
  // compositor draws decorations for this toplevel (in DRM mode, unless the
  // client asked for client-side decorations); |xdg_decoration| is the
  // client's zxdg_toplevel_decoration_v1 object, when it made one.
  XdgDecoration* xdg_decoration = nullptr;
  bool server_side_decorated = false;
  // The initial xdg_toplevel configure is sent after the client's first
  // xdg_surface commit, as xdg-shell requires.
  bool initial_configure_sent = false;
  // Output this toplevel is fullscreen on, or -1 to pick by position.
  // |background_output| is the output a background desktop surface covers.
  int32_t fullscreen_output = -1;
  int32_t background_output = -1;
  // Output resources this surface was told it entered, for leave events.
  struct EnteredOutput {
    uint32_t output_index = 0;
    wl_resource* resource = nullptr;
  };
  std::vector<EnteredOutput> entered_outputs;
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

// A zxdg_toplevel_decoration_v1 object for a toplevel surface.
struct XdgDecoration {
  Server* server = nullptr;
  uint32_t surface_id = 0;
  wl_resource* resource = nullptr;
  uint32_t preferred_mode = ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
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

  // The attach x/y offsets are relative to the previous content update. They
  // move a drag icon; other roles ignore them in this server.
  surface->pending_offset_x += x;
  surface->pending_offset_y += y;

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

void SurfaceOffset(wl_client*,
                   wl_resource* resource,
                   int32_t x,
                   int32_t y) {
  Surface* surface = SurfaceOf(resource);
  if (!surface) {
    return;
  }
  // wl_surface.offset moves the content relative to the previous update. The
  // compositor publishes wl_compositor v4, below this request's version 5, but
  // keep the state ready for drag icons if the version rises.
  surface->pending_offset_x += x;
  surface->pending_offset_y += y;
}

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
  server->NoteSurfaceTookWindowRole(surface);
  server->AttachSubsurface(subsurface, surface, parent);
}

const struct wl_subcompositor_interface kSubcompositorImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
    .get_subsurface = SubcompositorGetSubsurface,
};

// wl_output. One global is published per output; the client waits for a mode
// and a done, or it never finishes connecting, so both are sent as soon as the
// client binds the global.
void OutputRelease(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

const struct wl_output_interface kOutputImpl = {
    .release = OutputRelease,
};

void BindOutput(wl_client* client, void* data, uint32_t version, uint32_t id) {
  auto* output = static_cast<LdeOutput*>(data);
  if (output && output->server) {
    output->server->BindOutputResource(client, output, version, id);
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
                      wl_resource* resource,
                      uint32_t,
                      wl_resource* surface_resource,
                      int32_t hotspot_x,
                      int32_t hotspot_y) {
  Server* server = ServerOf(resource);
  if (server) {
    server->SetPointerCursor(wl_resource_get_client(resource),
                             surface_resource, hotspot_x, hotspot_y);
  }
}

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
  // A client waits for the keymap before it turns key events into keys, and
  // the enter event comes after the keymap.
  server->SendKeymap(keyboard);
  server->AddKeyboardResource(keyboard);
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
void XdgPopupReposition(wl_client*,
                        wl_resource* resource,
                        wl_resource* positioner_resource,
                        uint32_t token) {
  auto* popup = static_cast<XdgPopup*>(wl_resource_get_user_data(resource));
  if (!popup || !popup->server) {
    return;
  }
  if (!wl_resource_instance_of(positioner_resource, &xdg_positioner_interface,
                               &kPositionerImpl)) {
    wl_resource_post_error(resource, XDG_WM_BASE_ERROR_INVALID_POSITIONER,
                           "xdg_popup.reposition needs an xdg_positioner");
    return;
  }
  Positioner* positioner = PositionerOf(positioner_resource);
  if (!positioner || !positioner->has_size || positioner->width <= 0 ||
      positioner->height <= 0 || positioner->width > kMaxSurfaceDimension ||
      positioner->height > kMaxSurfaceDimension) {
    wl_resource_post_error(resource, XDG_WM_BASE_ERROR_INVALID_POSITIONER,
                           "xdg_popup.reposition needs a sized positioner");
    return;
  }
  auto clamp_coord = [](int64_t value) {
    return static_cast<int32_t>(std::clamp<int64_t>(value, -32768, 32768));
  };
  const int32_t x = clamp_coord(static_cast<int64_t>(positioner->anchor_x) +
                                positioner->offset_x);
  const int32_t y = clamp_coord(static_cast<int64_t>(positioner->anchor_y) +
                                positioner->offset_y);
  popup->server->RepositionPopup(popup, x, y, positioner->width,
                                 positioner->height, token);
}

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
    .reposition = XdgPopupReposition,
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
  xdg_surface->server->NoteSurfaceTookWindowRole(surface);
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

void ToplevelSetFullscreen(wl_client*,
                           wl_resource* resource,
                           wl_resource* output) {
  if (Surface* surface = ToplevelSurface(resource)) {
    int32_t output_index = -1;
    if (output && wl_resource_instance_of(output, &wl_output_interface,
                                           &kOutputImpl)) {
      auto* binding =
          static_cast<OutputBinding*>(wl_resource_get_user_data(output));
      if (binding && binding->output) {
        output_index = static_cast<int32_t>(binding->output->index);
      }
    }
    surface->server->SetToplevelFullscreen(surface, /*fullscreen=*/true,
                                           output_index);
  }
}

void ToplevelUnsetFullscreen(wl_client*, wl_resource* resource) {
  if (Surface* surface = ToplevelSurface(resource)) {
    surface->server->SetToplevelFullscreen(surface, /*fullscreen=*/false, -1);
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
  xdg_surface->server->NoteSurfaceTookWindowRole(surface);
  surface->xdg_toplevel = object;
  // DRM sessions draw server-side title bars by default; socket-only sessions
  // cannot draw decorations, so there the client draws its own.
  surface->server_side_decorated = xdg_surface->server->has_owned_output();
  surface->initial_configure_sent = false;
  // The initial configure is sent after the client's first xdg_surface commit
  // (CommitSurface), as xdg-shell requires. Size 0x0 lets the client choose its
  // own size; LDE resizes the window to the buffer the client sends.
}

// zxdg_decoration_manager_v1: the compositor draws title bars in DRM mode.
void DecorationManagerDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

void DecorationSetMode(wl_client*, wl_resource* resource, uint32_t mode) {
  auto* decoration =
      static_cast<XdgDecoration*>(wl_resource_get_user_data(resource));
  if (decoration && decoration->server) {
    decoration->server->DecorationSetMode(decoration, resource, mode);
  }
}

void DecorationUnsetMode(wl_client*, wl_resource* resource) {
  auto* decoration =
      static_cast<XdgDecoration*>(wl_resource_get_user_data(resource));
  if (!decoration || !decoration->server) {
    return;
  }
  // Reset to the compositor's default: server-side when it owns an output,
  // client-side otherwise.
  const uint32_t mode =
      decoration->server->has_owned_output()
          ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
          : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
  decoration->server->DecorationSetMode(decoration, resource, mode);
}

const struct zxdg_toplevel_decoration_v1_interface kDecorationImpl = {
    .destroy = [](wl_client*, wl_resource* resource) {
      wl_resource_destroy(resource);
    },
    .set_mode = DecorationSetMode,
    .unset_mode = DecorationUnsetMode,
};

void DecorationResourceDestroyed(wl_resource* resource) {
  auto* decoration =
      static_cast<XdgDecoration*>(wl_resource_get_user_data(resource));
  if (!decoration) {
    return;
  }
  if (decoration->server) {
    decoration->server->DecorationDestroyed(decoration);
  } else {
    delete decoration;
  }
}

void DecorationManagerGetToplevelDecoration(wl_client* client,
                                            wl_resource* resource,
                                            uint32_t id,
                                            wl_resource* toplevel) {
  Server* server = ServerOf(resource);
  if (server) {
    server->CreateToplevelDecoration(client, resource, id, toplevel);
  }
}

const struct zxdg_decoration_manager_v1_interface kDecorationManagerImpl = {
    .destroy = DecorationManagerDestroy,
    .get_toplevel_decoration = DecorationManagerGetToplevelDecoration,
};

void BindXdgDecorationManager(wl_client* client,
                              void* data,
                              uint32_t version,
                              uint32_t id) {
  auto* server = static_cast<Server*>(data);
  wl_resource* resource = wl_resource_create(
      client, &zxdg_decoration_manager_v1_interface,
      std::min(version, kXdgDecorationVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kDecorationManagerImpl, server,
                                 nullptr);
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
    const std::vector<LdeWaylandServer::OutputInfo>& output_list,
    const LdeWaylandServer::OutputOptions& options) {
  shutting_down_ = false;
  // Own the display first: with use_drm the modes of the outputs decide both
  // their size and the desktop layout.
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
  }

  // Build the output table: one wl_output per display and one desktop that is
  // the bounding box of all of them.
  desktop_size_ = gfx::Size();
  auto add_output = [this](const gfx::Point& origin, const gfx::Size& size,
                           int32_t refresh_milli_hz, const std::string& name,
                           const std::string& connector_name) {
    auto output = std::make_unique<LdeOutput>();
    output->server = this;
    output->index = outputs_.size();
    output->rect = gfx::Rect(origin, size);
    output->refresh_milli_hz =
        refresh_milli_hz > 0 ? refresh_milli_hz : kOutputRefreshMilliHz;
    output->name =
        name.empty() ? "LDE-" + std::to_string(output->index + 1) : name;
    output->connector_name = connector_name;
    output->dirty = true;
    desktop_size_ = gfx::Size(
        std::max(desktop_size_.width(), output->rect.right()),
        std::max(desktop_size_.height(), output->rect.bottom()));
    outputs_.push_back(std::move(output));
  };
  if (drm_) {
    for (size_t i = 0; i < drm_->output_count(); ++i) {
      const LdeDrmOutput::Output& output = drm_->output(i);
      add_output(output.origin, output.size, output.refresh_milli_hz,
                 output.name, output.connector_name);
    }
  } else {
    for (const LdeWaylandServer::OutputInfo& info : output_list) {
      if (info.size.IsEmpty()) {
        continue;
      }
      add_output(info.origin, info.size, info.refresh_milli_hz, info.name,
                 std::string());
    }
  }
  if (outputs_.empty()) {
    add_output(gfx::Point(), gfx::Size(1280, 800), kOutputRefreshMilliHz,
               "LDE-1", std::string());
  }
  background_surfaces_.assign(outputs_.size(), nullptr);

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
  for (auto& output : outputs_) {
    output->global = wl_global_create(display_, &wl_output_interface,
                                      kOutputVersion, output.get(), BindOutput);
    if (!output->global) {
      LOG(ERROR) << "Could not publish wl_output for " << output->name << ".";
      Shutdown();
      return false;
    }
  }
  wl_global_create(display_, &wl_seat_interface, kSeatVersion, this, BindSeat);
  wl_global_create(display_, &xdg_wm_base_interface, kXdgShellVersion, this,
                   BindWmBase);
  wl_global_create(display_, &zxdg_decoration_manager_v1_interface,
                   kXdgDecorationVersion, this, BindXdgDecorationManager);
  wl_global_create(display_, &zwp_linux_dmabuf_v1_interface,
                   kLinuxDmabufVersion, this, BindLinuxDmabuf);

  // The clipboard is optional: a failure to publish wl_data_device_manager
  // leaves copy-and-paste off but does not stop the desktop.
  clipboard_ = std::make_unique<LdeClipboard>();
  if (!clipboard_->Init(display_)) {
    LOG(WARNING) << "Could not publish wl_data_device_manager; the clipboard "
                    "stays off.";
    clipboard_.reset();
  } else {
    LdeClipboard::DragHooks hooks;
    hooks.start = base::BindRepeating(&Server::HandleStartDrag,
                                      base::Unretained(this));
    hooks.end = base::BindRepeating(&Server::HandleEndDrag,
                                    base::Unretained(this));
    hooks.pointer_position = base::BindRepeating(
        &Server::DragPointerPosition, base::Unretained(this));
    hooks.surface_at = base::BindRepeating(&Server::DragSurfaceAt,
                                           base::Unretained(this));
    clipboard_->SetDragHooks(std::move(hooks));
  }

  wl_event_loop* event_loop = wl_display_get_event_loop(display_);

  if (drm_) {
    // Wakeup for dock clicks, which run on the UI thread and must reach the
    // window state on the server thread.
    window_command_fd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (window_command_fd_ >= 0) {
      window_command_source_ = wl_event_loop_add_fd(
          event_loop, window_command_fd_, WL_EVENT_READABLE,
          &Server::OnWindowCommandEvent, this);
      if (!window_command_source_) {
        close(window_command_fd_);
        window_command_fd_ = -1;
      }
    }
    if (window_command_fd_ < 0) {
      LOG(WARNING) << "Could not create the window command wakeup; dock clicks "
                      "cannot focus or minimize client windows.";
    }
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
    callbacks.on_pointer_absolute =
        base::BindRepeating(&Server::OnPointerAbsolute, base::Unretained(this));
    callbacks.on_pointer_button =
        base::BindRepeating(&Server::OnPointerButton, base::Unretained(this));
    callbacks.on_pointer_axis =
        base::BindRepeating(&Server::OnPointerAxis, base::Unretained(this));
    callbacks.on_key =
        base::BindRepeating(&Server::OnKey, base::Unretained(this));
    callbacks.on_touch_down =
        base::BindRepeating(&Server::OnTouchDown, base::Unretained(this));
    callbacks.on_touch_motion =
        base::BindRepeating(&Server::OnTouchMotion, base::Unretained(this));
    callbacks.on_touch_up =
        base::BindRepeating(&Server::OnTouchUp, base::Unretained(this));
    callbacks.on_touch_frame =
        base::BindRepeating(&Server::OnTouchFrame, base::Unretained(this));
    callbacks.on_touch_cancel =
        base::BindRepeating(&Server::OnTouchCancel, base::Unretained(this));
    if (input_->Start(std::move(callbacks))) {
      MapTouchscreensToOutputs();
      for (int fd : input_->fds()) {
        wl_event_source* source = wl_event_loop_add_fd(
            event_loop, fd, WL_EVENT_READABLE, &Server::OnInputEvent, this);
        if (source) {
          input_event_sources_.push_back(source);
        }
      }
      pointer_x_ = desktop_size_.width() / 2.0;
      pointer_y_ = desktop_size_.height() / 2.0;
      InitKeymap();
      LOG(INFO) << "Seat reads " << input_->fds().size()
                << " input device(s): keyboard "
                << (input_->has_keyboard() ? "yes" : "no") << ", pointer "
                << (input_->has_pointer() ? "yes" : "no") << ", touch "
                << (input_->has_touch() ? "yes" : "no") << ".";
    } else {
      input_.reset();
    }
  }

  LOG(INFO) << "Publishing " << outputs_.size() << " output(s): desktop "
            << desktop_size_.width() << "x" << desktop_size_.height() << ".";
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
  if (window_command_source_) {
    wl_event_source_remove(window_command_source_);
    window_command_source_ = nullptr;
  }
  {
    std::lock_guard<std::mutex> lock(window_mutex_);
    pending_window_commands_.clear();
    window_list_callback_ = base::NullCallback();
    if (window_command_fd_ >= 0) {
      close(window_command_fd_);
      window_command_fd_ = -1;
    }
  }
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
    // The clipboard holds no protocol objects after its clients are gone; the
    // display's global tables are destroyed next.
    if (clipboard_) {
      clipboard_->Shutdown();
      clipboard_.reset();
    }
    wl_display_destroy(display_);
    display_ = nullptr;
  }
  clipboard_.reset();
  surfaces_.clear();
  output_bindings_.clear();
  outputs_.clear();
  background_surfaces_.clear();
  desktop_client_ = nullptr;
  desktop_size_ = gfx::Size();
  pointers_.clear();
  keyboards_.clear();
  touches_.clear();
  pointer_surface_ = nullptr;
  keyboard_surface_ = nullptr;
  cursor_presented_x_ = -1.0;
  cursor_presented_y_ = -1.0;
  last_titlebar_surface_id_ = 0;
  last_titlebar_press_time_ = base::TimeTicks();
  last_titlebar_press_x_ = 0.0;
  last_titlebar_press_y_ = 0.0;
  drag_icon_surface_ = nullptr;
  cursor_set_ = false;
  cursor_hidden_ = false;
  cursor_surface_ = nullptr;
  cursor_client_ = nullptr;
  cursor_hotspot_x_ = 0;
  cursor_hotspot_y_ = 0;
  cursor_scale_ = 1;
  cursor_has_image_ = false;
  cursor_opaque_ = false;
  cursor_size_ = gfx::Size();
  cursor_pixels_.clear();
  touch_surface_ = nullptr;
  touch_frame_clients_.clear();
  touch_ids_.clear();
  touch_pointer_emulation_ = false;
  touch_pointer_contact_ = -1;
  touch_pointer_button_sent_ = false;
  touch_contact_devices_.clear();
  touchscreen_outputs_.clear();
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

  if (drm_) {
    drm_->Stop();
    drm_.reset();
  }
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
  surface->mapped = false;
  if (clipboard_) {
    clipboard_->OnSurfaceRemoved(surface->resource);
  }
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
  // The Surface object is freed when surfaces_ erases it below; keep the
  // client pointer, which the cleanup after erasing still needs.
  wl_client* surface_client = surface->client;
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
  if (touch_surface_ == surface) {
    if (!shutting_down_) {
      if (touch_pointer_emulation_) {
        // Release a synthetic left button before the client loses its surface
        // so it never keeps an implicit pointer grab from a dead touch.
        if (touch_pointer_button_sent_ || grab_surface_id_ == id) {
          OnPointerButton(BTN_LEFT, false);
        }
      } else {
        SendTouchCancel(surface->client, touch_ids_);
      }
    }
    ClearTouchSequence();
  }
  if (cursor_surface_ == surface) {
    ResetPointerCursor();
  }
  if (grab_surface_id_ == id) {
    EndGrab(/*send_configure=*/false);
  }
  ReleaseBackground(surface);
  LeaveAllOutputs(surface, /*send_events=*/false);
  if (surface->xdg_decoration) {
    surface->xdg_decoration->surface_id = 0;
    surface->xdg_decoration = nullptr;
  }
  surfaces_.erase(id);
  if (last_titlebar_surface_id_ == id) {
    last_titlebar_surface_id_ = 0;
    last_titlebar_press_time_ = base::TimeTicks();
  }
  if (was_pointer_focus) {
    pointer_surface_ = nullptr;
    if (cursor_client_ && cursor_client_ == surface_client) {
      ResetPointerCursor();
    }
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
  NotifyWindowsChanged();
  PostClosed(id);
}

void LdeWaylandServer::Server::CommitSurface(Surface* surface) {
  // wl_surface.set_buffer_scale takes effect on commit.
  surface->buffer_scale = surface->requested_scale;
  // Attach offsets and wl_surface.offset deltas accumulate into the content
  // offset of the committed content (used to place a drag icon).
  surface->offset_x += surface->pending_offset_x;
  surface->offset_y += surface->pending_offset_y;
  surface->pending_offset_x = 0;
  surface->pending_offset_y = 0;

  // xdg-shell: the initial toplevel configure is sent after the first
  // xdg_surface commit. Size 0x0 lets the client choose its own size.
  if (surface->xdg_surface && !surface->initial_configure_sent) {
    surface->initial_configure_sent = true;
    if (surface->xdg_toplevel && surface->xdg_toplevel->resource &&
        surface->xdg_surface->resource && display_) {
      const bool server_side =
          EffectiveDecorationMode(*surface) ==
          ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
      const bool managed = surface->maximized || surface->fullscreen ||
                           surface->tiled_left || surface->tiled_right;
      if (managed) {
        // The client asked to be maximized, tiled or fullscreen before its
        // first commit: the initial configure carries that state and size.
        RecomputeManagedGeometry(surface);
        SendConfigure(surface);
      } else {
        ApplyDecorationMode(surface, server_side, /*send_configure=*/false);
        wl_array states;
        wl_array_init(&states);
        xdg_toplevel_send_configure(surface->xdg_toplevel->resource, 0, 0,
                                    &states);
        wl_array_release(&states);
        xdg_surface_send_configure(surface->xdg_surface->resource,
                                   wl_display_next_serial(display_));
      }
    }
  }

  if (surface->pending_null_attach) {
    // The client detached its buffer and committed: the surface has no
    // contents and is unmapped until a new buffer is attached.
    surface->pending_null_attach = false;
    surface->has_frame = false;
    surface->frame_pixels.clear();
    surface->has_committed_frame = false;
    surface->committed_pixels.clear();
    ClearPointerCursorImage(surface);
    if (surface->is_drag_icon && drm_) {
      MarkOutputDirty();
    }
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
      if (surface->is_cursor && cursor_surface_ == surface) {
        UpdateCursorFromSurface(surface);
      }

      const gfx::Size logical = LogicalSize(*surface);
      if (!surface->mapped) {
        if (surface->xdg_toplevel != nullptr) {
          surface->mapped = true;
          surface->server_side_decorated =
              EffectiveDecorationMode(*surface) ==
              ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
          if (AssignBackground(surface, logical)) {
            // LDE's own desktop stays on the background layer, so a click on
            // the desktop never covers an app window.
            if (keyboard_surface_ == nullptr) {
              SetKeyboardFocus(surface);
            }
          } else {
            surface->map_order = ++next_map_order_;
            surface->background_output = -1;
            // Put the window on the output under the pointer, cascaded and
            // kept inside the desktop (or on the output it asked to be
            // fullscreen on).
            size_t target = FindOutputAt(pointer_x_, pointer_y_);
            if (surface->fullscreen && surface->fullscreen_output >= 0 &&
                static_cast<size_t>(surface->fullscreen_output) <
                    outputs_.size()) {
              target = static_cast<size_t>(surface->fullscreen_output);
            }
            const gfx::Rect bounds =
                outputs_.empty()
                    ? gfx::Rect(gfx::Point(), desktop_size_)
                    : outputs_[target]->rect;
            const int decor = DecorHeight(*surface);
            const int max_x = std::max(
                desktop_size_.width() - logical.width(), 0);
            const int max_y = std::max(
                desktop_size_.height() - (logical.height() + decor), 0);
            const int step = next_cascade_step_++ % kMaxCascadeSteps;
            int origin_x = bounds.x() + step * kCascadeOffsetPx;
            int origin_y = bounds.y() + step * kCascadeOffsetPx;
            origin_x = std::clamp(origin_x, std::min(bounds.x(), max_x),
                                  std::max(bounds.x(), max_x));
            origin_y = std::clamp(origin_y, std::min(bounds.y(), max_y),
                                  std::max(bounds.y(), max_y));
            surface->origin = gfx::Point(origin_x, origin_y);
            surface->view_size = logical;
            if (surface->maximized || surface->fullscreen ||
                surface->tiled_left || surface->tiled_right) {
              RecomputeManagedGeometry(surface);
            }
            // A new app window takes the keyboard focus, like a desktop that
            // opens windows in front of the session.
            SetKeyboardFocus(surface);
          }
          UpdateSurfaceOutputs(surface);
          UpdatePointerFocus();
          NotifyWindowsChanged();
        } else if (surface->xdg_popup != nullptr) {
          surface->mapped = true;
          surface->map_order = ++next_map_order_;
          surface->view_size =
              surface->xdg_popup->width > 0 && surface->xdg_popup->height > 0
                  ? gfx::Size(surface->xdg_popup->width,
                              surface->xdg_popup->height)
                  : logical;
          UpdateSurfaceOutputs(surface);
          UpdatePointerFocus();
        } else if (surface->subsurface != nullptr) {
          surface->mapped = true;
          surface->view_size = logical;
          UpdateSurfaceOutputs(surface);
          UpdatePointerFocus();
        }
      } else {
        // A mapped toplevel takes the size of its buffer unless the server
        // owns its rectangle (maximized, tiled, fullscreen or being resized).
        if (surface->xdg_toplevel != nullptr && !surface->is_background &&
            !surface->view_configured && !surface->minimized) {
          if (!(surface->maximized || surface->fullscreen ||
                surface->tiled_left || surface->tiled_right)) {
            surface->view_size = logical;
            // A window that grows stays inside the desktop bounds.
            const int decor = DecorHeight(*surface);
            const int outer_w = surface->view_size.width();
            const int outer_h = surface->view_size.height() + decor;
            surface->origin.set_x(std::clamp(
                surface->origin.x(), 0,
                std::max(desktop_size_.width() - outer_w, 0)));
            surface->origin.set_y(std::clamp(
                surface->origin.y(), 0,
                std::max(desktop_size_.height() - outer_h, 0)));
          }
        } else if (surface->xdg_popup != nullptr) {
          if (surface->xdg_popup->width <= 0 ||
              surface->xdg_popup->height <= 0) {
            surface->view_size = logical;
          }
        } else if (surface->subsurface != nullptr) {
          surface->view_size = logical;
        }
        if (surface->xdg_toplevel != nullptr) {
          UpdateSurfaceOutputs(surface);
        }
        UpdatePointerFocus();
      }
      if (!surface->callbacks.empty()) {
        surface->frame_callbacks_pending = true;
        surface->frame_callbacks_presented = false;
      }
      MarkOutputDirty();
    } else {
      if (surface->is_cursor || surface->is_drag_icon) {
        // A cursor or drag-icon surface never becomes an Aura window in
        // socket mode; keep its latest picture for software composition on a
        // DRM output and answer its frame callbacks like any other surface.
        surface->committed_size = surface->frame_size;
        surface->committed_opaque = surface->frame_opaque;
        surface->committed_pixels = std::move(surface->frame_pixels);
        surface->has_committed_frame = true;
        surface->has_frame = false;
        surface->frame_pixels.clear();
        if (surface->is_cursor && cursor_surface_ == surface) {
          UpdateCursorFromSurface(surface);
        }
      } else {
        LdeWaylandServer::Frame frame;
        frame.surface_id = surface->id;
        frame.size = surface->frame_size;
        frame.opaque = surface->frame_opaque;
        frame.pixels = std::move(surface->frame_pixels);
        frame.title = surface->title;
        frame.app_id = surface->app_id;
        surface->has_frame = false;
        surface->frame_pixels.clear();
        surface->metadata_dirty = false;
        PostFrame(std::move(frame));
      }
    }
  } else if (!drm_ && surface->xdg_toplevel != nullptr &&
             surface->metadata_dirty) {
    // A state-only commit can change title or app id without a new buffer.
    // Send the metadata to the Aura window without creating a 0x0 frame.
    LdeWaylandServer::Frame frame;
    frame.surface_id = surface->id;
    frame.title = surface->title;
    frame.app_id = surface->app_id;
    surface->metadata_dirty = false;
    PostFrame(std::move(frame));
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
  surface->server_side_decorated = false;
  surface->initial_configure_sent = false;
  surface->fullscreen_output = -1;
  if (surface->xdg_decoration) {
    if (surface->xdg_decoration->resource && !shutting_down_) {
      wl_resource_post_error(surface->xdg_decoration->resource,
                             ZXDG_TOPLEVEL_DECORATION_V1_ERROR_ORPHANED,
                             "xdg_toplevel destroyed before its decoration");
    }
    surface->xdg_decoration->surface_id = 0;
    surface->xdg_decoration = nullptr;
  }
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
  if (clipboard_) {
    clipboard_->OnSurfaceRemoved(surface->resource);
  }
  surface->view_configured = false;
  surface->maximized = false;
  surface->fullscreen = false;
  surface->tiled_left = false;
  surface->tiled_right = false;
  surface->minimized = false;
  surface->has_saved_geometry = false;
  surface->fullscreen_output = -1;
  if (surface->is_background) {
    ReleaseBackground(surface);
  }
  LeaveAllOutputs(surface, /*send_events=*/true);
  const uint32_t id = surface->id;
  if (grab_surface_id_ == id) {
    EndGrab(/*send_configure=*/false);
  }
  const bool was_pointer_focus = pointer_surface_ == surface;
  const bool was_keyboard_focus = keyboard_surface_ == surface;
  if (was_pointer_focus) {
    pointer_surface_ = nullptr;
    if (cursor_client_ && cursor_client_ == surface->client) {
      ResetPointerCursor();
    }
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
  NotifyWindowsChanged();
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

void LdeWaylandServer::Server::RepositionPopup(XdgPopup* popup,
                                               int32_t x,
                                               int32_t y,
                                               int32_t width,
                                               int32_t height,
                                               uint32_t token) {
  if (!popup) {
    return;
  }
  popup->x = x;
  popup->y = y;
  popup->width = width;
  popup->height = height;
  if (popup->resource) {
    xdg_popup_send_repositioned(popup->resource, token);
  }
  Surface* surface = FindSurface(popup->surface_id);
  if (!surface) {
    return;
  }
  surface->view_size = gfx::Size(width, height);
  if (popup->resource) {
    xdg_popup_send_configure(popup->resource, x, y, width, height);
  }
  if (surface->xdg_surface && surface->xdg_surface->resource && display_) {
    xdg_surface_send_configure(surface->xdg_surface->resource,
                               wl_display_next_serial(display_));
  }
  UpdateSurfaceOutputs(surface);
  UpdatePointerFocus();
  MarkOutputDirty();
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
  if (surface && title && surface->title != title) {
    surface->title = title;
    surface->metadata_dirty = true;
    if (drm_) {
      MarkOutputDirty();
    }
    NotifyWindowsChanged();
  }
}

void LdeWaylandServer::Server::SetToplevelAppId(Surface* surface,
                                                const char* app_id) {
  if (surface && app_id && surface->app_id != app_id) {
    surface->app_id = app_id;
    surface->metadata_dirty = true;
    if (drm_) {
      MarkOutputDirty();
    }
    NotifyWindowsChanged();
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
    if (surface->maximized) {
      return;
    }
    SaveGeometry(surface);
    surface->maximized = true;
    surface->fullscreen = false;
    surface->tiled_left = false;
    surface->tiled_right = false;
    surface->view_configured = true;
    RecomputeManagedGeometry(surface);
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
    UpdateSurfaceOutputs(surface);
    UpdatePointerFocus();
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::SetToplevelFullscreen(Surface* surface,
                                                     bool fullscreen,
                                                     int32_t output_index) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  if (fullscreen) {
    if (surface->fullscreen &&
        (output_index < 0 || output_index == surface->fullscreen_output)) {
      return;
    }
    if (!surface->fullscreen) {
      SaveGeometry(surface);
    }
    surface->fullscreen = true;
    surface->fullscreen_output = output_index;
    surface->maximized = false;
    surface->tiled_left = false;
    surface->tiled_right = false;
    surface->view_configured = true;
    RecomputeManagedGeometry(surface);
  } else {
    if (!surface->fullscreen) {
      return;
    }
    surface->fullscreen = false;
    surface->fullscreen_output = -1;
    if (surface->has_saved_geometry) {
      surface->origin = surface->restore_origin;
      surface->view_size = surface->restore_size;
    }
    surface->view_configured = false;
    surface->has_saved_geometry = false;
  }
  SendConfigure(surface);
  if (drm_) {
    UpdateSurfaceOutputs(surface);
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
  surface->fullscreen_output = -1;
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
      UpdateSurfaceOutputs(surface);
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
  SetToplevelFullscreen(surface, !surface->fullscreen, -1);
}

void LdeWaylandServer::Server::TileSurface(Surface* surface, bool left) {
  if (!surface || !surface->xdg_toplevel || surface->is_background) {
    return;
  }
  SaveGeometry(surface);
  surface->maximized = false;
  surface->fullscreen = false;
  surface->fullscreen_output = -1;
  surface->tiled_left = left;
  surface->tiled_right = !left;
  surface->view_configured = true;
  RecomputeManagedGeometry(surface);
  SendConfigure(surface);
  if (drm_) {
    UpdateSurfaceOutputs(surface);
    UpdatePointerFocus();
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::SendConfigure(Surface* surface) {
  if (!surface || !surface->xdg_toplevel || !surface->xdg_toplevel->resource ||
      !surface->xdg_surface || !surface->xdg_surface->resource || !display_ ||
      !surface->initial_configure_sent) {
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
  NotifyWindowsChanged();
}

void LdeWaylandServer::Server::FocusWindowSurface(Surface* surface) {
  if (!surface || !surface->mapped || surface->is_background ||
      surface->xdg_toplevel == nullptr || shutting_down_ || !display_) {
    return;
  }
  surface->minimized = false;
  RaiseWindow(surface);
  SetKeyboardFocus(surface);
  UpdatePointerFocus();
  if (drm_) {
    MarkOutputDirty();
  }
}

void LdeWaylandServer::Server::MinimizeWindowSurface(Surface* surface) {
  if (!surface || !surface->mapped || surface->is_background ||
      surface->xdg_toplevel == nullptr || surface->minimized ||
      shutting_down_) {
    return;
  }
  surface->minimized = true;
  if (grab_surface_id_ == surface->id) {
    EndGrab(/*send_configure=*/false);
  }
  if (pointer_surface_ == surface) {
    pointer_surface_ = nullptr;
    UpdatePointerFocus();
  }
  if (keyboard_surface_ == surface) {
    RefocusAfterDestroy();
  }
  if (drm_) {
    MarkOutputDirty();
  }
  NotifyWindowsChanged();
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

Surface* LdeWaylandServer::Server::FindSurface(uint32_t id) const {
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

void LdeWaylandServer::Server::SetWindowListCallback(
    LdeWaylandServer::WindowListCallback callback) {
  const bool has_callback = !callback.is_null();
  {
    std::lock_guard<std::mutex> lock(window_mutex_);
    window_list_callback_ = std::move(callback);
  }
  if (has_callback) {
    PostWindowCommand(
        WindowCommand{WindowCommand::Type::kRefreshWindowList, 0});
  }
}

void LdeWaylandServer::Server::PostFocusWindow(uint32_t surface_id) {
  PostWindowCommand(WindowCommand{WindowCommand::Type::kFocus, surface_id});
}

void LdeWaylandServer::Server::PostMinimizeWindow(uint32_t surface_id) {
  PostWindowCommand(WindowCommand{WindowCommand::Type::kMinimize, surface_id});
}

void LdeWaylandServer::Server::PostWindowCommand(WindowCommand command) {
  std::lock_guard<std::mutex> lock(window_mutex_);
  if (window_command_fd_ < 0) {
    return;
  }
  pending_window_commands_.push_back(command);
  const uint64_t wake = 1;
  if (write(window_command_fd_, &wake, sizeof(wake)) !=
      static_cast<ssize_t>(sizeof(wake))) {
    pending_window_commands_.pop_back();
  }
}

// static
int LdeWaylandServer::Server::OnWindowCommandEvent(int /*fd*/,
                                                   uint32_t /*mask*/,
                                                   void* data) {
  auto* server = static_cast<Server*>(data);
  if (server) {
    server->HandleWindowCommands();
  }
  return 0;
}

void LdeWaylandServer::Server::HandleWindowCommands() {
  std::vector<WindowCommand> commands;
  {
    std::lock_guard<std::mutex> lock(window_mutex_);
    if (window_command_fd_ >= 0) {
      uint64_t value = 0;
      while (read(window_command_fd_, &value, sizeof(value)) > 0) {
      }
    }
    commands.swap(pending_window_commands_);
  }
  for (const WindowCommand& command : commands) {
    if (shutting_down_) {
      return;
    }
    switch (command.type) {
      case WindowCommand::Type::kFocus:
        FocusWindowSurface(FindSurface(command.surface_id));
        break;
      case WindowCommand::Type::kMinimize:
        MinimizeWindowSurface(FindSurface(command.surface_id));
        break;
      case WindowCommand::Type::kRefreshWindowList:
        NotifyWindowsChanged();
        break;
    }
  }
}

std::vector<LdeWaylandServer::WindowInfo>
LdeWaylandServer::Server::BuildWindowList() const {
  std::vector<LdeWaylandServer::WindowInfo> windows;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!surface || !surface->mapped || surface->is_background ||
        surface->xdg_toplevel == nullptr) {
      continue;
    }
    LdeWaylandServer::WindowInfo info;
    info.surface_id = surface->id;
    info.app_id = surface->app_id;
    info.title = surface->title;
    info.active = keyboard_surface_ == surface;
    info.minimized = surface->minimized;
    info.stack_order = surface->map_order;
    windows.push_back(std::move(info));
  }
  std::sort(windows.begin(), windows.end(),
            [](const LdeWaylandServer::WindowInfo& a,
               const LdeWaylandServer::WindowInfo& b) {
              return a.stack_order > b.stack_order;
            });
  return windows;
}

void LdeWaylandServer::Server::NotifyWindowsChanged() {
  if (!drm_ || shutting_down_) {
    return;
  }
  LdeWaylandServer::WindowListCallback callback;
  {
    std::lock_guard<std::mutex> lock(window_mutex_);
    callback = window_list_callback_;
  }
  if (callback.is_null()) {
    return;
  }
  ui_runner_->PostTask(
      FROM_HERE, base::BindOnce(&DeliverWindowList, callback,
                                BuildWindowList()));
}

// static
int LdeWaylandServer::Server::OnDrmEvent(int fd, uint32_t mask, void* data) {
  auto* server = static_cast<Server*>(data);
  if (!server || !server->drm_) {
    return 0;
  }
  const uint32_t completed = server->drm_->HandleEvents();
  // The flips that were pending are now on screen: answer their frame
  // callbacks before the next frames are composed.
  if (completed != 0) {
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
  // A touchscreen also advertises the pointer capability: existing UI binds
  // wl_pointer, and a touch client without wl_touch gets left pointer clicks.
  if (input_->has_pointer() || input_->has_touch()) {
    capabilities |= WL_SEAT_CAPABILITY_POINTER;
  }
  if (input_->has_keyboard()) {
    capabilities |= WL_SEAT_CAPABILITY_KEYBOARD;
  }
  if (input_->has_touch()) {
    capabilities |= WL_SEAT_CAPABILITY_TOUCH;
  }
  return capabilities;
}

void LdeWaylandServer::Server::AddPointerResource(wl_resource* resource) {
  pointers_.push_back(resource);
  if (pointer_surface_ && display_ &&
      wl_resource_get_client(resource) == pointer_surface_->client) {
    SendPointerEnter(resource, pointer_surface_);
  }
}

void LdeWaylandServer::Server::AddKeyboardResource(wl_resource* resource) {
  keyboards_.push_back(resource);
  if (keyboard_surface_ && display_ &&
      wl_resource_get_client(resource) == keyboard_surface_->client) {
    SendKeyboardEnter(resource, keyboard_surface_);
  }
}

void LdeWaylandServer::Server::SendPointerEnter(wl_resource* pointer,
                                                Surface* surface) {
  if (!pointer || !surface || !display_ || !surface->resource) {
    return;
  }
  const uint32_t serial = wl_display_next_serial(display_);
  const gfx::Rect rect = OutputRectOf(*surface);
  const wl_fixed_t sx = wl_fixed_from_double(pointer_x_ - rect.x());
  const wl_fixed_t sy = wl_fixed_from_double(pointer_y_ - rect.y());
  wl_pointer_send_enter(pointer, serial, surface->resource, sx, sy);
}

void LdeWaylandServer::Server::SendKeyboardEnter(wl_resource* keyboard,
                                                 Surface* surface) {
  if (!keyboard || !surface || !display_ || !surface->resource) {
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
  wl_keyboard_send_enter(keyboard, serial, surface->resource, &keys);
  wl_keyboard_send_modifiers(keyboard, serial, modifiers_depressed_, 0,
                             modifiers_locked_, 0);
  wl_array_release(&keys);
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

// Server-side decorations and multi-output geometry helpers.
int LdeWaylandServer::Server::DecorHeight(const Surface& surface) const {
  if (!surface.server_side_decorated || surface.is_background ||
      surface.fullscreen || surface.xdg_toplevel == nullptr) {
    return 0;
  }
  return kibaos::titlebar::kTitleBarHeight;
}

// The rectangle a surface covers with pixels the client draws: a toplevel's
// content sits below its server-side title bar. Popups and subsurfaces sit
// relative to their parent, which is looked up by id so a destroyed parent
// never leaves a dangling pointer.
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
  if (surface.xdg_toplevel != nullptr) {
    return gfx::Rect(
        gfx::Point(surface.origin.x(),
                   surface.origin.y() + DecorHeight(surface)),
        surface.view_size);
  }
  return gfx::Rect(surface.origin, surface.view_size);
}

gfx::Rect LdeWaylandServer::Server::ContentRectOf(
    const Surface& surface) const {
  return OutputRectOf(surface);
}

// The outer window rectangle, including the title bar when the server draws
// one (|origin| is the outer top-left).
gfx::Rect LdeWaylandServer::Server::WindowRectOf(
    const Surface& surface) const {
  if (surface.xdg_toplevel != nullptr) {
    return gfx::Rect(
        surface.origin,
        gfx::Size(surface.view_size.width(),
                  surface.view_size.height() + DecorHeight(surface)));
  }
  return OutputRectOf(surface);
}

size_t LdeWaylandServer::Server::FindOutputAt(double x, double y) const {
  if (outputs_.empty()) {
    return 0;
  }
  for (const auto& output : outputs_) {
    if (x >= output->rect.x() && x < output->rect.right() &&
        y >= output->rect.y() && y < output->rect.bottom()) {
      return output->index;
    }
  }
  // Outside the desktop: pick the nearest output.
  size_t best = 0;
  double best_dist = -1;
  for (const auto& output : outputs_) {
    const double cx = std::clamp(x, static_cast<double>(output->rect.x()),
                                 static_cast<double>(output->rect.right() - 1));
    const double cy = std::clamp(y, static_cast<double>(output->rect.y()),
                                 static_cast<double>(output->rect.bottom() - 1));
    const double dist = (x - cx) * (x - cx) + (y - cy) * (y - cy);
    if (best_dist < 0 || dist < best_dist) {
      best_dist = dist;
      best = output->index;
    }
  }
  return best;
}

size_t LdeWaylandServer::Server::OutputForSurface(
    const Surface& surface) const {
  if (outputs_.empty()) {
    return 0;
  }
  const gfx::Rect window = WindowRectOf(surface);
  if (!window.IsEmpty()) {
    const gfx::Point center = window.CenterPoint();
    for (const auto& output : outputs_) {
      if (output->rect.Contains(center)) {
        return output->index;
      }
    }
    size_t best = 0;
    int64_t best_area = -1;
    for (const auto& output : outputs_) {
      const gfx::Rect overlap = gfx::IntersectRects(window, output->rect);
      const int64_t area =
          static_cast<int64_t>(overlap.width()) * overlap.height();
      if (area > best_area) {
        best_area = area;
        best = output->index;
      }
    }
    return best;
  }
  return FindOutputAt(pointer_x_, pointer_y_);
}

bool LdeWaylandServer::Server::AssignBackground(Surface* surface,
                                                const gfx::Size& logical) {
  if (!surface || !surface->xdg_toplevel || outputs_.empty()) {
    return false;
  }
  if (background_surfaces_.size() != outputs_.size()) {
    background_surfaces_.assign(outputs_.size(), nullptr);
  }
  // Only one client -- the desktop shell -- owns background slots, and only
  // while at least one of its backgrounds is mapped.
  if (desktop_client_ != nullptr && surface->client != desktop_client_) {
    return false;
  }
  auto try_claim = [&](size_t index) {
    if (index >= outputs_.size() || background_surfaces_[index] != nullptr ||
        logical != outputs_[index]->rect.size()) {
      return false;
    }
    desktop_client_ = surface->client;
    background_surfaces_[index] = surface;
    surface->is_background = true;
    surface->background_output = static_cast<int32_t>(index);
    surface->map_order = 0;
    surface->origin = outputs_[index]->rect.origin();
    surface->view_size = logical;
    return true;
  };
  if (surface->fullscreen_output >= 0 &&
      try_claim(static_cast<size_t>(surface->fullscreen_output))) {
    return true;
  }
  for (size_t i = 0; i < outputs_.size(); ++i) {
    if (try_claim(i)) {
      return true;
    }
  }
  return false;
}

void LdeWaylandServer::Server::ReleaseBackground(Surface* surface) {
  if (!surface) {
    return;
  }
  if (surface->is_background) {
    surface->is_background = false;
    if (surface->background_output >= 0 &&
        static_cast<size_t>(surface->background_output) <
            background_surfaces_.size() &&
        background_surfaces_[surface->background_output] == surface) {
      background_surfaces_[surface->background_output] = nullptr;
    }
  }
  surface->background_output = -1;
  bool any = false;
  for (Surface* bg : background_surfaces_) {
    if (bg) {
      any = true;
      break;
    }
  }
  if (!any) {
    desktop_client_ = nullptr;
  }
}

Surface* LdeWaylandServer::Server::FallbackBackground() const {
  for (Surface* bg : background_surfaces_) {
    if (bg && bg->mapped) {
      return bg;
    }
  }
  return nullptr;
}

void LdeWaylandServer::Server::UpdateSurfaceOutputs(Surface* surface) {
  if (!surface || shutting_down_ || !display_ || !surface->resource) {
    return;
  }
  std::vector<uint32_t> wanted;
  const gfx::Rect rect = WindowRectOf(*surface);
  for (const auto& output : outputs_) {
    if (rect.Intersects(output->rect)) {
      wanted.push_back(static_cast<uint32_t>(output->index));
    }
  }
  if (wanted.empty() && !outputs_.empty()) {
    wanted.push_back(
        static_cast<uint32_t>(OutputForSurface(*surface)));
  }
  for (auto it = surface->entered_outputs.begin();
       it != surface->entered_outputs.end();) {
    const bool keep =
        std::find(wanted.begin(), wanted.end(), it->output_index) !=
        wanted.end();
    if (keep) {
      ++it;
      continue;
    }
    if (it->resource &&
        wl_resource_get_client(it->resource) == surface->client) {
      wl_surface_send_leave(surface->resource, it->resource);
    }
    it = surface->entered_outputs.erase(it);
  }
  for (uint32_t output_index : wanted) {
    for (const auto& binding : output_bindings_) {
      if (!binding || !binding->resource ||
          binding->client != surface->client || !binding->output ||
          binding->output->index != output_index) {
        continue;
      }
      const bool already = std::any_of(
          surface->entered_outputs.begin(), surface->entered_outputs.end(),
          [&](const Surface::EnteredOutput& entered) {
            return entered.resource == binding->resource;
          });
      if (already) {
        continue;
      }
      wl_surface_send_enter(surface->resource, binding->resource);
      surface->entered_outputs.push_back(
          Surface::EnteredOutput{output_index, binding->resource});
    }
  }
}

void LdeWaylandServer::Server::RefreshSurfaceOutputs() {
  for (auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (surface && surface->mapped) {
      UpdateSurfaceOutputs(surface);
    }
  }
}

void LdeWaylandServer::Server::LeaveAllOutputs(Surface* surface,
                                               bool send_events) {
  if (!surface) {
    return;
  }
  if (send_events && display_ && surface->resource) {
    for (const auto& entered : surface->entered_outputs) {
      if (entered.resource &&
          wl_resource_get_client(entered.resource) == surface->client) {
        wl_surface_send_leave(surface->resource, entered.resource);
      }
    }
  }
  surface->entered_outputs.clear();
}

uint32_t LdeWaylandServer::Server::EffectiveDecorationMode(
    const Surface& surface) const {
  if (!has_owned_output()) {
    return ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
  }
  if (surface.xdg_decoration) {
    return surface.xdg_decoration->preferred_mode;
  }
  return surface.server_side_decorated
             ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
             : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
}

void LdeWaylandServer::Server::ApplyDecorationMode(Surface* surface,
                                                   bool server_side,
                                                   bool send_configure) {
  if (!surface) {
    return;
  }
  const bool changed = surface->server_side_decorated != server_side;
  surface->server_side_decorated = server_side;
  const uint32_t mode =
      server_side ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                  : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
  if (send_configure && surface->xdg_decoration &&
      surface->xdg_decoration->resource) {
    zxdg_toplevel_decoration_v1_send_configure(
        surface->xdg_decoration->resource, mode);
  }
  if (!changed || !surface->mapped) {
    return;
  }
  if (surface->xdg_toplevel && !surface->is_background &&
      (surface->maximized || surface->fullscreen || surface->tiled_left ||
       surface->tiled_right)) {
    RecomputeManagedGeometry(surface);
    SendConfigure(surface);
  }
  UpdateSurfaceOutputs(surface);
  UpdatePointerFocus();
  MarkOutputDirty();
}

void LdeWaylandServer::Server::RecomputeManagedGeometry(Surface* surface) {
  if (!surface || !surface->xdg_toplevel || outputs_.empty()) {
    return;
  }
  size_t target = OutputForSurface(*surface);
  if (surface->fullscreen && surface->fullscreen_output >= 0 &&
      static_cast<size_t>(surface->fullscreen_output) < outputs_.size()) {
    target = static_cast<size_t>(surface->fullscreen_output);
  }
  const gfx::Rect bounds = outputs_[target]->rect;
  const int decor = DecorHeight(*surface);
  if (surface->fullscreen) {
    surface->origin = bounds.origin();
    surface->view_size = bounds.size();
  } else if (surface->maximized) {
    surface->origin = bounds.origin();
    surface->view_size = gfx::Size(std::max(1, bounds.width()),
                                   std::max(1, bounds.height() - decor));
  } else if (surface->tiled_left || surface->tiled_right) {
    if (surface->tiled_left && surface->tiled_right) {
      surface->origin = bounds.origin();
      surface->view_size = gfx::Size(std::max(1, bounds.width()),
                                     std::max(1, bounds.height() - decor));
    } else {
      const int half = bounds.width() / 2;
      const int width = surface->tiled_left ? half : bounds.width() - half;
      surface->origin = gfx::Point(
          surface->tiled_left ? bounds.x() : bounds.x() + half, bounds.y());
      surface->view_size = gfx::Size(std::max(1, width),
                                     std::max(1, bounds.height() - decor));
    }
  }
}

void LdeWaylandServer::Server::CreateToplevelDecoration(
    wl_client* client,
    wl_resource* manager_resource,
    uint32_t id,
    wl_resource* toplevel_resource) {
  if (!toplevel_resource ||
      !wl_resource_instance_of(toplevel_resource, &xdg_toplevel_interface,
                               &kToplevelImpl)) {
    wl_resource_post_error(manager_resource, WL_DISPLAY_ERROR_INVALID_OBJECT,
                           "zxdg_decoration_manager_v1: not an xdg_toplevel");
    return;
  }
  auto* toplevel =
      static_cast<XdgToplevel*>(wl_resource_get_user_data(toplevel_resource));
  if (!toplevel || !toplevel->server) {
    return;
  }
  Surface* surface = FindSurface(toplevel->surface_id);
  if (!surface) {
    return;
  }
  if (surface->xdg_decoration) {
    wl_resource_post_error(
        manager_resource,
        ZXDG_TOPLEVEL_DECORATION_V1_ERROR_ALREADY_CONSTRUCTED,
        "the toplevel already has a decoration object");
    return;
  }
  wl_resource* resource = wl_resource_create(
      client, &zxdg_toplevel_decoration_v1_interface,
      ClampVersion(manager_resource, kXdgDecorationVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  auto* decoration = new XdgDecoration{
      this, surface->id, resource,
      ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE};
  wl_resource_set_implementation(resource, &kDecorationImpl, decoration,
                                 DecorationResourceDestroyed);
  surface->xdg_decoration = decoration;
  // The initial decoration configure always announces the mode the server
  // picked; a DRM server draws the title bar itself unless the client asks
  // for client-side decorations, and socket-only sessions always answer
  // client-side.
  const uint32_t mode = EffectiveDecorationMode(*surface);
  zxdg_toplevel_decoration_v1_send_configure(resource, mode);
  ApplyDecorationMode(surface,
                      mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE,
                      /*send_configure=*/false);
  // A decoration created after the initial configure is followed by a new
  // xdg_surface configure, so the client can update its frame insets.
  SendConfigure(surface);
}

void LdeWaylandServer::Server::DecorationSetMode(XdgDecoration* decoration,
                                                 wl_resource* resource,
                                                 uint32_t mode) {
  if (!decoration || !decoration->server) {
    return;
  }
  if (mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE &&
      mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE) {
    wl_resource_post_error(resource,
                           ZXDG_TOPLEVEL_DECORATION_V1_ERROR_INVALID_MODE,
                           "unknown decoration mode");
    return;
  }
  decoration->preferred_mode = mode;
  if (Surface* surface = FindSurface(decoration->surface_id)) {
    ApplyDecorationMode(
        surface, mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE,
        /*send_configure=*/true);
    // Answer every set_mode request with an xdg_surface configure, even when
    // the effective mode did not change, as Ozone and other clients expect.
    SendConfigure(surface);
  }
}

void LdeWaylandServer::Server::DecorationDestroyed(
    XdgDecoration* decoration) {
  if (!decoration) {
    return;
  }
  if (decoration->surface_id != 0) {
    if (Surface* surface = FindSurface(decoration->surface_id)) {
      if (surface->xdg_decoration == decoration) {
        surface->xdg_decoration = nullptr;
      }
    }
  }
  delete decoration;
}

void LdeWaylandServer::Server::BindOutputResource(wl_client* client,
                                                  LdeOutput* output,
                                                  uint32_t version,
                                                  uint32_t id) {
  if (!client || !output) {
    return;
  }
  wl_resource* resource = wl_resource_create(
      client, &wl_output_interface, std::min(version, kOutputVersion), id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  auto binding = std::make_unique<OutputBinding>();
  binding->server = this;
  binding->output = output;
  binding->resource = resource;
  binding->client = client;
  OutputBinding* raw = binding.get();
  output_bindings_.push_back(std::move(binding));
  wl_resource_set_implementation(
      resource, &kOutputImpl, raw, [](wl_resource* destroyed) {
        auto* bound =
            static_cast<OutputBinding*>(wl_resource_get_user_data(destroyed));
        if (bound && bound->server) {
          bound->server->ForgetOutputBinding(bound);
        }
      });

  const gfx::Size size = output->rect.size();
  // Physical size in millimetres at an assumed 96 DPI, so clients compute a
  // sane scale and font size.
  const int32_t physical_width = std::max(
      1, static_cast<int32_t>((static_cast<int64_t>(size.width()) * 254 + 480) /
                              960));
  const int32_t physical_height = std::max(
      1, static_cast<int32_t>((static_cast<int64_t>(size.height()) * 254 + 480) /
                              960));
  wl_output_send_geometry(resource, output->rect.x(), output->rect.y(),
                          physical_width, physical_height,
                          WL_OUTPUT_SUBPIXEL_UNKNOWN, "LDE",
                          output->name.c_str(), WL_OUTPUT_TRANSFORM_NORMAL);
  wl_output_send_mode(resource,
                      WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
                      size.width(), size.height(), output->refresh_milli_hz);
  if (wl_resource_get_version(resource) >= WL_OUTPUT_SCALE_SINCE_VERSION) {
    wl_output_send_scale(resource, 1);
  }
  if (wl_resource_get_version(resource) >= WL_OUTPUT_DONE_SINCE_VERSION) {
    wl_output_send_done(resource);
  }
  // Surfaces this client already mapped enter the output now.
  for (auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (surface && surface->mapped && surface->client == client) {
      UpdateSurfaceOutputs(surface);
    }
  }
}

void LdeWaylandServer::Server::ForgetOutputBinding(OutputBinding* binding) {
  if (!binding) {
    return;
  }
  for (auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!surface) {
      continue;
    }
    auto& entered = surface->entered_outputs;
    entered.erase(
        std::remove_if(entered.begin(), entered.end(),
                       [binding](const Surface::EnteredOutput& item) {
                         return item.resource == binding->resource;
                       }),
        entered.end());
  }
  output_bindings_.erase(
      std::remove_if(output_bindings_.begin(), output_bindings_.end(),
                     [binding](const std::unique_ptr<OutputBinding>& item) {
                       return item.get() == binding;
                     }),
      output_bindings_.end());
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
    if (surface->minimized) {
      continue;
    }
    // A popup of a minimized window is not composed, so it must not catch
    // pointer hits either.
    if (surface->xdg_popup && surface->xdg_popup->parent_id != 0) {
      Surface* parent = FindSurface(surface->xdg_popup->parent_id);
      if (parent && parent->minimized) {
        continue;
      }
    }
    // A server-side title bar is not client surface: the pointer over it does
    // not enter the client.
    const gfx::Rect rect = OutputRectOf(*surface);
    if (x < rect.x() || x >= rect.right() || y < rect.y() ||
        y >= rect.bottom()) {
      continue;
    }
    if (!topmost || surface->map_order > topmost->map_order) {
      topmost = surface;
    }
  }
  if (!topmost) {
    const size_t index = FindOutputAt(x, y);
    if (index < background_surfaces_.size()) {
      Surface* bg = background_surfaces_[index];
      if (bg && bg->mapped) {
        return bg;
      }
    }
  }
  return topmost;
}

Surface* LdeWaylandServer::Server::WindowAt(double x, double y) const {
  Surface* topmost = nullptr;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!surface->mapped || surface->subsurface != nullptr ||
        surface->xdg_toplevel == nullptr || surface->minimized) {
      continue;
    }
    const gfx::Rect rect = WindowRectOf(*surface);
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
  const bool cursor_client_changed =
      !pointer_surface_ || !target ||
      pointer_surface_->client != target->client;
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
  if (cursor_client_changed) {
    // A cursor image belongs to the client that set it; do not carry it onto
    // another client's surface. The server's built-in cursor takes over until
    // the new client calls set_cursor.
    SyncPointerCursorForFocus(pointer_surface_ ? pointer_surface_->client
                                              : nullptr);
  }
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
  // The clipboard offers the current selection to the client that has keyboard
  // focus, and tells the previous one its selection is gone.
  if (clipboard_) {
    clipboard_->SetFocusClient(surface ? surface->client : nullptr);
  }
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
  NotifyWindowsChanged();
}

Surface* LdeWaylandServer::Server::FocusedWindow() const {
  if (keyboard_surface_ && keyboard_surface_->xdg_toplevel &&
      !keyboard_surface_->is_background) {
    return keyboard_surface_;
  }
  Surface* topmost = nullptr;
  for (const auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (!surface->mapped || surface->is_background ||
        !surface->xdg_toplevel || surface->minimized) {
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
        surface->xdg_toplevel == nullptr || surface->minimized) {
      continue;
    }
    if (!next || surface->map_order > next->map_order) {
      next = surface;
    }
  }
  if (!next) {
    next = FallbackBackground();
  }
  if (next) {
    SetKeyboardFocus(next);
  } else if (keyboard_surface_) {
    // Nothing is left to focus (for example the only window was minimized and
    // there is no desktop background): take the keyboard focus away so a
    // minimized window does not stay active.
    Surface* old_surface = keyboard_surface_;
    keyboard_surface_ = nullptr;
    if (display_ && old_surface->resource) {
      const uint32_t serial = wl_display_next_serial(display_);
      wl_client* old_client = old_surface->client;
      for (wl_resource* keyboard : keyboards_) {
        if (wl_resource_get_client(keyboard) == old_client) {
          wl_keyboard_send_leave(keyboard, serial, old_surface->resource);
          wl_keyboard_send_modifiers(keyboard, serial, 0, 0, 0, 0);
        }
      }
    }
    if (clipboard_) {
      clipboard_->SetFocusClient(nullptr);
    }
    if (old_surface->xdg_toplevel) {
      SendConfigure(old_surface);
    }
  } else if (clipboard_) {
    clipboard_->SetFocusClient(nullptr);
  }
  NotifyWindowsChanged();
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

void LdeWaylandServer::Server::UpdateCursorFromSurface(Surface* surface) {
  if (!surface || surface != cursor_surface_) {
    return;
  }
  const int width = surface->committed_size.width();
  const int height = surface->committed_size.height();
  const bool valid =
      surface->has_committed_frame && width > 0 && height > 0 &&
      static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4 <=
          surface->committed_pixels.size();
  cursor_has_image_ = valid;
  cursor_hidden_ = false;
  cursor_opaque_ = valid && surface->committed_opaque;
  cursor_scale_ = std::max(1, surface->buffer_scale);
  cursor_size_ = valid ? surface->committed_size : gfx::Size();
  if (valid) {
    cursor_pixels_ = surface->committed_pixels;
  } else {
    cursor_pixels_.clear();
  }
}

void LdeWaylandServer::Server::ClearPointerCursorImage(Surface* surface) {
  if (!surface || surface != cursor_surface_) {
    return;
  }
  cursor_has_image_ = false;
  cursor_hidden_ = true;
  cursor_opaque_ = false;
  cursor_size_ = gfx::Size();
  cursor_pixels_.clear();
  MarkOutputDirty();
}

void LdeWaylandServer::Server::ResetPointerCursor() {
  const bool had_cursor =
      cursor_set_ || cursor_hidden_ || cursor_has_image_ ||
      cursor_surface_ != nullptr;
  if (cursor_surface_) {
    cursor_surface_->is_cursor = false;
  }
  cursor_set_ = false;
  cursor_hidden_ = false;
  cursor_surface_ = nullptr;
  cursor_client_ = nullptr;
  cursor_hotspot_x_ = 0;
  cursor_hotspot_y_ = 0;
  cursor_scale_ = 1;
  cursor_has_image_ = false;
  cursor_opaque_ = false;
  cursor_size_ = gfx::Size();
  cursor_pixels_.clear();
  if (had_cursor) {
    MarkOutputDirty();
  }
}

bool LdeWaylandServer::Server::HandleStartDrag(wl_client* client,
                                               wl_resource* origin,
                                               wl_resource* icon) {
  if (shutting_down_ || !display_ || !input_ || !client || !origin ||
      grab_surface_id_ != 0) {
    return false;
  }
  if (wl_resource_get_client(origin) != client ||
      !wl_resource_instance_of(origin, &wl_surface_interface,
                               &kSurfaceImpl)) {
    return false;
  }
  Surface* origin_surface = SurfaceOf(origin);
  if (!origin_surface || origin_surface->client != client) {
    return false;
  }
  Surface* icon_surface = nullptr;
  if (icon) {
    if (wl_resource_get_client(icon) != client ||
        !wl_resource_instance_of(icon, &wl_surface_interface,
                                 &kSurfaceImpl)) {
      return false;
    }
    icon_surface = SurfaceOf(icon);
    if (!icon_surface || icon_surface->client != client) {
      return false;
    }
    if (icon_surface->xdg_surface || icon_surface->xdg_toplevel ||
        icon_surface->xdg_popup || icon_surface->subsurface ||
        icon_surface->is_background || icon_surface->is_cursor ||
        icon_surface->is_drag_icon || icon_surface->mapped) {
      VLOG(1) << "wl_data_device.start_drag: ignoring an icon surface that "
                 "has another role.";
      return false;
    }
  }
  if (drag_icon_surface_ && drag_icon_surface_ != icon_surface) {
    drag_icon_surface_->is_drag_icon = false;
  }
  drag_icon_surface_ = icon_surface;
  if (icon_surface) {
    icon_surface->is_drag_icon = true;
    icon_surface->pending_offset_x = 0;
    icon_surface->pending_offset_y = 0;
    icon_surface->offset_x = 0;
    icon_surface->offset_y = 0;
  }
  MarkOutputDirty();
  return true;
}

void LdeWaylandServer::Server::HandleEndDrag() {
  if (drag_icon_surface_) {
    drag_icon_surface_->is_drag_icon = false;
    drag_icon_surface_ = nullptr;
  }
  MarkOutputDirty();
}

bool LdeWaylandServer::Server::DragPointerPosition(double* x,
                                                   double* y) const {
  if (!input_ || !x || !y) {
    return false;
  }
  *x = pointer_x_;
  *y = pointer_y_;
  return true;
}

bool LdeWaylandServer::Server::DragSurfaceAt(double x,
                                             double y,
                                             wl_resource** surface,
                                             double* local_x,
                                             double* local_y) const {
  if (!surface || !local_x || !local_y) {
    return false;
  }
  Surface* target = SurfaceAt(x, y);
  if (!target || !target->resource) {
    return false;
  }
  const gfx::Rect rect = OutputRectOf(*target);
  *surface = target->resource;
  *local_x = x - rect.x();
  *local_y = y - rect.y();
  return true;
}

void LdeWaylandServer::Server::SyncPointerCursorForFocus(
    wl_client* focus_client) {
  if (!cursor_set_) {
    return;
  }
  if (cursor_client_ && cursor_client_ == focus_client) {
    return;
  }
  ResetPointerCursor();
}

void LdeWaylandServer::Server::NoteSurfaceTookWindowRole(Surface* surface) {
  if (!surface) {
    return;
  }
  if (surface->is_drag_icon) {
    if (clipboard_) {
      clipboard_->OnSurfaceRemoved(surface->resource);
    }
    surface->is_drag_icon = false;
  }
  surface->is_cursor = false;
  if (cursor_surface_ == surface) {
    ResetPointerCursor();
  }
}

void LdeWaylandServer::Server::SetPointerCursor(
    wl_client* client,
    wl_resource* surface_resource,
    int32_t hotspot_x,
    int32_t hotspot_y) {
  if (shutting_down_ || !display_ || !client) {
    return;
  }
  // A client can only set the cursor while it owns pointer focus. Its request
  // arrives after the enter event whose serial the protocol asks it to quote.
  if (!pointer_surface_ || pointer_surface_->client != client) {
    VLOG(1) << "wl_pointer.set_cursor: ignoring a request from a client "
               "without pointer focus.";
    return;
  }
  if (!surface_resource) {
    if (cursor_surface_) {
      cursor_surface_->is_cursor = false;
    }
    cursor_set_ = true;
    cursor_hidden_ = true;
    cursor_client_ = client;
    cursor_surface_ = nullptr;
    cursor_hotspot_x_ = hotspot_x;
    cursor_hotspot_y_ = hotspot_y;
    cursor_scale_ = 1;
    cursor_has_image_ = false;
    cursor_opaque_ = false;
    cursor_size_ = gfx::Size();
    cursor_pixels_.clear();
    MarkOutputDirty();
    return;
  }
  if (wl_resource_get_client(surface_resource) != client) {
    VLOG(1) << "wl_pointer.set_cursor: ignoring a surface from another client.";
    return;
  }
  if (!wl_resource_instance_of(surface_resource, &wl_surface_interface,
                               &kSurfaceImpl)) {
    return;
  }
  Surface* surface = SurfaceOf(surface_resource);
  if (!surface) {
    return;
  }
  if (surface->xdg_surface || surface->xdg_toplevel || surface->xdg_popup ||
      surface->subsurface || surface->is_background ||
      surface->is_drag_icon || surface->mapped) {
    VLOG(1) << "wl_pointer.set_cursor: ignoring a surface that has another "
               "role.";
    return;
  }
  if (cursor_surface_ && cursor_surface_ != surface) {
    cursor_surface_->is_cursor = false;
  }
  surface->is_cursor = true;
  cursor_set_ = true;
  cursor_hidden_ = false;
  cursor_client_ = client;
  cursor_surface_ = surface;
  cursor_hotspot_x_ = hotspot_x;
  cursor_hotspot_y_ = hotspot_y;
  cursor_scale_ = std::max(1, surface->buffer_scale);
  cursor_has_image_ = false;
  cursor_opaque_ = false;
  cursor_size_ = gfx::Size();
  cursor_pixels_.clear();
  // The client can point at a cursor surface that already has a committed
  // picture; otherwise the image arrives with the surface's next commit.
  if (surface->has_committed_frame) {
    UpdateCursorFromSurface(surface);
  }
  MarkOutputDirty();
}

bool LdeWaylandServer::Server::ClientHasTouchResource(wl_client* client) const {
  for (wl_resource* touch : touches_) {
    if (wl_resource_get_client(touch) == client) {
      return true;
    }
  }
  return false;
}

void LdeWaylandServer::Server::SendTouchDown(Surface* surface,
                                             int32_t id,
                                             double x,
                                             double y) {
  if (!surface || !surface->resource || !display_) {
    return;
  }
  wl_client* client = surface->client;
  const gfx::Rect rect = OutputRectOf(*surface);
  const wl_fixed_t sx = wl_fixed_from_double(x - rect.x());
  const wl_fixed_t sy = wl_fixed_from_double(y - rect.y());
  const uint32_t serial = wl_display_next_serial(display_);
  const uint32_t time = NowInMilliseconds();
  for (wl_resource* touch : touches_) {
    if (wl_resource_get_client(touch) == client) {
      wl_touch_send_down(touch, serial, time, surface->resource, id, sx, sy);
    }
  }
  touch_frame_clients_.insert(client);
}

void LdeWaylandServer::Server::SendTouchMotion(Surface* surface,
                                               int32_t id,
                                               double x,
                                               double y) {
  if (!surface || !display_) {
    return;
  }
  wl_client* client = surface->client;
  const gfx::Rect rect = OutputRectOf(*surface);
  const wl_fixed_t sx = wl_fixed_from_double(x - rect.x());
  const wl_fixed_t sy = wl_fixed_from_double(y - rect.y());
  const uint32_t time = NowInMilliseconds();
  for (wl_resource* touch : touches_) {
    if (wl_resource_get_client(touch) == client) {
      wl_touch_send_motion(touch, time, id, sx, sy);
    }
  }
  touch_frame_clients_.insert(client);
}

void LdeWaylandServer::Server::SendTouchUp(wl_client* client, int32_t id) {
  if (!client || !display_) {
    return;
  }
  const uint32_t serial = wl_display_next_serial(display_);
  const uint32_t time = NowInMilliseconds();
  for (wl_resource* touch : touches_) {
    if (wl_resource_get_client(touch) == client) {
      wl_touch_send_up(touch, serial, time, id);
    }
  }
  touch_frame_clients_.insert(client);
}

void LdeWaylandServer::Server::SendTouchFrameToClient(wl_client* client) {
  if (!client || !display_) {
    return;
  }
  for (wl_resource* touch : touches_) {
    if (wl_resource_get_client(touch) == client &&
        wl_resource_get_version(touch) >= WL_TOUCH_FRAME_SINCE_VERSION) {
      wl_touch_send_frame(touch);
    }
  }
}

void LdeWaylandServer::Server::SendTouchCancel(
    wl_client* client,
    const std::set<int32_t>& active_ids) {
  if (!client || !display_) {
    return;
  }
  const uint32_t time = NowInMilliseconds();
  for (wl_resource* touch : touches_) {
    if (wl_resource_get_client(touch) != client) {
      continue;
    }
    if (wl_resource_get_version(touch) >= WL_TOUCH_CANCEL_SINCE_VERSION) {
      wl_touch_send_cancel(touch);
    } else {
      // Older wl_touch versions have no cancel event; lifting each contact is
      // the closest equivalent.
      for (int32_t id : active_ids) {
        wl_touch_send_up(touch, wl_display_next_serial(display_), time, id);
      }
    }
  }
}

void LdeWaylandServer::Server::ClearTouchSequence() {
  touch_surface_ = nullptr;
  touch_frame_clients_.clear();
  touch_ids_.clear();
  touch_contact_devices_.clear();
  touch_pointer_emulation_ = false;
  touch_pointer_contact_ = -1;
  touch_pointer_button_sent_ = false;
}

int LdeWaylandServer::Server::FindOutputForOutputName(
    const std::string& output_name) const {
  if (output_name.empty()) {
    return -1;
  }
  for (size_t i = 0; i < outputs_.size(); ++i) {
    if (outputs_[i]->connector_name == output_name ||
        outputs_[i]->name == output_name) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void LdeWaylandServer::Server::MapTouchscreensToOutputs() {
  touchscreen_outputs_.clear();
  if (!input_) {
    return;
  }
  touchscreen_outputs_.assign(input_->device_count(), -1);
  for (const LdeInput::TouchscreenInfo& touchscreen :
       input_->touchscreens()) {
    if (touchscreen.device < 0 ||
        static_cast<size_t>(touchscreen.device) >= touchscreen_outputs_.size()) {
      continue;
    }
    const int output_index = FindOutputForOutputName(touchscreen.output_name);
    if (output_index >= 0) {
      touchscreen_outputs_[touchscreen.device] = output_index;
      const std::string connector = outputs_[output_index]->connector_name;
      LOG(INFO) << "Touchscreen " << touchscreen.name << " maps to output "
                << outputs_[output_index]->name
                << (connector.empty() ? std::string() : " (" + connector + ")")
                << ".";
    } else if (!touchscreen.output_name.empty()) {
      LOG(WARNING) << "Touchscreen " << touchscreen.name
                   << " names unknown output \"" << touchscreen.output_name
                   << "\"; touch maps to output " << outputs_[0]->name << ".";
    } else if (outputs_.size() > 1) {
      LOG(WARNING) << "Touchscreen " << touchscreen.name
                   << " has no udev WL_OUTPUT property; touch maps to output "
                   << outputs_[0]->name << ".";
    }
  }
}

gfx::Rect LdeWaylandServer::Server::TouchAreaForDevice(int device) const {
  if (outputs_.empty()) {
    return gfx::Rect(gfx::Point(), desktop_size_);
  }
  if (device >= 0 &&
      static_cast<size_t>(device) < touchscreen_outputs_.size()) {
    const int output_index = touchscreen_outputs_[device];
    if (output_index >= 0 &&
        static_cast<size_t>(output_index) < outputs_.size()) {
      return outputs_[output_index]->rect;
    }
  }
  return outputs_[0]->rect;
}

void LdeWaylandServer::Server::OnTouchDown(int device,
                                           int32_t id,
                                           double nx,
                                           double ny) {
  if (shutting_down_ || !display_ || !input_) {
    return;
  }
  const gfx::Rect touch_area = TouchAreaForDevice(device);
  const double x =
      touch_area.x() +
      std::clamp(nx, 0.0, 1.0) * std::max(0, touch_area.width() - 1);
  const double y =
      touch_area.y() +
      std::clamp(ny, 0.0, 1.0) * std::max(0, touch_area.height() - 1);
  if (!touch_surface_ && !touch_pointer_emulation_) {
    touch_ids_.clear();
    touch_contact_devices_.clear();
    touch_pointer_contact_ = -1;
    touch_pointer_button_sent_ = false;
    // A server-drawn title bar is compositor UI, not client surface: a touch
    // there behaves like a left click even if the app below bound wl_touch.
    bool titlebar_touch = false;
    if (drm_) {
      Surface* top = SurfaceAt(x, y);
      Surface* window = top && top->xdg_popup ? nullptr : WindowAt(x, y);
      if (window && DecorHeight(*window) > 0) {
        const gfx::Rect frame = WindowRectOf(*window);
        // Hit-test the title bar only (its own height), not the whole window.
        titlebar_touch =
            titlebar::HitTest(static_cast<int>(x), static_cast<int>(y),
                              frame.x(), frame.y(), frame.width(),
                              DecorHeight(*window)) != titlebar::Button::kNone;
      }
    }
    Surface* target = SurfaceAt(x, y);
    if (!titlebar_touch && !target) {
      return;
    }
    if (titlebar_touch) {
      touch_pointer_emulation_ = true;
      touch_pointer_contact_ = id;
      touch_ids_.insert(id);
      touch_contact_devices_[id] = device;
      pointer_x_ = x;
      pointer_y_ = y;
      ApplyPointerPosition();
      const uint32_t before = last_pointer_press_serial_;
      OnPointerButton(BTN_LEFT, true);
      touch_pointer_button_sent_ = last_pointer_press_serial_ != before;
      return;
    }
    if (popup_grab_id_ != 0) {
      Surface* grab_popup = FindSurface(popup_grab_id_);
      if (!grab_popup || !PointerInPopup(*grab_popup)) {
        DismissPopupGrab();
      }
    }
    touch_surface_ = target;
    touch_pointer_emulation_ = !ClientHasTouchResource(target->client);
    touch_ids_.insert(id);
    touch_contact_devices_[id] = device;
    if (touch_pointer_emulation_) {
      // The app has no touch object: move the pointer there and send a left
      // press so existing UI still reacts to the touchscreen.
      touch_pointer_contact_ = id;
      pointer_x_ = x;
      pointer_y_ = y;
      ApplyPointerPosition();
      SetKeyboardFocus(target);
      RaiseWindow(target);
      const uint32_t before = last_pointer_press_serial_;
      OnPointerButton(BTN_LEFT, true);
      touch_pointer_button_sent_ = last_pointer_press_serial_ != before;
      return;
    }
    SetKeyboardFocus(target);
    RaiseWindow(target);
  } else if (touch_ids_.find(id) != touch_ids_.end()) {
    return;
  }
  if (!touch_surface_ || touch_pointer_emulation_) {
    return;
  }
  touch_ids_.insert(id);
  touch_contact_devices_[id] = device;
  SendTouchDown(touch_surface_, id, x, y);
}

void LdeWaylandServer::Server::OnTouchMotion(int device,
                                             int32_t id,
                                             double nx,
                                             double ny) {
  if (shutting_down_ || !display_ || !input_ ||
      touch_ids_.find(id) == touch_ids_.end()) {
    return;
  }
  const auto contact = touch_contact_devices_.find(id);
  if (contact == touch_contact_devices_.end() || contact->second != device) {
    return;
  }
  const gfx::Rect touch_area = TouchAreaForDevice(device);
  const double x =
      touch_area.x() +
      std::clamp(nx, 0.0, 1.0) * std::max(0, touch_area.width() - 1);
  const double y =
      touch_area.y() +
      std::clamp(ny, 0.0, 1.0) * std::max(0, touch_area.height() - 1);
  if (touch_pointer_emulation_) {
    if (id != touch_pointer_contact_) {
      return;
    }
    pointer_x_ = x;
    pointer_y_ = y;
    ApplyPointerPosition();
    return;
  }
  if (touch_surface_) {
    SendTouchMotion(touch_surface_, id, x, y);
  }
}

void LdeWaylandServer::Server::OnTouchUp(int device, int32_t id) {
  if (shutting_down_ || !display_ ||
      touch_ids_.find(id) == touch_ids_.end()) {
    return;
  }
  const auto contact = touch_contact_devices_.find(id);
  if (contact == touch_contact_devices_.end() || contact->second != device) {
    return;
  }
  touch_contact_devices_.erase(contact);
  touch_ids_.erase(id);
  if (touch_pointer_emulation_) {
    if (id == touch_pointer_contact_) {
      if (touch_pointer_button_sent_ || grab_surface_id_ != 0) {
        OnPointerButton(BTN_LEFT, false);
      }
      touch_pointer_button_sent_ = false;
      touch_pointer_contact_ = -1;
    }
  } else if (touch_surface_) {
    SendTouchUp(touch_surface_->client, id);
  }
  if (touch_ids_.empty()) {
    touch_surface_ = nullptr;
    touch_pointer_emulation_ = false;
    touch_pointer_contact_ = -1;
    touch_pointer_button_sent_ = false;
  }
}

void LdeWaylandServer::Server::OnTouchFrame() {
  if (shutting_down_ || !display_) {
    touch_frame_clients_.clear();
    return;
  }
  const std::set<wl_client*> clients = std::move(touch_frame_clients_);
  touch_frame_clients_.clear();
  for (wl_client* client : clients) {
    SendTouchFrameToClient(client);
  }
}

void LdeWaylandServer::Server::OnTouchCancel(int device) {
  bool device_has_contact = false;
  for (int32_t id : touch_ids_) {
    const auto contact = touch_contact_devices_.find(id);
    if (contact != touch_contact_devices_.end() && contact->second == device) {
      device_has_contact = true;
      break;
    }
  }
  if (!device_has_contact) {
    return;
  }
  if (!shutting_down_ && display_) {
    const bool was_emulated = touch_pointer_emulation_;
    const int32_t pointer_id = touch_pointer_contact_;
    Surface* surface = touch_surface_;
    const std::set<int32_t> active_ids = touch_ids_;
    if (was_emulated) {
      if (clipboard_ && clipboard_->IsDragActive()) {
        clipboard_->CancelDrag();
        MarkOutputDirty();
      }
      if (pointer_id >= 0 &&
          (touch_pointer_button_sent_ || grab_surface_id_ != 0)) {
        OnPointerButton(BTN_LEFT, false);
      }
    } else if (surface) {
      SendTouchCancel(surface->client, active_ids);
    }
  }
  ClearTouchSequence();
}

void LdeWaylandServer::Server::ApplyPointerPosition() {
  if (grab_surface_id_ != 0) {
    Surface* surface = FindSurface(grab_surface_id_);
    if (!surface) {
      EndGrab(/*send_configure=*/false);
    } else {
      const int px_delta = static_cast<int>(pointer_x_ - grab_start_x_);
      const int py_delta = static_cast<int>(pointer_y_ - grab_start_y_);
      const int decor = DecorHeight(*surface);
      if (!grab_resize_) {
        const int outer_w = grab_start_size_.width();
        const int outer_h = grab_start_size_.height() + decor;
        const int keep_x = std::min(kMinWindowSize, std::max(1, outer_w));
        const int keep_y = std::min(kMinWindowSize, std::max(1, outer_h));
        const int min_x = keep_x - outer_w;
        const int max_x = std::max(0, desktop_size_.width() - keep_x);
        const int min_y = keep_y - outer_h;
        const int max_y = std::max(0, desktop_size_.height() - keep_y);
        surface->origin =
            gfx::Point(std::clamp(grab_start_origin_.x() + px_delta, min_x, max_x),
                       std::clamp(grab_start_origin_.y() + py_delta, min_y, max_y));
      } else {
        int left = grab_start_origin_.x();
        int top = grab_start_origin_.y();
        int right = left + grab_start_size_.width();
        int bottom = top + grab_start_size_.height() + decor;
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
            std::max(kMinWindowSize + decor, surface->min_size.height() + decor);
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
            bottom - top > surface->max_size.height() + decor) {
          if ((grab_edges_ & XDG_TOPLEVEL_RESIZE_EDGE_TOP) != 0) {
            top = bottom - (surface->max_size.height() + decor);
          } else {
            bottom = top + (surface->max_size.height() + decor);
          }
        }
        left = std::max(0, left);
        top = std::max(0, top);
        right = std::min(right, desktop_size_.width());
        bottom = std::min(bottom, desktop_size_.height());
        surface->origin = gfx::Point(left, top);
        surface->view_size = gfx::Size(
            std::max(1, right - left), std::max(1, bottom - top - decor));
        surface->view_configured = true;
      }
      UpdateSurfaceOutputs(surface);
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
  if (clipboard_) {
    clipboard_->UpdateDragPosition(pointer_x_, pointer_y_);
  }
  if (clipboard_ && clipboard_->IsDragActive()) {
    // The drag icon is part of the scene and moves with the pointer.
    MarkOutputDirty();
  } else {
    // Only the software cursor changed: reuse the cached scene instead of
    // recomposing every surface.
    MarkCursorMoved(cursor_presented_x_, cursor_presented_y_);
  }
}

void LdeWaylandServer::Server::OnPointerMotion(double dx, double dy) {
  // Relative mice and touchpads report device units that feel too fast on a
  // desktop; half speed keeps fine positioning and still crosses the screen.
  constexpr double kPointerSpeed = 0.5;
  const double next_x = std::clamp(pointer_x_ + dx * kPointerSpeed, 0.0,
                                  std::max(0.0, desktop_size_.width() - 1.0));
  const double next_y = std::clamp(pointer_y_ + dy * kPointerSpeed, 0.0,
                                  std::max(0.0, desktop_size_.height() - 1.0));
  if (next_x == pointer_x_ && next_y == pointer_y_) {
    // Clamped at the desktop edge: nothing moved, so nothing to redraw.
    return;
  }
  pointer_x_ = next_x;
  pointer_y_ = next_y;
  ApplyPointerPosition();
}

void LdeWaylandServer::Server::OnPointerAbsolute(double x, double y) {
  // An absolute pointer (a VM tablet or a drawing tablet) reports its
  // position as [0, 1] over its active area. Map it onto the whole desktop so
  // the pointer and cursor follow the device.
  const double width = std::max(1, desktop_size_.width());
  const double height = std::max(1, desktop_size_.height());
  const double next_x = std::clamp(x, 0.0, 1.0) * (width - 1.0);
  const double next_y = std::clamp(y, 0.0, 1.0) * (height - 1.0);
  if (next_x == pointer_x_ && next_y == pointer_y_) {
    return;
  }
  pointer_x_ = next_x;
  pointer_y_ = next_y;
  ApplyPointerPosition();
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

  // A drag-and-drop session owns the pointer buttons until it ends. The left
  // release drops on an accepting target or cancels the drag; the release is
  // swallowed so the origin client does not also treat it as a cancel.
  if (clipboard_ && clipboard_->IsDragActive()) {
    if (!pressed && button == BTN_LEFT) {
      clipboard_->EndDrag();
      UpdatePointerFocus();
      MarkOutputDirty();
      return;
    }
    return;
  }

  // A click on a server-drawn title bar manages the window: a drag on the bar
  // moves it, and the buttons close or maximize it.
  Surface* bar_window = nullptr;
  titlebar::Button bar_hit = titlebar::Button::kNone;
  if (pressed && drm_) {
    // A popup above the bar owns the click; do not act on the window below it.
    Surface* top = SurfaceAt(pointer_x_, pointer_y_);
    if (!top || top->xdg_popup == nullptr) {
      bar_window = WindowAt(pointer_x_, pointer_y_);
      if (bar_window && DecorHeight(*bar_window) > 0) {
        const gfx::Rect frame = WindowRectOf(*bar_window);
        // The bar is its own height at the top of the window; the buttons are
        // centered in the bar, not in the whole window.
        bar_hit = titlebar::HitTest(
            static_cast<int>(pointer_x_), static_cast<int>(pointer_y_),
            frame.x(), frame.y(), frame.width(), DecorHeight(*bar_window));
      }
    }
  }
  const bool bar_click =
      pressed && bar_window && bar_hit != titlebar::Button::kNone;
  if (pressed && !bar_click) {
    last_titlebar_surface_id_ = 0;
    last_titlebar_press_time_ = base::TimeTicks();
  }

  if (pressed && popup_grab_id_ != 0) {
    Surface* grab_popup = FindSurface(popup_grab_id_);
    if (!grab_popup || !PointerInPopup(*grab_popup)) {
      DismissPopupGrab();
    }
  }
  UpdatePointerFocus();

  if (bar_click) {
    SetKeyboardFocus(bar_window);
    RaiseWindow(bar_window);
    if (button == BTN_LEFT) {
      if (bar_hit == titlebar::Button::kClose) {
        if (bar_window->xdg_toplevel && bar_window->xdg_toplevel->resource) {
          xdg_toplevel_send_close(bar_window->xdg_toplevel->resource);
        }
      } else if (bar_hit == titlebar::Button::kMaximize) {
        ToggleMaximized(bar_window);
      } else {
        // A double-click on the title bar toggles maximize; a single press
        // starts a move drag.
        const base::TimeTicks now = base::TimeTicks::Now();
        const bool double_click =
            last_titlebar_surface_id_ == bar_window->id &&
            !last_titlebar_press_time_.is_null() &&
            now - last_titlebar_press_time_ <= base::Milliseconds(400) &&
            std::abs(pointer_x_ - last_titlebar_press_x_) <= 6.0 &&
            std::abs(pointer_y_ - last_titlebar_press_y_) <= 6.0;
        if (double_click) {
          last_titlebar_surface_id_ = 0;
          last_titlebar_press_time_ = base::TimeTicks();
          ToggleMaximized(bar_window);
        } else {
          last_titlebar_surface_id_ = bar_window->id;
          last_titlebar_press_time_ = now;
          last_titlebar_press_x_ = pointer_x_;
          last_titlebar_press_y_ = pointer_y_;
          BeginGrab(bar_window, /*resize=*/false, 0, BTN_LEFT,
                    /*client_initiated=*/false);
        }
      }
    }
    // A button on the bar belongs to the compositor, even a non-left one.
    MarkOutputDirty();
    return;
  }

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
      if (!(bar_window && bar_hit != titlebar::Button::kNone)) {
        SetKeyboardFocus(pointer_surface_);
      }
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
  if (clipboard_ && key == KEY_ESC && pressed && clipboard_->CancelDrag()) {
    MarkOutputDirty();
    return true;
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
        surface->xdg_toplevel != nullptr && !surface->minimized) {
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
  // Modifiers are sent before the key event, so the client knows the state
  // that applies to this key.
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
  const uint32_t serial = wl_display_next_serial(display_);
  const uint32_t time = NowInMilliseconds();
  for (wl_resource* keyboard : keyboards_) {
    if (wl_resource_get_client(keyboard) == client) {
      wl_keyboard_send_key(keyboard, serial, time, key,
                           pressed ? WL_KEYBOARD_KEY_STATE_PRESSED
                                   : WL_KEYBOARD_KEY_STATE_RELEASED);
    }
  }
}

void LdeWaylandServer::Server::MarkOutputDirty() {
  for (auto& output : outputs_) {
    if (output) {
      output->dirty = true;
      output->cursor_dirty = false;
    }
  }
  PresentOutputIfReady();
}

void LdeWaylandServer::Server::MarkCursorMoved(double old_x, double old_y) {
  if (!drm_ || shutting_down_ || outputs_.empty()) {
    return;
  }
  if (old_x == pointer_x_ && old_y == pointer_y_) {
    // The last presented frame already has the cursor here.
    return;
  }
  auto mark_at = [this](double x, double y) {
    if (x < 0.0 || y < 0.0) {
      return;
    }
    const size_t index = FindOutputAt(x, y);
    if (index < outputs_.size() && outputs_[index]) {
      outputs_[index]->cursor_dirty = true;
    }
  };
  // The output that showed the old cursor must flip once to erase it, and the
  // output under the new position must flip to draw it there.
  mark_at(old_x, old_y);
  mark_at(pointer_x_, pointer_y_);
  PresentOutputIfReady();
}

void LdeWaylandServer::Server::PresentOutputIfReady() {
  if (!drm_ || shutting_down_) {
    return;
  }
  bool any_presented = false;
  bool any_full_presented = false;
  for (size_t i = 0; i < outputs_.size(); ++i) {
    LdeOutput* output = outputs_[i].get();
    if (!output || (!output->dirty && !output->cursor_dirty)) {
      continue;
    }
    if (i >= drm_->output_count() || drm_->flip_pending(i)) {
      // Another DRM output has no server slot (should not happen): drop the
      // flags rather than retry forever. A pending flip clears its flags when
      // the kernel reports completion.
      if (i >= drm_->output_count()) {
        output->dirty = false;
        output->cursor_dirty = false;
      }
      continue;
    }
    // A scene change, or a missing scene cache, rebuilds the scene. Otherwise
    // only the software cursor moved and the cached scene is reused.
    const bool full = output->dirty || !output->scene_valid;
    output->dirty = false;
    output->cursor_dirty = false;
    const bool composed = full ? ComposeOutput(i) : ComposeCursorOnly(i);
    if (!composed) {
      if (full) {
        output->dirty = true;
      } else {
        output->cursor_dirty = true;
      }
      continue;
    }
    if (!drm_->Present(i)) {
      if (full) {
        output->dirty = true;
      } else {
        output->cursor_dirty = true;
      }
      continue;
    }
    any_presented = true;
    any_full_presented = any_full_presented || full;
  }
  if (!any_presented) {
    return;
  }
  // Remember where the cursor was drawn in the last presented frame, so the
  // next cursor-only update knows which output has to erase it.
  cursor_presented_x_ = pointer_x_;
  cursor_presented_y_ = pointer_y_;
  if (!any_full_presented) {
    // A cursor-only flip carries no client content, so it does not complete
    // frame callbacks.
    return;
  }
  // This flip carries every frame callback that is pending now. A commit that
  // arrives while the flip is pending waits for the next flip.
  for (auto& entry : surfaces_) {
    Surface* surface = entry.second.get();
    if (surface && surface->frame_callbacks_pending) {
      surface->frame_callbacks_presented = true;
    }
  }
}

void LdeWaylandServer::Server::DrawSurfaceRecursive(uint8_t* dst,
                                                    const LdeOutput& output,
                                                    int stride,
                                                    Surface* surface,
                                                    int depth) {
  if (!surface || depth > 8) {
    return;
  }
  if (surface->has_committed_frame && !surface->committed_size.IsEmpty()) {
    const gfx::Rect rect = OutputRectOf(*surface);
    const gfx::Rect local(rect.x() - output.rect.x(),
                          rect.y() - output.rect.y(), rect.width(),
                          rect.height());
    BlitSurface(dst, output.rect.width(), output.rect.height(), stride,
                *surface, local);
  }
  for (uint32_t child_id : surface->child_ids) {
    DrawSurfaceRecursive(dst, output, stride, FindSurface(child_id), depth + 1);
  }
}

bool LdeWaylandServer::Server::BlitSceneToDrawBuffer(size_t output_index) {
  if (!drm_ || output_index >= outputs_.size()) {
    return false;
  }
  const LdeOutput& output = *outputs_[output_index];
  const int width = output.rect.width();
  const int height = output.rect.height();
  const int draw_stride = drm_->stride(output_index);
  uint8_t* draw = drm_->draw_buffer(output_index);
  if (width <= 0 || height <= 0 || !output.scene_valid || !draw ||
      draw_stride <= 0 || draw_stride < width * 4) {
    return false;
  }
  const size_t row_bytes = static_cast<size_t>(width) * 4;
  if (output.scene_pixels.size() <
      row_bytes * static_cast<size_t>(height)) {
    return false;
  }
  for (int y = 0; y < height; ++y) {
    memcpy(draw + static_cast<size_t>(y) * static_cast<size_t>(draw_stride),
           output.scene_pixels.data() +
               static_cast<size_t>(y) * row_bytes,
           row_bytes);
  }
  return true;
}

bool LdeWaylandServer::Server::ComposeCursorOnly(size_t output_index) {
  if (!drm_ || output_index >= outputs_.size()) {
    return false;
  }
  const LdeOutput& output = *outputs_[output_index];
  const int width = output.rect.width();
  const int height = output.rect.height();
  if (width <= 0 || height <= 0 || !BlitSceneToDrawBuffer(output_index)) {
    return false;
  }
  if (input_) {
    DrawCursor(drm_->draw_buffer(output_index), width, height,
               drm_->stride(output_index), pointer_x_ - output.rect.x(),
               pointer_y_ - output.rect.y());
  }
  return true;
}

bool LdeWaylandServer::Server::ComposeOutput(size_t output_index) {
  if (!drm_ || output_index >= outputs_.size()) {
    return false;
  }
  LdeOutput& output = *outputs_[output_index];
  const int width = output.rect.width();
  const int height = output.rect.height();
  if (width <= 0 || height <= 0 || drm_->stride(output_index) <= 0 ||
      !drm_->draw_buffer(output_index)) {
    return false;
  }
  // Compose the scene without the cursor into the output's cache, tightly
  // packed, then copy it to the DRM buffer. A later cursor-only update can
  // reuse the cache instead of recomposing every surface.
  const int stride = width * 4;
  output.scene_pixels.resize(static_cast<size_t>(width) *
                             static_cast<size_t>(height) * 4);
  uint8_t* draw = output.scene_pixels.data();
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
    if (surface->minimized) {
      continue;
    }
    if (surface->xdg_popup && surface->xdg_popup->parent_id != 0) {
      Surface* parent = FindSurface(surface->xdg_popup->parent_id);
      if (parent && parent->minimized) {
        continue;
      }
    }
    if (!surface->has_committed_frame || surface->committed_size.IsEmpty()) {
      continue;
    }
    if (!WindowRectOf(*surface).Intersects(output.rect)) {
      continue;
    }
    ordered.push_back(surface);
  }
  std::sort(ordered.begin(), ordered.end(),
            [](const Surface* a, const Surface* b) {
              return a->map_order < b->map_order;
            });
  for (Surface* surface : ordered) {
    DrawSurfaceRecursive(draw, output, stride, surface, 0);
    // Server-side title bar above the client content.
    if (surface->xdg_toplevel && DecorHeight(*surface) > 0) {
      const gfx::Rect frame = WindowRectOf(*surface);
      const std::string& title =
          surface->title.empty() ? surface->app_id : surface->title;
      titlebar::DrawTitleBar(draw, width, height, stride,
                             frame.x() - output.rect.x(),
                             frame.y() - output.rect.y(), frame.width(),
                             titlebar::kTitleBarHeight, title,
                             surface->maximized, keyboard_surface_ == surface);
    }
  }

  DrawDragIcon(draw, width, height, stride, output);
  output.scene_valid = true;
  if (!BlitSceneToDrawBuffer(output_index)) {
    return false;
  }
  if (input_) {
    DrawCursor(drm_->draw_buffer(output_index), width, height,
               drm_->stride(output_index), pointer_x_ - output.rect.x(),
               pointer_y_ - output.rect.y());
  }
  return true;
}

void LdeWaylandServer::Server::DrawDragIcon(uint8_t* dst,
                                            int width,
                                            int height,
                                            int stride,
                                            const LdeOutput& output) {
  Surface* icon = drag_icon_surface_;
  if (!icon || !icon->is_drag_icon || !icon->has_committed_frame ||
      icon->committed_size.IsEmpty()) {
    return;
  }
  const int buf_w = icon->committed_size.width();
  const int buf_h = icon->committed_size.height();
  if (buf_w <= 0 || buf_h <= 0 ||
      icon->committed_pixels.size() <
          static_cast<size_t>(buf_w) * static_cast<size_t>(buf_h) * 4) {
    return;
  }
  const int scale = std::max(1, icon->buffer_scale);
  const int image_w = std::max(1, (buf_w + scale - 1) / scale);
  const int image_h = std::max(1, (buf_h + scale - 1) / scale);
  // The icon's top-left is the pointer plus the surface's content offset, in
  // desktop coordinates. Each output draws the part that lands on it.
  const double local_x =
      pointer_x_ + static_cast<double>(icon->offset_x) - output.rect.x();
  const double local_y =
      pointer_y_ + static_cast<double>(icon->offset_y) - output.rect.y();
  const int64_t origin_x = static_cast<int64_t>(std::floor(local_x));
  const int64_t origin_y = static_cast<int64_t>(std::floor(local_y));
  if (origin_x >= width || origin_y >= height ||
      origin_x + image_w <= 0 || origin_y + image_h <= 0) {
    return;
  }
  for (int iy = 0; iy < image_h; ++iy) {
    const int64_t dst_y = origin_y + iy;
    if (dst_y < 0 || dst_y >= height) {
      continue;
    }
    const int sy = std::min(buf_h - 1, iy * scale);
    const uint8_t* src_row =
        icon->committed_pixels.data() + static_cast<size_t>(sy) * buf_w * 4;
    for (int ix = 0; ix < image_w; ++ix) {
      const int64_t dst_x = origin_x + ix;
      if (dst_x < 0 || dst_x >= width) {
        continue;
      }
      const int sx = std::min(buf_w - 1, ix * scale);
      uint8_t* dst_pixel = dst + static_cast<size_t>(dst_y) * stride +
                           static_cast<size_t>(dst_x) * 4;
      BlendPixel(dst_pixel, src_row + static_cast<size_t>(sx) * 4,
                 icon->committed_opaque);
    }
  }
}

void LdeWaylandServer::Server::DrawCursor(uint8_t* dst,
                                          int width,
                                          int height,
                                          int stride,
                                          double px,
                                          double py) {
  if (px < 0 || px >= width || py < 0 || py >= height) {
    return;
  }
  if (cursor_set_ && cursor_hidden_) {
    // The client asked to hide the pointer with set_cursor(NULL) or by
    // detaching its cursor surface's buffer.
    return;
  }
  if (cursor_set_ && cursor_has_image_) {
    // The client owns the cursor: draw its image at the surface-local hot
    // spot.
    const int buf_w = cursor_size_.width();
    const int buf_h = cursor_size_.height();
    if (buf_w <= 0 || buf_h <= 0 ||
        cursor_pixels_.size() <
            static_cast<size_t>(buf_w) * static_cast<size_t>(buf_h) * 4) {
      return;
    }
    const int scale = std::max(1, cursor_scale_);
    const int image_w = std::max(1, (buf_w + scale - 1) / scale);
    const int image_h = std::max(1, (buf_h + scale - 1) / scale);
    const int64_t origin_x = static_cast<int64_t>(std::floor(px)) -
                             static_cast<int64_t>(cursor_hotspot_x_);
    const int64_t origin_y = static_cast<int64_t>(std::floor(py)) -
                             static_cast<int64_t>(cursor_hotspot_y_);
    for (int iy = 0; iy < image_h; ++iy) {
      const int64_t dst_y = origin_y + iy;
      if (dst_y < 0 || dst_y >= height) {
        continue;
      }
      const int sy = std::min(buf_h - 1, iy * scale);
      const uint8_t* src_row = cursor_pixels_.data() +
                               static_cast<size_t>(sy) * buf_w * 4;
      for (int ix = 0; ix < image_w; ++ix) {
        const int64_t dst_x = origin_x + ix;
        if (dst_x < 0 || dst_x >= width) {
          continue;
        }
        const int sx = std::min(buf_w - 1, ix * scale);
        uint8_t* dst_pixel = dst + static_cast<size_t>(dst_y) * stride +
                             static_cast<size_t>(dst_x) * 4;
        BlendPixel(dst_pixel, src_row + static_cast<size_t>(sx) * 4,
                   cursor_opaque_);
      }
    }
    return;
  }
  // No client cursor, or the cursor surface has no usable image yet: a small
  // square pointer, a black border around a white centre, drawn in software
  // because there is no hardware cursor plane yet.
  constexpr uint32_t kWhite = 0xFFFFFFFFu;  // X=FF, R=FF, G=FF, B=FF
  constexpr uint32_t kBlack = 0xFF000000u;
  const int cx = std::clamp(static_cast<int>(px), 0, width - 1);
  const int cy = std::clamp(static_cast<int>(py), 0, height - 1);
  for (int y = -1; y <= 8; ++y) {
    const int pixel_y = cy + y;
    if (pixel_y < 0 || pixel_y >= height) {
      continue;
    }
    for (int x = -1; x <= 8; ++x) {
      const int pixel_x = cx + x;
      if (pixel_x < 0 || pixel_x >= width) {
        continue;
      }
      const bool border = x == -1 || x == 8 || y == -1 || y == 8;
      auto* pixel = reinterpret_cast<uint32_t*>(
          dst + static_cast<size_t>(pixel_y) * stride +
          static_cast<size_t>(pixel_x) * 4);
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
  std::vector<OutputInfo> outputs;
  OutputInfo info;
  info.origin = gfx::Point();
  info.size = output_size;
  info.name = "LDE-1";
  outputs.push_back(info);
  return Start(socket_name, outputs, options);
}

bool LdeWaylandServer::Start(const std::string& socket_name,
                             const std::vector<OutputInfo>& outputs,
                             const OutputOptions& options) {
  // Stop() destroys the protocol side, so a stopped server is not started
  // again; make a new object instead of dereferencing a null server_.
  if (!server_ || thread_.joinable()) {
    return false;
  }
  if (!server_->Start(socket_name, outputs, options)) {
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

void LdeWaylandServer::SetWindowListCallback(WindowListCallback callback) {
  if (server_) {
    server_->SetWindowListCallback(std::move(callback));
  }
}

void LdeWaylandServer::FocusWindow(uint32_t surface_id) {
  if (server_) {
    server_->PostFocusWindow(surface_id);
  }
}

void LdeWaylandServer::MinimizeWindow(uint32_t surface_id) {
  if (server_) {
    server_->PostMinimizeWindow(surface_id);
  }
}

}  // namespace kibaos
