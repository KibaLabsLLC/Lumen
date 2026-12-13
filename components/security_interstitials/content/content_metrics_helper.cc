// Copyright 2015 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/security_interstitials/content/content_metrics_helper.h"

#include <memory>

#include "components/history/core/browser/history_service.h"

ContentMetricsHelper::ContentMetricsHelper(
    history::HistoryService* history_service,
    const GURL& request_url,
    const security_interstitials::MetricsHelper::ReportDetails settings)
    : security_interstitials::MetricsHelper(request_url,
                                            settings,
                                            history_service) {}

ContentMetricsHelper::~ContentMetricsHelper() = default;

void ContentMetricsHelper::RecordExtraShutdownMetrics() {
}
