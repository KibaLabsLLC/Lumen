#include "shell/bar/widgets/brightness_widget_definition.h"

#include "shell/bar/glyph_value_definition.h"

const lumende::bar::WidgetDefinition<BrightnessWidget::Options>& brightnessWidgetDefinition() {
  using lumende::bar::field;
  using lumende::bar::glyphPositionField;
  using lumende::bar::peekDelayField;
  using lumende::bar::peekField;
  using lumende::bar::whenAllTrue;
  using Options = BrightnessWidget::Options;

  static const lumende::bar::WidgetDefinition<Options> definition{
      .type = "brightness",
      .fields =
          {
              field<&Options::showGlyph>({
                  .key = "show_glyph",
              }),
              field<&Options::showLabel>({
                  .key = "show_label",
              }),
              glyphPositionField<Options>(whenAllTrue({"show_glyph", "show_label"})),
              peekField<Options>(whenAllTrue({"show_glyph", "show_label"})),
              peekDelayField<Options>(whenAllTrue({"show_glyph", "show_label"})),
              field<&Options::showWhenUnavailable>({
                  .key = "show_when_unavailable",
              }),
          },
      .validateOptions = [](const Options& options) -> std::optional<std::string> {
        if (!options.showGlyph && !options.showLabel) {
          return "show_glyph and show_label cannot both be false";
        }
        return std::nullopt;
      },
  };
  return definition;
}
