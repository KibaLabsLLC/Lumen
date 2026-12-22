// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_KIBAOS_DESKTOP_MENU_H_
#define LUMEN_KIBAOS_DESKTOP_MENU_H_

#include <memory>
#include <vector>

#include "base/files/file_path.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "ui/events/event_handler.h"
#include "ui/menus/simple_menu_model.h"

namespace aura {
class Window;
}

namespace gfx {
class ImageSkia;
class Point;
}

namespace views {
class MenuRunner;
class Widget;
}

namespace kibaos {

// The KibaOS desktop context menu. It listens for a right-click on the
// wallpaper container only, so a right-click on an app window or on the Quick
// Settings panel never opens it. The menu itself is a native Views menu with
// actions that call the desktop's own launchers, Ash session APIs and
// WallpaperController.
class DesktopContextMenu : public ui::EventHandler,
                           public ui::SimpleMenuModel::Delegate {
 public:
  explicit DesktopContextMenu(views::Widget* fallback_parent);
  DesktopContextMenu(const DesktopContextMenu&) = delete;
  DesktopContextMenu& operator=(const DesktopContextMenu&) = delete;
  ~DesktopContextMenu() override;

  // Starts and stops listening for right-clicks targeted at
  // |wallpaper_container| or its wallpaper widget.
  void Attach(aura::Window* wallpaper_container);
  void Detach();

  // ui::EventHandler:
  void OnMouseEvent(ui::MouseEvent* event) override;

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int command_id) const override;
  void ExecuteCommand(int command_id, int event_flags) override;

 private:
  void ShowMenu(const gfx::Point& screen_location);
  void ResetMenu();
  void BuildMenu();
  views::Widget* MenuParent() const;

  std::vector<base::FilePath> FindWallpaperFiles() const;
  base::FilePath GetDefaultWallpaperPath() const;
  void ApplyWallpaperFile(const base::FilePath& path, bool use_default);
  void ShowOneShotWallpaper(const base::FilePath& path);
  void OnWallpaperSet(const base::FilePath& path, bool success);
  void OnWallpaperDecoded(const gfx::ImageSkia& image);

  raw_ptr<aura::Window> wallpaper_container_ = nullptr;
  raw_ptr<views::Widget> fallback_parent_ = nullptr;

  // Declared so the runner is destroyed before the models it reads.
  std::unique_ptr<ui::SimpleMenuModel> menu_model_;
  std::unique_ptr<ui::SimpleMenuModel> wallpaper_submenu_;
  std::unique_ptr<views::MenuRunner> menu_runner_;
  std::vector<base::FilePath> wallpapers_;

  base::WeakPtrFactory<DesktopContextMenu> weak_factory_{this};
};

}  // namespace kibaos

#endif  // LUMEN_KIBAOS_DESKTOP_MENU_H_
