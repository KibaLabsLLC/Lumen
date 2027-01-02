#include "shell/bar/widgets/launcher_widget_definition.h"

#include "shell/bar/glyph_button_definition.h"

const lumende::bar::WidgetDefinition<LauncherWidget::Options>& launcherWidgetDefinition() {
  using Options = LauncherWidget::Options;

  static const lumende::bar::WidgetDefinition<Options> definition{
      .type = "launcher",
      .fields = lumende::bar::glyphButtonFields<Options>(),
      .glyph = [](const Options& options) { return options.glyph; },
  };
  return definition;
}
