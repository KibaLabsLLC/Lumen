// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/image_fetcher/core/skia_image_decoder.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/task/thread_pool.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/codec/skia_image_decoder.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/image/image_skia.h"

namespace image_fetcher {

namespace {

// Same budget the data decoder service used to apply to decoded images.
constexpr size_t kMaxImageSizeInBytes = 128u * 1024u * 1024u;

gfx::Image DecodeToImage(ImageData image_data,
                         const gfx::Size& desired_image_frame_size) {
  const SkBitmap bitmap = gfx::DecodeImageWithSkia(
      base::span(*image_data), desired_image_frame_size,
      /*shrink_to_fit=*/true, kMaxImageSizeInBytes);
  gfx::ImageSkia image_skia = gfx::ImageSkia::CreateFrom1xBitmap(bitmap);
  if (image_skia.isNull()) {
    return gfx::Image();
  }
  image_skia.MakeThreadSafe();
  return gfx::Image(image_skia);
}

}  // namespace

SkiaImageDecoder::SkiaImageDecoder() = default;

SkiaImageDecoder::~SkiaImageDecoder() = default;

void SkiaImageDecoder::DecodeImage(ImageData image_data,
                                   const gfx::Size& desired_image_frame_size,
                                   ImageDecodedCallback callback) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(&DecodeToImage, std::move(image_data),
                     desired_image_frame_size),
      std::move(callback));
}

}  // namespace image_fetcher
