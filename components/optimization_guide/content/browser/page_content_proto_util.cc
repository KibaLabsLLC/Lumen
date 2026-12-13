// Copyright 2024 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/optimization_guide/content/browser/page_content_proto_util.h"

#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "base/feature_list.h"
#include "base/i18n/char_iterator.h"
#include "base/strings/string_util.h"
#include "components/optimization_guide/content/browser/autofill_annotations_provider.h"
#include "components/optimization_guide/content/browser/page_content_proto_provider.h"
#include "components/optimization_guide/proto/common_types.pb.h"
#include "components/optimization_guide/proto/features/common_quality_data.pb.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "url/gurl.h"

namespace optimization_guide {

namespace features {
// Killswitch to adding autofill information to form controls.
BASE_FEATURE(kAnnotatedPageContentWithAutofillAnnotations,
             base::FEATURE_ENABLED_BY_DEFAULT);

// Controls whether or not Autofill-suggested payment redactions are applied to
// the page content.
BASE_FEATURE(kAnnotatedPageContentAutofillCreditCardRedactions,
             base::FEATURE_DISABLED_BY_DEFAULT);

// Controls whether or not Autofill-suggested one-time code (OTP) redactions
// are applied to the page content.
BASE_FEATURE(kAnnotatedPageContentAutofillOtpRedactions,
             base::FEATURE_DISABLED_BY_DEFAULT);
}  // namespace features

ConvertAIPageContentToProtoSession::ConvertAIPageContentToProtoSession() =
    default;
ConvertAIPageContentToProtoSession::~ConvertAIPageContentToProtoSession() =
    default;

bool IsAutofillRedactionReasonEnabled(
    AutofillFieldRedactionReason redaction_reason) {
  switch (redaction_reason) {
    case AutofillFieldRedactionReason::kNoRedactionNeeded:
      return false;
    case AutofillFieldRedactionReason::kShouldRedactForPayments:
      return base::FeatureList::IsEnabled(
          features::kAnnotatedPageContentAutofillCreditCardRedactions);
    case AutofillFieldRedactionReason::kShouldRedactForOtp:
      return base::FeatureList::IsEnabled(
          features::kAnnotatedPageContentAutofillOtpRedactions);
  }
}

namespace {

// Private helper template to handle both mutable and const traversals for
// VisitContentNodes().
template <typename ContentNodeType, typename VisitorType>
  requires std::is_same_v<std::remove_const_t<ContentNodeType>,
                          optimization_guide::proto::ContentNode>
void VisitContentNodesImpl(ContentNodeType& node,
                           std::string_view document_identifier,
                           VisitorType visitor) {
  visitor(node, document_identifier);

  // In case of an iframe, replace the document_identifier for the traversal
  // of children.
  if (node.content_attributes().has_iframe_data()) {
    const optimization_guide::proto::IframeData& iframe_data =
        node.content_attributes().iframe_data();
    if (iframe_data.has_frame_data()) {
      const optimization_guide::proto::FrameData& frame_data =
          iframe_data.frame_data();
      document_identifier = frame_data.document_identifier().serialized_token();
    }
  }

  if constexpr (std::is_const_v<std::remove_reference_t<ContentNodeType>>) {
    for (const auto& child : node.children_nodes()) {
      VisitContentNodesImpl(child, document_identifier, visitor);
    }
  } else {
    for (auto& child : *node.mutable_children_nodes()) {
      VisitContentNodesImpl(child, document_identifier, visitor);
    }
  }
}

bool IsCoordinateInNode(
    const gfx::Point& coordinate,
    const optimization_guide::proto::ContentAttributes& node_attributes) {
  // `coordinate` is expected to be in the same coordinate space as the APC
  // geometry in `node_attributes`. See FindNodeAtPoint() in the header for
  // the canonical coordinate space contract.
  if (!node_attributes.geometry().has_visible_bounding_box()) {
    return false;
  }
  const auto& bounds = node_attributes.geometry().visible_bounding_box();
  return coordinate.x() >= bounds.x() && coordinate.y() >= bounds.y() &&
         coordinate.x() < bounds.x() + bounds.width() &&
         coordinate.y() < bounds.y() + bounds.height();
}

// Recursive helper function to find the document identifier and the topmost
// node for a coordinate. Performs a depth first search on current root node
// and if the hit node is an iframe recurse into it.
std::optional<TargetNodeInfo> FindNodeAtPointRecursive(
    const optimization_guide::proto::DocumentIdentifier&
        current_document_identifier,
    const optimization_guide::proto::ContentNode* current_root_node,
    const gfx::Point& coordinate,
    std::optional<TargetNodeInfo> prev_target_node_info) {
  std::vector<const optimization_guide::proto::ContentNode*> nodes_for_walk;
  int highest_z_order = std::numeric_limits<int>::min();
  const optimization_guide::proto::ContentNode*
      highest_z_order_node_in_document = nullptr;

  nodes_for_walk.push_back(current_root_node);
  while (!nodes_for_walk.empty()) {
    const optimization_guide::proto::ContentNode* node = nodes_for_walk.back();
    nodes_for_walk.pop_back();

    if (IsCoordinateInNode(coordinate, node->content_attributes()) &&
        node->content_attributes()
            .interaction_info()
            .has_document_scoped_z_order() &&
        highest_z_order < node->content_attributes()
                              .interaction_info()
                              .document_scoped_z_order()) {
      // If current node's z-order is higher, it becomes the new candidate.
      highest_z_order = node->content_attributes()
                            .interaction_info()
                            .document_scoped_z_order();
      highest_z_order_node_in_document = node;
    }

    // APC proto includes iframe contents as nodes under the iframe node. We
    // will first complete search within current document before recursing into
    // child frames.
    if (node->content_attributes().has_iframe_data()) {
      continue;
    }

    for (const optimization_guide::proto::ContentNode& child :
         node->children_nodes()) {
      nodes_for_walk.push_back(&child);
    }
  }

  // If no node in the current document context matches, return the target found
  // in the last recursive step.
  if (!highest_z_order_node_in_document) {
    return prev_target_node_info;
  }

  // The highest z-order node is not an iframe, so it's the target within the
  // current document.
  if (!highest_z_order_node_in_document->content_attributes()
           .has_iframe_data()) {
    return {{current_document_identifier, highest_z_order_node_in_document}};
  }

  // An iframe content node should have exactly 1 child node, i.e. the iframe's
  // root node. Otherwise fail silently since the data is coming from an
  // untrusted renderer.
  if (highest_z_order_node_in_document->children_nodes_size() != 1) {
    return std::nullopt;
  }
  return FindNodeAtPointRecursive(
      highest_z_order_node_in_document->content_attributes()
          .iframe_data()
          .frame_data()
          .document_identifier(),
      // Pass the root of iframe's content.
      &highest_z_order_node_in_document->children_nodes(0), coordinate,
      // This is the iframe node target in case no nodes in the iframe matches
      // the coordinate.
      {{current_document_identifier, highest_z_order_node_in_document}});
}

// Recursively searches the tree for a node with target_node_id in a frame with
// matching document identifier. Since the node id is unique per document, the
// search stops and returns as soon as the node is found in that document.
std::optional<TargetNodeInfo> FindNodeWithIDRecursive(
    const proto::ContentNode& current_node,
    const proto::DocumentIdentifier& current_doc_id,
    const std::string_view target_document_identifier,
    const int target_node_id) {
  if (current_node.has_content_attributes() &&
      current_node.content_attributes().has_common_ancestor_dom_node_id() &&
      current_node.content_attributes().common_ancestor_dom_node_id() ==
          target_node_id &&
      current_doc_id.serialized_token() == target_document_identifier) {
    return TargetNodeInfo{current_doc_id, &current_node};
  }

  // If this node is an iframe, its children has the iframe's document
  // identifier.
  const proto::DocumentIdentifier* child_context_doc_id = &current_doc_id;
  if (current_node.has_content_attributes() &&
      current_node.content_attributes().has_iframe_data() &&
      current_node.content_attributes().iframe_data().has_frame_data() &&
      current_node.content_attributes()
          .iframe_data()
          .frame_data()
          .has_document_identifier()) {
    child_context_doc_id = &current_node.content_attributes()
                                .iframe_data()
                                .frame_data()
                                .document_identifier();
  }

  for (const auto& child_node : current_node.children_nodes()) {
    std::optional<TargetNodeInfo> result =
        FindNodeWithIDRecursive(child_node, *child_context_doc_id,
                                target_document_identifier, target_node_id);
    if (result) {
      return result;
    }
  }

  return std::nullopt;
}

}  // namespace

std::optional<optimization_guide::TargetNodeInfo> FindNodeAtPoint(
    const optimization_guide::proto::AnnotatedPageContent&
        annotated_page_content,
    const gfx::Point& coordinate) {
  // If we have a popup, search it first. Popups are always on top.
  if (annotated_page_content.has_popup_window()) {
    std::optional<optimization_guide::TargetNodeInfo> target_node =
        FindNodeAtPointRecursive(
            annotated_page_content.popup_window().opener_document_id(),
            &annotated_page_content.popup_window().root_node(), coordinate,
            std::nullopt);
    if (target_node.has_value()) {
      return target_node;
    }
  }
  return FindNodeAtPointRecursive(
      annotated_page_content.main_frame_data().document_identifier(),
      &annotated_page_content.root_node(), coordinate, std::nullopt);
}

std::optional<TargetNodeInfo> FindNodeWithID(
    const proto::AnnotatedPageContent& annotated_page_content,
    const std::string_view document_identifier,
    const int content_node_id) {
  // If we have a popup, check it first.
  if (annotated_page_content.has_popup_window() &&
      annotated_page_content.popup_window().has_opener_document_id()) {
    std::optional<TargetNodeInfo> target = FindNodeWithIDRecursive(
        annotated_page_content.popup_window().root_node(),
        annotated_page_content.popup_window().opener_document_id(),
        annotated_page_content.popup_window()
            .opener_document_id()
            .serialized_token(),
        content_node_id);
    if (target) {
      return target;
    }
  }

  // Validate the apc first.
  if (!annotated_page_content.has_root_node() ||
      !annotated_page_content.has_main_frame_data() ||
      !annotated_page_content.main_frame_data().has_document_identifier()) {
    return std::nullopt;
  }

  const proto::DocumentIdentifier& main_frame_doc_id =
      annotated_page_content.main_frame_data().document_identifier();

  return FindNodeWithIDRecursive(annotated_page_content.root_node(),
                                 main_frame_doc_id, document_identifier,
                                 content_node_id);
}

content::RenderFrameHost* GetRenderFrameForDocumentIdentifier(
    content::WebContents& web_contents,
    std::string_view target_document_token) {
  content::RenderFrameHost* render_frame = nullptr;
  web_contents.ForEachRenderFrameHostWithAction(
      [&target_document_token, &render_frame](content::RenderFrameHost* rfh) {
        // Skip inactive frame and its children.
        if (!rfh->IsActive()) {
          return content::RenderFrameHost::FrameIterationAction::kSkipChildren;
        }
        auto* user_data =
            DocumentIdentifierUserData::GetForCurrentDocument(rfh);
        if (user_data &&
            user_data->serialized_token() == target_document_token) {
          render_frame = rfh;
          return content::RenderFrameHost::FrameIterationAction::kStop;
        }
        return content::RenderFrameHost::FrameIterationAction::kContinue;
      });
  return render_frame;
}

GURL GetURLForFrameMetadata(const GURL& committed_url,
                            const url::Origin& committed_origin) {
  // We could always rely on the origin but the full path of the URL is
  // important if it's not an opaque origin.
  if (committed_origin.opaque()) {
    return committed_origin.GetTupleOrPrecursorTupleIfOpaque().GetURL();
  }
  return committed_url;
}

void VisitContentNodes(
    optimization_guide::proto::ContentNode& node,
    std::string_view document_identifier,
    base::FunctionRef<void(optimization_guide::proto::ContentNode& node,
                           std::string_view document_identifier)> visitor) {
  VisitContentNodesImpl(node, document_identifier, visitor);
}

void VisitContentNodes(
    const optimization_guide::proto::ContentNode& node,
    std::string_view document_identifier,
    base::FunctionRef<void(const optimization_guide::proto::ContentNode& node,
                           std::string_view document_identifier)> visitor) {
  VisitContentNodesImpl(node, document_identifier, visitor);
}

void ComputeContentNodeMetrics(
    const optimization_guide::proto::ContentNode& content_node,
    ContentNodeMetrics* metrics) {
  bool is_previous_char_whitespace = true;
  for (base::i18n::UTF8CharIterator iter(
           content_node.content_attributes().text_data().text_content());
       metrics->word_count < kMaxWordLimitForMetrics && !iter.end();
       iter.Advance()) {
    bool is_current_char_whitespace = base::IsUnicodeWhitespace(iter.get());
    if (is_previous_char_whitespace && !is_current_char_whitespace) {
      // Count the start of the word.
      ++metrics->word_count;
    }
    is_previous_char_whitespace = is_current_char_whitespace;
  }
  metrics->node_count += 1;

  for (const optimization_guide::proto::ContentNode& child :
       content_node.children_nodes()) {
    ComputeContentNodeMetrics(child, metrics);
    if (metrics->node_count >= kMaxNodeLimitForMetrics) {
      break;
    }
  }
}

}  // namespace optimization_guide
