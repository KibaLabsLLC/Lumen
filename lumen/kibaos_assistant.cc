// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_assistant.h"

#include <memory>
#include <utility>

#include "ash/system/kibaos/assistant_card.h"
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
  return true;
}

void KibaAssistant::OnAssistantStateChanged(const std::string& state,
                                            const std::string& status) {
  state_ = state;
  status_ = status;
  if (!card_) {
    return;
  }

  card_->SetState(state, status);

  // The assistant is done once it is idle; the states before that are progress
  // the card is already showing.
  if (state == "idle") {
    HideCardSoon(kIdleLinger);
  } else {
    hide_timer_.Stop();
  }
}

void KibaAssistant::OnAssistantWakeHeard() {
  if (!card_) {
    return;
  }
  hide_timer_.Stop();
  card_->Show(state_, status_);
  client_.SetLevelStream(true);
}

void KibaAssistant::OnAssistantTranscribed(const std::string& text) {
  if (card_) {
    card_->SetCaption(text);
  }
}

void KibaAssistant::OnAssistantAnswered(const std::string& question,
                                        const std::string& answer) {
  if (card_) {
    card_->SetCaption(answer);
  }
}

void KibaAssistant::OnAssistantLevel(double rms,
                                     double low,
                                     double mid,
                                     double high) {
  if (card_) {
    card_->SetLevel(rms);
  }
}

void KibaAssistant::OnMascotClicked() {
  // While the assistant is speaking a click stops it; otherwise a click is how
  // you start talking without the wake phrase.
  if (state_ == "speaking") {
    client_.StopTalking();
  } else {
    client_.Talk();
  }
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
  // The daemon streams Level at about 30 Hz; only ask for it while the card is
  // on screen.
  client_.SetLevelStream(false);
}

}  // namespace kibaos
