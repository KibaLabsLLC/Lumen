// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_wallpaper_controller_client.h"

#include <utility>

#include "components/account_id/account_id.h"

namespace kibaos {

LumenWallpaperControllerClient::LumenWallpaperControllerClient() = default;

LumenWallpaperControllerClient::~LumenWallpaperControllerClient() = default;

void LumenWallpaperControllerClient::OpenWallpaperPicker() {}

void LumenWallpaperControllerClient::FetchDailyRefreshWallpaper(
    const std::string& collection_id,
    DailyWallpaperUrlFetchedCallback callback) {
  std::move(callback).Run(/*success=*/false, ash::OnlineWallpaperImage());
}

void LumenWallpaperControllerClient::GetFilesId(
    const AccountId& account_id,
    base::OnceCallback<void(const std::string&)> files_id_callback) const {
  // A non-empty id lets Ash finish its wallpaper-removal path and always run
  // the callback; LDE has no per-user custom wallpaper files to delete.
  std::string files_id = account_id.GetUserEmail();
  if (files_id.empty()) {
    files_id = "kibaos";
  }
  std::move(files_id_callback).Run(files_id);
}

void LumenWallpaperControllerClient::FetchImagesForCollection(
    const std::string& collection_id,
    FetchImagesForCollectionCallback callback) {
  std::move(callback).Run(/*success=*/false,
                          std::vector<ash::OnlineWallpaperImage>());
}

void LumenWallpaperControllerClient::FetchGooglePhotosPhoto(
    const AccountId& account_id,
    const std::string& id,
    FetchGooglePhotosPhotoCallback callback) {
  std::move(callback).Run(std::nullopt, /*success=*/false);
}

void LumenWallpaperControllerClient::FetchDailyGooglePhotosPhoto(
    const AccountId& account_id,
    const std::string& album_id,
    FetchGooglePhotosPhotoCallback callback) {
  std::move(callback).Run(std::nullopt, /*success=*/false);
}

void LumenWallpaperControllerClient::FetchGooglePhotosAccessToken(
    const AccountId& account_id,
    FetchGooglePhotosAccessTokenCallback callback) {
  std::move(callback).Run(std::nullopt);
}

}  // namespace kibaos
