// Copyright 2019 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "pdf/pdfium/pdfium_font_linux.h"

#include "third_party/pdfium/public/fpdf_sysfontinfo.h"

namespace chrome_pdf {

void InitializeLinuxFontMapper() {
  // The system font mapper read font files through Blink's font service. That
  // service is gone, so PDFium gets no system fonts and falls back to its own.
  FPDF_SetSystemFontInfo(nullptr);
}

}  // namespace chrome_pdf
