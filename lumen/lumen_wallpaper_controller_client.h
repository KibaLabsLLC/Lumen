// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_WALLPAPER_CONTROLLER_CLIENT_H_
#define LUMEN_LUMEN_WALLPAPER_CONTROLLER_CLIENT_H_

#include <optional>
#include <string>
#include <vector>

#include "ash/public/cpp/wallpaper/wallpaper_controller_client.h"

namespace kibaos {

// Minimal Ash wallpaper client for LDE. Ash expects an embedder client for
// wallpaper removal and online wallpaper fetches. LDE has no browser process
// and no online wallpaper service, so this client declines those requests and
// reports no files to remove.
class LumenWallpaperControllerClient
    : public ash::WallpaperControllerClient {
 public:
  LumenWallpaperControllerClient();

  LumenWallpaperControllerClient(const LumenWallpaperControllerClient&) = delete;
  LumenWallpaperControllerClient& operator=(
      const LumenWallpaperControllerClient&) = delete;

  ~LumenWallpaperControllerClient() override;

  // ash::WallpaperControllerClient:
  void OpenWallpaperPicker() override;
  void FetchDailyRefreshWallpaper(
      const std::string& collection_id,
      DailyWallpaperUrlFetchedCallback callback) override;
  void GetFilesId(
      const AccountId& account_id,
      base::OnceCallback<void(const std::string&)> files_id_callback)
      const override;
  void FetchImagesForCollection(
      const std::string& collection_id,
      FetchImagesForCollectionCallback callback) override;
  void FetchGooglePhotosPhoto(
      const AccountId& account_id,
      const std::string& id,
      FetchGooglePhotosPhotoCallback callback) override;
  void FetchDailyGooglePhotosPhoto(
      const AccountId& account_id,
      const std::string& album_id,
      FetchGooglePhotosPhotoCallback callback) override;
  void FetchGooglePhotosAccessToken(
      const AccountId& account_id,
      FetchGooglePhotosAccessTokenCallback callback) override;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_WALLPAPER_CONTROLLER_CLIENT_H_
