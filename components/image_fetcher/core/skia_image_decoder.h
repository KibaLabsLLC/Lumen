// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_IMAGE_FETCHER_CORE_SKIA_IMAGE_DECODER_H_
#define COMPONENTS_IMAGE_FETCHER_CORE_SKIA_IMAGE_DECODER_H_

#include "components/image_fetcher/core/image_decoder.h"

namespace image_fetcher {

// Decodes fetched images with Skia, off the calling thread. This replaces the
// data decoder service: images no longer need to cross a process boundary to be
// decoded.
class SkiaImageDecoder : public ImageDecoder {
 public:
  SkiaImageDecoder();
  ~SkiaImageDecoder() override;

  SkiaImageDecoder(const SkiaImageDecoder&) = delete;
  SkiaImageDecoder& operator=(const SkiaImageDecoder&) = delete;

  // ImageDecoder:
  void DecodeImage(ImageData image_data,
                   const gfx::Size& desired_image_frame_size,
                   ImageDecodedCallback callback) override;
};

}  // namespace image_fetcher

#endif  // COMPONENTS_IMAGE_FETCHER_CORE_SKIA_IMAGE_DECODER_H_
