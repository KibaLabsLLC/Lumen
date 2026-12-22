// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_CLIPBOARD_H_
#define LUMEN_WAYLAND_LDE_CLIPBOARD_H_

#include <memory>

#include "base/functional/callback.h"

struct wl_client;
struct wl_display;
struct wl_resource;

namespace kibaos {

// LDE's Wayland clipboard and drag-and-drop: the wl_data_device_manager global
// and the selection and drag state behind copy-and-paste and drags between
// clients.
//
// The module is self-contained: it publishes wl_data_device_manager (version 3)
// on the server's display and handles wl_data_device, wl_data_source and
// wl_data_offer objects for every client. A client that sets a selection (with
// wl_data_device.set_selection) becomes the selection owner; the compositor
// tells this class which client has keyboard focus, and that client receives a
// wl_data_offer for the current selection. When the focused client asks a
// wl_data_offer for a MIME type (wl_data_offer.receive), the request's file
// descriptor is forwarded to the owner in a wl_data_source.send event, and the
// owner writes the data into it.
//
// Drag-and-drop uses the version 3 protocol. start_drag creates a drag session:
// the compositor hooks validate the origin and icon surfaces and claim the icon
// surface, the source client receives target/action/dnd_drop_performed/
// dnd_finished or cancelled, and the client surface under the pointer receives
// data_offer/offer/source_actions/enter, motion, leave and drop. The target
// accepts a MIME type with accept, chooses actions with set_actions and sends
// finish after the drop; destroying the drag offer before finish cancels the
// drag. A drag with a null source reaches only the initiator's own surfaces and
// carries no data offer. The session is cancelled by a release outside an
// accepting target, by Escape, or when the source, its origin surface, its icon
// surface or the target client goes away.
//
// Threading and lifetime: all calls and all protocol callbacks run on the
// thread that owns the wl_display. The wl_display must outlive this object, and
// the display's clients must be destroyed (wl_display_destroy_clients) before
// Shutdown() is called, so every resource destroy callback completes while the
// object is alive.
class LdeClipboard {
 public:
  // Compositor hooks for drag-and-drop. The compositor installs them after
  // Init(); every hook runs on the display thread.
  struct DragHooks {
    // Called when a client sends wl_data_device.start_drag. The compositor
    // validates that |origin| and |icon| are wl_surface resources of |client|,
    // that |icon| can take the drag-icon role, and claims |icon| for the drag.
    // Returns true when the drag may start. Returning false cancels the source.
    // |icon| is null when the drag has no icon surface.
    base::RepeatingCallback<bool(wl_client* client,
                                 wl_resource* origin,
                                 wl_resource* icon)> start;
    // Called when a drag session ends, after its source events are sent. The
    // compositor releases the icon surface and updates its output.
    base::RepeatingCallback<void()> end;
    // Writes the pointer position in desktop coordinates to |x| and |y|.
    // Returns false when the compositor has no pointer position for a drag.
    base::RepeatingCallback<bool(double* x, double* y)> pointer_position;
    // Finds the client surface under desktop point (x, y), with coordinates
    // local to that surface. Returns false when no client surface is there.
    // The compositor excludes drag icons, cursors and server-drawn chrome.
    base::RepeatingCallback<bool(double x,
                                 double y,
                                 wl_resource** surface,
                                 double* local_x,
                                 double* local_y)> surface_at;
  };

  LdeClipboard();
  ~LdeClipboard();

  LdeClipboard(const LdeClipboard&) = delete;
  LdeClipboard& operator=(const LdeClipboard&) = delete;

  // Creates the wl_data_device_manager global on |display| at version 3.
  // Returns false when |display| is null, the global cannot be created, or
  // Init() was already called. Call Shutdown() before calling Init() again.
  bool Init(wl_display* display);

  // Installs the compositor hooks used by drag-and-drop. Call after Init().
  void SetDragHooks(DragHooks hooks);

  // Called when keyboard focus moves to |client| (nullptr when no client has
  // focus). The previous focus client, if any, receives wl_data_device.selection
  // with null; the new focus client receives a wl_data_offer for the current
  // selection (followed by selection with that offer), or selection with null
  // when nothing is selected. Repeated calls with the same client do nothing.
  void SetFocusClient(wl_client* client);

  // True while a drag-and-drop session is active, including after the drop
  // until the target sends finish or the drag is cancelled.
  bool IsDragActive() const;

  // Called by the compositor when the pointer moves to desktop point (x, y).
  // Updates the drag target: sends enter on a new surface, motion on the same
  // surface, and leave when the pointer leaves a surface.
  void UpdateDragPosition(double x, double y);

  // Called by the compositor when the button that started a drag is released.
  // Sends drop, dnd_drop_performed and leave when the target accepted a MIME
  // type and an action; otherwise cancels the drag. Returns true when a drag
  // was active (so the caller does not send a pointer button release).
  bool EndDrag();

  // Cancels an active drag (Escape, source or surface teardown). Sends
  // cancelled to the source, leave to the target and releases the icon.
  // Returns true when a drag was active.
  bool CancelDrag();

  // Called by the compositor when a wl_surface is unmapped or destroyed before
  // its resource goes away. Cancels the drag when it is the origin or icon
  // surface; leaves it and looks for a new target when it is the drag target.
  void OnSurfaceRemoved(wl_resource* surface_resource);

  // Clears selection, drag state, focus and all bookkeeping without calling
  // libwayland. Call it after all clients (and so all their resources) are
  // destroyed and before wl_display_destroy. Safe to call more than once, and
  // from the destructor.
  void Shutdown();

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_CLIPBOARD_H_
