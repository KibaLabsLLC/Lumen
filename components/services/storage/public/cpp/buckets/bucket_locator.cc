// Copyright 2021 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/services/storage/public/cpp/buckets/bucket_locator.h"

namespace storage {

BucketLocator::BucketLocator(BucketId id, bool is_default)
    : id(std::move(id)), is_default(is_default) {}

BucketLocator::BucketLocator() = default;
BucketLocator::~BucketLocator() = default;

BucketLocator::BucketLocator(const BucketLocator&) = default;
BucketLocator::BucketLocator(BucketLocator&&) noexcept = default;
BucketLocator& BucketLocator::operator=(const BucketLocator&) = default;
BucketLocator& BucketLocator::operator=(BucketLocator&&) noexcept = default;

bool BucketLocator::IsEquivalentTo(const BucketLocator& other) const {
  return *this == other || (this->is_default && other.is_default);
}

bool CompareBucketLocators::operator()(const BucketLocator& a,
                                       const BucketLocator& b) const {
  // In this custom comparator, we make default buckets match regardless
  // of ID as the ID can be blank for a default bucket.
  if (a.IsEquivalentTo(b))
    return false;

  // The normal operator< doesn't work here because it doesn't maintain a
  // strict weak ordering.
  return std::tie(a.is_default, a.id) < std::tie(b.is_default, b.id);
}

}  // namespace storage
