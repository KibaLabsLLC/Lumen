// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_CLIPBOARD_H_
#define LUMEN_WAYLAND_LDE_CLIPBOARD_H_

#include <memory>

struct wl_client;
struct wl_display;

namespace kibaos {

// LDE's Wayland clipboard: the wl_data_device_manager global and the selection
// state behind copy-and-paste between clients.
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
// Drag-and-drop is not implemented: wl_data_device.start_drag cancels the drag
// source through wl_data_source.cancelled so the initiating client can end the
// drag. A selection is offered regardless of whether the source was used for a
// drag.
//
// Threading and lifetime: all calls and all protocol callbacks run on the
// thread that owns the wl_display. The wl_display must outlive this object, and
// the display's clients must be destroyed (wl_display_destroy_clients) before
// Shutdown() is called, so every resource destroy callback completes while the
// object is alive.
class LdeClipboard {
 public:
  LdeClipboard();
  ~LdeClipboard();

  LdeClipboard(const LdeClipboard&) = delete;
  LdeClipboard& operator=(const LdeClipboard&) = delete;

  // Creates the wl_data_device_manager global on |display| at version 3.
  // Returns false when |display| is null, the global cannot be created, or
  // Init() was already called. Call Shutdown() before calling Init() again.
  bool Init(wl_display* display);

  // Called when keyboard focus moves to |client| (nullptr when no client has
  // focus). The previous focus client, if any, receives wl_data_device.selection
  // with null; the new focus client receives a wl_data_offer for the current
  // selection (followed by selection with that offer), or selection with null
  // when nothing is selected. Repeated calls with the same client do nothing.
  void SetFocusClient(wl_client* client);

  // Clears selection, focus and all bookkeeping without calling libwayland.
  // Call it after all clients (and so all their resources) are destroyed and
  // before wl_display_destroy. Safe to call more than once, and from the
  // destructor.
  void Shutdown();

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_CLIPBOARD_H_
