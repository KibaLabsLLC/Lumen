#include "shell/bar/widgets/screenshot_widget_definition.h"

#include "shell/bar/glyph_button_definition.h"

const lumende::bar::WidgetDefinition<ScreenshotWidget::Options>& screenshotWidgetDefinition() {
  using Options = ScreenshotWidget::Options;

  static const lumende::bar::WidgetDefinition<Options> definition{
      .type = "screenshot",
      .fields = lumende::bar::glyphButtonFields<Options>(),
  };
  return definition;
}
