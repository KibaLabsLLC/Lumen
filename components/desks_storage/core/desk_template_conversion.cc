// Copyright 2021 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/desks_storage/core/desk_template_conversion.h"

#include <optional>
#include <string_view>

#include "base/containers/fixed_flat_set.h"
#include "base/json/json_reader.h"
#include "base/json/values_util.h"
#include "base/logging.h"
#include "base/notreached.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chromeos/ui/base/window_state_type.h"
#include "components/app_constants/constants.h"
#include "components/app_restore/app_launch_info.h"
#include "components/app_restore/restore_data.h"
#include "components/app_restore/window_info.h"
#include "components/services/app_service/public/cpp/app_registry_cache.h"
#include "components/services/app_service/public/cpp/app_types.h"
#include "components/tab_groups/tab_group_color.h"
#include "components/tab_groups/tab_group_info.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "ui/base/mojom/window_open_disposition.mojom.h"
#include "ui/base/mojom/window_show_state.mojom.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace {

using GroupColor = tab_groups::TabGroupColorId;

// JSON value keys.
constexpr char kActiveTabIndex[] = "active_tab_index";
constexpr char kAppId[] = "app_id";
constexpr char kApps[] = "apps";
constexpr char kAppName[] = "app_name";
constexpr char kAppType[] = "app_type";
constexpr char kAppTypeArc[] = "ARC";
constexpr char kAppTypeArcAdminFormat[] = "arc";
constexpr char kAppTypeBrowser[] = "BROWSER";
constexpr char kAppTypeBrowserAdminFormat[] = "browser";
constexpr char kAppTypeChrome[] = "CHROME_APP";
constexpr char kAppTypeChromeAdminFormat[] = "chrome_app";
constexpr char kAppTypeProgressiveWebAdminFormat[] = "progressive_web_app";
constexpr char kAppTypeIsolatedWebAppAdminFormat[] = "isolated_web_app";
constexpr char kAppTypeUnknown[] = "UKNOWN";
constexpr char kAppTypeUnsupported[] = "UNSUPPORTED";
constexpr char kAutoLaunchOnStartup[] = "auto_launch_on_startup";
constexpr char kBoundsInRoot[] = "bounds_in_root";
constexpr char kCreatedTime[] = "created_time_usec";
constexpr char kCoralTabAppEntities[] = "coral_tab_app_entities";
constexpr char kDesk[] = "desk";
constexpr char kDeskType[] = "desk_type";
constexpr char kDeskTypeTemplate[] = "TEMPLATE";
constexpr char kDeskTypeSaveAndRecall[] = "SAVE_AND_RECALL";
constexpr char kDeskTypeCoral[] = "CORAL";
constexpr char kDeskTypeFloatingWorkspace[] = "FLOATING_WORKSPACE";
constexpr char kDeskTypeUnknown[] = "UNKNOWN";
constexpr char kDisplayId[] = "display_id";
constexpr char kEventFlag[] = "event_flag";
constexpr char kFirstNonPinnedTabIndex[] = "first_non_pinned_tab_index";
constexpr char kIsAppTypeBrowser[] = "is_app";
constexpr char kLaunchContainer[] = "launch_container";
constexpr char kLaunchContainerWindow[] = "LAUNCH_CONTAINER_WINDOW";
constexpr char kLaunchContainerUnspecified[] = "LAUNCH_CONTAINER_UNSPECIFIED";
constexpr char kLaunchContainerPanelDeprecated[] = "LAUNCH_CONTAINER_PANEL";
constexpr char kLaunchContainerTab[] = "LAUNCH_CONTAINER_TAB";
constexpr char kLaunchContainerNone[] = "LAUNCH_CONTAINER_NONE";
constexpr char kMaximumSize[] = "maximum_size";
constexpr char kMinimumSize[] = "minimum_size";
constexpr char kName[] = "name";
constexpr char kOverrideUrl[] = "override_url";
constexpr char kPolicy[] = "policy";
constexpr char kPreMinimizedWindowState[] = "pre_minimized_window_state";
constexpr char kTabRangeFirstIndex[] = "first_index";
constexpr char kTabRangeLastIndex[] = "last_index";
constexpr char kSizeHeight[] = "height";
constexpr char kSizeWidth[] = "width";
constexpr char kSnapPercentage[] = "snap_percent";
constexpr char kTabs[] = "tabs";
constexpr char kTabsAdminFormat[] = "browser_tabs";
constexpr char kTabGroups[] = "tab_groups";
constexpr char kTabUrl[] = "url";
constexpr char kTitle[] = "title";
constexpr char kUpdatedTime[] = "updated_time_usec";
constexpr char kUuid[] = "uuid";
constexpr char kVersion[] = "version";
constexpr char kTabGroupTitleKey[] = "title";
constexpr char kTabGroupColorKey[] = "color";
constexpr char kTabGroupIsCollapsed[] = "is_collapsed";
constexpr char kWindowId[] = "window_id";
constexpr char kWindowBound[] = "window_bound";
constexpr char kWindowBoundHeight[] = "height";
constexpr char kWindowBoundLeft[] = "left";
constexpr char kWindowBoundTop[] = "top";
constexpr char kWindowBoundWidth[] = "width";
constexpr char kWindowOpenDisposition[] = "window_open_disposition";
constexpr char kWindowOpenDispositionUnknown[] = "UNKOWN";
constexpr char kWindowOpenDispositionCurrentTab[] = "CURRENT_TAB";
constexpr char kWindowOpenDispositionSingletonTab[] = "SINGLETON_TAB";
constexpr char kWindowOpenDispositionNewForegroundTab[] = "NEW_FOREGROUND_TAB";
constexpr char kWindowOpenDispositionNewBackgroundTab[] = "NEW_BACKGROUND_TAB";
constexpr char kWindowOpenDispositionNewPopup[] = "NEW_POPUP";
constexpr char kWindowOpenDispositionNewWindow[] = "NEW_WINDOW";
constexpr char kWindowOpenDispositionSaveToDisk[] = "SAVE_TO_DISK";
constexpr char kWindowOpenDispositionOffTheRecord[] = "OFF_THE_RECORD";
constexpr char kWindowOpenDispositionIgnoreAction[] = "IGNORE_ACTION";
constexpr char kWindowOpenDispositionSwitchToTab[] = "SWITCH_TO_TAB";
constexpr char kWindowOpenDispositionNewPictureInPicture[] =
    "NEW_PICTURE_IN_PICTURE";
constexpr char kWindowState[] = "window_state";
constexpr char kWindowStateNormal[] = "NORMAL";
constexpr char kWindowStateMinimized[] = "MINIMIZED";
constexpr char kWindowStateMaximized[] = "MAXIMIZED";
constexpr char kWindowStateFullscreen[] = "FULLSCREEN";
constexpr char kWindowStatePrimarySnapped[] = "PRIMARY_SNAPPED";
constexpr char kWindowStateSecondarySnapped[] = "SECONDARY_SNAPPED";
constexpr char kWindowStateFloated[] = "FLOATED";
constexpr char kZIndex[] = "z_index";

// Valid value sets.
constexpr auto kValidDeskTypes = base::MakeFixedFlatSet<std::string_view>(
    {kDeskTypeTemplate, kDeskTypeSaveAndRecall, kDeskTypeCoral,
     kDeskTypeFloatingWorkspace});
constexpr auto kValidLaunchContainers =
    base::MakeFixedFlatSet<std::string_view>(
        {kLaunchContainerWindow, kLaunchContainerPanelDeprecated,
         kLaunchContainerTab, kLaunchContainerNone,
         kLaunchContainerUnspecified});
constexpr auto kValidWindowOpenDispositions =
    base::MakeFixedFlatSet<std::string_view>(
        {kWindowOpenDispositionUnknown, kWindowOpenDispositionCurrentTab,
         kWindowOpenDispositionSingletonTab,
         kWindowOpenDispositionNewForegroundTab,
         kWindowOpenDispositionNewBackgroundTab, kWindowOpenDispositionNewPopup,
         kWindowOpenDispositionNewWindow, kWindowOpenDispositionSaveToDisk,
         kWindowOpenDispositionOffTheRecord, kWindowOpenDispositionIgnoreAction,
         kWindowOpenDispositionSwitchToTab,
         kWindowOpenDispositionNewPictureInPicture});
constexpr auto kValidWindowStates = base::MakeFixedFlatSet<std::string_view>(
    {kWindowStateNormal, kWindowStateMinimized, kWindowStateMaximized,
     kWindowStateFullscreen, kWindowStatePrimarySnapped,
     kWindowStateSecondarySnapped, kWindowStateFloated, kZIndex});
constexpr auto kValidTabGroupColors = base::MakeFixedFlatSet<std::string_view>(
    {tab_groups::kTabGroupColorUnknown, tab_groups::kTabGroupColorGrey,
     tab_groups::kTabGroupColorBlue, tab_groups::kTabGroupColorRed,
     tab_groups::kTabGroupColorYellow, tab_groups::kTabGroupColorGreen,
     tab_groups::kTabGroupColorPink, tab_groups::kTabGroupColorPurple,
     tab_groups::kTabGroupColorCyan, tab_groups::kTabGroupColorOrange});

// Version number.
constexpr int kVersionNum = 1;

// Conversion to desk methods.
bool GetString(const base::DictValue& dict, const char* key, std::string* out) {
  const std::string* value = dict.FindString(key);
  if (!value)
    return false;

  *out = *value;
  return true;
}

bool GetInt(const base::DictValue& dict, const char* key, int* out) {
  std::optional<int> value = dict.FindInt(key);
  if (!value)
    return false;

  *out = *value;
  return true;
}

bool GetBool(const base::DictValue& dict, const char* key, bool* out) {
  std::optional<bool> value = dict.FindBool(key);
  if (!value)
    return false;

  *out = *value;
  return true;
}

// Get App ID from App proto.
std::string GetJsonAppId(const base::DictValue& app) {
  std::string app_type;
  if (GetString(app, kAppType, &app_type) && app_type == kAppTypeBrowser) {
    return std::string(app_constants::kChromeAppId);
  }

  // Fall back on a stored app_id (which may or may not be present).
  std::string app_id;
  GetString(app, kAppId, &app_id);

  return app_id;
}

// Convert a TabGroupInfo object to a base::DictValue.
base::DictValue ConvertTabGroupInfoToDict(
    const tab_groups::TabGroupInfo& group_info) {
  base::DictValue tab_group_dict;

  tab_group_dict.Set(kTabRangeFirstIndex,
                     static_cast<int>(group_info.tab_range.start()));
  tab_group_dict.Set(kTabRangeLastIndex,
                     static_cast<int>(group_info.tab_range.end()));
  tab_group_dict.Set(kTabGroupTitleKey,
                     base::UTF16ToUTF8(group_info.visual_data.title()));
  tab_group_dict.Set(kTabGroupColorKey, tab_groups::TabGroupColorToString(
                                            group_info.visual_data.color()));
  tab_group_dict.Set(kTabGroupIsCollapsed,
                     group_info.visual_data.is_collapsed());

  return tab_group_dict;
}

// Convert Coral tab and app entities to a base::DictValue.
base::DictValue ConvertCoralTabAppEntitiesToDict(
    const std::vector<coral::mojom::EntityPtr>& coral_tab_app_entities) {
  base::ListValue tab_entities;
  base::ListValue app_entities;
  for (const auto& entity : coral_tab_app_entities) {
    if (entity->is_tab()) {
      const auto& tab = entity->get_tab();
      auto tab_value = base::DictValue()
                           .Set(kTitle, tab->title)
                           .Set(kTabUrl, tab->url.possibly_invalid_spec());
      tab_entities.Append(std::move(tab_value));
    } else if (entity->is_app()) {
      const auto& app = entity->get_app();
      auto app_value =
          base::DictValue().Set(kAppName, app->title).Set(kAppId, app->id);
      app_entities.Append(std::move(app_value));
    }
  }

  base::DictValue tab_app_entities_dict;
  if (!tab_entities.empty()) {
    tab_app_entities_dict.Set(kTabs, std::move(tab_entities));
  }
  if (!app_entities.empty()) {
    tab_app_entities_dict.Set(kApps, std::move(app_entities));
  }
  return tab_app_entities_dict;
}

bool IsValidGroupColor(const std::string& group_color) {
  return kValidTabGroupColors.contains(group_color);
}

GroupColor ConvertGroupColorStringToGroupColor(const std::string& group_color) {
  if (group_color == tab_groups::kTabGroupColorGrey) {
    return GroupColor::kGrey;
  } else if (group_color == tab_groups::kTabGroupColorBlue) {
    return GroupColor::kBlue;
  } else if (group_color == tab_groups::kTabGroupColorRed) {
    return GroupColor::kRed;
  } else if (group_color == tab_groups::kTabGroupColorYellow) {
    return GroupColor::kYellow;
  } else if (group_color == tab_groups::kTabGroupColorGreen) {
    return GroupColor::kGreen;
  } else if (group_color == tab_groups::kTabGroupColorPink) {
    return GroupColor::kPink;
  } else if (group_color == tab_groups::kTabGroupColorPurple) {
    return GroupColor::kPurple;
  } else if (group_color == tab_groups::kTabGroupColorCyan) {
    return GroupColor::kCyan;
  } else if (group_color == tab_groups::kTabGroupColorOrange) {
    return GroupColor::kOrange;
    // There is no UNKNOWN equivalent in GroupColor, simply default
    // to grey.
  } else if (group_color == tab_groups::kTabGroupColorUnknown) {
    return GroupColor::kGrey;
  } else {
    NOTREACHED();
  }
}

// Constructs a GroupVisualData from value `group_visual_data` IFF all fields
// are present and valid in the value parameter.  Returns true on success, false
// on failure.
bool MakeTabGroupVisualDataFromDict(
    const base::DictValue& tab_group,
    tab_groups::TabGroupVisualData* out_visual_data) {
  std::string tab_group_title;
  std::string group_color_string;
  bool is_collapsed;
  if (GetString(tab_group, kTabGroupTitleKey, &tab_group_title) &&
      GetBool(tab_group, kTabGroupIsCollapsed, &is_collapsed) &&
      GetString(tab_group, kTabGroupColorKey, &group_color_string) &&
      IsValidGroupColor(group_color_string)) {
    *out_visual_data = tab_groups::TabGroupVisualData(
        base::UTF8ToUTF16(tab_group_title),
        ConvertGroupColorStringToGroupColor(group_color_string), is_collapsed);
    return true;
  }

  return false;
}

// Constructs a gfx::Range from value `group_range` IFF all fields are
// present and valid in the value parameter.  Returns true on success, false on
// failure.
bool MakeTabGroupRangeFromDict(const base::DictValue& tab_group,
                               gfx::Range* out_range) {
  int32_t range_start;
  int32_t range_end;
  if (GetInt(tab_group, kTabRangeFirstIndex, &range_start) &&
      GetInt(tab_group, kTabRangeLastIndex, &range_end)) {
    *out_range = gfx::Range(range_start, range_end);
    return true;
  }

  return false;
}

// Constructs a TabGroupInfo from `tab_group` IFF all fields are present
// and valid in the value parameter. Returns true on success, false on failure.
std::optional<tab_groups::TabGroupInfo> MakeTabGroupInfoFromDict(
    const base::DictValue& tab_group) {
  std::optional<tab_groups::TabGroupInfo> tab_group_info = std::nullopt;

  tab_groups::TabGroupVisualData visual_data;
  gfx::Range range;
  if (MakeTabGroupRangeFromDict(tab_group, &range) &&
      MakeTabGroupVisualDataFromDict(tab_group, &visual_data)) {
    tab_group_info.emplace(range, visual_data);
  }

  return tab_group_info;
}

// Returns true if launch container string value is valid.
bool IsValidLaunchContainer(const std::string& launch_container) {
  return kValidLaunchContainers.contains(launch_container);
}

// Returns a casted apps::LaunchContainer to be set as an app restore data's
// container field.
int32_t StringToLaunchContainer(const std::string& launch_container) {
  if (launch_container == kLaunchContainerWindow) {
    return static_cast<int32_t>(apps::LaunchContainer::kLaunchContainerWindow);
  } else if (launch_container == kLaunchContainerPanelDeprecated) {
    return static_cast<int32_t>(
        apps::LaunchContainer::kLaunchContainerPanelDeprecated);
  } else if (launch_container == kLaunchContainerTab) {
    return static_cast<int32_t>(apps::LaunchContainer::kLaunchContainerTab);
  } else if (launch_container == kLaunchContainerNone) {
    return static_cast<int32_t>(apps::LaunchContainer::kLaunchContainerNone);
  } else if (launch_container == kLaunchContainerUnspecified) {
    return static_cast<int32_t>(apps::LaunchContainer::kLaunchContainerWindow);
    // Dcheck if our container isn't valid.  We should not reach here.
  } else {
    DCHECK(IsValidLaunchContainer(launch_container));
    return static_cast<int32_t>(apps::LaunchContainer::kLaunchContainerWindow);
  }
}

// Returns true if the disposition is a valid value.
bool IsValidWindowOpenDisposition(const std::string& disposition) {
  return kValidWindowOpenDispositions.contains(disposition);
}

// Returns a casted ui::mojom::WindowOpenDisposition to be set in the app
// restore data.
int32_t StringToWindowOpenDisposition(const std::string& disposition) {
  if (disposition == kWindowOpenDispositionUnknown) {
    return static_cast<int32_t>(ui::mojom::WindowOpenDisposition::kUnknown);
  } else if (disposition == kWindowOpenDispositionCurrentTab) {
    return static_cast<int32_t>(ui::mojom::WindowOpenDisposition::kCurrentTab);
  } else if (disposition == kWindowOpenDispositionSingletonTab) {
    return static_cast<int32_t>(
        ui::mojom::WindowOpenDisposition::kSingletonTab);
  } else if (disposition == kWindowOpenDispositionNewForegroundTab) {
    return static_cast<int32_t>(
        ui::mojom::WindowOpenDisposition::kNewForegroundTab);
  } else if (disposition == kWindowOpenDispositionNewBackgroundTab) {
    return static_cast<int32_t>(
        ui::mojom::WindowOpenDisposition::kNewBackgroundTab);
  } else if (disposition == kWindowOpenDispositionNewPopup) {
    return static_cast<int32_t>(ui::mojom::WindowOpenDisposition::kNewPopup);
  } else if (disposition == kWindowOpenDispositionNewWindow) {
    return static_cast<int32_t>(ui::mojom::WindowOpenDisposition::kNewWindow);
  } else if (disposition == kWindowOpenDispositionSaveToDisk) {
    return static_cast<int32_t>(ui::mojom::WindowOpenDisposition::kSaveToDisk);
  } else if (disposition == kWindowOpenDispositionOffTheRecord) {
    return static_cast<int32_t>(
        ui::mojom::WindowOpenDisposition::kOffTheRecord);
  } else if (disposition == kWindowOpenDispositionIgnoreAction) {
    return static_cast<int32_t>(
        ui::mojom::WindowOpenDisposition::kIgnoreAction);
  } else if (disposition == kWindowOpenDispositionNewPictureInPicture) {
    return static_cast<int32_t>(
        ui::mojom::WindowOpenDisposition::kNewPictureInPicture);

    // Dcheck that the disposition is valid, we should never get here unless
    // the disposition is invalid.
  } else {
    DCHECK(IsValidWindowOpenDisposition(disposition));
    return static_cast<int32_t>(ui::mojom::WindowOpenDisposition::kUnknown);
  }
}

// Convert App JSON to `app_restore::AppLaunchInfo`.
std::unique_ptr<app_restore::AppLaunchInfo> ConvertJsonToAppLaunchInfo(
    const base::DictValue& app) {
  int32_t window_id;
  if (!GetInt(app, kWindowId, &window_id))
    return nullptr;

  const std::string app_id = GetJsonAppId(app);

  if (app_id.empty())
    return nullptr;

  std::unique_ptr<app_restore::AppLaunchInfo> app_launch_info =
      std::make_unique<app_restore::AppLaunchInfo>(app_id, window_id);

  std::string display_id_string;
  int64_t display_id;
  if (GetString(app, kDisplayId, &display_id_string) &&
      base::StringToInt64(display_id_string, &display_id)) {
    app_launch_info->display_id = display_id;
  }

  std::string launch_container;
  if (GetString(app, kLaunchContainer, &launch_container) &&
      IsValidLaunchContainer(launch_container)) {
    app_launch_info->container = StringToLaunchContainer(launch_container);
  }

  std::string disposition;
  if (GetString(app, kWindowOpenDisposition, &disposition) &&
      IsValidWindowOpenDisposition(disposition)) {
    app_launch_info->disposition = StringToWindowOpenDisposition(disposition);
  }

  std::string app_name;
  if (GetString(app, kAppName, &app_name)) {
    app_launch_info->browser_extra_info.app_name = app_name;
  }

  std::string override_url;
  if (GetString(app, kOverrideUrl, &override_url)) {
    app_launch_info->override_url = GURL(override_url);
  }

  // TODO(crbug.com/1311801): Add support for actual event_flag values.
  app_launch_info->event_flag = 0;

  bool app_type_browser;
  if (GetBool(app, kIsAppTypeBrowser, &app_type_browser)) {
    app_launch_info->browser_extra_info.app_type_browser = app_type_browser;
  }

  if (app_id == app_constants::kChromeAppId) {
    int active_tab_index;
    if (GetInt(app, kActiveTabIndex, &active_tab_index)) {
      app_launch_info->browser_extra_info.active_tab_index = active_tab_index;
    }

    int first_non_pinned_tab_index;
    if (GetInt(app, kFirstNonPinnedTabIndex, &first_non_pinned_tab_index)) {
      app_launch_info->browser_extra_info.first_non_pinned_tab_index =
          first_non_pinned_tab_index;
    }

    // Fill in the URL list
    if (const base::ListValue* tabs = app.FindList(kTabs)) {
      for (auto& tab : *tabs) {
        std::string url;
        if (GetString(tab.GetDict(), kTabUrl, &url)) {
          app_launch_info->browser_extra_info.urls.emplace_back(url);
        }
      }
    }

    // Fill the tab groups
    if (const base::ListValue* tab_groups = app.FindList(kTabGroups)) {
      for (auto& tab : *tab_groups) {
        std::optional<tab_groups::TabGroupInfo> tab_group =
            MakeTabGroupInfoFromDict(tab.GetDict());
        if (tab_group.has_value()) {
          app_launch_info->browser_extra_info.tab_group_infos.push_back(
              std::move(tab_group.value()));
        }
      }
    }
  }
  // For Chrome apps and PWAs, the `app_id` is sufficient for identification.

  return app_launch_info;
}

std::vector<coral::mojom::EntityPtr> ConvertDictToCoralTabAppEntities(
    const base::DictValue& tab_app_entities_dict) {
  std::vector<coral::mojom::EntityPtr> tab_app_entities;
  if (const auto* tab_entities = tab_app_entities_dict.FindList(kTabs)) {
    for (const auto& tab_entity : *tab_entities) {
      const std::string* tab_title_ptr =
          tab_entity.GetDict().FindString(kTitle);
      const std::string* tab_url_ptr = tab_entity.GetDict().FindString(kTabUrl);
      tab_app_entities.emplace_back(coral::mojom::Entity::NewTab(
          coral::mojom::Tab::New(tab_title_ptr ? *tab_title_ptr : std::string(),
                                 tab_url_ptr ? GURL(*tab_url_ptr) : GURL())));
    }
  }

  if (const auto* app_entities = tab_app_entities_dict.FindList(kApps)) {
    for (const auto& app_entity : *app_entities) {
      const std::string* app_name_ptr =
          app_entity.GetDict().FindString(kAppName);
      const std::string* app_id_ptr = app_entity.GetDict().FindString(kAppId);
      tab_app_entities.emplace_back(coral::mojom::Entity::NewApp(
          coral::mojom::App::New(app_name_ptr ? *app_name_ptr : std::string(),
                                 app_id_ptr ? *app_id_ptr : std::string())));
    }
  }
  return tab_app_entities;
}

bool IsValidWindowState(const std::string& window_state) {
  return kValidWindowStates.contains(window_state);
}

// Convert JSON string WindowState `state` to ui::mojom::WindowShowState used by
// the app_restore::WindowInfo struct.
ui::mojom::WindowShowState ToUiWindowState(const std::string& window_state) {
  if (window_state == kWindowStateNormal)
    return ui::mojom::WindowShowState::kNormal;
  else if (window_state == kWindowStateMinimized)
    return ui::mojom::WindowShowState::kMinimized;
  else if (window_state == kWindowStateMaximized)
    return ui::mojom::WindowShowState::kMaximized;
  else if (window_state == kWindowStateFullscreen)
    return ui::mojom::WindowShowState::kFullscreen;
  else if (window_state == kWindowStatePrimarySnapped)
    return ui::mojom::WindowShowState::kNormal;
  else if (window_state == kWindowStateSecondarySnapped)
    return ui::mojom::WindowShowState::kNormal;
  // We should never reach here unless we have been passed an invalid window
  // state
  DCHECK(IsValidWindowState(window_state));
  return ui::mojom::WindowShowState::kNormal;
}

// Convert JSON string WindowState `state` to chromeos::WindowStateType used by
// the app_restore::WindowInfo struct.
chromeos::WindowStateType ToChromeOsWindowState(
    const std::string& window_state) {
  if (window_state == kWindowStateNormal)
    return chromeos::WindowStateType::kNormal;
  else if (window_state == kWindowStateMinimized)
    return chromeos::WindowStateType::kMinimized;
  else if (window_state == kWindowStateMaximized)
    return chromeos::WindowStateType::kMaximized;
  else if (window_state == kWindowStateFullscreen)
    return chromeos::WindowStateType::kFullscreen;
  else if (window_state == kWindowStatePrimarySnapped)
    return chromeos::WindowStateType::kPrimarySnapped;
  else if (window_state == kWindowStateSecondarySnapped)
    return chromeos::WindowStateType::kSecondarySnapped;
  else if (window_state == kWindowStateFloated)
    return chromeos::WindowStateType::kFloated;

  // We should never reach here unless we have been passed an invalid window
  // state.
  DCHECK(IsValidWindowState(window_state));
  return chromeos::WindowStateType::kNormal;
}

void FillArcExtraWindowInfoFromJson(
    const base::DictValue& app,
    app_restore::WindowInfo::ArcExtraInfo* out_window_info) {
  const base::DictValue* bounds_in_root = app.FindDict(kBoundsInRoot);
  int top;
  int left;
  int bounds_width;
  int bounds_height;
  if (bounds_in_root && GetInt(*bounds_in_root, kWindowBoundTop, &top) &&
      GetInt(*bounds_in_root, kWindowBoundLeft, &left) &&
      GetInt(*bounds_in_root, kWindowBoundWidth, &bounds_width) &&
      GetInt(*bounds_in_root, kWindowBoundHeight, &bounds_height)) {
    out_window_info->bounds_in_root.emplace(left, top, bounds_width,
                                            bounds_height);
  }

  const base::DictValue* maximum_size = app.FindDict(kMaximumSize);
  int max_width;
  int max_height;
  if (maximum_size && GetInt(*maximum_size, kSizeWidth, &max_width) &&
      GetInt(*maximum_size, kSizeHeight, &max_height)) {
    out_window_info->maximum_size.emplace(max_width, max_height);
  }

  const base::DictValue* minimum_size = app.FindDict(kMinimumSize);
  int min_width;
  int min_height;
  if (minimum_size && GetInt(*minimum_size, kSizeWidth, &min_width) &&
      GetInt(*minimum_size, kSizeHeight, &min_height)) {
    out_window_info->minimum_size.emplace(min_width, min_height);
  }
}

// Fill `out_window_info` with information from JSON `app`.
void FillWindowInfoFromJson(const base::DictValue& app,
                            app_restore::WindowInfo* out_window_info) {
  std::string window_state;
  chromeos::WindowStateType cros_window_state =
      chromeos::WindowStateType::kDefault;
  if (GetString(app, kWindowState, &window_state) &&
      IsValidWindowState(window_state)) {
    cros_window_state = ToChromeOsWindowState(window_state);
    out_window_info->window_state_type.emplace(cros_window_state);
  }

  std::string app_type;
  if (GetString(app, kAppType, &app_type) && app_type == kAppTypeArc) {
    FillArcExtraWindowInfoFromJson(app,
                                   &out_window_info->arc_extra_info.emplace());
  }

  const base::DictValue* window_bound = app.FindDict(kWindowBound);
  int top;
  int left;
  int width;
  int height;
  if (window_bound && GetInt(*window_bound, kWindowBoundTop, &top) &&
      GetInt(*window_bound, kWindowBoundLeft, &left) &&
      GetInt(*window_bound, kWindowBoundWidth, &width) &&
      GetInt(*window_bound, kWindowBoundHeight, &height)) {
    out_window_info->current_bounds.emplace(left, top, width, height);
  }

  int z_index;
  if (GetInt(app, kZIndex, &z_index))
    out_window_info->activation_index.emplace(z_index);

  std::string display_id_string;
  int64_t display_id;
  if (GetString(app, kDisplayId, &display_id_string) &&
      base::StringToInt64(display_id_string, &display_id)) {
    out_window_info->display_id = display_id;
  }

  std::string pre_minimized_window_state;
  if (GetString(app, kPreMinimizedWindowState, &pre_minimized_window_state) &&
      IsValidWindowState(pre_minimized_window_state) &&
      cros_window_state == chromeos::WindowStateType::kMinimized) {
    out_window_info->pre_minimized_show_state_type.emplace(
        ToUiWindowState(pre_minimized_window_state));
  }

  int snap_percentage;
  if (GetInt(app, kSnapPercentage, &snap_percentage))
    out_window_info->snap_percentage.emplace(snap_percentage);

  std::string title;
  if (GetString(app, kTitle, &title))
    out_window_info->app_title.emplace(base::UTF8ToUTF16(title));
}

// Convert a desk template to `app_restore::RestoreData`.
std::unique_ptr<app_restore::RestoreData> ConvertJsonToRestoreData(
    const base::DictValue* desk) {
  std::unique_ptr<app_restore::RestoreData> restore_data =
      std::make_unique<app_restore::RestoreData>();

  const base::ListValue* apps = desk->FindList(kApps);
  if (apps) {
    for (const auto& app : *apps) {
      const base::DictValue& app_dict = app.GetDict();
      std::unique_ptr<app_restore::AppLaunchInfo> app_launch_info =
          ConvertJsonToAppLaunchInfo(app_dict);
      if (!app_launch_info)
        continue;  // Skip unsupported app.

      int window_id;
      if (!GetInt(app_dict, kWindowId, &window_id)) {
        return nullptr;
      }

      const std::string app_id = app_launch_info->app_id;
      restore_data->AddAppLaunchInfo(std::move(app_launch_info));

      app_restore::WindowInfo app_window_info;
      FillWindowInfoFromJson(app_dict, &app_window_info);

      restore_data->ModifyWindowInfo(app_id, window_id, app_window_info);
    }
  }

  return restore_data;
}

// Conversion to value methods.

base::DictValue ConvertWindowBoundToValue(const gfx::Rect& rect) {
  base::DictValue rectangle_value;

  rectangle_value.Set(kWindowBoundTop, base::Value(rect.y()));
  rectangle_value.Set(kWindowBoundLeft, base::Value(rect.x()));
  rectangle_value.Set(kWindowBoundHeight, base::Value(rect.height()));
  rectangle_value.Set(kWindowBoundWidth, base::Value(rect.width()));

  return rectangle_value;
}

base::DictValue ConvertSizeToValue(const gfx::Size& size) {
  base::DictValue size_value;

  size_value.Set(kSizeWidth, base::Value(size.width()));
  size_value.Set(kSizeHeight, base::Value(size.height()));

  return size_value;
}

// Convert ui::WindowStateType `window_state` to std::string used by the
// base::Value representation.
std::string ChromeOsWindowStateToString(
    const chromeos::WindowStateType& window_state) {
  switch (window_state) {
    case chromeos::WindowStateType::kNormal:
      return kWindowStateNormal;
    case chromeos::WindowStateType::kMinimized:
      return kWindowStateMinimized;
    case chromeos::WindowStateType::kMaximized:
      return kWindowStateMaximized;
    case chromeos::WindowStateType::kFullscreen:
      return kWindowStateFullscreen;
    case chromeos::WindowStateType::kPrimarySnapped:
      return kWindowStatePrimarySnapped;
    case chromeos::WindowStateType::kSecondarySnapped:
      return kWindowStateSecondarySnapped;
    case chromeos::WindowStateType::kFloated:
      return kWindowStateFloated;
    default:
      // Available states in JSON representation is a subset of all window
      // states enumerated by WindowStateType. Default to normal if not
      // supported.
      return kWindowStateNormal;
  }
}

// Convert ui::mojom::WindowShowState `state` to JSON used by the base::Value
// representation.
std::string UiWindowStateToString(
    const ui::mojom::WindowShowState& window_state) {
  switch (window_state) {
    case ui::mojom::WindowShowState::kNormal:
      return kWindowStateNormal;
    case ui::mojom::WindowShowState::kMinimized:
      return kWindowStateMinimized;
    case ui::mojom::WindowShowState::kMaximized:
      return kWindowStateMaximized;
    case ui::mojom::WindowShowState::kFullscreen:
      return kWindowStateFullscreen;
    default:
      // available states in JSON representation is a subset
      // of all window states enumerated by WindowShowState.
      // Default to normal if not supported.
      return kWindowStateNormal;
  }
}

// Returns a string ui::mojom::WindowOpenDisposition when given a value of the
// ui::mojom::WindowOpenDisposition passed into this function.  Assumes the
// caller casts the disposition from a int32_t.
std::string WindowOpenDispositionToString(
    ui::mojom::WindowOpenDisposition disposition) {
  switch (disposition) {
    case ui::mojom::WindowOpenDisposition::kUnknown:
      return kWindowOpenDispositionUnknown;
    case ui::mojom::WindowOpenDisposition::kCurrentTab:
      return kWindowOpenDispositionCurrentTab;
    case ui::mojom::WindowOpenDisposition::kSingletonTab:
      return kWindowOpenDispositionSingletonTab;
    case ui::mojom::WindowOpenDisposition::kNewForegroundTab:
      return kWindowOpenDispositionNewForegroundTab;
    case ui::mojom::WindowOpenDisposition::kNewBackgroundTab:
      return kWindowOpenDispositionNewBackgroundTab;
    case ui::mojom::WindowOpenDisposition::kNewPopup:
      return kWindowOpenDispositionNewPopup;
    case ui::mojom::WindowOpenDisposition::kNewWindow:
      return kWindowOpenDispositionNewWindow;
    case ui::mojom::WindowOpenDisposition::kSaveToDisk:
      return kWindowOpenDispositionSaveToDisk;
    case ui::mojom::WindowOpenDisposition::kSwitchToTab:
      return kWindowOpenDispositionSwitchToTab;
    case ui::mojom::WindowOpenDisposition::kOffTheRecord:
      return kWindowOpenDispositionOffTheRecord;
    case ui::mojom::WindowOpenDisposition::kIgnoreAction:
      return kWindowOpenDispositionIgnoreAction;
    case ui::mojom::WindowOpenDisposition::kNewPictureInPicture:
      return kWindowOpenDispositionNewPictureInPicture;
    case ui::mojom::WindowOpenDisposition::kNewSplitView:
      return kWindowOpenDispositionUnknown;
  }
}

std::string LaunchContainerToString(apps::LaunchContainer launch_container) {
  switch (launch_container) {
    case apps::LaunchContainer::kLaunchContainerWindow:
      return kLaunchContainerWindow;
    case apps::LaunchContainer::kLaunchContainerPanelDeprecated:
      return kLaunchContainerPanelDeprecated;
    case apps::LaunchContainer::kLaunchContainerTab:
      return kLaunchContainerTab;
    case apps::LaunchContainer::kLaunchContainerNone:
      return kLaunchContainerNone;
  }
}

base::ListValue ConvertURLsToBrowserAppTabValues(
    const std::vector<GURL>& urls) {
  base::ListValue tab_list;

  for (const auto& url : urls) {
    base::DictValue browser_tab;
    browser_tab.Set(kTabUrl, url.spec());
    tab_list.Append(std::move(browser_tab));
  }

  return tab_list;
}

std::string GetAppTypeForJson(apps::AppRegistryCache* apps_cache,
                              const std::string& app_id) {
  switch (apps_cache->GetAppType(app_id)) {
    case apps::AppType::kWeb:
    case apps::AppType::kSystemWeb:
      return kAppTypeChrome;

    case apps::AppType::kChromeApp:
      if (app_id == app_constants::kChromeAppId) {
        return kAppTypeBrowser;
      } else {
        return kAppTypeChrome;
      }

    case apps::AppType::kArc:
      return kAppTypeArc;

    case apps::AppType::kUnknown:
      return kAppTypeUnknown;

    case apps::AppType::kCrostini:
    case apps::AppType::kPluginVm:
    case apps::AppType::kRemote:
    case apps::AppType::kBorealis:
    case apps::AppType::kBruschetta:
    case apps::AppType::kExtension:
      // Default to unsupported. This app should not be captured.
      return kAppTypeUnsupported;
  }
}

base::Value ConvertWindowToDeskApp(const std::string& app_id,
                                   const int window_id,
                                   const app_restore::AppRestoreData* app,
                                   apps::AppRegistryCache* apps_cache) {
  std::string app_type = GetAppTypeForJson(apps_cache, app_id);
  if (app_type == kAppTypeUnsupported) {
    return base::Value(base::Value::Type::NONE);
  }

  base::DictValue app_data;
  if (app_type != kAppTypeUnknown) {
    app_data.Set(kAppType, app_type);
  }

  if (app->window_info.current_bounds.has_value()) {
    app_data.Set(kWindowBound, ConvertWindowBoundToValue(
                                   app->window_info.current_bounds.value()));
  }

  const std::optional<app_restore::WindowInfo::ArcExtraInfo>& arc_info =
      app->window_info.arc_extra_info;
  if (arc_info) {
    if (arc_info->bounds_in_root.has_value()) {
      app_data.Set(kBoundsInRoot,
                   ConvertWindowBoundToValue(arc_info->bounds_in_root.value()));
    }

    if (arc_info->minimum_size.has_value()) {
      app_data.Set(kMinimumSize,
                   ConvertSizeToValue(arc_info->minimum_size.value()));
    }

    if (arc_info->maximum_size.has_value()) {
      app_data.Set(kMaximumSize,
                   ConvertSizeToValue(arc_info->maximum_size.value()));
    }
  }

  if (app->window_info.app_title.has_value()) {
    app_data.Set(kTitle, base::UTF16ToUTF8(app->window_info.app_title.value()));
  }

  chromeos::WindowStateType window_state = chromeos::WindowStateType::kDefault;
  if (app->window_info.window_state_type.has_value()) {
    window_state = app->window_info.window_state_type.value();
    app_data.Set(kWindowState, ChromeOsWindowStateToString(window_state));
  }

  // TODO(crbug.com/1311801): Add support for actual event_flag values.
  app_data.Set(kEventFlag, 0);

  if (app->window_info.activation_index.has_value()) {
    app_data.Set(kZIndex, app->window_info.activation_index.value());
  }

  if (!app->browser_extra_info.urls.empty()) {
    app_data.Set(
        kTabs, ConvertURLsToBrowserAppTabValues(app->browser_extra_info.urls));
  }

  if (!app->browser_extra_info.tab_group_infos.empty()) {
    base::ListValue tab_groups_value;

    for (const auto& tab_group : app->browser_extra_info.tab_group_infos) {
      tab_groups_value.Append(ConvertTabGroupInfoToDict(tab_group));
    }

    app_data.Set(kTabGroups, std::move(tab_groups_value));
  }

  if (app->browser_extra_info.active_tab_index.has_value()) {
    app_data.Set(kActiveTabIndex,
                 app->browser_extra_info.active_tab_index.value());
  }

  if (app->browser_extra_info.first_non_pinned_tab_index.has_value()) {
    app_data.Set(kFirstNonPinnedTabIndex,
                 app->browser_extra_info.first_non_pinned_tab_index.value());
  }

  if (app->browser_extra_info.app_type_browser.has_value()) {
    app_data.Set(kIsAppTypeBrowser,
                 app->browser_extra_info.app_type_browser.value());
  }

  app_data.Set(kAppId, app_id);

  app_data.Set(kWindowId, window_id);

  if (app->display_id.has_value()) {
    app_data.Set(kDisplayId, base::NumberToString(app->display_id.value()));
  }

  if (app->window_info.pre_minimized_show_state_type.has_value() &&
      window_state == chromeos::WindowStateType::kMinimized) {
    app_data.Set(kPreMinimizedWindowState,
                 UiWindowStateToString(
                     app->window_info.pre_minimized_show_state_type.value()));
  }

  if (app->window_info.snap_percentage.has_value()) {
    app_data.Set(kSnapPercentage,
                 static_cast<int>(app->window_info.snap_percentage.value()));
  }

  if (app->browser_extra_info.app_name.has_value()) {
    app_data.Set(kAppName, app->browser_extra_info.app_name.value());
  }

  if (app->disposition.has_value()) {
    ui::mojom::WindowOpenDisposition disposition =
        static_cast<ui::mojom::WindowOpenDisposition>(app->disposition.value());
    app_data.Set(kWindowOpenDisposition,
                 WindowOpenDispositionToString(disposition));
  }

  if (app->container.has_value()) {
    apps::LaunchContainer container =
        static_cast<apps::LaunchContainer>(app->container.value());
    app_data.Set(kLaunchContainer, LaunchContainerToString(container));
  }

  if (app->override_url.has_value()) {
    app_data.Set(kOverrideUrl, app->override_url->spec());
  }

  return base::Value(std::move(app_data));
}

base::Value ConvertRestoreDataToValue(
    const app_restore::RestoreData* restore_data,
    apps::AppRegistryCache* apps_cache) {
  base::ListValue desk_data;

  for (const auto& app : restore_data->app_id_to_launch_list()) {
    for (const auto& window : app.second) {
      auto app_data = ConvertWindowToDeskApp(app.first, window.first,
                                             window.second.get(), apps_cache);
      if (app_data.is_none())
        continue;

      desk_data.Append(std::move(app_data));
    }
  }

  base::DictValue apps;
  apps.Set(kApps, std::move(desk_data));
  return base::Value(std::move(apps));
}

std::string SerializeDeskTypeAsString(ash::DeskTemplateType desk_type) {
  switch (desk_type) {
    case ash::DeskTemplateType::kTemplate:
      return kDeskTypeTemplate;
    case ash::DeskTemplateType::kSaveAndRecall:
      return kDeskTypeSaveAndRecall;
    case ash::DeskTemplateType::kCoral:
      return kDeskTypeCoral;
    case ash::DeskTemplateType::kFloatingWorkspace:
      return kDeskTypeFloatingWorkspace;
    case ash::DeskTemplateType::kUnknown:
      return kDeskTypeUnknown;
  }
}

bool IsValidDeskTemplateType(const std::string& desk_template_type) {
  return kValidDeskTypes.contains(desk_template_type);
}

// TODO(b/258692868): Currently parse any invalid value for this field as
// SaveAndRecall. Fix by crash / signal some error instead.
ash::DeskTemplateType GetDeskTypeFromString(const std::string& desk_type) {
  DCHECK(IsValidDeskTemplateType(desk_type));
  if (desk_type == kDeskTypeTemplate) {
    return ash::DeskTemplateType::kTemplate;
  }
  if (desk_type == kDeskTypeFloatingWorkspace) {
    return ash::DeskTemplateType::kFloatingWorkspace;
  }
  if (desk_type == kDeskTypeSaveAndRecall) {
    return ash::DeskTemplateType::kSaveAndRecall;
  }
  if (desk_type == kDeskTypeCoral) {
    return ash::DeskTemplateType::kCoral;
  }
  return ash::DeskTemplateType::kUnknown;
}

// Corrects the admin template browser format so that subsequent serialization
// code stores browsers correctly.
void CorrectAdminTemplateBrowserFormat(base::Value& app) {
  if (!app.is_dict()) {
    return;
  }

  auto& app_dict = app.GetDict();
  base::ListValue* tabs = app_dict.FindList(kTabsAdminFormat);

  if (tabs == nullptr) {
    return;
  }

  app_dict.Set(kTabs, tabs->Clone());
}

// Corrects the admin template format for app types.  Modifies the reference
// passed.
void CorrectAdminTemplateAppTypeFormat(base::Value& app) {
  if (!app.is_dict()) {
    return;
  }

  auto& app_dict = app.GetDict();

  std::string app_type;
  if (!GetString(app_dict, kAppType, &app_type)) {
    return;
  }

  // In the future all these types will be supported so we include them here
  // to exhaust the possible enum types that can be given to us.  However
  // app types that are not browser will not be supported in the current version
  // of admin templates so return unsupported for everything other than
  // browsers.
  if (app_type == kAppTypeBrowserAdminFormat) {
    app_dict.Set(kAppType, kAppTypeBrowser);
    CorrectAdminTemplateBrowserFormat(app);
  } else if (app_type == kAppTypeArcAdminFormat) {
    app_dict.Set(kAppType, kAppTypeUnsupported);
  } else if (app_type == kAppTypeChromeAdminFormat) {
    app_dict.Set(kAppType, kAppTypeUnsupported);
  } else if (app_type == kAppTypeProgressiveWebAdminFormat) {
    app_dict.Set(kAppType, kAppTypeUnsupported);
  } else if (app_type == kAppTypeIsolatedWebAppAdminFormat) {
    app_dict.Set(kAppType, kAppTypeUnsupported);
  } else {
    app_dict.Set(kAppType, kAppTypeUnsupported);
  }
}

// Modifies the strings in the desk's apps such that they match the format
// defined by this file.  This does not verify the format, that is handled
// by `ConvertJsonToRestoreData`.  The value is copied and returned corrected.
// If the admin format itself is corrupted return the clone, it will be
// discarded by the parsing code.
base::DictValue CorrectAdminTemplateFormat(const base::DictValue* desk) {
  auto desk_clone = desk->Clone();
  base::ListValue* apps = desk_clone.FindList(kApps);
  if (apps == nullptr) {
    return desk_clone;
  }

  if (apps) {
    for (auto& app : *apps) {
      CorrectAdminTemplateAppTypeFormat(app);
    }
  }

  return desk_clone;
}

std::unique_ptr<ash::DeskTemplate> ParseAdminTemplate(
    const base::Value& admin_template) {
  if (!admin_template.is_dict()) {
    return nullptr;
  }

  const base::DictValue& value_dict = admin_template.GetDict();

  bool auto_launch_on_startup;
  std::string created_time_usec_str;
  int64_t created_time_usec;
  std::string name;
  std::string updated_time_usec_str;
  int64_t updated_time_usec;
  std::string uuid_str;
  const base::DictValue* desk = value_dict.FindDict(kDesk);
  if (!desk ||
      !GetBool(value_dict, kAutoLaunchOnStartup, &auto_launch_on_startup) ||
      !GetString(value_dict, kUuid, &uuid_str) ||
      !GetString(value_dict, kName, &name) ||
      !GetString(value_dict, kCreatedTime, &created_time_usec_str) ||
      !base::StringToInt64(created_time_usec_str, &created_time_usec) ||
      !GetString(value_dict, kUpdatedTime, &updated_time_usec_str) ||
      !base::StringToInt64(updated_time_usec_str, &updated_time_usec) ||
      name.empty() || created_time_usec_str.empty() ||
      updated_time_usec_str.empty()) {
    return nullptr;
  }

  base::Uuid uuid = base::Uuid::ParseCaseInsensitive(uuid_str);
  if (!uuid.is_valid()) {
    return nullptr;
  }

  const base::Time created_time =
      desks_storage::desk_template_conversion::ProtoTimeToTime(
          created_time_usec);
  const base::Time updated_time =
      desks_storage::desk_template_conversion::ProtoTimeToTime(
          updated_time_usec);

  auto ash_admin_template = std::make_unique<ash::DeskTemplate>(
      std::move(uuid), ash::DeskTemplateSource::kPolicy, name, created_time,
      ash::DeskTemplateType::kTemplate, auto_launch_on_startup,
      admin_template.Clone());

  auto corrected_desk = CorrectAdminTemplateFormat(desk);
  ash_admin_template->set_updated_time(updated_time);
  ash_admin_template->set_desk_restore_data(
      ConvertJsonToRestoreData(&corrected_desk));

  return ash_admin_template;
}

}  // namespace

namespace desks_storage {

namespace desk_template_conversion {

// Converts the TabGroupColorId passed into its string equivalent
// as defined in the k constants above.
std::string ConvertTabGroupColorIdToString(GroupColor color) {
  switch (color) {
    case GroupColor::kGrey:
      return tab_groups::kTabGroupColorGrey;
    case GroupColor::kBlue:
      return tab_groups::kTabGroupColorBlue;
    case GroupColor::kRed:
      return tab_groups::kTabGroupColorRed;
    case GroupColor::kYellow:
      return tab_groups::kTabGroupColorYellow;
    case GroupColor::kGreen:
      return tab_groups::kTabGroupColorGreen;
    case GroupColor::kPink:
      return tab_groups::kTabGroupColorPink;
    case GroupColor::kPurple:
      return tab_groups::kTabGroupColorPurple;
    case GroupColor::kCyan:
      return tab_groups::kTabGroupColorCyan;
    case GroupColor::kOrange:
      return tab_groups::kTabGroupColorOrange;
    case GroupColor::kNumEntries:
      NOTREACHED() << "kNumEntries is not a supported color enum.";
  }
}

// Converts a time field from sync protobufs to a time object.
base::Time ProtoTimeToTime(int64_t proto_time) {
  return base::Time::FromDeltaSinceWindowsEpoch(base::Microseconds(proto_time));
}

// Converts a time object to the format used in sync protobufs
// (Microseconds since the Windows epoch).
int64_t TimeToProtoTime(const base::Time& t) {
  return t.ToDeltaSinceWindowsEpoch().InMicroseconds();
}

std::vector<std::unique_ptr<ash::DeskTemplate>>
ParseAdminTemplatesFromPolicyValue(const base::Value& value) {
  std::vector<std::unique_ptr<ash::DeskTemplate>> desk_templates;
  if (!value.is_list()) {
    return desk_templates;
  }

  for (const auto& desk_template : value.GetList()) {
    auto desk_template_ptr = ParseAdminTemplate(desk_template);
    if (desk_template_ptr == nullptr) {
      continue;
    }

    desk_templates.push_back(std::move(desk_template_ptr));
  }

  return desk_templates;
}

ParseSavedDeskResult ParseDeskTemplateFromBaseValue(
    const base::Value& value,
    ash::DeskTemplateSource source) {
  if (!value.is_dict()) {
    return base::unexpected(SavedDeskParseError::kBaseValueIsNotDict);
  }

  const base::DictValue& value_dict = value.GetDict();

  std::string created_time_usec_str;
  int64_t created_time_usec;
  std::string name;
  std::string updated_time_usec_str;
  int64_t updated_time_usec;
  std::string uuid_str;
  int version;
  const base::DictValue* desk = value_dict.FindDict(kDesk);
  if (!desk || !GetInt(value_dict, kVersion, &version) ||
      !GetString(value_dict, kUuid, &uuid_str) ||
      !GetString(value_dict, kName, &name) ||
      !GetString(value_dict, kCreatedTime, &created_time_usec_str) ||
      !base::StringToInt64(created_time_usec_str, &created_time_usec) ||
      !GetString(value_dict, kUpdatedTime, &updated_time_usec_str) ||
      !base::StringToInt64(updated_time_usec_str, &updated_time_usec) ||
      name.empty() || created_time_usec_str.empty() ||
      updated_time_usec_str.empty()) {
    return base::unexpected(SavedDeskParseError::kMissingRequiredFields);
  }

  base::Uuid uuid = base::Uuid::ParseCaseInsensitive(uuid_str);
  if (!uuid.is_valid()) {
    return base::unexpected(SavedDeskParseError::kInvalidUuid);
  }

  // Set default value for the desk type to template.
  std::string desk_type_string;
  if (!GetString(value_dict, kDeskType, &desk_type_string)) {
    desk_type_string = kDeskTypeTemplate;
  } else if (!IsValidDeskTemplateType(desk_type_string)) {
    return base::unexpected(SavedDeskParseError::kInvalidDeskType);
  }
  const ash::DeskTemplateType desk_type =
      GetDeskTypeFromString(desk_type_string);

  // If policy template set auto launch bool.
  bool auto_launch_on_startup = false;
  GetBool(value_dict, kAutoLaunchOnStartup, &auto_launch_on_startup);

  const base::Time created_time = ProtoTimeToTime(created_time_usec);
  const base::Time updated_time = ProtoTimeToTime(updated_time_usec);

  std::unique_ptr<ash::DeskTemplate> desk_template = nullptr;

  // Note: this method is responsible for parsing both regular and policy
  // templates after said policy templates are pushed to the device.
  if (auto* policy_value = value_dict.FindDict(kPolicy)) {
    desk_template = std::make_unique<ash::DeskTemplate>(
        std::move(uuid), source, name, created_time, desk_type,
        auto_launch_on_startup, base::Value(policy_value->Clone()));
  } else {
    desk_template = std::make_unique<ash::DeskTemplate>(
        std::move(uuid), source, name, created_time, desk_type);
  }

  desk_template->set_updated_time(updated_time);
  desk_template->set_desk_restore_data(ConvertJsonToRestoreData(desk));
  if (const auto* tab_app_entities_dict =
          value_dict.FindDict(kCoralTabAppEntities)) {
    desk_template->set_coral_tab_app_entities(
        ConvertDictToCoralTabAppEntities(*tab_app_entities_dict));
  }

  return base::ok(std::move(desk_template));
}

base::Value SerializeDeskTemplateAsBaseValue(
    const ash::DeskTemplate* desk,
    apps::AppRegistryCache* app_cache) {
  base::DictValue desk_dict;
  desk_dict.Set(kVersion, kVersionNum);
  desk_dict.Set(kUuid, desk->uuid().AsLowercaseString());
  desk_dict.Set(kName, desk->template_name());
  desk_dict.Set(kCreatedTime, base::TimeToValue(desk->created_time()));
  desk_dict.Set(kUpdatedTime, base::TimeToValue(desk->GetLastUpdatedTime()));
  desk_dict.Set(kDeskType, SerializeDeskTypeAsString(desk->type()));
  desk_dict.Set(kAutoLaunchOnStartup, desk->should_launch_on_startup());
  desk_dict.Set(
      kDesk, ConvertRestoreDataToValue(desk->desk_restore_data(), app_cache));

  if (desk->policy_definition().type() == base::Value::Type::DICT) {
    desk_dict.Set(kPolicy, desk->policy_definition().Clone());
  }

  if (desk->type() == ash::DeskTemplateType::kCoral &&
      !desk->coral_tab_app_entities().empty()) {
    desk_dict.Set(kCoralTabAppEntities, ConvertCoralTabAppEntitiesToDict(
                                            desk->coral_tab_app_entities()));
  }

  return base::Value(std::move(desk_dict));
}

}  // namespace desk_template_conversion

}  // namespace desks_storage
