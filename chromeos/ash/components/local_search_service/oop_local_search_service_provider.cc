// Copyright 2020 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chromeos/ash/components/local_search_service/oop_local_search_service_provider.h"

#include "chromeos/ash/components/local_search_service/public/mojom/local_search_service.mojom.h"

namespace ash::local_search_service {

OopLocalSearchServiceProvider::OopLocalSearchServiceProvider() {
  LocalSearchServiceProvider::Set(this);
}

OopLocalSearchServiceProvider::~OopLocalSearchServiceProvider() {
  LocalSearchServiceProvider::Set(nullptr);
}

void OopLocalSearchServiceProvider::BindLocalSearchService(
    mojo::PendingReceiver<mojom::LocalSearchService> receiver) {
  // There is no service process host without content/. Closing the receiver
  // disconnects the caller.
}

}  // namespace ash::local_search_service
