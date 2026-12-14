// Copyright 2018 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SERVICES_NETWORK_COOKIE_SETTINGS_H_
#define SERVICES_NETWORK_COOKIE_SETTINGS_H_

#include <set>
#include <string>
#include <vector>

#include "base/component_export.h"
#include "base/types/optional_ref.h"
#include "net/base/network_delegate.h"
#include "net/cookies/canonical_cookie.h"
#include "net/cookies/cookie_constants.h"
#include "net/cookies/cookie_partition_key.h"
#include "net/cookies/cookie_setting_override.h"
#include "net/cookies/cookie_util.h"
#include "services/network/public/cpp/session_cookie_delete_predicate.h"
#include "third_party/abseil-cpp/absl/container/flat_hash_map.h"

class GURL;

namespace net {
class SiteForCookies;
class CookieInclusionStatus;
}  // namespace net

namespace url {
class Origin;
}  // namespace url

namespace network {

// Handles cookie access and deletion logic for the network service.
//
// The desktop shell has no per-site content settings: there is no browser and
// no settings page. Cookies are therefore allowed by default. A caller can
// still block third-party cookies, and the scheme lists below exempt schemes
// from that block.
class COMPONENT_EXPORT(NETWORK_SERVICE) CookieSettings {
 public:
  CookieSettings();

  CookieSettings(const CookieSettings&) = delete;
  CookieSettings& operator=(const CookieSettings&) = delete;

  ~CookieSettings();

  void set_block_third_party_cookies(bool block_third_party_cookies) {
    block_third_party_cookies_ = block_third_party_cookies;
  }

  void set_secure_origin_cookies_allowed_schemes(
      const std::vector<std::string>& secure_origin_cookies_allowed_schemes) {
    secure_origin_cookies_allowed_schemes_.clear();
    secure_origin_cookies_allowed_schemes_.insert(
        secure_origin_cookies_allowed_schemes.begin(),
        secure_origin_cookies_allowed_schemes.end());
  }

  // Cannot be an opaque origin. Opaque origins will be ignored.
  void set_secure_origin_cookies_allowed_origins(
      std::vector<std::pair<url::Origin, std::vector<net::SchemefulSite>>>
          secure_origin_cookies_allowed_origins);

  void set_matching_scheme_cookies_allowed_schemes(
      const std::vector<std::string>& matching_scheme_cookies_allowed_schemes) {
    matching_scheme_cookies_allowed_schemes_.clear();
    matching_scheme_cookies_allowed_schemes_.insert(
        matching_scheme_cookies_allowed_schemes.begin(),
        matching_scheme_cookies_allowed_schemes.end());
  }

  void set_third_party_cookies_allowed_schemes(
      const std::vector<std::string>& third_party_cookies_allowed_schemes) {
    third_party_cookies_allowed_schemes_.clear();
    third_party_cookies_allowed_schemes_.insert(
        third_party_cookies_allowed_schemes.begin(),
        third_party_cookies_allowed_schemes.end());
  }

  // Returns a predicate that takes the domain of a cookie and a bool whether
  // the cookie is secure and returns true if the cookie should be deleted on
  // exit. There are no session-only origins without content settings, so the
  // predicate is empty.
  DeleteCookiePredicate CreateDeleteCookieOnExitPredicate() const;

  bool ShouldIgnoreSameSiteRestrictions(
      const GURL& url,
      const net::SiteForCookies& site_for_cookies,
      const url::Origin& top_level_origin) const;

  // Returns kStateDisallowed iff the given `url` has to be requested over a
  // connection that is not tracked by the server, because third-party cookies
  // are blocked for the request.
  net::NetworkDelegate::PrivacySetting IsPrivacyModeEnabled(
      const GURL& url,
      const net::SiteForCookies& site_for_cookies,
      base::optional_ref<const url::Origin> top_frame_origin,
      net::CookieSettingOverrides overrides) const;

  // Returns true and maybe update `cookie_inclusion_status` with a reason when
  // the cookie is blocked.
  bool IsCookieAccessible(
      const net::CanonicalCookie& cookie,
      const GURL& url,
      const net::SiteForCookies& site_for_cookies,
      base::optional_ref<const url::Origin> top_frame_origin,
      net::CookieSettingOverrides overrides,
      net::CookieInclusionStatus* cookie_inclusion_status) const;

  // Annotates `maybe_included_cookies` and `excluded_cookies` with exclusion
  // reasons if needed, and moves the blocked cookies from
  // `maybe_included_cookies` to `excluded_cookies`. Keeps the relative order of
  // the cookies that stay. Returns false if all cookies are blocked.
  bool AnnotateAndMoveUserBlockedCookies(
      const GURL& url,
      const net::SiteForCookies& site_for_cookies,
      base::optional_ref<const url::Origin> top_frame_origin,
      net::CookieSettingOverrides overrides,
      net::CookieAccessResultList& maybe_included_cookies,
      net::CookieAccessResultList& excluded_cookies) const;

  // Private state tokens have no per-site setting in the desktop shell, so they
  // are always allowed.
  bool ArePrivateStateTokensAllowed(const GURL& primary_url) const {
    return true;
  }

  bool ShouldAlwaysAllowCookiesForTesting(
      const GURL& url,
      const GURL& first_party_url,
      net::CookieSettingOverrides overrides =
          net::CookieSettingOverrides()) const;

  // Returns the access semantics to apply to cookies of `domain`. There are no
  // per-site settings, so the legacy semantics apply.
  net::CookieAccessSemantics GetCookieAccessSemanticsForDomain(
      const std::string& domain) const;

  // Returns the cookie scope semantics to apply to `domain`. The desktop shell
  // does not change the legacy scope.
  net::CookieScopeSemantics GetCookieScopeSemanticsForDomain(
      std::string_view domain) const;

  // Returns true if every cookie may be sent for `url`, including partitioned
  // ones. `cookie_partition_key` does not change the answer: a partitioned
  // cookie is always allowed inside its partition.
  bool IsFullCookieAccessAllowed(
      const GURL& url,
      const net::SiteForCookies& site_for_cookies,
      base::optional_ref<const url::Origin> top_frame_origin,
      net::CookieSettingOverrides overrides,
      const net::CookiePartitionKey& cookie_partition_key) const;

 private:
  // Returns true if the cookie for `url` must be blocked because it is a
  // third-party cookie and third-party cookies are blocked.
  bool ShouldBlockCookies(
      const GURL& url,
      const net::SiteForCookies& site_for_cookies,
      base::optional_ref<const url::Origin> top_frame_origin,
      net::CookieSettingOverrides overrides) const;

  // Returns true when the cookie must be allowed regardless of the
  // third-party settings, based on the schemes of the two URLs.
  bool ShouldAlwaysAllowCookies(const GURL& url,
                                const GURL& first_party_url,
                                net::CookieSettingOverrides overrides) const;

  bool HasSecureOriginException(const url::Origin& first_party_origin,
                                const GURL& url) const;

  // Returns the first-party URL for a request, which is the top-level frame
  // origin when it is present and not opaque.
  static GURL FirstPartyURL(
      const net::SiteForCookies& site_for_cookies,
      base::optional_ref<const url::Origin> top_frame_origin);

  // Returns true if user blocks 3PC or 3PCD is on.
  bool block_third_party_cookies_ =
      net::cookie_util::IsForceThirdPartyCookieBlockingEnabled();

  std::set<std::string, std::less<>> secure_origin_cookies_allowed_schemes_;
  absl::flat_hash_map<url::Origin, std::vector<net::SchemefulSite>>
      secure_origin_cookies_allowed_origins_;
  std::set<std::string, std::less<>> matching_scheme_cookies_allowed_schemes_;
  std::set<std::string, std::less<>> third_party_cookies_allowed_schemes_;
};

}  // namespace network

#endif  // SERVICES_NETWORK_COOKIE_SETTINGS_H_
