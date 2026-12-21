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
  // The two symbols are separate arrays, so subtract their addresses as
  // integers instead of subtracting pointers to different objects.
  const uintptr_t begin = reinterpret_cast<uintptr_t>(lde_icu_data);
  const uintptr_t end = reinterpret_cast<uintptr_t>(lde_icu_data_end);
  const size_t size = end >= begin ? static_cast<size_t>(end - begin) : 0;
  return base::span<const uint8_t>(lde_icu_data, size);
}

}  // namespace kibaos
