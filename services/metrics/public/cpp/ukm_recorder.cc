// Copyright 2017 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "services/metrics/public/cpp/ukm_recorder.h"

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "build/build_config.h"
#include "services/metrics/public/cpp/delegating_ukm_recorder.h"
#include "services/metrics/public/cpp/ukm_entry_builder.h"
#include "services/metrics/public/cpp/ukm_source_id.h"

namespace ukm {

BASE_FEATURE(kUkmFeature, "Ukm", base::FEATURE_ENABLED_BY_DEFAULT);

BASE_FEATURE(kUkmReduceAddEntryIPC, base::FEATURE_DISABLED_BY_DEFAULT);

UkmRecorder::UkmRecorder() = default;

UkmRecorder::~UkmRecorder() = default;

// static
UkmRecorder* UkmRecorder::Get() {
  // Note that SourceUrlRecorderWebContentsObserver assumes that
  // DelegatingUkmRecorder::Get() is the canonical UkmRecorder instance. If this
  // changes, SourceUrlRecorderWebContentsObserver should be updated to match.
  return DelegatingUkmRecorder::Get();
}

// static
ukm::SourceId UkmRecorder::GetNewSourceID() {
  return AssignNewSourceId();
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForWebIdentityFromScope(
    base::PassKey<login_detection::IdentityProviderMetrics>,
    const GURL& provider_url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(provider_url,
                                               SourceIdType::WEB_IDENTITY_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForRedirectUrl(
    base::PassKey<extensions::declarative_net_request::RulesetManager>,
    const GURL& redirect_url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(redirect_url,
                                               SourceIdType::REDIRECT_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForRedirectUrl(
    base::PassKey<extensions::TabsUpdateFunction>,
    const GURL& redirect_url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(redirect_url,
                                               SourceIdType::REDIRECT_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForChromeOSWebsiteURL(
    base::PassKey<apps::WebsiteMetrics>,
    const GURL& redirect_url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(
      redirect_url, SourceIdType::CHROMEOS_WEBSITE_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForIwaUrl(
    base::PassKey<IwaSourceUrlRecorder>,
    const GURL& iwa_url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(iwa_url,
                                               SourceIdType::IWA_BUNDLE_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForExtensionUrl(
    base::PassKey<extensions::ManifestV2Handler>,
    const GURL& extension_url) {
  // UkmRecorderImpl will verify the extension URL (and the corresponding
  // extension) prior to emitting the record.
  return UkmRecorder::GetSourceIdFromScopeImpl(extension_url,
                                               SourceIdType::EXTENSION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForExtensionUrl(
    base::PassKey<extensions::ExtensionContextMenuModel>,
    const GURL& extension_url) {
  // UkmRecorderImpl will verify the extension URL (and the corresponding
  // extension) prior to emitting the record.
  return UkmRecorder::GetSourceIdFromScopeImpl(extension_url,
                                               SourceIdType::EXTENSION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForExtensionUrl(
    base::PassKey<extensions::MetricsPrivateRecordExtensionUsageUkmFunction>,
    const GURL& extension_url) {
  // UkmRecorderImpl will verify the extension URL (and the corresponding
  // extension) prior to emitting the record.
  return UkmRecorder::GetSourceIdFromScopeImpl(extension_url,
                                               SourceIdType::EXTENSION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForExtensionUrl(
    base::PassKey<extensions::declarative_net_request::RulesetManager>,
    const GURL& extension_url) {
  // UkmRecorderImpl will verify the extension URL (and the corresponding
  // extension) prior to emitting the record.
  return UkmRecorder::GetSourceIdFromScopeImpl(extension_url,
                                               SourceIdType::EXTENSION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForExtensionUrl(
    base::PassKey<extensions::TabsUpdateFunction>,
    const GURL& extension_url) {
  // UkmRecorderImpl will verify the extension URL (and the corresponding
  // extension) prior to emitting the record.
  return UkmRecorder::GetSourceIdFromScopeImpl(extension_url,
                                               SourceIdType::EXTENSION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForExtensionUrl(
    base::PassKey<extensions::TabsRemoveFunction>,
    const GURL& extension_url) {
  // UkmRecorderImpl will verify the extension URL (and the corresponding
  // extension) prior to emitting the record.
  return UkmRecorder::GetSourceIdFromScopeImpl(extension_url,
                                               SourceIdType::EXTENSION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForExtensionUrl(
    base::PassKey<extensions::TabHelper>,
    const GURL& extension_url) {
  // UkmRecorderImpl will verify the extension URL (and the corresponding
  // extension) prior to emitting the record.
  return UkmRecorder::GetSourceIdFromScopeImpl(extension_url,
                                               SourceIdType::EXTENSION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForNotificationPermission(
    base::PassKey<ChromePermissionsClient>,
    const GURL& url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(url,
                                               SourceIdType::NOTIFICATION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForNotificationEvent(
    base::PassKey<PlatformNotificationServiceImpl>,
    const GURL& url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(url,
                                               SourceIdType::NOTIFICATION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForNotificationEvent(
    base::PassKey<PersistentNotificationHandler>,
    const GURL& url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(url,
                                               SourceIdType::NOTIFICATION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForNotificationEvent(
    base::PassKey<NonPersistentNotificationHandler>,
    const GURL& url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(url,
                                               SourceIdType::NOTIFICATION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForNotificationEvent(
    base::PassKey<safe_browsing::NotificationContentDetectionUkmUtil>,
    const GURL& url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(url,
                                               SourceIdType::NOTIFICATION_ID);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdForNotificationEvent(
    base::PassKey<AbusiveNotificationPermissionsManager>,
    const GURL& url) {
  return UkmRecorder::GetSourceIdFromScopeImpl(url,
                                               SourceIdType::NOTIFICATION_ID);
}

void UkmRecorder::RecordOtherURL(ukm::SourceIdObj source_id, const GURL& url) {
  UpdateSourceURL(source_id.ToInt64(), url);
}

void UkmRecorder::RecordAppURL(ukm::SourceIdObj source_id,
                               const GURL& url,
                               const AppType app_type) {
  UpdateAppURL(source_id.ToInt64(), url, app_type);
}

// static
ukm::SourceId UkmRecorder::GetSourceIdFromScopeImpl(const GURL& scope_url,
                                                    SourceIdType type) {
  SourceId source_id =
      SourceIdObj::FromOtherId(GetNewSourceID(), type).ToInt64();
  UkmRecorder::Get()->UpdateSourceURL(source_id, scope_url);
  return source_id;
}

void UkmRecorder::NotifyStartShutdown() {
  for (auto& observer : observers_) {
    observer.OnStartingShutdown();
  }
}

void UkmRecorder::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void UkmRecorder::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

}  // namespace ukm
