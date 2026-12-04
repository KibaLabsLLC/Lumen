// Copyright 2016 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_IMAGE_FETCHER_CORE_IMAGE_DECODER_H_
#define COMPONENTS_IMAGE_FETCHER_CORE_IMAGE_DECODER_H_

#include <string>

#include "base/functional/callback_forward.h"
#include "components/image_fetcher/core/image_fetcher_types.h"

namespace gfx {
class Image;
class Size;
}  // namespace gfx

namespace image_fetcher {

using ImageDecodedCallback = base::OnceCallback<void(const gfx::Image&)>;

// ImageDecoder defines the common interface for decoding images. This is
// expected to process untrusted input from the web so implementations must be
// sure to decode safely.
class ImageDecoder {
 public:
  ImageDecoder() = default;

  ImageDecoder(const ImageDecoder&) = delete;
  ImageDecoder& operator=(const ImageDecoder&) = delete;

  virtual ~ImageDecoder() = default;

  // Decodes the passed `image_data` and runs the given callback. The callback
  // is run even if decoding the image fails. In case an error occurred during
  // decoding the image an empty image is passed to the callback.
  // For images with multiple frames (e.g. ico files), a frame with a size as
  // close as possible to `desired_image_frame_size` is chosen (tries to take
  // one in larger size if there's no precise match). Passing gfx::Size() as
  // `desired_image_frame_size` is also supported and will result in choosing
  // the smallest available size.
  // `image_data` must be non-null. Implementations may retain it while
  // decoding.
  virtual void DecodeImage(ImageData image_data,
                           const gfx::Size& desired_image_frame_size,
                           ImageDecodedCallback callback) = 0;

  // Copies string data into a shared buffer for callers that do not already
  // have one. Empty strings are passed through as empty, non-null buffers.
  void DecodeImageFromString(const std::string& image_data,
                             const gfx::Size& desired_image_frame_size,
                             ImageDecodedCallback callback);
};

}  // namespace image_fetcher

#endif  // COMPONENTS_IMAGE_FETCHER_CORE_IMAGE_DECODER_H_
