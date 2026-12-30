// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_KIBA_MEDIA_CONTROLLER_H_
#define ASH_SYSTEM_TOP_BAR_KIBA_MEDIA_CONTROLLER_H_

#include <memory>
#include <string>
#include <vector>

#include "ash/ash_export.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"

namespace dbus {
class Bus;
class ObjectProxy;
class Response;
class Signal;
}  // namespace dbus

namespace ash {

// Watches the MPRIS players on the D-Bus session bus and drives the one that
// is playing (or, if none is playing, the one that is paused). This is the
// media source behind the control center media row: it reads each player's
// PlaybackStatus and Metadata fields and calls PlayPause, Next and Previous
// on the active player, so the row shows and controls real media instead of
// a painted placeholder.
//
// Start() connects to the session bus; when there is no session bus the
// controller stays idle and track().available is false. All callbacks run on
// the thread that called Start().
class ASH_EXPORT KibaMediaController {
 public:
  struct Track {
    bool available = false;
    bool playing = false;
    std::u16string title;
    std::u16string artist;
  };

  class Observer {
   public:
    // Called when the track, title, artist or play state changed.
    virtual void OnKibaMediaChanged() = 0;

   protected:
    virtual ~Observer() = default;
  };

  KibaMediaController();
  ~KibaMediaController();

  KibaMediaController(const KibaMediaController&) = delete;
  KibaMediaController& operator=(const KibaMediaController&) = delete;

  // Connects to the session bus and starts watching MPRIS players. Does
  // nothing when already started. |observer| may be null.
  void Start(Observer* observer);

  // Stops watching and closes the bus connection. Safe to call more than once.
  void Stop();

  const Track& track() const { return track_; }

  // Transport controls for the active player. They do nothing when no player
  // is available.
  void PlayPause();
  void Next();
  void Previous();

 private:
  struct Player;

  void OnListNamesResponse(dbus::Response* response);
  void OnNameOwnerChanged(dbus::Signal* signal);
  void OnPropertiesChanged(const std::string& bus_name, dbus::Signal* signal);
  void OnSignalConnected(const std::string& interface_name,
                         const std::string& signal_name,
                         bool success);
  void OnGetAllResponse(const std::string& bus_name,
                        dbus::Response* response);

  void AddPlayer(const std::string& bus_name);
  void RemovePlayer(const std::string& bus_name);
  Player* FindPlayer(const std::string& bus_name);
  void RequestPlayerProperties(Player* player);
  void UpdateTrack();
  void CallPlayerMethod(const char* method);

  raw_ptr<Observer> observer_ = nullptr;
  scoped_refptr<dbus::Bus> bus_;
  raw_ptr<dbus::ObjectProxy> bus_proxy_ = nullptr;
  std::vector<std::unique_ptr<Player>> players_;
  Track track_;
  std::string active_bus_name_;
  base::WeakPtrFactory<KibaMediaController> weak_factory_{this};
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_KIBA_MEDIA_CONTROLLER_H_
