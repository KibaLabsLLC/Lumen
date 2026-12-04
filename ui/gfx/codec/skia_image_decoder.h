// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef UI_GFX_CODEC_SKIA_IMAGE_DECODER_H_
#define UI_GFX_CODEC_SKIA_IMAGE_DECODER_H_

#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "base/containers/span.h"
#include "base/time/time.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/codec/codec_export.h"
#include "ui/gfx/geometry/size.h"

namespace gfx {

// One frame of an animated image, with the time it is shown for.
struct CODEC_EXPORT DecodedImageFrame {
  SkBitmap bitmap;
  base::TimeDelta duration;
};

// Decodes `encoded_data` with Skia's format-agnostic codec, which understands
// the formats Chromium ships in its Skia build (PNG, JPEG, WebP, GIF, ICO and
// BMP). Images that carry several sizes (ICO) or frames (GIF) yield the frame
// whose size is closest to `desired_frame_size`; an empty `desired_frame_size`
// selects the first frame.
//
// When the decoded image would exceed `max_size_in_bytes`, it is halved
// successively if `shrink_to_fit` is set, and rejected otherwise. Pass zero for
// `max_size_in_bytes` to disable the limit.
//
// Returns an empty bitmap when the data cannot be decoded.
CODEC_EXPORT SkBitmap DecodeImageWithSkia(
    base::span<const uint8_t> encoded_data,
    const Size& desired_frame_size,
    bool shrink_to_fit,
    size_t max_size_in_bytes);

// Decodes every frame of an animated image along with its duration. `max_size_in_bytes`
// bounds the size of the whole animation, and is split evenly between frames.
// Returns an empty vector when the data holds no decodable frame, or when a
// frame exceeds its budget and `shrink_to_fit` is not set.
CODEC_EXPORT std::vector<DecodedImageFrame> DecodeAnimationWithSkia(
    base::span<const uint8_t> encoded_data,
    bool shrink_to_fit,
    size_t max_size_in_bytes);

}  // namespace gfx

#endif  // UI_GFX_CODEC_SKIA_IMAGE_DECODER_H_
