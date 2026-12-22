// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/kibaos/kiba_app_launcher.h"

#include <unistd.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_split.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"

namespace ash::kibaos {

namespace {

struct Candidate {
  std::vector<std::string> argv;
};

// Installed by Lumen so the Settings app slot opens the native Settings window
// while the embedder is alive. Empty when no embedder handler is installed.
base::RepeatingCallback<bool()>& SettingsLauncher() {
  static base::RepeatingCallback<bool()> launcher;
  return launcher;
}

const char* AppName(KibaApp app) {
  switch (app) {
    case KibaApp::kFiles:
      return "Files";
    case KibaApp::kFirefox:
      return "Firefox";
    case KibaApp::kDiscord:
      return "Discord";
    case KibaApp::kTerminal:
      return "Terminal";
    case KibaApp::kSpotify:
      return "Spotify";
    case KibaApp::kSteam:
      return "Steam";
    case KibaApp::kSettings:
      return "Settings";
    case KibaApp::kTrash:
      return "Trash";
  }
  return "app";
}

// Resolves |program| the way execvp does: an absolute or relative path is
// used as is, and a bare name is searched in PATH.
std::optional<base::FilePath> FindExecutable(const std::string& program) {
  if (program.empty()) {
    return std::nullopt;
  }
  if (program.find('/') != std::string::npos) {
    base::FilePath path(program);
    if (access(path.value().c_str(), X_OK) == 0) {
      return path;
    }
    return std::nullopt;
  }

  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  const std::optional<std::string> path_env = environment->GetVar("PATH");
  if (!path_env || path_env->empty()) {
    return std::nullopt;
  }
  for (const std::string_view directory :
       base::SplitStringPiece(*path_env, ":", base::TRIM_WHITESPACE,
                              base::SPLIT_WANT_NONEMPTY)) {
    base::FilePath candidate =
        base::FilePath(std::string(directory)).Append(program);
    if (access(candidate.value().c_str(), X_OK) == 0) {
      return candidate;
    }
  }
  return std::nullopt;
}

// Starts the executable stopped by |executable| without keeping it tied to
// Lumen: the short-lived shell forks the app into the background and exits, so
// the app is reparented and Lumen can shut down without waiting for it. The
// outer shell is reaped on the thread pool so it cannot become a zombie.
bool LaunchDetached(const base::FilePath& executable,
                    const std::vector<std::string>& args) {
  std::vector<std::string> command = {
      "/bin/sh", "-c", "exec \"$@\" >/dev/null 2>&1 &",
      "kibaos-app-launcher"};
  command.push_back(executable.value());
  command.insert(command.end(), args.begin(), args.end());

  base::LaunchOptions options;
  // Desktop apps need their normal privileges, including setuid helpers and
  // sandbox setup, which PR_SET_NO_NEW_PRIVS would block.
  options.allow_new_privs = true;
  options.new_process_group = true;
  base::Process process = base::LaunchProcess(command, options);
  if (!process.IsValid()) {
    return false;
  }
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(
          [](base::Process launched) { launched.WaitForExit(nullptr); },
          std::move(process)));
  return true;
}

void AddCandidate(std::vector<Candidate>* candidates,
                  std::vector<std::string> argv) {
  candidates->push_back(Candidate{std::move(argv)});
}

void AddSimple(std::vector<Candidate>* candidates, const char* program) {
  AddCandidate(candidates, {program});
}

void AddWithArg(std::vector<Candidate>* candidates,
                const char* program,
                const std::string& arg) {
  AddCandidate(candidates, {program, arg});
}

// Returns the application directories that XDG_DATA_HOME, XDG_DATA_DIRS and
// the common Flatpak exports locations provide.
std::vector<std::string> DesktopApplicationDirs() {
  std::vector<std::string> dirs;
  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  const std::string home = base::GetHomeDir().value();

  std::vector<std::string> data_dirs;
  const std::optional<std::string> data_home =
      environment->GetVar("XDG_DATA_HOME");
  if (data_home && !data_home->empty()) {
    data_dirs.push_back(*data_home);
  } else if (!home.empty()) {
    data_dirs.push_back(home + "/.local/share");
  }

  const std::optional<std::string> system_data_dirs =
      environment->GetVar("XDG_DATA_DIRS");
  const std::string dir_list =
      system_data_dirs && !system_data_dirs->empty()
          ? *system_data_dirs
          : std::string("/usr/local/share:/usr/share");
  for (const std::string_view dir :
       base::SplitStringPiece(dir_list, ":", base::TRIM_WHITESPACE,
                              base::SPLIT_WANT_NONEMPTY)) {
    data_dirs.emplace_back(dir);
  }
  if (!home.empty()) {
    data_dirs.push_back(home + "/.local/share/flatpak/exports/share");
  }
  data_dirs.push_back("/var/lib/flatpak/exports/share");

  for (const std::string& data_dir : data_dirs) {
    if (data_dir.empty()) {
      continue;
    }
    std::string applications_dir =
        base::FilePath(data_dir).Append("applications").value();
    if (std::ranges::find(dirs, applications_dir) == dirs.end()) {
      dirs.push_back(std::move(applications_dir));
    }
  }
  return dirs;
}

// Finds an installed XDG desktop entry by desktop-file id.
std::optional<base::FilePath> FindDesktopFile(std::string_view desktop_id) {
  if (desktop_id.empty()) {
    return std::nullopt;
  }
  std::string filename(desktop_id);
  constexpr std::string_view kDesktopSuffix = ".desktop";
  if (filename.size() < kDesktopSuffix.size() ||
      filename.compare(filename.size() - kDesktopSuffix.size(),
                       kDesktopSuffix.size(), kDesktopSuffix) != 0) {
    filename += kDesktopSuffix;
  }
  for (const std::string& dir : DesktopApplicationDirs()) {
    base::FilePath path = base::FilePath(dir).Append(filename);
    if (base::PathExists(path)) {
      return path;
    }
  }
  return std::nullopt;
}

// Adds a launch candidate for an installed desktop entry. Both launches take
// the entry itself, so a missing entry cannot start an idle helper by mistake.
void AddDesktopLaunch(std::vector<Candidate>* candidates,
                      const char* desktop_id) {
  const std::optional<base::FilePath> desktop_file =
      FindDesktopFile(desktop_id);
  if (!desktop_file) {
    return;
  }
  AddCandidate(candidates, {"gio", "launch", desktop_file->value()});
  AddCandidate(candidates, {"gtk-launch", desktop_id});
}

std::vector<Candidate> CandidatesFor(KibaApp app) {
  std::vector<Candidate> candidates;
  const std::string home = base::GetHomeDir().value();

  switch (app) {
    case KibaApp::kFiles:
      AddSimple(&candidates, "kibaos-open-folder");
      AddSimple(&candidates, "kibaos-files");
      AddSimple(&candidates, "nemo");
      AddSimple(&candidates, "nautilus");
      AddSimple(&candidates, "dolphin");
      AddSimple(&candidates, "thunar");
      AddSimple(&candidates, "caja");
      AddSimple(&candidates, "pcmanfm");
      AddSimple(&candidates, "io.elementary.files");
      AddDesktopLaunch(&candidates, "kibaos-files.desktop");
      AddDesktopLaunch(&candidates, "org.gnome.Nautilus.desktop");
      AddDesktopLaunch(&candidates, "nemo.desktop");
      AddDesktopLaunch(&candidates, "org.kde.dolphin.desktop");
      AddDesktopLaunch(&candidates, "thunar.desktop");
      AddDesktopLaunch(&candidates, "caja.desktop");
      AddDesktopLaunch(&candidates, "pcmanfm.desktop");
      AddDesktopLaunch(&candidates, "io.elementary.files.desktop");
      if (!home.empty()) {
        AddCandidate(&candidates, {"gio", "open", home});
        AddCandidate(&candidates, {"xdg-open", home});
      }
      break;

    case KibaApp::kFirefox:
      AddSimple(&candidates, "firefox");
      AddSimple(&candidates, "firefox-esr");
      AddCandidate(&candidates, {"flatpak", "run", "org.mozilla.firefox"});
      AddCandidate(&candidates, {"snap", "run", "firefox"});
      AddDesktopLaunch(&candidates, "firefox.desktop");
      AddDesktopLaunch(&candidates, "firefox-esr.desktop");
      AddDesktopLaunch(&candidates, "org.mozilla.firefox.desktop");
      // KibaOS ships Helium as its default browser; use it when Firefox is
      // not installed so the browser icon still opens a real browser.
      AddSimple(&candidates, "helium-browser");
      AddSimple(&candidates, "helium");
      AddSimple(&candidates, "chromium");
      AddDesktopLaunch(&candidates, "helium.desktop");
      AddDesktopLaunch(&candidates, "chromium.desktop");
      AddDesktopLaunch(&candidates, "chromium-browser.desktop");
      AddCandidate(&candidates,
                   {"kibaos-open-url", "https://kibaos.com/"});
      break;

    case KibaApp::kDiscord:
      AddSimple(&candidates, "discord");
      AddSimple(&candidates, "kibaos-discord");
      AddCandidate(&candidates, {"flatpak", "run", "com.discordapp.Discord"});
      AddCandidate(&candidates, {"snap", "run", "discord"});
      AddDesktopLaunch(&candidates, "discord.desktop");
      AddDesktopLaunch(&candidates, "com.discordapp.Discord.desktop");
      break;

    case KibaApp::kTerminal:
      AddSimple(&candidates, "kibaos-terminal");
      AddSimple(&candidates, "kgx");
      AddSimple(&candidates, "gnome-terminal");
      AddSimple(&candidates, "konsole");
      AddSimple(&candidates, "alacritty");
      AddSimple(&candidates, "kitty");
      AddSimple(&candidates, "foot");
      AddSimple(&candidates, "wezterm");
      AddSimple(&candidates, "xfce4-terminal");
      AddSimple(&candidates, "lxterminal");
      AddSimple(&candidates, "qterminal");
      AddSimple(&candidates, "mate-terminal");
      AddSimple(&candidates, "tilix");
      AddSimple(&candidates, "terminator");
      AddSimple(&candidates, "xterm");
      AddDesktopLaunch(&candidates, "kibaos-terminal.desktop");
      AddDesktopLaunch(&candidates, "org.gnome.Console.desktop");
      AddDesktopLaunch(&candidates, "org.gnome.Terminal.desktop");
      AddDesktopLaunch(&candidates, "konsole.desktop");
      AddDesktopLaunch(&candidates, "Alacritty.desktop");
      AddDesktopLaunch(&candidates, "kitty.desktop");
      AddDesktopLaunch(&candidates, "foot.desktop");
      AddDesktopLaunch(&candidates, "org.wezfurlong.wezterm.desktop");
      AddDesktopLaunch(&candidates, "xfce4-terminal.desktop");
      AddDesktopLaunch(&candidates, "lxterminal.desktop");
      AddDesktopLaunch(&candidates, "qterminal.desktop");
      AddDesktopLaunch(&candidates, "mate-terminal.desktop");
      AddDesktopLaunch(&candidates, "tilix.desktop");
      AddDesktopLaunch(&candidates, "terminator.desktop");
      AddDesktopLaunch(&candidates, "xterm.desktop");
      break;

    case KibaApp::kSpotify:
      AddSimple(&candidates, "spotify");
      AddSimple(&candidates, "spotify-client");
      AddSimple(&candidates, "spotify-launcher");
      AddCandidate(&candidates, {"flatpak", "run", "com.spotify.Client"});
      AddCandidate(&candidates, {"snap", "run", "spotify"});
      AddDesktopLaunch(&candidates, "spotify.desktop");
      AddDesktopLaunch(&candidates, "com.spotify.Client.desktop");
      break;

    case KibaApp::kSteam:
      AddSimple(&candidates, "steam");
      AddSimple(&candidates, "steam-runtime");
      AddCandidate(&candidates, {"flatpak", "run", "com.valve.Steam"});
      AddDesktopLaunch(&candidates, "steam.desktop");
      AddDesktopLaunch(&candidates, "com.valve.Steam.desktop");
      break;

    case KibaApp::kSettings:
      AddSimple(&candidates, "kibaos-settings");
      AddSimple(&candidates, "kibaos-control-center");
      AddSimple(&candidates, "kibaos-settings-app");
      AddSimple(&candidates, "gnome-control-center");
      AddSimple(&candidates, "systemsettings");
      AddSimple(&candidates, "systemsettings6");
      AddSimple(&candidates, "systemsettings5");
      AddSimple(&candidates, "cosmic-settings");
      AddSimple(&candidates, "cinnamon-settings");
      AddSimple(&candidates, "mate-control-center");
      AddSimple(&candidates, "xfce4-settings-manager");
      AddSimple(&candidates, "lxqt-config");
      AddDesktopLaunch(&candidates, "kibaos-settings.desktop");
      AddDesktopLaunch(&candidates, "org.gnome.Settings.desktop");
      AddDesktopLaunch(&candidates, "org.kde.systemsettings.desktop");
      AddDesktopLaunch(&candidates, "cosmic-settings.desktop");
      AddDesktopLaunch(&candidates, "cinnamon-settings.desktop");
      AddDesktopLaunch(&candidates, "mate-control-center.desktop");
      AddDesktopLaunch(&candidates, "xfce4-settings-manager.desktop");
      AddDesktopLaunch(&candidates, "lxqt-config.desktop");
      break;

    case KibaApp::kTrash: {
      // Open the trash location through the file manager, not the private
      // files directory, so the user gets restore and empty-trash actions.
      constexpr char kTrashUri[] = "trash:///";
      AddWithArg(&candidates, "kibaos-open-folder", kTrashUri);
      AddWithArg(&candidates, "kibaos-files", kTrashUri);
      AddWithArg(&candidates, "nemo", kTrashUri);
      AddWithArg(&candidates, "nautilus", kTrashUri);
      AddWithArg(&candidates, "dolphin", "trash:/");
      AddWithArg(&candidates, "thunar", kTrashUri);
      AddWithArg(&candidates, "caja", kTrashUri);
      AddWithArg(&candidates, "pcmanfm", kTrashUri);
      AddCandidate(&candidates, {"gio", "open", "trash:///"});
      AddCandidate(&candidates, {"xdg-open", "trash:///"});
      break;
    }
  }
  return candidates;
}

}  // namespace

void SetKibaSettingsLauncher(KibaSettingsLauncher launcher) {
  SettingsLauncher() = std::move(launcher);
}

bool OpenKibaApp(KibaApp app) {
  if (app == KibaApp::kSettings && SettingsLauncher()) {
    if (SettingsLauncher().Run()) {
      LOG(INFO) << "KibaOS app launcher: opened native Settings";
      return true;
    }
  }
  for (const Candidate& candidate : CandidatesFor(app)) {
    if (candidate.argv.empty()) {
      continue;
    }
    const std::optional<base::FilePath> executable =
        FindExecutable(candidate.argv.front());
    if (!executable) {
      continue;
    }
    const std::vector<std::string> args(candidate.argv.begin() + 1,
                                        candidate.argv.end());
    if (LaunchDetached(*executable, args)) {
      LOG(INFO) << "KibaOS app launcher: started " << AppName(app) << " with "
                << executable->value();
      return true;
    }
  }
  LOG(WARNING) << "KibaOS app launcher: no installed command for "
               << AppName(app);
  return false;
}

}  // namespace ash::kibaos
