// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_KIBAOS_KIBA_ASSISTANT_BRIDGE_H_
#define ASH_SYSTEM_KIBAOS_KIBA_ASSISTANT_BRIDGE_H_

#include <string>

#include "ash/ash_export.h"
#include "base/functional/callback.h"
#include "base/observer_list.h"

namespace ash::kibaos {

// The state of the Gummi assistant daemon as the shell shows it. It mirrors
// the State property of org.kibaos.Kiba1.
enum class KibaAssistantState {
  kUnavailable,
  kSetup,
  kIdle,
  kListening,
  kTranscribing,
  kThinking,
  kSpeaking,
};

ASH_EXPORT KibaAssistantState KibaAssistantStateFromString(
    const std::string& state);
ASH_EXPORT std::u16string KibaAssistantStateText(KibaAssistantState state);
ASH_EXPORT bool KibaAssistantIsBusy(KibaAssistantState state);

// What every shell surface shows about Kiba AI. The D-Bus owner in Lumen
// publishes it through PublishKibaAssistantSnapshot().
struct KibaAssistantSnapshot {
  KibaAssistantState state = KibaAssistantState::kUnavailable;
  std::string status;
  bool muted = false;
  bool ready = false;
  std::string question;
  std::string answer;
};

// The commands shell surfaces can send to Kiba AI. The D-Bus owner in Lumen
// installs them after the session bus client starts.
struct KibaAssistantActions {
  base::RepeatingClosure talk;
  base::RepeatingClosure stop;
  base::RepeatingCallback<void(const std::string&)> ask;
  base::RepeatingCallback<void(bool)> set_muted;
};

// Observes changes to the Kiba AI state, mute and readiness. Observers run on
// the UI thread. Add and remove an observer on the same thread.
class ASH_EXPORT KibaAssistantObserver {
 public:
  virtual void OnKibaAssistantChanged() = 0;

 protected:
  virtual ~KibaAssistantObserver() = default;
};

// Installed and cleared by the D-Bus owner (lumen/kibaos_assistant.cc).
ASH_EXPORT void SetKibaAssistantActions(KibaAssistantActions actions);
ASH_EXPORT void ClearKibaAssistantActions();
ASH_EXPORT bool KibaAssistantHasActions();

// Published by the D-Bus owner. Notifies observers when something changed.
ASH_EXPORT void PublishKibaAssistantSnapshot(
    KibaAssistantSnapshot snapshot);

// Queries and commands used by the top bar, dock, desktop menu, launcher
// search and Settings. Commands do nothing when no actions are installed.
ASH_EXPORT KibaAssistantSnapshot GetKibaAssistantSnapshot();
ASH_EXPORT void KibaAssistantTalk();
ASH_EXPORT void KibaAssistantStop();
ASH_EXPORT void KibaAssistantAsk(const std::string& text);
ASH_EXPORT void KibaAssistantSetMuted(bool muted);
ASH_EXPORT void KibaAssistantToggleMute();
// Stops the assistant while it is busy, otherwise starts listening.
ASH_EXPORT void KibaAssistantToggleTalk();

ASH_EXPORT void AddKibaAssistantObserver(KibaAssistantObserver* observer);
ASH_EXPORT void RemoveKibaAssistantObserver(KibaAssistantObserver* observer);

}  // namespace ash::kibaos

#endif  // ASH_SYSTEM_KIBAOS_KIBA_ASSISTANT_BRIDGE_H_
