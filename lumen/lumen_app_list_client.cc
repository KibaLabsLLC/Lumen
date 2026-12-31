// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_app_list_client.h"

#include <memory>
#include <set>
#include <utility>

#include "ash/app_list/app_list_controller_impl.h"
#include "ash/app_list/model/app_list_item.h"
#include "ash/app_list/model/app_list_model.h"
#include "ash/app_list/model/search/search_model.h"
#include "ash/app_list/model/search/search_result.h"
#include "ash/public/cpp/app_list/app_list_types.h"
#include "ash/public/cpp/app_list/string_ordinal.h"
#include "ash/shell.h"
#include "ash/system/kibaos/kiba_assistant_bridge.h"
#include "ash/system/kibaos/kiba_icon_theme.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
#include "ui/base/models/image_model.h"
#include "ui/gfx/image/image_skia.h"

namespace kibaos {
namespace {

constexpr char kAskKibaResultId[] = "kiba-ai-ask";

// The one search result the launcher offers: ask Kiba AI what the person just
// typed. Picking it hands the query to the assistant and closes the launcher.
class AskKibaSearchResult : public ash::SearchResult {
 public:
  explicit AskKibaSearchResult(const std::u16string& query) {
    set_id(kAskKibaResultId);
    set_result_type(ash::AppListSearchResultType::kAssistantText);
    set_category(ash::AppListSearchResultCategory::kSearchAndAssistant);
    set_display_type(ash::SearchResultDisplayType::kList);
    set_best_match(true);
    SetTitle(u"Ask Kiba AI");
    SetDetails(query);
    SetAccessibleName(u"Ask Kiba AI: " + query);
    const gfx::ImageSkia icon =
        ash::kibaos::GetKibaThemedIcon("system-search");
    if (!icon.isNull()) {
      SetIcon(ash::SearchResultIconInfo(ui::ImageModel::FromImageSkia(icon),
                                        /*dimension=*/40));
    }
  }
};

}  // namespace

LumenAppListClient::LumenAppListClient(ash::AppListModel* model,
                                       ash::SearchModel* search_model)
    : model_(model), search_model_(search_model) {}

LumenAppListClient::~LumenAppListClient() = default;

void LumenAppListClient::Start() {
  if (!model_ || started_) {
    return;
  }
  started_ = true;
  ash::kibaos::DiscoverDesktopApps(base::BindOnce(
      &LumenAppListClient::OnAppsDiscovered, weak_factory_.GetWeakPtr()));
}

void LumenAppListClient::OnAppsDiscovered(
    std::vector<ash::kibaos::DesktopApp> apps) {
  LOG(INFO) << "Lumen app list: found " << apps.size()
            << " installed desktop app(s).";
  if (!model_) {
    return;
  }
  std::set<std::string> discovered_ids;
  for (const ash::kibaos::DesktopApp& app : apps) {
    discovered_ids.insert(app.id);
    desktop_files_[app.id] = app.desktop_file;
    if (ash::AppListItem* existing = model_->FindItem(app.id)) {
      // A later scan can change a name or supply an icon that was missing
      // before. Update the item in place only when something changed.
      const bool name_changed = existing->name() != app.name;
      const bool icon_changed =
          existing->GetMetadata()->is_placeholder_icon != app.icon.isNull() ||
          existing->GetDefaultIcon().size() != app.icon.size();
      if (name_changed || icon_changed) {
        std::unique_ptr<ash::AppListItemMetadata> metadata =
            existing->CloneMetadata();
        metadata->name = app.name;
        metadata->accessible_name = app.name;
        metadata->icon = app.icon;
        metadata->is_placeholder_icon = app.icon.isNull();
        model_->SetItemMetadata(app.id, std::move(metadata));
      }
      continue;
    }
    auto item = std::make_unique<ash::AppListItem>(app.id);
    std::unique_ptr<ash::AppListItemMetadata> metadata = item->CloneMetadata();
    metadata->id = app.id;
    metadata->name = app.name;
    metadata->accessible_name = app.name;
    metadata->icon = app.icon;
    metadata->is_placeholder_icon = app.icon.isNull();
    item->SetMetadata(std::move(metadata));
    model_->AddItem(std::move(item));
  }

  // Remove items whose desktop entry went away since the last scan, so the
  // launcher does not keep a dead tile.
  for (auto it = desktop_files_.begin(); it != desktop_files_.end();) {
    if (discovered_ids.count(it->first) == 0) {
      model_->DeleteItem(it->first);
      it = desktop_files_.erase(it);
    } else {
      ++it;
    }
  }
}

void LumenAppListClient::OnAppListControllerDestroyed() {
  // The app list model goes away with the controller or shortly after. Drop
  // the scan callback and the model pointer so a late result cannot touch it.
  weak_factory_.InvalidateWeakPtrs();
  model_ = nullptr;
  search_model_ = nullptr;
  desktop_files_.clear();
  last_query_.clear();
}

std::vector<ash::AppListSearchControlCategory>
LumenAppListClient::GetToggleableCategories() const {
  return {};
}

void LumenAppListClient::StartZeroStateSearch(base::OnceClosure on_done,
                                              base::TimeDelta timeout) {
  if (on_done) {
    std::move(on_done).Run();
  }
}

void LumenAppListClient::StartSearch(const std::u16string& trimmed_query) {
  last_query_ = trimmed_query;
  if (!search_model_) {
    return;
  }
  std::vector<std::unique_ptr<ash::SearchResult>> results;
  if (!trimmed_query.empty() && ash::kibaos::KibaAssistantHasActions()) {
    results.push_back(std::make_unique<AskKibaSearchResult>(trimmed_query));
  }
  search_model_->PublishResults(
      std::move(results),
      {ash::AppListSearchResultCategory::kSearchAndAssistant});
}

void LumenAppListClient::OpenSearchResult(
    int profile_id,
    const std::string& result_id,
    int event_flags,
    ash::AppListLaunchedFrom launched_from,
    ash::AppListLaunchType launch_type,
    int suggestion_index,
    bool launch_as_default) {
  if (result_id != kAskKibaResultId) {
    return;
  }
  if (!last_query_.empty()) {
    ash::kibaos::KibaAssistantAsk(base::UTF16ToUTF8(last_query_));
  }
  if (ash::Shell::HasInstance()) {
    if (ash::AppListControllerImpl* controller =
            ash::Shell::Get()->app_list_controller()) {
      controller->DismissAppList();
    }
  }
}

void LumenAppListClient::InvokeSearchResultAction(
    const std::string& result_id,
    ash::SearchResultActionType action) {}

void LumenAppListClient::OnAppListVisibilityWillChange(bool visible) {}

void LumenAppListClient::OnAppListVisibilityChanged(bool visible) {}

void LumenAppListClient::ActivateItem(int profile_id,
                                      const std::string& id,
                                      int event_flags,
                                      ash::AppListLaunchedFrom launched_from,
                                      bool is_above_the_fold) {
  const auto it = desktop_files_.find(id);
  if (it == desktop_files_.end()) {
    LOG(WARNING) << "Lumen app list: no desktop entry for app " << id;
    return;
  }
  ash::kibaos::DesktopApp app;
  app.id = id;
  app.desktop_file = it->second;
  if (!ash::kibaos::LaunchDesktopApp(app)) {
    LOG(WARNING) << "Lumen app list: could not launch app " << id;
  }
}

void LumenAppListClient::GetContextMenuModel(
    int profile_id,
    const std::string& id,
    ash::AppListItemContext item_context,
    GetContextMenuModelCallback callback) {
  std::move(callback).Run(nullptr);
}

void LumenAppListClient::OnQuickSettingsChanged(
    const std::string& setting_name,
    const std::map<std::string, int>& values) {}

void LumenAppListClient::OnSearchResultVisibilityChanged(
    const std::string& id,
    bool visibility) {}

ash::AppListNotifier* LumenAppListClient::GetNotifier() {
  return nullptr;
}

void LumenAppListClient::LoadIcon(int profile_id, const std::string& app_id) {}

ash::AppListSortOrder LumenAppListClient::GetPermanentSortingOrder() const {
  return ash::AppListSortOrder::kCustom;
}

void LumenAppListClient::RecordAppsDefaultVisibility(
    const std::vector<std::string>& apps_above_the_fold,
    const std::vector<std::string>& apps_below_the_fold) {}

bool LumenAppListClient::HasReordered() {
  return false;
}

}  // namespace kibaos
