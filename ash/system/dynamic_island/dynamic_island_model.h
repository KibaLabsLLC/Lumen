// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_MODEL_H_
#define ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_MODEL_H_

#include <optional>
#include <string>

#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/time/time.h"
#include "base/timer/timer.h"

namespace ash {

// One short activity for the dynamic island: the text the island shows while it
// is expanded, and how long it stays up before it folds back to the pill.
//
// The text is already localized by the source, so the model has no strings of
// its own and can be fed by anything: volume, a timer, media, a download.
struct DynamicIslandActivity {
  std::u16string text;
  base::TimeDelta duration = base::Seconds(3);
};

// The event feed of the dynamic island.
//
// Sources call ShowActivity() and the island shows the newest one. A new
// activity replaces the current one and restarts its timer, so a burst of
// changes (a volume drag, for example) reads as one continuous activity that
// ends when the last change is over.
//
// The model owns the timer, not the widget, so an activity has the same life
// whether or not the island is on screen.
class DynamicIslandModel {
 public:
  class Observer : public base::CheckedObserver {
   public:
    // A new activity arrived, or the text of the current one changed.
    virtual void OnIslandActivityChanged() {}
    // The activity expired or Reset() was called. There is no activity now.
    virtual void OnIslandActivityEnded() {}

   protected:
    ~Observer() override = default;
  };

  DynamicIslandModel();
  DynamicIslandModel(const DynamicIslandModel&) = delete;
  DynamicIslandModel& operator=(const DynamicIslandModel&) = delete;
  ~DynamicIslandModel();

  void AddObserver(Observer* observer);
  void RemoveObserver(Observer* observer);

  // Shows |activity| now and keeps it up for its duration.
  void ShowActivity(DynamicIslandActivity activity);

  // Drops the current activity now, for example when the island is hidden.
  void Reset();

  bool has_activity() const { return activity_.has_value(); }
  // Only valid when has_activity() is true.
  const DynamicIslandActivity& activity() const { return *activity_; }

 private:
  void OnExpired();

  std::optional<DynamicIslandActivity> activity_;
  base::OneShotTimer expiry_timer_;
  base::ObserverList<Observer> observers_;
};

}  // namespace ash

#endif  // ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_MODEL_H_
