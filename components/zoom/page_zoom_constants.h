// Copyright 2015 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_ZOOM_PAGE_ZOOM_CONSTANTS_H_
#define COMPONENTS_ZOOM_PAGE_ZOOM_CONSTANTS_H_

#include <stddef.h>

#include <array>
#include <cmath>
#include <string>

#include "build/build_config.h"

namespace zoom {

// The preset browser zoom factors, smallest first. A factor of 1.0 is 100%.
inline constexpr std::array<double, 17> kPresetBrowserZoomFactors = {
    0.25, 1 / 3.0, 0.5, 2 / 3.0, 0.75, 0.8, 0.9, 1.0, 1.1,
    1.25, 1.5,     1.75, 2.0,     2.5,  3.0, 4.0, 5.0};

// The minimum and maximum amount of page zoom that is possible, independent of
// other factors such as device scale and page scale (pinch).
#if BUILDFLAG(IS_ANDROID)
inline constexpr double kMinimumBrowserZoomFactor = 0.425;
inline constexpr double kMaximumBrowserZoomFactor = 6.0;
#else
inline constexpr double kMinimumBrowserZoomFactor = 0.25;
inline constexpr double kMaximumBrowserZoomFactor = 5.0;
#endif

// Every zoom level step changes the factor by 20%.
inline double ZoomLevelToZoomFactor(double zoom_level) {
  return std::pow(1.2, zoom_level);
}

inline double ZoomFactorToZoomLevel(double zoom_factor) {
  return std::log(zoom_factor) / std::log(1.2);
}

// Compares two zoom values. Converting between factors and levels loses
// precision, so this uses a small epsilon instead of exact equality.
inline bool ZoomValuesEqual(double value_a, double value_b) {
  return std::fabs(value_a - value_b) <= 0.001;
}

std::string GetPresetZoomFactorsAsJSON();

}  // namespace zoom

#endif  // COMPONENTS_ZOOM_PAGE_ZOOM_CONSTANTS_H_
