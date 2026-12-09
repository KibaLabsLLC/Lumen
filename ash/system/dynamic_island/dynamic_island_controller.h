// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_CONTROLLER_H_
#define ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_CONTROLLER_H_

#include <memory>

#include "ash/system/dynamic_island/dynamic_island_model.h"
#include "base/memory/raw_ptr.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"

namespace aura {
class Window;
}  // namespace aura

namespace ash {

class DynamicIslandWidget;

// Owns the dynamic island and feeds it.
//
// The first feed is the output volume: a volume change opens the island for a
// moment and shows the new level, which is the one system change a user makes
// often and cannot see anywhere else on the Liquid Shell desktop. Other sources
// (media, timers, downloads) only need to call model()->ShowActivity().
class DynamicIslandController : public CrasAudioHandler::AudioObserver {
 public:
  explicit DynamicIslandController(aura::Window* container);
  DynamicIslandController(const DynamicIslandController&) = delete;
  DynamicIslandController& operator=(const DynamicIslandController&) = delete;
  ~DynamicIslandController() override;

  // The event feed. Valid for the life of the controller.
  DynamicIslandModel* model() { return &model_; }

  // CrasAudioHandler::AudioObserver:
  void OnOutputNodeVolumeChanged(uint64_t node_id, int volume) override;

 private:
  raw_ptr<CrasAudioHandler> audio_handler_ = nullptr;

  // Declared before the widget, so the widget goes first and stops observing
  // the model before the model is destroyed.
  DynamicIslandModel model_;
  std::unique_ptr<DynamicIslandWidget> widget_;
};

}  // namespace ash

#endif  // ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_CONTROLLER_H_
