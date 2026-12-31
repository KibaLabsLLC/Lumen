// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_APP_LIST_CLIENT_H_
#define LUMEN_LUMEN_APP_LIST_CLIENT_H_

#include <map>
#include <string>
#include <vector>

#include "ash/public/cpp/app_list/app_list_client.h"
#include "ash/system/kibaos/kiba_app_launcher.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"

namespace ash {
class AppListModel;
class SearchModel;
}  // namespace ash

namespace kibaos {

// Ash's app list asks the embedder for search results, icons and launches.
// LDE has no browser process, so this client fills the app list model with the
// installed XDG desktop applications and launches them from their desktop
// entries. Search offers one result: "Ask Kiba AI" for whatever was typed.
class LumenAppListClient : public ash::AppListClient {
 public:
  LumenAppListClient(ash::AppListModel* model, ash::SearchModel* search_model);
  LumenAppListClient(const LumenAppListClient&) = delete;
  LumenAppListClient& operator=(const LumenAppListClient&) = delete;
  ~LumenAppListClient() override;

  // Starts the worker-thread scan of installed desktop entries. The found
  // apps are added to |model_| on the calling thread with their icons.
  void Start();

  // ash::AppListClient:
  void OnAppListControllerDestroyed() override;
  std::vector<ash::AppListSearchControlCategory> GetToggleableCategories()
      const override;
  void StartZeroStateSearch(base::OnceClosure on_done,
                            base::TimeDelta timeout) override;
  void StartSearch(const std::u16string& trimmed_query) override;
  void OpenSearchResult(int profile_id,
                        const std::string& result_id,
                        int event_flags,
                        ash::AppListLaunchedFrom launched_from,
                        ash::AppListLaunchType launch_type,
                        int suggestion_index,
                        bool launch_as_default) override;
  void InvokeSearchResultAction(const std::string& result_id,
                                ash::SearchResultActionType action) override;
  void OnAppListVisibilityWillChange(bool visible) override;
  void OnAppListVisibilityChanged(bool visible) override;
  void ActivateItem(int profile_id,
                    const std::string& id,
                    int event_flags,
                    ash::AppListLaunchedFrom launched_from,
                    bool is_above_the_fold) override;
  void GetContextMenuModel(
      int profile_id,
      const std::string& id,
      ash::AppListItemContext item_context,
      GetContextMenuModelCallback callback) override;
  void OnQuickSettingsChanged(
      const std::string& setting_name,
      const std::map<std::string, int>& values) override;
  void OnSearchResultVisibilityChanged(const std::string& id,
                                       bool visibility) override;
  ash::AppListNotifier* GetNotifier() override;
  void LoadIcon(int profile_id, const std::string& app_id) override;
  ash::AppListSortOrder GetPermanentSortingOrder() const override;
  void RecordAppsDefaultVisibility(
      const std::vector<std::string>& apps_above_the_fold,
      const std::vector<std::string>& apps_below_the_fold) override;
  bool HasReordered() override;

 private:
  void OnAppsDiscovered(
      std::vector<ash::kibaos::DesktopApp> apps);

  // Null after the app list controller is destroyed.
  raw_ptr<ash::AppListModel> model_ = nullptr;
  raw_ptr<ash::SearchModel> search_model_ = nullptr;
  // Desktop file path keyed by desktop-file id.
  std::map<std::string, std::string> desktop_files_;
  // The query of the active search, sent to Kiba AI when the user picks
  // "Ask Kiba AI".
  std::u16string last_query_;
  // True after the first Start(), so a second call does not scan again.
  bool started_ = false;

  base::WeakPtrFactory<LumenAppListClient> weak_factory_{this};
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_APP_LIST_CLIENT_H_
