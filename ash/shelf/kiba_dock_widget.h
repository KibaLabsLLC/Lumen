// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SHELF_KIBA_DOCK_WIDGET_H_
#define ASH_SHELF_KIBA_DOCK_WIDGET_H_

#include <cstddef>
#include <memory>
#include <set>
#include <vector>

#include "ash/ash_export.h"
#include "ash/public/cpp/session/session_observer.h"
#include "ash/style/liquid_physics.h"
#include "ash/system/kibaos/kiba_app_launcher.h"
#include "ash/system/kibaos/kiba_remote_windows.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/aura/window_observer.h"
#include "ui/views/widget/widget.h"
#include "ui/wm/public/activation_change_observer.h"

namespace aura {
class Window;
}  // namespace aura

namespace views {
class View;
}  // namespace views

namespace ash {

class KibaAppDrawerWidget;

// The KibaOS floating dock: an opaque white rounded pill at the bottom centre
// of the desktop. It replaces the stock shelf surface while the Liquid Shell
// is on.
// The dock shows a launcher button, the installed desktop apps discovered from
// the session's XDG application entries with their real icons, a separator and
// Trash. Each app slot shows a blue dot while that app has an open window; the
// dot is larger when that app owns the active window. Clicking a slot focuses
// or minimizes its existing window, and starts the app only when no window
// exists. Open windows include Aura windows and, in --lde-drm mode, the
// compositor's external client windows from KibaRemoteWindowsObserver. The
// launcher opens the app list and Trash opens the trash folder in the Files
// app.
class ASH_EXPORT KibaDockWidget
    : public views::Widget,
      public SessionObserver,
      public aura::WindowObserver,
      public ::wm::ActivationChangeObserver,
      public kibaos::KibaRemoteWindowsObserver {
 public:
  explicit KibaDockWidget(aura::Window* container);
  KibaDockWidget(const KibaDockWidget&) = delete;
  KibaDockWidget& operator=(const KibaDockWidget&) = delete;
  ~KibaDockWidget() override;

  // SessionObserver:
  void OnSessionStateChanged(session_manager::SessionState state) override;

  // aura::WindowObserver:
  void OnWindowAdded(aura::Window* new_window) override;
  void OnWindowRemoved(aura::Window* removed_window) override;
  void OnWindowPropertyChanged(aura::Window* window,
                               const void* key,
                               intptr_t old) override;
  void OnWindowVisibilityChanged(aura::Window* window, bool visible) override;
  void OnWindowBoundsChanged(aura::Window* window,
                             const gfx::Rect& old_bounds,
                             const gfx::Rect& new_bounds,
                             ui::PropertyChangeReason reason) override;
  void OnWindowDestroying(aura::Window* window) override;
  void OnWindowTitleChanged(aura::Window* window) override;

  // ::wm::ActivationChangeObserver:
  void OnWindowActivated(ActivationReason reason,
                         aura::Window* gained_active,
                         aura::Window* lost_active) override;

  // kibaos::KibaRemoteWindowsObserver:
  void OnRemoteWindowsChanged(
      const std::vector<kibaos::KibaRemoteWindow>& windows) override;

 private:
  void UpdateForSessionState();
  void PlaceDock();
  // Auto-hide: the dock slides down to a thin revealed strip while an app
  // window covers its place at the bottom of the screen, and slides back up
  // when the pointer touches the strip or the window leaves the area.
  void RefreshAutoHide();
  bool WindowCoversDock(aura::Window* window) const;
  bool ShouldAutoHide() const;
  gfx::Rect DockBoundsForProgress(double progress) const;
  void UpdateDockBounds();
  void OnHideAnimationTick();
  void SetPointerInside(bool inside);
  void OpenAppList(base::TimeTicks event_time_stamp);
  void CloseAppDrawer();
  void OnDrawerAppClicked(size_t app_index);

  // Receives the installed desktop apps from the worker-thread scan.
  void OnAppsDiscovered(std::vector<kibaos::DesktopApp> apps);

  // Starts observing the desktop containers and their windows, so the running
  // and active indicators update when windows open, close, move, or change
  // title or app id.
  void ObserveDesktopWindows();
  // Recomputes the per-slot running and active state from the open windows.
  void RefreshAppStates();
  // Focuses, cycles, or minimizes a matching Aura window. Returns false when
  // no matching window exists.
  bool ActivateOrMinimizeExistingWindow(size_t app_index);
  // Focuses, cycles, or minimizes a matching compositor window in --lde-drm
  // mode. Returns false when no matching window exists.
  bool ActivateOrMinimizeExternalWindow(size_t app_index);
  // Handles a click on a discovered app slot and on Trash.
  void OnAppClicked(size_t app_index);
  void OnTrashClicked();
  void OnAssistantClicked();

  raw_ptr<aura::Window> container_ = nullptr;
  raw_ptr<aura::Window> root_window_ = nullptr;
  raw_ptr<views::View> dock_view_ = nullptr;

  // The KibaOS app drawer, created on first use and hidden when closed.
  std::unique_ptr<KibaAppDrawerWidget> app_drawer_;

  // The installed desktop apps, sorted by name.
  std::vector<kibaos::DesktopApp> apps_;

  // Containers whose child windows are tracked, and those child windows.
  std::set<raw_ptr<aura::Window>> observed_containers_;
  std::set<raw_ptr<aura::Window>> observed_windows_;

  // External client windows pushed by the embedder's DRM compositor, topmost
  // first. Empty in socket mode and when no remote windows are open.
  std::vector<kibaos::KibaRemoteWindow> remote_windows_;

  // Auto-hide state: 0 is the dock shown, 1 is the dock slid down so only a
  // thin strip stays at the screen bottom.
  ash::liquid::Spring hide_spring_{ash::liquid::kSettleSpring};
  base::RepeatingTimer hide_timer_;
  base::TimeTicks last_hide_tick_;
  bool pointer_inside_ = false;
  bool window_covers_dock_ = false;

  // Last, so pending state refreshes are invalidated first on destruction.
  base::WeakPtrFactory<KibaDockWidget> weak_ptr_factory_{this};
  // Declared before the weak pointer factory, so observation ends first.
  ScopedSessionObserver session_observer_{this};
};

}  // namespace ash

#endif  // ASH_SHELF_KIBA_DOCK_WIDGET_H_
