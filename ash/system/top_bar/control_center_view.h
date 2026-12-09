// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_
#define ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_

#include <memory>

#include "ash/ash_export.h"
#include "ash/system/audio/unified_volume_slider_controller.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/views/view.h"

namespace ash {

class Shelf;
class UnifiedBrightnessSliderController;
class UnifiedSystemTrayModel;

// The control center panel: the Liquid Shell surface that the top bar opens.
//
// Phase 4 gives it the two controls a control center needs first, the volume
// and the brightness sliders. Both are the existing Quick Settings views, so
// their values, their announcements and - behind kLiquidShell - the LiquidSlider
// from ash/style/liquid_slider.h all arrive unchanged. The tiles, the media
// controls and the detailed views come with the later phases.
class ASH_EXPORT ControlCenterView
    : public views::View,
      public UnifiedVolumeSliderController::Delegate {
  METADATA_HEADER(ControlCenterView, views::View)

 public:
  // |on_close| closes the bubble this view is shown in.
  ControlCenterView(Shelf* shelf, base::RepeatingClosure on_close);
  ControlCenterView(const ControlCenterView&) = delete;
  ControlCenterView& operator=(const ControlCenterView&) = delete;
  ~ControlCenterView() override;

  // UnifiedVolumeSliderController::Delegate:
  void OnAudioSettingsButtonClicked() override;

 private:
  base::RepeatingClosure on_close_;

  scoped_refptr<UnifiedSystemTrayModel> model_;
  std::unique_ptr<UnifiedVolumeSliderController> volume_controller_;
  std::unique_ptr<UnifiedBrightnessSliderController> brightness_controller_;
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_
