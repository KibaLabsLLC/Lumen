// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_
#define ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_

#include <string>

#include "ash/ash_export.h"
#include "base/timer/timer.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/view.h"

namespace gfx {
class Canvas;
}  // namespace gfx

namespace ui {
class MouseEvent;
}  // namespace ui

namespace ash {

// The KibaOS control center panel contents:
//   - five rounded quick-setting tiles (Wi-Fi, Bluetooth, Do Not Disturb,
//     Dark Mode, Settings),
//   - brightness and volume sliders,
//   - a media row with artwork, title and transport buttons,
//   - a footer with battery, network and date/time.
// The panel is drawn in one custom-painted view so the geometry, blue glass
// and white line icons stay exactly on the mockup grid.
class ASH_EXPORT ControlCenterView : public views::View {
 public:
  ControlCenterView();
  ControlCenterView(const ControlCenterView&) = delete;
  ControlCenterView& operator=(const ControlCenterView&) = delete;
  ~ControlCenterView() override;

  // views::View:
  gfx::Size CalculatePreferredSize(
      const views::SizeBounds& available_size) const override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override;
  void OnMouseReleased(const ui::MouseEvent& event) override;

 private:
  enum class DragTarget { kNone, kBrightness, kVolume };

  void OnMinuteTimer();
  void UpdateFooterClock();

  // Sets one slider from a local x coordinate and notifies the platform.
  void SetSliderFromX(DragTarget target, int x, bool notify_platform);
  void ApplyBrightness();
  void ApplyVolume();
  void ToggleTile(int index);

  bool wifi_on_ = true;
  bool bluetooth_on_ = false;
  bool dnd_on_ = false;
  bool dark_mode_on_ = false;
  bool playing_ = false;

  double brightness_ = 0.70;
  double volume_ = 0.80;

  DragTarget dragging_ = DragTarget::kNone;
  std::u16string footer_clock_;
  base::RepeatingTimer minute_timer_;
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_
