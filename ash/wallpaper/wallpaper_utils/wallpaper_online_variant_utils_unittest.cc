// Copyright 2023 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/wallpaper/wallpaper_utils/wallpaper_online_variant_utils.h"

#include <vector>

#include "ash/public/cpp/schedule_enums.h"
#include "ash/public/cpp/wallpaper/online_wallpaper_variant.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace ash {

namespace {

TEST(WallpaperOnlineVariantUtilsTest, FirstValidVariant) {
  const OnlineWallpaperVariant dark_variant =
      OnlineWallpaperVariant(1, GURL("http://example.com/1"),
                             OnlineWallpaperImageType::kDarkMode);
  const OnlineWallpaperVariant light_variant =
      OnlineWallpaperVariant(2, GURL("http://example.com/2"),
                             OnlineWallpaperImageType::kLightMode);
  const OnlineWallpaperVariant morning_variant =
      OnlineWallpaperVariant(3, GURL("http://example.com/3"),
                             OnlineWallpaperImageType::kMorningMode);
  const OnlineWallpaperVariant late_afternoon_variant = OnlineWallpaperVariant(
      4, GURL("http://example.com/4"),
      OnlineWallpaperImageType::kLateAfternoonMode);

  std::vector<OnlineWallpaperVariant> variants = {
      light_variant, dark_variant, morning_variant, late_afternoon_variant};
  EXPECT_EQ(morning_variant,
            *FirstValidVariant(variants, ScheduleCheckpoint::kMorning));
  // For time of day wallpapers, morning variant is used for light mode.
  EXPECT_EQ(morning_variant,
            *FirstValidVariant(variants, ScheduleCheckpoint::kDisabled));
  EXPECT_EQ(dark_variant,
            *FirstValidVariant(variants, ScheduleCheckpoint::kEnabled));
}

TEST(WallpaperOnlineVariantUtilsTest, IsSuitableOnlineWallpaperVariant) {
  const std::map<ScheduleCheckpoint, OnlineWallpaperImageType>
      expected_mapping = {
          {ScheduleCheckpoint::kSunrise,
           OnlineWallpaperImageType::kLightMode},
          {ScheduleCheckpoint::kMorning,
           OnlineWallpaperImageType::kMorningMode},
          {ScheduleCheckpoint::kLateAfternoon,
           OnlineWallpaperImageType::kLateAfternoonMode},
          {ScheduleCheckpoint::kSunset,
           OnlineWallpaperImageType::kDarkMode}};

  for (const auto& mapping_pair : expected_mapping) {
    const OnlineWallpaperVariant variant = OnlineWallpaperVariant(
        1, GURL("http://example.com"), mapping_pair.second);
    EXPECT_TRUE(IsSuitableOnlineWallpaperVariant(variant, mapping_pair.first));
  }
}

TEST(WallpaperOnlineVariantUtilsTest,
     IsSuitableOnlineWallpaperVariant_PreviewType) {
  const std::map<ScheduleCheckpoint, OnlineWallpaperImageType>
      expected_mapping = {{ScheduleCheckpoint::kSunrise,
                           OnlineWallpaperImageType::kPreviewMode},
                          {ScheduleCheckpoint::kMorning,
                           OnlineWallpaperImageType::kPreviewMode},
                          {ScheduleCheckpoint::kLateAfternoon,
                           OnlineWallpaperImageType::kPreviewMode},
                          {ScheduleCheckpoint::kSunset,
                           OnlineWallpaperImageType::kPreviewMode},
                          {ScheduleCheckpoint::kDisabled,
                           OnlineWallpaperImageType::kPreviewMode},
                          {ScheduleCheckpoint::kEnabled,
                           OnlineWallpaperImageType::kPreviewMode}};

  for (const auto& mapping_pair : expected_mapping) {
    const OnlineWallpaperVariant variant = OnlineWallpaperVariant(
        1, GURL("http://example.com"), mapping_pair.second);
    EXPECT_FALSE(IsSuitableOnlineWallpaperVariant(variant, mapping_pair.first));
  }
}

TEST(WallpaperOnlineVariantUtilsTest,
     IsSuitableOnlineWallpaperVariant_MatchSubType) {
  const std::map<ScheduleCheckpoint, OnlineWallpaperImageType>
      expected_mapping = {{ScheduleCheckpoint::kSunrise,
                           OnlineWallpaperImageType::kLightMode},
                          {ScheduleCheckpoint::kMorning,
                           OnlineWallpaperImageType::kLightMode},
                          {ScheduleCheckpoint::kLateAfternoon,
                           OnlineWallpaperImageType::kLightMode},
                          {ScheduleCheckpoint::kSunset,
                           OnlineWallpaperImageType::kDarkMode},
                          {ScheduleCheckpoint::kDisabled,
                           OnlineWallpaperImageType::kLightMode},
                          {ScheduleCheckpoint::kEnabled,
                           OnlineWallpaperImageType::kDarkMode}};

  for (const auto& mapping_pair : expected_mapping) {
    const OnlineWallpaperVariant variant = OnlineWallpaperVariant(
        1, GURL("http://example.com"), mapping_pair.second);
    EXPECT_TRUE(IsSuitableOnlineWallpaperVariant(variant, mapping_pair.first));
  }
}

}  // namespace

}  // namespace ash
