// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/kibaos/kiba_icon_theme.h"

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ash/system/kibaos/grit/kiba_icon_resources.h"
#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/image/image_skia.h"

namespace ash::kibaos {

namespace {

constexpr char kIconThemeEnvVar[] = "KIBAOS_ICON_THEME";
// The bundled PNG icons are rendered at 64 px.
constexpr int kPreferredPixels = 64;

// The icon names of the bundled Colloid default pack and their resource ids.
struct BundledIcon {
  const char* name;
  int resource_id;
};

constexpr BundledIcon kBundledIcons[] = {
    {"network-wireless-symbolic", IDR_KIBAOS_ICON_NETWORK_WIRELESS_SYMBOLIC},
    {"bluetooth-symbolic", IDR_KIBAOS_ICON_BLUETOOTH_SYMBOLIC},
    {"notifications-disabled-symbolic",
     IDR_KIBAOS_ICON_NOTIFICATIONS_DISABLED_SYMBOLIC},
    {"dark-mode-symbolic", IDR_KIBAOS_ICON_DARK_MODE_SYMBOLIC},
    {"preferences-system-symbolic",
     IDR_KIBAOS_ICON_PREFERENCES_SYSTEM_SYMBOLIC},
    {"preferences-system", IDR_KIBAOS_ICON_PREFERENCES_SYSTEM},
    {"display-brightness-symbolic",
     IDR_KIBAOS_ICON_DISPLAY_BRIGHTNESS_SYMBOLIC},
    {"display-brightness", IDR_KIBAOS_ICON_DISPLAY_BRIGHTNESS},
    {"audio-volume-high-symbolic", IDR_KIBAOS_ICON_AUDIO_VOLUME_HIGH_SYMBOLIC},
    {"audio-volume-high", IDR_KIBAOS_ICON_AUDIO_VOLUME_HIGH},
    {"media-playback-start-symbolic",
     IDR_KIBAOS_ICON_MEDIA_PLAYBACK_START_SYMBOLIC},
    {"media-playback-pause-symbolic",
     IDR_KIBAOS_ICON_MEDIA_PLAYBACK_PAUSE_SYMBOLIC},
    {"media-skip-backward-symbolic",
     IDR_KIBAOS_ICON_MEDIA_SKIP_BACKWARD_SYMBOLIC},
    {"media-skip-forward-symbolic", IDR_KIBAOS_ICON_MEDIA_SKIP_FORWARD_SYMBOLIC},
    {"battery-good-symbolic", IDR_KIBAOS_ICON_BATTERY_GOOD_SYMBOLIC},
    {"battery-full-symbolic", IDR_KIBAOS_ICON_BATTERY_FULL_SYMBOLIC},
    {"battery-good-charging-symbolic",
     IDR_KIBAOS_ICON_BATTERY_GOOD_CHARGING_SYMBOLIC},
    {"user-trash", IDR_KIBAOS_ICON_USER_TRASH},
    {"user-trash-symbolic", IDR_KIBAOS_ICON_USER_TRASH_SYMBOLIC},
    {"user-trash-full", IDR_KIBAOS_ICON_USER_TRASH_FULL},
    {"user-trash-full-symbolic", IDR_KIBAOS_ICON_USER_TRASH_FULL_SYMBOLIC},
    {"folder", IDR_KIBAOS_ICON_FOLDER},
    {"start-here", IDR_KIBAOS_ICON_START_HERE},
    {"start-here-symbolic", IDR_KIBAOS_ICON_START_HERE_SYMBOLIC},
    {"system-search", IDR_KIBAOS_ICON_SYSTEM_SEARCH},
    {"firefox", IDR_KIBAOS_ICON_FIREFOX},
    {"utilities-terminal", IDR_KIBAOS_ICON_UTILITIES_TERMINAL},
};

// Common icon names from desktop entries that the bundled pack covers under a
// different name.
const std::map<std::string, std::string>& BundledAliases() {
  static const base::NoDestructor<std::map<std::string, std::string>> aliases(
      std::map<std::string, std::string>{
      {"network-wireless", "network-wireless-symbolic"},
      {"network-wireless-signal-excellent",
       "network-wireless-symbolic"},
      {"bluetooth", "bluetooth-symbolic"},
      {"notifications-disabled", "notifications-disabled-symbolic"},
      {"preferences-system", "preferences-system"},
      {"org.gnome.Settings", "preferences-system"},
      {"settings", "preferences-system"},
      {"org.gnome.Nautilus", "folder"},
      {"system-file-manager", "folder"},
      {"folder-open", "folder"},
      {"folder-blue", "folder"},
      {"org.gnome.Terminal", "utilities-terminal"},
      {"org.gnome.Console", "utilities-terminal"},
      {"terminal", "utilities-terminal"},
      {"utilities-terminal-symbolic", "utilities-terminal"},
      {"org.mozilla.firefox", "firefox"},
      {"firefox-esr", "firefox"},
      {"browser", "firefox"},
      {"audio-volume-medium-symbolic", "audio-volume-high-symbolic"},
      {"audio-volume-low-symbolic", "audio-volume-high-symbolic"},
      {"audio-volume-muted-symbolic", "audio-volume-high-symbolic"},
      {"battery", "battery-good-symbolic"},
      {"battery-good", "battery-good-symbolic"},
      {"battery-full", "battery-full-symbolic"},
      {"battery-full-charging", "battery-good-charging-symbolic"},
      {"battery-good-charging", "battery-good-charging-symbolic"},
      {"battery-charging", "battery-good-charging-symbolic"},
      {"media-playback-pause", "media-playback-pause-symbolic"},
      {"media-playback-start", "media-playback-start-symbolic"},
      {"media-skip-backward", "media-skip-backward-symbolic"},
      {"media-skip-forward", "media-skip-forward-symbolic"},
      });
  return *aliases;
}

struct ThemeDirectory {
  // Subdirectory of the theme, for example "apps/scalable" or "48x48/apps".
  std::string path;
  int size = 0;
  int scale = 1;
};

struct ThemeIndex {
  // Absolute theme directory, empty when the theme is not installed.
  std::string dir;
  std::vector<ThemeDirectory> directories;
  std::vector<std::string> inherits;
};

std::map<std::string, ThemeIndex>& ThemeIndexCache() {
  static base::NoDestructor<std::map<std::string, ThemeIndex>> cache;
  return *cache;
}

std::map<std::string, SkBitmap>& DecodedIconCache() {
  static base::NoDestructor<std::map<std::string, SkBitmap>> cache;
  return *cache;
}

base::Lock& KibaIconCacheLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

bool FileReadable(const std::string& path) {
  return access(path.c_str(), R_OK) == 0;
}

SkBitmap DecodePngData(std::string_view data) {
  if (data.empty()) {
    return SkBitmap();
  }
  SkBitmap bitmap = gfx::PNGCodec::Decode(base::as_byte_span(data));
  if (bitmap.isNull() || bitmap.empty()) {
    return SkBitmap();
  }
  return bitmap;
}

SkBitmap DecodePngFile(const std::string& path) {
  std::string data;
  if (!base::ReadFileToString(base::FilePath(path), &data) || data.empty()) {
    return SkBitmap();
  }
  return DecodePngData(data);
}

// The icon roots that can hold installed icon themes, in priority order.
std::vector<std::string> IconBaseDirs() {
  std::vector<std::string> roots;
  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  const std::string home = base::GetHomeDir().value();
  std::string data_home;
  if (environment) {
    if (const std::optional<std::string> value =
            environment->GetVar("XDG_DATA_HOME")) {
      data_home = std::string(
          base::TrimWhitespaceASCII(*value, base::TRIM_ALL));
    }
  }
  if (data_home.empty() && !home.empty()) {
    data_home = base::FilePath(home).Append(".local").Append("share").value();
  }
  auto add_root = [&roots](const std::string& root) {
    if (root.empty() ||
        std::find(roots.begin(), roots.end(), root) != roots.end()) {
      return;
    }
    roots.push_back(root);
  };
  if (!data_home.empty()) {
    add_root(base::FilePath(data_home).Append("icons").value());
  }
  if (!home.empty()) {
    add_root(base::FilePath(home).Append(".icons").value());
  }
  std::string data_dirs = "/usr/local/share:/usr/share";
  if (environment) {
    if (const std::optional<std::string> value =
            environment->GetVar("XDG_DATA_DIRS")) {
      const std::string trimmed =
          std::string(base::TrimWhitespaceASCII(*value, base::TRIM_ALL));
      if (!trimmed.empty()) {
        data_dirs = trimmed;
      }
    }
  }
  for (const std::string& dir :
       base::SplitString(data_dirs, ":", base::TRIM_WHITESPACE,
                         base::SPLIT_WANT_NONEMPTY)) {
    add_root(base::FilePath(dir).Append("icons").value());
  }
  add_root("/run/current-system/sw/share/icons");
  return roots;
}

std::string FindThemeDir(const std::string& theme_name) {
  if (theme_name.empty()) {
    return std::string();
  }
  for (const std::string& root : IconBaseDirs()) {
    const std::string candidate =
        base::FilePath(root).Append(theme_name).value();
    if (base::DirectoryExists(base::FilePath(candidate))) {
      return candidate;
    }
  }
  return std::string();
}

void ParseThemeIndex(const std::string& dir, ThemeIndex* index) {
  index->dir = dir;
  std::string contents;
  if (!base::ReadFileToString(base::FilePath(dir).Append("index.theme"),
                              &contents)) {
    return;
  }
  std::vector<std::string> directory_names;
  std::map<std::string, std::map<std::string, std::string>> sections;
  std::string section;
  for (const std::string& raw :
       base::SplitString(contents, "\n", base::TRIM_WHITESPACE,
                         base::SPLIT_WANT_NONEMPTY)) {
    std::string line = raw;
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    line = std::string(base::TrimWhitespaceASCII(line, base::TRIM_ALL));
    if (line.empty() || line.front() == '#') {
      continue;
    }
    if (line.front() == '[' && line.back() == ']') {
      section = line.substr(1, line.size() - 2);
      continue;
    }
    const size_t equals = line.find('=');
    if (equals == std::string::npos) {
      continue;
    }
    const std::string key = std::string(base::TrimWhitespaceASCII(
        std::string_view(line).substr(0, equals), base::TRIM_ALL));
    const std::string value = std::string(base::TrimWhitespaceASCII(
        std::string_view(line).substr(equals + 1), base::TRIM_ALL));
    if (section == "Icon Theme") {
      if (key == "Directories" || key == "ScaledDirectories") {
        for (const std::string& name :
             base::SplitString(value, ",", base::TRIM_WHITESPACE,
                               base::SPLIT_WANT_NONEMPTY)) {
          directory_names.push_back(name);
        }
      } else if (key == "Inherits") {
        for (const std::string& name :
             base::SplitString(value, ",", base::TRIM_WHITESPACE,
                               base::SPLIT_WANT_NONEMPTY)) {
          index->inherits.push_back(name);
        }
      }
    } else if (!section.empty()) {
      sections[section][key] = value;
    }
  }
  for (const std::string& name : directory_names) {
    const auto it = sections.find(name);
    if (it == sections.end()) {
      continue;
    }
    ThemeDirectory directory;
    directory.path = name;
    const auto size = it->second.find("Size");
    if (size != it->second.end()) {
      base::StringToInt(size->second, &directory.size);
    }
    const auto scale = it->second.find("Scale");
    if (scale != it->second.end()) {
      base::StringToInt(scale->second, &directory.scale);
    }
    if (directory.scale < 1) {
      directory.scale = 1;
    }
    index->directories.push_back(std::move(directory));
  }
}

const ThemeIndex& GetThemeIndex(const std::string& theme_name) {
  std::map<std::string, ThemeIndex>& cache = ThemeIndexCache();
  const auto existing = cache.find(theme_name);
  if (existing != cache.end()) {
    return existing->second;
  }
  ThemeIndex index;
  index.dir = FindThemeDir(theme_name);
  if (!index.dir.empty()) {
    ParseThemeIndex(index.dir, &index);
  }
  return cache.emplace(theme_name, std::move(index)).first->second;
}

// Normalizes an Icon= value: removes a known image extension from the last
// path component.
std::string IconBaseName(std::string_view icon_name) {
  std::string name(icon_name);
  const size_t slash = name.find_last_of('/');
  const size_t dot = name.find_last_of('.');
  if (dot != std::string::npos &&
      (slash == std::string::npos || dot > slash)) {
    const std::string_view ext(name.data() + dot, name.size() - dot);
    if (ext == ".png" || ext == ".svg" || ext == ".xpm" || ext == ".ico") {
      name.resize(dot);
    }
  }
  return name;
}

SkBitmap LoadFromInstalledThemes(const std::string& base_name) {
  // The selected theme, its Inherits= themes, then the standard fallbacks.
  std::vector<std::string> chain;
  std::set<std::string> seen;
  std::vector<std::string> pending;
  pending.push_back(GetKibaIconThemeName());
  while (!pending.empty()) {
    const std::string theme = pending.front();
    pending.erase(pending.begin());
    if (theme.empty() || !seen.insert(theme).second) {
      continue;
    }
    chain.push_back(theme);
    const ThemeIndex& index = GetThemeIndex(theme);
    for (const std::string& parent : index.inherits) {
      pending.push_back(parent);
    }
  }
  for (const char* fallback : {"hicolor", "Adwaita", "breeze"}) {
    if (seen.insert(fallback).second) {
      chain.push_back(fallback);
    }
  }

  static constexpr int kSizes[] = {512, 256, 192, 128, 96, 64, 48, 32, 24, 22, 16};
  static constexpr const char* kContexts[] = {
      "apps",    "places",  "devices", "status",
      "actions", "categories", "mimetypes", "emblems"};

  for (const std::string& theme : chain) {
    const ThemeIndex& index = GetThemeIndex(theme);
    if (index.dir.empty()) {
      continue;
    }
    // Directories named in index.theme, closest to the preferred size first.
    std::vector<const ThemeDirectory*> ordered;
    ordered.reserve(index.directories.size());
    for (const ThemeDirectory& directory : index.directories) {
      ordered.push_back(&directory);
    }
    std::sort(ordered.begin(), ordered.end(),
              [](const ThemeDirectory* a, const ThemeDirectory* b) {
                if (a->scale != b->scale) {
                  return a->scale < b->scale;
                }
                const int da = std::abs(a->size - kPreferredPixels);
                const int db = std::abs(b->size - kPreferredPixels);
                if (da != db) {
                  return da < db;
                }
                return a->size > b->size;
              });
    for (const ThemeDirectory* directory : ordered) {
      const std::string path = base::FilePath(index.dir)
                                   .Append(directory->path)
                                   .Append(base_name + ".png")
                                   .value();
      if (FileReadable(path)) {
        SkBitmap bitmap = DecodePngFile(path);
        if (!bitmap.isNull()) {
          return bitmap;
        }
      }
    }
    // Legacy layout without an index.theme: <dir>/<size>x<size>/<context>.
    for (const int size : kSizes) {
      const std::string size_dir = base::NumberToString(size) + "x" +
                                   base::NumberToString(size);
      for (const char* context : kContexts) {
        const std::string path = base::FilePath(index.dir)
                                     .Append(size_dir)
                                     .Append(context)
                                     .Append(base_name + ".png")
                                     .value();
        if (FileReadable(path)) {
          SkBitmap bitmap = DecodePngFile(path);
          if (!bitmap.isNull()) {
            return bitmap;
          }
        }
      }
    }
    const std::string direct =
        base::FilePath(index.dir).Append(base_name + ".png").value();
    if (FileReadable(direct)) {
      SkBitmap bitmap = DecodePngFile(direct);
      if (!bitmap.isNull()) {
        return bitmap;
      }
    }
  }
  return SkBitmap();
}

int BundledResourceId(const std::string& base_name) {
  std::string name = base_name;
  const std::map<std::string, std::string>& aliases = BundledAliases();
  const auto alias = aliases.find(name);
  if (alias != aliases.end()) {
    name = alias->second;
  }
  for (const BundledIcon& icon : kBundledIcons) {
    if (name == icon.name) {
      return icon.resource_id;
    }
  }
  return 0;
}

SkBitmap LoadBundledIcon(const std::string& base_name) {
  const int resource_id = BundledResourceId(base_name);
  if (resource_id == 0 || !ui::ResourceBundle::HasSharedInstance()) {
    return SkBitmap();
  }
  return DecodePngData(ui::ResourceBundle::GetSharedInstance()
                           .GetRawDataResource(resource_id));
}

}  // namespace

std::string GetKibaIconThemeName() {
  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  if (environment) {
    if (const std::optional<std::string> value =
            environment->GetVar(kIconThemeEnvVar)) {
      const std::string name =
          std::string(base::TrimWhitespaceASCII(*value, base::TRIM_ALL));
      if (!name.empty()) {
        return name;
      }
    }
  }
  return std::string(kDefaultIconThemeName);
}

namespace {

// The desktop app scan resolves icons on a worker thread, while the dock and
// the panel paint them on the UI thread. ImageSkia is bound to the sequence
// that made it unless it is made thread safe, and reading it from another
// sequence fails CHECK(CanRead()) inside ImageSkia::GetRepresentation().
gfx::ImageSkia CreateThreadSafeIcon(const SkBitmap& bitmap) {
  gfx::ImageSkia icon = gfx::ImageSkia::CreateFrom1xBitmap(bitmap);
  if (icon.isNull()) {
    return icon;
  }
  icon.MakeThreadSafe();
  return icon;
}

}  // namespace

gfx::ImageSkia GetKibaThemedIcon(std::string_view icon_name) {
  if (icon_name.empty()) {
    return gfx::ImageSkia();
  }
  base::AutoLock lock(KibaIconCacheLock());
  std::map<std::string, SkBitmap>& cache = DecodedIconCache();
  const std::string cache_key(icon_name);
  const auto existing = cache.find(cache_key);
  if (existing != cache.end()) {
    return CreateThreadSafeIcon(existing->second);
  }

  SkBitmap bitmap;
  const std::string base_name = IconBaseName(icon_name);
  if (!base_name.empty()) {
    if (base_name.front() == '/') {
      // An absolute file path from Icon=.
      if (FileReadable(base_name)) {
        bitmap = DecodePngFile(base_name);
      }
      if (bitmap.isNull() && FileReadable(base_name + ".png")) {
        bitmap = DecodePngFile(base_name + ".png");
      }
    } else {
      bitmap = LoadFromInstalledThemes(base_name);
      if (bitmap.isNull()) {
        bitmap = LoadBundledIcon(base_name);
      }
    }
  }
  cache[cache_key] = bitmap;
  return CreateThreadSafeIcon(bitmap);
}

void ClearKibaIconCache() {
  base::AutoLock lock(KibaIconCacheLock());
  DecodedIconCache().clear();
  ThemeIndexCache().clear();
}

}  // namespace ash::kibaos
