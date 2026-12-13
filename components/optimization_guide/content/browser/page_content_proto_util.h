// Copyright 2024 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_OPTIMIZATION_GUIDE_CONTENT_BROWSER_PAGE_CONTENT_PROTO_UTIL_H_
#define COMPONENTS_OPTIMIZATION_GUIDE_CONTENT_BROWSER_PAGE_CONTENT_PROTO_UTIL_H_

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "base/feature_list.h"
#include "base/functional/function_ref.h"
#include "base/memory/raw_ptr.h"
#include "base/supports_user_data.h"
#include "components/optimization_guide/proto/common_types.pb.h"
#include "components/optimization_guide/proto/features/common_quality_data.pb.h"
#include "ui/gfx/geometry/point.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace optimization_guide {

// The maximum limit for computing the metrics. These should not be changed
// without versioning metrics.

// LINT.IfChange(PageContentMaxNodeLimitForMetrics)
inline constexpr size_t kMaxNodeLimitForMetrics = 100000;
// LINT.ThenChange(//tools/metrics/histograms/metadata/optimization/histograms.xml:PageContentExtractionAPCNodeCount,//tools/metrics/histograms/metadata/optimization/histograms.xml:APCTotalNodeCount)

// LINT.IfChange(PageContentMaxWordLimitForMetrics)
inline constexpr size_t kMaxWordLimitForMetrics = 100000;
// LINT.ThenChange(//tools/metrics/histograms/metadata/optimization/histograms.xml:PageContentExtractionAPCWordCount,//tools/metrics/histograms/metadata/optimization/histograms.xml:APCTotalWordCount)

enum class AutofillFieldRedactionReason : int;

namespace features {
BASE_DECLARE_FEATURE(kAnnotatedPageContentWithAutofillAnnotations);
BASE_DECLARE_FEATURE(kAnnotatedPageContentAutofillCreditCardRedactions);
BASE_DECLARE_FEATURE(kAnnotatedPageContentAutofillOtpRedactions);
}  // namespace features

namespace proto {
class ContentNode;
}  // namespace proto

// Returns true if the given redaction reason is enabled by its feature gate.
bool IsAutofillRedactionReasonEnabled(
    AutofillFieldRedactionReason redaction_reason);

struct TargetNodeInfo {
  optimization_guide::proto::DocumentIdentifier document_identifier;
  raw_ptr<const optimization_guide::proto::ContentNode> node = nullptr;
};

// Struct to provide session state across multiple nodes in a page content
// conversion.
class ConvertAIPageContentToProtoSession : public base::SupportsUserData {
 public:
  ConvertAIPageContentToProtoSession();
  ~ConvertAIPageContentToProtoSession() override;
};

struct ContentNodeMetrics {
  size_t node_count = 0;
  size_t word_count = 0;
};

// Computes metrics (node count and estimated word count) for the ContentNode
// tree.
void ComputeContentNodeMetrics(
    const optimization_guide::proto::ContentNode& content_node,
    ContentNodeMetrics* metrics);

// Performs a hit test at `coordinate` against the provided
// AnnotatedPageContent geometry and
// returns the topmost target node and containing document info at the
// coordinate if there's a match.
//
// Coordinate space / units:
// - APC geometry (e.g. Geometry::visible_bounding_box) is produced in the
//   renderer in the local root's "BlinkSpace" (visual-viewport-relative device
//   pixels). This means the values are scaled by the device scale factor.
// - `coordinate` must be provided in that same visual-viewport-relative
//   device-pixel space. It is *not* a DIP/CSS-pixel coordinate.
//
// Callers starting from a DIP coordinate (for example
// actor.mojom.ToolTarget.coordinate_dip, or JavaScript getBoundingClientRect())
// should convert from layout-viewport DIPs to visual-viewport BlinkSpace (e.g.
// apply the appropriate device scale factor and any layout-vs-visual viewport
// offset) before calling.
//
// Returns std::nullopt if no node matches.
std::optional<optimization_guide::TargetNodeInfo> FindNodeAtPoint(
    const optimization_guide::proto::AnnotatedPageContent&
        annotated_page_content,
    const gfx::Point& coordinate);

// Returns the target node and containing document info if there's a matching
// node from the annotated page content with the same dom node id and under a
// frame node with matching document identifier. Returns std::nullopt otherwise.
std::optional<optimization_guide::TargetNodeInfo> FindNodeWithID(
    const optimization_guide::proto::AnnotatedPageContent&
        annotated_page_content,
    const std::string_view document_identifier,
    const int dom_node_id);

// Returns the `RenderFrameHost` for a `DocumentIdentifier::serialized_token()`.
content::RenderFrameHost* GetRenderFrameForDocumentIdentifier(
    content::WebContents& web_contents,
    std::string_view target_document_token);

// Returns the URL to use for frame metadata given the Document's
// `committed_url` and `committed_origin`. The `committed_url` may not be a
// valid origin (for example about:blank or data: URLs) but the origin will be
// the web origin of the Document's content.
GURL GetURLForFrameMetadata(const GURL& committed_url,
                            const url::Origin& committed_origin);

// Traverses `node` and its children recursively in pre-order, descending into
// iframes, and calls `visitor` on each node. `document_identifier` informs the
// visitor about the document identifier of the current node. The two versions
// exist to enable mutating `node` or to deal with const ContentNodes.
void VisitContentNodes(
    optimization_guide::proto::ContentNode& node,
    std::string_view document_identifier,
    base::FunctionRef<void(optimization_guide::proto::ContentNode& node,
                           std::string_view document_identifier)> visitor);
void VisitContentNodes(
    const optimization_guide::proto::ContentNode& node,
    std::string_view document_identifier,
    base::FunctionRef<void(const optimization_guide::proto::ContentNode& node,
                           std::string_view document_identifier)> visitor);

}  // namespace optimization_guide

#endif  // COMPONENTS_OPTIMIZATION_GUIDE_CONTENT_BROWSER_PAGE_CONTENT_PROTO_UTIL_H_
