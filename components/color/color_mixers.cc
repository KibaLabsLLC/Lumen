// Copyright 2023 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/color/color_mixers.h"

#include "build/build_config.h"
#include "components/fullscreen_control/color_mixer.h"

namespace color {

void AddComponentsColorMixers(ui::ColorProvider* provider,
                              const ui::ColorProviderKey& key) {
#if defined(TOOLKIT_VIEWS)
  fullscreen::AddColorMixer(provider, key);
#endif
}

}  // namespace color
