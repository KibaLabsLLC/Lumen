// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_
#define ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_

#include <memory>

#include "ash/ash_export.h"
#include "ash/public/cpp/session/session_observer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "ui/views/widget/widget.h"

namespace aura {
class Window;
}  // namespace aura

namespace ash {

class ControlCenterBubble;
class TopBarView;

// The height of the strip the KibaOS dynamic island occupies at the top of the
// desktop. The island itself is 32 DIP tall and sits 6 DIP below the edge; the
// constant remains the shelf rhythm other shell code expects.
inline constexpr int kTopBarHeight = 48;

// The KibaOS top bar is a floating dynamic island: a small frameless pill
// centred at the top of each display, holding the status dot, the clock, the
// Wi-Fi icon and the battery icon. It is not a border-to-border strip and it
// reserves no work-area inset, so windows and the wallpaper run behind it.
//
// The widget lives in the shelf container, above the desktop and below the
// bubbles. Clicking the island toggles the control center panel. The panel
// starts closed.
class ASH_EXPORT TopBarWidget : public views::Widget, public SessionObserver {
 public:
  explicit TopBarWidget(aura::Window* container);
  TopBarWidget(const TopBarWidget&) = delete;
  TopBarWidget& operator=(const TopBarWidget&) = delete;
  ~TopBarWidget() override;

  // Toggles the control center panel on the next task. The click handler calls
  // this, so the panel widget is never created or closed inside the mouse
  // event dispatch of the island.
  void ToggleControlCenter();

  // SessionObserver:
  void OnSessionStateChanged(session_manager::SessionState state) override;

 private:
  // Shows the island in a user session, hides it outside one, and keeps the
  // control center in step.
  void UpdateForSessionState();

  // Adds the island to the shell focus cycle, or takes it out.
  void SetInFocusCycle(bool in_focus_cycle);

  // Positions the island centred at the top of its display.
  void PlaceIsland();

  void ToggleControlCenterNow();
  void ShowControlCenter();
  void HideControlCenter();

  // The root window the island lives on. Unused after it is gone.
  raw_ptr<aura::Window> root_window_ = nullptr;
  raw_ptr<TopBarView> view_ = nullptr;

  // Null while the control center is closed.
  std::unique_ptr<ControlCenterBubble> control_center_;

  // True while the shell focus cycle holds this widget.
  bool in_focus_cycle_ = false;

  // Declared last, so the observation ends before the other members.
  ScopedSessionObserver session_observer_{this};

  // Last member: cancels a posted toggle when the island is gone.
  base::WeakPtrFactory<TopBarWidget> weak_factory_{this};
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_TOP_BAR_WIDGET_H_
