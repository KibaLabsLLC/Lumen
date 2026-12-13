// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/icu_data.h"

#include <stddef.h>
#include <stdint.h>

// The two symbols that lumen/tools/gen_icu_data_asm.py writes. The data sits
// between them, so the size needs no generated header: it is the distance.
extern "C" const uint8_t lde_icu_data[];
extern "C" const uint8_t lde_icu_data_end[];

namespace kibaos {

base::span<const uint8_t> EmbeddedIcuData() {
  const size_t size = static_cast<size_t>(lde_icu_data_end - lde_icu_data);
  return base::span<const uint8_t>(lde_icu_data, size);
}

}  // namespace kibaos
