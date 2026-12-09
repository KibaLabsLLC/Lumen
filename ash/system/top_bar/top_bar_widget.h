// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_
#define ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_

#include <memory>

#include "ash/ash_export.h"
#include "base/memory/raw_ptr.h"
#include "base/timer/timer.h"
#include "ui/views/widget/widget.h"

namespace aura {
class Window;
}  // namespace aura

namespace ash {

class ControlCenterBubble;

// The height of the KibaOS top bar in DIP. It is the shelf's clamshell height
// (`ShelfConfig::shelf_size()`), so the two strips of the desktop share one
// rhythm.
inline constexpr int kTopBarHeight = 48;

// The KibaOS top bar: a glass strip across the top edge of the primary display,
// with the clock on the left and the control center button on the right.
//
// The bar is a widget in the shelf container, so it stacks above the desktop
// and below the bubbles. While it exists it owns the top inset of the work area
// (ash/wm/work_area_insets.h), so windows start below it.
class ASH_EXPORT TopBarWidget : public views::Widget {
 public:
  explicit TopBarWidget(aura::Window* container);
  TopBarWidget(const TopBarWidget&) = delete;
  TopBarWidget& operator=(const TopBarWidget&) = delete;
  ~TopBarWidget() override;

  // Opens the control center, or closes it when it is open.
  void ToggleControlCenter();

 private:
  class TopBarView;

  void ShowControlCenter(views::View* anchor);
  void HideControlCenter();

  // The root window the bar lives on. Unused after it is gone.
  raw_ptr<aura::Window> root_window_ = nullptr;
  raw_ptr<TopBarView> view_ = nullptr;

  // Null while the control center is closed.
  std::unique_ptr<ControlCenterBubble> control_center_;
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_
