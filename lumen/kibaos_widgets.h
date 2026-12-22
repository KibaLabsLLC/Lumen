// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_KIBAOS_WIDGETS_H_
#define LUMEN_KIBAOS_WIDGETS_H_

#include <memory>

#include "base/memory/raw_ptr.h"
#include "ui/aura/window_observer.h"

namespace aura {
class Window;
}

namespace gfx {
class Rect;
}

namespace views {
class Widget;
}

namespace kibaos {

class DesktopContextMenu;

// The desktop furniture painted on the wallpaper container, under the desk
// containers, so app windows cover it the way they cover the wallpaper.
//
// The KibaOS desktop logo is the visible widget here: a light circular emblem
// with the royal-blue K mark, centered on the display above the wallpaper and
// behind the Control Center. It is click-through, so it never takes a pointer
// event from the desktop or from a window above it. KibaWidgets also owns the
// desktop context menu, which listens on the wallpaper container for
// right-clicks and draws nothing until the menu opens.
//
// The shell owns one of these for its whole lifetime and destroys it before
// ash::Shell::DeleteInstance(), because the widget's window is parented into a
// shell container.
class KibaWidgets : public aura::WindowObserver {
 public:
  KibaWidgets();
  ~KibaWidgets();

  KibaWidgets(const KibaWidgets&) = delete;
  KibaWidgets& operator=(const KibaWidgets&) = delete;

  // Creates the desktop logo widget under |wallpaper_container| and shows it.
  // |wallpaper_container| must outlive this object.
  void Start(aura::Window* wallpaper_container);

  // aura::WindowObserver: the wallpaper container is the desktop rectangle, so
  // a display resolution change or a root resize moves the logo with it.
  void OnWindowBoundsChanged(aura::Window* window,
                             const gfx::Rect& old_bounds,
                             const gfx::Rect& new_bounds,
                             ui::PropertyChangeReason reason) override;
  void OnWindowDestroying(aura::Window* window) override;

 private:
  // Places the logo widget in the center of the desktop.
  void PlaceLogo();

  std::unique_ptr<views::Widget> logo_widget_;
  std::unique_ptr<DesktopContextMenu> desktop_menu_;
  raw_ptr<aura::Window> wallpaper_container_ = nullptr;
};

}  // namespace kibaos

#endif  // LUMEN_KIBAOS_WIDGETS_H_
