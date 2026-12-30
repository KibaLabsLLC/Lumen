// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/top_bar/kiba_media_controller.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
#include "dbus/bus.h"
#include "dbus/message.h"
#include "dbus/object_proxy.h"

namespace ash {

namespace {

constexpr char kMprisPrefix[] = "org.mpris.MediaPlayer2.";
constexpr size_t kMprisPrefixLength = sizeof(kMprisPrefix) - 1;
constexpr char kMprisObjectPath[] = "/org/mpris/MediaPlayer2";
constexpr char kPlayerInterface[] = "org.mpris.MediaPlayer2.Player";
constexpr char kPropertiesInterface[] = "org.freedesktop.DBus.Properties";
constexpr char kDBusService[] = "org.freedesktop.DBus";
constexpr char kDBusPath[] = "/org/freedesktop/DBus";

// The metadata keys the control center row shows.
constexpr char kTitleKey[] = "xesam:title";
constexpr char kArtistKey[] = "xesam:artist";

void DeleteResponse(dbus::Response* response) {
  delete response;
}

bool IsMprisName(const std::string& name) {
  return name.compare(0, kMprisPrefixLength, kMprisPrefix) == 0;
}

// Reads an a{sv} MPRIS metadata dictionary (already entered, so the reader is
// inside the array) and updates |title| and |artist| for the keys it has.
void ReadMetadata(dbus::MessageReader* array, std::string* title,
                  std::string* artist) {
  while (array->HasMoreData()) {
    dbus::MessageReader entry(nullptr);
    if (!array->PopDictEntry(&entry)) {
      break;
    }
    std::string key;
    if (!entry.PopString(&key)) {
      break;
    }
    dbus::MessageReader value(nullptr);
    if (!entry.PopVariant(&value)) {
      break;
    }
    if (key == kTitleKey) {
      std::string text;
      if (value.PopString(&text)) {
        *title = text;
      }
    } else if (key == kArtistKey) {
      dbus::MessageReader artists(nullptr);
      if (value.PopArray(&artists)) {
        std::string joined;
        while (artists.HasMoreData()) {
          std::string name;
          if (!artists.PopString(&name)) {
            break;
          }
          if (!joined.empty()) {
            joined += ", ";
          }
          joined += name;
        }
        *artist = joined;
      }
    }
  }
}

}  // namespace

struct KibaMediaController::Player {
  std::string bus_name;
  raw_ptr<dbus::ObjectProxy> proxy = nullptr;
  std::string playback_status;
  std::string title;
  std::string artist;
};

KibaMediaController::KibaMediaController() = default;

KibaMediaController::~KibaMediaController() {
  Stop();
}

void KibaMediaController::Start(Observer* observer) {
  if (bus_) {
    return;
  }
  observer_ = observer;

  dbus::Bus::Options options;
  options.bus_type = dbus::Bus::SESSION;
  // A private connection keeps the media traffic off any other dbus::Bus this
  // process shares.
  options.connection_type = dbus::Bus::PRIVATE;
  bus_ = base::MakeRefCounted<dbus::Bus>(std::move(options));
  if (!bus_->Connect()) {
    LOG(INFO) << "No session bus; the control center media row is idle.";
    // A failed CUSTOM_ADDRESS registration can leave a live connection, and
    // ~Bus() requires the connection to be shut down first.
    bus_->ShutdownAndBlock();
    bus_ = nullptr;
    observer_ = nullptr;
    return;
  }

  bus_proxy_ =
      bus_->GetObjectProxy(kDBusService, dbus::ObjectPath(kDBusPath));
  bus_proxy_->ConnectToSignal(
      kDBusService, "NameOwnerChanged",
      base::BindRepeating(&KibaMediaController::OnNameOwnerChanged,
                          weak_factory_.GetWeakPtr()),
      base::BindOnce(&KibaMediaController::OnSignalConnected,
                     weak_factory_.GetWeakPtr()));

  dbus::MethodCall call(kDBusService, "ListNames");
  bus_proxy_->CallMethod(
      &call, dbus::ObjectProxy::TIMEOUT_USE_DEFAULT,
      base::BindOnce(&KibaMediaController::OnListNamesResponse,
                     weak_factory_.GetWeakPtr()));
}

void KibaMediaController::Stop() {
  weak_factory_.InvalidateWeakPtrs();
  players_.clear();
  bus_proxy_ = nullptr;
  if (bus_) {
    bus_->ShutdownAndBlock();
    bus_ = nullptr;
  }
  observer_ = nullptr;
  active_bus_name_.clear();
  track_ = Track();
}

void KibaMediaController::PlayPause() {
  CallPlayerMethod("PlayPause");
}

void KibaMediaController::Next() {
  CallPlayerMethod("Next");
}

void KibaMediaController::Previous() {
  CallPlayerMethod("Previous");
}

void KibaMediaController::CallPlayerMethod(const char* method) {
  Player* player = FindPlayer(active_bus_name_);
  if (!player || !player->proxy) {
    return;
  }
  dbus::MethodCall call(kPlayerInterface, method);
  player->proxy->CallMethod(&call, dbus::ObjectProxy::TIMEOUT_USE_DEFAULT,
                            base::BindOnce(&DeleteResponse));
}

void KibaMediaController::OnSignalConnected(
    const std::string& /*interface_name*/,
    const std::string& /*signal_name*/,
    bool success) {
  if (!success) {
    VLOG(1) << "Could not subscribe to a media D-Bus signal.";
  }
}

void KibaMediaController::OnListNamesResponse(dbus::Response* response) {
  std::unique_ptr<dbus::Response> owned(response);
  if (!response) {
    return;
  }
  dbus::MessageReader reader(response);
  std::vector<std::string> names;
  if (!reader.PopArrayOfStrings(&names)) {
    return;
  }
  for (const std::string& name : names) {
    if (IsMprisName(name)) {
      AddPlayer(name);
    }
  }
}

void KibaMediaController::OnNameOwnerChanged(dbus::Signal* signal) {
  if (!signal) {
    return;
  }
  dbus::MessageReader reader(signal);
  std::string name;
  std::string old_owner;
  std::string new_owner;
  if (!reader.PopString(&name) || !reader.PopString(&old_owner) ||
      !reader.PopString(&new_owner)) {
    return;
  }
  if (!IsMprisName(name)) {
    return;
  }
  if (new_owner.empty()) {
    RemovePlayer(name);
    return;
  }
  if (FindPlayer(name)) {
    // The player restarted under the same name; read its state again.
    RequestPlayerProperties(FindPlayer(name));
  } else {
    AddPlayer(name);
  }
}

void KibaMediaController::AddPlayer(const std::string& bus_name) {
  if (!bus_ || FindPlayer(bus_name)) {
    return;
  }
  auto player = std::make_unique<Player>();
  player->bus_name = bus_name;
  player->proxy =
      bus_->GetObjectProxy(bus_name, dbus::ObjectPath(kMprisObjectPath));

  auto* raw_player = player.get();
  player->proxy->ConnectToSignal(
      kPropertiesInterface, "PropertiesChanged",
      base::BindRepeating(&KibaMediaController::OnPropertiesChanged,
                          weak_factory_.GetWeakPtr(), bus_name),
      base::BindOnce(&KibaMediaController::OnSignalConnected,
                     weak_factory_.GetWeakPtr()));
  players_.push_back(std::move(player));
  RequestPlayerProperties(raw_player);
}

void KibaMediaController::RemovePlayer(const std::string& bus_name) {
  players_.erase(
      std::remove_if(players_.begin(), players_.end(),
                     [&bus_name](const std::unique_ptr<Player>& player) {
                       return player->bus_name == bus_name;
                     }),
      players_.end());
  UpdateTrack();
}

KibaMediaController::Player* KibaMediaController::FindPlayer(
    const std::string& bus_name) {
  if (bus_name.empty()) {
    return nullptr;
  }
  for (const auto& player : players_) {
    if (player->bus_name == bus_name) {
      return player.get();
    }
  }
  return nullptr;
}

void KibaMediaController::RequestPlayerProperties(Player* player) {
  if (!player || !player->proxy) {
    return;
  }
  dbus::MethodCall call(kPropertiesInterface, "GetAll");
  dbus::MessageWriter writer(&call);
  writer.AppendString(kPlayerInterface);
  player->proxy->CallMethod(
      &call, dbus::ObjectProxy::TIMEOUT_USE_DEFAULT,
      base::BindOnce(&KibaMediaController::OnGetAllResponse,
                     weak_factory_.GetWeakPtr(), player->bus_name));
}

void KibaMediaController::OnGetAllResponse(const std::string& bus_name,
                                           dbus::Response* response) {
  std::unique_ptr<dbus::Response> owned(response);
  Player* player = FindPlayer(bus_name);
  if (!response || !player) {
    return;
  }
  dbus::MessageReader reader(response);
  dbus::MessageReader properties(nullptr);
  if (!reader.PopArray(&properties)) {
    return;
  }
  while (properties.HasMoreData()) {
    dbus::MessageReader entry(nullptr);
    if (!properties.PopDictEntry(&entry)) {
      break;
    }
    std::string key;
    if (!entry.PopString(&key)) {
      break;
    }
    dbus::MessageReader value(nullptr);
    if (!entry.PopVariant(&value)) {
      break;
    }
    if (key == "PlaybackStatus") {
      std::string status;
      if (value.PopString(&status)) {
        player->playback_status = status;
      }
    } else if (key == "Metadata") {
      dbus::MessageReader metadata(nullptr);
      if (value.PopArray(&metadata)) {
        ReadMetadata(&metadata, &player->title, &player->artist);
      }
    }
  }
  // The first properties reply also decides which player is active, so the
  // row is recomputed even when every value stayed empty.
  UpdateTrack();
}

void KibaMediaController::OnPropertiesChanged(const std::string& bus_name,
                                              dbus::Signal* signal) {
  Player* player = FindPlayer(bus_name);
  if (!signal || !player) {
    return;
  }
  dbus::MessageReader reader(signal);
  std::string interface_name;
  if (!reader.PopString(&interface_name) ||
      interface_name != kPlayerInterface) {
    return;
  }
  dbus::MessageReader properties(nullptr);
  if (!reader.PopArray(&properties)) {
    return;
  }
  const std::string old_status = player->playback_status;
  const std::string old_title = player->title;
  const std::string old_artist = player->artist;
  while (properties.HasMoreData()) {
    dbus::MessageReader entry(nullptr);
    if (!properties.PopDictEntry(&entry)) {
      break;
    }
    std::string key;
    if (!entry.PopString(&key)) {
      break;
    }
    dbus::MessageReader value(nullptr);
    if (!entry.PopVariant(&value)) {
      break;
    }
    if (key == "PlaybackStatus") {
      std::string status;
      if (value.PopString(&status)) {
        player->playback_status = status;
      }
    } else if (key == "Metadata") {
      dbus::MessageReader metadata(nullptr);
      if (value.PopArray(&metadata)) {
        std::string title = player->title;
        std::string artist = player->artist;
        ReadMetadata(&metadata, &title, &artist);
        player->title = title;
        player->artist = artist;
      }
    }
  }
  if (old_status != player->playback_status ||
      old_title != player->title || old_artist != player->artist) {
    UpdateTrack();
  }
}

void KibaMediaController::UpdateTrack() {
  Player* best = nullptr;
  auto score = [](const Player& player) {
    int value = 0;
    if (player.playback_status == "Playing") {
      value += 8;
    } else if (player.playback_status == "Paused") {
      value += 4;
    } else {
      value += 1;
    }
    if (!player.title.empty()) {
      value += 2;
    }
    return value;
  };
  for (const auto& player : players_) {
    if (!player->title.empty() || player->playback_status == "Playing" ||
        player->playback_status == "Paused") {
      if (!best || score(*player) > score(*best)) {
        best = player.get();
      }
    }
  }

  Track next;
  active_bus_name_.clear();
  if (best) {
    active_bus_name_ = best->bus_name;
    next.available = true;
    next.playing = best->playback_status == "Playing";
    if (!best->title.empty()) {
      next.title = base::UTF8ToUTF16(best->title);
    } else {
      const std::string app_name =
          best->bus_name.substr(std::min(kMprisPrefixLength,
                                         best->bus_name.size()));
      next.title = base::UTF8ToUTF16(app_name.empty() ? "Media" : app_name);
    }
    next.artist = base::UTF8ToUTF16(best->artist);
  }

  if (next.available == track_.available &&
      next.playing == track_.playing && next.title == track_.title &&
      next.artist == track_.artist) {
    return;
  }
  track_ = std::move(next);
  if (observer_) {
    observer_->OnKibaMediaChanged();
  }
}

}  // namespace ash
