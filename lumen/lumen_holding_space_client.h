// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_HOLDING_SPACE_CLIENT_H_
#define LUMEN_LUMEN_HOLDING_SPACE_CLIENT_H_

#include <string>
#include <vector>

#include "ash/public/cpp/holding_space/holding_space_client.h"

namespace kibaos {

// Ash's holding space asks the embedder to pin and open files through the
// browser's Files app. LDE has no browser process, so requests are declined
// safely and the tray receives an empty model.
class LumenHoldingSpaceClient : public ash::HoldingSpaceClient {
 public:
  LumenHoldingSpaceClient();

  LumenHoldingSpaceClient(const LumenHoldingSpaceClient&) = delete;
  LumenHoldingSpaceClient& operator=(const LumenHoldingSpaceClient&) = delete;

  ~LumenHoldingSpaceClient() override;

  // ash::HoldingSpaceClient:
  const std::string& AddItemOfType(ash::HoldingSpaceItem::Type type,
                                   const base::FilePath& file_path) override;
  void CopyImageToClipboard(const ash::HoldingSpaceItem& item,
                            SuccessCallback callback) override;
  bool IsDriveDisabled() const override;
  void OpenDownloads(SuccessCallback callback) override;
  void OpenItems(const std::vector<const ash::HoldingSpaceItem*>& items,
                 SuccessCallback callback) override;
  void PinFiles(const std::vector<base::FilePath>& file_paths) override;
  void PinItems(const std::vector<const ash::HoldingSpaceItem*>& items) override;
  void RefreshSuggestions() override;
  void RemoveSuggestions(
      const std::vector<base::FilePath>& absolute_file_paths) override;
  void ShowItemInFolder(const ash::HoldingSpaceItem& item,
                        SuccessCallback callback) override;
  void UnpinItems(
      const std::vector<const ash::HoldingSpaceItem*>& items) override;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_HOLDING_SPACE_CLIENT_H_
