// Copyright 2015 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/zoom/page_zoom.h"

#include <stddef.h>

#include <algorithm>
#include <vector>

#include "components/zoom/page_zoom_constants.h"

namespace {

enum PageZoomValueType {
  PAGE_ZOOM_VALUE_TYPE_FACTOR,
  PAGE_ZOOM_VALUE_TYPE_LEVEL,
};

std::vector<double> PresetZoomValues(PageZoomValueType value_type,
                                     double custom_value) {
  // Generate a vector of zoom values from an array of known preset
  // factors. The values in zoom::kPresetBrowserZoomFactors will already be
  // in sorted order.
  std::vector<double> zoom_values;
  zoom_values.reserve(zoom::kPresetBrowserZoomFactors.size());
  bool found_custom = false;
  for (double zoom_value : zoom::kPresetBrowserZoomFactors) {
    if (value_type == PAGE_ZOOM_VALUE_TYPE_LEVEL)
      zoom_value = zoom::ZoomFactorToZoomLevel(zoom_value);
    if (zoom::ZoomValuesEqual(zoom_value, custom_value)) {
      found_custom = true;
    }
    zoom_values.push_back(zoom_value);
  }
  // If the preset array did not contain the custom value, insert the value
  // while preserving the ordering.
  double min = zoom_values.front();
  double max = zoom_values.back();
  if (!found_custom && custom_value > min && custom_value < max) {
    zoom_values.insert(
        std::upper_bound(zoom_values.begin(), zoom_values.end(), custom_value),
        custom_value);
  }
  return zoom_values;
}

}  // namespace anonymous

namespace zoom {

// static
std::vector<double> PageZoom::PresetZoomFactors(double custom_factor) {
  return PresetZoomValues(PAGE_ZOOM_VALUE_TYPE_FACTOR, custom_factor);
}

// static
std::vector<double> PageZoom::PresetZoomLevels(double custom_level) {
  return PresetZoomValues(PAGE_ZOOM_VALUE_TYPE_LEVEL, custom_level);
}

}  // namespace zoom
