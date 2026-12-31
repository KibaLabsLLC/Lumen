// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_assistant_client.h"

#include <memory>
#include <utility>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "dbus/bus.h"
#include "dbus/message.h"
#include "dbus/object_path.h"
#include "dbus/object_proxy.h"

namespace kibaos {
namespace {

// The name, path and interface kibaos-kai installs and kibavoiced exports. The
// daemon is bus-activatable through data/org.kibaos.Kiba.service, so asking for
// a property at login is what starts it.
constexpr char kServiceName[] = "org.kibaos.Kiba";
constexpr char kObjectPath[] = "/org/kibaos/Kiba";
constexpr char kInterface[] = "org.kibaos.Kiba1";
constexpr char kPropertiesInterface[] = "org.freedesktop.DBus.Properties";

// The org.kibaos.Kiba1 methods answer with nothing, but a reply still has to be
// freed.
void DeleteResponse(dbus::Response* response) {
  delete response;
}

}  // namespace

AssistantClient::AssistantClient() = default;

AssistantClient::~AssistantClient() {
  Shutdown();
}

bool AssistantClient::Start(Observer* observer) {
  CHECK(!bus_) << "AssistantClient::Start() called more than once";
  observer_ = observer;

  dbus::Bus::Options options;
  options.bus_type = dbus::Bus::SESSION;
  // A private connection keeps the shell's assistant traffic off any other
  // dbus::Bus the process shares.
  options.connection_type = dbus::Bus::PRIVATE;
  // dbus::Bus takes the options by value and they are move-only.
  bus_ = base::MakeRefCounted<dbus::Bus>(std::move(options));
  if (!bus_->Connect()) {
    LOG(WARNING) << "No session bus; the Gummi assistant card stays out of the "
                    "shell.";
    bus_ = nullptr;
    observer_ = nullptr;
    return false;
  }

  proxy_ = bus_->GetObjectProxy(kServiceName, dbus::ObjectPath(kObjectPath));

  // OnConnectedCallback runs with the interface name, the signal name and the
  // result, so the handler takes them from the proxy rather than binding them.
  proxy_->ConnectToSignal(
      kInterface, "StateChanged",
      base::BindRepeating(&AssistantClient::OnStateChanged,
                          weak_factory_.GetWeakPtr()),
      base::BindOnce(&AssistantClient::OnSignalConnected,
                     weak_factory_.GetWeakPtr()));
  proxy_->ConnectToSignal(
      kInterface, "WakeHeard",
      base::BindRepeating(&AssistantClient::OnWakeHeard,
                          weak_factory_.GetWeakPtr()),
      base::BindOnce(&AssistantClient::OnSignalConnected,
                     weak_factory_.GetWeakPtr()));
  proxy_->ConnectToSignal(
      kInterface, "Transcribed",
      base::BindRepeating(&AssistantClient::OnTranscribed,
                          weak_factory_.GetWeakPtr()),
      base::BindOnce(&AssistantClient::OnSignalConnected,
                     weak_factory_.GetWeakPtr()));
  proxy_->ConnectToSignal(
      kInterface, "Answered",
      base::BindRepeating(&AssistantClient::OnAnswered,
                          weak_factory_.GetWeakPtr()),
      base::BindOnce(&AssistantClient::OnSignalConnected,
                     weak_factory_.GetWeakPtr()));
  proxy_->ConnectToSignal(
      kInterface, "Level",
      base::BindRepeating(&AssistantClient::OnLevel,
                          weak_factory_.GetWeakPtr()),
      base::BindOnce(&AssistantClient::OnSignalConnected,
                     weak_factory_.GetWeakPtr()));

  RequestProperty("State");
  RequestProperty("Status");
  RequestProperty("Muted");
  RequestProperty("Ready");
  return true;
}

void AssistantClient::Shutdown() {
  proxy_ = nullptr;
  if (bus_) {
    bus_->ShutdownAndBlock();
    bus_ = nullptr;
  }
  observer_ = nullptr;
  state_.clear();
  status_.clear();
  muted_ = false;
  ready_ = false;
}

void AssistantClient::Talk() {
  Call("Talk", nullptr);
}

void AssistantClient::StopTalking() {
  Call("Stop", nullptr);
}

void AssistantClient::Ask(const std::string& text) {
  if (!proxy_ || text.empty()) {
    return;
  }
  dbus::MethodCall call(kInterface, "Ask");
  dbus::MessageWriter writer(&call);
  writer.AppendString(text);
  proxy_->CallMethod(&call, dbus::ObjectProxy::TIMEOUT_USE_DEFAULT,
                     base::BindOnce(&DeleteResponse));
}

void AssistantClient::SetMuted(bool muted) {
  if (!proxy_) {
    return;
  }
  if (muted_ != muted) {
    muted_ = muted;
    if (observer_) {
      observer_->OnAssistantMutedChanged(muted_);
    }
  }
  Call("SetMuted", &muted);
}

void AssistantClient::SetLevelStream(bool enabled) {
  Call("SetLevelStream", &enabled);
}

void AssistantClient::Call(const std::string& method, const bool* flag) {
  if (!proxy_) {
    return;
  }
  dbus::MethodCall call(kInterface, method);
  if (flag) {
    dbus::MessageWriter writer(&call);
    writer.AppendBool(*flag);
  }
  proxy_->CallMethod(&call, dbus::ObjectProxy::TIMEOUT_USE_DEFAULT,
                     base::BindOnce(&DeleteResponse));
}

void AssistantClient::RequestProperty(const std::string& property) {
  if (!proxy_) {
    return;
  }
  dbus::MethodCall call(kPropertiesInterface, "Get");
  dbus::MessageWriter writer(&call);
  writer.AppendString(kInterface);
  writer.AppendString(property);
  proxy_->CallMethod(&call, dbus::ObjectProxy::TIMEOUT_USE_DEFAULT,
                     base::BindOnce(&AssistantClient::OnPropertyResponse,
                                    weak_factory_.GetWeakPtr(), property));
}

void AssistantClient::OnPropertyResponse(const std::string& property,
                                         dbus::Response* response) {
  std::unique_ptr<dbus::Response> owned(response);
  if (!response) {
    LOG(INFO) << "org.kibaos.Kiba1 did not answer for " << property
              << "; the assistant daemon is not running.";
    return;
  }

  dbus::MessageReader reader(response);
  if (property == "State") {
    std::string state;
    if (reader.PopVariantOfString(&state) && observer_) {
      state_ = state;
      observer_->OnAssistantStateChanged(state_, status_);
    }
    return;
  }
  if (property == "Status") {
    std::string status;
    if (reader.PopVariantOfString(&status) && observer_) {
      status_ = status;
      observer_->OnAssistantStateChanged(state_, status_);
    }
    return;
  }
  if (property == "Muted") {
    bool muted = false;
    if (reader.PopVariantOfBool(&muted) && observer_) {
      muted_ = muted;
      observer_->OnAssistantMutedChanged(muted_);
    }
    return;
  }
  if (property == "Ready") {
    bool ready = false;
    if (reader.PopVariantOfBool(&ready) && observer_) {
      ready_ = ready;
      observer_->OnAssistantReadyChanged(ready_);
    }
  }
}

void AssistantClient::OnSignalConnected(const std::string& interface_name,
                                        const std::string& signal_name,
                                        bool success) {
  if (!success) {
    LOG(WARNING) << "Could not subscribe to " << interface_name << "."
                 << signal_name << "; the assistant card will not update.";
  }
}

void AssistantClient::OnStateChanged(dbus::Signal* signal) {
  dbus::MessageReader reader(signal);
  std::string state;
  std::string status;
  if (!reader.PopString(&state) || !reader.PopString(&status)) {
    LOG(WARNING) << "Malformed StateChanged from " << kInterface;
    return;
  }
  state_ = state;
  status_ = status;
  if (observer_) {
    observer_->OnAssistantStateChanged(state_, status_);
  }
}

void AssistantClient::OnWakeHeard(dbus::Signal* signal) {
  if (observer_) {
    observer_->OnAssistantWakeHeard();
  }
}

void AssistantClient::OnTranscribed(dbus::Signal* signal) {
  dbus::MessageReader reader(signal);
  std::string text;
  if (!reader.PopString(&text)) {
    LOG(WARNING) << "Malformed Transcribed from " << kInterface;
    return;
  }
  if (observer_) {
    observer_->OnAssistantTranscribed(text);
  }
}

void AssistantClient::OnAnswered(dbus::Signal* signal) {
  dbus::MessageReader reader(signal);
  std::string question;
  std::string answer;
  if (!reader.PopString(&question) || !reader.PopString(&answer)) {
    LOG(WARNING) << "Malformed Answered from " << kInterface;
    return;
  }
  if (observer_) {
    observer_->OnAssistantAnswered(question, answer);
  }
}

void AssistantClient::OnLevel(dbus::Signal* signal) {
  dbus::MessageReader reader(signal);
  double rms = 0.0;
  double low = 0.0;
  double mid = 0.0;
  double high = 0.0;
  if (!reader.PopDouble(&rms) || !reader.PopDouble(&low) ||
      !reader.PopDouble(&mid) || !reader.PopDouble(&high)) {
    return;
  }
  if (observer_) {
    observer_->OnAssistantLevel(rms, low, mid, high);
  }
}

}  // namespace kibaos
