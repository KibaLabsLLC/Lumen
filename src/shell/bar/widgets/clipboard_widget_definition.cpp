#include "shell/bar/widgets/clipboard_widget_definition.h"

#include "shell/bar/glyph_button_definition.h"

const lumende::bar::WidgetDefinition<ClipboardWidget::Options>& clipboardWidgetDefinition() {
  using Options = ClipboardWidget::Options;

  static const lumende::bar::WidgetDefinition<Options> definition{
      .type = "clipboard",
      .fields = lumende::bar::glyphButtonFields<Options>(),
      .glyph = [](const Options& options) { return options.glyph; },
  };
  return definition;
}
