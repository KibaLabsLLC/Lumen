// Copyright 2024 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "pdf/pdf_ink_module.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/check_op.h"
#include "base/containers/span.h"
#include "base/containers/to_vector.h"
#include "base/strings/stringprintf.h"
#include "base/strings/to_string.h"
#include "base/test/metrics/histogram_tester.h"
#include "base/test/scoped_feature_list.h"
#include "base/test/task_environment.h"
#include "base/test/values_test_util.h"
#include "base/time/time.h"
#include "base/values.h"
#include "pdf/page_orientation.h"
#include "pdf/pdf_caret.h"
#include "pdf/pdf_features.h"
#include "pdf/pdf_ink_brush.h"
#include "pdf/pdf_ink_conversions.h"
#include "pdf/pdf_ink_metrics_handler.h"
#include "pdf/pdf_ink_module_client.h"
#include "pdf/pdf_ink_transform.h"
#include "pdf/pdfium/pdfium_ink_reader.h"
#include "pdf/test/fake_pdf_ink_module_client.h"
#include "pdf/test/input_event_util.h"
#include "pdf/test/mock_pdf_caret_client.h"
#include "pdf/test/mouse_event_builder.h"
#include "pdf/test/pdf_ink_test_helpers.h"
#include "pdf/test/test_helpers.h"
#include "pdf/ui/thumbnail.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "third_party/ink/src/ink/brush/brush.h"
#include "third_party/ink/src/ink/brush/type_matchers.h"
#include "third_party/ink/src/ink/geometry/affine_transform.h"
#include "third_party/ink/src/ink/strokes/input/stroke_input_batch.h"
#include "third_party/ink/src/ink/strokes/input/type_matchers.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/cursor/cursor.h"
#include "ui/base/cursor/mojom/cursor_type.mojom.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/vector2d_f.h"

using testing::_;
using testing::ElementsAre;
using testing::ElementsAreArray;
using testing::Field;
using testing::HasSubstr;
using testing::InSequence;
using testing::Matcher;
using testing::NiceMock;
using testing::Pair;
using testing::Pointwise;
using testing::Return;
using testing::SizeIs;

namespace chrome_pdf {

namespace {

constexpr base::TimeDelta kInputTimeIncrement = base::Milliseconds(4);

// Some commonly used points with InitializeSimpleSinglePageBasicLayout().
constexpr gfx::PointF kLeftVerticalStrokePoint1(10.0f, 15.0f);
constexpr gfx::PointF kLeftVerticalStrokePoint2(10.0f, 35.0f);
constexpr gfx::PointF kRightVerticalStrokePoint1(40.0f, 15.0f);
constexpr gfx::PointF kRightVerticalStrokePoint2(40.0f, 35.0f);

// Constants to support a layout of 2 pages, arranged vertically with a small
// gap between them.
constexpr gfx::RectF kVerticalLayout2Pages[] = {
    gfx::RectF(/*x=*/5.0f,
               /*y=*/5.0f,
               /*width=*/50.0f,
               /*height=*/60.0f),
    gfx::RectF(/*x=*/5.0f,
               /*y=*/70.0f,
               /*width=*/50.0f,
               /*height=*/60.0f),
};

// Some commonly used points in relation to `kVerticalLayout2Pages`.
constexpr gfx::PointF kTwoPageVerticalLayoutPointOutsidePages(10.0f, 0.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutPoint1InsidePage0(10.0f, 10.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutPoint2InsidePage0(15.0f, 15.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutPoint3InsidePage0(20.0f, 15.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutPoint4InsidePage0(10.0f, 20.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutPoint1InsidePage1(10.0f, 75.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutPoint2InsidePage1(15.0f, 80.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutPoint3InsidePage1(20.0f, 80.0f);

// Canonical points after stroking horizontal & vertical lines with some
// commonly used points.
// Horizontal line uses: kTwoPageVerticalLayoutPoint2InsidePage0 to
//                       kTwoPageVerticalLayoutPoint3InsidePage0
//                   or: kTwoPageVerticalLayoutPoint2InsidePage1 to
//                       kTwoPageVerticalLayoutPoint3InsidePage1
// Vertical line uses:   kTwoPageVerticalLayoutPoint1InsidePage0 to
//                       kTwoPageVerticalLayoutPoint4InsidePage0
constexpr gfx::PointF kTwoPageVerticalLayoutHorzLinePoint0Canonical(10.0f,
                                                                    10.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutHorzLinePoint1Canonical(15.0f,
                                                                    10.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutVertLinePoint0Canonical(5.0f, 5.0f);
constexpr gfx::PointF kTwoPageVerticalLayoutVertLinePoint1Canonical(5.0f,
                                                                    15.0f);

// The inputs for a stroke that starts in first page, leaves the bounds of that
// page, but then moves back into the page results in two strokes.
constexpr gfx::PointF kTwoPageVerticalLayoutPageExitAndReentryPoints[] = {
    gfx::PointF(10.0f, 5.0f), gfx::PointF(10.0f, 0.0f),
    gfx::PointF(15.0f, 0.0f), gfx::PointF(15.0f, 5.0f),
    gfx::PointF(15.0f, 10.0f)};
// The two strokes created by the inputs above.
constexpr gfx::PointF kTwoPageVerticalLayoutPageExitAndReentryStroke1[] = {
    gfx::PointF(5.0f, 5.0f), gfx::PointF(5.0f, 0.0f)};
constexpr gfx::PointF kTwoPageVerticalLayoutPageExitAndReentryStroke2[] = {
    gfx::PointF(10.0f, 0.0f), gfx::PointF(10.0f, 5.0f),
    gfx::PointF(15.0f, 10.0f)};

// The stroke inputs for vertical and horizontal lines in the pages.  The
// `.time` fields intentionally get a common value, to match the behavior of
// `MouseEventBuilder`.
constexpr auto kTwoPageVerticalLayoutHorzLinePage0Inputs =
    std::to_array<PdfInkInputData>({
        {kTwoPageVerticalLayoutHorzLinePoint0Canonical, base::Seconds(0)},
        {kTwoPageVerticalLayoutHorzLinePoint1Canonical, kInputTimeIncrement},
    });
constexpr auto kTwoPageVerticalLayoutVertLinePage0Inputs =
    std::to_array<PdfInkInputData>({
        {kTwoPageVerticalLayoutVertLinePoint0Canonical, base::Seconds(0)},
        {kTwoPageVerticalLayoutVertLinePoint1Canonical, kInputTimeIncrement},
    });
constexpr auto kTwoPageVerticalLayoutHorzLinePage1Inputs =
    std::to_array<PdfInkInputData>({
        {kTwoPageVerticalLayoutHorzLinePoint0Canonical, base::Seconds(0)},
        {kTwoPageVerticalLayoutHorzLinePoint1Canonical, kInputTimeIncrement},
    });

// Commonly used test brush color. The color corresponds to "Yellow 1" for pen
// brushes and "Light Yellow" for highlighter brushes. It is also "Yellow 1" for
// text annotations.
constexpr SkColor kYellow = SkColorSetRGB(0xFD, 0xD6, 0x63);

// Commonly used test brush color and message params. The color corresponds to
// "Red 1" for pen brushes and "Light Red" for highlighter brushes.
constexpr SkColor kRedColor = SkColorSetRGB(0xF2, 0x8B, 0x82);
constexpr TestAnnotationBrushMessageParams kRedBrushParams{kRedColor,
                                                           /*size=*/6.0};

// Matcher for ink::Stroke objects against their expected brush and inputs.
MATCHER_P(InkStrokeEq, expected_brush, "") {
  const auto& [actual_stroke, expected_inputs] = arg;
  const auto brush_matcher = ink::BrushEq(expected_brush);
  const auto input_matcher = ink::StrokeInputBatchEq(expected_inputs);
  return testing::Matches(brush_matcher)(actual_stroke->GetBrush()) &&
         testing::Matches(input_matcher)(actual_stroke->GetInputs());
}

// Matcher for ink::Stroke objects against an expected brush color.
MATCHER_P(InkStrokeBrushColorEq, expected_color, "") {
  return chrome_pdf::GetSkColorFromInkBrush(arg.GetBrush()) == expected_color;
}

// Matcher for ink::Stroke objects against an expected brush size.
MATCHER_P(InkStrokeBrushSizeEq, expected_size, "") {
  return arg.GetBrush().GetSize() == expected_size;
}

// Matcher for ink::Stroke objects against an expected drawing brush type.
// A pen is opaque while a highlighter has transparency, so a drawing
// brush type can be deduced from the ink::Stroke's brush.
MATCHER_P(InkStrokeDrawingBrushTypeEq, expected_type, "") {
  const float opacity = GetOpacityMultiplierFromBrush(arg.GetBrush());
  if (expected_type == PdfInkBrush::Type::kPen) {
    return opacity == 1.0f;
  }

  CHECK_EQ(expected_type, PdfInkBrush::Type::kHighlighter);
  return opacity == 0.4f;
}

// Matcher for cursor with a custom bitmap against expected dimensions.
MATCHER_P(CursorBitmapImageSizeEq, dimensions, "") {
  return arg.type() == ui::mojom::CursorType::kCustom &&
         arg.custom_bitmap().dimensions() == dimensions;
}

// Matcher for keyboard events against the expected key and modifiers.
MATCHER_P2(WebKeyboardEventEq, key, modifiers, "") {
  if (arg.windows_key_code != key) {
    *result_listener << "Expected key: " << key
                     << " actual: " << arg.windows_key_code;
    return false;
  }
  if (arg.GetModifiers() != modifiers) {
    *result_listener << "Expected modifiers: " << modifiers
                     << " actual: " << arg.GetModifiers();
    return false;
  }
  return true;
}

base::DictValue CreateGetAnnotationBrushMessage(const std::string& brush_type) {
  auto message = base::DictValue()
                     .Set("type", "getAnnotationBrush")
                     .Set("messageId", "foo");
  if (!brush_type.empty()) {
    message.Set("brushType", brush_type);
  }
  return message;
}

class MockPdfCaret : public PdfCaret {
 public:
  explicit MockPdfCaret(PdfCaretClient* client) : PdfCaret(client) {}
  MockPdfCaret(const MockPdfCaret&) = delete;
  MockPdfCaret& operator=(const MockPdfCaret&) = delete;
  ~MockPdfCaret() override = default;

  // PdfCaret:
  MOCK_METHOD(bool, OnKeyDown, (ui::KeyboardCode key, int modifiers), (override));
};

class PdfInkModuleMetricsTestBase {
 protected:
  static constexpr char kHighlighterColorMetric[] =
      "PDF.Ink2StrokeHighlighterColor";
  static constexpr char kHighlighterSizeMetric[] =
      "PDF.Ink2StrokeHighlighterSize";
  static constexpr char kInputDeviceMetric[] = "PDF.Ink2StrokeInputDeviceType";
  static constexpr char kTypeMetric[] = "PDF.Ink2StrokeBrushType";

  base::HistogramTester& histograms() { return histograms_; }

 private:
  base::HistogramTester histograms_;
};

class PdfInkModuleTest : public testing::TestWithParam<InkTestVariation> {
 public:
  void SetUp() override {
    feature_list_.InitAndEnableFeatureWithParameters(
        chrome_pdf::features::kPdfInk2,
        {
            {features::kPdfInk2TextAnnotations.name,
             base::ToString(UseTextAnnotations())},
        });
    ink_module_ = std::make_unique<PdfInkModule>(client_);
  }

 protected:
  bool UseTextAnnotations() const { return GetParam().use_text_annotations; }

  void EnableDrawAnnotationMode() {
    EXPECT_TRUE(ink_module().OnMessage(
        CreateSetAnnotationModeMessageForTesting(InkAnnotationMode::kDraw)));
    EXPECT_TRUE(ink_module().enabled());
  }

  void VerifyAndClearExpectations() {
    testing::Mock::VerifyAndClearExpectations(this);
  }

  FakePdfInkModuleClient& client() { return client_; }
  PdfInkModule& ink_module() { return *ink_module_; }
  const PdfInkModule& ink_module() const { return *ink_module_; }

 private:
  base::test::ScopedFeatureList feature_list_;

  NiceMock<FakePdfInkModuleClient> client_;
  std::unique_ptr<PdfInkModule> ink_module_;
};

}  // namespace

TEST_P(PdfInkModuleTest, UnknownMessage) {
  EXPECT_FALSE(
      ink_module().OnMessage(base::DictValue().Set("type", "nonInkMessage")));
}

TEST_P(PdfInkModuleTest, HandleGetAllTextAnnotationsMessage) {
  std::vector<gfx::RectF> layouts(2, gfx::RectF(0, 0, 100, 100));
  client().set_page_layouts(layouts);

  std::vector<InkTextBox> test_boxes;
  test_boxes.push_back(InkTextBox(
      /*id=*/42, SampleInkTextBoxAttributesWithText("Hello World from Test!")));

  DocumentInkTextBoxesMap map;
  map[0] = std::move(test_boxes);

  EXPECT_CALL(client(), LoadTextAnnotationsFromPdf())
      .WillOnce(Return(std::move(map)));

  EXPECT_CALL(client(), PostMessage).WillOnce([](const base::DictValue& dict) {
    auto expected = base::test::ParseJsonDict(R"({
            "type": "getAllTextAnnotationsReply",
            "messageId": "bar",
            "annotations": [
              {
                "text": "Hello World from Test!",
                "pageIndex": 0,
                "pdfZoom": 1.0,
                "textOrientation": 1,
                "textBoxRect": {
                  "height": 50.0,
                  "locationX": 10.0,
                  "locationY": 20.0,
                  "width": 100.0
                },
                "textAttributes": {
                  "typeface": "monospace",
                  "size": 12.0,
                  "color": {
                    "r": 0,
                    "g": 0,
                    "b": 255
                  },
                  "alignment": "center",
                  "styles": {
                    "bold": false,
                    "italic": true,
                    "strikethrough": false,
                    "underline": false
                  }
                },
                "viewportOrientation": 0
              }
            ]
        })");
    EXPECT_THAT(dict, base::test::DictionaryHasValues(expected));
  });

  base::DictValue message = base::DictValue()
                                .Set("type", "getAllTextAnnotations")
                                .Set("messageId", "bar");

  EXPECT_TRUE(ink_module().OnMessage(message));
}

// Verify that a get eraser message gets the eraser parameters.
TEST_P(PdfInkModuleTest, HandleGetAnnotationBrushMessageEraser) {
  EnableDrawAnnotationMode();

  EXPECT_CALL(client(), PostMessage).WillOnce([](const base::DictValue& dict) {
    auto expected = base::test::ParseJsonDict(R"({
            "type": "getAnnotationBrushReply",
            "messageId": "foo",
            "data": {
              "type": "eraser",
            },
        })");
    EXPECT_THAT(dict, base::test::DictionaryHasValues(expected));
  });

  EXPECT_TRUE(
      ink_module().OnMessage(CreateGetAnnotationBrushMessage("eraser")));
}

// Verify that a get pen message gets the pen brush parameters.
TEST_P(PdfInkModuleTest, HandleGetAnnotationBrushMessagePen) {
  EnableDrawAnnotationMode();

  EXPECT_CALL(client(), PostMessage).WillOnce([](const base::DictValue& dict) {
    auto expected = base::test::ParseJsonDict(R"({
            "type": "getAnnotationBrushReply",
            "messageId": "foo",
            "data": {
              "type": "pen",
              "size": 3.0,
              "color": {
                "r": 0,
                "g": 0,
                "b": 0,
              },
            },
        })");
    EXPECT_THAT(dict, base::test::DictionaryHasValues(expected));
  });

  EXPECT_TRUE(ink_module().OnMessage(CreateGetAnnotationBrushMessage("pen")));
}

// Verify that a get highlighter message gets the highlighter brush parameters.
TEST_P(PdfInkModuleTest, HandleGetAnnotationBrushMessageHighlighter) {
  EnableDrawAnnotationMode();

  EXPECT_CALL(client(), PostMessage).WillOnce([](const base::DictValue& dict) {
    auto expected = base::test::ParseJsonDict(R"({
            "type": "getAnnotationBrushReply",
            "messageId": "foo",
            "data": {
              "type": "highlighter",
              "size": 8.0,
              "color": {
                "r": 242,
                "g": 139,
                "b": 130,
              },
            },
        })");
    EXPECT_THAT(dict, base::test::DictionaryHasValues(expected));
  });

  EXPECT_TRUE(
      ink_module().OnMessage(CreateGetAnnotationBrushMessage("highlighter")));
}

// Verify that a get brush message without a parameter gets the default brush
// parameters.
TEST_P(PdfInkModuleTest, HandleGetAnnotationBrushMessageDefault) {
  EnableDrawAnnotationMode();

  EXPECT_CALL(client(), PostMessage).WillOnce([](const base::DictValue& dict) {
    auto expected = base::test::ParseJsonDict(R"({
            "type": "getAnnotationBrushReply",
            "messageId": "foo",
            "data": {
              "type": "pen",
              "size": 3.0,
              "color": {
                "r": 0,
                "g": 0,
                "b": 0,
              },
            },
        })");
    EXPECT_THAT(dict, base::test::DictionaryHasValues(expected));
  });

  EXPECT_TRUE(ink_module().OnMessage(CreateGetAnnotationBrushMessage("")));
}

// Verify that a get brush message without a parameter gets the current brush
// parameters if the brush has changed from the default brush.
TEST_P(PdfInkModuleTest, HandleGetAnnotationBrushMessageCurrent) {
  EnableDrawAnnotationMode();

  // Set the brush to eraser.
  EXPECT_TRUE(ink_module().OnMessage(
      CreateSetAnnotationBrushMessageForTesting("eraser", nullptr)));

  EXPECT_CALL(client(), PostMessage).WillOnce([](const base::DictValue& dict) {
    auto expected = base::test::ParseJsonDict(R"({
            "type": "getAnnotationBrushReply",
            "messageId": "foo",
            "data": {
              "type": "eraser",
            },
        })");
    EXPECT_THAT(dict, base::test::DictionaryHasValues(expected));
  });

  EXPECT_TRUE(ink_module().OnMessage(CreateGetAnnotationBrushMessage("")));
}

// Verify that a set eraser message sets the annotation brush to an eraser. i.e.
// There is no `PdfInkBrush`.
TEST_P(PdfInkModuleTest, HandleSetAnnotationBrushMessageEraser) {
  EnableDrawAnnotationMode();

  base::DictValue message =
      CreateSetAnnotationBrushMessageForTesting("eraser", nullptr);
  EXPECT_TRUE(ink_module().OnMessage(message));

  const PdfInkBrush* brush = ink_module().GetPdfInkBrushForTesting();
  EXPECT_FALSE(brush);
}

// Verify that a set pen message sets the annotation brush to a pen, with the
// given params.
TEST_P(PdfInkModuleTest, HandleSetAnnotationBrushMessagePen) {
  EnableDrawAnnotationMode();

  // Select the "Yellow 1" color.
  TestAnnotationBrushMessageParams message_params{kYellow,
                                                  /*size=*/8.0};
  base::DictValue message =
      CreateSetAnnotationBrushMessageForTesting("pen", &message_params);
  EXPECT_TRUE(ink_module().OnMessage(message));

  const PdfInkBrush* brush = ink_module().GetPdfInkBrushForTesting();
  ASSERT_TRUE(brush);

  const ink::Brush& ink_brush = brush->ink_brush();
  EXPECT_EQ(kYellow, GetSkColorFromInkBrush(ink_brush));
  EXPECT_EQ(8.0f, ink_brush.GetSize());
  ASSERT_EQ(1u, ink_brush.CoatCount());
  const ink::BrushCoat& coat = ink_brush.GetCoats()[0];
  EXPECT_EQ(1.0f, coat.tip.corner_rounding);
  EXPECT_EQ(1.0f, GetOpacityMultiplierFromBrush(ink_brush));
}

// Verify that a set highlighter message sets the annotation brush to a
// highlighter, with the given params.
TEST_P(PdfInkModuleTest, HandleSetAnnotationBrushMessageHighlighter) {
  EnableDrawAnnotationMode();

  // Select the "Light Yellow" color.
  TestAnnotationBrushMessageParams message_params{kYellow,
                                                  /*size=*/4.5};
  base::DictValue message =
      CreateSetAnnotationBrushMessageForTesting("highlighter", &message_params);
  EXPECT_TRUE(ink_module().OnMessage(message));

  const PdfInkBrush* brush = ink_module().GetPdfInkBrushForTesting();
  ASSERT_TRUE(brush);

  const ink::Brush& ink_brush = brush->ink_brush();
  EXPECT_EQ(kYellow, GetSkColorFromInkBrush(ink_brush));
  EXPECT_EQ(4.5f, ink_brush.GetSize());
  ASSERT_EQ(1u, ink_brush.CoatCount());
  const ink::BrushCoat& coat = ink_brush.GetCoats()[0];
  EXPECT_EQ(0.0f, coat.tip.corner_rounding);
  EXPECT_EQ(0.4f, GetOpacityMultiplierFromBrush(ink_brush));
}

// Verify that brushes with zero color values can be set as the annotation
// brush.
TEST_P(PdfInkModuleTest, HandleSetAnnotationBrushMessageColorZero) {
  EnableDrawAnnotationMode();

  TestAnnotationBrushMessageParams message_params{
      SkColorSetRGB(0x00, 0x00, 0x00),
      /*size=*/4.5};
  base::DictValue message =
      CreateSetAnnotationBrushMessageForTesting("pen", &message_params);
  EXPECT_TRUE(ink_module().OnMessage(message));

  const PdfInkBrush* brush = ink_module().GetPdfInkBrushForTesting();
  ASSERT_TRUE(brush);

  const ink::Brush& ink_brush = brush->ink_brush();
  EXPECT_EQ(SK_ColorBLACK, GetSkColorFromInkBrush(ink_brush));
  EXPECT_EQ(4.5f, ink_brush.GetSize());
  ASSERT_EQ(1u, ink_brush.CoatCount());
  const ink::BrushCoat& coat = ink_brush.GetCoats()[0];
  EXPECT_EQ(1.0f, coat.tip.corner_rounding);
  EXPECT_EQ(1.0f, GetOpacityMultiplierFromBrush(ink_brush));
}

TEST_P(PdfInkModuleTest, HandleSetAnnotationModeMessage) {
  EXPECT_CALL(client(), LoadV2InkPathsFromPdf())
      .WillOnce(Return(PdfInkModuleClient::DocumentV2InkPathShapesMap{
          {0,
           PdfInkModuleClient::PageV2InkPathShapesMap{
               {InkModeledShapeId(0), ink::PartitionedMesh()},
               {InkModeledShapeId(1), ink::PartitionedMesh()}}},
          {3,
           PdfInkModuleClient::PageV2InkPathShapesMap{
               {InkModeledShapeId(2), ink::PartitionedMesh()}}},
      }));

  const auto kShapeMapMatcher = ElementsAre(
      Pair(0, ElementsAre(Field(&PdfInkModule::LoadedV2ShapeState::id,
                                InkModeledShapeId(0)),
                          Field(&PdfInkModule::LoadedV2ShapeState::id,
                                InkModeledShapeId(1)))),
      Pair(3, ElementsAre(Field(&PdfInkModule::LoadedV2ShapeState::id,
                                InkModeledShapeId(2)))));

  EXPECT_FALSE(ink_module().enabled());

  base::DictValue message =
      CreateSetAnnotationModeMessageForTesting(InkAnnotationMode::kOff);

  EXPECT_TRUE(ink_module().OnMessage(message));
  EXPECT_FALSE(ink_module().enabled());
  EXPECT_TRUE(ink_module().loaded_v2_shapes_.empty());

  message.Set("mode", "draw");
  EXPECT_TRUE(ink_module().OnMessage(message));
  EXPECT_TRUE(ink_module().enabled());
  EXPECT_THAT(ink_module().loaded_v2_shapes_, kShapeMapMatcher);

  message.Set("mode", "off");
  EXPECT_TRUE(ink_module().OnMessage(message));
  EXPECT_FALSE(ink_module().enabled());
  EXPECT_THAT(ink_module().loaded_v2_shapes_, kShapeMapMatcher);

  if (UseTextAnnotations()) {
    message.Set("mode", "text");
    EXPECT_TRUE(ink_module().OnMessage(message));
    EXPECT_TRUE(ink_module().enabled());
    EXPECT_THAT(ink_module().loaded_v2_shapes_, kShapeMapMatcher);

    message.Set("mode", "off");
    EXPECT_TRUE(ink_module().OnMessage(message));
    EXPECT_FALSE(ink_module().enabled());
    EXPECT_THAT(ink_module().loaded_v2_shapes_, kShapeMapMatcher);
  }
}

TEST_P(PdfInkModuleTest, MaybeSetCursorWhenTogglingAnnotationMode) {
  // Toggle between annotations off vs. drawing.
  EXPECT_FALSE(ink_module().enabled());

  EXPECT_CALL(client(), UpdateInkCursor(_)).WillOnce([this]() {
    EXPECT_TRUE(ink_module().enabled());
  });

  base::DictValue message =
      CreateSetAnnotationModeMessageForTesting(InkAnnotationMode::kDraw);
  EXPECT_TRUE(ink_module().OnMessage(message));
  EXPECT_TRUE(ink_module().enabled());

  message.Set("mode", "off");
  EXPECT_TRUE(ink_module().OnMessage(message));
  EXPECT_FALSE(ink_module().enabled());
  VerifyAndClearExpectations();

  if (UseTextAnnotations()) {
    // Toggle between annotations off vs. text markup.
    EXPECT_CALL(client(), UpdateInkCursor(_));

    message.Set("mode", "text");
    EXPECT_TRUE(ink_module().OnMessage(message));
    EXPECT_TRUE(ink_module().enabled());

    message.Set("mode", "off");
    EXPECT_TRUE(ink_module().OnMessage(message));
    EXPECT_FALSE(ink_module().enabled());
    VerifyAndClearExpectations();

    // Toggle between annotations drawing vs. text markup.
    EXPECT_CALL(client(), UpdateInkCursor(_)).Times(3);

    message.Set("mode", "draw");
    EXPECT_TRUE(ink_module().OnMessage(message));
    EXPECT_TRUE(ink_module().enabled());

    message.Set("mode", "text");
    EXPECT_TRUE(ink_module().OnMessage(message));
    EXPECT_TRUE(ink_module().enabled());

    message.Set("mode", "draw");
    EXPECT_TRUE(ink_module().OnMessage(message));
    EXPECT_TRUE(ink_module().enabled());
  }
}

TEST_P(PdfInkModuleTest, MaybeSetCursorWhenChangingBrushes) {
  {
    InSequence seq;
    EXPECT_CALL(client(), UpdateInkCursor(_))
        .WillOnce([](const ui::Cursor& cursor) {
          ASSERT_EQ(ui::mojom::CursorType::kCustom, cursor.type());
          const SkBitmap& bitmap = cursor.custom_bitmap();
          EXPECT_EQ(6, bitmap.width());
          EXPECT_EQ(6, bitmap.height());
        });
    EXPECT_CALL(client(), UpdateInkCursor(_))
        .WillOnce([](const ui::Cursor& cursor) {
          ASSERT_EQ(ui::mojom::CursorType::kCustom, cursor.type());
          const SkBitmap& bitmap = cursor.custom_bitmap();
          EXPECT_EQ(20, bitmap.width());
          EXPECT_EQ(20, bitmap.height());
        });
    EXPECT_CALL(client(), UpdateInkCursor(_))
        .WillOnce([](const ui::Cursor& cursor) {
          ASSERT_EQ(ui::mojom::CursorType::kCustom, cursor.type());
          const SkBitmap& bitmap = cursor.custom_bitmap();
          EXPECT_EQ(6, bitmap.width());
          EXPECT_EQ(6, bitmap.height());
        });
  }

  EnableDrawAnnotationMode();

  TestAnnotationBrushMessageParams message_params{
      SkColorSetRGB(0x00, 0xFF, 0x00),
      /*size=*/16.0};
  base::DictValue message =
      CreateSetAnnotationBrushMessageForTesting("pen", &message_params);
  EXPECT_TRUE(ink_module().OnMessage(message));

  message = CreateSetAnnotationBrushMessageForTesting("eraser", nullptr);
  EXPECT_TRUE(ink_module().OnMessage(message));
}

TEST_P(PdfInkModuleTest, MaybeSetCursorWhenChangingZoom) {
  {
    InSequence seq;
    EXPECT_CALL(client(), UpdateInkCursor(_))
        .WillOnce([](const ui::Cursor& cursor) {
          ASSERT_EQ(ui::mojom::CursorType::kCustom, cursor.type());
          const SkBitmap& bitmap = cursor.custom_bitmap();
          EXPECT_EQ(6, bitmap.width());
          EXPECT_EQ(6, bitmap.height());
        });
    EXPECT_CALL(client(), UpdateInkCursor(_))
        .WillOnce([](const ui::Cursor& cursor) {
          ASSERT_EQ(ui::mojom::CursorType::kCustom, cursor.type());
          const SkBitmap& bitmap = cursor.custom_bitmap();
          EXPECT_EQ(20, bitmap.width());
          EXPECT_EQ(20, bitmap.height());
        });
    EXPECT_CALL(client(), UpdateInkCursor(_))
        .WillOnce([](const ui::Cursor& cursor) {
          ASSERT_EQ(ui::mojom::CursorType::kCustom, cursor.type());
          const SkBitmap& bitmap = cursor.custom_bitmap();
          EXPECT_EQ(10, bitmap.width());
          EXPECT_EQ(10, bitmap.height());
        });
  }

  EnableDrawAnnotationMode();

  TestAnnotationBrushMessageParams message_params{
      SkColorSetRGB(0x00, 0xFF, 0x00),
      /*size=*/16.0};
  base::DictValue message =
      CreateSetAnnotationBrushMessageForTesting("pen", &message_params);
  EXPECT_TRUE(ink_module().OnMessage(message));

  client().set_zoom(0.5f);
  ink_module().OnGeometryChanged();
}

class PdfInkModuleTextTest : public testing::Test {
 public:
  void SetUp() override {
    feature_list_.InitAndEnableFeatureWithParameters(
        chrome_pdf::features::kPdfInk2,
        {
            {features::kPdfInk2TextAnnotations.name, "true"},
        });
    ink_module_ = std::make_unique<PdfInkModule>(client_);
  }

 protected:
  FakePdfInkModuleClient& client() { return client_; }
  PdfInkModule& ink_module() { return *ink_module_; }
  const PdfInkModule& ink_module() const { return *ink_module_; }

  void LoadSampleTextAnnotation() {
    static constexpr int kPageIndex = 3;
    static constexpr InkLoadedTextId kLoadedTextId{0};
    static constexpr char kOriginalText[] = "hi";

    std::vector<gfx::RectF> layouts(4, gfx::RectF(0, 0, 100, 100));
    client().set_page_layouts(layouts);

    std::vector<InkTextBox> test_boxes;
    InkTextBox test_box(
        /*id=*/42, InkTextBoxAttributes{
                       .rect = gfx::RectF(10.0f, 20.0f, 100.0f, 15.0f),
                       .color = kYellow,
                       .css_font_size = 12.0f,
                       .typeface = TextTypeface::kSerif,
                       .alignment = TextAlignment::kCenter,
                       .orientation = 1,
                       .viewport_orientation = PageOrientation::kOriginal,
                       .styles =
                           {
                               .is_bold = true,
                               .is_italic = true,
                               .is_strikethrough = true,
                               .is_underline = true,
                           },
                       .text = kOriginalText,
                   });
    test_box.ink_loaded_text_id = kLoadedTextId;
    test_boxes.push_back(std::move(test_box));

    DocumentInkTextBoxesMap map;
    map[kPageIndex] = std::move(test_boxes);

    EXPECT_CALL(client(), LoadTextAnnotationsFromPdf())
        .WillOnce(Return(std::move(map)));

    base::DictValue message = base::DictValue()
                                  .Set("type", "getAllTextAnnotations")
                                  .Set("messageId", "bar");
    EXPECT_TRUE(ink_module().OnMessage(message));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  void InitializeLoadedTextAnnotations(size_t count) {
    std::vector<gfx::RectF> layouts(1, gfx::RectF(0, 0, 100, 100));
    client().set_page_layouts(layouts);

    std::vector<InkTextBox> text_boxes_loaded_from_pdf;
    for (size_t i = 0; i < count; ++i) {
      text_boxes_loaded_from_pdf.push_back(
          InkTextBox(/*id=*/static_cast<int>(i + 1),
                     SampleInkTextBoxAttributesWithText(
                         base::StringPrintf("Box %zu", i))));
    }

    DocumentInkTextBoxesMap map;
    map[0] = std::move(text_boxes_loaded_from_pdf);

    EXPECT_CALL(client(), LoadTextAnnotationsFromPdf())
        .WillOnce(Return(std::move(map)));
    EXPECT_CALL(client(), PostMessage);

    base::DictValue message = base::DictValue()
                                  .Set("type", "getAllTextAnnotations")
                                  .Set("messageId", "bar");
    EXPECT_TRUE(ink_module().OnMessage(message));
  }

  void PerformUndo() {
    EXPECT_TRUE(
        ink_module().OnMessage(CreateSetAnnotationUndoRedoMessageForTesting(
            TestAnnotationUndoRedoMessageType::kUndo)));
  }
  void PerformRedo() {
    EXPECT_TRUE(
        ink_module().OnMessage(CreateSetAnnotationUndoRedoMessageForTesting(
            TestAnnotationUndoRedoMessageType::kRedo)));
  }

  void RunNegativeTextAnnotationMetricsTestScenarios(
      int frontend_id,
      FontId font_id,
      int page_index,
      double pdf_zoom,
      const base::HistogramTester& histograms,
      const std::vector<std::pair<std::string, int>>& expected_counts) {
    {
      // Starting an edit and aborting it does not record any new histograms.
      EXPECT_TRUE(
          ink_module().OnMessage(CreateEditTextAnnotationMessage(frontend_id)));
      base::DictValue data = SampleFinishTextAnnotationData(
          frontend_id, font_id, page_index, pdf_zoom);
      data.Set("isEdited", false);

      EXPECT_TRUE(ink_module().OnMessage(
          CreateFinishTextAnnotationMessage(std::move(data))));

      for (const auto& [metric_name, count] : expected_counts) {
        histograms.ExpectTotalCount(metric_name, count);
      }
    }

    {
      // Undo does not record any new histograms.
      EXPECT_TRUE(
          ink_module().OnMessage(CreateDeleteTextAnnotationMessageWithSource(
              frontend_id, page_index, /*source=*/"undo")));
      PerformUndo();

      for (const auto& [metric_name, count] : expected_counts) {
        histograms.ExpectTotalCount(metric_name, count);
      }
    }

    {
      // Redo does not record any new histograms.
      base::DictValue data = SampleFinishTextAnnotationDataWithSource(
          frontend_id, font_id, page_index, pdf_zoom, /*source=*/"redo");

      EXPECT_TRUE(ink_module().OnMessage(
          CreateFinishTextAnnotationMessage(std::move(data))));
      PerformRedo();

      for (const auto& [metric_name, count] : expected_counts) {
        histograms.ExpectTotalCount(metric_name, count);
      }
    }

    {
      // Deletion does not record any new histograms.
      EXPECT_TRUE(ink_module().OnMessage(
          CreateDeleteTextAnnotationMessage(frontend_id, page_index)));

      for (const auto& [metric_name, count] : expected_counts) {
        histograms.ExpectTotalCount(metric_name, count);
      }
    }
  }

 private:
  base::test::ScopedFeatureList feature_list_;

  NiceMock<FakePdfInkModuleClient> client_;
  std::unique_ptr<PdfInkModule> ink_module_;
};

TEST_F(PdfInkModuleTextTest, HandleEditTextAnnotationMessage) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr InkTextId kBackendId(0);
  static constexpr float kAscent = 0.5f;

  {
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    EXPECT_CALL(client(),
                DrawText(kPageIndex, kBackendId, _, kAscent, kPdfZoom, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kBackendId),
                                                        /*active=*/false));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(
        ink_module().OnMessage(CreateEditTextAnnotationMessage(kFrontendId)));
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest, HandleFinishTextAnnotationMessageNew) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId(0);
  static constexpr float kAscent = 0.5f;

  base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                        kPageIndex, kPdfZoom);

  base::ListValue typefaces;
  typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
  data.Set("newTypefaces", std::move(typefaces));

  InSequence seq;
  EXPECT_CALL(client(), AddFont(kFontId, HasSubstr(base::ToString(*kFontId)),
                                ElementsAreArray(kTypefaceBlob)));
  EXPECT_CALL(client(),
              DrawText(kPageIndex, kTextId,
                       ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                       kPdfZoom, SampleInkTextBoxAttributesMatcher()));
  EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
  EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

  EXPECT_TRUE(ink_module().OnMessage(
      CreateFinishTextAnnotationMessage(std::move(data))));
}

TEST_F(PdfInkModuleTextTest, HandleFinishTextAnnotationMessageColorMetrics) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});

  base::HistogramTester histograms;
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationColor", 0);

  {
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    // Change color to Cyan1 (#78d9ec)
    base::DictValue text_attributes = SampleTextAttributesDict();
    text_attributes.Set(
        "color", base::DictValue().Set("r", 120).Set("g", 217).Set("b", 236));
    data.Set("textAttributes", std::move(text_attributes));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationColor",
                                  TextAnnotationColor::kCyan1, 1);
  }

  {
    // Send an edited message with Cyan3 (#12a4af)
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit;
    typefaces_edit.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit));

    base::DictValue text_attributes_edit = SampleTextAttributesDict();
    text_attributes_edit.Set(
        "color", base::DictValue().Set("r", 18).Set("g", 164).Set("b", 175));
    data.Set("textAttributes", std::move(text_attributes_edit));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationColor",
                                 TextAnnotationColor::kCyan3, 1);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationColor", 2);
  }

  RunNegativeTextAnnotationMetricsTestScenarios(
      kFrontendId, kFontId, kPageIndex, kPdfZoom, histograms,
      {{"PDF.Ink2TextAnnotationColor", 2}});
}

TEST_F(PdfInkModuleTextTest, HandleFinishTextAnnotationMessageTypefaceMetrics) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});

  base::HistogramTester histograms;
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationTypeface", 0);

  {
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    base::DictValue text_attributes = SampleTextAttributesDict();
    text_attributes.Set("typeface", "sans-serif");
    data.Set("textAttributes", std::move(text_attributes));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationTypeface",
                                  TextTypeface::kSansSerif, 1);
  }

  {
    // Send an edited message with monospace
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit;
    typefaces_edit.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit));

    base::DictValue text_attributes_edit = SampleTextAttributesDict();
    text_attributes_edit.Set("typeface", "monospace");
    data.Set("textAttributes", std::move(text_attributes_edit));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationTypeface",
                                 TextTypeface::kMonospace, 1);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationTypeface", 2);
  }

  {
    // Send another edited message with serif
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit2;
    typefaces_edit2.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit2));

    base::DictValue text_attributes_edit2 = SampleTextAttributesDict();
    text_attributes_edit2.Set("typeface", "serif");
    data.Set("textAttributes", std::move(text_attributes_edit2));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationTypeface",
                                 TextTypeface::kSerif, 1);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationTypeface", 3);
  }

  RunNegativeTextAnnotationMetricsTestScenarios(
      kFrontendId, kFontId, kPageIndex, kPdfZoom, histograms,
      {{"PDF.Ink2TextAnnotationTypeface", 3}});
}

TEST_F(PdfInkModuleTextTest,
       HandleFinishTextAnnotationMessageAlignmentMetrics) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});

  base::HistogramTester histograms;
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationAlignment", 0);

  {
    // Send an edited message with left alignment.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    base::DictValue text_attributes = SampleTextAttributesDict();
    text_attributes.Set("alignment", "left");
    data.Set("textAttributes", std::move(text_attributes));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationAlignment",
                                  TextAlignment::kLeft, 1);
  }

  {
    // Send an edited message with center alignment.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit;
    typefaces_edit.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit));

    base::DictValue text_attributes_edit = SampleTextAttributesDict();
    text_attributes_edit.Set("alignment", "center");
    data.Set("textAttributes", std::move(text_attributes_edit));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationAlignment",
                                 TextAlignment::kCenter, 1);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationAlignment", 2);
  }

  {
    // Send an edited message with right alignment.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit2;
    typefaces_edit2.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit2));

    base::DictValue text_attributes_edit2 = SampleTextAttributesDict();
    text_attributes_edit2.Set("alignment", "right");
    data.Set("textAttributes", std::move(text_attributes_edit2));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationAlignment",
                                 TextAlignment::kRight, 1);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationAlignment", 3);
  }

  RunNegativeTextAnnotationMetricsTestScenarios(
      kFrontendId, kFontId, kPageIndex, kPdfZoom, histograms,
      {{"PDF.Ink2TextAnnotationAlignment", 3}});
}

TEST_F(PdfInkModuleTextTest, HandleFinishTextAnnotationMessageStyleMetrics) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});

  base::HistogramTester histograms;
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationBold", 0);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationItalic", 0);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationStrikethrough", 0);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationUnderline", 0);

  {
    // Send an edited message with bold=true, italic=false, strikethrough=false,
    // underline=false.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    base::DictValue text_attributes = SampleTextAttributesDict();
    text_attributes.Set("styles", base::DictValue()
                                      .Set("bold", true)
                                      .Set("italic", false)
                                      .Set("strikethrough", false)
                                      .Set("underline", false));
    data.Set("textAttributes", std::move(text_attributes));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationBold", true, 1);
    histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationItalic", false, 1);
    histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationStrikethrough", false,
                                  1);
    histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationUnderline", false, 1);
  }

  {
    // Send an edited message with bold=false, italic=true,
    // strikethrough=false, underline=false.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit;
    typefaces_edit.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit));

    base::DictValue text_attributes_edit = SampleTextAttributesDict();
    text_attributes_edit.Set("styles", base::DictValue()
                                           .Set("bold", false)
                                           .Set("italic", true)
                                           .Set("strikethrough", false)
                                           .Set("underline", false));
    data.Set("textAttributes", std::move(text_attributes_edit));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationBold", false, 1);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationItalic", true, 1);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationStrikethrough", false,
                                 2);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationUnderline", false, 2);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationBold", 2);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationItalic", 2);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationStrikethrough", 2);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationUnderline", 2);
  }

  {
    // Send an edited message with bold=false, italic=false,
    // strikethrough=true, underline=false.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit;
    typefaces_edit.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit));

    base::DictValue text_attributes_edit = SampleTextAttributesDict();
    text_attributes_edit.Set("styles", base::DictValue()
                                           .Set("bold", false)
                                           .Set("italic", false)
                                           .Set("strikethrough", true)
                                           .Set("underline", false));
    data.Set("textAttributes", std::move(text_attributes_edit));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationBold", false, 2);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationItalic", false, 2);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationStrikethrough", true,
                                 1);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationUnderline", false, 3);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationBold", 3);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationItalic", 3);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationStrikethrough", 3);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationUnderline", 3);
  }

  {
    // Send an edited message with bold=false, italic=false,
    // strikethrough=false, underline=true.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit;
    typefaces_edit.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit));

    base::DictValue text_attributes_edit = SampleTextAttributesDict();
    text_attributes_edit.Set("styles", base::DictValue()
                                           .Set("bold", false)
                                           .Set("italic", false)
                                           .Set("strikethrough", false)
                                           .Set("underline", true));
    data.Set("textAttributes", std::move(text_attributes_edit));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationBold", false, 3);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationItalic", false, 3);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationStrikethrough", false,
                                 3);
    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationUnderline", true, 1);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationBold", 4);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationItalic", 4);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationStrikethrough", 4);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationUnderline", 4);
  }

  RunNegativeTextAnnotationMetricsTestScenarios(
      kFrontendId, kFontId, kPageIndex, kPdfZoom, histograms,
      {{"PDF.Ink2TextAnnotationBold", 4},
       {"PDF.Ink2TextAnnotationItalic", 4},
       {"PDF.Ink2TextAnnotationStrikethrough", 4},
       {"PDF.Ink2TextAnnotationUnderline", 4}});
}

TEST_F(PdfInkModuleTextTest, HandleFinishTextAnnotationMessageSizeMetrics) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});

  base::HistogramTester histograms;
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationSize", 0);

  {
    // Send an edited message with size 12.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    base::DictValue text_attributes = SampleTextAttributesDict();
    text_attributes.Set("size", 12.0f);
    data.Set("textAttributes", std::move(text_attributes));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationSize", 12, 1);
  }

  {
    // Send an edited message with size 25.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    base::ListValue typefaces_edit;
    typefaces_edit.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces_edit));

    base::DictValue text_attributes_edit = SampleTextAttributesDict();
    text_attributes_edit.Set("size", 25.0f);
    data.Set("textAttributes", std::move(text_attributes_edit));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));

    histograms.ExpectBucketCount("PDF.Ink2TextAnnotationSize", 25, 1);
    histograms.ExpectTotalCount("PDF.Ink2TextAnnotationSize", 2);
  }

  RunNegativeTextAnnotationMetricsTestScenarios(
      kFrontendId, kFontId, kPageIndex, kPdfZoom, histograms,
      {{"PDF.Ink2TextAnnotationSize", 2}});
}

TEST_F(PdfInkModuleTextTest, HandleFinishTextAnnotationMessageNoEdit) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId0(0);
  static constexpr float kAscent = 0.5f;

  {
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    InSequence seq;
    EXPECT_CALL(client(), AddFont(kFontId, HasSubstr(base::ToString(*kFontId)),
                                  ElementsAreArray(kTypefaceBlob)));
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId0,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    data.Set("isEdited", false);

    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/true));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);
    EXPECT_CALL(client(), RequestThumbnail(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest, HandleFinishTextAnnotationMessageEdit) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId0(0);
  static constexpr InkTextId kTextId1(1);
  static constexpr float kAscent = 0.5f;

  {
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    InSequence seq;
    EXPECT_CALL(client(), AddFont(kFontId, HasSubstr(base::ToString(*kFontId)),
                                  ElementsAreArray(kTypefaceBlob)));
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId0,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    data.Set("text", "ah");

    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));
    EXPECT_CALL(client(),
                DrawText(kPageIndex, kTextId1,
                         ElementsAre(SampleInkTextLineMatcher(kFontId)),
                         kAscent, kPdfZoom,
                         SampleInkTextBoxAttributesMatcherWith(
                             "ah", PageOrientation::kOriginal)));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest, HandleDeleteTextAnnotationMessage) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId(0);
  static constexpr float kAscent = 0.5f;

  {
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    InSequence seq;
    EXPECT_CALL(client(), AddFont(kFontId, _, ElementsAreArray(kTypefaceBlob)));
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateDeleteTextAnnotationMessage(kFrontendId, kPageIndex)));
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest,
       HandleFinishTextAnnotationMessageUndoRedoForAddEdit) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId0(0);
  static constexpr InkTextId kTextId1(1);
  static constexpr float kAscent = 0.5f;

  {
    // Draw text annotation `kTextId0`.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    InSequence seq;
    EXPECT_CALL(client(), AddFont(kFontId, _, ElementsAreArray(kTypefaceBlob)));
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId0,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Undoing the text annotation is effectively a non-user deletion of
    // `kTextId0`.
    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(
        ink_module().OnMessage(CreateDeleteTextAnnotationMessageWithSource(
            kFrontendId, kPageIndex, /*source=*/"undo")));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Redo is effectively a non-user addition. It reuses `kTextId0`.
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"redo");

    InSequence seq;
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId0,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformRedo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // The next edit is effectively a deletion of `kTextId0` followed by an
    // addition. This uses the new `kTextId1`.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId1,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Undoing the edit is effectively a non-user deletion of `kTextId1`,
    // followed by an addition of `kTextId0`.
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"undo");

    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId1),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId1));
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId0,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Undoing the text annotation again is effectively another non-user
    // deletion of `kTextId0`.
    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(
        ink_module().OnMessage(CreateDeleteTextAnnotationMessageWithSource(
            kFrontendId, kPageIndex, /*source=*/"undo")));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Draw a new text annotation. It uses `kTextId0` again because the previous
    // use of `kTextId0` has been discarded in the undo/redo stack. Thus the ID
    // has been reclaimed for reuse.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    InSequence seq;
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId0,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), RequestThumbnail(kPageIndex, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest,
       HandleFinishTextAnnotationMessageUndoRedoForAddDelete) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId0(0);
  static constexpr float kAscent = 0.5f;

  {
    // Draw text annotation `kTextId0`.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    InSequence seq;
    EXPECT_CALL(client(), AddFont(kFontId, _, ElementsAreArray(kTypefaceBlob)));
    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId0,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Delete the text annotation.
    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateDeleteTextAnnotationMessage(kFrontendId, kPageIndex)));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Undoing the deletion is effectively a non-user draw of `kTextId0`.
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"undo");

    EXPECT_CALL(
        client(),
        DrawText(kPageIndex, kTextId0,
                 ElementsAre(SampleInkTextLineMatcher(kFontId)), kAscent,
                 kPdfZoom, SampleInkTextBoxAttributesMatcher()));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Redoing the deletion is effectively a non-user deletion of `kTextId0`.
    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(
        ink_module().OnMessage(CreateDeleteTextAnnotationMessageWithSource(
            kFrontendId, kPageIndex, /*source=*/"redo")));
    PerformRedo();
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest,
       HandleFinishTextAnnotationMessageLoadedDeleteUndoRedo) {
  static constexpr int kFrontendId = 0;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr InkLoadedTextId kLoadedTextId(0);
  static constexpr char kOriginalText[] = "hi";

  LoadSampleTextAnnotation();

  {
    // Delete the loaded text annotation (User action).
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/false));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateDeleteTextAnnotationMessage(kFrontendId, kPageIndex)));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Undo the deletion (Non-user action).
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"undo");
    data.Remove("mojoTextInfo");
    data.Set("text", kOriginalText);

    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/true));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Redo the deletion (Non-user action).
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/false));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(
        ink_module().OnMessage(CreateDeleteTextAnnotationMessageWithSource(
            kFrontendId, kPageIndex, /*source=*/"redo")));
    PerformRedo();
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest,
       HandleFinishTextAnnotationMessageLoadedModifyUndoRedo) {
  static constexpr int kFrontendId = 0;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr InkLoadedTextId kLoadedTextId(0);
  static constexpr InkTextId kNewTextId(0);
  static constexpr char kOriginalText[] = "hi";
  static constexpr char kModifiedText[] = "modified";
  static constexpr float kAscent = 0.5f;

  LoadSampleTextAnnotation();

  {
    // Modify the loaded text annotation (User action).
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    data.Set("text", kModifiedText);

    InSequence seq;
    // Deactivate loaded text and draw new text.
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/false));
    EXPECT_CALL(client(),
                DrawText(kPageIndex, kNewTextId, _, kAscent, kPdfZoom, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Undo the modification (Non-user action).
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"undo");
    data.Remove("mojoTextInfo");
    data.Set("text", kOriginalText);

    InSequence seq;
    // Deactivate new text and reactivate loaded text.
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kNewTextId),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kNewTextId));
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/true));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DrawText(_, _, _, _, _, _)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Redo the modification (Non-user action).
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"redo");
    data.Set("text", kModifiedText);

    InSequence seq;
    // Deactivate loaded text and draw new text.
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/false));
    EXPECT_CALL(client(),
                DrawText(kPageIndex, kNewTextId, _, kAscent, kPdfZoom, _));
    EXPECT_CALL(client(), AddFont(_, _, _)).Times(0);
    EXPECT_CALL(client(), DiscardText(_)).Times(0);

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformRedo();
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest,
       HandleFinishTextAnnotationMessageLoadedModifyUndoRedoRotatedViewport) {
  static constexpr int kFrontendId = 0;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId0(0);
  static constexpr InkLoadedTextId kLoadedTextId(0);
  static constexpr char kOriginalText[] = "hi";
  static constexpr char kModifiedText[] = "modified";
  static constexpr float kAscent = 0.5f;

  // Set viewport to 90 degrees CW.
  client().set_orientation(PageOrientation::kClockwise90);

  LoadSampleTextAnnotation();

  {
    // Modify the loaded text annotation (User action).
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    data.Set("text", kModifiedText);
    data.Set("viewportOrientation", 1);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/false));
    EXPECT_CALL(client(), AddFont(kFontId, _, ElementsAreArray(kTypefaceBlob)));
    EXPECT_CALL(client(),
                DrawText(kPageIndex, kTextId0,
                         ElementsAre(SampleInkTextLineMatcher(kFontId)),
                         kAscent, kPdfZoom,
                         SampleInkTextBoxAttributesMatcherWith(
                             kModifiedText, PageOrientation::kClockwise90)));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  // Rotate viewport to 180 degrees CW.
  client().set_orientation(PageOrientation::kClockwise180);

  {
    // Undo.
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"undo");
    data.Remove("mojoTextInfo");
    data.Set("text", kOriginalText);

    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/true));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Redo under the 180 degrees viewport rotation. It should retrieve the
    // cached commit-time viewport rotation.
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"redo");
    data.Set("text", kModifiedText);
    data.Set("viewportOrientation", 1);

    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kLoadedTextId),
                                                        /*active=*/false));
    EXPECT_CALL(client(),
                DrawText(kPageIndex, kTextId0,
                         ElementsAre(SampleInkTextLineMatcher(kFontId)),
                         kAscent, kPdfZoom,
                         SampleInkTextBoxAttributesMatcherWith(
                             kModifiedText, PageOrientation::kClockwise90)));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformRedo();
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest,
       HandleFinishTextAnnotationMessageUndoRedoRotatedViewport) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId0(0);
  static constexpr float kAscent = 0.5f;

  // Set viewport to 90 degrees CW.
  client().set_orientation(PageOrientation::kClockwise90);

  {
    // Draw text annotation `kTextId0` under 90 degrees viewport rotation.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    data.Set("viewportOrientation", 1);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    InSequence seq;
    EXPECT_CALL(client(), AddFont(kFontId, _, ElementsAreArray(kTypefaceBlob)));
    EXPECT_CALL(client(),
                DrawText(kPageIndex, kTextId0,
                         ElementsAre(SampleInkTextLineMatcher(kFontId)),
                         kAscent, kPdfZoom,
                         SampleInkTextBoxAttributesMatcherWith(
                             "hi", PageOrientation::kClockwise90)));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  // Rotate viewport to 180 degrees CW.
  client().set_orientation(PageOrientation::kClockwise180);

  {
    // Undo.
    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));

    EXPECT_TRUE(
        ink_module().OnMessage(CreateDeleteTextAnnotationMessageWithSource(
            kFrontendId, kPageIndex, /*source=*/"undo")));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Redo under the 180 degrees viewport rotation. It should retrieve the
    // cached commit-time viewport rotation.
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"redo");
    data.Set("viewportOrientation", 1);

    EXPECT_CALL(client(),
                DrawText(kPageIndex, kTextId0,
                         ElementsAre(SampleInkTextLineMatcher(kFontId)),
                         kAscent, kPdfZoom,
                         SampleInkTextBoxAttributesMatcherWith(
                             "hi", PageOrientation::kClockwise90)));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformRedo();
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest,
       HandleFinishTextAnnotationMessageRotateViewportDuringEditUndoRedo) {
  static constexpr int kFrontendId = 5;
  static constexpr int kPageIndex = 3;
  static constexpr FontId kFontId(123);
  static constexpr double kPdfZoom = 2.0;
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});
  static constexpr InkTextId kTextId0(0);
  static constexpr float kAscent = 0.5f;

  // Start editing at original view.
  client().set_orientation(PageOrientation::kOriginal);

  // Rotate viewport to 270 CW (90 CCW) before commit.
  client().set_orientation(PageOrientation::kClockwise270);

  {
    // Commit text annotation at 270 CW.
    base::DictValue data = SampleFinishTextAnnotationData(kFrontendId, kFontId,
                                                          kPageIndex, kPdfZoom);
    data.Set("viewportOrientation", 3);

    base::ListValue typefaces;
    typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
    data.Set("newTypefaces", std::move(typefaces));

    InSequence seq;
    EXPECT_CALL(client(), AddFont(kFontId, _, ElementsAreArray(kTypefaceBlob)));
    EXPECT_CALL(client(),
                DrawText(kPageIndex, kTextId0,
                         ElementsAre(SampleInkTextLineMatcher(kFontId)),
                         kAscent, kPdfZoom,
                         SampleInkTextBoxAttributesMatcherWith(
                             "hi", PageOrientation::kClockwise270)));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    testing::Mock::VerifyAndClearExpectations(this);
  }

  // Rotate viewport back to 0.
  client().set_orientation(PageOrientation::kOriginal);

  {
    // Undo.
    InSequence seq;
    EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(TextId(kTextId0),
                                                        /*active=*/false));
    EXPECT_CALL(client(), DiscardText(kTextId0));

    EXPECT_TRUE(
        ink_module().OnMessage(CreateDeleteTextAnnotationMessageWithSource(
            kFrontendId, kPageIndex, /*source=*/"undo")));
    PerformUndo();
    testing::Mock::VerifyAndClearExpectations(this);
  }

  {
    // Redo.
    base::DictValue data = SampleFinishTextAnnotationDataWithSource(
        kFrontendId, kFontId, kPageIndex, kPdfZoom, /*source=*/"redo");
    data.Set("viewportOrientation", 3);

    EXPECT_CALL(client(),
                DrawText(kPageIndex, kTextId0,
                         ElementsAre(SampleInkTextLineMatcher(kFontId)),
                         kAscent, kPdfZoom,
                         SampleInkTextBoxAttributesMatcherWith(
                             "hi", PageOrientation::kClockwise270)));

    EXPECT_TRUE(ink_module().OnMessage(
        CreateFinishTextAnnotationMessage(std::move(data))));
    PerformRedo();
    testing::Mock::VerifyAndClearExpectations(this);
  }
}

TEST_F(PdfInkModuleTextTest, RecordMetricsOnSaveNoLoadedAnnotations) {
  base::HistogramTester histograms;
  ink_module().RecordMetricsOnSave();
  histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", false, 1);
  histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", false, 1);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationAddedCountOnSave", 0);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationRemovedCountOnSave", 0);
}

TEST_F(PdfInkModuleTextTest, RecordMetricsOnSaveNoChange) {
  InitializeLoadedTextAnnotations(1);

  base::HistogramTester histograms;
  ink_module().RecordMetricsOnSave();
  histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", false, 1);
  histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", true, 1);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationAddedCountOnSave", 0);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationRemovedCountOnSave", 0);
}

TEST_F(PdfInkModuleTextTest, RecordMetricsOnSaveAdded) {
  InitializeLoadedTextAnnotations(1);

  static constexpr FontId kFontId(123);
  static constexpr auto kTypefaceBlob =
      std::to_array<const uint8_t>({1, 2, 3, 4});

  base::DictValue finish_data =
      SampleFinishTextAnnotationData(/*frontend_id=*/1, kFontId,
                                     /*page_index=*/0, /*pdf_zoom=*/1.0);
  base::ListValue typefaces;
  typefaces.Append(SampleSerializedTypeface(kFontId, kTypefaceBlob));
  finish_data.Set("newTypefaces", std::move(typefaces));

  EXPECT_CALL(client(), AddFont(_, _, _));
  EXPECT_CALL(client(), DrawText(_, _, _, _, _, _));
  EXPECT_CALL(client(), RequestThumbnail(_, _));

  EXPECT_TRUE(ink_module().OnMessage(
      CreateFinishTextAnnotationMessage(std::move(finish_data))));

  base::HistogramTester histograms;
  ink_module().RecordMetricsOnSave();
  histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", false, 1);
  histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", true, 1);
  histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationAddedCountOnSave", 1, 1);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationRemovedCountOnSave", 0);
}

TEST_F(PdfInkModuleTextTest, RecordMetricsOnSaveRemoved) {
  InitializeLoadedTextAnnotations(2);

  EXPECT_CALL(client(), UpdateTextActiveAndInvalidate(_, false));
  EXPECT_CALL(client(), RequestThumbnail(_, _));

  EXPECT_TRUE(ink_module().OnMessage(
      CreateDeleteTextAnnotationMessage(/*frontend_id=*/0, /*page_index=*/0)));

  base::HistogramTester histograms;
  ink_module().RecordMetricsOnSave();
  histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", false, 1);
  histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", true, 1);
  histograms.ExpectTotalCount("PDF.Ink2TextAnnotationAddedCountOnSave", 0);
  histograms.ExpectUniqueSample("PDF.Ink2TextAnnotationRemovedCountOnSave", 1,
                                1);
}

TEST_P(PdfInkModuleStrokeTest, NoAnnotationWithMouseIfNotEnabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/false);
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, AnnotationWithMouseIfEnabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);
  EXPECT_EQ(3, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, NoAnnotationWithTouchIfNotEnabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeTouchCheckTest(/*annotation_mode_enabled=*/false);
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, AnnotationWithTouchIfEnabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeTouchCheckTest(/*annotation_mode_enabled=*/true);
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(3, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, NoAnnotationWithMultiTouchIfNotEnabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeMultiTouchCheckTest(/*annotation_mode_enabled=*/false);
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, NoAnnotationWithMultiTouchIfEnabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeMultiTouchCheckTest(/*annotation_mode_enabled=*/true);
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, NoAnnotationWithPenIfNotEnabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokePenCheckTest(/*annotation_mode_enabled=*/false);
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, AnnotationWithPenIfEnabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokePenCheckTest(/*annotation_mode_enabled=*/true);
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(3, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, IgnoreTouchEventsAfterPenEvent) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  const std::vector<base::span<const gfx::PointF>> all_move_points{
      base::span_from_ref(kMouseMovePoint),
  };
  ApplyStrokeWithTouchAtPoints(base::span_from_ref(kMouseDownPoint),
                               all_move_points,
                               base::span_from_ref(kMouseUpPoint));
  EXPECT_EQ(3, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));

  ApplyStrokeWithTouchAtPoints(base::span_from_ref(kMouseDownPoint),
                               all_move_points,
                               base::span_from_ref(kMouseUpPoint));
  EXPECT_EQ(6, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));

  ApplyStrokeWithPenAtPoints(base::span_from_ref(kMouseDownPoint),
                             all_move_points,
                             base::span_from_ref(kMouseUpPoint));
  EXPECT_EQ(6, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(3, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));

  ApplyStrokeWithTouchAtPointsNotHandled(base::span_from_ref(kMouseDownPoint),
                                         all_move_points,
                                         base::span_from_ref(kMouseUpPoint));
  EXPECT_EQ(6, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(3, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));

  ApplyStrokeWithPenAtPoints(base::span_from_ref(kMouseDownPoint),
                             all_move_points,
                             base::span_from_ref(kMouseUpPoint));
  EXPECT_EQ(6, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(6, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));

  ApplyStrokeWithTouchAtPointsNotHandled(base::span_from_ref(kMouseDownPoint),
                                         all_move_points,
                                         base::span_from_ref(kMouseUpPoint));
  EXPECT_EQ(0, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kMouse));
  EXPECT_EQ(6, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kTouch));
  EXPECT_EQ(6, GetInputOfTypeCountForPage(
                   /*page_index=*/0, ink::StrokeInput::ToolType::kStylus));
}

TEST_P(PdfInkModuleStrokeTest, CanonicalAnnotationPoints) {
  // Setup to support examining the page stroke points for a layout that is
  // more complicated than what is provide by
  // `InitializeSimpleSinglePageBasicLayout()`.  Include viewport offset,
  // scroll, rotation, and zoom.
  constexpr gfx::SizeF kPageSize(100.0f, 120.0f);
  constexpr gfx::PointF kPageOrigin(5.0f, -15.0f);
  constexpr gfx::RectF kPageLayout(kPageOrigin, kPageSize);
  client().set_page_layouts(base::span_from_ref(kPageLayout));
  client().set_page_visibility(0, true);
  client().set_orientation(PageOrientation::kClockwise180);
  client().set_zoom(2.0f);

  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // There should be 3 points collected, for the mouse down, move, and up
  // events. Verify that the collected points match a canonical position for
  // the PdfInkModuleClient setup.
  constexpr gfx::PointF kCanonicalMouseDownPosition(47.0f, 44.5f);
  constexpr gfx::PointF kCanonicalMouseMovePosition(42.0f, 39.5f);
  constexpr gfx::PointF kCanonicalMouseUpPosition(37.0f, 43.5f);
  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(0, PageStrokeInputPoints{{kCanonicalMouseDownPosition,
                                                 kCanonicalMouseMovePosition,
                                                 kCanonicalMouseUpPosition}})));
}

TEST_P(PdfInkModuleStrokeTest, BasicLayoutInvalidationsFromStroke) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // The default brush param size is 3.0.
  constexpr gfx::Rect kInvalidationAreaMouseDown(gfx::Point(8, 13),
                                                 gfx::Size(4, 4));
  constexpr gfx::Rect kInvalidationAreaMouseMove(gfx::Point(8, 13),
                                                 gfx::Size(14, 14));
  constexpr gfx::Rect kInvalidationAreaMouseUp(gfx::Point(18, 15),
                                               gfx::Size(14, 12));
  constexpr gfx::Rect kInvalidationAreaFinishedStroke(gfx::Point(7, 12),
                                                      gfx::Size(27, 12));
  EXPECT_THAT(
      client().invalidations(),
      ElementsAre(kInvalidationAreaMouseDown, kInvalidationAreaMouseMove,
                  kInvalidationAreaMouseUp, kInvalidationAreaFinishedStroke));
}

TEST_P(PdfInkModuleStrokeTest, TransformedLayoutInvalidationsFromStroke) {
  // Setup to support examining the invalidation areas from page stroke points
  // for a layout that is more complicated than what is provide by
  // `InitializeSimpleSinglePageBasicLayout()`.  Include viewport offset,
  // scroll, rotation, and zoom.
  constexpr gfx::SizeF kPageSize(100.0f, 120.0f);
  constexpr gfx::PointF kPageOrigin(5.0f, -15.0f);
  constexpr gfx::RectF kPageLayout(kPageOrigin, kPageSize);
  client().set_page_layouts(base::span_from_ref(kPageLayout));
  client().set_page_visibility(0, true);
  client().set_orientation(PageOrientation::kClockwise180);
  client().set_zoom(2.0f);

  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // The default brush param size is 3.0.
  constexpr gfx::Rect kInvalidationAreaMouseDown(gfx::Point(8, 13),
                                                 gfx::Size(4, 4));
  constexpr gfx::Rect kInvalidationAreaMouseMove(gfx::Point(8, 13),
                                                 gfx::Size(14, 14));
  constexpr gfx::Rect kInvalidationAreaMouseUp(gfx::Point(18, 15),
                                               gfx::Size(14, 12));
  constexpr gfx::Rect kInvalidationAreaFinishedStroke(gfx::Point(6, 11),
                                                      gfx::Size(29, 15));
  EXPECT_THAT(
      client().invalidations(),
      ElementsAre(kInvalidationAreaMouseDown, kInvalidationAreaMouseMove,
                  kInvalidationAreaMouseUp, kInvalidationAreaFinishedStroke));
}

TEST_P(PdfInkModuleStrokeTest, StrokeOutsidePage) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  // Start out without any strokes.
  EXPECT_TRUE(StrokeInputPositions().empty());

  // A stroke that starts outside of any page does not generate a stroke, even
  // if it crosses into a page.
  ApplyStrokeWithMouseAtPointsNotHandled(
      kTwoPageVerticalLayoutPointOutsidePages,
      base::span_from_ref(kTwoPageVerticalLayoutPoint2InsidePage0),
      kTwoPageVerticalLayoutPoint3InsidePage0);

  EXPECT_TRUE(StrokeInputPositions().empty());
}

TEST_P(PdfInkModuleStrokeTest, StrokeInsidePages) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  // Start out without any strokes.
  EXPECT_TRUE(StrokeInputPositions().empty());

  // A stroke in the first page generates a stroke only for that page.
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage0,
      base::span_from_ref(kTwoPageVerticalLayoutPoint2InsidePage0),
      kTwoPageVerticalLayoutPoint3InsidePage0);

  EXPECT_THAT(StrokeInputPositions(), ElementsAre(Pair(0, SizeIs(1))));

  // A stroke in the second page generates a stroke only for that page.
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage1,
      base::span_from_ref(kTwoPageVerticalLayoutPoint2InsidePage1),
      kTwoPageVerticalLayoutPoint3InsidePage1);

  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(Pair(0, SizeIs(1)), Pair(1, SizeIs(1))));
}

TEST_P(PdfInkModuleStrokeTest, StrokeAcrossPages) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  // Start out without any strokes.
  EXPECT_TRUE(StrokeInputPositions().empty());

  // A stroke that starts in first page and ends in the second page only
  // generates one stroke in the first page.
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage0,
      base::span_from_ref(kTwoPageVerticalLayoutPoint2InsidePage1),
      kTwoPageVerticalLayoutPoint3InsidePage1);

  EXPECT_THAT(StrokeInputPositions(), ElementsAre(Pair(0, SizeIs(1))));
}

TEST_P(PdfInkModuleStrokeTest, StrokePageExitAndReentry) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  // Start out without any strokes.
  EXPECT_TRUE(StrokeInputPositions().empty());

  ApplyStrokeWithMouseAtPoints(kTwoPageVerticalLayoutPoint1InsidePage0,
                               kTwoPageVerticalLayoutPageExitAndReentryPoints,
                               kTwoPageVerticalLayoutPoint3InsidePage0);

  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(
          0,
          ElementsAre(
              ElementsAreArray(kTwoPageVerticalLayoutPageExitAndReentryStroke1),
              ElementsAreArray(
                  kTwoPageVerticalLayoutPageExitAndReentryStroke2)))));
}

TEST_P(PdfInkModuleStrokeTest, StrokePageExitAndReentryWithQuickMoves) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  // Start out without any strokes.
  EXPECT_TRUE(StrokeInputPositions().empty());

  // When the mouse cursor moves quickly, PdfInkModule gets fewer input events.
  // Simulate that here with fewer movement inputs compared to
  // `kTwoPageVerticalLayoutPageExitAndReentryPoints`.
  constexpr gfx::PointF kQuickPageExitAndReentryPoints[] = {
      kTwoPageVerticalLayoutPointOutsidePages,
      kTwoPageVerticalLayoutPoint2InsidePage0};
  ApplyStrokeWithMouseAtPoints(kTwoPageVerticalLayoutPoint1InsidePage0,
                               kQuickPageExitAndReentryPoints,
                               kTwoPageVerticalLayoutPoint2InsidePage0);

  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(
          0, ElementsAre(ElementsAreArray(
                             kTwoPageVerticalLayoutPageExitAndReentryStroke1),
                         ElementsAreArray({gfx::PointF(6.666667f, 0.0f),
                                           gfx::PointF(10.0f, 10.0f)})))));
}

TEST_P(PdfInkModuleStrokeTest, EraseStroke) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // Check that there are now some visible strokes.
  EXPECT_THAT(
      VisibleStrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAre(ElementsAreArray(kMousePoints)))));
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // Stroke with the eraser tool.
  SelectEraserTool();
  ApplyStrokeWithMouseAtMouseDownPoint();

  // Now there are no visible strokes left.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Erasing increments the modified stroke count.
  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Stroke again. The stroke that have already been erased should stay erased.
  ApplyStrokeWithMouseAtMouseDownPoint();

  // Still no visible strokes.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Nothing got erased, so the modified count stays the same, and the
  // unmodified stroke count goes up by 1 instead.
  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/2,
                     /*unmodified_finished=*/1);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));
}

TEST_P(PdfInkModuleStrokeTest, EraseOnPageWithoutStrokes) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  // Verify there are no visible strokes to start with.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());

  // Stroke with the eraser tool when there are no strokes on the page.
  SelectEraserTool();
  ApplyStrokeWithMouseAtMouseDownPoint();

  // Verify there are still no visible strokes and the StrokeFinished() call is
  // for being unmodified.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/0,
                     /*unmodified_finished=*/1);
  EXPECT_TRUE(updated_thumbnail_page_indices().empty());
}

TEST_P(PdfInkModuleStrokeTest, EraseStrokeEntirelyOffPage) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // Check that there are now some visible strokes.
  EXPECT_THAT(
      VisibleStrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAre(ElementsAreArray(kMousePoints)))));
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // Stroke with the eraser tool outside of the page.
  SelectEraserTool();
  constexpr gfx::PointF kOffPagePoint(99.0f, 99.0f);
  ApplyStrokeWithMouseAtPointsNotHandled(
      kOffPagePoint, base::span_from_ref(kOffPagePoint), kOffPagePoint);

  // Check that the visible strokes remain, and StrokeFinished() did not get
  // called again.
  EXPECT_THAT(
      VisibleStrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAre(ElementsAreArray(kMousePoints)))));
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));
}

TEST_P(PdfInkModuleStrokeTest, EraseStrokeErasesTwoStrokes) {
  InitializeSimpleSinglePageBasicLayout();
  ExpectStrokesAdded(/*strokes_affected=*/2);
  ExpectNoUpdateStrokeActive();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // Draw a second stroke.
  constexpr gfx::PointF kMouseDownPoint2 = gfx::PointF(10.0f, 30.0f);
  constexpr gfx::PointF kMouseMovePoint2 = gfx::PointF(20.0f, 30.0f);
  constexpr gfx::PointF kMouseUpPoint2 = gfx::PointF(30.0f, 30.0f);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint2, base::span_from_ref(kMouseMovePoint2), kMouseUpPoint2);

  // Check that there are now some visible strokes.
  const auto kStroke2Matcher =
      ElementsAre(kMouseDownPoint2, kMouseMovePoint2, kMouseUpPoint2);
  const auto kVisibleStrokesMatcher = ElementsAre(
      Pair(0, ElementsAre(ElementsAreArray(kMousePoints), kStroke2Matcher)));
  EXPECT_THAT(VisibleStrokeInputPositions(), kVisibleStrokesMatcher);
  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Stroke with the eraser tool at `kEraseMissPoint`, where it should not
  // intersect with either stroke.
  static constexpr gfx::PointF kEraseMissPoint = gfx::PointF(1.0f, 1.0f);
  SelectEraserTool();
  ApplyStrokeWithMouseAtPoints(
      kEraseMissPoint, base::span_from_ref(kEraseMissPoint), kEraseMissPoint);

  // Check that the visible strokes are still there since the eraser tool missed
  // the strokes. This third stroke causes the unmodified stroke finished count
  // to go up by 1.
  EXPECT_THAT(VisibleStrokeInputPositions(), kVisibleStrokesMatcher);
  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/2,
                     /*unmodified_finished=*/1);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Stroke with the eraser tool again, but follow the stroke inputs. This will
  // intersect with both strokes and erase them.
  SelectEraserTool();
  VerifyAndClearExpectations();
  ExpectNoStrokeAdded();
  ExpectUpdateStrokesActive(/*strokes_affected=*/2, /*expected_active=*/false);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint, base::span_from_ref(kMouseMovePoint), kMouseUpPoint);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint2, base::span_from_ref(kMouseMovePoint2), kMouseUpPoint2);

  // Check that there are now no visible strokes.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  ExpectStrokeCounts(/*started=*/5, /*modified_finished=*/4,
                     /*unmodified_finished=*/1);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0, 0, 0));
}

TEST_P(PdfInkModuleStrokeTest, EraseStrokesAcrossTwoPages) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  // Start out without any strokes.
  EXPECT_TRUE(StrokeInputPositions().empty());
  ExpectStrokeCounts(/*started=*/0, /*modified_finished=*/0,
                     /*unmodified_finished=*/0);
  EXPECT_TRUE(updated_thumbnail_page_indices().empty());

  ExpectStrokesAdded(/*strokes_affected=*/2);
  ExpectNoUpdateStrokeActive();

  // A stroke in the first page generates a stroke only for that page.
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage0,
      base::span_from_ref(kTwoPageVerticalLayoutPoint2InsidePage0),
      kTwoPageVerticalLayoutPoint3InsidePage0);
  EXPECT_THAT(StrokeInputPositions(), ElementsAre(Pair(0, SizeIs(1))));
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // A stroke in the second page generates a stroke only for that page.
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage1,
      base::span_from_ref(kTwoPageVerticalLayoutPoint2InsidePage1),
      kTwoPageVerticalLayoutPoint3InsidePage1);
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(Pair(0, SizeIs(1)), Pair(1, SizeIs(1))));
  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 1));

  // Erasing across the two pages should erase everything.
  SelectEraserTool();
  VerifyAndClearExpectations();
  ExpectNoStrokeAdded();
  ExpectUpdateStrokesActive(/*strokes_affected=*/2, /*expected_active=*/false);
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage0,
      std::vector<gfx::PointF>{kTwoPageVerticalLayoutPoint2InsidePage0,
                               kTwoPageVerticalLayoutPoint1InsidePage1},
      kTwoPageVerticalLayoutPoint3InsidePage1);
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/3,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 1, 0, 1));
}

TEST_P(PdfInkModuleStrokeTest, EraseStrokePageExitAndReentry) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  // Start out without any strokes.
  EXPECT_TRUE(StrokeInputPositions().empty());

  ApplyStrokeWithMouseAtPoints(kTwoPageVerticalLayoutPoint1InsidePage0,
                               kTwoPageVerticalLayoutPageExitAndReentryPoints,
                               kTwoPageVerticalLayoutPoint3InsidePage0);

  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(
          0,
          ElementsAre(
              ElementsAreArray(kTwoPageVerticalLayoutPageExitAndReentryStroke1),
              ElementsAreArray(
                  kTwoPageVerticalLayoutPageExitAndReentryStroke2)))));
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // Select the eraser tool and call ApplyStrokeWithMouseAtPoints() again with
  // the same arguments.
  SelectEraserTool();
  ApplyStrokeWithMouseAtPoints(kTwoPageVerticalLayoutPoint1InsidePage0,
                               kTwoPageVerticalLayoutPageExitAndReentryPoints,
                               kTwoPageVerticalLayoutPoint3InsidePage0);

  // The strokes are all still there, but none of them are visible.
  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(
          0,
          ElementsAre(
              ElementsAreArray(kTwoPageVerticalLayoutPageExitAndReentryStroke1),
              ElementsAreArray(
                  kTwoPageVerticalLayoutPageExitAndReentryStroke2)))));
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Erasing increments the modified stroke count.
  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));
}

TEST_P(PdfInkModuleStrokeTest, EraseStrokeWithTouch) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeTouchCheckTest(/*annotation_mode_enabled=*/true);

  // Check that there are now some visible strokes.
  EXPECT_THAT(
      VisibleStrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAre(ElementsAreArray(kMousePoints)))));
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // Stroke with the eraser tool.
  SelectEraserTool();
  const std::vector<base::span<const gfx::PointF>> touch_move_points{
      base::span_from_ref(kMouseMovePoint),
  };
  ApplyStrokeWithTouchAtPoints(base::span_from_ref(kMouseDownPoint),
                               touch_move_points,
                               base::span_from_ref(kMouseDownPoint));

  // Now there are no visible strokes left.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Erasing increments the modified stroke count.
  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Stroke again. The stroke that have already been erased should stay erased.
  ApplyStrokeWithTouchAtPoints(base::span_from_ref(kMouseDownPoint),
                               touch_move_points,
                               base::span_from_ref(kMouseDownPoint));

  // Still no visible strokes.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Nothing got erased, so the modified count stays the same, and the
  // unmodified stroke count goes up by 1 instead.
  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/2,
                     /*unmodified_finished=*/1);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Stroke again with the mouse gets the same results.
  ApplyStrokeWithMouseAtMouseDownPoint();

  // Still no visible strokes.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Nothing got erased, so the modified count stays the same, and the
  // unmodified stroke count goes up by 1 instead.
  ExpectStrokeCounts(/*started=*/4, /*modified_finished=*/2,
                     /*unmodified_finished=*/2);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));
}

TEST_P(PdfInkModuleStrokeTest, EraseStrokeWithPen) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokePenCheckTest(/*annotation_mode_enabled=*/true);

  // Check that there are now some visible strokes.
  EXPECT_THAT(
      VisibleStrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAre(ElementsAreArray(kMousePoints)))));
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // Stroke with the eraser tool.
  SelectEraserTool();
  const std::vector<base::span<const gfx::PointF>> pen_move_points{
      base::span_from_ref(kMouseMovePoint),
  };
  ApplyStrokeWithPenAtPoints(base::span_from_ref(kMouseDownPoint),
                             pen_move_points,
                             base::span_from_ref(kMouseDownPoint));

  // Now there are no visible strokes left.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Erasing increments the modified stroke count.
  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Stroke again. The stroke that have already been erased should stay erased.
  ApplyStrokeWithPenAtPoints(base::span_from_ref(kMouseDownPoint),
                             pen_move_points,
                             base::span_from_ref(kMouseDownPoint));

  // Still no visible strokes.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Nothing got erased, so the modified count stays the same, and the
  // unmodified stroke count goes up by 1 instead.
  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/2,
                     /*unmodified_finished=*/1);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Stroke again with the mouse gets the same results.
  ApplyStrokeWithMouseAtMouseDownPoint();

  // Still no visible strokes.
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Nothing got erased, so the modified count stays the same, and the
  // unmodified stroke count goes up by 1 instead.
  ExpectStrokeCounts(/*started=*/4, /*modified_finished=*/2,
                     /*unmodified_finished=*/2);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));
}

TEST_P(PdfInkModuleStrokeTest, StrokeMissedEndEventThenMouseMoveDuringDrawing) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  // No need to distinguish between pen or highlighter here.
  EXPECT_TRUE(ink_module().OnMessage(CreateGetAnnotationBrushMessage("pen")));

  RunStrokeMissedEndEventThenMouseMoveTest();
}

TEST_P(PdfInkModuleStrokeTest, StrokeMissedEndEventThenMouseMoveDuringErasing) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectEraserTool();

  RunStrokeMissedEndEventThenMouseMoveTest();
}

TEST_P(PdfInkModuleUndoRedoTest, UndoRedoEmpty) {
  InitializeSimpleSinglePageBasicLayout();
  EnableDrawAnnotationMode();

  EXPECT_TRUE(StrokeInputPositions().empty());
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());

  // Spurious undo message is a no-op.
  PerformUndo();
  EXPECT_TRUE(StrokeInputPositions().empty());
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());

  // Spurious redo message is a no-op.
  PerformRedo();
  EXPECT_TRUE(StrokeInputPositions().empty());
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
}

TEST_P(PdfInkModuleUndoRedoTest, UndoRedoBasic) {
  InitializeSimpleSinglePageBasicLayout();
  ExpectStrokesAdded(/*strokes_affected=*/1);
  ExpectUpdateStrokesActive(/*strokes_affected=*/1, /*expect_active=*/false);
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  const auto kMatcher =
      ElementsAre(Pair(0, ElementsAre(ElementsAreArray(kMousePoints))));
  EXPECT_THAT(StrokeInputPositions(), kMatcher);
  EXPECT_THAT(VisibleStrokeInputPositions(), kMatcher);
  // RunStrokeCheckTest() performed the only stroke.
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  PerformUndo();
  EXPECT_THAT(StrokeInputPositions(), kMatcher);
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  // Undo/redo here and below do not trigger StrokeFinished().
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Spurious undo message is a no-op.
  VerifyAndClearExpectations();
  ExpectNoStrokeAdded();
  ExpectNoUpdateStrokeActive();
  PerformUndo();
  EXPECT_THAT(StrokeInputPositions(), kMatcher);
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  VerifyAndClearExpectations();
  ExpectNoStrokeAdded();
  ExpectUpdateStrokesActive(/*strokes_affected=*/1, /*expect_active=*/true);
  PerformRedo();
  EXPECT_THAT(StrokeInputPositions(), kMatcher);
  EXPECT_THAT(VisibleStrokeInputPositions(), kMatcher);
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0, 0));

  // Spurious redo message is a no-op.
  VerifyAndClearExpectations();
  ExpectNoStrokeAdded();
  ExpectNoUpdateStrokeActive();
  PerformRedo();
  EXPECT_THAT(StrokeInputPositions(), kMatcher);
  EXPECT_THAT(VisibleStrokeInputPositions(), kMatcher);
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0, 0));
}

TEST_P(PdfInkModuleUndoRedoTest, UndoRedoInvalidationsBasic) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // The default brush param size is 3.0.  Invalidation areas are in screen
  // coordinates.
  constexpr gfx::Rect kInvalidationAreaMouseDown(gfx::Point(8, 13),
                                                 gfx::Size(4, 4));
  constexpr gfx::Rect kInvalidationAreaMouseMove(gfx::Point(8, 13),
                                                 gfx::Size(14, 14));
  constexpr gfx::Rect kInvalidationAreaMouseUp(gfx::Point(18, 15),
                                               gfx::Size(14, 12));
  constexpr gfx::Rect kInvalidationAreaEntireStroke(gfx::Point(7, 12),
                                                    gfx::Size(27, 12));
  EXPECT_THAT(
      client().invalidations(),
      ElementsAre(kInvalidationAreaMouseDown, kInvalidationAreaMouseMove,
                  kInvalidationAreaMouseUp, kInvalidationAreaEntireStroke));

  PerformUndo();
  EXPECT_THAT(
      client().invalidations(),
      ElementsAre(kInvalidationAreaMouseDown, kInvalidationAreaMouseMove,
                  kInvalidationAreaMouseUp, kInvalidationAreaEntireStroke,
                  kInvalidationAreaEntireStroke));

  PerformRedo();
  EXPECT_THAT(
      client().invalidations(),
      ElementsAre(kInvalidationAreaMouseDown, kInvalidationAreaMouseMove,
                  kInvalidationAreaMouseUp, kInvalidationAreaEntireStroke,
                  kInvalidationAreaEntireStroke,
                  kInvalidationAreaEntireStroke));
}

TEST_P(PdfInkModuleUndoRedoTest, UndoRedoInvalidationsScaledRotated90) {
  InitializeScaledLandscapeSinglePageBasicLayout();
  client().set_orientation(PageOrientation::kClockwise90);
  client().set_zoom(2.0f);
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // The default brush param size is 3.0.  Invalidation areas are in screen
  // coordinates.
  constexpr gfx::Rect kInvalidationAreaMouseDown(gfx::Point(8, 13),
                                                 gfx::Size(4, 4));
  constexpr gfx::Rect kInvalidationAreaMouseMove(gfx::Point(8, 13),
                                                 gfx::Size(14, 14));
  constexpr gfx::Rect kInvalidationAreaMouseUp(gfx::Point(18, 15),
                                               gfx::Size(14, 12));
  constexpr gfx::Rect kInvalidationAreaEntireStroke(gfx::Point(6, 11),
                                                    gfx::Size(29, 15));
  EXPECT_THAT(
      client().invalidations(),
      ElementsAre(kInvalidationAreaMouseDown, kInvalidationAreaMouseMove,
                  kInvalidationAreaMouseUp, kInvalidationAreaEntireStroke));

  PerformUndo();
  EXPECT_THAT(
      client().invalidations(),
      ElementsAre(kInvalidationAreaMouseDown, kInvalidationAreaMouseMove,
                  kInvalidationAreaMouseUp, kInvalidationAreaEntireStroke,
                  kInvalidationAreaEntireStroke));

  PerformRedo();
  EXPECT_THAT(
      client().invalidations(),
      ElementsAre(kInvalidationAreaMouseDown, kInvalidationAreaMouseMove,
                  kInvalidationAreaMouseUp, kInvalidationAreaEntireStroke,
                  kInvalidationAreaEntireStroke,
                  kInvalidationAreaEntireStroke));
}

TEST_P(PdfInkModuleUndoRedoTest, UndoRedoAnnotationModeDisabled) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  const auto kMatcher =
      ElementsAre(Pair(0, ElementsAre(ElementsAreArray(kMousePoints))));
  EXPECT_THAT(StrokeInputPositions(), kMatcher);
  EXPECT_THAT(VisibleStrokeInputPositions(), kMatcher);
  // RunStrokeCheckTest() performed the only stroke.
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // Disable annotation mode. Undo/redo should still work.
  EXPECT_TRUE(ink_module().OnMessage(
      CreateSetAnnotationModeMessageForTesting(InkAnnotationMode::kOff)));
  EXPECT_FALSE(ink_module().enabled());

  PerformUndo();
  EXPECT_THAT(StrokeInputPositions(), kMatcher);
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  PerformRedo();
  EXPECT_THAT(StrokeInputPositions(), kMatcher);
  EXPECT_THAT(VisibleStrokeInputPositions(), kMatcher);
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0, 0));
}

TEST_P(PdfInkModuleUndoRedoTest, UndoRedoBetweenDraws) {
  InitializeSimpleSinglePageBasicLayout();
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  constexpr gfx::PointF kMouseDownPoint1 = gfx::PointF(11.0f, 15.0f);
  constexpr gfx::PointF kMouseMovePoint1 = gfx::PointF(21.0f, 25.0f);
  constexpr gfx::PointF kMouseUpPoint1 = gfx::PointF(31.0f, 17.0f);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint1, base::span_from_ref(kMouseMovePoint1), kMouseUpPoint1);

  constexpr gfx::PointF kMouseDownPoint2 = gfx::PointF(12.0f, 15.0f);
  constexpr gfx::PointF kMouseMovePoint2 = gfx::PointF(22.0f, 25.0f);
  constexpr gfx::PointF kMouseUpPoint2 = gfx::PointF(32.0f, 17.0f);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint2, base::span_from_ref(kMouseMovePoint2), kMouseUpPoint2);

  constexpr gfx::PointF kMouseDownPoint3 = gfx::PointF(13.0f, 15.0f);
  constexpr gfx::PointF kMouseMovePoint3 = gfx::PointF(23.0f, 25.0f);
  constexpr gfx::PointF kMouseUpPoint3 = gfx::PointF(33.0f, 17.0f);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint3, base::span_from_ref(kMouseMovePoint3), kMouseUpPoint3);

  // After drawing 4 strokes above, there should be 4 strokes that are all
  // visible.
  const auto kInitial4StrokeMatchers = {
      ElementsAre(kMouseDownPoint, kMouseMovePoint, kMouseUpPoint),
      ElementsAre(kMouseDownPoint1, kMouseMovePoint1, kMouseUpPoint1),
      ElementsAre(kMouseDownPoint2, kMouseMovePoint2, kMouseUpPoint2),
      ElementsAre(kMouseDownPoint3, kMouseMovePoint3, kMouseUpPoint3)};
  const auto kInitial4StrokeMatchersSpan = base::span(kInitial4StrokeMatchers);
  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAreArray(kInitial4StrokeMatchersSpan))));
  EXPECT_THAT(
      VisibleStrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAreArray(kInitial4StrokeMatchersSpan))));

  // Undo makes 3 strokes visible.
  PerformUndo();
  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAreArray(kInitial4StrokeMatchersSpan))));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(Pair(
                  0, ElementsAreArray(kInitial4StrokeMatchersSpan.first(3u)))));

  // Undo again makes 2 strokes visible.
  PerformUndo();
  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAreArray(kInitial4StrokeMatchersSpan))));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(Pair(
                  0, ElementsAreArray(kInitial4StrokeMatchersSpan.first(2u)))));

  constexpr int kPageIndex = 0;
  EXPECT_CALL(client(), DiscardStroke(kPageIndex, InkStrokeId(2)));
  EXPECT_CALL(client(), DiscardStroke(kPageIndex, InkStrokeId(3)));

  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint3, base::span_from_ref(kMouseMovePoint3), kMouseUpPoint3);
  VerifyAndClearExpectations();

  EXPECT_CALL(client(), DiscardStroke(_, _)).Times(0);

  // The 2 strokes that were undone have been discarded, and the newly drawn
  // stroke takes their place.
  const auto kNext3StrokeMatchers = {
      ElementsAre(kMouseDownPoint, kMouseMovePoint, kMouseUpPoint),
      ElementsAre(kMouseDownPoint1, kMouseMovePoint1, kMouseUpPoint1),
      ElementsAre(kMouseDownPoint3, kMouseMovePoint3, kMouseUpPoint3)};
  const auto kNext3StrokeMatchersSpan = base::span(kNext3StrokeMatchers);
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAreArray(kNext3StrokeMatchersSpan))));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAreArray(kNext3StrokeMatchersSpan))));

  // Undo makes 2 strokes visible.
  PerformUndo();
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAreArray(kNext3StrokeMatchersSpan))));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(Pair(
                  0, ElementsAreArray(kNext3StrokeMatchersSpan.first(2u)))));

  // Undo again makes 1 strokes visible.
  PerformUndo();
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAreArray(kNext3StrokeMatchersSpan))));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(Pair(
                  0, ElementsAreArray(kNext3StrokeMatchersSpan.first(1u)))));

  // Undo again makes no strokes visible.
  PerformUndo();
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAreArray(kNext3StrokeMatchersSpan))));
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());
  VerifyAndClearExpectations();

  EXPECT_CALL(client(), DiscardStroke(kPageIndex, InkStrokeId(0)));
  EXPECT_CALL(client(), DiscardStroke(kPageIndex, InkStrokeId(1)));
  EXPECT_CALL(client(), DiscardStroke(kPageIndex, InkStrokeId(2)));

  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint2, base::span_from_ref(kMouseMovePoint2), kMouseUpPoint2);

  // All strokes were undone, so they all got discarded. The newly drawn stroke
  // is the only one remaining.
  const auto kFinal1StrokeMatcher =
      ElementsAre(kMouseDownPoint2, kMouseMovePoint2, kMouseUpPoint2);
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAre(kFinal1StrokeMatcher))));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAre(kFinal1StrokeMatcher))));
}

TEST_P(PdfInkModuleUndoRedoTest, UndoRedoOnTwoPages) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage0,
      base::span_from_ref(kTwoPageVerticalLayoutPoint2InsidePage0),
      kTwoPageVerticalLayoutPoint3InsidePage0);
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage1,
      base::span_from_ref(kTwoPageVerticalLayoutPoint2InsidePage1),
      kTwoPageVerticalLayoutPoint3InsidePage1);

  // Canonical coordinates.
  const auto kPage0Matcher =
      Pair(0, ElementsAre(ElementsAre(gfx::PointF(5.0f, 5.0f),
                                      gfx::PointF(10.0f, 10.0f),
                                      gfx::PointF(15.0f, 10.0f))));
  const auto kPage1Matcher =
      Pair(1, ElementsAre(ElementsAre(gfx::PointF(5.0f, 5.0f),
                                      gfx::PointF(10.0f, 10.0f),
                                      gfx::PointF(15.0f, 10.0f))));
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(kPage0Matcher, kPage1Matcher));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(kPage0Matcher, kPage1Matcher));

  PerformUndo();
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(kPage0Matcher, kPage1Matcher));
  EXPECT_THAT(VisibleStrokeInputPositions(), ElementsAre(kPage0Matcher));

  PerformUndo();
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(kPage0Matcher, kPage1Matcher));
  EXPECT_TRUE(VisibleStrokeInputPositions().empty());

  PerformRedo();
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(kPage0Matcher, kPage1Matcher));
  EXPECT_THAT(VisibleStrokeInputPositions(), ElementsAre(kPage0Matcher));

  PerformRedo();
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(kPage0Matcher, kPage1Matcher));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(kPage0Matcher, kPage1Matcher));
}

TEST_P(PdfInkModuleUndoRedoTest, UndoRedoEraseLoadedV2Shapes) {
  constexpr int kPageIndex = 0;
  constexpr InkModeledShapeId kShapeId0(0);
  constexpr InkModeledShapeId kShapeId1(1);

  const auto ink_points = base::ToVector(
      kMousePoints,
      [](const gfx::PointF& point) { return InkPointFromGfxPoint(point); });
  std::optional<ink::Mesh> mesh0 =
      CreateInkMeshFromPolylineForTesting(ink_points);
  ASSERT_TRUE(mesh0.has_value());
  auto shape0 =
      ink::PartitionedMesh::FromMeshes(base::span_from_ref(mesh0.value()));
  ASSERT_TRUE(shape0.ok());

  constexpr ink::Point kCornerPoints[] = {
      {49, 59},
      {48, 59},
      {48, 58},
  };
  std::optional<ink::Mesh> mesh1 =
      CreateInkMeshFromPolylineForTesting(kCornerPoints);
  ASSERT_TRUE(mesh1.has_value());
  auto shape1 =
      ink::PartitionedMesh::FromMeshes(base::span_from_ref(mesh1.value()));
  ASSERT_TRUE(shape1.ok());

  EXPECT_CALL(client(), LoadV2InkPathsFromPdf())
      .WillOnce(Return(PdfInkModuleClient::DocumentV2InkPathShapesMap{
          {kPageIndex, PdfInkModuleClient::PageV2InkPathShapesMap{
                           {kShapeId0, *shape0},
                           {kShapeId1, *shape1},
                       }}}));
  ExpectNoStrokeAdded();
  ExpectNoUpdateStrokeActive();
  EXPECT_CALL(client(), UpdateShapeActive(_, _, _)).Times(0);

  InitializeSimpleSinglePageBasicLayout();
  EnableDrawAnnotationMode();
  EXPECT_TRUE(updated_thumbnail_page_indices().empty());

  EXPECT_CALL(client(), RequestThumbnail)
      .WillRepeatedly([&](int page_index, SendThumbnailCallback callback) {
        std::move(callback).Run(
            Thumbnail(gfx::SizeF(50, 25), /*device_pixel_ratio=*/1));
      });

  // Stroke with the eraser tool in the corner opposite from `kCornerPoints`,
  // which does nothing.
  SelectEraserTool();
  ApplyStrokeWithMouseAtPoints(
      gfx::PointF(), base::span_from_ref(gfx::PointF()), gfx::PointF());
  VerifyAndClearExpectations();
  EXPECT_TRUE(updated_thumbnail_page_indices().empty());

  // Stroke twice where `shape0` is, and that should deactivate only that shape
  // and only once.
  ExpectNoStrokeAdded();
  ExpectNoUpdateStrokeActive();
  EXPECT_CALL(client(),
              UpdateShapeActive(kPageIndex, kShapeId0, /*active=*/false));
  EXPECT_CALL(client(), UpdateShapeActive(_, kShapeId1, _)).Times(0);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint, base::span_from_ref(kMouseMovePoint), kMouseUpPoint);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint, base::span_from_ref(kMouseMovePoint), kMouseUpPoint);
  VerifyAndClearExpectations();
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // Undo should reactivate `shape0`.
  ExpectNoStrokeAdded();
  ExpectNoUpdateStrokeActive();
  EXPECT_CALL(client(),
              UpdateShapeActive(kPageIndex, kShapeId0, /*active=*/true));
  EXPECT_CALL(client(), UpdateShapeActive(_, kShapeId1, _)).Times(0);
  PerformUndo();
  VerifyAndClearExpectations();
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0));

  // Redo should deactivate `shape0`.
  ExpectNoStrokeAdded();
  ExpectNoUpdateStrokeActive();
  EXPECT_CALL(client(),
              UpdateShapeActive(kPageIndex, kShapeId0, /*active=*/false));
  EXPECT_CALL(client(), UpdateShapeActive(_, kShapeId1, _)).Times(0);
  PerformRedo();
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0, 0, 0));
}

// Regression test for crbug.com/378724153.
TEST_P(PdfInkModuleUndoRedoTest, StrokeStrokeUndoStroke) {
  InitializeSimpleSinglePageBasicLayout();

  // Draw stroke 1.
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  // Draw stroke 2.
  constexpr gfx::PointF kMouseDownPoint2 = gfx::PointF(11.0f, 15.0f);
  constexpr gfx::PointF kMouseMovePoint2 = gfx::PointF(21.0f, 25.0f);
  constexpr gfx::PointF kMouseUpPoint2 = gfx::PointF(31.0f, 17.0f);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint2, base::span_from_ref(kMouseMovePoint2), kMouseUpPoint2);

  // Strokes 1 and 2 should be visible.
  const auto kInitialStrokeMatchers = {
      ElementsAre(kMouseDownPoint, kMouseMovePoint, kMouseUpPoint),
      ElementsAre(kMouseDownPoint2, kMouseMovePoint2, kMouseUpPoint2)};
  const auto kInitialStrokeMatchersSpan = base::span(kInitialStrokeMatchers);
  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAreArray(kInitialStrokeMatchersSpan))));
  EXPECT_THAT(
      VisibleStrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAreArray(kInitialStrokeMatchersSpan))));

  // Undo makes 1 stroke visible.
  PerformUndo();
  EXPECT_THAT(
      StrokeInputPositions(),
      ElementsAre(Pair(0, ElementsAreArray(kInitialStrokeMatchersSpan))));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(Pair(
                  0, ElementsAreArray(kInitialStrokeMatchersSpan.first(1u)))));

  // Stroke IDs are 0-indexed, so stroke 2 has a stroke ID of 1.
  EXPECT_CALL(client(), DiscardStroke(/*page_index=*/0, InkStrokeId(1)));

  // Draw stroke 3. Stroke 2 was undone and should be discarded.
  constexpr gfx::PointF kMouseDownPoint3 = gfx::PointF(12.0f, 15.0f);
  constexpr gfx::PointF kMouseMovePoint3 = gfx::PointF(22.0f, 25.0f);
  constexpr gfx::PointF kMouseUpPoint3 = gfx::PointF(32.0f, 17.0f);
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint3, base::span_from_ref(kMouseMovePoint3), kMouseUpPoint3);

  // Strokes 1 and 3 should be visible.
  const auto kNextStrokeMatchers = {
      ElementsAre(kMouseDownPoint, kMouseMovePoint, kMouseUpPoint),
      ElementsAre(kMouseDownPoint3, kMouseMovePoint3, kMouseUpPoint3)};
  const auto kNextStrokeMatchersSpan = base::span(kNextStrokeMatchers);
  EXPECT_THAT(StrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAreArray(kNextStrokeMatchersSpan))));
  EXPECT_THAT(VisibleStrokeInputPositions(),
              ElementsAre(Pair(0, ElementsAreArray(kNextStrokeMatchersSpan))));
}

using PdfInkModuleGetVisibleStrokesTest = PdfInkModuleStrokeTest;

TEST_P(PdfInkModuleGetVisibleStrokesTest, NoPageStrokes) {
  EXPECT_TRUE(CollectVisibleStrokes().empty());
}

TEST_P(PdfInkModuleGetVisibleStrokesTest, MultiplePageStrokes) {
  EnableDrawAnnotationMode();
  InitializeVerticalTwoPageLayout();

  // Multiple strokes on one page, plus a stroke on another page.
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint2InsidePage0,
      base::span_from_ref(kTwoPageVerticalLayoutPoint3InsidePage0),
      kTwoPageVerticalLayoutPoint3InsidePage0);
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint1InsidePage0,
      base::span_from_ref(kTwoPageVerticalLayoutPoint4InsidePage0),
      kTwoPageVerticalLayoutPoint4InsidePage0);
  ApplyStrokeWithMouseAtPoints(
      kTwoPageVerticalLayoutPoint2InsidePage1,
      base::span_from_ref(kTwoPageVerticalLayoutPoint3InsidePage1),
      kTwoPageVerticalLayoutPoint3InsidePage1);

  std::optional<ink::StrokeInputBatch> expected_page0_horz_line_input_batch =
      CreateInkInputBatch(kTwoPageVerticalLayoutHorzLinePage0Inputs);
  ASSERT_TRUE(expected_page0_horz_line_input_batch.has_value());
  std::optional<ink::StrokeInputBatch> expected_page0_vert_line_input_batch =
      CreateInkInputBatch(kTwoPageVerticalLayoutVertLinePage0Inputs);
  ASSERT_TRUE(expected_page0_vert_line_input_batch.has_value());
  std::optional<ink::StrokeInputBatch> expected_page1_horz_line_input_batch =
      CreateInkInputBatch(kTwoPageVerticalLayoutHorzLinePage1Inputs);
  ASSERT_TRUE(expected_page1_horz_line_input_batch.has_value());

  const PdfInkBrush* brush = ink_module().GetPdfInkBrushForTesting();
  ASSERT_TRUE(brush);

  EXPECT_THAT(
      CollectVisibleStrokes(),
      ElementsAre(
          Pair(0, Pointwise(InkStrokeEq(brush->ink_brush()),
                            {expected_page0_horz_line_input_batch.value(),
                             expected_page0_vert_line_input_batch.value()})),
          Pair(1, Pointwise(InkStrokeEq(brush->ink_brush()),
                            {expected_page1_horz_line_input_batch.value()}))));
}

class PdfInkModuleMetricsTest : public PdfInkModuleMetricsTestBase,
                                public PdfInkModuleUndoRedoTest {
 protected:
  static constexpr char kPenColorMetric[] = "PDF.Ink2StrokePenColor";
  static constexpr char kPenSizeMetric[] = "PDF.Ink2StrokePenSize";
};

TEST_P(PdfInkModuleMetricsTest, StrokeUndoRedoDoesNotAffectMetrics) {
  InitializeSimpleSinglePageBasicLayout();

  // Draw a pen stroke.
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  histograms().ExpectUniqueSample(kTypeMetric, StrokeMetricBrushType::kPen, 1);
  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kMouse, 1);
  histograms().ExpectUniqueSample(kPenSizeMetric,
                                  StrokeMetricBrushSize::kMedium, 1);
  histograms().ExpectUniqueSample(kPenColorMetric, StrokeMetricPenColor::kBlack,
                                  1);

  // Undo and redo.
  PerformUndo();
  PerformRedo();

  // The metrics should stay the same.
  histograms().ExpectUniqueSample(kTypeMetric, StrokeMetricBrushType::kPen, 1);
  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kMouse, 1);
  histograms().ExpectUniqueSample(kPenSizeMetric,
                                  StrokeMetricBrushSize::kMedium, 1);
  histograms().ExpectUniqueSample(kPenColorMetric, StrokeMetricPenColor::kBlack,
                                  1);
}

TEST_P(PdfInkModuleMetricsTest, StrokeBrushColorPen) {
  InitializeSimpleSinglePageBasicLayout();

  RunStrokeCheckTest(/*annotation_mode_enabled=*/false);

  histograms().ExpectTotalCount(kPenColorMetric, 0);

  // Draw a stroke with the default black color.
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  histograms().ExpectUniqueSample(kPenColorMetric, StrokeMetricPenColor::kBlack,
                                  1);

  // Draw a stroke with "Red 1" color.
  TestAnnotationBrushMessageParams params = kRedBrushParams;
  SelectBrushTool(PdfInkBrush::Type::kPen, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kPenColorMetric, StrokeMetricPenColor::kRed1,
                                 1);
  histograms().ExpectTotalCount(kPenColorMetric, 2);

  // Draw a stroke with "Tan 3" color.
  params.color = SkColorSetRGB(0x88, 0x59, 0x45);
  SelectBrushTool(PdfInkBrush::Type::kPen, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kPenColorMetric, StrokeMetricPenColor::kTan3,
                                 1);
  histograms().ExpectTotalCount(kPenColorMetric, 3);
  histograms().ExpectTotalCount(kHighlighterColorMetric, 0);
}

TEST_P(PdfInkModuleMetricsTest, StrokeBrushColorHighlighter) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  // Draw a stroke with "Light Red" color.
  TestAnnotationBrushMessageParams params = kRedBrushParams;
  SelectBrushTool(PdfInkBrush::Type::kHighlighter, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kHighlighterColorMetric,
                                 StrokeMetricHighlighterColor::kLightRed, 1);
  histograms().ExpectTotalCount(kHighlighterColorMetric, 1);

  // Draw a stroke with "Orange" color.
  params.color = SkColorSetRGB(0xFF, 0x63, 0x0C);
  SelectBrushTool(PdfInkBrush::Type::kHighlighter, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kHighlighterColorMetric,
                                 StrokeMetricHighlighterColor::kOrange, 1);
  histograms().ExpectTotalCount(kHighlighterColorMetric, 2);
  histograms().ExpectTotalCount(kPenColorMetric, 0);
}

TEST_P(PdfInkModuleMetricsTest, StrokeBrushSizePen) {
  InitializeSimpleSinglePageBasicLayout();

  // Draw a stroke.
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  histograms().ExpectUniqueSample(kPenSizeMetric,
                                  StrokeMetricBrushSize::kMedium, 1);

  TestAnnotationBrushMessageParams params = {kRedColor,
                                             /*size=*/1.0};
  SelectBrushTool(PdfInkBrush::Type::kPen, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kPenSizeMetric,
                                 StrokeMetricBrushSize::kExtraThin, 1);
  histograms().ExpectTotalCount(kPenSizeMetric, 2);

  params.size = 8.0f;
  SelectBrushTool(PdfInkBrush::Type::kPen, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kPenSizeMetric,
                                 StrokeMetricBrushSize::kExtraThick, 1);
  histograms().ExpectTotalCount(kPenSizeMetric, 3);
  histograms().ExpectTotalCount(kHighlighterSizeMetric, 0);
}

TEST_P(PdfInkModuleMetricsTest, StrokeBrushSizeHighlighter) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  // Draw a stroke with medium size.
  TestAnnotationBrushMessageParams params = {kRedColor,
                                             /*size=*/8.0};
  SelectBrushTool(PdfInkBrush::Type::kHighlighter, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectUniqueSample(kHighlighterSizeMetric,
                                  StrokeMetricBrushSize::kMedium, 1);

  // Draw a stroke with extra thin size.
  params.size = 4.0f;
  SelectBrushTool(PdfInkBrush::Type::kHighlighter, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kHighlighterSizeMetric,
                                 StrokeMetricBrushSize::kExtraThin, 1);
  histograms().ExpectTotalCount(kHighlighterSizeMetric, 2);

  // Draw a stroke with extra thick size.
  params.size = 16.0f;
  SelectBrushTool(PdfInkBrush::Type::kHighlighter, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kHighlighterSizeMetric,
                                 StrokeMetricBrushSize::kExtraThick, 1);
  histograms().ExpectTotalCount(kPenSizeMetric, 0);
  histograms().ExpectTotalCount(kHighlighterSizeMetric, 3);
}

TEST_P(PdfInkModuleMetricsTest, StrokeBrushType) {
  InitializeSimpleSinglePageBasicLayout();

  RunStrokeCheckTest(/*annotation_mode_enabled=*/false);

  histograms().ExpectTotalCount(kTypeMetric, 0);

  // Draw a pen stroke.
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  histograms().ExpectUniqueSample(kTypeMetric, StrokeMetricBrushType::kPen, 1);

  // Draw a highlighter stroke.
  TestAnnotationBrushMessageParams params = kRedBrushParams;
  SelectBrushTool(PdfInkBrush::Type::kHighlighter, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kTypeMetric,
                                 StrokeMetricBrushType::kHighlighter, 1);
  histograms().ExpectTotalCount(kTypeMetric, 2);

  // Draw an eraser stroke.
  SelectEraserTool();
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kTypeMetric, StrokeMetricBrushType::kEraser,
                                 1);
  histograms().ExpectTotalCount(kTypeMetric, 3);

  // Draw an eraser stroke at a different point that does not erase any other
  // strokes. The metric should stay the same.
  ApplyStrokeWithMouseAtPoints(
      kMouseUpPoint, base::span_from_ref(kMouseUpPoint), kMouseUpPoint);

  histograms().ExpectBucketCount(kTypeMetric, StrokeMetricBrushType::kEraser,
                                 1);
  histograms().ExpectTotalCount(kTypeMetric, 3);

  // Draw another pen stroke.
  params.size = 3.0f;
  SelectBrushTool(PdfInkBrush::Type::kPen, params);
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectBucketCount(kTypeMetric, StrokeMetricBrushType::kPen, 2);
  histograms().ExpectTotalCount(kTypeMetric, 4);
}

TEST_P(PdfInkModuleMetricsTest, StrokeInputDeviceMouse) {
  InitializeSimpleSinglePageBasicLayout();

  RunStrokeCheckTest(/*annotation_mode_enabled=*/false);

  histograms().ExpectTotalCount(kInputDeviceMetric, 0);

  // Draw a stroke with a mouse.
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kMouse, 1);

  // Draw an eraser stroke with a mouse that erases the first stroke.
  SelectEraserTool();
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kMouse, 2);

  // Draw another eraser stroke with a mouse that erases nothing.
  ApplyStrokeWithMouseAtMouseDownPoint();

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kMouse, 2);
}

TEST_P(PdfInkModuleMetricsTest, StrokeInputDeviceTouch) {
  InitializeSimpleSinglePageBasicLayout();

  RunStrokeTouchCheckTest(/*annotation_mode_enabled=*/false);

  histograms().ExpectTotalCount(kInputDeviceMetric, 0);

  // Draw a stroke with touch.
  RunStrokeTouchCheckTest(/*annotation_mode_enabled=*/true);

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kTouch, 1);

  // Draw an eraser stroke with touch that erases the first stroke.
  SelectEraserTool();
  const std::vector<base::span<const gfx::PointF>> move_point{
      base::span_from_ref(kMouseDownPoint),
  };
  ApplyStrokeWithTouchAtPoints(base::span_from_ref(kMouseDownPoint), move_point,
                               base::span_from_ref(kMouseDownPoint));

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kTouch, 2);

  // Draw another eraser stroke with touch that erases nothing.
  ApplyStrokeWithTouchAtPoints(base::span_from_ref(kMouseDownPoint), move_point,
                               base::span_from_ref(kMouseDownPoint));

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kTouch, 2);
}

TEST_P(PdfInkModuleMetricsTest, StrokeInputDevicePen) {
  InitializeSimpleSinglePageBasicLayout();

  RunStrokePenCheckTest(/*annotation_mode_enabled=*/false);

  histograms().ExpectTotalCount(kInputDeviceMetric, 0);

  // Draw a stroke with a pen.
  RunStrokePenCheckTest(/*annotation_mode_enabled=*/true);

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kPen, 1);

  // Draw an eraser stroke with a pen that erases the first stroke.
  SelectEraserTool();
  const std::vector<base::span<const gfx::PointF>> move_point{
      base::span_from_ref(kMouseDownPoint),
  };
  ApplyStrokeWithPenAtPoints(base::span_from_ref(kMouseDownPoint), move_point,
                             base::span_from_ref(kMouseDownPoint));

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kPen, 2);

  // Draw another eraser stroke with a pen that erases nothing.
  ApplyStrokeWithPenAtPoints(base::span_from_ref(kMouseDownPoint), move_point,
                             base::span_from_ref(kMouseDownPoint));

  histograms().ExpectUniqueSample(kInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kPen, 2);
}

TEST_P(PdfInkModuleMetricsTest, RecordMetricsOnSaveWithStrokes) {
  InitializeSimpleSinglePageBasicLayout();

  {
    base::HistogramTester save_histograms;
    ink_module().RecordMetricsOnSave();
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", false, 1);
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", false,
                                       1);
  }

  // Draw a pen stroke.
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  {
    base::HistogramTester save_histograms;
    ink_module().RecordMetricsOnSave();
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", true, 1);
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", false,
                                       1);
  }

  // Undo the stroke.
  PerformUndo();

  {
    base::HistogramTester save_histograms;
    ink_module().RecordMetricsOnSave();
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", false, 1);
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", false,
                                       1);
  }

  // Redo the stroke.
  PerformRedo();

  {
    base::HistogramTester save_histograms;
    ink_module().RecordMetricsOnSave();
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", true, 1);
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", false,
                                       1);
  }
}

TEST_P(PdfInkModuleMetricsTest, RecordMetricsOnSaveWithLoadedV2Shapes) {
  constexpr int kPageIndex = 0;
  constexpr InkModeledShapeId kShapeId0(0);

  const auto ink_points = base::ToVector(
      kMousePoints,
      [](const gfx::PointF& point) { return InkPointFromGfxPoint(point); });
  std::optional<ink::Mesh> mesh0 =
      CreateInkMeshFromPolylineForTesting(ink_points);
  ASSERT_TRUE(mesh0.has_value());
  auto shape0 =
      ink::PartitionedMesh::FromMeshes(base::span_from_ref(mesh0.value()));
  ASSERT_TRUE(shape0.ok());

  EXPECT_CALL(client(), LoadV2InkPathsFromPdf())
      .WillOnce(Return(PdfInkModuleClient::DocumentV2InkPathShapesMap{
          {kPageIndex, PdfInkModuleClient::PageV2InkPathShapesMap{
                           {kShapeId0, *shape0},
                       }}}));

  InitializeSimpleSinglePageBasicLayout();
  EnableDrawAnnotationMode();

  {
    base::HistogramTester save_histograms;
    ink_module().RecordMetricsOnSave();
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", true, 1);
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", false,
                                       1);
  }

  // Erase the loaded V2 shape.
  EXPECT_CALL(client(),
              UpdateShapeActive(kPageIndex, kShapeId0, /*active=*/false));
  SelectEraserTool();
  ApplyStrokeWithMouseAtPoints(
      kMouseDownPoint, base::span_from_ref(kMouseMovePoint), kMouseUpPoint);

  {
    base::HistogramTester save_histograms;
    ink_module().RecordMetricsOnSave();
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasStrokes", false, 1);
    save_histograms.ExpectUniqueSample("PDF.Ink2SaveHasTextAnnotations", false,
                                       1);
  }
}

TEST_P(PdfInkModuleTextHighlightTest, PenDoesNotSelectText) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  // Select the pen tool with a "Light Red" color.
  SelectBrushTool(PdfInkBrush::Type::kPen, kRedBrushParams);

  EXPECT_CALL(client(), GetSelectionRectMap()).Times(0);
  SetTextAreaPoints(base::span_from_ref(kStartPointInsidePage0));

  EXPECT_CALL(client(), OnTextOrLinkAreaClick(_, _)).Times(0);
  EXPECT_CALL(client(), ExtendSelectionByPoint(_)).Times(0);

  // Apply a pen stroke at the given points.
  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);

  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  // The stroke inputs should match exactly.
  std::optional<ink::StrokeInputBatch> expected_batch = CreateInkInputBatch(
      {PdfInkInputData(kStartPointInsidePage0, base::Seconds(0)),
       PdfInkInputData(kEndPointInsidePage0, kInputTimeIncrement)});
  ASSERT_TRUE(expected_batch.has_value());

  // The stroke should be a pen stroke.
  const PdfInkBrush* brush = ink_module().GetPdfInkBrushForTesting();
  ASSERT_TRUE(brush);

  EXPECT_THAT(CollectVisibleStrokes(),
              ElementsAre(Pair(0, Pointwise(InkStrokeEq(brush->ink_brush()),
                                            {expected_batch.value()}))));
}

TEST_P(PdfInkModuleTextHighlightTest, SingleHorizontalSelection) {
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kHorizontalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(15.0, 20.0)),
       PdfInkInputData(gfx::PointF(35.0, 20.0))},
      /*expected_size=*/10.0);
}

TEST_P(PdfInkModuleTextHighlightTest, SingleVerticalSelection) {
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kVerticalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(13.0, 18.0)),
       PdfInkInputData(gfx::PointF(13.0, 22.0))},
      /*expected_size=*/6.0);
}

TEST_P(PdfInkModuleTextHighlightTest, SingleSquareSelection) {
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/gfx::Rect(10, 15, 12, 12),
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(16.0, 21.0))},
      /*expected_size=*/12.0);
}

TEST_P(PdfInkModuleTextHighlightTest,
       SingleHorizontalSelectionRotatedClockwise90) {
  client().set_orientation(PageOrientation::kClockwise90);
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kHorizontalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(20.0, 14.0)),
       PdfInkInputData(gfx::PointF(20.0, 34.0))},
      /*expected_size=*/10.0);
}

TEST_P(PdfInkModuleTextHighlightTest,
       SingleVerticalSelectionRotatedClockwise90) {
  client().set_orientation(PageOrientation::kClockwise90);
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kVerticalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(18.0, 36.0)),
       PdfInkInputData(gfx::PointF(22.0, 36.0))},
      /*expected_size=*/6.0);
}

TEST_P(PdfInkModuleTextHighlightTest,
       SingleHorizontalSelectionRotatedClockwise180) {
  client().set_orientation(PageOrientation::kClockwise180);
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kHorizontalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(14.0, 39.0)),
       PdfInkInputData(gfx::PointF(34.0, 39.0))},
      /*expected_size=*/10.0);
}

TEST_P(PdfInkModuleTextHighlightTest,
       SingleVerticalSelectionRotatedClockwise180) {
  client().set_orientation(PageOrientation::kClockwise180);
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kVerticalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(36.0, 37.0)),
       PdfInkInputData(gfx::PointF(36.0, 41.0))},
      /*expected_size=*/6.0);
}

TEST_P(PdfInkModuleTextHighlightTest,
       SingleHorizontalSelectionRotatedClockwise270) {
  client().set_orientation(PageOrientation::kClockwise270);
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kHorizontalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(39.0, 15.0)),
       PdfInkInputData(gfx::PointF(39.0, 35.0))},
      /*expected_size=*/10.0);
}

TEST_P(PdfInkModuleTextHighlightTest,
       SingleVerticalSelectionRotatedClockwise270) {
  client().set_orientation(PageOrientation::kClockwise270);
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kVerticalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(37.0, 13.0)),
       PdfInkInputData(gfx::PointF(41.0, 13.0))},
      /*expected_size=*/6.0);
}

TEST_P(PdfInkModuleTextHighlightTest, SingleSelectionZoomedIn) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();
  client().set_zoom(2.0f);

  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kHorizontalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(7.5, 10.0)),
       PdfInkInputData(gfx::PointF(17.5, 10.0))},
      /*expected_size=*/5.0);
}

TEST_P(PdfInkModuleTextHighlightTest, SingleSelectionZoomedOut) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();
  client().set_zoom(0.5f);

  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kHorizontalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(30.0, 40.0)),
       PdfInkInputData(gfx::PointF(70.0, 40.0))},
      /*expected_size=*/20.0);
}

TEST_P(PdfInkModuleTextHighlightTest, MultipleSelection) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);

  SetSelectionRectsOnFirstPage(
      {kHorizontalSelection, gfx::Rect(15, 25, 10, 5)});
  constexpr gfx::PointF kEndPoint2InsidePage0{25.0, 30.0};
  SetTextAreaPoints({kStartPointInsidePage0, kEndPoint2InsidePage0});

  EXPECT_CALL(client(), OnTextOrLinkAreaClick(kStartPointInsidePage0,
                                              /*click_count=*/1));
  EXPECT_CALL(client(), ExtendSelectionByPoint(kEndPoint2InsidePage0));

  // Apply a text highlight stroke at the given points.
  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPoint2InsidePage0},
                               kEndPoint2InsidePage0);

  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  EXPECT_THAT(updated_thumbnail_page_indices(), ElementsAre(0));

  std::optional<ink::StrokeInputBatch> expected_selection0_batch =
      CreateInkInputBatch({PdfInkInputData(gfx::PointF(15.0, 20.0)),
                           PdfInkInputData(gfx::PointF(35.0, 20.0))});
  ASSERT_TRUE(expected_selection0_batch.has_value());
  std::optional<ink::StrokeInputBatch> expected_selection1_batch =
      CreateInkInputBatch({PdfInkInputData(gfx::PointF(17.5, 27.5)),
                           PdfInkInputData(gfx::PointF(22.5, 27.5))});
  ASSERT_TRUE(expected_selection1_batch.has_value());

  std::map<int, std::vector<raw_ref<const ink::Stroke>>> collected_strokes =
      CollectVisibleStrokes();
  ASSERT_EQ(1u, collected_strokes.size());

  std::vector<raw_ref<const ink::Stroke>>& strokes_on_page0 =
      collected_strokes[0];
  ASSERT_EQ(2u, strokes_on_page0.size());

  raw_ref<const ink::Stroke> actual_selection0 = strokes_on_page0[0];
  EXPECT_THAT(actual_selection0->GetBrush(),
              ink::BrushEq(CreateTextHighlighterBrushWithSize(10.0f)));
  EXPECT_THAT(actual_selection0->GetInputs(),
              ink::StrokeInputBatchEq(expected_selection0_batch.value()));

  raw_ref<const ink::Stroke> actual_selection1 = strokes_on_page0[1];
  EXPECT_THAT(actual_selection1->GetBrush(),
              ink::BrushEq(CreateTextHighlighterBrushWithSize(5.0f)));
  EXPECT_THAT(actual_selection1->GetInputs(),
              ink::StrokeInputBatchEq(expected_selection1_batch.value()));
}

TEST_P(PdfInkModuleTextHighlightTest, OneClickCount) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);

  // There will be no text selection rects.
  SetSelectionRectMap({});
  SetTextAreaPoints(base::span_from_ref(kStartPointInsidePage0));

  EXPECT_CALL(client(), OnTextOrLinkAreaClick(kStartPointInsidePage0,
                                              /*click_count=*/1));
  EXPECT_CALL(client(), ExtendSelectionByPoint(_)).Times(0);

  ClickTextAtPoint(kStartPointInsidePage0, /*click_count=*/1);

  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/0,
                     /*unmodified_finished=*/1);
  EXPECT_TRUE(updated_thumbnail_page_indices().empty());

  EXPECT_TRUE(CollectVisibleStrokes().empty());
}

TEST_P(PdfInkModuleTextHighlightTest,
       StrokeMissedEndEventThenMouseMoveDuringTextSelecting) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);

  SetSelectionRectsOnFirstPage(base::span_from_ref(gfx::Rect(9, 14, 5, 10)));
  EXPECT_CALL(client(), IsSelectableTextOrLinkArea(_))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(client(), ExtendSelectionByPoint(kMouseUpPoint));

  RunStrokeMissedEndEventThenMouseMoveTest();
}

TEST_P(PdfInkModuleTextHighlightTest, TouchSingleHorizontalSelection) {
  SetUpSingleSelectionTest(kHorizontalSelection);

  // Apply a text highlight stroke at the given points.
  ApplyStrokeWithTouchAtPoints(base::span_from_ref(kStartPointInsidePage0),
                               {base::span_from_ref(kEndPointInsidePage0)},
                               base::span_from_ref(kEndPointInsidePage0));

  constexpr auto kExpectedInputs = std::to_array<PdfInkInputData>(
      {PdfInkInputData(gfx::PointF(15.0, 20.0)),
       PdfInkInputData(gfx::PointF(35.0, 20.0))});
  VerifySingleSelectionTest(kExpectedInputs, /*expected_size=*/10.0f);
}

TEST_P(PdfInkModuleTextHighlightTest, MultiTouchDoesNotSelectText) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);

  EXPECT_CALL(client(), IsSelectableTextOrLinkArea(_)).Times(0);

  ApplyStrokeWithTouchAtPointsNotHandled(
      {kStartPointInsidePage0, kStartPointInsidePage0},
      {{kEndPointInsidePage0, kEndPointInsidePage0}},
      {kEndPointInsidePage0, kEndPointInsidePage0});
}

TEST_P(PdfInkModuleTextHighlightTest, PenSingleHorizontalSelection) {
  const std::vector<PdfInkInputData> expected_inputs{
      PdfInkInputData(gfx::PointF(15.0, 20.0)),
      PdfInkInputData(gfx::PointF(35.0, 20.0))};
  SetUpSingleSelectionTest(kHorizontalSelection);

  // Apply a text highlight stroke at the given points.
  ApplyStrokeWithPenAtPoints(base::span_from_ref(kStartPointInsidePage0),
                             {base::span_from_ref(kEndPointInsidePage0)},
                             base::span_from_ref(kEndPointInsidePage0));

  VerifySingleSelectionTest(expected_inputs, /*expected_size=*/10.0f);
}

TEST_P(PdfInkModuleTextHighlightTest, IgnoreVerySmallTextSelection) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);

  static constexpr PdfRect kVerySmallSelectionRect(
      kStartPointInsidePage0.x(), kStartPointInsidePage0.y(),
      kStartPointInsidePage0.x() + 1.0f, kStartPointInsidePage0.y() + 0.001f);
  PdfInkModuleClient::SelectionRectMap pdf_selection_map;
  pdf_selection_map[0].push_back(kVerySmallSelectionRect);
  EXPECT_CALL(client(), GetSelectionRectMap())
      .WillRepeatedly(Return(pdf_selection_map));
  SetTextAreaPoints({kStartPointInsidePage0, kEndPointInsidePage0});
  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);

  // The test case should not crash. Instead, the very small text selection
  // simply gets ignored.
  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/0,
                     /*unmodified_finished=*/1);
  EXPECT_TRUE(updated_thumbnail_page_indices().empty());
  EXPECT_TRUE(CollectVisibleStrokes().empty());
}

TEST_P(PdfInkModuleTextHighlightToolChangeTest,
       ChangeBrushParamsDuringHighlight) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  StartOrangeTextHighlight();

  // While the text highlight is still in progress, change the color to red.
  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kRedBrushParams);

  FinishOrangeTextHighlight();

  // Do another text highlight. The color should be red.
  EXPECT_CALL(client(), StrokeAdded(kPageIndex, InkStrokeId(1),
                                    InkStrokeBrushColorEq(kRedColor)));
  EXPECT_CALL(client(), OnTextOrLinkAreaClick(kStartPointInsidePage0,
                                              /*click_count=*/1));
  EXPECT_CALL(client(), ExtendSelectionByPoint(kEndPointInsidePage0));
  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);
}

TEST_P(PdfInkModuleTextHighlightToolChangeTest,
       ChangeBrushToPenDuringHighlight) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  StartOrangeTextHighlight();

  // While the text highlight is still in progress, change to a pen.
  SelectBrushTool(PdfInkBrush::Type::kPen, kRedBrushParams);

  FinishOrangeTextHighlight();

  // Do a stroke. The brush type should be a pen.
  EXPECT_CALL(
      client(),
      StrokeAdded(kPageIndex, InkStrokeId(1),
                  InkStrokeDrawingBrushTypeEq(PdfInkBrush::Type::kPen)));
  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);
}

TEST_P(PdfInkModuleTextHighlightCaretTest, UnhandledArrowKeyLeft) {
  RunUnhandledArrowKeyTest(ui::KeyboardCode::VKEY_LEFT);
}

TEST_P(PdfInkModuleTextHighlightCaretTest, UnhandledArrowKeyRight) {
  RunUnhandledArrowKeyTest(ui::KeyboardCode::VKEY_RIGHT);
}

TEST_P(PdfInkModuleTextHighlightCaretTest, UnhandledArrowKeyUp) {
  RunUnhandledArrowKeyTest(ui::KeyboardCode::VKEY_UP);
}

TEST_P(PdfInkModuleTextHighlightCaretTest, UnhandledArrowKeyDown) {
  RunUnhandledArrowKeyTest(ui::KeyboardCode::VKEY_DOWN);
}

TEST_P(PdfInkModuleTextHighlightCaretTest, HandledArrowKeyLeft) {
  RunHandledArrowKeyTest(ui::KeyboardCode::VKEY_LEFT);
}

TEST_P(PdfInkModuleTextHighlightCaretTest, HandledArrowKeyRight) {
  RunHandledArrowKeyTest(ui::KeyboardCode::VKEY_RIGHT);
}

TEST_P(PdfInkModuleTextHighlightCaretTest, HandledArrowKeyUp) {
  RunHandledArrowKeyTest(ui::KeyboardCode::VKEY_UP);
}

TEST_P(PdfInkModuleTextHighlightCaretTest, HandledArrowKeyDown) {
  RunHandledArrowKeyTest(ui::KeyboardCode::VKEY_DOWN);
}

TEST_P(PdfInkModuleTextHighlightMetricsTest,
       StrokeDoesNotAffectTextHighlightMetrics) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);
  RunStrokeCheckTest(/*annotation_mode_enabled=*/true);

  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  ValidateHighlightMetricCounts(0);
}

TEST_P(PdfInkModuleTextHighlightMetricsTest,
       TextHighlightDoesNotAffectStrokeMetrics) {
  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kHorizontalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(15.0, 20.0)),
       PdfInkInputData(gfx::PointF(35.0, 20.0))},
      /*expected_size=*/10.0);

  histograms().ExpectTotalCount(kHighlighterColorMetric, 0);
  histograms().ExpectTotalCount(kInputDeviceMetric, 0);
  histograms().ExpectTotalCount(kHighlighterSizeMetric, 0);
  histograms().ExpectTotalCount(kTypeMetric, 0);
}

TEST_P(PdfInkModuleTextHighlightMetricsTest,
       TextHighlightUndoRedoDoesNotAffectMetrics) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  RunSingleSelectionWithMouseTest(
      /*selection_rect=*/kHorizontalSelection,
      /*expected_inputs=*/
      {PdfInkInputData(gfx::PointF(15.0, 20.0)),
       PdfInkInputData(gfx::PointF(35.0, 20.0))},
      /*expected_size=*/10.0);

  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  ValidateHighlightMetricCounts(1);

  PerformUndo();
  PerformRedo();

  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  ValidateHighlightMetricCounts(1);
}

TEST_P(PdfInkModuleTextHighlightMetricsTest, Color) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kRedBrushParams);

  histograms().ExpectTotalCount(kTextHighlightColorMetric, 0);

  SetSelectionRectsOnFirstPage(base::span_from_ref(kHorizontalSelection));
  SetTextAreaPoints({kStartPointInsidePage0, kEndPointInsidePage0});

  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);

  histograms().ExpectUniqueSample(kTextHighlightColorMetric,
                                  StrokeMetricHighlighterColor::kLightRed, 1);

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);
  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  histograms().ExpectBucketCount(kTextHighlightColorMetric,
                                 StrokeMetricHighlighterColor::kOrange, 1);
  histograms().ExpectTotalCount(kTextHighlightColorMetric, 2);
}

TEST_P(PdfInkModuleTextHighlightMetricsTest, InputDevice) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);

  histograms().ExpectTotalCount(kTextHighlightInputDeviceMetric, 0);

  SetSelectionRectsOnFirstPage(base::span_from_ref(kHorizontalSelection));
  SetTextAreaPoints({kStartPointInsidePage0, kEndPointInsidePage0});

  // Apply a text highlight stroke with mouse.
  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);

  histograms().ExpectUniqueSample(kTextHighlightInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kMouse, 1);

  // Apply a text highlight stroke with touch.
  ApplyStrokeWithTouchAtPoints(base::span_from_ref(kStartPointInsidePage0),
                               {base::span_from_ref(kEndPointInsidePage0)},
                               base::span_from_ref(kEndPointInsidePage0));

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  histograms().ExpectBucketCount(kTextHighlightInputDeviceMetric,
                                 StrokeMetricInputDeviceType::kTouch, 1);
  histograms().ExpectTotalCount(kTextHighlightInputDeviceMetric, 2);

  // Apply a text highlight stroke with pen.
  ApplyStrokeWithPenAtPoints(base::span_from_ref(kStartPointInsidePage0),
                             {base::span_from_ref(kEndPointInsidePage0)},
                             base::span_from_ref(kEndPointInsidePage0));

  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/3,
                     /*unmodified_finished=*/0);
  histograms().ExpectBucketCount(kTextHighlightInputDeviceMetric,
                                 StrokeMetricInputDeviceType::kPen, 1);
  histograms().ExpectTotalCount(kTextHighlightInputDeviceMetric, 3);
}

TEST_P(PdfInkModuleTextHighlightMetricsTest, TwoClickDelay) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);
  SetTextAreaPoints(base::span_from_ref(kStartPointInsidePage0));

  // Click twice.
  ClickTextAtPoint(kStartPointInsidePage0, /*click_count=*/1);
  SetSelectionRectsOnFirstPage(base::span_from_ref(kHorizontalSelection));
  ClickTextAtPoint(kStartPointInsidePage0, /*click_count=*/2);

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/1,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(0);

  // Fast forward to just one ms before the timer should fire.
  GetPdfTestTaskEnvironment().FastForwardBy(kTextSelectionClickTimeMs - kOneMs);

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/1,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(0);

  // Fast forward by one ms so the timer fires.
  GetPdfTestTaskEnvironment().FastForwardBy(kOneMs);

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/1,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(1);
}

TEST_P(PdfInkModuleTextHighlightMetricsTest, TwoClickMoveHighlight) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);
  constexpr gfx::PointF kStartPoint2InsidePage0{12.0f, 10.0f};
  SetTextAreaPoints({kStartPointInsidePage0, kStartPoint2InsidePage0});

  // Click twice.
  ClickTextAtPoint(kStartPointInsidePage0, /*click_count=*/1);
  SetSelectionRectsOnFirstPage(base::span_from_ref(kHorizontalSelection));
  ClickTextAtPoint(kStartPointInsidePage0, /*click_count=*/2);

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/1,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(0);

  // Text highlight elsewhere.
  EXPECT_CALL(client(), OnTextOrLinkAreaClick(kStartPoint2InsidePage0,
                                              /*click_count=*/1));
  EXPECT_CALL(client(), ExtendSelectionByPoint(kEndPointInsidePage0));
  ApplyStrokeWithMouseAtPoints(kStartPoint2InsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);

  // There should be reports for the double-click highlight and the new
  // highlight.
  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/2,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(2);

  // Fast forward by the click time duration.
  GetPdfTestTaskEnvironment().FastForwardBy(kTextSelectionClickTimeMs);

  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/2,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(2);
}

TEST_P(PdfInkModuleTextHighlightMetricsTest, ThreeClickDelay) {
  EnableDrawAnnotationMode();
  InitializeSimpleSinglePageBasicLayout();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);
  SetTextAreaPoints(base::span_from_ref(kStartPointInsidePage0));

  // Click twice.
  ClickTextAtPoint(kStartPointInsidePage0, /*click_count=*/1);
  SetSelectionRectsOnFirstPage(base::span_from_ref(kHorizontalSelection));
  ClickTextAtPoint(kStartPointInsidePage0, /*click_count=*/2);

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/1,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(0);

  // Fast forward to just one ms before the timer would fire.
  GetPdfTestTaskEnvironment().FastForwardBy(kTextSelectionClickTimeMs - kOneMs);

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/1,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(0);

  // Click the third time.
  ClickTextAtPoint(kStartPointInsidePage0, /*click_count=*/3);

  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/2,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(1);

  // Fast forward by the click time duration.
  GetPdfTestTaskEnvironment().FastForwardBy(kTextSelectionClickTimeMs);

  ExpectStrokeCounts(/*started=*/3, /*modified_finished=*/2,
                     /*unmodified_finished=*/1);
  ValidateHighlightMetricCounts(1);
}

TEST_P(PdfInkModuleTextHighlightCaretMetricsTest,
       TextHighlightUndoRedoDoesNotAffectMetrics) {
  SetUpCaret();

  ValidateHighlightMetricCounts(0);

  RunHandledArrowKeyTest(ui::KeyboardCode::VKEY_RIGHT);

  ValidateHighlightMetricCounts(1);

  PerformUndo();
  PerformRedo();

  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  ValidateHighlightMetricCounts(1);
}

TEST_P(PdfInkModuleTextHighlightCaretMetricsTest, Color) {
  SetUpCaret();

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kRedBrushParams);

  histograms().ExpectTotalCount(kTextHighlightColorMetric, 0);

  ApplySampleTextHighlight();

  ExpectStrokeCounts(/*started=*/1, /*modified_finished=*/1,
                     /*unmodified_finished=*/0);
  histograms().ExpectUniqueSample(kTextHighlightColorMetric,
                                  StrokeMetricHighlighterColor::kLightRed, 1);

  SelectBrushTool(PdfInkBrush::Type::kHighlighter, kOrangeBrushParams);
  ApplySampleTextHighlight();

  ExpectStrokeCounts(/*started=*/2, /*modified_finished=*/2,
                     /*unmodified_finished=*/0);
  histograms().ExpectBucketCount(kTextHighlightColorMetric,
                                 StrokeMetricHighlighterColor::kOrange, 1);
  histograms().ExpectTotalCount(kTextHighlightColorMetric, 2);
}

TEST_P(PdfInkModuleTextHighlightCaretMetricsTest, InputDevice) {
  SetUpCaret();

  histograms().ExpectTotalCount(kTextHighlightInputDeviceMetric, 0);

  ApplySampleTextHighlight();

  // Apply a text highlight stroke with keyboard.
  histograms().ExpectUniqueSample(kTextHighlightInputDeviceMetric,
                                  StrokeMetricInputDeviceType::kKeyboard, 1);

  // Apply a text highlight stroke with mouse.
  SetTextAreaPoints({kStartPointInsidePage0, kEndPointInsidePage0});
  ApplyStrokeWithMouseAtPoints(kStartPointInsidePage0, {kEndPointInsidePage0},
                               kEndPointInsidePage0);

  histograms().ExpectBucketCount(kTextHighlightInputDeviceMetric,
                                 StrokeMetricInputDeviceType::kMouse, 1);
  histograms().ExpectBucketCount(kTextHighlightInputDeviceMetric,
                                 StrokeMetricInputDeviceType::kKeyboard, 1);
  histograms().ExpectTotalCount(kTextHighlightInputDeviceMetric, 2);
}

INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleStrokeTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleUndoRedoTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleGetVisibleStrokesTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleMetricsTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleTextHighlightTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleTextHighlightToolChangeTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleTextHighlightCaretTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleTextHighlightMetricsTest,
                         testing::ValuesIn(GetAllInkTestVariations()));
INSTANTIATE_TEST_SUITE_P(All,
                         PdfInkModuleTextHighlightCaretMetricsTest,
                         testing::ValuesIn(GetAllInkTestVariations()));

}  // namespace chrome_pdf
