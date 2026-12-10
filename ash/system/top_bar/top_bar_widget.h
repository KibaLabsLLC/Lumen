// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_
#define ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_

#include <memory>

#include "ash/ash_export.h"
#include "ash/public/cpp/session/session_observer.h"
#include "base/memory/raw_ptr.h"
#include "ui/views/widget/widget.h"

namespace aura {
class Window;
}  // namespace aura

namespace ash {

class ControlCenterBubble;
class TopBarView;
class UnifiedSystemTray;

// The height of the KibaOS top bar in DIP. It is the shelf's clamshell height
// (`ShelfConfig::shelf_size()`), so the two strips of the desktop share one
// rhythm.
inline constexpr int kTopBarHeight = 48;

// The KibaOS top bar: a glass strip across the top edge of its display, with
// the clock on the start edge and the button that opens the system tray on the
// end edge. That button is the shell's one entry point to the tray, because the
// status area that used to open it left the shelf.
//
// The bar is a widget in the shelf container, so it stacks above the desktop
// and below the bubbles. While it shows it owns the top inset of the work area
// (ash/wm/work_area_insets.h), so windows start below it.
//
// The bar only exists for a user session. The login and lock screens keep their
// own clock and tray on the shelf, so the bar hides there and its work-area
// inset goes back to zero.
class ASH_EXPORT TopBarWidget : public views::Widget, public SessionObserver {
 public:
  explicit TopBarWidget(aura::Window* container);
  TopBarWidget(const TopBarWidget&) = delete;
  TopBarWidget& operator=(const TopBarWidget&) = delete;
  ~TopBarWidget() override;

  // Opens the system tray, or closes it when it is open. When the tray refuses
  // to open, the control center panel stands in for it.
  void ToggleControlCenter();

  // SessionObserver:
  void OnSessionStateChanged(session_manager::SessionState state) override;

  // views::Widget:
  bool OnNativeWidgetActivationChanged(bool active) override;

 private:
  // Shows the bar in a user session, hides it outside one, and keeps the
  // work-area inset equal to what the bar covers.
  void UpdateForSessionState();

  // Adds the bar to the shell focus cycle, or takes it out. The bar takes the
  // place the status area left, so Tab has to reach it while it shows and must
  // not reach it while it hides.
  void SetInFocusCycle(bool in_focus_cycle);

  // The system tray of this display, or null when there is no shelf yet.
  UnifiedSystemTray* SystemTray() const;

  void ShowControlCenter(views::View* anchor);
  void HideControlCenter();

  // The root window the bar lives on. Unused after it is gone.
  raw_ptr<aura::Window> root_window_ = nullptr;
  raw_ptr<TopBarView> view_ = nullptr;

  // Null while the control center is closed.
  std::unique_ptr<ControlCenterBubble> control_center_;

  // True while the shell focus cycle holds this bar. `FocusCycler::AddWidget()`
  // CHECKs against a second add, so the state is tracked here.
  bool in_focus_cycle_ = false;

  // Declared last, so the observation ends before the other members.
  ScopedSessionObserver session_observer_{this};
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_
