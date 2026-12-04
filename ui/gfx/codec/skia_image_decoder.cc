// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ui/gfx/codec/skia_image_decoder.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <memory>
#include <utility>

#include "skia/ext/image_operations.h"
#include "third_party/skia/include/codec/SkCodec.h"
#include "third_party/skia/include/core/SkAlphaType.h"
#include "third_party/skia/include/core/SkColorType.h"
#include "third_party/skia/include/core/SkImageInfo.h"
#include "third_party/skia/include/core/SkStream.h"

namespace gfx {

namespace {

// Upper bound on the frames inspected when looking for the one closest to a
// requested size. Multi-size ICO files carry at most a handful of images; the
// bound keeps hostile input from turning one decode into thousands.
constexpr int kMaxInspectedFrames = 32;

std::unique_ptr<SkCodec> CreateCodec(base::span<const uint8_t> encoded_data) {
  if (encoded_data.empty()) {
    return nullptr;
  }
  auto stream = std::make_unique<SkMemoryStream>(encoded_data.data(),
                                                 encoded_data.size(),
                                                 /*copyData=*/false);
  SkCodec::Result result = SkCodec::kInvalidInput;
  std::unique_ptr<SkCodec> codec =
      SkCodec::MakeFromStream(std::move(stream), &result);
  if (result != SkCodec::kSuccess) {
    return nullptr;
  }
  return codec;
}

SkImageInfo GetN32ImageInfo(const SkCodec& codec) {
  SkImageInfo info = codec.getInfo().makeColorType(kN32_SkColorType);
  if (info.alphaType() == kUnpremul_SkAlphaType) {
    info = info.makeAlphaType(kPremul_SkAlphaType);
  }
  return info;
}

// Decodes one frame into a freshly allocated bitmap. `prior_frame` is the index
// of the frame whose pixels `bitmap` already holds for animated formats that
// composite each frame onto the previous one; pass `SkCodec::kNoFrame` to decode
// a frame on its own.
SkBitmap DecodeFrame(SkCodec* codec,
                     int frame_index,
                     int prior_frame,
                     const SkImageInfo& info) {
  SkBitmap bitmap;
  if (!bitmap.tryAllocPixels(info)) {
    return SkBitmap();
  }
  SkCodec::Options options;
  options.fFrameIndex = frame_index;
  options.fPriorFrame = prior_frame;
  if (codec->getPixels(info, bitmap.getPixels(), bitmap.rowBytes(), &options) !=
      SkCodec::kSuccess) {
    return SkBitmap();
  }
  return bitmap;
}

// Enforces `max_size_in_bytes` on a decoded bitmap, halving it while
// `shrink_to_fit` is set and rejecting it otherwise. Returns an empty bitmap
// when the image does not fit.
SkBitmap FitToSizeBudget(SkBitmap bitmap,
                         bool shrink_to_fit,
                         size_t max_size_in_bytes) {
  if (max_size_in_bytes == 0) {
    return bitmap;
  }
  int halves = 0;
  while (bitmap.computeByteSize() > (max_size_in_bytes >> (2 * halves))) {
    ++halves;
    if (bitmap.width() >> halves == 0 || bitmap.height() >> halves == 0) {
      return SkBitmap();
    }
  }
  if (halves == 0) {
    return bitmap;
  }
  if (!shrink_to_fit) {
    return SkBitmap();
  }
  return skia::ImageOperations::Resize(
      bitmap, skia::ImageOperations::RESIZE_LANCZOS3,
      bitmap.width() >> halves, bitmap.height() >> halves);
}

}  // namespace

SkBitmap DecodeImageWithSkia(base::span<const uint8_t> encoded_data,
                             const Size& desired_frame_size,
                             bool shrink_to_fit,
                             size_t max_size_in_bytes) {
  std::unique_ptr<SkCodec> codec = CreateCodec(encoded_data);
  if (!codec) {
    return SkBitmap();
  }

  const SkImageInfo info = GetN32ImageInfo(*codec);
  int frame_index = 0;
  const int frame_count = codec->getFrameCount();
  if (frame_count > 1 && !desired_frame_size.IsEmpty()) {
    // Multi-size formats (ICO) do not report per-frame dimensions, so the frame
    // is chosen by decoding candidates and comparing what comes out.
    const int candidates = std::min(frame_count, kMaxInspectedFrames);
    int best_distance = std::numeric_limits<int>::max();
    for (int i = 0; i < candidates; ++i) {
      const SkBitmap candidate =
          DecodeFrame(codec.get(), i, SkCodec::kNoFrame, info);
      if (candidate.drawsNothing()) {
        continue;
      }
      const int distance =
          std::abs(candidate.width() - desired_frame_size.width()) +
          std::abs(candidate.height() - desired_frame_size.height());
      if (distance < best_distance) {
        best_distance = distance;
        frame_index = i;
        if (distance == 0) {
          break;
        }
      }
    }
  }

  SkBitmap bitmap =
      DecodeFrame(codec.get(), frame_index, SkCodec::kNoFrame, info);
  if (bitmap.drawsNothing()) {
    return SkBitmap();
  }
  return FitToSizeBudget(std::move(bitmap), shrink_to_fit, max_size_in_bytes);
}

std::vector<DecodedImageFrame> DecodeAnimationWithSkia(
    base::span<const uint8_t> encoded_data,
    bool shrink_to_fit,
    size_t max_size_in_bytes) {
  std::vector<DecodedImageFrame> frames;
  std::unique_ptr<SkCodec> codec = CreateCodec(encoded_data);
  if (!codec) {
    return frames;
  }

  const int frame_count = codec->getFrameCount();
  if (frame_count <= 0) {
    return frames;
  }

  const SkImageInfo info = GetN32ImageInfo(*codec);
  const size_t frame_budget =
      max_size_in_bytes == 0 ? 0 : max_size_in_bytes / frame_count;

  // Animated frames composite onto their predecessor, so they are decoded in
  // order with the previous frame as the prior frame.
  int prior_frame = SkCodec::kNoFrame;
  for (int i = 0; i < frame_count; ++i) {
    SkBitmap frame_bitmap = DecodeFrame(codec.get(), i, prior_frame, info);
    if (frame_bitmap.drawsNothing()) {
      frames.clear();
      return frames;
    }
    prior_frame = i;

    frame_bitmap = FitToSizeBudget(std::move(frame_bitmap), shrink_to_fit,
                                   frame_budget);
    if (frame_bitmap.drawsNothing()) {
      // One frame did not fit; do not return a partially decoded animation.
      frames.clear();
      return frames;
    }

    SkCodec::FrameInfo frame_info;
    const base::TimeDelta duration =
        codec->getFrameInfo(i, &frame_info)
            ? base::Milliseconds(frame_info.fDuration)
            : base::TimeDelta();
    frames.push_back({std::move(frame_bitmap), duration});
  }
  return frames;
}

}  // namespace gfx
