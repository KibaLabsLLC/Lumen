// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_app_list_client.h"

#include <memory>
#include <utility>

#include "ash/app_list/model/app_list_item.h"
#include "ash/app_list/model/app_list_model.h"
#include "ash/public/cpp/app_list/app_list_types.h"
#include "ash/public/cpp/app_list/string_ordinal.h"
#include "base/functional/bind.h"
#include "base/logging.h"

namespace kibaos {

LumenAppListClient::LumenAppListClient(ash::AppListModel* model)
    : model_(model) {}

LumenAppListClient::~LumenAppListClient() = default;

void LumenAppListClient::Start() {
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
  for (const ash::kibaos::DesktopApp& app : apps) {
    desktop_files_[app.id] = app.desktop_file;
    if (model_->FindItem(app.id)) {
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
}

void LumenAppListClient::OnAppListControllerDestroyed() {}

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

void LumenAppListClient::StartSearch(const std::u16string& trimmed_query) {}

void LumenAppListClient::OpenSearchResult(int profile_id,
                                          const std::string& result_id,
                                          int event_flags,
                                          ash::AppListLaunchedFrom launched_from,
                                          ash::AppListLaunchType launch_type,
                                          int suggestion_index,
                                          bool launch_as_default) {}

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
