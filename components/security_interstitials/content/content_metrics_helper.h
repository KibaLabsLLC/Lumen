// Copyright 2015 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_SECURITY_INTERSTITIALS_CONTENT_CONTENT_METRICS_HELPER_H_
#define COMPONENTS_SECURITY_INTERSTITIALS_CONTENT_CONTENT_METRICS_HELPER_H_

#include "components/security_interstitials/core/metrics_helper.h"
#include "url/gurl.h"

namespace history {
class HistoryService;
}

// This class adds the metrics of an interstitial to
// `security_interstitials::MetricsHelper`.
class ContentMetricsHelper : public security_interstitials::MetricsHelper {
 public:
  ContentMetricsHelper(
      history::HistoryService* history_service,
      const GURL& url,
      const security_interstitials::MetricsHelper::ReportDetails settings);

  ContentMetricsHelper(const ContentMetricsHelper&) = delete;
  ContentMetricsHelper& operator=(const ContentMetricsHelper&) = delete;

  ~ContentMetricsHelper() override;

 protected:
  // security_interstitials::MetricsHelper methods:
  void RecordExtraShutdownMetrics() override;

 private:
};

#endif  // COMPONENTS_SECURITY_INTERSTITIALS_CONTENT_CONTENT_METRICS_HELPER_H_
