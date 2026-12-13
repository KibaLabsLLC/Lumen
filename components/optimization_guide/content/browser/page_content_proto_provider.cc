// Copyright 2024 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/optimization_guide/content/browser/page_content_proto_provider.h"

#include <optional>
#include <string>

#include "base/unguessable_token.h"
#include "content/public/browser/render_frame_host.h"

namespace optimization_guide {

AIPageContentResult::AIPageContentResult() = default;
AIPageContentResult::~AIPageContentResult() = default;
AIPageContentResult::AIPageContentResult(AIPageContentResult&& other) = default;
AIPageContentResult& AIPageContentResult::operator=(
    AIPageContentResult&& other) = default;

// Allows for a DocumentIdentifier to be reused across calls to convert
std::optional<std::string> DocumentIdentifierUserData::GetDocumentIdentifier(
    content::GlobalRenderFrameHostToken token) {
  content::RenderFrameHost* render_frame_host =
      content::RenderFrameHost::FromFrameToken(token);
  if (!render_frame_host) {
    return std::nullopt;
  }
  return DocumentIdentifierUserData::GetOrCreateForCurrentDocument(
             render_frame_host)
      ->serialized_token();
}

DOCUMENT_USER_DATA_KEY_IMPL(DocumentIdentifierUserData);

DocumentIdentifierUserData::DocumentIdentifierUserData(
    content::RenderFrameHost* rfh)
    : DocumentUserData<DocumentIdentifierUserData>(rfh),
      token_(base::UnguessableToken::Create()),
      serialized_token_(token_.ToString()) {}

DocumentIdentifierUserData::~DocumentIdentifierUserData() = default;

}  // namespace optimization_guide
