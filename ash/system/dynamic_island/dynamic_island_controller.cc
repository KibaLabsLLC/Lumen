// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/dynamic_island/dynamic_island_controller.h"

#include <memory>
#include <utility>

#include "ash/strings/grit/ash_strings.h"
#include "ash/system/dynamic_island/dynamic_island_widget.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "ui/aura/window.h"
#include "ui/base/l10n/l10n_util.h"

namespace ash {

namespace {

// A volume change is short-lived: long enough to read the level, short enough
// that the island does not sit over the bar. A drag restarts the timer, so a
// slow drag reads as one activity.
constexpr base::TimeDelta kVolumeActivityDuration = base::Seconds(2);

}  // namespace

DynamicIslandController::DynamicIslandController(aura::Window* container) {
  DCHECK(container);
  widget_ = std::make_unique<DynamicIslandWidget>(container, &model_);

  // No audio handler in a headless or test shell: the island still works, it
  // just has no feed until something calls model()->ShowActivity().
  if (CrasAudioHandler* handler = CrasAudioHandler::Get()) {
    audio_handler_ = handler;
    handler->AddAudioObserver(this);
  }
}

DynamicIslandController::~DynamicIslandController() {
  if (audio_handler_) {
    audio_handler_->RemoveAudioObserver(this);
    audio_handler_ = nullptr;
  }
  // The widget observes the model, so it must go first.
  widget_.reset();
}

void DynamicIslandController::OnOutputNodeVolumeChanged(uint64_t node_id,
                                                        int volume) {
  // Only the node the user is listening to is worth an island activity; the
  // other output nodes change without a user action.
  if (!audio_handler_ ||
      node_id != audio_handler_->GetPrimaryActiveOutputNode()) {
    return;
  }

  DynamicIslandActivity activity;
  activity.text = l10n_util::GetStringFUTF16(IDS_ASH_LIQUID_ISLAND_VOLUME,
                                             base::NumberToString16(volume));
  activity.duration = kVolumeActivityDuration;
  model_.ShowActivity(std::move(activity));
}

}  // namespace ash
