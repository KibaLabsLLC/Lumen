// Copyright 2020 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>

#include "components/security_state/core/security_state.h"

#ifndef COMPONENTS_SECURITY_STATE_CONTENT_ANDROID_SECURITY_STATE_MODEL_DELEGATE_H_
#define COMPONENTS_SECURITY_STATE_CONTENT_ANDROID_SECURITY_STATE_MODEL_DELEGATE_H_

class SecurityStateModelDelegate {
 public:
  virtual ~SecurityStateModelDelegate() = default;
  virtual security_state::SecurityLevel GetSecurityLevel() const = 0;
  virtual security_state::SecurityLevel GetCommittedSecurityLevel() const = 0;
  virtual security_state::MaliciousContentStatus GetMaliciousContentStatus()
      const = 0;
  virtual std::unique_ptr<security_state::VisibleSecurityState>
  GetVisibleSecurityState() const = 0;
};

#endif  // COMPONENTS_SECURITY_STATE_CONTENT_ANDROID_SECURITY_STATE_MODEL_DELEGATE_H_
