#include "kiba/assistant_client.h"

#include "core/log.h"
#include "dbus/session_bus.h"

#include <chrono>
#include <map>
#include <optional>
#include <sdbus-c++/sdbus-c++.h>
#include <utility>

namespace {
  constexpr Logger kLog("kiba");

  // The name, path and interface the KibaAI daemon publishes on the session
  // bus. The daemon is bus-activatable through org.kibaos.Kiba.service.
  const sdbus::ServiceName kServiceName{"org.kibaos.Kiba"};
  const sdbus::ObjectPath kObjectPath{"/org/kibaos/Kiba"};
  constexpr auto kInterface = "org.kibaos.Kiba1";

  using VariantMap = std::map<std::string, sdbus::Variant>;

  KibaAssistantState stateFromString(const std::string& state) {
    if (state == "setup") {
      return KibaAssistantState::Setup;
    }
    if (state == "idle") {
      return KibaAssistantState::Idle;
    }
    if (state == "listening") {
      return KibaAssistantState::Listening;
    }
    if (state == "transcribing") {
      return KibaAssistantState::Transcribing;
    }
    if (state == "thinking") {
      return KibaAssistantState::Thinking;
    }
    if (state == "speaking") {
      return KibaAssistantState::Speaking;
    }
    return KibaAssistantState::Unavailable;
  }

  bool sameSnapshot(const KibaAssistantSnapshot& a, const KibaAssistantSnapshot& b) {
    return a.state == b.state && a.status == b.status && a.muted == b.muted && a.ready == b.ready
        && a.daemonReachable == b.daemonReachable;
  }
} // namespace

bool KibaAssistantIsBusy(KibaAssistantState state) noexcept {
  return state == KibaAssistantState::Listening || state == KibaAssistantState::Transcribing
      || state == KibaAssistantState::Thinking || state == KibaAssistantState::Speaking;
}

std::string kibaAssistantStateText(KibaAssistantState state) {
  switch (state) {
  case KibaAssistantState::Setup:
    return "Getting ready";
  case KibaAssistantState::Idle:
    return "Ready";
  case KibaAssistantState::Listening:
    return "Listening";
  case KibaAssistantState::Transcribing:
    return "Writing down what you said";
  case KibaAssistantState::Thinking:
    return "Thinking";
  case KibaAssistantState::Speaking:
    return "Speaking";
  case KibaAssistantState::Unavailable:
    return "Not running yet";
  }
  return "Not running yet";
}

class KibaAssistantClient::Impl {
public:
  explicit Impl(SessionBus& bus) : m_bus(bus), m_life(std::make_shared<int>(0)) {}

  ~Impl() { stop(); }

  void start() {
    if (m_proxy != nullptr) {
      return;
    }
    try {
      m_proxy = sdbus::createProxy(m_bus.connection(), kServiceName, kObjectPath);
    } catch (const sdbus::Error& e) {
      kLog.warn("KibaAI assistant unavailable: {}", e.what());
      m_proxy = nullptr;
      return;
    }

    // Signals of org.kibaos.Kiba1.
    m_proxy->uponSignal("StateChanged")
        .onInterface(kInterface)
        .call([this](const std::string& state, const std::string& status) {
          m_snapshot.state = stateFromString(state);
          m_snapshot.status = status;
          m_snapshot.daemonReachable = true;
          notify();
        });
    m_proxy->uponSignal("Transcribed")
        .onInterface(kInterface)
        .call([this](const std::string& text) {
          m_snapshot.status = text;
          notify();
        });
    m_proxy->uponSignal("Answered")
        .onInterface(kInterface)
        .call([this](const std::string& question, const std::string& answer) {
          if (m_answerCallback) {
            m_answerCallback(question, answer);
          }
        });
    m_proxy->uponSignal("Level")
        .onInterface(kInterface)
        .call([this](double rms, double low, double mid, double high) {
          if (m_levelCallback) {
            m_levelCallback(rms, low, mid, high);
          }
        });
    m_proxy->uponSignal("MutedChanged")
        .onInterface(kInterface)
        .call([this](bool muted) {
          m_snapshot.muted = muted;
          notify();
        });
    m_proxy->uponSignal("ReadyChanged")
        .onInterface(kInterface)
        .call([this](bool ready) {
          m_snapshot.ready = ready;
          notify();
        });

    // Watch the daemon's bus name so the pill follows it when it appears or
    // goes away. NameOwnerChanged has an empty new owner when it leaves.
    try {
      m_nameProxy = sdbus::createProxy(
          m_bus.connection(), sdbus::ServiceName{"org.freedesktop.DBus"}, sdbus::ObjectPath{"/org/freedesktop/DBus"}
      );
      m_nameProxy->uponSignal("NameOwnerChanged")
          .onInterface("org.freedesktop.DBus")
          .call([this](const std::string& name, const std::string& /*oldOwner*/, const std::string& newOwner) {
            if (name != "org.kibaos.Kiba") {
              return;
            }
            if (newOwner.empty()) {
              m_snapshot.daemonReachable = false;
              m_snapshot.state = KibaAssistantState::Unavailable;
              m_snapshot.status.clear();
              m_snapshot.ready = false;
              notify();
            } else {
              requestProperties();
            }
          });
    } catch (const sdbus::Error& e) {
      kLog.debug("KibaAI name watch unavailable: {}", e.what());
      m_nameProxy = nullptr;
    }

    requestProperties();
  }

  void stop() {
    m_proxy.reset();
    m_nameProxy.reset();
  }

  void talk() { call("Talk"); }
  void stopTalking() { call("Stop"); }

  void ask(const std::string& text) {
    if (text.empty() || m_proxy == nullptr) {
      return;
    }
    try {
      auto lifetime = std::weak_ptr<int>(m_life);
      m_proxy->callMethodAsync("Ask")
          .onInterface(kInterface)
          .withTimeout(std::chrono::seconds(2))
          .withArguments(text)
          .uponReplyInvoke([lifetime](std::optional<sdbus::Error> error) {
            if (error.has_value()) {
              kLog.debug("KibaAI Ask failed: {}", error->what());
            }
          });
    } catch (const sdbus::Error& e) {
      kLog.debug("KibaAI Ask failed: {}", e.what());
    }
  }

  void setMuted(bool muted) {
    if (m_snapshot.muted != muted) {
      m_snapshot.muted = muted;
      notify();
    }
    if (m_proxy == nullptr) {
      return;
    }
    try {
      auto lifetime = std::weak_ptr<int>(m_life);
      m_proxy->callMethodAsync("SetMuted")
          .onInterface(kInterface)
          .withTimeout(std::chrono::seconds(2))
          .withArguments(muted)
          .uponReplyInvoke([lifetime](std::optional<sdbus::Error> error) {
            if (error.has_value()) {
              kLog.debug("KibaAI SetMuted failed: {}", error->what());
            }
          });
    } catch (const sdbus::Error& e) {
      kLog.debug("KibaAI SetMuted failed: {}", e.what());
    }
  }

  void setLevelStream(bool enabled) {
    if (m_proxy == nullptr) {
      return;
    }
    try {
      auto lifetime = std::weak_ptr<int>(m_life);
      m_proxy->callMethodAsync("SetLevelStream")
          .onInterface(kInterface)
          .withTimeout(std::chrono::seconds(2))
          .withArguments(enabled)
          .uponReplyInvoke([lifetime](std::optional<sdbus::Error> error) {
            if (error.has_value()) {
              kLog.debug("KibaAI SetLevelStream failed: {}", error->what());
            }
          });
    } catch (const sdbus::Error& e) {
      kLog.debug("KibaAI SetLevelStream failed: {}", e.what());
    }
  }

  const KibaAssistantSnapshot& snapshot() const noexcept { return m_snapshot; }
  void setChangeCallback(ChangeCallback callback) { m_changeCallback = std::move(callback); }
  void setAnswerCallback(AnswerCallback callback) { m_answerCallback = std::move(callback); }
  void setLevelCallback(LevelCallback callback) { m_levelCallback = std::move(callback); }

private:
  void notify() {
    if (m_changeCallback) {
      m_changeCallback(m_snapshot);
    }
  }

  void call(const char* method) {
    if (m_proxy == nullptr) {
      return;
    }
    try {
      auto lifetime = std::weak_ptr<int>(m_life);
      m_proxy->callMethodAsync(method)
          .onInterface(kInterface)
          .withTimeout(std::chrono::seconds(2))
          .uponReplyInvoke([lifetime, method](std::optional<sdbus::Error> error) {
            if (error.has_value()) {
              kLog.debug("KibaAI call {} failed: {}", method, error->what());
            }
          });
    } catch (const sdbus::Error& e) {
      kLog.debug("KibaAI call {} failed: {}", method, e.what());
    }
  }

  void requestProperties() {
    if (m_proxy == nullptr) {
      return;
    }
    try {
      auto lifetime = std::weak_ptr<int>(m_life);
      m_proxy->callMethodAsync("GetAll")
          .onInterface("org.freedesktop.DBus.Properties")
          .withTimeout(std::chrono::seconds(2))
          .withArguments(std::string{kInterface})
          .uponReplyInvoke([this, lifetime](std::optional<sdbus::Error> error, const VariantMap& properties) {
            if (lifetime.expired()) {
              return;
            }
            if (error.has_value()) {
              // The daemon is not installed or not running yet. That is a
              // normal state, not an error the user must act on.
              m_snapshot.daemonReachable = false;
              m_snapshot.state = KibaAssistantState::Unavailable;
              m_snapshot.status.clear();
              notify();
              return;
            }
            KibaAssistantSnapshot next = m_snapshot;
            next.daemonReachable = true;
            if (const auto it = properties.find("State"); it != properties.end()) {
              try {
                next.state = stateFromString(it->second.get<std::string>());
              } catch (const sdbus::Error&) {
              }
            }
            if (const auto it = properties.find("Status"); it != properties.end()) {
              try {
                next.status = it->second.get<std::string>();
              } catch (const sdbus::Error&) {
              }
            }
            if (const auto it = properties.find("Muted"); it != properties.end()) {
              try {
                next.muted = it->second.get<bool>();
              } catch (const sdbus::Error&) {
              }
            }
            if (const auto it = properties.find("Ready"); it != properties.end()) {
              try {
                next.ready = it->second.get<bool>();
              } catch (const sdbus::Error&) {
              }
            }
            if (sameSnapshot(m_snapshot, next)) {
              return;
            }
            m_snapshot = std::move(next);
            notify();
          });
    } catch (const sdbus::Error& e) {
      kLog.debug("KibaAI property read failed: {}", e.what());
    }
  }

  SessionBus& m_bus;
  std::shared_ptr<int> m_life;
  std::unique_ptr<sdbus::IProxy> m_proxy;
  std::unique_ptr<sdbus::IProxy> m_nameProxy;
  KibaAssistantSnapshot m_snapshot;
  ChangeCallback m_changeCallback;
  AnswerCallback m_answerCallback;
  LevelCallback m_levelCallback;
};

KibaAssistantClient::KibaAssistantClient(SessionBus& bus) : m_impl(std::make_unique<Impl>(bus)) {}

KibaAssistantClient::~KibaAssistantClient() = default;

void KibaAssistantClient::start() { m_impl->start(); }
void KibaAssistantClient::stop() { m_impl->stop(); }
void KibaAssistantClient::talk() { m_impl->talk(); }
void KibaAssistantClient::stopTalking() { m_impl->stopTalking(); }
void KibaAssistantClient::ask(const std::string& text) { m_impl->ask(text); }
void KibaAssistantClient::setMuted(bool muted) { m_impl->setMuted(muted); }
void KibaAssistantClient::setLevelStream(bool enabled) { m_impl->setLevelStream(enabled); }

const KibaAssistantSnapshot& KibaAssistantClient::snapshot() const noexcept { return m_impl->snapshot(); }

void KibaAssistantClient::setChangeCallback(ChangeCallback callback) { m_impl->setChangeCallback(std::move(callback)); }
void KibaAssistantClient::setAnswerCallback(AnswerCallback callback) { m_impl->setAnswerCallback(std::move(callback)); }
void KibaAssistantClient::setLevelCallback(LevelCallback callback) { m_impl->setLevelCallback(std::move(callback)); }
