// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_KIBAOS_ASSISTANT_H_
#define LUMEN_KIBAOS_ASSISTANT_H_

#include <memory>
#include <string>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "lumen/kibaos_assistant_client.h"
#include "ui/gfx/native_ui_types.h"

namespace ash {
namespace kibaos {
class AssistantCard;
}  // namespace kibaos
}  // namespace ash

namespace kibaos {

// Wires the Gummi assistant card to org.kibaos.Kiba1: it owns the D-Bus client
// and the card, opens the card when the assistant hears its wake phrase, closes
// it once the assistant is idle again, and turns the level stream on only while
// the card is up (the daemon streams it at about 30 Hz otherwise).
class KibaAssistant : public AssistantClient::Observer {
 public:
  KibaAssistant();
  ~KibaAssistant() override;

  KibaAssistant(const KibaAssistant&) = delete;
  KibaAssistant& operator=(const KibaAssistant&) = delete;

  // Creates the card under |parent| and starts talking to the assistant
  // daemon. Returns false when there is no session bus to talk to, so the shell
  // can carry on without the card.
  bool Start(gfx::NativeView parent);

 private:
  // AssistantClient::Observer:
  void OnAssistantStateChanged(const std::string& state,
                               const std::string& status) override;
  void OnAssistantWakeHeard() override;
  void OnAssistantTranscribed(const std::string& text) override;
  void OnAssistantAnswered(const std::string& question,
                           const std::string& answer) override;
  void OnAssistantLevel(double rms,
                        double low,
                        double mid,
                        double high) override;
  void OnAssistantMutedChanged(bool muted) override;
  void OnAssistantReadyChanged(bool ready) override;

  // Commands installed in ash::kibaos bridge for the shell surfaces.
  void Talk();
  void Stop();
  void Ask(const std::string& text);
  void SetMuted(bool muted);

  void OnMascotClicked();
  void HideCardSoon(base::TimeDelta delay);
  void HideCard();
  void ShowCardForActivity();
  void PublishSnapshot();

  AssistantClient client_;
  std::unique_ptr<ash::kibaos::AssistantCard> card_;
  std::string state_;
  std::string status_;
  bool muted_ = false;
  bool ready_ = false;
  std::string question_;
  std::string answer_;
  bool bridge_installed_ = false;
  base::OneShotTimer hide_timer_;
  base::WeakPtrFactory<KibaAssistant> weak_factory_{this};
};

}  // namespace kibaos

#endif  // LUMEN_KIBAOS_ASSISTANT_H_
