// Copyright 2024 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_OPTIMIZATION_GUIDE_CONTENT_BROWSER_PAGE_CONTENT_PROTO_PROVIDER_H_
#define COMPONENTS_OPTIMIZATION_GUIDE_CONTENT_BROWSER_PAGE_CONTENT_PROTO_PROVIDER_H_

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/containers/flat_map.h"
#include "base/unguessable_token.h"
#include "components/optimization_guide/proto/features/common_quality_data.pb.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "ui/gfx/geometry/rect.h"

namespace optimization_guide {

// A DocumentUserData that stores a serialized unguessable token for a given
// RenderFrameHost.
class DocumentIdentifierUserData
    : public content::DocumentUserData<DocumentIdentifierUserData> {
 public:
  explicit DocumentIdentifierUserData(content::RenderFrameHost* rfh);
  ~DocumentIdentifierUserData() override;

  const base::UnguessableToken& token() const { return token_; }
  std::string serialized_token() const { return serialized_token_; }

  static std::optional<std::string> GetDocumentIdentifier(
      content::GlobalRenderFrameHostToken token);

 private:
  const base::UnguessableToken token_;
  const std::string serialized_token_;

  friend DocumentUserData;
  DOCUMENT_USER_DATA_KEY_DECL();
};

inline constexpr char kAIPageContentExtractionStatusHistogram[] =
    "OptimizationGuide.AIPageContent.ExtractionStatus2";

// Tracks the outcome of a page content extraction request.
//
// These values are persisted to logs. Entries should not be renumbered and
// numeric values should never be reused.
//
// LINT.IfChange(AIPageContentExtractionStatus)
enum class AIPageContentExtractionStatus {
  kUnknown = 0,
  kSuccess = 1,
  kMainFrameNotLive = 2,
  kMainFrameTimeout = 3,
  kMainFrameEmptyOrDisconnectedRendererResponse = 4,
  kMainFrameRedacted = 5,
  kMainFrameTornDown = 6,
  kAttributeTypeMismatch = 7,
  kMissingIframeData = 8,
  kSubframeTornDown = 9,
  kIframeNotChildOfCurrentFrame = 10,
  kRemoteFrameHasChildNodes = 11,
  kRemoteFrameHasInlineContent = 12,
  kLocalFrameMissingContent = 13,
  kUnexpectedIframeInPopup = 14,
  kMaxValue = kUnexpectedIframeInPopup,
};
// LINT.ThenChange(//tools/metrics/histograms/metadata/optimization/enums.xml:AIPageContentExtractionStatus)

// The result of a page content extraction. It contains the
// AnnotatedPageContent proto and metadata about the page content.
struct AIPageContentResult {
  AIPageContentResult();
  AIPageContentResult(const AIPageContentResult& other) = delete;
  AIPageContentResult(AIPageContentResult&& other);
  AIPageContentResult& operator=(const AIPageContentResult& other) = delete;
  AIPageContentResult& operator=(AIPageContentResult&& other);
  ~AIPageContentResult();

  optimization_guide::proto::AnnotatedPageContent proto;
  // A map from a serialized unguessable token to the document pointer.
  // Callers should use this to map the frame identifiers in the proto to the
  // right frame host.
  base::flat_map<std::string, content::WeakDocumentPtr> document_identifiers;
  // Final screenshot redaction boxes. The converter folds together renderer
  // password boxes plus browser-derived sensitive payment and OTP boxes.
  std::vector<gfx::Rect> visible_bounding_boxes_for_redaction;
};

// Describes an error that occurred during a page content extraction.
struct AIPageContentError {
  AIPageContentExtractionStatus status =
      AIPageContentExtractionStatus::kUnknown;
  std::string message;

  friend bool operator==(const AIPageContentError&,
                         const AIPageContentError&) = default;
};

}  // namespace optimization_guide

#endif  // COMPONENTS_OPTIMIZATION_GUIDE_CONTENT_BROWSER_PAGE_CONTENT_PROTO_PROVIDER_H_
