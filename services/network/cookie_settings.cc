// Copyright 2018 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "services/network/cookie_settings.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <utility>

#include "base/containers/contains.h"
#include "base/functional/bind.h"
#include "base/types/optional_ref.h"
#include "net/base/network_delegate.h"
#include "net/base/schemeful_site.h"
#include "net/cookies/canonical_cookie.h"
#include "net/cookies/cookie_constants.h"
#include "net/cookies/cookie_inclusion_status.h"
#include "net/cookies/cookie_setting_override.h"
#include "net/cookies/cookie_util.h"
#include "net/cookies/site_for_cookies.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace network {

CookieSettings::CookieSettings() = default;

CookieSettings::~CookieSettings() = default;

DeleteCookiePredicate CookieSettings::CreateDeleteCookieOnExitPredicate()
    const {
  // Only per-site content settings can mark cookies as session only. The
  // desktop shell has none, so nothing is deleted on exit.
  return DeleteCookiePredicate();
}

bool CookieSettings::ShouldIgnoreSameSiteRestrictions(
    const GURL& url,
    const net::SiteForCookies& site_for_cookies,
    const url::Origin& top_level_origin) const {
  if (!url.SchemeIsCryptographic()) {
    return false;
  }
  if (secure_origin_cookies_allowed_schemes_.contains(
          top_level_origin.scheme()) &&
      !site_for_cookies.IsNull()) {
    return true;
  }
  return HasSecureOriginException(top_level_origin, url);
}

bool CookieSettings::IsCookieAccessible(
    const net::CanonicalCookie& cookie,
    const GURL& url,
    const net::SiteForCookies& site_for_cookies,
    base::optional_ref<const url::Origin> top_frame_origin,
    net::CookieSettingOverrides overrides,
    net::CookieInclusionStatus* cookie_inclusion_status) const {
  // Partitioned cookies are always allowed while they are in their partition.
  const bool blocked =
      !cookie.IsPartitioned() &&
      ShouldBlockCookies(url, site_for_cookies, top_frame_origin, overrides);
  if (blocked && cookie_inclusion_status) {
    cookie_inclusion_status->AddExclusionReason(
        net::CookieInclusionStatus::ExclusionReason::EXCLUDE_USER_PREFERENCES);
  }
  return !blocked;
}

// Returns whether third-party cookie blocking should be bypassed (i.e. always
// allow the cookie regardless of the third-party cookie blocking settings.
// This just checks the scheme of the |url| and |site_for_cookies|:
//  - Allow cookies if the |site_for_cookies| is a chrome:// scheme URL, and
//    the |url| has a secure scheme.
//  - Allow cookies if the |site_for_cookies| and the |url| match in scheme
//    and both have the Chrome extensions scheme.
bool CookieSettings::ShouldAlwaysAllowCookies(
    const GURL& url,
    const GURL& first_party_url,
    net::CookieSettingOverrides overrides) const {
  if (overrides.Has(net::CookieSettingOverride::kForceAllowCookies)) {
    return true;
  }
  if (url.SchemeIsCryptographic()) {
    if (secure_origin_cookies_allowed_schemes_.contains(
            first_party_url.scheme())) {
      return true;
    }
    if (HasSecureOriginException(url::Origin::Create(first_party_url), url)) {
      return true;
    }
  }
  return (matching_scheme_cookies_allowed_schemes_.contains(url.scheme()) &&
          url.SchemeIs(first_party_url.scheme()));
}

net::NetworkDelegate::PrivacySetting CookieSettings::IsPrivacyModeEnabled(
    const GURL& url,
    const net::SiteForCookies& site_for_cookies,
    base::optional_ref<const url::Origin> top_frame_origin,
    net::CookieSettingOverrides overrides) const {
  if (ShouldBlockCookies(url, site_for_cookies, top_frame_origin, overrides)) {
    return net::NetworkDelegate::PrivacySetting::kStateDisallowed;
  }
  return net::NetworkDelegate::PrivacySetting::kStateAllowed;
}

bool CookieSettings::AnnotateAndMoveUserBlockedCookies(
    const GURL& url,
    const net::SiteForCookies& site_for_cookies,
    base::optional_ref<const url::Origin> top_frame_origin,
    net::CookieSettingOverrides overrides,
    net::CookieAccessResultList& maybe_included_cookies,
    net::CookieAccessResultList& excluded_cookies) const {
  const bool blocked = ShouldBlockCookies(
      url, site_for_cookies, top_frame_origin, overrides);
  if (blocked) {
    for (net::CookieWithAccessResult& cookie : maybe_included_cookies) {
      // A partitioned cookie is in its own partition, so it stays allowed.
      if (!cookie.cookie.IsPartitioned()) {
        cookie.access_result.status.AddExclusionReason(
            net::CookieInclusionStatus::ExclusionReason::
                EXCLUDE_USER_PREFERENCES);
      }
    }
  }

  const auto to_be_moved = std::ranges::stable_partition(
      maybe_included_cookies, [](const net::CookieWithAccessResult& cookie) {
        return cookie.access_result.status.IsInclude();
      });
  excluded_cookies.insert(excluded_cookies.end(),
                          std::make_move_iterator(to_be_moved.begin()),
                          std::make_move_iterator(to_be_moved.end()));
  maybe_included_cookies.erase(to_be_moved.begin(), to_be_moved.end());

  net::cookie_util::DCheckIncludedAndExcludedCookieLists(maybe_included_cookies,
                                                         excluded_cookies);

  return !blocked || !maybe_included_cookies.empty();
}

// static
GURL CookieSettings::FirstPartyURL(
    const net::SiteForCookies& site_for_cookies,
    base::optional_ref<const url::Origin> top_frame_origin) {
  if (top_frame_origin) {
    return top_frame_origin->GetURL();
  }
  return site_for_cookies.site().GetURL();
}

bool CookieSettings::ShouldBlockCookies(
    const GURL& url,
    const net::SiteForCookies& site_for_cookies,
    base::optional_ref<const url::Origin> top_frame_origin,
    net::CookieSettingOverrides overrides) const {
  const GURL first_party_url = FirstPartyURL(site_for_cookies, top_frame_origin);
  if (ShouldAlwaysAllowCookies(url, first_party_url, overrides)) {
    return false;
  }

  // With a null SiteForCookies there is no top-level context, so the request
  // is first-party.
  if (site_for_cookies.IsNull() ||
      site_for_cookies.site() == net::SchemefulSite(url)) {
    return false;
  }

  if (top_frame_origin &&
      third_party_cookies_allowed_schemes_.contains(
          top_frame_origin->scheme())) {
    return false;
  }

  if (overrides.Has(net::CookieSettingOverride::kForceDisableThirdPartyCookies)) {
    return true;
  }
  if (overrides.Has(net::CookieSettingOverride::kForceEnableThirdPartyCookies)) {
    return false;
  }

  return block_third_party_cookies_ ||
         net::cookie_util::IsForceThirdPartyCookieBlockingEnabled();
}

bool CookieSettings::HasSecureOriginException(const url::Origin& first_party_origin,
                                              const GURL& url) const {
  auto it = secure_origin_cookies_allowed_origins_.find(first_party_origin);
  if (it == secure_origin_cookies_allowed_origins_.end()) {
    return false;
  }
  net::SchemefulSite url_site(url);
  return std::ranges::contains(it->second, url_site);
}

net::CookieAccessSemantics CookieSettings::GetCookieAccessSemanticsForDomain(
    const std::string& domain) const {
  // No per-site setting can turn off the legacy access rules.
  return net::CookieAccessSemantics::LEGACY;
}

net::CookieScopeSemantics CookieSettings::GetCookieScopeSemanticsForDomain(
    std::string_view domain) const {
  // The desktop shell does not change the legacy cookie scope.
  return net::CookieScopeSemantics::LEGACY;
}

bool CookieSettings::IsFullCookieAccessAllowed(
    const GURL& url,
    const net::SiteForCookies& site_for_cookies,
    base::optional_ref<const url::Origin> top_frame_origin,
    net::CookieSettingOverrides overrides,
    const net::CookiePartitionKey& cookie_partition_key) const {
  return !ShouldBlockCookies(url, site_for_cookies, top_frame_origin,
                             overrides);
}

bool CookieSettings::ShouldAlwaysAllowCookiesForTesting(
    const GURL& url,
    const GURL& first_party_url,
    net::CookieSettingOverrides overrides) const {
  return ShouldAlwaysAllowCookies(url, first_party_url, overrides);
}

void CookieSettings::set_secure_origin_cookies_allowed_origins(
    std::vector<std::pair<url::Origin, std::vector<net::SchemefulSite>>>
        secure_origin_cookies_allowed_origins) {
  secure_origin_cookies_allowed_origins_.clear();
  for (auto& kv : secure_origin_cookies_allowed_origins) {
    if (!kv.first.opaque()) {
      secure_origin_cookies_allowed_origins_.insert_or_assign(
          kv.first, std::move(kv.second));
    }
  }
}

}  // namespace network
