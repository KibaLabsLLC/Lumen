#include "shell/bar/widgets/control_center_widget_definition.h"

#include "shell/bar/glyph_button_definition.h"

const lumende::bar::WidgetDefinition<ControlCenterWidget::Options>& controlCenterWidgetDefinition() {
  using Options = ControlCenterWidget::Options;

  static const lumende::bar::WidgetDefinition<Options> definition{
      .type = "control-center",
      .fields = lumende::bar::glyphButtonFields<Options>(),
      .glyph = [](const Options& options) { return options.glyph; },
  };
  return definition;
}
