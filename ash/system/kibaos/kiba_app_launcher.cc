// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/kibaos/kiba_app_launcher.h"

#include <unistd.h>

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
      AddCandidate(&candidates, {"gtk-launch", "kibaos-files"});
      AddCandidate(&candidates, {"gtk-launch", "org.gnome.Nautilus"});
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
      AddCandidate(&candidates, {"gtk-launch", "firefox"});
      AddCandidate(&candidates, {"gtk-launch", "org.mozilla.firefox"});
      // KibaOS ships Helium as its default browser; use it when Firefox is
      // not installed so the browser icon still opens a real browser.
      AddSimple(&candidates, "helium-browser");
      AddSimple(&candidates, "helium");
      AddSimple(&candidates, "chromium");
      AddCandidate(&candidates,
                   {"kibaos-open-url", "https://kibaos.com/"});
      break;

    case KibaApp::kDiscord:
      AddSimple(&candidates, "discord");
      AddSimple(&candidates, "kibaos-discord");
      AddCandidate(&candidates, {"flatpak", "run", "com.discordapp.Discord"});
      AddCandidate(&candidates, {"snap", "run", "discord"});
      AddCandidate(&candidates, {"gtk-launch", "discord"});
      AddCandidate(&candidates,
                   {"gtk-launch", "com.discordapp.Discord"});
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
      AddCandidate(&candidates, {"gtk-launch", "kibaos-terminal"});
      AddCandidate(&candidates, {"gtk-launch", "org.gnome.Console"});
      AddCandidate(&candidates, {"gtk-launch", "org.gnome.Terminal"});
      AddCandidate(&candidates, {"gtk-launch", "konsole"});
      break;

    case KibaApp::kSpotify:
      AddSimple(&candidates, "spotify");
      AddSimple(&candidates, "spotify-client");
      AddSimple(&candidates, "spotify-launcher");
      AddCandidate(&candidates, {"flatpak", "run", "com.spotify.Client"});
      AddCandidate(&candidates, {"snap", "run", "spotify"});
      AddCandidate(&candidates, {"gtk-launch", "spotify"});
      AddCandidate(&candidates, {"gtk-launch", "com.spotify.Client"});
      break;

    case KibaApp::kSteam:
      AddSimple(&candidates, "steam");
      AddSimple(&candidates, "steam-runtime");
      AddCandidate(&candidates, {"flatpak", "run", "com.vala.Steam"});
      AddCandidate(&candidates, {"flatpak", "run", "com.valve.Steam"});
      AddCandidate(&candidates, {"gtk-launch", "steam"});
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
      AddCandidate(&candidates, {"gtk-launch", "kibaos-settings"});
      AddCandidate(&candidates, {"gtk-launch", "org.gnome.Settings"});
      AddCandidate(&candidates, {"gtk-launch", "gnome-control-center"});
      AddCandidate(&candidates, {"gtk-launch", "systemsettings"});
      break;

    case KibaApp::kTrash: {
      const std::string trash_path =
          base::GetHomeDir()
              .Append(".local")
              .Append("share")
              .Append("Trash")
              .Append("files")
              .value();
      AddWithArg(&candidates, "kibaos-open-folder", trash_path);
      AddWithArg(&candidates, "kibaos-files", trash_path);
      AddWithArg(&candidates, "nemo", "trash:///");
      AddWithArg(&candidates, "nautilus", "trash:///");
      AddWithArg(&candidates, "dolphin", "trash:/");
      AddWithArg(&candidates, "thunar", "trash:///");
      AddWithArg(&candidates, "caja", "trash:///");
      AddWithArg(&candidates, "pcmanfm", "trash:///");
      AddCandidate(&candidates, {"gio", "open", "trash:///"});
      AddCandidate(&candidates, {"xdg-open", "trash:///"});
      break;
    }
  }
  return candidates;
}

}  // namespace

bool OpenKibaApp(KibaApp app) {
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
