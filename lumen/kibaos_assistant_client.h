// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_KIBAOS_ASSISTANT_CLIENT_H_
#define LUMEN_KIBAOS_ASSISTANT_CLIENT_H_

#include <string>

#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"

namespace dbus {
class Bus;
class ObjectProxy;
class Response;
class Signal;
}  // namespace dbus

namespace kibaos {

// Talks to org.kibaos.Kiba1, the interface the Gummi assistant daemon
// (kibavoiced, from kibaos-kai) exports at /org/kibaos/Kiba on the session bus.
//
// This class only speaks D-Bus: it draws nothing and knows nothing about views.
// The shell's card observes it through Observer and calls the methods that
// kibaos-kai/org.kibaos.Kiba1.xml defines.
class AssistantClient {
 public:
  // Every callback runs on the thread that called Start().
  class Observer {
   public:
    virtual void OnAssistantStateChanged(const std::string& state,
                                         const std::string& status) = 0;
    virtual void OnAssistantWakeHeard() = 0;
    virtual void OnAssistantTranscribed(const std::string& text) = 0;
    virtual void OnAssistantAnswered(const std::string& question,
                                     const std::string& answer) = 0;
    virtual void OnAssistantLevel(double rms,
                                  double low,
                                  double mid,
                                  double high) = 0;
    virtual void OnAssistantMutedChanged(bool muted) = 0;
    virtual void OnAssistantReadyChanged(bool ready) = 0;

   protected:
    virtual ~Observer() = default;
  };

  AssistantClient();
  ~AssistantClient();

  AssistantClient(const AssistantClient&) = delete;
  AssistantClient& operator=(const AssistantClient&) = delete;

  // Connects to the session bus, subscribes to the org.kibaos.Kiba1 signals and
  // asks for the daemon's current state. Returns false when there is no session
  // bus to talk to, so the shell can run without the card instead of failing.
  bool Start(Observer* observer);

  // Unsubscribes and closes the bus connection. Safe to call more than once.
  void Shutdown();

  // The org.kibaos.Kiba1 methods the card uses. They do nothing before Start()
  // has succeeded.
  void Talk();
  void StopTalking();
  void Ask(const std::string& text);
  void SetMuted(bool muted);
  void SetLevelStream(bool enabled);

 private:
  void OnStateChanged(dbus::Signal* signal);
  void OnWakeHeard(dbus::Signal* signal);
  void OnTranscribed(dbus::Signal* signal);
  void OnAnswered(dbus::Signal* signal);
  void OnLevel(dbus::Signal* signal);
  void OnSignalConnected(const std::string& interface_name,
                         const std::string& signal_name,
                         bool success);
  void OnPropertyResponse(const std::string& property,
                          dbus::Response* response);

  // Calls |method| on org.kibaos.Kiba1, appending |flag| when the method takes
  // an argument.
  void Call(const std::string& method, const bool* flag);
  void RequestProperty(const std::string& property);

  raw_ptr<Observer> observer_ = nullptr;
  scoped_refptr<dbus::Bus> bus_;
  raw_ptr<dbus::ObjectProxy> proxy_ = nullptr;
  std::string state_;
  std::string status_;
  bool muted_ = false;
  bool ready_ = false;
  base::WeakPtrFactory<AssistantClient> weak_factory_{this};
};

}  // namespace kibaos

#endif  // LUMEN_KIBAOS_ASSISTANT_CLIENT_H_
