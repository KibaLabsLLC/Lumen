// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_assistant.h"

#include <memory>
#include <string>
#include <utility>

#include "ash/system/kibaos/assistant_card.h"
#include "ash/system/kibaos/kiba_assistant_bridge.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"

namespace kibaos {
namespace {

// How long the card lingers after the assistant stops being busy. Long enough
// to read the answer, short enough to stay out of the way.
constexpr base::TimeDelta kIdleLinger = base::Seconds(6);

}  // namespace

KibaAssistant::KibaAssistant() = default;

KibaAssistant::~KibaAssistant() {
  hide_timer_.Stop();
  if (bridge_installed_) {
    ash::kibaos::ClearKibaAssistantActions();
    ash::kibaos::KibaAssistantSnapshot snapshot;
    snapshot.state = ash::kibaos::KibaAssistantState::kUnavailable;
    ash::kibaos::PublishKibaAssistantSnapshot(std::move(snapshot));
    bridge_installed_ = false;
  }
  client_.Shutdown();
  card_.reset();
}

bool KibaAssistant::Start(gfx::NativeView parent) {
  card_ = std::make_unique<ash::kibaos::AssistantCard>();
  card_->Init(parent, base::BindRepeating(&KibaAssistant::OnMascotClicked,
                                          weak_factory_.GetWeakPtr()));

  if (!client_.Start(this)) {
    // No session bus: leave the shell without a card rather than without a
    // desktop.
    card_.reset();
    return false;
  }

  // Every shell surface (top bar, dock, desktop menu, launcher search and
  // Settings) talks to Kiba AI through this bridge.
  ash::kibaos::KibaAssistantActions actions;
  actions.talk = base::BindRepeating(&KibaAssistant::Talk,
                                     weak_factory_.GetWeakPtr());
  actions.stop = base::BindRepeating(&KibaAssistant::Stop,
                                     weak_factory_.GetWeakPtr());
  actions.ask = base::BindRepeating(&KibaAssistant::Ask,
                                    weak_factory_.GetWeakPtr());
  actions.set_muted = base::BindRepeating(&KibaAssistant::SetMuted,
                                          weak_factory_.GetWeakPtr());
  bridge_installed_ = true;
  ash::kibaos::SetKibaAssistantActions(std::move(actions));
  PublishSnapshot();
  return true;
}

void KibaAssistant::OnAssistantStateChanged(const std::string& state,
                                            const std::string& status) {
  state_ = state;
  status_ = status;
  PublishSnapshot();
  if (!card_) {
    return;
  }

  // Keep a recent answer on screen while the card lingers after the assistant
  // goes idle, instead of replacing it with the generic idle text.
  if (!(state == "idle" && !answer_.empty())) {
    card_->SetState(state, status);
  }

  // The assistant is done once it is idle; the states before that are progress
  // the card is already showing.
  if (state == "idle") {
    HideCardSoon(kIdleLinger);
  } else {
    hide_timer_.Stop();
    if (state == "listening" || state == "transcribing" ||
        state == "thinking" || state == "speaking") {
      if (!card_->IsVisible()) {
        ShowCardForActivity();
      }
    }
  }
}

void KibaAssistant::OnAssistantWakeHeard() {
  if (!card_) {
    return;
  }
  question_.clear();
  answer_.clear();
  card_->SetQuestion(std::string());
  PublishSnapshot();
  ShowCardForActivity();
}

void KibaAssistant::OnAssistantTranscribed(const std::string& text) {
  if (card_) {
    card_->SetCaption(text);
  }
}

void KibaAssistant::OnAssistantAnswered(const std::string& question,
                                        const std::string& answer) {
  question_ = question;
  answer_ = answer;
  if (card_) {
    card_->SetQuestion(question);
    card_->SetCaption(answer);
  }
  PublishSnapshot();
}

void KibaAssistant::OnAssistantLevel(double rms,
                                     double low,
                                     double mid,
                                     double high) {
  if (card_) {
    card_->SetLevel(rms);
  }
}

void KibaAssistant::OnAssistantMutedChanged(bool muted) {
  muted_ = muted;
  PublishSnapshot();
}

void KibaAssistant::OnAssistantReadyChanged(bool ready) {
  ready_ = ready;
  PublishSnapshot();
}

void KibaAssistant::Talk() {
  question_.clear();
  answer_.clear();
  if (card_) {
    card_->SetQuestion(std::string());
  }
  // Show the listening state at once; the daemon confirms it with a
  // StateChanged signal. When it is not running yet, let that signal report
  // the setup or unavailable state instead of pretending to listen.
  if (state_ != "unavailable" && state_ != "setup") {
    state_ = "listening";
    status_.clear();
    PublishSnapshot();
    ShowCardForActivity();
  }
  client_.Talk();
}

void KibaAssistant::Stop() {
  client_.StopTalking();
}

void KibaAssistant::Ask(const std::string& text) {
  if (text.empty()) {
    return;
  }
  question_ = text;
  answer_.clear();
  state_ = "thinking";
  status_.clear();
  PublishSnapshot();
  if (card_) {
    hide_timer_.Stop();
    card_->SetQuestion(question_);
    card_->Show(state_, status_);
    client_.SetLevelStream(true);
  }
  client_.Ask(text);
}

void KibaAssistant::SetMuted(bool muted) {
  client_.SetMuted(muted);
}

void KibaAssistant::OnMascotClicked() {
  // A click stops the assistant while it is busy; otherwise it starts
  // listening without the wake phrase.
  if (ash::kibaos::KibaAssistantIsBusy(
          ash::kibaos::KibaAssistantStateFromString(state_))) {
    Stop();
  } else {
    Talk();
  }
}

void KibaAssistant::ShowCardForActivity() {
  if (!card_) {
    return;
  }
  hide_timer_.Stop();
  card_->Show(state_.empty() ? "listening" : state_, status_);
  // The daemon streams Level at about 30 Hz; only ask for it while the card is
  // on screen.
  client_.SetLevelStream(true);
}

void KibaAssistant::PublishSnapshot() {
  if (!bridge_installed_) {
    return;
  }
  ash::kibaos::KibaAssistantSnapshot snapshot;
  snapshot.state = ash::kibaos::KibaAssistantStateFromString(state_);
  snapshot.status = status_;
  snapshot.muted = muted_;
  snapshot.ready = ready_;
  snapshot.question = question_;
  snapshot.answer = answer_;
  ash::kibaos::PublishKibaAssistantSnapshot(std::move(snapshot));
}

void KibaAssistant::HideCardSoon(base::TimeDelta delay) {
  hide_timer_.Start(FROM_HERE, delay,
                    base::BindOnce(&KibaAssistant::HideCard,
                                   weak_factory_.GetWeakPtr()));
}

void KibaAssistant::HideCard() {
  if (!card_) {
    return;
  }
  card_->Hide();
  question_.clear();
  answer_.clear();
  PublishSnapshot();
  client_.SetLevelStream(false);
}

}  // namespace kibaos
