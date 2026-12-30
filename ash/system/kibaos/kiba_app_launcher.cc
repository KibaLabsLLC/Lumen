// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/kibaos/kiba_app_launcher.h"

#include <unistd.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "skia/ext/image_operations.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/image/image_skia.h"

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

// Returns the data directories that XDG_DATA_HOME, XDG_DATA_DIRS and the
// common Flatpak exports locations provide.
std::vector<std::string> DataShareDirs() {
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
    if (std::ranges::find(dirs, data_dir) == dirs.end()) {
      dirs.push_back(data_dir);
    }
  }
  return dirs;
}

// Returns the application directories that XDG_DATA_HOME, XDG_DATA_DIRS and
// the common Flatpak exports locations provide.
std::vector<std::string> DesktopApplicationDirs() {
  std::vector<std::string> dirs;
  for (const std::string& data_dir : DataShareDirs()) {
    dirs.push_back(base::FilePath(data_dir).Append("applications").value());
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

bool IsDesktopTruthy(std::string_view value) {
  const std::string lower = base::ToLowerASCII(
      base::TrimWhitespaceASCII(value, base::TRIM_ALL));
  return lower == "true" || lower == "1";
}

// Finds the PNG file for the Icon= value. |icon_name| may be an absolute path
// or a theme icon name without its extension.
std::optional<base::FilePath> FindIconFile(const std::string& icon_name) {
  if (icon_name.empty()) {
    return std::nullopt;
  }
  std::vector<std::string> names;
  names.push_back(icon_name);
  if (icon_name.size() < 4 ||
      icon_name.compare(icon_name.size() - 4, 4, ".png") != 0) {
    names.push_back(icon_name + ".png");
  }
  if (icon_name.front() == '/') {
    for (const std::string& name : names) {
      if (access(name.c_str(), R_OK) == 0) {
        return base::FilePath(name);
      }
    }
    return std::nullopt;
  }

  std::vector<std::string> roots;
  constexpr const char* kSizes[] = {"256x256", "128x128", "64x64", "48x48",
                                    "32x32"};
  for (const std::string& share : DataShareDirs()) {
    const base::FilePath share_path(share);
    for (const char* size : kSizes) {
      roots.push_back(
          share_path.Append("icons/hicolor").Append(size).Append("apps").value());
    }
    roots.push_back(share_path.Append("pixmaps").value());
    roots.push_back(share_path.Append("icons").value());
  }
  const std::string home = base::GetHomeDir().value();
  if (!home.empty()) {
    const base::FilePath icon_root = base::FilePath(home).Append(".icons");
    for (const char* size : kSizes) {
      roots.push_back(
          icon_root.Append("hicolor").Append(size).Append("apps").value());
    }
    roots.push_back(icon_root.value());
  }

  for (const std::string& root : roots) {
    for (const std::string& name : names) {
      const std::string path = base::FilePath(root).Append(name).value();
      if (access(path.c_str(), R_OK) == 0) {
        return base::FilePath(path);
      }
    }
  }
  return std::nullopt;
}

// Decodes a PNG icon and scales it to the 64 px dock and launcher size.
gfx::ImageSkia DecodeIcon(const base::FilePath& path) {
  std::string data;
  if (!base::ReadFileToString(path, &data) || data.empty()) {
    return gfx::ImageSkia();
  }
  SkBitmap bitmap = gfx::PNGCodec::Decode(base::as_byte_span(data));
  if (bitmap.isNull() || bitmap.empty()) {
    return gfx::ImageSkia();
  }
  constexpr int kIconPixels = 64;
  if (bitmap.width() != kIconPixels || bitmap.height() != kIconPixels) {
    SkBitmap resized = skia::ImageOperations::Resize(
        bitmap, skia::ImageOperations::RESIZE_BEST, kIconPixels, kIconPixels);
    if (!resized.isNull()) {
      bitmap = resized;
    }
  }
  return gfx::ImageSkia::CreateFrom1xBitmap(bitmap);
}

std::vector<DesktopApp> DiscoverDesktopAppsOnWorker() {
  std::vector<DesktopApp> apps;
  std::set<std::string> seen_ids;
  for (const std::string& dir : DesktopApplicationDirs()) {
    if (!base::DirectoryExists(base::FilePath(dir))) {
      continue;
    }
    base::FileEnumerator enumerator(base::FilePath(dir), /*recursive=*/false,
                                    base::FileEnumerator::FILES,
                                    "*.desktop");
    for (base::FilePath path = enumerator.Next(); !path.empty();
         path = enumerator.Next()) {
      const std::string id = path.BaseName().value();
      // The first directory in the XDG search path wins.
      if (!seen_ids.insert(id).second) {
        continue;
      }
      std::string contents;
      if (!base::ReadFileToString(path, &contents)) {
        continue;
      }

      DesktopApp app;
      app.id = id;
      app.desktop_file = path.value();
      std::string exec;
      std::string type;
      std::string try_exec;
      bool hidden = false;
      bool no_display = false;
      bool has_entry = false;
      bool in_desktop_entry = false;
      for (std::string_view raw_line :
           base::SplitStringPiece(contents, "\n", base::TRIM_WHITESPACE,
                                  base::SPLIT_WANT_NONEMPTY)) {
        std::string_view line = raw_line;
        if (!line.empty() && line.back() == '\r') {
          line.remove_suffix(1);
        }
        if (line.empty() || line.front() == '#') {
          continue;
        }
        if (line.front() == '[') {
          in_desktop_entry = line == "[Desktop Entry]";
          has_entry |= in_desktop_entry;
          continue;
        }
        if (!in_desktop_entry) {
          continue;
        }
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
          continue;
        }
        const std::string_view key = line.substr(0, equals);
        const std::string value = std::string(base::TrimWhitespaceASCII(
            line.substr(equals + 1), base::TRIM_ALL));
        if (key == "Type") {
          type = value;
        } else if (key == "Name") {
          app.name = value;
        } else if (key == "Icon") {
          app.icon_name = value;
        } else if (key == "Exec") {
          exec = value;
        } else if (key == "TryExec") {
          try_exec = value;
        } else if (key == "Hidden") {
          hidden = IsDesktopTruthy(value);
        } else if (key == "NoDisplay") {
          no_display = IsDesktopTruthy(value);
        }
      }
      if (!has_entry || hidden || no_display) {
        continue;
      }
      if (type != "Application" || exec.empty()) {
        continue;
      }
      if (!try_exec.empty() && !FindExecutable(try_exec)) {
        continue;
      }
      if (app.name.empty()) {
        app.name = id;
      }
      if (const auto icon_file = FindIconFile(app.icon_name)) {
        app.icon = DecodeIcon(*icon_file);
      }
      apps.push_back(std::move(app));
    }
  }
  std::ranges::sort(apps, [](const DesktopApp& a, const DesktopApp& b) {
    const std::string a_name = base::ToLowerASCII(a.name);
    const std::string b_name = base::ToLowerASCII(b.name);
    if (a_name != b_name) {
      return a_name < b_name;
    }
    return a.id < b.id;
  });
  return apps;
}

// Splits an Exec= value into argv, honoring simple quoting and dropping the
// desktop-entry field codes such as %U and %f.
std::vector<std::string> ParseExecCommand(std::string_view exec) {
  std::vector<std::string> tokens;
  std::string current;
  bool has_token = false;
  bool in_quote = false;
  char quote_char = 0;
  for (size_t i = 0; i < exec.size(); ++i) {
    const char c = exec[i];
    if (c == '\\' && i + 1 < exec.size()) {
      current.push_back(exec[++i]);
      has_token = true;
      continue;
    }
    if (in_quote) {
      if (c == quote_char) {
        in_quote = false;
      } else {
        current.push_back(c);
      }
      continue;
    }
    if (c == '"' || c == '\'') {
      in_quote = true;
      quote_char = c;
      has_token = true;
      continue;
    }
    if (c == ' ' || c == '\t') {
      if (has_token) {
        tokens.push_back(current);
        current.clear();
        has_token = false;
      }
      continue;
    }
    current.push_back(c);
    has_token = true;
  }
  if (has_token) {
    tokens.push_back(current);
  }
  std::erase_if(tokens, [](const std::string& token) {
    return token.size() >= 2 && token.front() == '%';
  });
  return tokens;
}

}  // namespace

void SetKibaSettingsLauncher(KibaSettingsLauncher launcher) {
  SettingsLauncher() = std::move(launcher);
}

void DiscoverDesktopApps(DesktopAppsCallback callback) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(&DiscoverDesktopAppsOnWorker),
      base::BindOnce(
          [](DesktopAppsCallback callback, std::vector<DesktopApp> apps) {
            std::move(callback).Run(std::move(apps));
          },
          std::move(callback)));
}

bool LaunchDesktopApp(const DesktopApp& app) {
  if (app.desktop_file.empty() ||
      !base::PathExists(base::FilePath(app.desktop_file))) {
    return false;
  }
  if (const auto gio = FindExecutable("gio")) {
    if (LaunchDetached(*gio, {"launch", app.desktop_file})) {
      return true;
    }
  }
  std::string launch_id = app.id;
  constexpr std::string_view kDesktopSuffix = ".desktop";
  if (launch_id.size() >= kDesktopSuffix.size() &&
      launch_id.compare(launch_id.size() - kDesktopSuffix.size(),
                        kDesktopSuffix.size(), kDesktopSuffix) == 0) {
    launch_id.resize(launch_id.size() - kDesktopSuffix.size());
  }
  if (const auto gtk_launch = FindExecutable("gtk-launch")) {
    if (LaunchDetached(*gtk_launch, {launch_id})) {
      return true;
    }
  }

  // Fall back to the entry's own Exec= command when no desktop launcher is
  // installed.
  std::string contents;
  if (!base::ReadFileToString(base::FilePath(app.desktop_file), &contents)) {
    return false;
  }
  std::string exec;
  bool in_desktop_entry = false;
  for (std::string_view raw_line :
       base::SplitStringPiece(contents, "\n", base::TRIM_WHITESPACE,
                              base::SPLIT_WANT_NONEMPTY)) {
    std::string_view line = raw_line;
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    if (line.empty() || line.front() == '#') {
      continue;
    }
    if (line.front() == '[') {
      in_desktop_entry = line == "[Desktop Entry]";
      continue;
    }
    if (!in_desktop_entry) {
      continue;
    }
    const size_t equals = line.find('=');
    if (equals == std::string_view::npos) {
      continue;
    }
    if (line.substr(0, equals) == "Exec") {
      exec = std::string(base::TrimWhitespaceASCII(line.substr(equals + 1),
                                                    base::TRIM_ALL));
    }
  }
  std::vector<std::string> tokens = ParseExecCommand(exec);
  if (tokens.empty()) {
    return false;
  }
  const std::optional<base::FilePath> executable =
      FindExecutable(tokens.front());
  if (!executable) {
    return false;
  }
  const std::vector<std::string> args(tokens.begin() + 1, tokens.end());
  return LaunchDetached(*executable, args);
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
