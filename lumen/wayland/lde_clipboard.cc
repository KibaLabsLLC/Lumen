// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_clipboard.h"

#include <wayland-server.h>

#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "base/logging.h"
#include "base/time/time.h"

namespace kibaos {

namespace {

// The wl_data_device_manager version this server implements. Version 3 adds
// the drag-and-drop action requests; the clipboard selection itself needs only
// version 1. Version 4's release request is not exposed.
constexpr uint32_t kDataDeviceManagerVersion = 3;

constexpr uint32_t kDndActionNone = WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE;
constexpr uint32_t kDndActionCopy = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
constexpr uint32_t kDndActionMove = WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE;
constexpr uint32_t kDndActionAsk = WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK;
constexpr uint32_t kDndActionMask =
    kDndActionCopy | kDndActionMove | kDndActionAsk;

uint32_t NowInMilliseconds() {
  return static_cast<uint32_t>(
      base::TimeTicks::Now().since_origin().InMilliseconds());
}

}  // namespace

// The clipboard state and protocol handlers.
//
// Every client object (wl_data_device, wl_data_source, wl_data_offer) owns a
// small record that is attached as the resource's user data and freed by the
// resource's destroy callback. A record's |impl| is cleared when the clipboard
// shuts down, so a destroy callback that runs later only frees the record and
// never touches the clipboard.
class LdeClipboard::Impl {
 public:
  Impl() = default;
  ~Impl() { Shutdown(); }

  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  struct Device {
    Impl* impl = nullptr;
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
  };

  struct Offer;

  struct Source {
    Impl* impl = nullptr;
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    std::vector<std::string> mime_types;
    // Offers created for this source. They are detached when the source goes
    // away, so a stale offer never points at freed memory.
    std::vector<Offer*> offers;
    // Drag-and-drop actions, when a client set them with set_actions.
    // Selection transfer does not use them, but they are kept for the offer's
    // source_actions event.
    uint32_t actions = 0;
  };

  struct Offer {
    Impl* impl = nullptr;
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    // The source this offer describes, or null after the source is destroyed
    // or the drag offer is detached.
    Source* source = nullptr;
    // True for a drag-and-drop offer. Such an offer is only valid while it is
    // |drag_offer_|; a selection offer has no action negotiation.
    bool is_drag = false;
  };

  struct ClientWatch {
    // Must be the first member: the destroy listener callback receives a
    // pointer to this member and recovers the ClientWatch with a cast.
    wl_client_destroy_listener listener;
    Impl* impl = nullptr;
    wl_client* client = nullptr;
  };
  static_assert(offsetof(ClientWatch, listener) == 0,
                "the destroy listener must be the first member");

  bool Init(wl_display* display);
  void SetDragHooks(DragHooks hooks);
  void SetFocusClient(wl_client* client);
  void Shutdown();

  bool IsDragActive() const { return drag_active_; }
  void UpdateDragPosition(double x, double y);
  bool EndDrag();
  bool CancelDrag();
  void OnSurfaceRemoved(wl_resource* surface_resource);

 private:
  // Protocol handlers. They are static members so their addresses can fill
  // the libwayland interface tables below.
  static void BindManager(wl_client* client,
                          void* data,
                          uint32_t version,
                          uint32_t id);
  static void ManagerCreateDataSource(wl_client* client,
                                      wl_resource* resource,
                                      uint32_t id);
  static void ManagerGetDataDevice(wl_client* client,
                                   wl_resource* resource,
                                   uint32_t id,
                                   wl_resource* seat_resource);
  static void ManagerRelease(wl_client* client, wl_resource* resource);

  static void DeviceStartDrag(wl_client* client,
                              wl_resource* resource,
                              wl_resource* source,
                              wl_resource* origin,
                              wl_resource* icon,
                              uint32_t serial);
  static void DeviceSetSelection(wl_client* client,
                                 wl_resource* resource,
                                 wl_resource* source,
                                 uint32_t serial);
  static void DeviceRelease(wl_client* client, wl_resource* resource);

  static void SourceOffer(wl_client* client,
                          wl_resource* resource,
                          const char* mime_type);
  static void SourceDestroy(wl_client* client, wl_resource* resource);
  static void SourceSetActions(wl_client* client,
                               wl_resource* resource,
                               uint32_t dnd_actions);

  static void OfferAccept(wl_client* client,
                          wl_resource* resource,
                          uint32_t serial,
                          const char* mime_type);
  static void OfferReceive(wl_client* client,
                           wl_resource* resource,
                           const char* mime_type,
                           int32_t fd);
  static void OfferDestroy(wl_client* client, wl_resource* resource);
  static void OfferFinish(wl_client* client, wl_resource* resource);
  static void OfferSetActions(wl_client* client,
                              wl_resource* resource,
                              uint32_t dnd_actions,
                              uint32_t preferred_action);

  static void DeviceResourceDestroyed(wl_resource* resource);
  static void SourceResourceDestroyed(wl_resource* resource);
  static void OfferResourceDestroyed(wl_resource* resource);
  static void ClientDestroyNotify(wl_client_destroy_listener* listener,
                                  wl_client* client);

  // Internal helpers.
  ClientWatch* WatchClient(wl_client* client);
  void OnClientDestroyed(wl_client* client);
  void SetSelection(wl_resource* source_resource, uint32_t serial);
  void CancelSource(Source* source, bool replaced);
  void SendSelectionNullToClient(wl_client* client);
  Offer* CreateOffer(Device* device, Source* source, bool is_drag);
  void SendCurrentSelectionToDevice(Device* device);
  void SendCurrentSelectionToClient(wl_client* client);
  static bool SourceOffersMime(const Source& source, const char* mime_type);
  void RemoveDevice(Device* device);
  void RemoveSource(Source* source);
  void RemoveOffer(Offer* offer);

  Device* FindDeviceForClient(wl_client* client) const;
  void NotifySourceTarget(const char* mime_type);
  uint32_t ComputeDragAction() const;
  void UpdateDragAction();
  void DetachDragOffer();
  void SendLeaveToTarget(bool keep_offer);
  void EnterDragTarget(Device* device,
                       wl_resource* surface_resource,
                       double local_x,
                       double local_y);
  void HandleDragAccept(Offer* offer, const char* mime_type);
  void HandleDragSetActions(Offer* offer,
                            uint32_t dnd_actions,
                            uint32_t preferred_action);
  void HandleDragFinish(Offer* offer);
  void EndDragSession();
  void CancelDragInternal(bool notify_source, bool send_leave);
  void OnDragSourceDestroyed(Source* source);

  wl_display* display_ = nullptr;
  bool initialized_ = false;
  bool shutting_down_ = false;

  std::vector<Device*> devices_;
  std::vector<Source*> sources_;
  std::vector<Offer*> offers_;
  std::vector<ClientWatch*> watches_;
  // The source that currently owns the selection, or null.
  Source* selected_ = nullptr;
  // The client that has keyboard focus, or null.
  wl_client* focus_client_ = nullptr;

  // Compositor hooks and drag-and-drop session state. Only one drag is active
  // at a time. |drag_source_| is null for a null-source drag; the origin and
  // icon are wl_surface resources kept alive by the compositor's surface
  // table until OnSurfaceRemoved() or client destruction.
  DragHooks hooks_;
  bool drag_active_ = false;
  Source* drag_source_ = nullptr;
  wl_client* drag_source_client_ = nullptr;
  wl_resource* drag_origin_surface_ = nullptr;
  wl_resource* drag_icon_surface_ = nullptr;
  Device* drag_target_device_ = nullptr;
  wl_client* drag_target_client_ = nullptr;
  wl_resource* drag_target_surface_ = nullptr;
  Offer* drag_offer_ = nullptr;
  std::string drag_accepted_mime_;
  uint32_t drag_target_actions_ = kDndActionNone;
  uint32_t drag_target_preferred_action_ = kDndActionNone;
  uint32_t drag_selected_action_ = kDndActionNone;
  uint32_t drag_action_sent_ = kDndActionNone;
  bool drag_drop_performed_ = false;
  double drag_pointer_x_ = 0;
  double drag_pointer_y_ = 0;

  static const struct wl_data_device_manager_interface kManagerImpl;
  static const struct wl_data_device_interface kDeviceImpl;
  static const struct wl_data_source_interface kSourceImpl;
  static const struct wl_data_offer_interface kOfferImpl;
};

const struct wl_data_device_manager_interface
    LdeClipboard::Impl::kManagerImpl = {
        .create_data_source = &LdeClipboard::Impl::ManagerCreateDataSource,
        .get_data_device = &LdeClipboard::Impl::ManagerGetDataDevice,
        .release = &LdeClipboard::Impl::ManagerRelease,
};

const struct wl_data_device_interface LdeClipboard::Impl::kDeviceImpl = {
    .start_drag = &LdeClipboard::Impl::DeviceStartDrag,
    .set_selection = &LdeClipboard::Impl::DeviceSetSelection,
    .release = &LdeClipboard::Impl::DeviceRelease,
};

const struct wl_data_source_interface LdeClipboard::Impl::kSourceImpl = {
    .offer = &LdeClipboard::Impl::SourceOffer,
    .destroy = &LdeClipboard::Impl::SourceDestroy,
    .set_actions = &LdeClipboard::Impl::SourceSetActions,
};

const struct wl_data_offer_interface LdeClipboard::Impl::kOfferImpl = {
    .accept = &LdeClipboard::Impl::OfferAccept,
    .receive = &LdeClipboard::Impl::OfferReceive,
    .destroy = &LdeClipboard::Impl::OfferDestroy,
    .finish = &LdeClipboard::Impl::OfferFinish,
    .set_actions = &LdeClipboard::Impl::OfferSetActions,
};

bool LdeClipboard::Impl::Init(wl_display* display) {
  if (!display || initialized_) {
    return false;
  }
  display_ = display;
  shutting_down_ = false;
  if (!wl_global_create(display_, &wl_data_device_manager_interface,
                        static_cast<int>(kDataDeviceManagerVersion), this,
                        &Impl::BindManager)) {
    LOG(WARNING) << "Could not create the wl_data_device_manager global; "
                    "clipboard sharing is off.";
    display_ = nullptr;
    return false;
  }
  initialized_ = true;
  return true;
}

void LdeClipboard::Impl::Shutdown() {
  if (!display_ && !initialized_ && !shutting_down_ && devices_.empty() &&
      sources_.empty() && offers_.empty() && watches_.empty() &&
      !selected_ && !focus_client_ && !drag_active_ && !drag_offer_ &&
      !drag_source_ && !drag_icon_surface_ && !drag_target_device_) {
    return;
  }
  shutting_down_ = true;
  display_ = nullptr;
  focus_client_ = nullptr;
  selected_ = nullptr;
  // All clients should already be destroyed, so these lists are empty. If one
  // is not, detach the records from this object without freeing them: their
  // resource destroy callbacks still own them and will free them later.
  for (Offer* offer : offers_) {
    if (offer && offer->impl == this) {
      offer->impl = nullptr;
      offer->source = nullptr;
    }
  }
  offers_.clear();
  for (Source* source : sources_) {
    if (source && source->impl == this) {
      source->impl = nullptr;
    }
  }
  sources_.clear();
  for (Device* device : devices_) {
    if (device && device->impl == this) {
      device->impl = nullptr;
    }
  }
  devices_.clear();
  for (ClientWatch* watch : watches_) {
    if (watch && watch->impl == this) {
      watch->impl = nullptr;
    }
  }
  watches_.clear();
  // Do not call the compositor hooks while shutting down: the server clears
  // its own drag icon state with the rest of the compositor.
  hooks_ = DragHooks();
  drag_active_ = false;
  drag_source_ = nullptr;
  drag_source_client_ = nullptr;
  drag_origin_surface_ = nullptr;
  drag_icon_surface_ = nullptr;
  drag_target_device_ = nullptr;
  drag_target_client_ = nullptr;
  drag_target_surface_ = nullptr;
  drag_offer_ = nullptr;
  drag_accepted_mime_.clear();
  drag_target_actions_ = kDndActionNone;
  drag_target_preferred_action_ = kDndActionNone;
  drag_selected_action_ = kDndActionNone;
  drag_action_sent_ = kDndActionNone;
  drag_drop_performed_ = false;
  initialized_ = false;
}

void LdeClipboard::Impl::SetDragHooks(DragHooks hooks) {
  hooks_ = std::move(hooks);
}

void LdeClipboard::Impl::SetFocusClient(wl_client* client) {
  if (!initialized_ || !display_ || shutting_down_ || client == focus_client_) {
    return;
  }
  if (focus_client_) {
    SendSelectionNullToClient(focus_client_);
  }
  focus_client_ = client;
  if (focus_client_) {
    WatchClient(focus_client_);
    SendCurrentSelectionToClient(focus_client_);
  }
}

LdeClipboard::Impl::ClientWatch* LdeClipboard::Impl::WatchClient(
    wl_client* client) {
  if (!client) {
    return nullptr;
  }
  for (ClientWatch* watch : watches_) {
    if (watch && watch->client == client) {
      return watch;
    }
  }
  auto* watch = new ClientWatch();
  watch->listener.notify = &Impl::ClientDestroyNotify;
  watch->impl = this;
  watch->client = client;
  watches_.push_back(watch);
  wl_client_add_destroy_listener(client, &watch->listener);
  return watch;
}

void LdeClipboard::Impl::RemoveDevice(Device* device) {
  devices_.erase(std::remove(devices_.begin(), devices_.end(), device),
                 devices_.end());
}

void LdeClipboard::Impl::RemoveSource(Source* source) {
  sources_.erase(std::remove(sources_.begin(), sources_.end(), source),
                 sources_.end());
}

void LdeClipboard::Impl::RemoveOffer(Offer* offer) {
  offers_.erase(std::remove(offers_.begin(), offers_.end(), offer),
                offers_.end());
}

bool LdeClipboard::Impl::SourceOffersMime(const Source& source,
                                          const char* mime_type) {
  if (!mime_type) {
    return false;
  }
  return std::find(source.mime_types.begin(), source.mime_types.end(),
                   mime_type) != source.mime_types.end();
}

LdeClipboard::Impl::Device* LdeClipboard::Impl::FindDeviceForClient(
    wl_client* client) const {
  if (!client) {
    return nullptr;
  }
  for (Device* device : devices_) {
    if (device && device->impl == this && device->client == client &&
        device->resource) {
      return device;
    }
  }
  return nullptr;
}

void LdeClipboard::Impl::OnClientDestroyed(wl_client* client) {
  if (drag_active_) {
    const bool source_dying = drag_source_client_ == client;
    const bool target_dying =
        drag_target_client_ == client ||
        (drag_offer_ && drag_offer_->client == client);
    if (source_dying) {
      // The source client is gone. Do not send it events; still tell a living
      // target that the drag left it.
      if (target_dying) {
        drag_target_device_ = nullptr;
        drag_target_client_ = nullptr;
        drag_target_surface_ = nullptr;
      }
      CancelDragInternal(/*notify_source=*/false,
                         /*send_leave=*/!target_dying);
    } else if (target_dying) {
      if (drag_drop_performed_) {
        // The target disappeared after the drop and never sent finish.
        drag_target_device_ = nullptr;
        drag_target_client_ = nullptr;
        drag_target_surface_ = nullptr;
        CancelDragInternal(/*notify_source=*/true, /*send_leave=*/false);
      } else {
        // The target client is gone. Keep the drag alive for another surface;
        // clear the dead target and its offer without sending it events.
        drag_target_device_ = nullptr;
        drag_target_client_ = nullptr;
        drag_target_surface_ = nullptr;
        DetachDragOffer();
        drag_accepted_mime_.clear();
        drag_target_actions_ = kDndActionNone;
        drag_target_preferred_action_ = kDndActionNone;
        NotifySourceTarget(nullptr);
        UpdateDragAction();
      }
    }
  }
  if (focus_client_ == client) {
    focus_client_ = nullptr;
  }
  // A selection owned by the dying client is gone. Its wl_data_source
  // resource destroy callback frees the Source record; clearing the pointer
  // here means nothing tries to read it after its client is gone. Another
  // client may have focus: tell it that the selection was cleared so its
  // offer does not point at the dead source.
  if (selected_ && selected_->client == client) {
    selected_ = nullptr;
    if (focus_client_ && !shutting_down_ && display_) {
      SendSelectionNullToClient(focus_client_);
    }
  }
}

void LdeClipboard::Impl::CancelSource(Source* source, bool replaced) {
  if (!source || source->impl != this || !source->resource || shutting_down_ ||
      !display_) {
    return;
  }
  // wl_data_source.cancelled is sent when another source replaces this one on
  // every protocol version. On version 3 and newer it is also sent when the
  // selection is cleared; older clients only expect it on replacement.
  const int version = wl_resource_get_version(source->resource);
  if (replaced || version >= 3) {
    wl_data_source_send_cancelled(source->resource);
  }
}

void LdeClipboard::Impl::SendSelectionNullToClient(wl_client* client) {
  if (!client || shutting_down_ || !display_) {
    return;
  }
  for (Device* device : devices_) {
    if (device && device->impl == this && device->client == client &&
        device->resource) {
      wl_data_device_send_selection(device->resource, nullptr);
    }
  }
}

LdeClipboard::Impl::Offer* LdeClipboard::Impl::CreateOffer(Device* device,
                                                           Source* source,
                                                           bool is_drag) {
  if (!device || device->impl != this || !device->resource ||
      !device->client || !source || source->impl != this ||
      !source->resource || shutting_down_ || !display_) {
    return nullptr;
  }
  const int version = std::clamp(
      static_cast<int>(wl_resource_get_version(device->resource)), 1,
      static_cast<int>(kDataDeviceManagerVersion));
  wl_resource* offer_resource =
      wl_resource_create(device->client, &wl_data_offer_interface, version, 0);
  if (!offer_resource) {
    return nullptr;
  }
  auto* offer = new Offer();
  offer->impl = this;
  offer->resource = offer_resource;
  offer->client = device->client;
  offer->source = source;
  offer->is_drag = is_drag;
  offers_.push_back(offer);
  source->offers.push_back(offer);
  wl_resource_set_implementation(offer_resource, &kOfferImpl, offer,
                                 &Impl::OfferResourceDestroyed);

  wl_data_device_send_data_offer(device->resource, offer_resource);
  for (const std::string& mime_type : source->mime_types) {
    wl_data_offer_send_offer(offer_resource, mime_type.c_str());
  }
  if (version >= 3) {
    wl_data_offer_send_source_actions(offer_resource, source->actions);
  }
  return offer;
}

void LdeClipboard::Impl::SendCurrentSelectionToDevice(Device* device) {
  if (!device || device->impl != this || !device->resource ||
      !device->client || shutting_down_ || !display_) {
    return;
  }
  Source* source = selected_;
  if (!source || source->impl != this || !source->resource) {
    wl_data_device_send_selection(device->resource, nullptr);
    return;
  }
  Offer* offer = CreateOffer(device, source, /*is_drag=*/false);
  if (!offer) {
    wl_data_device_send_selection(device->resource, nullptr);
    return;
  }
  wl_data_device_send_selection(device->resource, offer->resource);
}

void LdeClipboard::Impl::SendCurrentSelectionToClient(wl_client* client) {
  if (!client || shutting_down_ || !display_) {
    return;
  }
  // Copy the list of devices: nothing in SendCurrentSelectionToDevice removes
  // a device, but the list may gain offers.
  std::vector<Device*> targets;
  for (Device* device : devices_) {
    if (device && device->impl == this && device->client == client) {
      targets.push_back(device);
    }
  }
  for (Device* device : targets) {
    SendCurrentSelectionToDevice(device);
  }
}

void LdeClipboard::Impl::SetSelection(wl_resource* source_resource,
                                      uint32_t /*serial*/) {
  if (!initialized_ || !display_ || shutting_down_) {
    return;
  }
  Source* new_source = nullptr;
  if (source_resource) {
    new_source = static_cast<Source*>(
        wl_resource_get_user_data(source_resource));
    if (!new_source || new_source->impl != this || !new_source->resource) {
      return;
    }
  }
  if (new_source == selected_) {
    return;
  }
  Source* old_source = selected_;
  selected_ = new_source;
  if (old_source) {
    CancelSource(old_source, /*replaced=*/new_source != nullptr);
  }
  if (!focus_client_) {
    return;
  }
  if (selected_) {
    SendCurrentSelectionToClient(focus_client_);
  } else {
    SendSelectionNullToClient(focus_client_);
  }
}

void LdeClipboard::Impl::NotifySourceTarget(const char* mime_type) {
  if (!drag_source_ || drag_source_->impl != this || !drag_source_->resource ||
      shutting_down_ || !display_) {
    return;
  }
  wl_data_source_send_target(drag_source_->resource, mime_type);
}

uint32_t LdeClipboard::Impl::ComputeDragAction() const {
  if (!drag_active_) {
    return kDndActionNone;
  }
  if (drag_offer_ && drag_offer_->resource &&
      wl_resource_get_version(drag_offer_->resource) < 3) {
    // Before version 3 there is no action negotiation. An accepted MIME type
    // is dropped as a copy; with no accepted MIME type there is no drop.
    return drag_accepted_mime_.empty() ? kDndActionNone : kDndActionCopy;
  }
  if (!drag_source_) {
    return kDndActionNone;
  }
  uint32_t source_actions = drag_source_->actions;
  if (drag_source_->resource &&
      wl_resource_get_version(drag_source_->resource) < 3) {
    // Old sources cannot send set_actions; allow any action the target asks
    // for.
    source_actions = kDndActionMask;
  }
  const uint32_t common =
      source_actions & drag_target_actions_ & kDndActionMask;
  const uint32_t preferred = drag_target_preferred_action_ & kDndActionMask;
  if (preferred && (common & preferred)) {
    return preferred;
  }
  if (common & kDndActionCopy) {
    return kDndActionCopy;
  }
  if (common & kDndActionMove) {
    return kDndActionMove;
  }
  if (common & kDndActionAsk) {
    return kDndActionAsk;
  }
  return kDndActionNone;
}

void LdeClipboard::Impl::UpdateDragAction() {
  if (!drag_active_) {
    return;
  }
  const uint32_t action = ComputeDragAction();
  drag_selected_action_ = action;
  if (action == drag_action_sent_) {
    return;
  }
  drag_action_sent_ = action;
  if (shutting_down_ || !display_) {
    return;
  }
  if (drag_source_ && drag_source_->impl == this &&
      drag_source_->resource &&
      wl_resource_get_version(drag_source_->resource) >= 3) {
    wl_data_source_send_action(drag_source_->resource, action);
  }
  if (drag_offer_ && drag_offer_->impl == this && drag_offer_->resource &&
      wl_resource_get_version(drag_offer_->resource) >= 3) {
    wl_data_offer_send_action(drag_offer_->resource, action);
  }
}

void LdeClipboard::Impl::DetachDragOffer() {
  Offer* offer = drag_offer_;
  drag_offer_ = nullptr;
  if (!offer || offer->impl != this) {
    return;
  }
  Source* source = offer->source;
  offer->source = nullptr;
  if (source && source->impl == this) {
    auto& list = source->offers;
    list.erase(std::remove(list.begin(), list.end(), offer), list.end());
  }
}

void LdeClipboard::Impl::SendLeaveToTarget(bool keep_offer) {
  if (drag_target_device_ && drag_target_device_->impl == this &&
      drag_target_device_->resource && !shutting_down_ && display_) {
    wl_data_device_send_leave(drag_target_device_->resource);
  }
  drag_target_device_ = nullptr;
  drag_target_client_ = nullptr;
  drag_target_surface_ = nullptr;
  if (!keep_offer) {
    DetachDragOffer();
    drag_accepted_mime_.clear();
    drag_target_actions_ = kDndActionNone;
    drag_target_preferred_action_ = kDndActionNone;
    NotifySourceTarget(nullptr);
    UpdateDragAction();
  }
}

void LdeClipboard::Impl::EnterDragTarget(Device* device,
                                         wl_resource* surface_resource,
                                         double local_x,
                                         double local_y) {
  if (!drag_active_ || shutting_down_ || !display_ || !device ||
      device->impl != this || !device->resource || !surface_resource) {
    return;
  }
  drag_target_device_ = device;
  drag_target_client_ = wl_resource_get_client(surface_resource);
  drag_target_surface_ = surface_resource;
  drag_accepted_mime_.clear();
  drag_target_actions_ = kDndActionNone;
  drag_target_preferred_action_ = kDndActionNone;
  const uint32_t serial = wl_display_next_serial(display_);
  if (drag_source_) {
    Offer* offer = CreateOffer(device, drag_source_, /*is_drag=*/true);
    if (!offer) {
      drag_target_device_ = nullptr;
      drag_target_client_ = nullptr;
      drag_target_surface_ = nullptr;
      NotifySourceTarget(nullptr);
      return;
    }
    drag_offer_ = offer;
    wl_data_device_send_enter(device->resource, serial, surface_resource,
                              wl_fixed_from_double(local_x),
                              wl_fixed_from_double(local_y), offer->resource);
  } else {
    // A drag with a null source has no data offer. It reaches only the
    // initiator's own surfaces.
    wl_data_device_send_enter(device->resource, serial, surface_resource,
                              wl_fixed_from_double(local_x),
                              wl_fixed_from_double(local_y), nullptr);
  }
}

void LdeClipboard::Impl::UpdateDragPosition(double x, double y) {
  if (!drag_active_ || drag_drop_performed_ || shutting_down_ || !display_) {
    return;
  }
  drag_pointer_x_ = x;
  drag_pointer_y_ = y;
  wl_resource* surface = nullptr;
  double local_x = 0;
  double local_y = 0;
  bool hit = false;
  if (!hooks_.surface_at.is_null()) {
    hit = hooks_.surface_at.Run(x, y, &surface, &local_x, &local_y) && surface;
  }
  if (hit && !drag_source_ && drag_source_client_ &&
      wl_resource_get_client(surface) != drag_source_client_) {
    hit = false;
  }
  Device* device = nullptr;
  if (hit) {
    device = FindDeviceForClient(wl_resource_get_client(surface));
    if (!device) {
      hit = false;
    }
  }
  if (hit && drag_target_surface_ == surface &&
      drag_target_device_ == device) {
    if (device->resource) {
      wl_data_device_send_motion(device->resource, NowInMilliseconds(),
                                 wl_fixed_from_double(local_x),
                                 wl_fixed_from_double(local_y));
    }
    return;
  }
  if (drag_target_device_ || drag_target_surface_) {
    SendLeaveToTarget(/*keep_offer=*/false);
  }
  if (hit) {
    EnterDragTarget(device, surface, local_x, local_y);
  }
}

void LdeClipboard::Impl::HandleDragAccept(Offer* offer,
                                          const char* mime_type) {
  if (!drag_active_ || !offer || drag_offer_ != offer) {
    return;
  }
  bool accepted = false;
  std::string mime;
  if (mime_type && mime_type[0] != '\0' && drag_source_ &&
      drag_source_->impl == this && drag_source_->resource &&
      SourceOffersMime(*drag_source_, mime_type)) {
    mime = mime_type;
    accepted = true;
  }
  drag_accepted_mime_ = mime;
  NotifySourceTarget(accepted ? mime.c_str() : nullptr);
  UpdateDragAction();
}

void LdeClipboard::Impl::HandleDragSetActions(Offer* offer,
                                              uint32_t dnd_actions,
                                              uint32_t preferred_action) {
  if (!drag_active_ || !offer || drag_offer_ != offer) {
    return;
  }
  const uint32_t mask = dnd_actions & kDndActionMask;
  if (dnd_actions & ~kDndActionMask) {
    VLOG(1) << "Ignoring unknown drag-and-drop action bits in set_actions: "
            << dnd_actions;
  }
  uint32_t preferred = preferred_action & kDndActionMask;
  if (preferred && (!(mask & preferred) ||
                    (preferred & (preferred - 1)) != 0)) {
    VLOG(1) << "Ignoring an invalid preferred drag-and-drop action: "
            << preferred_action;
    preferred = kDndActionNone;
  }
  drag_target_actions_ = mask;
  drag_target_preferred_action_ = preferred;
  UpdateDragAction();
}

bool LdeClipboard::Impl::EndDrag() {
  if (!drag_active_ || shutting_down_ || !display_) {
    return false;
  }
  if (drag_drop_performed_) {
    // The drop already happened; only the target's finish or cancel can end
    // the session now.
    return true;
  }
  if (!drag_target_device_ || !drag_target_surface_) {
    CancelDragInternal(/*notify_source=*/true, /*send_leave=*/false);
    return true;
  }
  if (!drag_source_) {
    // Null-source drag: the initiator gets drop and leave on its data device.
    if (drag_target_device_->resource) {
      wl_data_device_send_drop(drag_target_device_->resource);
    }
    SendLeaveToTarget(/*keep_offer=*/true);
    EndDragSession();
    return true;
  }
  UpdateDragAction();
  const bool accepted = !drag_accepted_mime_.empty() &&
                        drag_selected_action_ != kDndActionNone;
  if (!accepted) {
    CancelDragInternal(/*notify_source=*/true, /*send_leave=*/true);
    return true;
  }
  if (drag_target_device_->resource) {
    wl_data_device_send_drop(drag_target_device_->resource);
  }
  drag_drop_performed_ = true;
  if (drag_source_->impl == this && drag_source_->resource &&
      wl_resource_get_version(drag_source_->resource) >= 3) {
    wl_data_source_send_dnd_drop_performed(drag_source_->resource);
  }
  // The target expects leave right after drop, before it sends finish.
  SendLeaveToTarget(/*keep_offer=*/true);
  return true;
}

bool LdeClipboard::Impl::CancelDrag() {
  if (!drag_active_) {
    return false;
  }
  CancelDragInternal(/*notify_source=*/true, /*send_leave=*/true);
  return true;
}

void LdeClipboard::Impl::EndDragSession() {
  DetachDragOffer();
  drag_active_ = false;
  drag_source_ = nullptr;
  drag_source_client_ = nullptr;
  drag_origin_surface_ = nullptr;
  drag_icon_surface_ = nullptr;
  drag_target_device_ = nullptr;
  drag_target_client_ = nullptr;
  drag_target_surface_ = nullptr;
  drag_accepted_mime_.clear();
  drag_target_actions_ = kDndActionNone;
  drag_target_preferred_action_ = kDndActionNone;
  drag_selected_action_ = kDndActionNone;
  drag_action_sent_ = kDndActionNone;
  drag_drop_performed_ = false;
  if (!hooks_.end.is_null()) {
    hooks_.end.Run();
  }
}

void LdeClipboard::Impl::CancelDragInternal(bool notify_source,
                                            bool send_leave) {
  if (!drag_active_) {
    return;
  }
  if (send_leave && drag_target_device_ &&
      drag_target_device_->impl == this && drag_target_device_->resource &&
      drag_target_surface_ && !shutting_down_ && display_) {
    wl_data_device_send_leave(drag_target_device_->resource);
  }
  Source* source = drag_source_;
  const bool notify = notify_source && source && source->impl == this &&
                      source->resource && !shutting_down_ && display_;
  if (notify) {
    wl_data_source_send_cancelled(source->resource);
  }
  EndDragSession();
}

void LdeClipboard::Impl::HandleDragFinish(Offer* offer) {
  if (!drag_active_ || !offer || drag_offer_ != offer) {
    return;
  }
  if (!drag_drop_performed_) {
    VLOG(1) << "wl_data_offer.finish before wl_data_device.drop; ignoring.";
    return;
  }
  if (drag_source_ && drag_source_->impl == this &&
      drag_source_->resource &&
      wl_resource_get_version(drag_source_->resource) >= 3 &&
      !shutting_down_ && display_) {
    wl_data_source_send_dnd_finished(drag_source_->resource);
  }
  EndDragSession();
}

void LdeClipboard::Impl::OnSurfaceRemoved(wl_resource* surface_resource) {
  if (!surface_resource || !drag_active_) {
    return;
  }
  if (surface_resource == drag_icon_surface_ ||
      surface_resource == drag_origin_surface_) {
    CancelDragInternal(/*notify_source=*/true, /*send_leave=*/true);
    return;
  }
  if (surface_resource == drag_target_surface_) {
    SendLeaveToTarget(/*keep_offer=*/false);
    UpdateDragPosition(drag_pointer_x_, drag_pointer_y_);
  }
}

void LdeClipboard::Impl::OnDragSourceDestroyed(Source* source) {
  if (!drag_active_ || drag_source_ != source) {
    return;
  }
  drag_source_ = nullptr;
  CancelDragInternal(/*notify_source=*/false, /*send_leave=*/true);
}

// static
void LdeClipboard::Impl::BindManager(wl_client* client,
                                     void* data,
                                     uint32_t version,
                                     uint32_t id) {
  auto* impl = static_cast<Impl*>(data);
  if (!impl || !impl->initialized_ || impl->shutting_down_ || !impl->display_) {
    return;
  }
  const int bound =
      std::clamp(static_cast<int>(version), 1,
                 static_cast<int>(kDataDeviceManagerVersion));
  wl_resource* resource = wl_resource_create(
      client, &wl_data_device_manager_interface, bound, id);
  if (!resource) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &kManagerImpl, impl, nullptr);
}

// static
void LdeClipboard::Impl::ManagerCreateDataSource(wl_client* client,
                                                 wl_resource* resource,
                                                 uint32_t id) {
  auto* impl = static_cast<Impl*>(wl_resource_get_user_data(resource));
  if (!impl || !impl->initialized_ || impl->shutting_down_) {
    return;
  }
  const int version = std::clamp(
      static_cast<int>(wl_resource_get_version(resource)), 1,
      static_cast<int>(kDataDeviceManagerVersion));
  wl_resource* source_resource =
      wl_resource_create(client, &wl_data_source_interface, version, id);
  if (!source_resource) {
    wl_client_post_no_memory(client);
    return;
  }
  auto* source = new Source();
  source->impl = impl;
  source->resource = source_resource;
  source->client = client;
  wl_resource_set_implementation(source_resource, &kSourceImpl, source,
                                 &Impl::SourceResourceDestroyed);
  impl->sources_.push_back(source);
  impl->WatchClient(client);
}

// static
void LdeClipboard::Impl::ManagerGetDataDevice(wl_client* client,
                                              wl_resource* resource,
                                              uint32_t id,
                                              wl_resource* /*seat_resource*/) {
  auto* impl = static_cast<Impl*>(wl_resource_get_user_data(resource));
  if (!impl || !impl->initialized_ || impl->shutting_down_) {
    return;
  }
  const int version = std::clamp(
      static_cast<int>(wl_resource_get_version(resource)), 1,
      static_cast<int>(kDataDeviceManagerVersion));
  wl_resource* device_resource =
      wl_resource_create(client, &wl_data_device_interface, version, id);
  if (!device_resource) {
    wl_client_post_no_memory(client);
    return;
  }
  auto* device = new Device();
  device->impl = impl;
  device->resource = device_resource;
  device->client = client;
  wl_resource_set_implementation(device_resource, &kDeviceImpl, device,
                                 &Impl::DeviceResourceDestroyed);
  impl->devices_.push_back(device);
  impl->WatchClient(client);
  // A device created by the already focused client gets the current selection
  // at once, as if it had existed when focus arrived.
  if (impl->focus_client_ == client) {
    impl->SendCurrentSelectionToDevice(device);
  }
}

// static
void LdeClipboard::Impl::ManagerRelease(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

// static
void LdeClipboard::Impl::DeviceStartDrag(wl_client* client,
                                         wl_resource* resource,
                                         wl_resource* source_resource,
                                         wl_resource* origin,
                                         wl_resource* icon,
                                         uint32_t serial) {
  auto* device = static_cast<Device*>(wl_resource_get_user_data(resource));
  Impl* impl = device ? device->impl : nullptr;
  if (!impl || !impl->initialized_ || impl->shutting_down_ || !impl->display_) {
    return;
  }
  Source* source = nullptr;
  if (source_resource) {
    source = static_cast<Source*>(
        wl_resource_get_user_data(source_resource));
    if (!source || source->impl != impl || !source->resource ||
        source->client != client) {
      return;
    }
  }
  if (impl->drag_active_) {
    impl->CancelDragInternal(/*notify_source=*/true, /*send_leave=*/true);
  }
  double pointer_x = 0;
  double pointer_y = 0;
  const bool has_pointer =
      !impl->hooks_.pointer_position.is_null() &&
      impl->hooks_.pointer_position.Run(&pointer_x, &pointer_y);
  if (!has_pointer || impl->hooks_.start.is_null() ||
      !impl->hooks_.start.Run(client, origin, icon)) {
    // No compositor pointer or hook, or invalid surfaces: cancel the source so
    // the drag initiator does not wait forever.
    if (source && source->resource) {
      wl_data_source_send_cancelled(source->resource);
    }
    return;
  }
  impl->drag_active_ = true;
  impl->drag_source_ = source;
  impl->drag_source_client_ = client;
  impl->drag_origin_surface_ = origin;
  impl->drag_icon_surface_ = icon;
  impl->drag_target_device_ = nullptr;
  impl->drag_target_client_ = nullptr;
  impl->drag_target_surface_ = nullptr;
  impl->drag_offer_ = nullptr;
  impl->drag_accepted_mime_.clear();
  impl->drag_target_actions_ = kDndActionNone;
  impl->drag_target_preferred_action_ = kDndActionNone;
  impl->drag_selected_action_ = kDndActionNone;
  impl->drag_action_sent_ = kDndActionNone;
  impl->drag_drop_performed_ = false;
  impl->WatchClient(client);
  impl->drag_pointer_x_ = pointer_x;
  impl->drag_pointer_y_ = pointer_y;
  impl->UpdateDragPosition(pointer_x, pointer_y);
  (void)serial;
}

// static
void LdeClipboard::Impl::DeviceSetSelection(wl_client*,
                                            wl_resource* resource,
                                            wl_resource* source,
                                            uint32_t serial) {
  auto* device = static_cast<Device*>(wl_resource_get_user_data(resource));
  if (device && device->impl) {
    device->impl->SetSelection(source, serial);
  }
}

// static
void LdeClipboard::Impl::DeviceRelease(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

// static
void LdeClipboard::Impl::SourceOffer(wl_client*,
                                     wl_resource* resource,
                                     const char* mime_type) {
  auto* source = static_cast<Source*>(wl_resource_get_user_data(resource));
  if (!source || !source->impl || !mime_type ||
      source->impl->shutting_down_) {
    return;
  }
  // Ignore empty MIME types and duplicates.
  if (mime_type[0] == '\0') {
    return;
  }
  if (std::find(source->mime_types.begin(), source->mime_types.end(),
                mime_type) != source->mime_types.end()) {
    return;
  }
  source->mime_types.emplace_back(mime_type);
}

// static
void LdeClipboard::Impl::SourceDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

// static
void LdeClipboard::Impl::SourceSetActions(wl_client*,
                                          wl_resource* resource,
                                          uint32_t dnd_actions) {
  auto* source = static_cast<Source*>(wl_resource_get_user_data(resource));
  if (!source || !source->impl || source->impl->shutting_down_) {
    return;
  }
  Impl* impl = source->impl;
  if (dnd_actions & ~kDndActionMask) {
    VLOG(1) << "Ignoring unknown drag-and-drop source action bits: "
            << dnd_actions;
  }
  source->actions = dnd_actions & kDndActionMask;
  if (impl->drag_active_ && impl->drag_source_ == source) {
    if (impl->drag_offer_ && impl->drag_offer_->impl == impl &&
        impl->drag_offer_->resource &&
        wl_resource_get_version(impl->drag_offer_->resource) >= 3 &&
        !impl->shutting_down_ && impl->display_) {
      wl_data_offer_send_source_actions(impl->drag_offer_->resource,
                                        source->actions);
    }
    impl->UpdateDragAction();
  }
}

// static
void LdeClipboard::Impl::OfferAccept(wl_client*,
                                     wl_resource* resource,
                                     uint32_t /*serial*/,
                                     const char* mime_type) {
  auto* offer = static_cast<Offer*>(wl_resource_get_user_data(resource));
  Impl* impl = offer ? offer->impl : nullptr;
  if (!impl || !impl->initialized_ || impl->shutting_down_) {
    return;
  }
  if (offer->is_drag) {
    if (impl->drag_offer_ == offer) {
      impl->HandleDragAccept(offer, mime_type);
    }
    return;
  }
  // Only drag-and-drop uses accept for feedback; a selection offer has no
  // actions to negotiate.
}

// static
void LdeClipboard::Impl::OfferReceive(wl_client*,
                                      wl_resource* resource,
                                      const char* mime_type,
                                      int32_t fd) {
  auto* offer = static_cast<Offer*>(wl_resource_get_user_data(resource));
  Impl* impl = offer ? offer->impl : nullptr;
  bool forwarded = false;
  if (impl && impl->initialized_ && !impl->shutting_down_ && mime_type &&
      fd >= 0) {
    Source* source = offer->source;
    if (source && source->impl == impl && source->resource &&
        SourceOffersMime(*source, mime_type)) {
      // wl_data_offer.receive passes the write end of the receiver's pipe.
      // Forward that same descriptor to the selection owner through
      // wl_data_source.send; libwayland duplicates the fd when it marshals the
      // event and closes its copy, so the server closes its own copy below.
      wl_data_source_send_send(source->resource, mime_type, fd);
      forwarded = true;
    }
  }
  if (fd >= 0) {
    close(fd);
  }
  if (!forwarded) {
    VLOG(1) << "Clipboard receive for a MIME type or source that is no "
               "longer available; the receiver gets end-of-file.";
  }
}

// static
void LdeClipboard::Impl::OfferDestroy(wl_client*, wl_resource* resource) {
  wl_resource_destroy(resource);
}

// static
void LdeClipboard::Impl::OfferFinish(wl_client*, wl_resource* resource) {
  auto* offer = static_cast<Offer*>(wl_resource_get_user_data(resource));
  Impl* impl = offer ? offer->impl : nullptr;
  if (!offer) {
    return;
  }
  if (offer->is_drag) {
    if (impl && impl->drag_offer_ == offer) {
      impl->HandleDragFinish(offer);
    }
    return;
  }
  // For a selection offer, treat finish() as a destroy so a client that calls
  // it does not get disconnected.
  wl_resource_destroy(resource);
}

// static
void LdeClipboard::Impl::OfferSetActions(wl_client*,
                                         wl_resource* resource,
                                         uint32_t dnd_actions,
                                         uint32_t preferred_action) {
  auto* offer = static_cast<Offer*>(wl_resource_get_user_data(resource));
  Impl* impl = offer ? offer->impl : nullptr;
  if (!impl || !impl->initialized_ || impl->shutting_down_) {
    return;
  }
  if (offer->is_drag) {
    if (impl->drag_offer_ == offer) {
      impl->HandleDragSetActions(offer, dnd_actions, preferred_action);
    }
    return;
  }
  // Drag-and-drop actions are not negotiated for selections.
}

// static
void LdeClipboard::Impl::DeviceResourceDestroyed(wl_resource* resource) {
  auto* device = static_cast<Device*>(wl_resource_get_user_data(resource));
  if (!device) {
    return;
  }
  Impl* impl = device->impl;
  device->resource = nullptr;
  device->impl = nullptr;
  if (impl) {
    if (impl->drag_target_device_ == device) {
      const bool after_drop = impl->drag_drop_performed_;
      impl->drag_target_device_ = nullptr;
      impl->drag_target_client_ = nullptr;
      impl->drag_target_surface_ = nullptr;
      if (after_drop) {
        impl->CancelDragInternal(/*notify_source=*/true,
                                 /*send_leave=*/false);
      } else {
        impl->DetachDragOffer();
        impl->drag_accepted_mime_.clear();
        impl->drag_target_actions_ = kDndActionNone;
        impl->drag_target_preferred_action_ = kDndActionNone;
        impl->NotifySourceTarget(nullptr);
        impl->UpdateDragAction();
      }
    }
    impl->RemoveDevice(device);
  }
  delete device;
}

// static
void LdeClipboard::Impl::SourceResourceDestroyed(wl_resource* resource) {
  auto* source = static_cast<Source*>(wl_resource_get_user_data(resource));
  if (!source) {
    return;
  }
  Impl* impl = source->impl;
  source->resource = nullptr;
  if (impl) {
    impl->OnDragSourceDestroyed(source);
    source->impl = nullptr;
    impl->RemoveSource(source);
    for (Offer* offer : source->offers) {
      if (offer && offer->source == source) {
        offer->source = nullptr;
      }
    }
    if (impl->selected_ == source) {
      impl->selected_ = nullptr;
      if (!impl->shutting_down_ && impl->display_ && impl->focus_client_) {
        impl->SendSelectionNullToClient(impl->focus_client_);
      }
    }
  } else {
    source->impl = nullptr;
  }
  source->offers.clear();
  delete source;
}

// static
void LdeClipboard::Impl::OfferResourceDestroyed(wl_resource* resource) {
  auto* offer = static_cast<Offer*>(wl_resource_get_user_data(resource));
  if (!offer) {
    return;
  }
  Impl* impl = offer->impl;
  offer->resource = nullptr;
  offer->impl = nullptr;
  if (impl) {
    Source* source = offer->source;
    if (source && source->impl == impl) {
      auto& list = source->offers;
      list.erase(std::remove(list.begin(), list.end(), offer), list.end());
    }
    offer->source = nullptr;
    if (impl->drag_offer_ == offer) {
      // The target destroyed its drag offer. Before the drop this cancels the
      // drag; after the drop it means the target did not finish, so the source
      // still gets cancelled instead of dnd_finished.
      impl->drag_offer_ = nullptr;
      impl->CancelDragInternal(/*notify_source=*/true, /*send_leave=*/true);
    }
    impl->RemoveOffer(offer);
  }
  offer->source = nullptr;
  delete offer;
}

// static
void LdeClipboard::Impl::ClientDestroyNotify(wl_client_destroy_listener* listener,
                                             wl_client* client) {
  auto* watch = reinterpret_cast<ClientWatch*>(listener);
  Impl* impl = watch->impl;
  if (impl) {
    impl->watches_.erase(
        std::remove(impl->watches_.begin(), impl->watches_.end(), watch),
        impl->watches_.end());
    impl->OnClientDestroyed(client);
  }
  delete watch;
}

LdeClipboard::LdeClipboard() : impl_(std::make_unique<Impl>()) {}

LdeClipboard::~LdeClipboard() {
  if (impl_) {
    impl_->Shutdown();
  }
}

bool LdeClipboard::Init(wl_display* display) {
  return impl_ && impl_->Init(display);
}

void LdeClipboard::SetDragHooks(DragHooks hooks) {
  if (impl_) {
    impl_->SetDragHooks(std::move(hooks));
  }
}

void LdeClipboard::SetFocusClient(wl_client* client) {
  if (impl_) {
    impl_->SetFocusClient(client);
  }
}

bool LdeClipboard::IsDragActive() const {
  return impl_ && impl_->IsDragActive();
}

void LdeClipboard::UpdateDragPosition(double x, double y) {
  if (impl_) {
    impl_->UpdateDragPosition(x, y);
  }
}

bool LdeClipboard::EndDrag() {
  return impl_ && impl_->EndDrag();
}

bool LdeClipboard::CancelDrag() {
  return impl_ && impl_->CancelDrag();
}

void LdeClipboard::OnSurfaceRemoved(wl_resource* surface_resource) {
  if (impl_) {
    impl_->OnSurfaceRemoved(surface_resource);
  }
}

void LdeClipboard::Shutdown() {
  if (impl_) {
    impl_->Shutdown();
  }
}

}  // namespace kibaos
