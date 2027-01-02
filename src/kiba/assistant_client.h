#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class SessionBus;

// What the Gummi assistant daemon (kibavoiced) is doing right now. The strings
// match the org.kibaos.Kiba1 State property.
enum class KibaAssistantState : std::uint8_t {
  Unavailable,
  Setup,
  Idle,
  Listening,
  Transcribing,
  Thinking,
  Speaking,
};

struct KibaAssistantSnapshot {
  KibaAssistantState state = KibaAssistantState::Unavailable;
  std::string status;
  bool muted = false;
  bool ready = false;
  // True once the daemon has answered on the session bus.
  bool daemonReachable = false;
};

// True while the assistant is listening, writing down speech, thinking or
// speaking. The pill shows its busy state for these.
bool KibaAssistantIsBusy(KibaAssistantState state) noexcept;

// Text for the state, used when the daemon sends no status line yet.
std::string kibaAssistantStateText(KibaAssistantState state);

// Talks to org.kibaos.Kiba on the session bus. The daemon is bus-activatable
// through org.kibaos.Kiba.service, so the first property read at startup is
// what starts it. This class only speaks D-Bus: it draws nothing.
//
// Callbacks run on the UI thread, inside the session bus dispatch that the
// application already pumps every loop iteration.
class KibaAssistantClient {
public:
  using ChangeCallback = std::function<void(const KibaAssistantSnapshot&)>;
  using AnswerCallback = std::function<void(const std::string& question, const std::string& answer)>;
  using LevelCallback = std::function<void(double rms, double low, double mid, double high)>;

  explicit KibaAssistantClient(SessionBus& bus);
  ~KibaAssistantClient();

  KibaAssistantClient(const KibaAssistantClient&) = delete;
  KibaAssistantClient& operator=(const KibaAssistantClient&) = delete;

  // Subscribes to the daemon's signals and asks for its current state. Safe to
  // call when the daemon is not installed: the pill then shows the assistant
  // as unavailable and calls do nothing.
  void start();
  void stop();

  // Methods of org.kibaos.Kiba1. They do nothing before start() or while the
  // daemon is off the bus.
  void talk();
  void stopTalking();
  void ask(const std::string& text);
  void setMuted(bool muted);
  void setLevelStream(bool enabled);

  const KibaAssistantSnapshot& snapshot() const noexcept;

  void setChangeCallback(ChangeCallback callback);
  void setAnswerCallback(AnswerCallback callback);
  void setLevelCallback(LevelCallback callback);

private:
  class Impl;
  std::unique_ptr<Impl> m_impl;
};
