// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_ICU_DATA_H_
#define LUMEN_ICU_DATA_H_

#include <stdint.h>

#include "base/containers/span.h"

namespace kibaos {

// The ICU data tables the build links into the LDE binary.
//
// Chrome reads them from icudtl.dat, which it ships next to the binary. LDE
// carries them itself: lumen/BUILD.gn turns the data file into one assembler
// .incbin and merges it into the executable, so a session needs no data file.
//
// Returns an empty span when the build found no data file. The caller then
// falls back to base::i18n::InitializeICU(), which loads icudtl.dat.
base::span<const uint8_t> EmbeddedIcuData();

}  // namespace kibaos

#endif  // LUMEN_ICU_DATA_H_
