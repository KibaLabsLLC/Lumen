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

namespace kibaos {

namespace {

// The wl_data_device_manager version this server implements. Version 3 adds
// the drag-and-drop action requests; the clipboard selection itself needs only
// version 1. Version 4's release request is not exposed.
constexpr uint32_t kDataDeviceManagerVersion = 3;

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
    // The source this offer describes, or null after the source is destroyed.
    Source* source = nullptr;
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
  void SetFocusClient(wl_client* client);
  void Shutdown();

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
  void SendCurrentSelectionToDevice(Device* device);
  void SendCurrentSelectionToClient(wl_client* client);
  static bool SourceOffersMime(const Source& source, const char* mime_type);
  void RemoveDevice(Device* device);
  void RemoveSource(Source* source);
  void RemoveOffer(Offer* offer);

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
      !selected_ && !focus_client_) {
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
  initialized_ = false;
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

void LdeClipboard::Impl::OnClientDestroyed(wl_client* client) {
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
  const int version = wl_resource_get_version(device->resource);
  wl_resource* offer_resource =
      wl_resource_create(device->client, &wl_data_offer_interface,
                         std::clamp(version, 1, static_cast<int>(
                                 kDataDeviceManagerVersion)),
                         0);
  if (!offer_resource) {
    wl_data_device_send_selection(device->resource, nullptr);
    return;
  }
  auto* offer = new Offer();
  offer->impl = this;
  offer->resource = offer_resource;
  offer->client = device->client;
  offer->source = source;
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
  wl_data_device_send_selection(device->resource, offer_resource);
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
  const int version = std::clamp(wl_resource_get_version(resource), 1,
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
  const int version = std::clamp(wl_resource_get_version(resource), 1,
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
void LdeClipboard::Impl::DeviceStartDrag(wl_client*,
                                         wl_resource* /*resource*/,
                                         wl_resource* source_resource,
                                         wl_resource* /*origin*/,
                                         wl_resource* /*icon*/,
                                         uint32_t /*serial*/) {
  // Drag-and-drop is not implemented. Cancel the drag source, if the client
  // gave one, so the drag initiator ends its drag instead of waiting forever.
  auto* source = static_cast<Source*>(
      wl_resource_get_user_data(source_resource));
  if (source && source->impl && source->impl->initialized_ &&
      !source->impl->shutting_down_ && source->resource) {
    wl_data_source_send_cancelled(source->resource);
  }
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
  if (source && source->impl && !source->impl->shutting_down_) {
    source->actions = dnd_actions;
  }
}

// static
void LdeClipboard::Impl::OfferAccept(wl_client*,
                                     wl_resource* /*resource*/,
                                     uint32_t /*serial*/,
                                     const char* /*mime_type*/) {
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
  // finish() belongs to drag-and-drop. For a selection offer, treat it as a
  // destroy so a client that calls it does not get disconnected.
  wl_resource_destroy(resource);
}

// static
void LdeClipboard::Impl::OfferSetActions(wl_client*,
                                         wl_resource* /*resource*/,
                                         uint32_t /*dnd_actions*/,
                                         uint32_t /*preferred_action*/) {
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
  source->impl = nullptr;
  if (impl) {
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

void LdeClipboard::SetFocusClient(wl_client* client) {
  if (impl_) {
    impl_->SetFocusClient(client);
  }
}

void LdeClipboard::Shutdown() {
  if (impl_) {
    impl_->Shutdown();
  }
}

}  // namespace kibaos
