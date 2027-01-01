// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/kibaos/kiba_assistant_bridge.h"

#include <utility>

#include "base/no_destructor.h"
#include "base/observer_list.h"

namespace ash::kibaos {
namespace {

bool SameSnapshot(const KibaAssistantSnapshot& a,
                  const KibaAssistantSnapshot& b) {
  return a.state == b.state && a.status == b.status && a.muted == b.muted &&
         a.ready == b.ready && a.question == b.question &&
         a.answer == b.answer;
}

class KibaAssistantBridge {
 public:
  void SetActions(KibaAssistantActions actions) {
    actions_ = std::move(actions);
    Notify();
  }

  void ClearActions() {
    actions_ = KibaAssistantActions();
    Notify();
  }

  bool HasActions() const { return static_cast<bool>(actions_.talk); }

  void SetSnapshot(KibaAssistantSnapshot snapshot) {
    if (SameSnapshot(snapshot_, snapshot)) {
      return;
    }
    snapshot_ = std::move(snapshot);
    Notify();
  }

  const KibaAssistantSnapshot& snapshot() const { return snapshot_; }

  void Talk() {
    if (actions_.talk) {
      actions_.talk.Run();
    }
  }

  void Stop() {
    if (actions_.stop) {
      actions_.stop.Run();
    }
  }

  void Ask(const std::string& text) {
    if (actions_.ask) {
      actions_.ask.Run(text);
    }
  }

  void SetMuted(bool muted) {
    if (actions_.set_muted) {
      actions_.set_muted.Run(muted);
    }
  }

  void AddObserver(KibaAssistantObserver* observer) {
    observers_.AddObserver(observer);
  }

  void RemoveObserver(KibaAssistantObserver* observer) {
    observers_.RemoveObserver(observer);
  }

  void Notify() {
    for (KibaAssistantObserver& observer : observers_) {
      observer.OnKibaAssistantChanged();
    }
  }

 private:
  KibaAssistantSnapshot snapshot_;
  KibaAssistantActions actions_;
  base::ObserverList<KibaAssistantObserver> observers_;
};

KibaAssistantBridge& GetBridge() {
  static base::NoDestructor<KibaAssistantBridge> bridge;
  return *bridge;
}

}  // namespace

KibaAssistantState KibaAssistantStateFromString(const std::string& state) {
  if (state == "setup") {
    return KibaAssistantState::kSetup;
  }
  if (state == "idle") {
    return KibaAssistantState::kIdle;
  }
  if (state == "listening") {
    return KibaAssistantState::kListening;
  }
  if (state == "transcribing") {
    return KibaAssistantState::kTranscribing;
  }
  if (state == "thinking") {
    return KibaAssistantState::kThinking;
  }
  if (state == "speaking") {
    return KibaAssistantState::kSpeaking;
  }
  return KibaAssistantState::kUnavailable;
}

std::u16string KibaAssistantStateText(KibaAssistantState state) {
  switch (state) {
    case KibaAssistantState::kSetup:
      return u"Getting ready";
    case KibaAssistantState::kIdle:
      return u"Ready";
    case KibaAssistantState::kListening:
      return u"Listening";
    case KibaAssistantState::kTranscribing:
      return u"Writing down what you said";
    case KibaAssistantState::kThinking:
      return u"Thinking";
    case KibaAssistantState::kSpeaking:
      return u"Speaking";
    case KibaAssistantState::kUnavailable:
      return u"Not running yet";
  }
  return u"Not running yet";
}

bool KibaAssistantIsBusy(KibaAssistantState state) {
  return state == KibaAssistantState::kListening ||
         state == KibaAssistantState::kTranscribing ||
         state == KibaAssistantState::kThinking ||
         state == KibaAssistantState::kSpeaking;
}

void SetKibaAssistantActions(KibaAssistantActions actions) {
  GetBridge().SetActions(std::move(actions));
}

void ClearKibaAssistantActions() {
  GetBridge().ClearActions();
}

bool KibaAssistantHasActions() {
  return GetBridge().HasActions();
}

void PublishKibaAssistantSnapshot(KibaAssistantSnapshot snapshot) {
  GetBridge().SetSnapshot(std::move(snapshot));
}

KibaAssistantSnapshot GetKibaAssistantSnapshot() {
  return GetBridge().snapshot();
}

void KibaAssistantTalk() {
  GetBridge().Talk();
}

void KibaAssistantStop() {
  GetBridge().Stop();
}

void KibaAssistantAsk(const std::string& text) {
  GetBridge().Ask(text);
}

void KibaAssistantSetMuted(bool muted) {
  GetBridge().SetMuted(muted);
}

void KibaAssistantToggleMute() {
  GetBridge().SetMuted(!GetBridge().snapshot().muted);
}

void KibaAssistantToggleTalk() {
  KibaAssistantBridge& bridge = GetBridge();
  if (KibaAssistantIsBusy(bridge.snapshot().state)) {
    bridge.Stop();
  } else {
    bridge.Talk();
  }
}

void AddKibaAssistantObserver(KibaAssistantObserver* observer) {
  GetBridge().AddObserver(observer);
}

void RemoveKibaAssistantObserver(KibaAssistantObserver* observer) {
  GetBridge().RemoveObserver(observer);
}

}  // namespace ash::kibaos
