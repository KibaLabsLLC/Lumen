// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_holding_space_client.h"

#include <utility>

#include "base/functional/callback.h"

namespace kibaos {

LumenHoldingSpaceClient::LumenHoldingSpaceClient() = default;

LumenHoldingSpaceClient::~LumenHoldingSpaceClient() = default;

const std::string& LumenHoldingSpaceClient::AddItemOfType(
    ash::HoldingSpaceItem::Type type,
    const base::FilePath& file_path) {
  static const std::string empty_id;
  return empty_id;
}

void LumenHoldingSpaceClient::CopyImageToClipboard(
    const ash::HoldingSpaceItem& item,
    SuccessCallback callback) {
  std::move(callback).Run(/*success=*/false);
}

bool LumenHoldingSpaceClient::IsDriveDisabled() const {
  // LDE has no DriveFS integration.
  return true;
}

void LumenHoldingSpaceClient::OpenDownloads(SuccessCallback callback) {
  std::move(callback).Run(/*success=*/false);
}

void LumenHoldingSpaceClient::OpenItems(
    const std::vector<const ash::HoldingSpaceItem*>& items,
    SuccessCallback callback) {
  std::move(callback).Run(/*success=*/false);
}

void LumenHoldingSpaceClient::PinFiles(
    const std::vector<base::FilePath>& file_paths) {}

void LumenHoldingSpaceClient::PinItems(
    const std::vector<const ash::HoldingSpaceItem*>& items) {}

void LumenHoldingSpaceClient::RefreshSuggestions() {}

void LumenHoldingSpaceClient::RemoveSuggestions(
    const std::vector<base::FilePath>& absolute_file_paths) {}

void LumenHoldingSpaceClient::ShowItemInFolder(
    const ash::HoldingSpaceItem& item,
    SuccessCallback callback) {
  std::move(callback).Run(/*success=*/false);
}

void LumenHoldingSpaceClient::UnpinItems(
    const std::vector<const ash::HoldingSpaceItem*>& items) {}

}  // namespace kibaos
