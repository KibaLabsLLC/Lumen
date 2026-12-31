// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_desktop_menu.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "ash/constants/ash_switches.h"
#include "ash/public/cpp/image_util.h"
#include "ash/public/cpp/system_tray_client.h"
#include "ash/public/cpp/wallpaper/wallpaper_types.h"
#include "ash/root_window_controller.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/system/kibaos/kiba_app_launcher.h"
#include "ash/system/kibaos/kiba_assistant_bridge.h"
#include "ash/system/model/system_tray_model.h"
#include "ash/wallpaper/views/wallpaper_widget_controller.h"
#include "ash/wallpaper/wallpaper_controller_impl.h"
#include "base/base_paths.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "components/account_id/account_id.h"
#include "ui/aura/window.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/events/event.h"
#include "ui/events/event_handler.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/widget/widget.h"

namespace kibaos {

namespace {

constexpr int kCommandOpenFiles = 1;
constexpr int kCommandOpenSettings = 2;
constexpr int kCommandOpenDisplaySettings = 3;
constexpr int kCommandLockScreen = 4;
constexpr int kCommandChangeWallpaper = 5;
constexpr int kCommandWallpaperDefault = 6;
constexpr int kCommandAskKiba = 7;
constexpr int kCommandToggleKibaMute = 8;
constexpr int kCommandWallpaperFileBase = 100;

// Keep the menu short enough to open quickly on a local desktop.
constexpr size_t kMaxWallpapers = 12;

bool HasImageExtension(const base::FilePath& path) {
  const std::string extension = base::ToLowerASCII(path.Extension());
  return extension == ".png" || extension == ".jpg" ||
         extension == ".jpeg" || extension == ".webp" ||
         extension == ".bmp";
}

// A plain menu name from a wallpaper file name: no extension, no underscores
// or dashes, and a capital first letter. "IMG_2024-1.jpg" reads "IMG 2024 1".
std::u16string FriendlyWallpaperName(const base::FilePath& path) {
  std::string stem = path.BaseName().RemoveExtension().value();
  std::string name;
  bool new_word = true;
  for (const char c : stem) {
    if (c == '-' || c == '_' || c == '.') {
      if (!name.empty() && name.back() != ' ') {
        name.push_back(' ');
      }
      new_word = true;
      continue;
    }
    if (new_word) {
      name.push_back(static_cast<char>(base::ToUpperASCII(c)));
      new_word = false;
    } else {
      name.push_back(c);
    }
  }
  while (!name.empty() && name.back() == ' ') {
    name.pop_back();
  }
  if (name.empty()) {
    return u"New picture";
  }
  return base::UTF8ToUTF16(name);
}

}  // namespace

DesktopContextMenu::DesktopContextMenu(views::Widget* fallback_parent)
    : fallback_parent_(fallback_parent) {}

DesktopContextMenu::~DesktopContextMenu() {
  Detach();
}

void DesktopContextMenu::Attach(aura::Window* wallpaper_container) {
  if (wallpaper_container_ == wallpaper_container) {
    return;
  }
  Detach();
  wallpaper_container_ = wallpaper_container;
  if (wallpaper_container_) {
    wallpaper_container_->AddPreTargetHandler(this);
  }
}

void DesktopContextMenu::Detach() {
  ResetMenu();
  if (wallpaper_container_) {
    wallpaper_container_->RemovePreTargetHandler(this);
    wallpaper_container_ = nullptr;
  }
}

void DesktopContextMenu::OnMouseEvent(ui::MouseEvent* event) {
  if (event->type() != ui::EventType::kMousePressed ||
      !event->IsRightMouseButton()) {
    return;
  }
  if (!ash::Shell::HasInstance()) {
    return;
  }
  ash::SessionControllerImpl* session =
      ash::Shell::Get()->session_controller();
  if (!session || session->IsUserSessionBlocked() ||
      session->IsScreenLocked() || session->IsRunningInAppMode()) {
    return;
  }

  // A running menu handles the next press itself (dismiss or pick an item), so
  // let the event through instead of swallowing it here.
  if (menu_runner_ && menu_runner_->IsRunning()) {
    return;
  }

  // Consume the press so the wallpaper view does not open a second menu.
  event->SetHandled();
  const gfx::Point screen_location =
      event->target() ? event->target()->GetScreenLocation(*event)
                      : event->root_location();
  ShowMenu(screen_location);
}

views::Widget* DesktopContextMenu::MenuParent() const {
  views::Widget* parent = fallback_parent_;
  if (ash::Shell::HasInstance() && wallpaper_container_ &&
      wallpaper_container_->GetRootWindow()) {
    ash::RootWindowController* controller =
        ash::RootWindowController::ForWindow(wallpaper_container_);
    if (controller && controller->wallpaper_widget_controller()) {
      if (views::Widget* wallpaper_widget =
              controller->wallpaper_widget_controller()->GetWidget()) {
        parent = wallpaper_widget;
      }
    }
  }
  return parent;
}

void DesktopContextMenu::ResetMenu() {
  menu_runner_.reset();
  wallpaper_submenu_.reset();
  menu_model_.reset();
  wallpapers_.clear();
}

base::FilePath DesktopContextMenu::GetDefaultWallpaperPath() const {
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  base::FilePath path =
      command_line->GetSwitchValuePath(ash::switches::kDefaultWallpaperLarge);
  if (!path.empty() && base::PathExists(path)) {
    return path;
  }

  base::FilePath assets;
  if (base::PathService::Get(base::DIR_ASSETS, &assets)) {
    path = assets.AppendASCII("default-wallpaper.png");
    if (base::PathExists(path)) {
      return path;
    }
  }

  path = base::FilePath("/usr/share/kibaos/default-wallpaper.png");
  return base::PathExists(path) ? path : base::FilePath();
}

std::vector<base::FilePath> DesktopContextMenu::FindWallpaperFiles() const {
  std::vector<base::FilePath> files;
  std::vector<base::FilePath> directories;

  base::FilePath assets;
  if (base::PathService::Get(base::DIR_ASSETS, &assets)) {
    directories.push_back(assets);
  }
  directories.emplace_back("/usr/share/kibaos/wallpapers");
  directories.emplace_back("/usr/share/backgrounds");
  directories.emplace_back("/usr/share/wallpapers");

  const base::FilePath home = base::GetHomeDir();
  if (!home.empty()) {
    directories.push_back(home.Append(".local/share/kibaos/wallpapers"));
    directories.push_back(home.Append("Pictures"));
  }

  const base::FilePath default_path = GetDefaultWallpaperPath();
  for (const base::FilePath& directory : directories) {
    if (files.size() >= kMaxWallpapers) {
      break;
    }
    if (!base::DirectoryExists(directory)) {
      continue;
    }
    base::FileEnumerator enumerator(directory, /*recursive=*/false,
                                    base::FileEnumerator::FILES);
    for (base::FilePath path = enumerator.Next();
         !path.empty() && files.size() < kMaxWallpapers;
         path = enumerator.Next()) {
      if (!HasImageExtension(path)) {
        continue;
      }
      if (!default_path.empty() && path == default_path) {
        continue;
      }
      if (std::find(files.begin(), files.end(), path) != files.end()) {
        continue;
      }
      files.push_back(std::move(path));
    }
  }
  return files;
}

void DesktopContextMenu::BuildMenu() {
  ResetMenu();
  menu_model_ = std::make_unique<ui::SimpleMenuModel>(this);
  menu_model_->AddItem(kCommandOpenFiles, u"Open Files");
  menu_model_->AddItem(kCommandOpenSettings, u"Settings");
  if (ash::kibaos::KibaAssistantHasActions()) {
    menu_model_->AddItem(kCommandAskKiba, u"Ask Kiba AI");
    const bool muted = ash::kibaos::GetKibaAssistantSnapshot().muted;
    menu_model_->AddItem(kCommandToggleKibaMute,
                         muted ? u"Unmute Kiba AI" : u"Mute Kiba AI");
  }
  ash::SystemTrayModel* tray_model = ash::Shell::Get()->system_tray_model();
  if (tray_model && tray_model->client()) {
    menu_model_->AddItem(kCommandOpenDisplaySettings, u"Display settings");
  }
  menu_model_->AddSeparator(ui::NORMAL_SEPARATOR);
  menu_model_->AddItem(kCommandLockScreen, u"Lock");
  menu_model_->AddSeparator(ui::NORMAL_SEPARATOR);

  wallpapers_ = FindWallpaperFiles();
  wallpaper_submenu_ = std::make_unique<ui::SimpleMenuModel>(this);
  for (size_t index = 0; index < wallpapers_.size(); ++index) {
    wallpaper_submenu_->AddItem(
        kCommandWallpaperFileBase + static_cast<int>(index),
        FriendlyWallpaperName(wallpapers_[index]));
  }
  if (wallpapers_.empty()) {
    // A friendly empty state instead of a submenu with only one item.
    wallpaper_submenu_->AddTitle(u"No other pictures");
  }
  if (!wallpapers_.empty()) {
    wallpaper_submenu_->AddSeparator(ui::NORMAL_SEPARATOR);
  }
  wallpaper_submenu_->AddItem(kCommandWallpaperDefault, u"Default wallpaper");
  menu_model_->AddSubMenu(kCommandChangeWallpaper, u"Change wallpaper",
                          wallpaper_submenu_.get());
}

void DesktopContextMenu::ShowMenu(const gfx::Point& screen_location) {
  if (!ash::Shell::HasInstance() || !wallpaper_container_) {
    return;
  }
  views::Widget* parent = MenuParent();
  if (!parent || !parent->GetNativeWindow()) {
    LOG(WARNING) << "KibaOS desktop menu: no parent widget for the menu.";
    return;
  }

  BuildMenu();
  const int run_types = views::MenuRunner::USE_ASH_SYS_UI_LAYOUT |
                        views::MenuRunner::CONTEXT_MENU |
                        views::MenuRunner::FIXED_ANCHOR;
  menu_runner_ = std::make_unique<views::MenuRunner>(menu_model_.get(),
                                                     run_types);
  menu_runner_->RunMenuAt(
      parent, /*button_controller=*/nullptr,
      gfx::Rect(screen_location, gfx::Size()),
      views::MenuAnchorPosition::kTopLeft,
      ui::mojom::MenuSourceType::kMouse);
}

bool DesktopContextMenu::IsCommandIdEnabled(int command_id) const {
  switch (command_id) {
    case kCommandLockScreen: {
      if (!ash::Shell::HasInstance()) {
        return false;
      }
      ash::SessionControllerImpl* session =
          ash::Shell::Get()->session_controller();
      return session && session->CanLockScreen();
    }
    case kCommandOpenDisplaySettings: {
      if (!ash::Shell::HasInstance()) {
        return false;
      }
      ash::SystemTrayModel* tray_model =
          ash::Shell::Get()->system_tray_model();
      return tray_model && tray_model->client() != nullptr;
    }
    case kCommandAskKiba:
    case kCommandToggleKibaMute:
      return ash::kibaos::KibaAssistantHasActions();
    case kCommandWallpaperDefault:
      return !GetDefaultWallpaperPath().empty();
    default:
      if (command_id >= kCommandWallpaperFileBase) {
        const size_t index =
            static_cast<size_t>(command_id - kCommandWallpaperFileBase);
        return index < wallpapers_.size();
      }
      return true;
  }
}

void DesktopContextMenu::ExecuteCommand(int command_id, int /*event_flags*/) {
  switch (command_id) {
    case kCommandOpenFiles:
      ash::kibaos::OpenKibaApp(ash::kibaos::KibaApp::kFiles);
      break;
    case kCommandOpenSettings:
      ash::kibaos::OpenKibaApp(ash::kibaos::KibaApp::kSettings);
      break;
    case kCommandAskKiba:
      ash::kibaos::KibaAssistantTalk();
      break;
    case kCommandToggleKibaMute:
      ash::kibaos::KibaAssistantToggleMute();
      break;
    case kCommandOpenDisplaySettings:
      if (ash::Shell::HasInstance()) {
        ash::SystemTrayModel* tray_model =
            ash::Shell::Get()->system_tray_model();
        if (ash::SystemTrayClient* client =
                tray_model ? tray_model->client() : nullptr) {
          client->ShowDisplaySettings();
        }
      }
      break;
    case kCommandLockScreen:
      if (ash::Shell::HasInstance()) {
        ash::SessionControllerImpl* session =
            ash::Shell::Get()->session_controller();
        if (session && session->CanLockScreen()) {
          session->LockScreen();
        }
      }
      break;
    case kCommandWallpaperDefault:
      ApplyWallpaperFile(GetDefaultWallpaperPath(), /*use_default=*/true);
      break;
    case kCommandChangeWallpaper:
      break;
    default:
      if (command_id >= kCommandWallpaperFileBase) {
        const size_t index =
            static_cast<size_t>(command_id - kCommandWallpaperFileBase);
        if (index < wallpapers_.size()) {
          ApplyWallpaperFile(wallpapers_[index], /*use_default=*/false);
        }
      }
      break;
  }
}

void DesktopContextMenu::ApplyWallpaperFile(const base::FilePath& path,
                                            bool use_default) {
  if (path.empty()) {
    LOG(WARNING) << "KibaOS desktop menu: no wallpaper file is available.";
    return;
  }
  if (!ash::Shell::HasInstance()) {
    return;
  }
  ash::Shell* shell = ash::Shell::Get();
  ash::WallpaperControllerImpl* controller = shell->wallpaper_controller();
  if (!controller) {
    return;
  }

  ash::SessionControllerImpl* session = shell->session_controller();
  const bool has_active_session =
      session && session->IsActiveUserSessionStarted();
  const AccountId account = has_active_session
                                ? session->GetActiveAccountId()
                                : controller->CurrentAccountId();
  const bool can_persist = has_active_session && account.is_valid() &&
                           controller->CanSetUserWallpaper(account);

  if (use_default) {
    if (can_persist) {
      controller->SetDefaultWallpaper(
          account, /*show_wallpaper=*/true,
          base::BindOnce(&DesktopContextMenu::OnWallpaperSet,
                         weak_factory_.GetWeakPtr(), path));
      return;
    }
  } else if (can_persist) {
    controller->SetCustomWallpaper(
        account, path, ash::WALLPAPER_LAYOUT_CENTER_CROPPED,
        /*preview_mode=*/false,
        base::BindOnce(&DesktopContextMenu::OnWallpaperSet,
                       weak_factory_.GetWeakPtr(), path));
    return;
  }

  // A desktop without a signed-in user session can still show a one-shot
  // wallpaper for the current session.
  ShowOneShotWallpaper(path);
}

void DesktopContextMenu::ShowOneShotWallpaper(const base::FilePath& path) {
  ash::image_util::DecodeImageFile(
      base::BindOnce(&DesktopContextMenu::OnWallpaperDecoded,
                     weak_factory_.GetWeakPtr()),
      path);
}

void DesktopContextMenu::OnWallpaperSet(const base::FilePath& path,
                                        bool success) {
  if (success) {
    LOG(INFO) << "KibaOS desktop menu: wallpaper set from " << path.value();
    return;
  }
  LOG(WARNING) << "KibaOS desktop menu: could not save wallpaper "
               << path.value() << "; showing it for this session instead.";
  ShowOneShotWallpaper(path);
}

void DesktopContextMenu::OnWallpaperDecoded(const gfx::ImageSkia& image) {
  if (image.isNull()) {
    LOG(WARNING) << "KibaOS desktop menu: failed to decode the wallpaper.";
    return;
  }
  if (!ash::Shell::HasInstance()) {
    return;
  }
  if (ash::WallpaperControllerImpl* controller =
          ash::Shell::Get()->wallpaper_controller()) {
    controller->ShowOneShotWallpaper(image);
  }
}

}  // namespace kibaos
