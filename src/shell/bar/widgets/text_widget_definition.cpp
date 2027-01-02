#include "shell/bar/widgets/text_widget_definition.h"

const lumende::bar::WidgetDefinition<TextWidget::Options>& textWidgetDefinition() {
  using lumende::bar::field;
  using Options = TextWidget::Options;

  static const lumende::bar::WidgetDefinition<Options> definition{
      .type = "text",
      .fields = {
          field<&Options::text>({
              .key = "text",
          }),
      },
  };
  return definition;
}
