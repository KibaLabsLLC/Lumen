// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/dynamic_island/dynamic_island_model.h"

#include <utility>

namespace ash {

DynamicIslandModel::DynamicIslandModel() = default;

DynamicIslandModel::~DynamicIslandModel() = default;

void DynamicIslandModel::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void DynamicIslandModel::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

void DynamicIslandModel::ShowActivity(DynamicIslandActivity activity) {
  activity_ = std::move(activity);
  // A duration of zero would leave the island up until the next activity, so
  // keep a small floor instead.
  const base::TimeDelta duration =
      activity_->duration.is_positive() ? activity_->duration
                                        : base::Milliseconds(500);
  expiry_timer_.Start(FROM_HERE, duration, this, &DynamicIslandModel::OnExpired);

  for (Observer& observer : observers_) {
    observer.OnIslandActivityChanged();
  }
}

void DynamicIslandModel::Reset() {
  if (!activity_) {
    return;
  }
  activity_.reset();
  expiry_timer_.Stop();
  for (Observer& observer : observers_) {
    observer.OnIslandActivityEnded();
  }
}

void DynamicIslandModel::OnExpired() {
  const bool had_activity = activity_.has_value();
  activity_.reset();
  if (!had_activity) {
    return;
  }
  for (Observer& observer : observers_) {
    observer.OnIslandActivityEnded();
  }
}

}  // namespace ash
