// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_BUBBLE_H_
#define ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_BUBBLE_H_

#include <memory>

#include "ash/ash_export.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"

namespace views {
class View;
class Widget;
}  // namespace views

namespace ash {

class Shelf;

// The KibaOS quick settings panel: a frameless rounded widget that sits
// directly below the floating dynamic island, horizontally centred on the
// display. It paints its own opaque panel (ControlCenterView) in light or dark
// colors, so no tray bubble arrow or stock bubble chrome is added.
//
// The widget is owned by this object and closed when the control center is
// toggled off or when the session leaves the user desktop.
class ASH_EXPORT ControlCenterBubble {
 public:
  // |anchor_view| supplies the root window the panel belongs to. |shelf| and
  // |on_closed| are kept for the top-bar call site; the panel does not need a
  // tray bubble or a deactivation callback.
  ControlCenterBubble(views::View* anchor_view,
                      Shelf* shelf,
                      base::RepeatingClosure on_closed);
  ControlCenterBubble(const ControlCenterBubble&) = delete;
  ControlCenterBubble& operator=(const ControlCenterBubble&) = delete;
  ~ControlCenterBubble();

  void Show();
  bool IsShown() const { return bubble_widget_ != nullptr; }
  void Close();

 private:
  raw_ptr<views::View> anchor_view_;

  // Null while the panel is closed.
  std::unique_ptr<views::Widget> bubble_widget_;
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_BUBBLE_H_
